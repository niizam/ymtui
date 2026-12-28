.POSIX:
CC = clang
CFLAGS = -O2
WARN = -std=c11 -Wall -Wextra -Wpedantic -Wshadow
LDLIBS = -lcurl -ljson-c -lsystemd
PREFIX = /usr/local

all: ymtui

.c.o:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c $<

main.o engine.o playback.o mpris.o test.o audio.o: engine.h
main.o playback.o audio.o mpris.o: playback.h
main.o mpris.o: mpris.h

ymtui: main.o engine.o playback.o mpris.o audio.o
	$(CC) $(LDFLAGS) -o $@ main.o engine.o playback.o mpris.o audio.o $(LDLIBS) -lopus -lSDL2

test_engine: test.o engine.o
	$(CC) $(LDFLAGS) -o $@ test.o engine.o $(LDLIBS)

check: test_engine
	./test_engine

install: ymtui
	mkdir -p "$(DESTDIR)$(PREFIX)/bin"
	cp ymtui "$(DESTDIR)$(PREFIX)/bin/ymtui"

clean:
	rm -f ymtui test_engine main.o engine.o playback.o mpris.o audio.o test.o
