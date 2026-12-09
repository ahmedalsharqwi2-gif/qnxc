/* run - the outside caller: three setpoints through ctrl, which forwards to act. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#define CTRL_NAME "chain/ctrl"

typedef struct { int op; int value; } ctrl_req;
typedef struct { int applied; } ctrl_rsp;

int main(int argc, char **argv)
{
    int coid, i, n = 3;
    int values[3] = { 10, 20, 250 };

    if (argc > 1) n = atoi(argv[1]);

    for (i = 0; i < 100; i++) {
        coid = name_open(CTRL_NAME, 0);
        if (coid != -1)
            break;
        usleep(10000);
    }
    if (coid == -1) { printf("run: cannot open %s\n", CTRL_NAME); return 1; }

    for (i = 0; i < n && i < 3; i++) {
        ctrl_req req;
        ctrl_rsp rsp;
        long rc;
        memset(&req, 0, sizeof req);
        memset(&rsp, 0, sizeof rsp);
        req.op = 1;
        req.value = values[i];
        rc = MsgSend(coid, &req, sizeof req, &rsp, sizeof rsp);
        if (rc == -1) {
            printf("run: setpoint %d failed: %s\n", req.value, strerror(errno));
            break;
        }
        printf("run: setpoint %d applied %d\n", req.value, rsp.applied);
        fflush(stdout);
    }
    name_close(coid);
    return 0;
}
