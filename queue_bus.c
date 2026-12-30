#include "queue_bus.h"
#include <stdlib.h>
#include <string.h>

#define INVALID "org.freedesktop.DBus.Error.InvalidArgs"
#define ERROR QUEUE_INTERFACE ".Error."
#define ROWS "a(usssssb)"
#define TRACKS "<arg name='tracks' type='" ROWS "' direction='out'/>"
#define ID "<arg name='video_id' type='s'/>"
#define INDEX "<arg name='index' type='u'/>"
const char queue_xml[] =
    "<interface name='" QUEUE_INTERFACE "'>"
    "<method name='Search'><arg name='query' type='s'/>" TRACKS "</method>"
    "<method name='ListQueue'>" TRACKS "</method>"
    "<method name='Add'>" ID "</method>"
    "<method name='PlayNext'>" ID "</method>"
    "<method name='Play'>" ID "</method>"
    "<method name='PlayAt'>" INDEX "</method>"
    "<method name='Remove'>" INDEX "</method>"
    "<method name='Move'><arg name='from' type='u'/><arg name='to' "
    "type='u'/></method>"
    "<method name='Clear'/>"
    "<signal name='QueueChanged'/></interface>";

static const Queue *queue;
static const Order *order;
static Results results;
static Call pending;
static char sender[256];

void queue_bus_init(const Queue *q, const Order *o) {
  queue = q;
  order = o;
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

// The caller's header and body point into the bus receive buffer. Keep only
// the reply address while libcurl advances independently of the UI search.
static void search_call(Call *c, const char *query) {
  if (!query[strspn(query, " \t\r\n")] || strlen(query) >= 512 ||
      strlen(c->sender) >= sizeof sender) {
    bus_error(c, INVALID);
    return;
  }
  if (searching(BUS_SEARCH)) {
    bus_error(c, ERROR "Busy");
    return;
  }
  if (!start_search(BUS_SEARCH, query, &results)) {
    bus_error(c, ERROR "SearchFailed");
    return;
  }
  strcpy(sender, c->sender);
  pending = (Call){.sender = sender, .serial = c->serial, .flags = c->flags};
}
void queue_bus_poll(void) {
  if (!searching(BUS_SEARCH))
    return;
  pump(BUS_SEARCH, -1, 0);
  if (searching(BUS_SEARCH))
    return;
  if (*results.error)
    bus_error(&pending, ERROR "SearchFailed");
  else
    reply_tracks(&pending, results.tracks, results.count);
}

static const struct Method {
  const char *name, *sig;
  enum QueueAction action;
} methods[] = {{"Add", "s", ADD_ID},       {"PlayNext", "s", NEXT_ID},
               {"Play", "s", PLAY_ID},     {"PlayAt", "u", PLAY_AT},
               {"Remove", "u", REMOVE_AT}, {"Move", "uu", MOVE_ENTRY},
               {"Clear", "", CLEAR_QUEUE}};

bool queue_bus_call(Call *c) {
  Reader *r = &c->body;
  if (!strcmp(c->member, "Search")) {
    const char *query = read_text(r);
    if (strcmp(c->sig, "s") || r->bad || r->at != r->n)
      goto invalid;
    search_call(c, query);
    return false;
  }
  if (!strcmp(c->member, "ListQueue")) {
    if (*c->sig || r->n)
      goto invalid;
    reply_tracks(c, queue->tracks, queue->count);
    return false;
  }
  for (size_t i = 0; i < sizeof methods / sizeof *methods; i++) {
    const struct Method *method = &methods[i];
    if (strcmp(c->member, method->name))
      continue;
    if (strcmp(c->sig, method->sig))
      goto invalid;
    Track t = {0};
    size_t from = 0, to = 0;
    if (*c->sig == 's') {
      const char *id = read_text(r);
      if (!valid_id(id))
        goto invalid;
      strcpy(t.id, id);
      for (size_t j = 0; j < results.count; j++)
        if (!strcmp(results.tracks[j].id, id))
          t = results.tracks[j];
    } else if (*c->sig == 'u') {
      from = read32(r);
      if (c->sig[1])
        to = read32(r);
    }
    if (r->bad || r->at != r->n)
      goto invalid;
    if (*c->sig == 'u' && (from >= queue->count || to >= queue->count)) {
      bus_error(c, ERROR "OutOfRange");
      return false;
    }
    const char *error = queue_command(method->action, &t, from, to);
    if (error)
      bus_error(c, error);
    else
      bus_reply(c, "", NULL);
    return true;
  }
  bus_error(c, "org.freedesktop.DBus.Error.UnknownMethod");
  return false;
invalid:
  bus_error(c, INVALID);
  return false;
}
