/* qnxc host shim - node descriptors. Everything runs on one host, so there is
 * one node and ND_LOCAL_NODE is the only valid descriptor. */
#ifndef QNXC_SYS_NETMGR_H
#define QNXC_SYS_NETMGR_H

#define ND_LOCAL_NODE 0
#define ND_NODE_CMP(a, b) ((a) == (b))

#endif
