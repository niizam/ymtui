
#include "mpris.h"
#include "playback.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <systemd/sd-bus.h>
#define PATH "/org/mpris/MediaPlayer2"
#define ROOT "org.mpris.MediaPlayer2"
#define PLAYER ROOT ".Player"
#define CHANGED SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE
#define CONST SD_BUS_VTABLE_PROPERTY_CONST
static sd_bus *bus;
static Track current;
static Player last;
static bool changed;
static void track_path(char path[80]) {
  snprintf(path, 80, PATH "/track/t%s", current.id);
  for (char *p = path; *p; p++)
    if (*p == '-')
      *p = '_';
}
static int metadata(sd_bus_message *r) {
  int rc = sd_bus_message_open_container(r, 'a', "{sv}");
  if (rc < 0)
    return rc;
  if (*current.id) {
    char path[80];
    track_path(path);
#define ITEM(key, type, ...)                                                   \
  do {                                                                         \
    rc = sd_bus_message_append(r, "{sv}", key, type, __VA_ARGS__);             \
    if (rc < 0)                                                                \
      return rc;                                                               \
  } while (0)
    ITEM("mpris:trackid", "o", path);
    ITEM("mpris:length", "x", (int64_t)player.total * 1000);
    ITEM("xesam:title", "s", current.title);
    ITEM("xesam:artist", "as", 1, current.artists);
    ITEM("xesam:album", "s", current.album);
    if (*current.thumbnail)
      ITEM("mpris:artUrl", "s", current.thumbnail);
    else {
      char art[96];
      snprintf(art, sizeof art, "https://i.ytimg.com/vi/%s/hqdefault.jpg",
               current.id);
      ITEM("mpris:artUrl", "s", art);
    }
#undef ITEM
  }
  return sd_bus_message_close_container(r);
}
static int property(sd_bus *b, const char *path, const char *iface,
                    const char *name, sd_bus_message *r, void *data,
                    sd_bus_error *err) {
  (void)b;
  (void)path;
  (void)iface;
  (void)data;
  (void)err;
  if (!strcmp(name, "Identity"))
    return sd_bus_message_append(r, "s", "ymtui");
  if (!strcmp(name, "PlaybackStatus"))
    return sd_bus_message_append(r, "s",
                                 !*current.id    ? "Stopped"
                                 : player.paused ? "Paused"
                                                 : "Playing");
  if (!strcmp(name, "Metadata"))
    return metadata(r);
  if (!strcmp(name, "Position"))
    return sd_bus_message_append(r, "x", (int64_t)player.ms * 1000);
  if (!strcmp(name, "Volume"))
    return sd_bus_message_append(r, "d", player.volume / 100.0);
  bool enabled =
      !strcmp(name, "CanControl") ||
      (*current.id && (!strcmp(name, "CanPlay") || !strcmp(name, "CanPause") ||
                       !strcmp(name, "CanSeek")));
  return sd_bus_message_append(r, "b", enabled);
}
static int volume(sd_bus *b, const char *path, const char *iface,
                  const char *name, sd_bus_message *m, void *data,
                  sd_bus_error *err) {
  (void)b;
  (void)path;
  (void)iface;
  (void)name;
  (void)data;
  (void)err;
  double v;
  int rc = sd_bus_message_read(m, "d", &v);
  if (rc < 0)
    return rc;
  playback_volume(!(v > 0) ? 0 : v >= 1 ? 100 : (int)(v * 100 + 0.5));
  return 1;
}
static int command(sd_bus_message *m, void *data, sd_bus_error *err) {
  (void)data;
  (void)err;
  const char *name = sd_bus_message_get_member(m);
  if (!strcmp(name, "Stop")) {
    playback_stop();
    mpris_stop();
  } else if (!strcmp(name, "Seek") || !strcmp(name, "SetPosition")) {
    int64_t us, ms;
    if (!strcmp(name, "Seek")) {
      if (sd_bus_message_read(m, "x", &us) < 0)
        return -EINVAL;
      ms = player.ms + us / 1000;
    } else {
      const char *id;
      char path[80];
      track_path(path);
      if (sd_bus_message_read(m, "ox", &id, &us) < 0)
        return -EINVAL;
      if (strcmp(id, path))
        return sd_bus_reply_method_return(m, "");
      ms = us / 1000;
    }
    playback_seek(ms < 0 ? 0 : ms > player.total ? player.total : (int)ms);
    sd_bus_emit_signal(bus, PATH, PLAYER, "Seeked", "x",
                       (int64_t)player.ms * 1000);
  } else
    playback_pause(!strcmp(name, "PlayPause") ? !player.paused
                                              : !strcmp(name, "Pause"));
  return sd_bus_reply_method_return(m, "");
}
#define PROP(n, t, f) SD_BUS_PROPERTY(n, t, property, 0, f)
#define METHOD(n, t)                                                           \
  SD_BUS_METHOD(n, t, "", command, SD_BUS_VTABLE_UNPRIVILEGED)
