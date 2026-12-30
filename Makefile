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
main.o playback.o audio.o mpris.o queue_bus.o: playback.h
main.o watch.o test.o state.o order.o mpris.o: watch.h engine.h
main.o playback.o state.o test.o: state.h
state.o: json.h
main.o test.o: views.h
watch.o roman.o: json.h
main.o test.o roman.o watch.o: roman.h
main.o mpris.o: mpris.h
main.o mpris.o queue_bus.o: queue_bus.h bus.h watch.h engine.h
bus.o: bus.h
engine.o playback.o json.o test.o: json.h
json.o: vendor/hojson.h
output.o audio.o: output.h vendor/miniaudio.h

OBJECTS = main.o engine.o playback.o mpris.o audio.o output.o bus.o queue_bus.o json.o watch.o roman.o order.o state.o

ymtui: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS) -lopus -lm -ldl -pthread

test_engine: test.o engine.o json.o watch.o roman.o order.o state.o
	$(CC) $(LDFLAGS) -o $@ test.o engine.o json.o watch.o roman.o order.o state.o $(LDLIBS)

check: test_engine
	./test_engine

check-dbus: ymtui
	dbus-run-session -- python3 tests/queue_bus.py

install: ymtui
	mkdir -p "$(DESTDIR)$(PREFIX)/bin"
	cp ymtui "$(DESTDIR)$(PREFIX)/bin/ymtui"

clean:
	rm -f ymtui test_engine $(OBJECTS) test.o
