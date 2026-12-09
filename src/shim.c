/* qnxc - a host-side runtime for QNX message passing.
 *
 * Implements the QNX Neutrino message-passing calls over AF_UNIX sockets so a
 * QNX server and its clients can be compiled unchanged on Linux, run as real
 * processes, and observed. Every call writes a record to the run trace; the
 * qnxc CLI turns that trace into the wait-for graph and the hang verdict.
 *
 * Semantics follow the QNX SDP 8.0 C library reference:
 *   - MsgSend blocks until the server replies and returns the status given to
 *     MsgReply; a MsgError makes it return -1 with errno set to that error.
 *   - MsgReceive returns a positive rcvid for a message; the sender is then
 *     REPLY-blocked until that rcvid is replied to or errored.
 *   - A received message must eventually be replied to, or the sender stays
 *     blocked forever. That is the failure this tool exists to show.
 *
 * Limits (also in README): one thread may receive on a channel at a time, one
 * send may be outstanding per connection, no pulses, no timers, no resource
 * managers, no priorities. It is a development harness, not a QNX kernel.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include <sys/netmgr.h>

#define MAX_CHANS      16
#define MAX_CONNS      64
#define MAX_CHAN_CONNS 64

#define QNXC_MAGIC 0x514e5843u /* "QNXC" */
#define K_MSG   1u
#define K_REPLY 2u
#define K_ERR   3u

struct fhdr {
    uint32_t magic;
    uint32_t kind;
    uint64_t seq;
    int64_t  status;
    uint32_t len;
    uint32_t from_pid;
};

/* ------------------------------------------------------------------ trace */

static int tr_fd = -1;
static pthread_mutex_t tr_mu = PTHREAD_MUTEX_INITIALIZER;

static const char *qnxc_root(void)
{
    const char *r = getenv("QNXC_ROOT");
    return (r && *r) ? r : "/tmp/qnxc-root";
}

/* fmt, when given, must produce a tail that begins with a comma, e.g.
 *   trace_ev("send.start", ",\"coid\":%d", coid); */
