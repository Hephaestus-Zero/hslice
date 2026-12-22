CC       ?= cc
CFLAGS   ?= -O3 -Wall -Wextra -Werror
CPPFLAGS ?=
LDFLAGS  ?=
PREFIX   ?= /usr/local
BINDIR   ?= $(PREFIX)/bin

ALL_CFLAGS := -std=c11 $(CPPFLAGS) $(CFLAGS)

HDRS := $(wildcard src/*.h)

.PHONY: all install uninstall test clean

all: hslice hfind hsearch

hslice: src/hslice.c $(HDRS)
	$(CC) $(ALL_CFLAGS) -o $@ src/hslice.c $(LDFLAGS)

hfind: src/hfind.c $(HDRS)
	$(CC) $(ALL_CFLAGS) -o $@ src/hfind.c $(LDFLAGS)

hsearch: hfind
	ln -sf hfind $@

install: all
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 0755 hslice "$(DESTDIR)$(BINDIR)/hslice"
	install -m 0755 hfind "$(DESTDIR)$(BINDIR)/hfind"
	ln -sf hfind "$(DESTDIR)$(BINDIR)/hsearch"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/hslice" "$(DESTDIR)$(BINDIR)/hfind" "$(DESTDIR)$(BINDIR)/hsearch"

test: all
	python3 -m unittest discover -s tests -v

clean:
	rm -f hslice hfind hsearch *.o
