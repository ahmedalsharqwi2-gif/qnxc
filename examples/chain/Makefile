QNXC    ?= ../..
CFLAGS  += -O2 -g -Wall -Wextra -I$(QNXC)/include
LDFLAGS += -L$(QNXC)/lib -lqnxc -lpthread -Wl,-rpath,$(abspath $(QNXC)/lib)
BINS     = act ctrl run

all: $(BINS)
%: %.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)
clean:
	rm -f $(BINS)
.PHONY: all clean
