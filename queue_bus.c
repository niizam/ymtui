#include "tracks.h"
#include "queue_bus.h"
#include "library_bus.h"
#include "playback.h"
#include <stdlib.h>
#include <string.h>

#define INVALID "org.freedesktop.DBus.Error.InvalidArgs"
#define ERROR QUEUE_INTERFACE ".Error."
#define ROWS "a(usssssb)"
#define TRACKS "<arg name='tracks' type='" ROWS "' direction='out'/>"
#define ID "<arg name='video_id' type='s'/>"
#define TEXT "<arg name='lyrics' type='s' direction='out'/>"
#define INDEX "<arg name='index' type='u'/>"
const char queue_xml[] =
    "<interface name='" QUEUE_INTERFACE "'>"
    "<method name='Search'><arg name='query' type='s'/>" TRACKS "</method>"
    "<method name='ListQueue'>" TRACKS "</method>"
    "<method name='ListSaved'>" TRACKS "</method>"
    "<method name='ListLocal'>" TRACKS "</method>"
    "<method name='PlaySaved'>" INDEX "</method>"
    "<method name='PlayLocal'>" INDEX "</method>"
    "<method name='Save'>" ID "</method>"
    "<method name='Unsave'>" ID "</method>"
    "<method name='Download'>" ID "<arg name='directory' type='s'/>"
    "<arg name='filename' type='s'/><arg name='path' type='s' "
    "direction='out'/></method>"
    "<method name='Lyrics'>" ID TEXT "</method>"
    "<method name='RomanizedLyrics'>" ID TEXT "</method>"
    "<method name='Autoplay'>" ID TRACKS "</method>"
    "<method name='Recommendations'>" ID TRACKS "</method>"
    "<method name='StartAutoplay'>" ID "</method>"
    "<signal name='SavedChanged'/>"
    "<method name='Add'>" ID "</method>"
    "<method name='PlayNext'>" ID "</method>"
    "<method name='Play'>" ID "</method>"
    "<method name='PlayAt'>" INDEX "</method>"
    "<method name='Remove'>" INDEX "</method>"
    "<method name='Move'><arg name='from' type='u'/><arg name='to' "
    "type='u'/></method>"
    "<method name='Clear'/>"
    "<signal name='QueueChanged'/>";

static const Queue *queue;
static const Order *order;
static const Results *saved;
static void *callback_ctx;
static QueueCommand on_command;
static QueueDownload on_download;
static Results results, local;
static WatchList radio, related;
// Bus frames are recycled on each tick. Only the routing fields survive
// until an asynchronous operation completes.
typedef struct {
  Call call;
  char sender[256];
} Pending;
static Pending search, download, preview[PREVIEW_COUNT];

static void defer(Pending *p, const Call *c) {
  strcpy(p->sender, c->sender);
  p->call = (Call){.sender = p->sender, .serial = c->serial, .flags = c->flags};
}
void queue_bus_init(const Queue *q, const Order *o, const Results *library,
                    void *ctx, QueueCommand command, QueueDownload save) {
  queue = q;
  order = o;
  saved = library;
  callback_ctx = ctx;
  on_command = command;
  on_download = save;
}
void queue_bus_close(void) {
  library_bus_close();
  cancel_search(BUS_SEARCH);
  preview_cancel();
}
void queue_bus_saved_changed(void) {
  bus_signal(PLAYER_PATH, QUEUE_INTERFACE, "SavedChanged", "", NULL);
}
void queue_bus_download_done(const char *error) {
  if (!download.call.serial)
    return;
  if (error)
    bus_error(&download.call, error);
  else {
    Message m = {0};
    put_text(&m, download_path());
    bus_reply(&download.call, "s", &m);
  }
  download.call.serial = 0;
}
void queue_bus_changed(void) {
  bus_signal(PLAYER_PATH, QUEUE_INTERFACE, "QueueChanged", "", NULL);
}

