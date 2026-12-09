# qnxc

Run QNX message-passing code on the host, and see where it hangs.

`qnxc` runs a QNX message-passing server and its clients as real processes on Linux,
and reports every request that never gets a reply: which process sent it, which
`MsgReceive` received it, which site answered every other message, and which hop is
stuck behind it.

It implements the raw message-passing subset: `ChannelCreate`, `ConnectAttach`,
`ConnectDetach`, `name_attach`, `name_open`, `name_close`, `MsgSend`, `MsgReceive`,
`MsgReply`, `MsgError`, `TimerTimeout` (send and receive timeouts) and `SchedSet`.
It does **not** provide pulses or `sigevent` delivery, the dispatch layer
(`dispatch_create`, `resmgr_attach`, `dispatch_block`), the resource manager framework,
receive thread pools, interrupt handling, or priorities. A server that uses any of
those will not compile against qnxc as it stands; the limits section says the same.

```
$ ./cli/qnxc run examples/chain --config leak.json

  act        pid 1197    RECEIVE-waiting  chid 1 at act.c:32
  ctrl       pid 1198    REPLY-blocked    ctrl.c:45 -> act chid 1
  run        pid 1199    REPLY-blocked    run.c:33 -> ctrl chid 1

VERDICT  HANG  2 requests never got a reply

  run (1199) sent 8 bytes to ctrl chid 1 at run.c:33
  ctrl never came back to MsgReceive: it is itself blocked in a send at ctrl.c:45,
  waiting on act chid 1.

  ctrl (1198) sent 8 bytes to act chid 1 at ctrl.c:45
  act received it at act.c:32 and never replied.
  act replied to 1 earlier message received at that same site, so one path skips
  the reply.
```

## Why

On a QNX target, a reply leak has no symptom of its own. The server loops back to
`MsgReceive` as if nothing happened, the client stops, and nothing in `slog2` names
the request that was dropped. Finding it means building an image, booting a target,
adding prints and guessing which branch skipped the reply.

`qnxc` reproduces the hang on your own machine in under a second, on the same source
you will build with `qcc`, and points at the two lines that matter: the send and the
receive that never answered.

## Quickstart

```
make                                   # builds lib/libqnxc.so and the examples
./cli/qnxc init examples/pump          # write a starter qnxc.json from the sources
./cli/qnxc run examples/pump           # a clean run
./cli/qnxc run examples/pump --config leak.json
./cli/qnxc run examples/chain --config leak.json
./cli/qnxc run examples/pump --config timeout.json
./cli/qnxc run examples/chain --view   # live wait-for graph while it runs
./cli/qnxc run examples/chain --serve  # the same graph in a browser
./cli/qnxc export <run-dir> graph.svg  # or graph.html: one file, no script
make test
```

`qnxc run` exits 0 when every request was answered, 1 when a request was never
answered or a send timed out, so it drops into CI unchanged.

## From your sources to a verdict

Ten lines, starting from a directory of QNX programs that you already build:

```
cd your-qnx-project                       # your server and client sources
make                                      # build them the way you always do
/path/to/qnxc/cli/qnxc init .             # writes qnxc.json from the *.c here
$EDITOR qnxc.json                         # daemon, delay_ms, arguments
/path/to/qnxc/cli/qnxc run .              # exit 0 clean, 1 for a hang
/path/to/qnxc/cli/qnxc run . --config alt.json
/path/to/qnxc/cli/qnxc run . --serve      # wait-for graph in a browser
/path/to/qnxc/cli/qnxc export <run-dir> graph.svg
/path/to/qnxc/cli/qnxc report <run-dir>   # re-render any finished run
echo $?                                   # 0 or 1, straight into CI
```

`qnxc init` reads the `*.c` in the directory and sorts them by what they call: a
program that calls `name_attach` is a server and starts first, a program that only
calls `MsgSend` or `name_open` is a client and starts last with a 200 ms delay. It
does not read your build system and it cannot know your startup order, so treat the
file it writes as a starting point: add `"daemon": true` to a server that never
exits, raise `delay_ms` for a slow one, pass arguments in `cmd`. `--force`
overwrites an existing `qnxc.json`.

## What it reports

| state | meaning |
|---|---|
| `REPLY-blocked` | the process sent a message and is waiting for its reply |
| `RECEIVE-waiting` | the process is blocked in `MsgReceive`, waiting for work |
| `HANDLING` | the process received a message and has not replied yet |
| `exited` | the process is gone, with its exit status |

For each request that never got a reply, qnxc says whether it was received at all,
at which `file:line`, whether that same receive site answered other messages (so a
branch skipped the reply), and, when the stuck process is itself waiting on a
further hop, where that hop is blocked.

## How it works

```
include/sys/neutrino.h   our own declarations of the QNX calls, host build only
src/shim.c               libqnxc.so: the calls, over AF_UNIX sockets
cli/qnxc                 the runner, the trace reader and the report
examples/pump            one server, one client
examples/chain           act <- ctrl <- run, three processes, two hops
```