static void trace_ev(const char *ev, const char *fmt, ...)
{
    char extra[512];
    struct timespec ts;
    char line[1024];
    int n;

    extra[0] = '\0';
    if (fmt && *fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(extra, sizeof extra, fmt, ap);
        va_end(ap);
    }
    clock_gettime(CLOCK_REALTIME, &ts);

    pthread_mutex_lock(&tr_mu);
    if (tr_fd < 0) {
        char path[512];
        snprintf(path, sizeof path, "%s/trace/%d.jsonl", qnxc_root(), (int)getpid());
        tr_fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
    if (tr_fd >= 0) {
        n = snprintf(line, sizeof line,
                     "{\"t\":%lld,\"pid\":%d,\"tid\":%lu,\"ev\":\"%s\"%s}\n",
                     (long long)ts.tv_sec * 1000000000LL + (long long)ts.tv_nsec,
                     (int)getpid(), (unsigned long)pthread_self(), ev, extra);
        if (n > 0 && write(tr_fd, line, (size_t)n) < 0) {
            /* tracing must never break the program under test */
        }
    }
    pthread_mutex_unlock(&tr_mu);
}

/* --------------------------------------------------------------- channels */

struct slot {
    int   used;
    int   fd;
    pid_t pid;
};

struct chan {
    int             used;
    int             chid;
    int             lfd;
    struct slot     slot[MAX_CHAN_CONNS];
    char            name[128];
    pthread_mutex_t mu;
};

static struct chan chans[MAX_CHANS];
static int next_chid = 1;
static pthread_mutex_t chans_mu = PTHREAD_MUTEX_INITIALIZER;

/* An rcvid identifies one received message, not the connection it arrived on,
 * exactly as in QNX: the server must reply to it once, and the connection stays
 * open for the client's next request. */
#define MAX_PEND 512
struct pend {
    int used;
    int fd;
    int chid;
};
static struct pend pends[MAX_PEND];
static pthread_mutex_t pend_mu = PTHREAD_MUTEX_INITIALIZER;

static int pend_alloc(int fd, int chid)
{
    int i;
    pthread_mutex_lock(&pend_mu);
    for (i = 0; i < MAX_PEND; i++) {
        if (!pends[i].used) {
            pends[i].used = 1;
            pends[i].fd = fd;
            pends[i].chid = chid;
            pthread_mutex_unlock(&pend_mu);
            return i;
        }
    }
    pthread_mutex_unlock(&pend_mu);
    return -1;
}

static int pend_take(int rcvid, int *fd, int *chid)
{
    int i = rcvid - 1;
    if (i < 0 || i >= MAX_PEND) {
        errno = ESRCH;
        return -1;
    }
    pthread_mutex_lock(&pend_mu);
    if (!pends[i].used) {
        pthread_mutex_unlock(&pend_mu);
        errno = ESRCH;
        return -1;
    }
    *fd = pends[i].fd;
    *chid = pends[i].chid;
    pends[i].used = 0;
    pthread_mutex_unlock(&pend_mu);
    return 0;
}

static struct chan *find_chan(int chid)
{
    int i;
    for (i = 0; i < MAX_CHANS; i++)
        if (chans[i].used && chans[i].chid == chid)
            return &chans[i];
    return NULL;
}

int ChannelCreate(unsigned flags)
{
    struct chan *c;
    struct sockaddr_un sa;
    char path[256];
    int i, fd;

    (void)flags;
    pthread_mutex_lock(&chans_mu);
    for (i = 0; i < MAX_CHANS; i++)
        if (!chans[i].used)
            break;
    if (i == MAX_CHANS) {
        pthread_mutex_unlock(&chans_mu);
        errno = ENOMEM;
        return -1;
    }
    c = &chans[i];
    memset(c, 0, sizeof *c);
    pthread_mutex_init(&c->mu, NULL);
    c->chid = next_chid++;

    snprintf(path, sizeof path, "%s/ch/%d.%d.sock", qnxc_root(), (int)getpid(), c->chid);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        goto fail;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof sa.sun_path) {
        close(fd);
        errno = ENAMETOOLONG;
        goto fail;
    }
    memcpy(sa.sun_path, path, strlen(path));
    unlink(path);
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(fd, 64) < 0) {
        close(fd);
        goto fail;
    }
    c->lfd = fd;
    c->used = 1;
    pthread_mutex_unlock(&chans_mu);
    trace_ev("chan.create", ",\"chid\":%d", c->chid);
    return c->chid;

fail:
    c->used = 0;
    pthread_mutex_unlock(&chans_mu);
    errno = EIO;
    return -1;
}

/* ------------------------------------------------------------------ conns */

struct conn {
    int             used;
    int             fd;
    pid_t           peer_pid;
    int             peer_chid;
    pthread_mutex_t mu;
};

static struct conn conns[MAX_CONNS];
static pthread_mutex_t conns_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t seq_counter;

static uint64_t next_seq(void)
{
    return __atomic_add_fetch(&seq_counter, 1, __ATOMIC_RELAXED);
}

int ConnectAttach(uint32_t nd, pid_t pid, int chid, unsigned index, int flags)
{
    struct sockaddr_un sa;
    char path[256];
    int fd, i, coid;

    (void)nd;
    (void)index;
    (void)flags;

    snprintf(path, sizeof path, "%s/ch/%d.%d.sock", qnxc_root(), (int)pid, chid);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof sa.sun_path) {
        close(fd);
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(sa.sun_path, path, strlen(path));
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        int e = errno;
        close(fd);
        errno = (e == ENOENT || e == ECONNREFUSED) ? ESRCH : e;
        return -1;
    }

    pthread_mutex_lock(&conns_mu);
    for (i = 0; i < MAX_CONNS; i++)
        if (!conns[i].used)
            break;
    if (i == MAX_CONNS) {
        pthread_mutex_unlock(&conns_mu);
        close(fd);
        errno = EMFILE;
        return -1;
    }
    conns[i].used = 1;
    conns[i].fd = fd;
    conns[i].peer_pid = pid;
    conns[i].peer_chid = chid;
    pthread_mutex_init(&conns[i].mu, NULL);
    coid = i + 1;
    pthread_mutex_unlock(&conns_mu);

    trace_ev("connect", ",\"coid\":%d,\"peer_pid\":%d,\"peer_chid\":%d",
             coid, (int)pid, chid);
    return coid;
}