static void reply_tracks(Call *c, const Track *tracks, size_t count) {
  // Each string has a four-byte length and up to three bytes of padding.
  // Allow eight bytes each for the two integers and struct alignment.
  size_t row = sizeof tracks->id + sizeof tracks->title +
               sizeof tracks->artists + sizeof tracks->album +
               sizeof tracks->duration + 5 * 7 + 16;
  size_t capacity = 8 + count * row;
  unsigned char *data = malloc(capacity);
  if (!data) {
    bus_error(c, "org.freedesktop.DBus.Error.NoMemory");
    return;
  }
  Message m = {.external = data, .capacity = capacity};
  size_t a = begin_array(&m, 8);
  for (size_t i = 0; i < count; i++) {
    const Track *t = &tracks[i];
    begin_struct(&m);
    put32(&m, (uint32_t)i);
    put_text(&m, t->id);
    put_text(&m, t->title);
    put_text(&m, t->artists);
    put_text(&m, t->album);
    put_text(&m, t->duration);
    put32(&m, !strcmp(t->id, order->current));
  }
  end_array(&m, a);
  if (m.bad)
    bus_error(c, "org.freedesktop.DBus.Error.LimitsExceeded");
  else
    bus_reply(c, ROWS, &m);
  free(data);
}

static void search_call(Call *c, const char *query) {
  if (!query[strspn(query, " \t\r\n")] || strlen(query) >= 512)
    bus_error(c, INVALID);
  else if (searching(BUS_SEARCH))
    bus_error(c, ERROR "Busy");
  else if (!start_search(BUS_SEARCH, query, &results))
    bus_error(c, ERROR "SearchFailed");
  else
    defer(&search, c);
}
static void preview_call(Call *c, const char *id, enum Preview kind) {
  if (preview[kind].call.serial)
    bus_error(c, ERROR "Busy");
  else if (!preview_start(kind, id))
    bus_error(c, ERROR "LookupFailed");
  else
    defer(&preview[kind], c);
}
static void reply_lyrics(Call *c, const char *text) {
  if (!text || !*text) {
    bus_error(c, ERROR "LyricsUnavailable");
    return;
  }
  // A D-Bus string includes a 32-bit length and a trailing NUL.
  Message m = {0};
  size_t size = strlen(text) + 5;
  if (size > sizeof m.bytes) {
    m.external = malloc(size);
    if (!m.external) {
      bus_error(c, "org.freedesktop.DBus.Error.NoMemory");
      return;
    }
    m.capacity = size;
  }
  put_text(&m, text);
  bus_reply(c, "s", &m);
  free(m.external);
}
void queue_bus_poll(void) {
  if (searching(BUS_SEARCH)) {
    pump(BUS_SEARCH, -1, 0);
    if (!searching(BUS_SEARCH)) {
      if (*results.error)
        bus_error(&search.call, ERROR "SearchFailed");
      else
        reply_tracks(&search.call, results.tracks, results.count);
    }
  }
  static Watch response;
  for (int i = 0; i < PREVIEW_COUNT; i++) {
    Call *c = &preview[i].call;
    if (!c->serial || !preview_poll(i, &response))
      continue;
    if (*response.error)
      bus_error(c, ERROR "LookupFailed");
    else if (i == ORIGINAL_TEXT || i == ROMAN_TEXT)
      reply_lyrics(c, response.lyrics);
    else {
      WatchList *list = i == RADIO ? &radio : &related;
      *list = i == RADIO ? response.queue : response.recommended;
      reply_tracks(c, list->tracks, list->count);
    }
    watch_free(&response);
    c->serial = 0;
  }
}
Track queue_bus_lookup(const char *id) {
  const struct {
    const Track *tracks;
    size_t count;
  } lists[] = {{results.tracks, results.count}, {radio.tracks, radio.count},
               {related.tracks, related.count}, {local.tracks, local.count}};
  for (size_t i = 0; i < sizeof lists / sizeof *lists; i++) {
    size_t j = track_index(lists[i].tracks, lists[i].count, id);
    if (j < lists[i].count)
      return lists[i].tracks[j];
  }
  Track t = {0};
  strcpy(t.id, id);
  return t;
}
static const struct Method {
  const char *name, *sig;
  enum QueueAction action;
} methods[] = {
    {"Add", "s", ADD_ID},           {"PlayNext", "s", NEXT_ID},
    {"Play", "s", PLAY_ID},         {"PlayAt", "u", PLAY_AT},
    {"Remove", "u", REMOVE_AT},     {"Move", "uu", MOVE_ENTRY},
    {"Clear", "", CLEAR_QUEUE},     {"Save", "s", SAVE_ID},
    {"Unsave", "s", UNSAVE_ID},     {"PlaySaved", "u", PLAY_SAVED},
    {"PlayLocal", "u", PLAY_LOCAL}, {"StartAutoplay", "s", START_AUTOPLAY}};

