.POSIX:

PREFIX = /usr/local
CC = cc
CPPFLAGS = -D_GNU_SOURCE
CFLAGS = -std=c99 -pedantic -Wall -Wextra -O2
LDLIBS = -lX11

TESTCONFIG = -DCONFIG='"test/config.h"'

all: dwmblocks

dwmblocks: dwmblocks.c config.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ dwmblocks.c $(LDLIBS)

test/unit: test/unit.c dwmblocks.c test/config.h
	$(CC) $(CPPFLAGS) $(TESTCONFIG) $(CFLAGS) $(LDFLAGS) -o $@ test/unit.c $(LDLIBS)

test/dwmblocks: dwmblocks.c test/config.h
	$(CC) $(CPPFLAGS) $(TESTCONFIG) $(CFLAGS) $(LDFLAGS) -o $@ dwmblocks.c $(LDLIBS)

test/integration: test/integration.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ test/integration.c $(LDLIBS)

test: dwmblocks test/unit test/dwmblocks test/integration
	./test/unit
	./test/integration ./test/dwmblocks

clean:
	rm -f dwmblocks test/unit test/dwmblocks test/integration

install: dwmblocks
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	cp -f dwmblocks $(DESTDIR)$(PREFIX)/bin
	chmod 755 $(DESTDIR)$(PREFIX)/bin/dwmblocks

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/dwmblocks

.PHONY: all test clean install uninstall