int ConnectDetach(int coid)
{
    struct conn *c;

    if (coid < 1 || coid > MAX_CONNS || !conns[coid - 1].used) {
        errno = EBADF;
        return -1;
    }
    c = &conns[coid - 1];
    pthread_mutex_lock(&c->mu);
    close(c->fd);
    c->used = 0;
    pthread_mutex_unlock(&c->mu);
    trace_ev("disconnect", ",\"coid\":%d", coid);
    return 0;
}

/* -------------------------------------------------------------------- io */

static int write_all(int fd, const void *buf, size_t n)
{
    const char *p = buf;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

/* returns 1 on success, 0 on clean EOF, -1 on error */
static int read_all(int fd, void *buf, size_t n)
{
    char *p = buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r == 0)
            return 0;
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += r;
        n -= (size_t)r;
    }
    return 1;
}

/* ------------------------------------------------------------ timeouts */

static __thread uint64_t tls_timeout_ns;
static __thread int tls_timeout_flags;

int TimerTimeout(clockid_t id, int flags, const struct sigevent *notify,
                 const uint64_t *ntimeout, uint64_t *otimeout)
{
    (void)id;
    (void)notify;
    if (otimeout)
        *otimeout = tls_timeout_ns;
    tls_timeout_ns = (ntimeout && (flags & (_NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY |
                                            _NTO_TIMEOUT_RECEIVE))) ? *ntimeout : 0;
    tls_timeout_flags = tls_timeout_ns ? flags : 0;
    trace_ev("timer.set", ",\"flags\":%d,\"ns\":%llu", flags,
             (unsigned long long)tls_timeout_ns);
    return 0;
}

int SchedSet(pid_t pid, int tid, int policy, const struct sched_param *param)
{
    trace_ev("sched.set", ",\"policy\":%d,\"prio\":%d", policy,
             param ? param->sched_priority : -1);
    (void)pid;
    (void)tid;
    return 0;
}

/* ------------------------------------------------------------------ send */