static bool valid(const Reader *r) { return !r->bad && r->at == r->n; }
bool queue_bus_call(Call *c) {
  bool changed;
  if (library_bus_call(c, &changed))
    return changed;
  Reader *r = &c->body;
  const char *name = c->member;
  if (strlen(c->sender) >= sizeof search.sender)
    goto invalid;
  static const char *const lookups[PREVIEW_COUNT] = {
      [RADIO] = "Autoplay",
      [RELATED] = "Recommendations",
      [ORIGINAL_TEXT] = "Lyrics",
      [ROMAN_TEXT] = "RomanizedLyrics"};
  if (!strcmp(name, "Search")) {
    const char *query = read_text(r);
    if (strcmp(c->sig, "s") || !valid(r))
      goto invalid;
    search_call(c, query);
    return false;
  }
  for (int i = 0; i < PREVIEW_COUNT; i++) {
    if (strcmp(name, lookups[i]))
      continue;
    const char *id = read_text(r);
    if (strcmp(c->sig, "s") || !valid(r) || !valid_id(id))
      goto invalid;
    preview_call(c, id, i);
    return false;
  }
  if (!strcmp(name, "ListQueue") || !strcmp(name, "ListSaved") ||
      !strcmp(name, "ListLocal")) {
    if (*c->sig || r->n)
      goto invalid;
    if (!strcmp(name, "ListQueue"))
      reply_tracks(c, queue->tracks, queue->count);
    else if (!strcmp(name, "ListSaved"))
      reply_tracks(c, saved->tracks, saved->count);
    else {
      playback_library(&local);
      reply_tracks(c, local.tracks, local.count);
    }
    return false;
  }
  if (!strcmp(name, "Download")) {
    if (strcmp(c->sig, "sss"))
      goto invalid;
    const char *id = read_text(r);
    const char *dir = read_text(r);
    const char *file = read_text(r);
    if (!valid(r) || !valid_id(id) || !*dir || !*file || strchr(file, '/') ||
        !strcmp(file, ".") || !strcmp(file, "..") || !strcmp(file, ".webm"))
      goto invalid;
    Track t = queue_bus_lookup(id);
    const char *error = on_download(callback_ctx, &t, dir, file);
    if (error)
      bus_error(c, error);
    else
      defer(&download, c);
    return true;
  }
  for (size_t i = 0; i < sizeof methods / sizeof *methods; i++) {
    const struct Method *method = &methods[i];
    if (strcmp(name, method->name))
      continue;
    if (strcmp(c->sig, method->sig))
      goto invalid;
    Track t = {0};
    size_t from = 0, to = 0;
    if (*c->sig == 's') {
      const char *id = read_text(r);
      if (!valid_id(id))
        goto invalid;
      t = queue_bus_lookup(id);
    } else if (*c->sig == 'u') {
      from = read32(r);
      if (c->sig[1])
        to = read32(r);
    }
    if (!valid(r))
      goto invalid;
    if (method->action == PLAY_SAVED || method->action == PLAY_LOCAL) {
      // Use the last ListLocal ordering so a directory change cannot
      // silently redirect an index to a different track.
      if (method->action == PLAY_LOCAL && !local.count)
        playback_library(&local);
      const Results *list = method->action == PLAY_LOCAL ? &local : saved;
      if (from >= list->count)
        goto range;
      t = list->tracks[from];
    } else if (*c->sig == 'u' && (from >= queue->count || to >= queue->count))
      goto range;
    const char *error = on_command(callback_ctx, method->action, &t, from, to);
    if (error)
      bus_error(c, error);
    else
      bus_reply(c, "", NULL);
    return true;
  }
  bus_error(c, "org.freedesktop.DBus.Error.UnknownMethod");
  return false;
range:
  bus_error(c, ERROR "OutOfRange");
  return false;
invalid:
  bus_error(c, INVALID);
  return false;
}
