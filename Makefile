.POSIX:
CC = clang
CFLAGS = -O2
WARN = -std=c11 -Wall -Wextra -Wpedantic -Wshadow
LDLIBS = -lcurl
PREFIX = /usr/local

all: ymtui

.c.o:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c $<

main.o engine.o playback.o mpris.o test.o audio.o: engine.h
main.o playback.o audio.o mpris.o: playback.h
main.o mpris.o: mpris.h
mpris.o bus.o: bus.h
engine.o playback.o json.o test.o: json.h
json.o: vendor/hojson.h

ymtui: main.o engine.o playback.o mpris.o audio.o bus.o json.o
	$(CC) $(LDFLAGS) -o $@ main.o engine.o playback.o mpris.o audio.o bus.o json.o $(LDLIBS) -lopus -lSDL2

test_engine: test.o engine.o json.o
	$(CC) $(LDFLAGS) -o $@ test.o engine.o json.o $(LDLIBS)

check: test_engine
	./test_engine

install: ymtui
	mkdir -p "$(DESTDIR)$(PREFIX)/bin"
	cp ymtui "$(DESTDIR)$(PREFIX)/bin/ymtui"

clean:
	rm -f ymtui test_engine main.o engine.o playback.o mpris.o audio.o bus.o json.o test.o