static long send_wait(struct conn *c, const void *smsg, size_t sbytes,
                      void *rmsg, size_t rbytes, const char *site, int coid)
{
    struct fhdr h, rh;
    char *buf;
    uint32_t n;
    int use_timeout = 0;
    long long timeout_ns = 0;

    h.magic = QNXC_MAGIC;
    h.kind = K_MSG;
    h.seq = next_seq();
    h.status = 0;
    h.len = (uint32_t)sbytes;
    h.from_pid = (uint32_t)getpid();

    trace_ev("send.start", ",\"coid\":%d,\"seq\":%llu,\"nbytes\":%zu,\"at\":\"%s\"",
             coid, (unsigned long long)h.seq, sbytes, site);

    if (write_all(c->fd, &h, sizeof h) < 0 ||
        (sbytes && write_all(c->fd, smsg, sbytes) < 0)) {
        trace_ev("send.fail", ",\"coid\":%d,\"err\":\"%s\"", coid, "ESRCH");
        errno = ESRCH;
        return -1;
    }

    if (tls_timeout_ns && (tls_timeout_flags & (_NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY))) {
        use_timeout = 1;
        timeout_ns = (long long)tls_timeout_ns;
        tls_timeout_ns = 0;
        tls_timeout_flags = 0;
    }
    if (use_timeout) {
        struct pollfd p;
        int r;
        p.fd = c->fd;
        p.events = POLLIN;
        p.revents = 0;
        r = poll(&p, 1, (int)((timeout_ns + 999999) / 1000000));
        if (r == 0) {
            trace_ev("send.timeout", ",\"coid\":%d,\"err\":\"ETIMEDOUT\"", coid);
            errno = ETIMEDOUT;
            return -1;
        }
        if (r < 0 && errno != EINTR) {
            trace_ev("send.fail", ",\"coid\":%d,\"err\":\"%s\"", coid, "EIO");
            errno = EIO;
            return -1;
        }
    }

    if (read_all(c->fd, &rh, sizeof rh) != 1 || rh.magic != QNXC_MAGIC) {
        trace_ev("send.fail", ",\"coid\":%d,\"err\":\"%s\"", coid, "ESRCH");
        errno = ESRCH;
        return -1;
    }
    n = rh.len;
    buf = malloc(n ? n : 1);
    if (!buf) {
        errno = ENOMEM;
        return -1;
    }
    if (n && read_all(c->fd, buf, n) != 1) {
        free(buf);
        errno = ESRCH;
        return -1;
    }
    if (rmsg && n)
        memcpy(rmsg, buf, n < rbytes ? n : rbytes);
    free(buf);

    if (rh.kind == K_ERR) {
        trace_ev("send.error", ",\"coid\":%d,\"err\":%d", coid, (int)rh.status);
        errno = (int)rh.status;
        return -1;
    }
    trace_ev("send.end", ",\"coid\":%d,\"status\":%ld", coid, (long)rh.status);
    return (long)rh.status;
}

long qnxc_msg_send(const char *file, int line, int coid, const void *smsg,
                   size_t sbytes, void *rmsg, size_t rbytes)
{
    struct conn *c;
    char site[192];
    long rc;

    if (coid < 1 || coid > MAX_CONNS || !conns[coid - 1].used) {
        errno = EBADF;
        return -1;
    }
    c = &conns[coid - 1];
    snprintf(site, sizeof site, "%s:%d", file, line);
    pthread_mutex_lock(&c->mu);
    rc = send_wait(c, smsg, sbytes, rmsg, rbytes, site, coid);
    pthread_mutex_unlock(&c->mu);
    return rc;
}

/* --------------------------------------------------------------- receive */

static int free_slot(struct chan *c)
{
    int i;
    for (i = 0; i < MAX_CHAN_CONNS; i++)
        if (!c->slot[i].used)
            return i;
    return -1;
}