static const sd_bus_vtable root[] = {
    SD_BUS_VTABLE_START(0),           PROP("Identity", "s", CONST),
    PROP("CanQuit", "b", CONST),      PROP("CanRaise", "b", CONST),
    PROP("HasTrackList", "b", CONST), SD_BUS_VTABLE_END};
static const sd_bus_vtable controls[] = {
    SD_BUS_VTABLE_START(0),
    PROP("PlaybackStatus", "s", CHANGED),
    PROP("Metadata", "a{sv}", CHANGED),
    PROP("CanGoNext", "b", CONST),
    PROP("CanGoPrevious", "b", CONST),
    PROP("CanPlay", "b", CHANGED),
    PROP("CanPause", "b", CHANGED),
    PROP("CanSeek", "b", CHANGED),
    PROP("CanControl", "b", CONST),
    PROP("Position", "x", 0),
    SD_BUS_WRITABLE_PROPERTY("Volume", "d", property, volume, 0, CHANGED),
    METHOD("Play", ""),
    METHOD("Pause", ""),
    METHOD("PlayPause", ""),
    METHOD("Stop", ""),
    METHOD("Seek", "x"),
    METHOD("SetPosition", "ox"),
    SD_BUS_SIGNAL("Seeked", "x", 0),
    SD_BUS_VTABLE_END};
void mpris_init(void) {
  if (sd_bus_open_user(&bus) < 0)
    return;
  if (sd_bus_add_object_vtable(bus, NULL, PATH, ROOT, root, NULL) < 0 ||
      sd_bus_add_object_vtable(bus, NULL, PATH, PLAYER, controls, NULL) < 0 ||
      sd_bus_request_name(bus, ROOT ".ymtui", 0) < 0)
    mpris_close();
}
void mpris_set_track(const Track *track) {
  if (strcmp(track->id, current.id) ||
      strcmp(track->thumbnail, current.thumbnail)) {
    current = *track;
    changed = true;
  }
}
void mpris_stop(void) {
  if (*current.id) {
    current = (Track){0};
    changed = true;
  }
}
bool mpris_poll(void) {
  if (!bus)
    return false;
  while (sd_bus_process(bus, NULL) > 0) {
  }
  bool dirty = changed || last.paused != player.paused ||
               last.volume != player.volume || last.ms != player.ms;
  if (changed || last.paused != player.paused || last.volume != player.volume)
    sd_bus_emit_properties_changed(bus, PATH, PLAYER, "PlaybackStatus",
                                   "Metadata", "Volume", "CanPlay", "CanPause",
                                   "CanSeek", NULL);
  last = player;
  changed = false;
  sd_bus_flush(bus);
  return dirty;
}
void mpris_close(void) { bus = sd_bus_flush_close_unref(bus); }
