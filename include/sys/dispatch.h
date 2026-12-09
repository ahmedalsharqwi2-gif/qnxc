/* qnxc host shim - the name-space subset of <sys/dispatch.h>. */
#ifndef QNXC_SYS_DISPATCH_H
#define QNXC_SYS_DISPATCH_H

typedef struct dispatch_t dispatch_t;

typedef struct {
    dispatch_t *dpp;
    int         chid;
    int         rcvid;
    int         coid;
} name_attach_t;

#define NAME_FLAG_ATTACH_GLOBAL 0x01

name_attach_t *name_attach(dispatch_t *dpp, const char *name, unsigned flags);
int  name_detach(name_attach_t *attach, unsigned flags);
int  name_open(const char *name, int flags);
int  name_close(int coid);

#endif