rcvid_t qnxc_msg_receive(const char *file, int line, int chid, void *msg,
                         size_t bytes, struct _msg_info *info)
{
    struct chan *c;
    char site[192];

    c = find_chan(chid);
    if (!c) {
        errno = EBADF;
        return -1;
    }
    snprintf(site, sizeof site, "%s:%d", file, line);
    pthread_mutex_lock(&c->mu);

    for (;;) {
        struct pollfd pf[1 + MAX_CHAN_CONNS];
        int idx[1 + MAX_CHAN_CONNS];
        int n = 0, i, r, tmo = -1;

        pf[n].fd = c->lfd;
        pf[n].events = POLLIN;
        pf[n].revents = 0;
        idx[n] = -1;
        n++;
        for (i = 0; i < MAX_CHAN_CONNS; i++) {
            if (c->slot[i].used) {
                pf[n].fd = c->slot[i].fd;
                pf[n].events = POLLIN;
                pf[n].revents = 0;
                idx[n] = i;
                n++;
            }
        }
        if (tls_timeout_ns && (tls_timeout_flags & _NTO_TIMEOUT_RECEIVE)) {
            tmo = (int)((tls_timeout_ns + 999999) / 1000000);
            tls_timeout_ns = 0;
            tls_timeout_flags = 0;
        }
        trace_ev("recv.wait", ",\"chid\":%d,\"at\":\"%s\"", chid, site);

        r = poll(pf, (nfds_t)n, tmo);
        if (r == 0) {
            trace_ev("recv.timeout", ",\"chid\":%d,\"err\":\"ETIMEDOUT\"", chid);
            pthread_mutex_unlock(&c->mu);
            errno = ETIMEDOUT;
            return -1;
        }
        if (r < 0) {
            if (errno == EINTR)
                continue;
            pthread_mutex_unlock(&c->mu);
            return -1;
        }
        if (pf[0].revents & POLLIN) {
            int fd = accept(c->lfd, NULL, NULL);
            if (fd >= 0) {
                int s = free_slot(c);
                if (s < 0) {
                    close(fd);
                } else {
                    c->slot[s].used = 1;
                    c->slot[s].fd = fd;
                    c->slot[s].pid = 0;
                }
            }
            continue;
        }
        for (i = 1; i < n; i++) {
            struct fhdr h;
            char *buf;
            int s, got;
            rcvid_t rv;

            if (!(pf[i].revents & (POLLIN | POLLHUP | POLLERR)))
                continue;
            s = idx[i];
            got = read_all(c->slot[s].fd, &h, sizeof h);
            if (got != 1) {
                close(c->slot[s].fd);
                c->slot[s].used = 0;
                continue;
            }
            buf = malloc(h.len ? h.len : 1);
            if (!buf) {
                pthread_mutex_unlock(&c->mu);
                errno = ENOMEM;
                return -1;
            }
            if (h.len && read_all(c->slot[s].fd, buf, h.len) != 1) {
                free(buf);
                close(c->slot[s].fd);
                c->slot[s].used = 0;
                continue;
            }
            if (msg && h.len)
                memcpy(msg, buf, h.len < bytes ? h.len : bytes);
            free(buf);

            {
                int pi = pend_alloc(c->slot[s].fd, chid);
                if (pi < 0) {
                    free(buf);
                    pthread_mutex_unlock(&c->mu);
                    errno = ENOMEM;
                    return -1;
                }
                rv = (rcvid_t)(pi + 1);
            }
            trace_ev("recv.msg",
                     ",\"chid\":%d,\"rcvid\":%d,\"from_pid\":%d,\"seq\":%llu,"
                     "\"nbytes\":%u,\"at\":\"%s\"",
                     chid, (int)rv, (int)h.from_pid, (unsigned long long)h.seq,
                     h.len, site);
            if (info) {
                memset(info, 0, sizeof *info);
                info->pid = (pid_t)h.from_pid;
                info->chid = chid;
                info->msglen = h.len;
            }
            pthread_mutex_unlock(&c->mu);
            return rv;
        }
    }
}

/* ---------------------------------------------------------------- reply */

static int do_reply(rcvid_t rcvid, long status, const void *msg, size_t bytes,
                    unsigned kind, const char *site)
{
    struct fhdr h;
    int fd = -1, chid = -1;

    if (pend_take((int)rcvid, &fd, &chid) < 0)
        return -1;

    h.magic = QNXC_MAGIC;
    h.kind = kind;
    h.seq = 0;
    h.status = status;
    h.len = (uint32_t)bytes;
    h.from_pid = (uint32_t)getpid();
    if (write_all(fd, &h, sizeof h) < 0 ||
        (bytes && write_all(fd, msg, bytes) < 0)) {
        trace_ev(kind == K_ERR ? "error.fail" : "reply.fail",
                 ",\"rcvid\":%d,\"at\":\"%s\"", (int)rcvid, site);
        errno = ESRCH;
        return -1;
    }

    trace_ev(kind == K_ERR ? "error" : "reply",
             ",\"rcvid\":%d,\"status\":%ld,\"at\":\"%s\"", (int)rcvid, status, site);
    return 0;
}

int qnxc_msg_reply(const char *file, int line, rcvid_t rcvid, long status,
                   const void *msg, size_t bytes)
{
    char site[192];
    snprintf(site, sizeof site, "%s:%d", file, line);
    return do_reply(rcvid, status, msg, bytes, K_REPLY, site);
}

