/* ctrl - the middle hop: a server to the caller, a client to act. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#define CTRL_NAME "chain/ctrl"
#define ACT_NAME  "chain/act"

typedef struct { int op; int value; } ctrl_req;
typedef struct { int applied; } ctrl_rsp;
typedef struct { int op; int value; } act_req;
typedef struct { int applied; } act_rsp;

int main(void)
{
    name_attach_t *att;
    int act = -1;

    att = name_attach(NULL, CTRL_NAME, 0);
    if (!att) { perror("name_attach"); return 1; }
    printf("ctrl: listening on %s (pid %d)\n", CTRL_NAME, (int)getpid());
    fflush(stdout);

    for (;;) {
        ctrl_req req;
        ctrl_rsp rsp;
        act_req areq;
        act_rsp arsp;
        rcvid_t rcvid = MsgReceive(att->chid, &req, sizeof req, NULL);
        if (rcvid == -1) break;

        if (act == -1) {
            int tries;
            for (tries = 0; tries < 100 && act == -1; tries++) {
                act = name_open(ACT_NAME, 0);
                if (act == -1)
                    usleep(10000);
            }
            if (act == -1) { MsgError(rcvid, ESRCH); continue; }
        }
        memset(&areq, 0, sizeof areq);
        memset(&arsp, 0, sizeof arsp);
        areq.op = req.op;
        areq.value = req.value;
        /* forward downstream first, then answer upstream */
        if (MsgSend(act, &areq, sizeof areq, &arsp, sizeof arsp) == -1) {
            MsgError(rcvid, errno);
            continue;
        }
        rsp.applied = arsp.applied;
        MsgReply(rcvid, 0, &rsp, sizeof rsp);
    }
    name_detach(att, 0);
    return 0;
}
