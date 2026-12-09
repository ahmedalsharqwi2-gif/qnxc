# Host build through qnxc's shim (Linux). For the QNX build see Makefile.qnx.
QNXC    ?= ../..
CFLAGS  += -O2 -g -Wall -Wextra -I$(QNXC)/include
LDFLAGS += -L$(QNXC)/lib -lqnxc -lpthread -Wl,-rpath,$(abspath $(QNXC)/lib)

all: pumpd probe

pumpd: pumpd.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

probe: probe.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

clean:
	rm -f pumpd probe

.PHONY: all clean
