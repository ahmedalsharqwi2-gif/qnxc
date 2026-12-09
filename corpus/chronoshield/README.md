# ChronoShield RT target programs, running on the host

These are the four QNX target programs from ChronoShield RT, unchanged: `cslog`,
`sensor`, `controller`, `actuator` and their shared `cs_common.c` / `csevents.h`.
They were written for QNX 8.0 and build there with `qcc -Vgcc_ntox86_64`; here they are
built against qnxc's shim so the same message flow can be watched on a Linux host.

They are included as the real-code proof: qnxc was written against the QNX calls this
code uses, and pointing it at real QNX code is how the missing pieces were found. Two
came out of this build: `EOK` (QNX returns it from the calls that report success that
way) and the four-argument `SchedSet(pid, tid, policy, param)` signature.

```
make -C ../..            # the shim first
make                     # these four programs
../..//cli/qnxc run .    # runs cslog, actuator, controller and a 12 job sensor run
```

Expected on this host: 94 sends, all replied, clean. The programs are the entrant's own
work under the same Apache-2.0 licence as the rest of this repository.