- `ChannelCreate` creates a listening socket under the run directory;
  `ConnectAttach` and `name_open` connect to it; `name_attach` publishes the
  `pid`/`chid` pair the way a name server would.
- `MsgSend` writes one framed request and blocks on the reply, returning the
  status given to `MsgReply`, or -1 with `errno` after `MsgError`.
- `MsgReceive` returns an `rcvid` that identifies that one message, as in QNX, and
  the connection stays open for the client's next request. Reply to an `rcvid`
  once, or the sender stays blocked.
- Every call appends a record with its `file:line` to `<run>/trace/<pid>.jsonl`.
  The CLI reads those records and builds the wait-for graph; nothing is
  reconstructed by guesswork.

A run directory holds `run.json`, `logs/<proc>.log`, `trace/`, and the sockets.
`qnxc report <run-dir>` re-renders a finished run from the same records.

### The trace record

```json
{"t":1796846747714928111,"pid":1087,"tid":140717365507904,"ev":"recv.msg",
 "chid":1,"rcvid":65537,"from_pid":1088,"seq":1,"nbytes":8,"at":"pumpd.c:54"}
```

Events: `chan.create`, `name.attach`, `name.open`, `connect`, `send.start`,
`send.end`, `send.timeout`, `send.error`, `send.fail`, `recv.wait`, `recv.msg`,
`reply`, `error`, `timer.set`, `sched.set`, `disconnect`.

## Writing a program set

`qnxc.json` in the directory you run:

```json
{ "run": { "timeout_ms": 4000 },
  "procs": [
    { "name": "act",  "cmd": ["./act"], "daemon": true },
    { "name": "ctrl", "cmd": ["./ctrl"], "daemon": true, "delay_ms": 100 },
    { "name": "run",  "cmd": ["./run", "3"], "delay_ms": 200 }
  ] }
```

Processes are started in order with `QNXC_ROOT` pointing at the run directory.
The run ends when every non-`daemon` process exits; daemons are then stopped.

`qnxc init <dir>` writes that file for you from the `*.c` in the directory, then
you edit it. The two examples keep hand-written configs because they carry the
fault switches: `leak.json` starts `act` with `--leak-above`, `timeout.json` sets
a send timeout, `peergone.json` never starts the server.

## Building for QNX 8.0

The sources are ordinary QNX sources: they include `<sys/neutrino.h>` and call the
real calls. On the host, `-Iinclude` supplies qnxc's declarations instead; on a
QNX target the real header is used and none of qnxc's headers are seen.

```
source ~/qnx800/qnxsdp-env.sh
make -f Makefile.qnx          # in examples/pump or examples/chain
```

QNX SDP 8.0, target x86_64, toolchain `qcc -Vgcc_ntox86_64`, from the QNX 8.0
`qnxsdp-env.sh` environment.

**What was tested where.** Everything in this repository was built and run on
Linux (Ubuntu 22.04, gcc 11.4) with the host shim. The QNX build path above is
provided but was **not** run in this environment: QNX SDP 8.0 is licensed per
machine and no QNX runtime was available. No result in this repository comes from
a QNX target, and qnxc makes no claim about how anything performs on QNX.

## In CI

`qnxc run` exits 0 when every request was answered and 1 when one was not, so one
step is the whole integration:

```yaml
name: message flow
on: [push, pull_request]
jobs:
  qnxc:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v4
      - run: make
      - run: ./cli/qnxc run examples/chain --config leak.json --no-color
```

That step fails on a reply leak, a send timeout, a failed send or a program that
exits non-zero, and prints the `file:line` of the receive that never answered.
Point the last line at your own directory and config; drop `--no-color` when a
human reads the log.

## Limits

- One thread may receive on a channel at a time; one send may be outstanding per
  connection. Servers that need a receive pool or overlapping sends are out of
  scope.
- No pulses, no `sigevent` timers beyond the `TimerTimeout` send/receive timeout,
  no resource manager framework, no interrupt handling, no priorities, no
  cross-node connections. `SchedSet` is recorded and otherwise ignored.
- It does not emulate QNX timing or scheduling. It is a development harness for
  message-flow defects, not a simulator, and it will not tell you whether your
  deadlines are met.
- The name registry is a file per name, not a name server: no `name_locate`
  queries, no global node.

## The corpus

`corpus/chronoshield` holds four QNX programs from another project, unchanged,
with a `qnxc.json` that runs them: 94 sends, all replied. It is there as real
code rather than a toy, and running it is what exposed two gaps in the shim, a
missing `EOK` and a `SchedSet` that takes four arguments, both now implemented.
It did not expose a defect in that code's message flow, and nothing here is a
claim that there is one.

## The QNX connection

The API implemented is QNX's, and its semantics follow the QNX SDP 8.0 C library
reference:

- MsgSend, MsgSend_r: https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html
- MsgReceive: https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html
- MsgReply: https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html
- MsgError: https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgerror.html

The defect qnxc reports is the one those pages describe: a message that is received
must eventually be replied to, "to allow the sending thread(s) to continue
execution".

## Licence

Apache License 2.0. See `LICENSE`. No QNX source, headers, images or binaries are
included; the declarations in `include/` are qnxc's own.
