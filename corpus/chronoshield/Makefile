# ChronoShield RT's own QNX target programs, built for the host through qnxc's shim.
# Same sources as the QNX build in its own Makefile (qcc -Vgcc_ntox86_64).
QNXC    ?= ../..
CFLAGS  += -O2 -g -Wall -Wextra -I$(QNXC)/include
LDFLAGS += -L$(QNXC)/lib -lqnxc -lpthread -Wl,-rpath,$(abspath $(QNXC)/lib)
BINS     = cslog sensor controller actuator

all: $(BINS)
%: %.c cs_common.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)
clean:
	rm -f $(BINS)
.PHONY: all clean
