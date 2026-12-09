/* probe - the client side: open the pump by name, read it, set it, read it back. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/dispatch.h>
#include <sys/neutrino.h>

#define PUMP_NAME "pump/valve"

enum { REQ_GET = 1, REQ_SET = 2 };

typedef struct {
    int op;
    int value;
} pump_req;

typedef struct {
    int ok;
    int value;
} pump_rsp;

static uint64_t g_timeout_ns;

static int ask(int coid, int op, int value)
{
    pump_req req;
    pump_rsp rsp;
    long rc;

    memset(&req, 0, sizeof req);
    memset(&rsp, 0, sizeof rsp);
    req.op = op;
    req.value = value;

    if (g_timeout_ns)
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY,
                     NULL, &g_timeout_ns, NULL);
    rc = MsgSend(coid, &req, sizeof req, &rsp, sizeof rsp);
    if (rc == -1) {
        printf("probe: request %d failed: %s\n", op, strerror(errno));
        return -1;
    }
    printf("probe: %s -> ok=%d value=%d\n",
           op == REQ_GET ? "get" : "set", rsp.ok, rsp.value);
    return rsp.value;
}

int main(int argc, char **argv)
{
    int coid;
    int i, n = 3;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--timeout-ms") && i + 1 < argc)
            g_timeout_ns = (uint64_t)atoll(argv[++i]) * 1000000ULL;
        else
            n = atoi(argv[i]);
    }

    for (i = 0; i < 200; i++) {
        coid = name_open(PUMP_NAME, 0);
        if (coid != -1)
            break;
        usleep(10000);
    }
    if (coid == -1) {
        printf("probe: cannot open %s: %s\n", PUMP_NAME, strerror(errno));
        return 1;
    }

    for (i = 0; i < n; i++) {
        if (ask(coid, REQ_GET, 0) < 0)
            break;
        if (ask(coid, REQ_SET, 50 + i) < 0)
            break;
        usleep(100000);
    }

    printf("probe: done\n");
    name_close(coid);
    return 0;
}
