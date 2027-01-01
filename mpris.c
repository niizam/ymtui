
#include "mpris.h"
#include "library_bus.h"
#include "playback.h"
#include "queue_bus.h"
#include <stdio.h>
#include <string.h>

#define PATH PLAYER_PATH
#define ROOT "org.mpris.MediaPlayer2"
#define PLAYER ROOT ".Player"
#define PROPS "org.freedesktop.DBus.Properties"
#define ERROR "org.freedesktop.DBus.Error."
static Track current;
static Order *order;
static void *callback_ctx;
static void (*set_paused)(void *, bool);
static void (*stop_track)(void *);
static const char *loops[] = {"None", "Track", "Playlist"};
static Player last;
static bool changed, ready;
static bool playable, has_next, has_previous;
static void (*previous_track)(void *);
static void (*next_track)(void *);
static void track_path(char path[80]) {
  snprintf(path, 80, PATH "/track/t%s", current.id);
  for (char *p = path; *p; p++)
    if (*p == '-')
      *p = '_';
}
static void strings(Message *m, const char *text) {
  size_t a = begin_array(m, 4);
  if (text)
    put_text(m, text);
  end_array(m, a);
}
static void metadata(Message *m) {
  size_t a = begin_array(m, 8);
  if (*current.id) {
    char path[80], art[96];
    track_path(path);
    snprintf(art, sizeof art, "https://i.ytimg.com/vi/%s/hqdefault.jpg",
             current.id);
    put_key(m, "mpris:trackid", "o");
    put_text(m, path);
    put_key(m, "mpris:length", "x");
    put64(m, (uint64_t)player.total * 1000);
    put_key(m, "xesam:title", "s");
    put_text(m, current.title);
    put_key(m, "xesam:artist", "as");
    strings(m, current.artists);
    put_key(m, "xesam:album", "s");
    put_text(m, current.album);
    put_key(m, "mpris:artUrl", "s");
    put_text(m, *current.thumbnail ? current.thumbnail : art);
  }
  end_array(m, a);
}
typedef struct {
  const char *name, *type;
} Property;
static const Property root_props[] = {{"Identity", "s"},
                                      {"CanQuit", "b"},
                                      {"CanRaise", "b"},
                                      {"HasTrackList", "b"},
                                      {"SupportedUriSchemes", "as"},
                                      {"SupportedMimeTypes", "as"},
                                      {NULL, NULL}};
static const Property player_props[] = {{"PlaybackStatus", "s"},
                                        {"Metadata", "a{sv}"},
                                        {"CanGoNext", "b"},
                                        {"CanGoPrevious", "b"},
                                        {"CanPlay", "b"},
                                        {"CanPause", "b"},
                                        {"CanSeek", "b"},
                                        {"CanControl", "b"},
                                        {"Position", "x"},
                                        {"Shuffle", "b"},
                                        {"LoopStatus", "s"},
                                        {"Volume", "d"},
                                        {NULL, NULL}};
