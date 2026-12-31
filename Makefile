.POSIX:
CC = clang
CFLAGS = -O2
WARN = -std=c11 -Wall -Wextra -Wpedantic -Wshadow
LDLIBS = -lcurl
PREFIX = /usr/local

all: ymtui

.c.o:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c $<

main.o app.o ui.o search.o dialog.o lyrics.o engine.o playback.o mpris.o test.o audio.o watch.o state.o order.o queue_bus.o: engine.h
app.o engine.o watch.o state.o order.o queue_bus.o: tracks.h
app.o ui.o dialog.o playback.o audio.o mpris.o queue_bus.o: playback.h
app.o ui.o lyrics.o watch.o test.o state.o order.o mpris.o queue_bus.o playback.o: watch.h
app.o playback.o state.o test.o: state.h
app.o ui.o test.o: views.h
lyrics.o test.o roman.o watch.o: roman.h
app.o mpris.o: mpris.h
app.o mpris.o queue_bus.o: queue_bus.h
mpris.o queue_bus.o bus.o: bus.h
main.o app.o ui.o dialog.o lyrics.o search.o term.o test.o: term.h
main.o app.o ui.o search.o test.o: search.h
app.o ui.o dialog.o: dialog.h
app.o ui.o lyrics.o test.o: lyrics.h
main.o app.o ui.o: app.h
main.o ui.o: ui.h
engine.o playback.o json.o test.o state.o watch.o roman.o: json.h
engine.o playback.o roman.o watch.o: http_buffer.h
json.o: vendor/hojson.h
output.o audio.o: output.h vendor/miniaudio.h

OBJECTS = main.o app.o ui.o term.o search.o dialog.o lyrics.o engine.o playback.o mpris.o audio.o output.o bus.o queue_bus.o json.o watch.o roman.o order.o state.o

ymtui: $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS) -lopus -lm -ldl -pthread

TEST_OBJECTS = test.o term.o search.o lyrics.o engine.o json.o watch.o roman.o order.o state.o

test_engine: $(TEST_OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(TEST_OBJECTS) $(LDLIBS)

check: test_engine
	./test_engine

tests/test_dbus.o: tests/test_dbus.c tests/proc.h bus.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c -o $@ tests/test_dbus.c
tests/proc.o: tests/proc.c tests/proc.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c -o $@ tests/proc.c

tests/test_dbus: tests/test_dbus.o tests/proc.o bus.o
	$(CC) $(LDFLAGS) -o $@ tests/test_dbus.o tests/proc.o bus.o

check-dbus: ymtui tests/test_dbus
	./tests/test_dbus

install: ymtui
	mkdir -p "$(DESTDIR)$(PREFIX)/bin"
	cp ymtui "$(DESTDIR)$(PREFIX)/bin/ymtui"

clean:
	rm -f ymtui test_engine tests/test_dbus $(OBJECTS) test.o tests/test_dbus.o tests/proc.o
