.POSIX:
CC = clang
CFLAGS = -O2
WARN = -std=c11 -Wall -Wextra -Wpedantic -Wshadow
LDLIBS = -lcurl
PREFIX = /usr/local

# BSD headers expose the terminal and socket extensions by default.
# Packages install outside the base compiler's search paths.
SYSTEM != uname -s
LOCALBASE = /usr/local
CPPFLAGS_Linux = -D_XOPEN_SOURCE=700
CPPFLAGS_FreeBSD = -I$(LOCALBASE)/include
CPPFLAGS_OpenBSD = -I$(LOCALBASE)/include
LDFLAGS_FreeBSD = -L$(LOCALBASE)/lib
LDFLAGS_OpenBSD = -L$(LOCALBASE)/lib
DL_LIBS_Linux = -ldl

COMPILE = $(CC) $(CPPFLAGS) $(CPPFLAGS_$(SYSTEM)) $(CFLAGS) $(WARN) -c
LINK = $(CC) $(LDFLAGS) $(LDFLAGS_$(SYSTEM))

all: ymtui

.c.o:
	$(COMPILE) $<

main.o app.o ui.o search.o dialog.o lyrics.o engine.o playback.o mpris.o test.o audio.o watch.o state.o order.o queue_bus.o playlist.o playlist_ui.o browse.o browse_test.o catalog.o sequence.o sequence_test.o: engine.h
app.o app_library.o engine.o watch.o state.o order.o queue_bus.o sequence.o sequence_test.o: tracks.h
app.o ui.o dialog.o playback.o audio.o mpris.o queue_bus.o: playback.h
app.o ui.o lyrics.o watch.o test.o state.o order.o mpris.o queue_bus.o playback.o sequence.o sequence_test.o: watch.h
app.o playback.o state.o test.o: state.h
app.o ui.o test.o: views.h
lyrics.o test.o roman.o watch.o: roman.h
app.o mpris.o: mpris.h
app.o app_library.o mpris.o queue_bus.o: queue_bus.h
main.o mpris.o queue_bus.o bus.o: bus.h
main.o app.o ui.o dialog.o lyrics.o search.o term.o test.o: term.h
main.o app.o ui.o search.o test.o: search.h
app.o ui.o dialog.o: dialog.h
app.o ui.o lyrics.o test.o: lyrics.h
main.o app.o app_library.o ui.o playlist_ui.o catalog.o: app.h
main.o app.o app_library.o ui.o playlist_ui.o test.o playlist.o sequence.o sequence_test.o: playlist.h
main.o app.o app_library.o ui.o playlist_ui.o catalog.o sequence.o sequence_test.o tests/test_catalog.o: sequence.h
main.o app.o ui.o playlist_ui.o: playlist_ui.h
playlist_ui.o: term.h views.h search.h lyrics.h state.h dialog.h watch.h
main.o ui.o: ui.h
engine.o playback.o json.o test.o state.o watch.o roman.o playlist.o browse.o browse_test.o: json.h
engine.o playback.o roman.o watch.o browse.o: http_buffer.h
main.o app.o app_library.o ui.o playlist_ui.o browse.o browse_test.o catalog.o: browse.h
main.o app.o app_library.o ui.o playlist_ui.o catalog.o: catalog.h
catalog.o: term.h views.h
app.o app_library.o: app_library.h
app.o app_library.o catalog.o library_bus.o mpris.o playlist_ui.o queue_bus.o: library_bus.h
library_bus.o: bus.h
json.o: vendor/hojson.h
output.o audio.o: output.h vendor/miniaudio.h

OBJECTS = main.o $(CORE_OBJECTS)
CORE_OBJECTS = app.o ui.o term.o search.o dialog.o lyrics.o engine.o playback.o mpris.o audio.o output.o bus.o queue_bus.o json.o watch.o roman.o order.o state.o playlist.o playlist_ui.o browse.o catalog.o sequence.o app_library.o library_bus.o

ymtui: $(OBJECTS)
	$(LINK) -o $@ $(OBJECTS) $(LDLIBS) -lopus -lm $(DL_LIBS_$(SYSTEM)) -pthread

TEST_OBJECTS = test.o term.o search.o lyrics.o engine.o json.o watch.o roman.o order.o state.o playlist.o sequence.o

test_engine: $(TEST_OBJECTS)
	$(LINK) -o $@ $(TEST_OBJECTS) $(LDLIBS)

test_browse: browse_test.o browse.o engine.o json.o
	$(LINK) -o $@ browse_test.o browse.o engine.o json.o $(LDLIBS)

tests/test_catalog.o: tests/test_catalog.c app.h catalog.h browse.h app_library.h library_bus.h
	$(COMPILE) -o $@ tests/test_catalog.c

test_catalog: tests/test_catalog.o $(CORE_OBJECTS)
	$(LINK) -o $@ tests/test_catalog.o $(CORE_OBJECTS) $(LDLIBS) -lopus -lm $(DL_LIBS_$(SYSTEM)) -pthread

test_sequence: sequence_test.o sequence.o playlist.o order.o engine.o json.o
	$(LINK) -o $@ sequence_test.o sequence.o playlist.o order.o engine.o json.o $(LDLIBS)

tests/library_bus_test.o: library_bus.c library_bus.h bus.h
	$(COMPILE) -Dbus_reply=library_test_reply -Dbus_error=library_test_error -Dbus_signal=library_test_signal -o $@ library_bus.c
tests/test_library_bus.o: tests/test_library_bus.c library_bus.h bus.h
	$(COMPILE) -o $@ tests/test_library_bus.c
test_library_bus: tests/test_library_bus.o tests/library_bus_test.o bus.o
	$(LINK) -o $@ tests/test_library_bus.o tests/library_bus_test.o bus.o

check: test_engine test_browse test_catalog test_sequence test_library_bus
	./test_engine
	./test_browse
	./test_catalog
	./test_sequence
	./test_library_bus

tests/test_dbus.o: tests/test_dbus.c tests/proc.h bus.h
	$(COMPILE) -o $@ tests/test_dbus.c
tests/proc.o: tests/proc.c tests/proc.h
	$(COMPILE) -o $@ tests/proc.c

tests/test_dbus: tests/test_dbus.o tests/proc.o bus.o
	$(LINK) -o $@ tests/test_dbus.o tests/proc.o bus.o

check-dbus: ymtui tests/test_dbus
	./tests/test_dbus

install: ymtui
	mkdir -p "$(DESTDIR)$(PREFIX)/bin"
	cp ymtui "$(DESTDIR)$(PREFIX)/bin/ymtui"

clean:
	rm -f ymtui test_engine test_browse test_catalog test_sequence test_library_bus tests/library_bus_test.o tests/test_library_bus.o sequence_test.o browse_test.o tests/test_catalog.o tests/test_dbus $(OBJECTS) test.o tests/test_dbus.o tests/proc.o