static const Property *properties(const char *iface) {
  if (!strcmp(iface, PLAYER))
    return player_props;
  if (!strcmp(iface, ROOT))
    return root_props;
  return NULL;
}
static void value(Message *m, const char *name) {
  if (!strcmp(name, "Identity"))
    put_text(m, "ymtui");
  else if (!strcmp(name, "PlaybackStatus"))
    put_text(m, !*current.id    ? "Stopped"
                : player.paused ? "Paused"
                                : "Playing");
  else if (!strcmp(name, "Metadata"))
    metadata(m);
  else if (!strcmp(name, "CanPlay"))
    put32(m, playable);
  else if (!strcmp(name, "CanGoNext"))
    put32(m, has_next);
  else if (!strcmp(name, "CanGoPrevious"))
    put32(m, has_previous);
  else if (!strcmp(name, "Shuffle"))
    put32(m, order->shuffle);
  else if (!strcmp(name, "LoopStatus"))
    put_text(m, loops[order->repeat]);
  else if (!strcmp(name, "Position"))
    put64(m, (uint64_t)player.ms * 1000);
  else if (!strcmp(name, "Volume")) {
    double v = player.volume / 100.0;
    uint64_t bits;
    memcpy(&bits, &v, sizeof bits);
    put64(m, bits);
  } else if (!strcmp(name, "SupportedMimeTypes"))
    strings(m, "audio/webm");
  else if (!strcmp(name, "SupportedUriSchemes"))
    strings(m, NULL);
  else
    put32(m, !strcmp(name, "CanControl") ||
                 (*current.id &&
                  (!strcmp(name, "CanPause") || !strcmp(name, "CanSeek"))));
}
static void dictionary(Message *m, const Property *p, bool changes) {
  size_t a = begin_array(m, 8);
  for (; p->name; p++) {
    if (changes) {
      if (!strcmp(p->name, "Position"))
        continue;
      if (!changed && strcmp(p->name, "PlaybackStatus") &&
          strcmp(p->name, "Volume"))
        continue;
    }
    put_key(m, p->name, p->type);
    value(m, p->name);
  }
  end_array(m, a);
}
static bool writable(const char *name) {
  return !strcmp(name, "Volume") || !strcmp(name, "Shuffle") ||
         !strcmp(name, "LoopStatus");
}
static bool append_xml(char *xml, size_t cap, const char *text) {
  size_t n = strlen(xml), add = strlen(text);
  if (n >= cap || add >= cap - n)
    return false;
  memcpy(xml + n, text, add + 1);
  return true;
}
static void introspect(Call *c) {
  char xml[16384];
  int written = snprintf(xml, sizeof xml,
      "<node><interface name='org.freedesktop.DBus.Introspectable'>"
      "<method name='Introspect'><arg direction='out' "
      "type='s'/></method></interface>"
      "<interface name='" PROPS "'>"
      "<method name='Get'><arg type='s'/><arg type='s'/><arg type='v' "
      "direction='out'/></method>"
      "<method name='GetAll'><arg type='s'/><arg type='a{sv}' "
      "direction='out'/></method>"
      "<method name='Set'><arg type='s'/><arg type='s'/><arg "
      "type='v'/></method>"
      "<signal name='PropertiesChanged'><arg type='s'/><arg "
      "type='a{sv}'/><arg type='as'/></signal></interface>");
  if (written < 0 || (size_t)written >= sizeof xml)
    goto too_large;
  for (int i = 0; i < 2; i++) {
    const char *iface = i ? PLAYER : ROOT;
    if (!append_xml(xml, sizeof xml, "<interface name='") ||
        !append_xml(xml, sizeof xml, iface) ||
        !append_xml(xml, sizeof xml, "'>"))
      goto too_large;
    if (i &&
        !append_xml(xml, sizeof xml,
                      "<method name='Previous'/><method name='Next'/><method "
                    "name='Play'/><method "
                    "name='Pause'/><method "
                    "name='PlayPause'/><method name='Stop'/>"
                    "<method name='Seek'><arg type='x'/></method><method "
                    "name='SetPosition'><arg type='o'/><arg type='x'/></method>"
                    "<signal name='Seeked'><arg type='x'/></signal>"))
      goto too_large;
    for (const Property *p = properties(iface); p->name; p++) {
      size_t len = strlen(xml);
      written = snprintf(xml + len, sizeof xml - len,
                         "<property name='%s' type='%s' access='%s'/>", p->name, p->type,
                         writable(p->name) ? "readwrite" : "read");
      if (written < 0 || (size_t)written >= sizeof xml - len)
        goto too_large;
    }
    if (!append_xml(xml, sizeof xml, "</interface>"))
      goto too_large;
  }
  if (!append_xml(xml, sizeof xml, queue_xml) ||
      !append_xml(xml, sizeof xml, library_xml) ||
      !append_xml(xml, sizeof xml, "</interface></node>"))
    goto too_large;
  Message m = {0};
  put_text(&m, xml);
  bus_reply(c, "s", &m);
  return;
too_large:
  bus_error(c, ERROR "LimitsExceeded");
}
static bool valid(Reader *r) { return !r->bad && r->at == r->n; }
static bool set_property(Reader *r, const Property *p) {
  if (strcmp(read_sig(r), p->type))
    return false;

  if (!strcmp(p->name, "Shuffle")) {
    uint32_t shuffle = read32(r);
    if (!valid(r) || shuffle > 1)
      return false;
    order->shuffle = shuffle;
  } else if (!strcmp(p->name, "LoopStatus")) {
    const char *mode = read_text(r);
    size_t count = sizeof loops / sizeof loops[0];
    size_t i = 0;
    while (i < count && strcmp(mode, loops[i]))
      i++;
    if (!valid(r) || i == count)
      return false;
    order->repeat = (enum Repeat)i;
  } else if (!strcmp(p->name, "Volume")) {
    uint64_t bits = read64(r);
    double volume;
    memcpy(&volume, &bits, sizeof volume);
    if (!valid(r) || !(volume >= 0))
      return false;
    playback_volume(volume >= 1 ? 100 : (int)(volume * 100 + 0.5));
  } else {
    return false;
  }
  return true;
}