int qnxc_msg_error(const char *file, int line, rcvid_t rcvid, int error)
{
    char site[192];
    snprintf(site, sizeof site, "%s:%d", file, line);
    return do_reply(rcvid, error, NULL, 0, K_ERR, site);
}

/* ------------------------------------------------------------------ names */

static void hex_encode(const char *in, char *out, size_t outsz)
{
    static const char hexd[] = "0123456789abcdef";
    size_t i, j = 0;
    for (i = 0; in[i] && j + 2 < outsz; i++) {
        out[j++] = hexd[((unsigned char)in[i]) >> 4];
        out[j++] = hexd[((unsigned char)in[i]) & 0xf];
    }
    out[j] = '\0';
}

name_attach_t *name_attach(dispatch_t *dpp, const char *name, unsigned flags)
{
    name_attach_t *a;
    char hex[600], path[700], tmp[740];
    int chid, fd;

    (void)flags;
    chid = ChannelCreate(0);
    if (chid == -1)
        return NULL;

    hex_encode(name, hex, sizeof hex);
    snprintf(path, sizeof path, "%s/name/%s", qnxc_root(), hex);
    snprintf(tmp, sizeof tmp, "%s.%d.tmp", path, (int)getpid());
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        char body[64];
        int n = snprintf(body, sizeof body, "%d %d\n", (int)getpid(), chid);
        if (write(fd, body, (size_t)n) < 0) {
            /* ignore: the client will fail to find the name, which is visible */
        }
        close(fd);
        rename(tmp, path);
    }

    pthread_mutex_lock(&chans_mu);
    {
        struct chan *c = find_chan(chid);
        if (c)
            snprintf(c->name, sizeof c->name, "%s", name);
    }
    pthread_mutex_unlock(&chans_mu);

    a = calloc(1, sizeof *a);
    if (!a) {
        errno = ENOMEM;
        return NULL;
    }
    a->dpp = dpp;
    a->chid = chid;
    a->coid = -1;
    trace_ev("name.attach", ",\"name\":\"%s\",\"chid\":%d", name, chid);
    return a;
}

int name_detach(name_attach_t *attach, unsigned flags)
{
    int chid;

    (void)flags;
    if (!attach) {
        errno = EINVAL;
        return -1;
    }
    chid = attach->chid;
    pthread_mutex_lock(&chans_mu);
    {
        struct chan *c = find_chan(chid);
        if (c) {
            if (c->name[0]) {
                char hex[600], path[700];
                hex_encode(c->name, hex, sizeof hex);
                snprintf(path, sizeof path, "%s/name/%s", qnxc_root(), hex);
                unlink(path);
            }
            c->used = 0;
            if (c->lfd >= 0)
                close(c->lfd);
        }
    }
    pthread_mutex_unlock(&chans_mu);
    free(attach);
    trace_ev("name.detach", ",\"chid\":%d", chid);
    return 0;
}

int name_open(const char *name, int flags)
{
    char hex[600], path[700], body[64];
    int fd, n, pid = 0, chid = 0;

    (void)flags;
    hex_encode(name, hex, sizeof hex);
    snprintf(path, sizeof path, "%s/name/%s", qnxc_root(), hex);
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        errno = ESRCH;
        return -1;
    }
    n = (int)read(fd, body, sizeof body - 1);
    close(fd);
    if (n <= 0) {
        errno = ESRCH;
        return -1;
    }
    body[n] = '\0';
    if (sscanf(body, "%d %d", &pid, &chid) != 2) {
        errno = ESRCH;
        return -1;
    }
    {
        int coid = ConnectAttach(ND_LOCAL_NODE, (pid_t)pid, chid, 0, 0);
        if (coid != -1)
            trace_ev("name.open", ",\"name\":\"%s\",\"coid\":%d", name, coid);
        return coid;
    }
}

int name_close(int coid)
{
    return ConnectDetach(coid);
}
