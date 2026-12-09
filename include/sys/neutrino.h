/* qnxc host shim - QNX Neutrino compatible declarations for building on Linux.
 *
 * This header is qnxc's own work: it declares the small subset of the QNX 8.0
 * message-passing API that qnxc implements on the host. It contains no text
 * copied from the QNX Software Development Platform, and it is only used when
 * building for the host. On a QNX target the real <sys/neutrino.h> is used and
 * none of this file is seen.
 */
#ifndef QNXC_SYS_NEUTRINO_H
#define QNXC_SYS_NEUTRINO_H

#include <stddef.h>
#include <stdint.h>
#include <sched.h>
#include <signal.h>
#include <sys/types.h>
#include <time.h>

/* QNX returns EOK (0) from the calls that report success this way. */
#ifndef EOK
#define EOK 0
#endif

typedef int32_t rcvid_t;
typedef int32_t coid_t;

struct _msg_info {
    pid_t    pid;
    int32_t  chid;
    int32_t  coid;
    int32_t  tid;
    uint32_t nd;
    uint32_t srcnd;
    uint64_t msglen;
    uint64_t srcmsglen;
    uint64_t reserved;
    int32_t  flags;
    int32_t  zero[2];
};

struct _pulse {
    uint16_t type;
    uint16_t subtype;
    int8_t   code;
    uint8_t  zero[3];
    union sigval value;
    int32_t  scoid;
};

/* TimerTimeout() flags, as in the QNX 8.0 C library reference. */
#define _NTO_TIMEOUT_SEND       0x01
#define _NTO_TIMEOUT_REPLY      0x02
#define _NTO_TIMEOUT_RECEIVE    0x03
#define _NTO_TIMEOUT_NANOSLEEP  0x04
#define _NTO_TIMEOUT_CONDVAR    0x05
#define _NTO_TIMEOUT_JOIN       0x06

/* ChannelCreate() flags */
#define _NTO_CHF_FIXED_PRIORITY 0x0001
#define _NTO_CHF_UNBLOCK        0x0002
#define _NTO_CHF_THREAD_DEATH   0x0004
#define _NTO_CHF_DISCONNECT     0x0008
#define _NTO_CHF_COID_DISCONNECT 0x0010

int  ChannelCreate(unsigned flags);
int  ConnectAttach(uint32_t nd, pid_t pid, int chid, unsigned index, int flags);
int  ConnectDetach(int coid);

long MsgSend(int coid, const void *smsg, size_t sbytes, void *rmsg, size_t rbytes);
rcvid_t MsgReceive(int chid, void *msg, size_t bytes, struct _msg_info *info);
int  MsgReply(rcvid_t rcvid, long status, const void *msg, size_t bytes);
int  MsgError(rcvid_t rcvid, int error);

int  TimerTimeout(clockid_t id, int flags, const struct sigevent *notify,
                  const uint64_t *ntimeout, uint64_t *otimeout);
int  SchedSet(pid_t pid, int tid, int policy, const struct sched_param *param);

/* qnxc call-site capture. Each of these forwards to the real implementation and
 * records the caller's file and line in the run trace, so a hang can be pointed
 * at the exact MsgReceive that never answered. Define QNXC_NO_SITE_MACROS to
 * call the plain functions instead. */
long    qnxc_msg_send(const char *file, int line, int coid, const void *smsg,
                      size_t sbytes, void *rmsg, size_t rbytes);
rcvid_t qnxc_msg_receive(const char *file, int line, int chid, void *msg,
                         size_t bytes, struct _msg_info *info);
int     qnxc_msg_reply(const char *file, int line, rcvid_t rcvid, long status,
                       const void *msg, size_t bytes);
int     qnxc_msg_error(const char *file, int line, rcvid_t rcvid, int error);

#ifndef QNXC_NO_SITE_MACROS
#define MsgSend(c, s, sb, r, rb)      qnxc_msg_send(__FILE__, __LINE__, (c), (s), (sb), (r), (rb))
#define MsgReceive(c, m, b, i)        qnxc_msg_receive(__FILE__, __LINE__, (c), (m), (b), (i))
#define MsgReply(rv, st, m, b)        qnxc_msg_reply(__FILE__, __LINE__, (rv), (st), (m), (b))
#define MsgError(rv, e)               qnxc_msg_error(__FILE__, __LINE__, (rv), (e))
#endif

#endif /* QNXC_SYS_NEUTRINO_H */