static void property_call(Call *c) {
  Reader *r = &c->body;
  const char *iface = read_text(r);
  const Property *p = properties(iface);
  if (!p) {
    bus_error(c, ERROR "UnknownInterface");
    return;
  }
  Message m = {0};
  if (!strcmp(c->member, "GetAll") && !strcmp(c->sig, "s") && valid(r)) {
    dictionary(&m, p, false);
    bus_reply(c, "a{sv}", &m);
    return;
  }
  const char *name = read_text(r);
  while (p->name && strcmp(p->name, name))
    p++;
  if (!p->name) {
    bus_error(c, ERROR "UnknownProperty");
    return;
  }
  if (!strcmp(c->member, "Get") && !strcmp(c->sig, "ss") && valid(r)) {
    put_sig(&m, p->type);
    value(&m, name);
    bus_reply(c, "v", &m);
    return;
  }
  if (!strcmp(c->member, "Set") && !strcmp(c->sig, "ssv")) {
    if (!writable(name)) {
      bus_error(c, ERROR "PropertyReadOnly");
      return;
    }
    if (set_property(r, p)) {
      changed = true;
      bus_reply(c, "", NULL);
      return;
    }
  }
  bus_error(c, ERROR "InvalidArgs");
}
static void dispatch(Call *c) {
  if (strcmp(c->path, PATH)) {
    bus_error(c, ERROR "UnknownObject");
    return;
  }
  const char *name = c->member;
  if (!strcmp(c->interface, QUEUE_INTERFACE)) {
    if (queue_bus_call(c))
      changed = true;
    return;
  }
  if (!strcmp(c->interface, PROPS)) {
    property_call(c);
    return;
  }
  if (!strcmp(c->interface, "org.freedesktop.DBus.Introspectable") &&
      !strcmp(name, "Introspect")) {
    introspect(c);
    return;
  }
  if (!strcmp(c->interface, "org.freedesktop.DBus.Peer") &&
      !strcmp(name, "Ping")) {
    bus_reply(c, "", NULL);
    return;
  }
  if (strcmp(c->interface, PLAYER)) {
    bus_error(c, ERROR "UnknownInterface");
    return;
  }
  if (!strcmp(name, "Seek") || !strcmp(name, "SetPosition")) {
    bool relative = !strcmp(name, "Seek");
    if (strcmp(c->sig, relative ? "x" : "ox")) {
      bus_error(c, ERROR "InvalidArgs");
      return;
    }
    char path[80];
    track_path(path);
    bool match = relative || !strcmp(path, read_text(&c->body));
    int64_t ms = (int64_t)read64(&c->body) / 1000;
    if (!valid(&c->body)) {
      bus_error(c, ERROR "InvalidArgs");
      return;
    }
    if (relative)
      ms += player.ms;
    if (match && *current.id && (relative || (ms >= 0 && ms <= player.total))) {
      playback_seek(ms < 0 ? 0 : ms > player.total ? player.total : (int)ms);
      Message m = {0};
      put64(&m, (uint64_t)player.ms * 1000);
      bus_signal(PATH, PLAYER, "Seeked", "x", &m);
    }
  } else if (*c->sig || c->body.n) {
    bus_error(c, ERROR "InvalidArgs");
    return;
  } else if (!strcmp(name, "Previous")) {
    if (has_previous)
      previous_track(callback_ctx);
  } else if (!strcmp(name, "Next")) {
    if (has_next)
      next_track(callback_ctx);
    changed = true;
  } else if (!strcmp(name, "Stop")) {
    stop_track(callback_ctx);
    changed = true;
  } else if (!strcmp(name, "PlayPause"))
    set_paused(callback_ctx, *current.id && !player.paused);
  else if (!strcmp(name, "Play") || !strcmp(name, "Pause"))
    set_paused(callback_ctx, !strcmp(name, "Pause"));
  else {
    bus_error(c, ERROR "UnknownMethod");
    return;
  }
  bus_reply(c, "", NULL);
}
void mpris_init(Order *modes, void *ctx, void (*next)(void *),
                void (*previous)(void *), void (*pause)(void *, bool),
                void (*stop)(void *)) {
  order = modes;
  callback_ctx = ctx;
  set_paused = pause;
  stop_track = stop;
  next_track = next;
  previous_track = previous;
  bus_open();
}
void mpris_close(void) {
  queue_bus_close();
  bus_close();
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
bool mpris_poll(bool can_play, bool can_next, bool can_previous) {
  if (playable != can_play || has_next != can_next ||
      has_previous != can_previous) {
    playable = can_play;
    has_previous = can_previous;
    has_next = can_next;
    changed = true;
  }
  static bool shuffle;
  static enum Repeat repeat;
  queue_bus_poll();
  bool connected = bus_poll(dispatch);
  if (shuffle != order->shuffle || repeat != order->repeat) {
    shuffle = order->shuffle;
    repeat = order->repeat;
    changed = true;
  }
  if (connected && !ready)
    changed = true;
  ready = connected;
  bool dirty =
      changed || last.paused != player.paused || last.volume != player.volume;
  if (ready && dirty) {
    Message m = {0};
    put_text(&m, PLAYER);
    dictionary(&m, player_props, true);
    strings(&m, NULL);
    bus_signal(PATH, PROPS, "PropertiesChanged", "sa{sv}as", &m);
  }
  last = player;
  changed = false;
  return dirty;
}
