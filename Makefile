# qnxc - build the host shim and the examples.
CC      ?= cc
CFLAGS  ?= -O2 -g -Wall -Wextra
LDLIBS  ?= -lpthread

all: lib examples

lib: lib/libqnxc.so

lib/libqnxc.so: src/shim.c include/sys/neutrino.h include/sys/dispatch.h include/sys/netmgr.h
	@mkdir -p lib
	$(CC) $(CFLAGS) -fPIC -shared -Iinclude -o $@ src/shim.c $(LDLIBS)

examples: lib/libqnxc.so
	$(MAKE) -C examples/pump
	$(MAKE) -C examples/chain

test: all
	python3 tests/test_qnxc.py

clean:
	rm -rf lib
	$(MAKE) -C examples/pump clean
	$(MAKE) -C examples/chain clean

.PHONY: all lib examples test clean
