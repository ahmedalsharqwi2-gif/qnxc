# Design notes

## The claim

A request that is received and never replied to blocks its sender forever, and on a
target nothing reports it. qnxc makes that visible: it runs the same sources on the
host and names the receive site that did not answer.

## Transport

One AF_UNIX stream socket per connection. A channel is a listening socket at
`<run>/ch/<server-pid>.<chid>.sock`. `ConnectAttach` and `name_open` connect to it;
`name_attach` writes `<run>/name/<hex of the name>` containing the server's pid and
chid, which is the minimum a client needs to find a channel the way `name_open`
does.

A message frame is a fixed header and a payload:

```
uint32 magic ("QNXC") | uint32 kind (1 msg, 2 reply, 3 error)
uint64 seq           | int64  status
uint32 len           | uint32 from_pid
```

## rcvid

An `rcvid` identifies one received message, not the connection. `MsgReceive`
allocates a pending entry, returns its index plus one, and the entry holds the
connection to reply on. `MsgReply` and `MsgError` consume it. This is what makes a
missed reply a permanent block rather than a lost byte: the sender is waiting on a
reply that will never be written, and the server is already back in `MsgReceive`.

## Why file:line in the trace

The trace is the evidence. Recording the caller's `__FILE__` and `__LINE__` at each
`MsgSend`/`MsgReceive`/`MsgReply` means the report can name the two lines that
matter without a debugger, a core file, or a rebuilt binary with symbols stripped
differently. The macro that captures it lives in `include/sys/neutrino.h` and is
compiled out on QNX, where the real header is used instead.

## Diagnosis

For every send with no terminal event at the end of the run:

1. If a `recv.msg` carries the same `seq` from the same pid, the message was
   received. If that `rcvid` has no `reply`/`error`, it is a **reply leak** at that
   receive site. Count the replies at the same site: if there are any, one branch
   skips the reply.
2. If there is no `recv.msg` and the peer has an outstanding send of its own, the
   peer never returned to `MsgReceive`: report the **next hop** and where it is
   blocked. This is what turns a two-hop hang into a chain instead of two unrelated
   symptoms.
3. If the peer has no channel, it never called `ChannelCreate`/`name_attach`.
4. Otherwise the message was queued and never taken.

A send that ended in `send.timeout` is a timeout, not a hang: the client's
`TimerTimeout` fired and it knows why it failed.

## What was deliberately left out

Pulses, `sigevent` timers other than the `TimerTimeout` send/receive timeout, the
resource manager framework, interrupt handling, priorities, and cross-node
connections. Each would add surface without strengthening the one claim this tool
makes.
