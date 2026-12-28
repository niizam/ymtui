#include "mpris.h"
#ifdef __linux__
#include <string.h>
#include <systemd/sd-bus.h>
static sd_bus *bus;
static Track current;
static int playing;
static int property(sd_bus *b, const char *path, const char *interface,
                    const char *property, sd_bus_message *reply, void *userdata,
                    sd_bus_error *error) {
  (void)b;
  (void)path;
  (void)interface;
  (void)userdata;
  (void)error;
  if (!strcmp(property, "Identity"))
    return sd_bus_message_append(reply, "s", "ymtui");
  if (!strcmp(property, "CanQuit") || !strcmp(property, "CanRaise") ||
      !strcmp(property, "CanSetFullscreen") ||
      !strcmp(property, "HasTrackList") || !strcmp(property, "CanGoNext") ||
      !strcmp(property, "CanGoPrevious"))
    return sd_bus_message_append(reply, "b", 0);
  if (!strcmp(property, "CanControl") || !strcmp(property, "CanPlay") ||
      !strcmp(property, "CanPause") || !strcmp(property, "CanSeek"))
    return sd_bus_message_append(reply, "b", 0);
  if (!strcmp(property, "PlaybackStatus"))
    return sd_bus_message_append(reply, "s", playing ? "Playing" : "Stopped");
  if (!strcmp(property, "Metadata")) {
    sd_bus_message_open_container(reply, 'a', "{sv}");
    const char *title = current.title, *album = current.album;
    const char *artist = current.artists;
    sd_bus_message_open_container(reply, 'e', "sv");
    sd_bus_message_append(reply, "s", "xesam:title");
    sd_bus_message_open_container(reply, 'v', "s");
    sd_bus_message_append(reply, "s", title);
    sd_bus_message_close_container(reply);
    sd_bus_message_close_container(reply);
    sd_bus_message_open_container(reply, 'e', "sv");
    sd_bus_message_append(reply, "s", "xesam:album");
    sd_bus_message_open_container(reply, 'v', "s");
    sd_bus_message_append(reply, "s", album);
    sd_bus_message_close_container(reply);
    sd_bus_message_close_container(reply);
    sd_bus_message_open_container(reply, 'e', "sv");
    sd_bus_message_append(reply, "s", "xesam:artist");
    sd_bus_message_open_container(reply, 'v', "as");
    sd_bus_message_open_container(reply, 'a', "s");
    sd_bus_message_append(reply, "s", artist);
    sd_bus_message_close_container(reply);
    sd_bus_message_close_container(reply);
    sd_bus_message_close_container(reply);
    sd_bus_message_close_container(reply);
    return 0;
  }
  return sd_bus_error_setf(error, "org.freedesktop.DBus.Error.UnknownProperty",
                           "Unknown property");
}
static const sd_bus_vtable root_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("CanQuit", "b", property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("CanRaise", "b", property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("HasTrackList", "b", property, 0,
                    SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Identity", "s", property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END};
static const sd_bus_vtable player_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("PlaybackStatus", "s", property, 0,
                    SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("Metadata", "a{sv}", property, 0,
                    SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("CanGoNext", "b", property, 0,
                    SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("CanGoPrevious", "b", property, 0,
                    SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("CanPlay", "b", property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("CanPause", "b", property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("CanSeek", "b", property, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("CanControl", "b", property, 0,
                    SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END};
void mpris_init(void) {
  if (sd_bus_open_user(&bus) < 0) {
    bus = NULL;
    return;
  }
  if (sd_bus_request_name(bus, "org.mpris.MediaPlayer2.ymtui", 0) < 0) {
    sd_bus_unref(bus);
    bus = NULL;
    return;
  }
  sd_bus_add_object_vtable(bus, NULL, "/org/mpris/MediaPlayer2",
                           "org.mpris.MediaPlayer2", root_vtable, NULL);
  sd_bus_add_object_vtable(bus, NULL, "/org/mpris/MediaPlayer2",
                           "org.mpris.MediaPlayer2.Player", player_vtable,
                           NULL);
}
void mpris_set_track(const Track *track) {
  if (!bus)
    return;
  current = *track;
  playing = 1;
  sd_bus_emit_properties_changed(bus, "/org/mpris/MediaPlayer2",
                                 "org.mpris.MediaPlayer2.Player", "Metadata",
                                 "PlaybackStatus", NULL);
}
void mpris_stop(void) {
  if (!bus)
    return;
  playing = 0;
  sd_bus_emit_properties_changed(bus, "/org/mpris/MediaPlayer2",
                                 "org.mpris.MediaPlayer2.Player",
                                 "PlaybackStatus", NULL);
}
void mpris_poll(void) {
  if (bus) {
    while (sd_bus_process(bus, NULL) > 0) {
    }
    sd_bus_flush(bus);
  }
}
void mpris_close(void) {
  sd_bus_unref(bus);
  bus = NULL;
}
#else
void mpris_init(void) {}
void mpris_set_track(const Track *track) { (void)track; }
void mpris_stop(void) {}
void mpris_poll(void) {}
void mpris_close(void) {}
#endif
