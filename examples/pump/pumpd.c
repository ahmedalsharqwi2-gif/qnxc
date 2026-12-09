/* pumpd - a small QNX message-passing server: one channel, two request types.
 *
 * Builds unchanged for QNX 8.0 with qcc (see Makefile.qnx) and on the host
 * with qnxc's shim (see Makefile). The protocol is a fixed-size request and
 * reply, the way most field devices on QNX are written.
 */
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

int main(int argc, char **argv)
{
    name_attach_t *att;
    int leak_after = -1;
    int stop_after = -1;
    int state = 40;
    int handled = 0;
    int i;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--leak-after") && i + 1 < argc)
            leak_after = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--stop-after") && i + 1 < argc)
            stop_after = atoi(argv[++i]);
    }

    att = name_attach(NULL, PUMP_NAME, 0);
    if (!att) {
        perror("name_attach");
        return 1;
    }
    printf("pumpd: listening on %s (chid %d, pid %d)\n", PUMP_NAME, att->chid, (int)getpid());
    fflush(stdout);

    for (;;) {
        pump_req req;
        pump_rsp rsp;
        rcvid_t rcvid = MsgReceive(att->chid, &req, sizeof req, NULL);

        if (rcvid == -1) {
            perror("MsgReceive");
            break;
        }
        memset(&rsp, 0, sizeof rsp);

        if (stop_after >= 0 && handled >= stop_after) {
            /* Fault for the demo: the server exits while a client is connected. */
            printf("pumpd: exiting after %d requests\n", handled);
            fflush(stdout);
            break;
        }

        switch (req.op) {
        case REQ_GET:
            rsp.ok = 1;
            rsp.value = state;
            MsgReply(rcvid, 0, &rsp, sizeof rsp);
            handled++;
            break;

        case REQ_SET:
            if (leak_after >= 0 && handled >= leak_after) {
                /* Fault for the demo: a handler that returns without replying.
                 * On a QNX target the client stays REPLY-blocked here forever,
                 * and nothing in the log says which request it was. */
                continue;
            }
            if (req.value < 0 || req.value > 100) {
                rsp.ok = 0;
                rsp.value = state;
                MsgReply(rcvid, 0, &rsp, sizeof rsp);
                break;
            }
            state = req.value;
            rsp.ok = 1;
            rsp.value = state;
            MsgReply(rcvid, 0, &rsp, sizeof rsp);
            handled++;
            break;

        default:
            MsgError(rcvid, EINVAL);
            break;
        }
    }
    name_detach(att, 0);
    return 0;
}
