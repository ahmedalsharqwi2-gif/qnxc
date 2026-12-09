/* act - the last hop: applies a setpoint and replies. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#define ACT_NAME "chain/act"

typedef struct { int op; int value; } act_req;
typedef struct { int applied; } act_rsp;

int main(int argc, char **argv)
{
    name_attach_t *att;
    int leak_above = -1;
    int i;

    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--leak-above") && i + 1 < argc)
            leak_above = atoi(argv[++i]);

    att = name_attach(NULL, ACT_NAME, 0);
    if (!att) { perror("name_attach"); return 1; }
    printf("act: listening on %s (pid %d)\n", ACT_NAME, (int)getpid());
    fflush(stdout);

    for (;;) {
        act_req req;
        act_rsp rsp;
        rcvid_t rcvid = MsgReceive(att->chid, &req, sizeof req, NULL);
        if (rcvid == -1) break;

        if (leak_above >= 0 && req.value > leak_above) {
            /* Fault for the demo: an out-of-range setpoint drops out of the loop
             * without replying, so whoever sent it waits forever. */
            continue;
        }
        rsp.applied = req.value;
        MsgReply(rcvid, 0, &rsp, sizeof rsp);
    }
    name_detach(att, 0);
    return 0;
}
