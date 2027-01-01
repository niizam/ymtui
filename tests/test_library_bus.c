/* Link against bus.c and compile library_bus.c with
 * -Dbus_reply=library_test_reply -Dbus_error=library_test_error
 * -Dbus_signal=library_test_signal to exercise genuine wire encoding
 * while capturing replies without a real D-Bus connection. */
#include "../library_bus.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ERROR "org.ymtui.Queue.Error."
#define INVALID "org.freedesktop.DBus.Error.InvalidArgs"
#define LIMITS "org.freedesktop.DBus.Error.LimitsExceeded"

static struct {
  unsigned replies, errors, signals, calls;
  char sig[64], error[128], sender[256];
  unsigned char body[256 * 1024];
  size_t n;
  uint32_t serial, signal_id;
  unsigned flags;
  bool redraw;
} observed;

static enum LibraryOp expected_op;
static LibraryRequest expected_request;
static LibraryReply expected_reply;
static const char *expected_error;

static void clear_observation(void) { memset(&observed, 0, sizeof observed); }

void library_test_reply(const Call *c, const char *sig, const Message *m) {
  observed.replies++;
  assert(strlen(c->sender) < sizeof observed.sender);
  strcpy(observed.sender, c->sender);
  observed.serial = c->serial;
  observed.flags = c->flags;
  strcpy(observed.sig, sig);
  observed.n = m ? m->n : 0;
  assert(observed.n <= sizeof observed.body);
  if (observed.n)
    memcpy(observed.body, m->external ? m->external : m->bytes, observed.n);
}
void library_test_error(const Call *c, const char *name) {
  observed.errors++;
  observed.serial = c->serial;
  strcpy(observed.sender, c->sender);
  strcpy(observed.error, name);
}
void library_test_signal(const char *path, const char *iface,
                         const char *member, const char *sig,
                         const Message *m) {
  assert(!strcmp(path, "/org/mpris/MediaPlayer2"));
  assert(!strcmp(iface, "org.ymtui.Queue"));
  assert(!strcmp(member, "PlaylistsChanged"));
  assert(!strcmp(sig, "u"));
  observed.signals++;
  Reader r = {.p = m->bytes, .n = m->n};
  observed.signal_id = read32(&r);
  assert(!r.bad && r.at == r.n);
}

static const char *command(void *ctx, const LibraryRequest *r,
                           LibraryReply *out) {
  assert(ctx == &expected_request);
  observed.calls++;
  assert(r->op == expected_op && r->id == expected_request.id);
  assert(r->offset == expected_request.offset &&
         r->limit == expected_request.limit);
  assert(r->index == expected_request.index && r->to == expected_request.to);
  assert(r->include_hidden == expected_request.include_hidden);
  assert(!strcmp(r->text, expected_request.text ? expected_request.text : ""));
  assert(!strcmp(r->params,
                 expected_request.params ? expected_request.params : ""));
  *out = expected_reply;
  return expected_error;
}

static bool call(const char *method, const char *sig, Message *m) {
  Call c = {.member = method,
            .sig = sig,
            .sender = ":1.17",
            .serial = 12,
            .flags = 1,
            .body = {.p = m ? m->bytes : NULL, .n = m ? m->n : 0}};
  return library_bus_call(&c, &observed.redraw);
}

static void prep(enum LibraryOp op) {
  clear_observation();
  expected_op = op;
  expected_request = (LibraryRequest){0};
  expected_reply = (LibraryReply){0};
  expected_error = NULL;
}

static Reader reader(const char *sig) {
  assert(observed.replies == 1 && !observed.errors &&
         !strcmp(observed.sig, sig));
  return (Reader){.p = observed.body, .n = observed.n};
}

static void equal_text(Reader *r, const char *s) {
  assert(!strcmp(read_text(r), s));
}

static Reader list_reader(const char *sig) {
  Reader r = reader(sig);
  uint32_t n = read32(&r);
  r.at = (r.at + 7) & ~(size_t)7;
  assert(n == r.n - r.at);
  return r;
}

static void test_list(void) {
  prep(LB_LIST_PLAYLISTS);
  expected_request.offset = 2;
  expected_request.limit = LIBRARY_PAGE_MAX;
  expected_reply.count = 1;
  expected_reply.playlists[0] = (LibraryPlaylistRow){42, "Local", "", 4, 0};
  Message m = {0};
  put32(&m, 2);
  put32(&m, 0);
  assert(call("ListPlaylists", "uu", &m));
  assert(observed.calls == 1);
  Reader r = list_reader("a(ussuu)");
  assert(read32(&r) == 42);
  equal_text(&r, "Local");
  equal_text(&r, "");
  assert(read32(&r) == 4 && read32(&r) == 0);
  assert(!r.bad && r.at == r.n);
}

static void test_tracks(void) {
  prep(LB_LIST_TRACKS);
  expected_request.id = 7;
  expected_request.offset = 1;
  expected_request.limit = 10;
  expected_request.include_hidden = true;
  expected_reply.count = 1;
  expected_reply.tracks[0] =
      (LibraryTrackRow){8,      "abcdefghijk", "TEST",      "合成", "ALBUM",
                        "3:15", "UCabc",       "MPREb_abc", true};
  Message m = {0};
  put32(&m, 7);
  put32(&m, 1);
  put32(&m, 10);
  put32(&m, 1);
  assert(call("ListPlaylistTracks", "uuub", &m));
  Reader r = list_reader("a(usssssssb)");
  assert(read32(&r) == 8);
  equal_text(&r, "abcdefghijk");
  equal_text(&r, "TEST");
  equal_text(&r, "合成");
  equal_text(&r, "ALBUM");
  equal_text(&r, "3:15");
  equal_text(&r, "UCabc");
  equal_text(&r, "MPREb_abc");
  assert(read32(&r) == 1 && !r.bad && r.at == r.n);

  // The same method cannot return more rows than the requested page.
  clear_observation();
  expected_reply.count = 11;
  assert(call("ListPlaylistTracks", "uuub", &m));
  assert(observed.errors == 1 && !strcmp(observed.error, LIMITS));
}

static void test_info_and_links(void) {
  prep(LB_BROWSE_INFO);
  expected_request.id = 13;
  expected_reply.info =
      (LibraryBrowseInfo){"UCabc", "Artist", "Subtitle", "Desc", 2, 1};
  Message m = {0};
  put32(&m, 13);
  assert(call("GetBrowseInfo", "u", &m));
  Reader r = reader("ssssuu");
  equal_text(&r, "UCabc");
  equal_text(&r, "Artist");
  equal_text(&r, "Subtitle");
  equal_text(&r, "Desc");
  assert(read32(&r) == 2 && read32(&r) == 1 && !r.bad && r.at == r.n);

  prep(LB_BROWSE_LINKS);
  expected_request.id = 13;
  expected_request.limit = 1;
  expected_reply.count = 1;
  expected_reply.links[0] =
      (LibraryLinkRow){2, "MPREb_abc", "param", "Album", "2026", "Albums"};
  put32(&m, 0);
  put32(&m, 1);
  assert(call("ListBrowseLinks", "uuu", &m));
  r = list_reader("a(usssss)");
  assert(read32(&r) == 2);
  equal_text(&r, "MPREb_abc");
  equal_text(&r, "param");
  equal_text(&r, "Album");
  equal_text(&r, "2026");
  equal_text(&r, "Albums");
  assert(!r.bad && r.at == r.n);
}

static void test_mutation(void) {
  prep(LB_CREATE_PLAYLIST);
  expected_request.text = "New playlist";
  expected_reply.id = 17;
  expected_reply.changed = true;
  expected_reply.changed_id = 17;
  Message m = {0};
  put_text(&m, expected_request.text);
  assert(call("CreatePlaylist", "s", &m));
  Reader r = reader("u");
  assert(read32(&r) == 17 && r.at == r.n && !r.bad);
  assert(observed.redraw && observed.signals == 1 && observed.signal_id == 17);

  prep(LB_SAVE_ALBUM);
  expected_request.id = 88;
  expected_reply.id = 18;
  expected_reply.changed = true;
  expected_reply.changed_id = 18;
  m = (Message){0};
  put32(&m, 88);
  assert(call("SaveAlbumPlaylist", "u", &m));
  r = reader("u");
  assert(read32(&r) == 18 && !r.bad && r.at == r.n);
  assert(observed.redraw && observed.signals == 1 && observed.signal_id == 18);

  prep(LB_RENAME_PLAYLIST);
  expected_request.id = 17;
  expected_request.text = "Renamed";
  m = (Message){0};
  put32(&m, 17);
  put_text(&m, expected_request.text);
  assert(call("RenamePlaylist", "us", &m));
  assert(observed.replies == 1 && !observed.errors && !observed.n);

  prep(LB_MOVE_TRACK);
  expected_request.id = 17;
  expected_request.index = 5;
  expected_request.to = 0;
  m = (Message){0};
  put32(&m, 17);
  put32(&m, 5);
  put32(&m, 0);
  assert(call("MovePlaylistTrack", "uuu", &m));
  assert(observed.replies == 1 && !observed.errors);

  prep(LB_PLAY_PLAYLIST);
  expected_request.id = 17;
  expected_request.index = 5;
  expected_reply.changed = true;
  m = (Message){0};
  put32(&m, 17);
  put32(&m, 5);
  assert(call("PlayPlaylist", "uu", &m));
  assert(observed.redraw && observed.replies == 1 && !observed.signals);
}

static void test_deferred(void) {
  prep(LB_IMPORT_PLAYLIST);
  expected_request.text = "PLsynthetic";
  expected_reply.deferred = true;
  Message m = {0};
  put_text(&m, expected_request.text);
  char sender[] = ":1.23";
  Call c = {.member = "ImportPlaylist",
            .sig = "s",
            .sender = sender,
            .flags = 1,
            .serial = 55,
            .body = {.p = m.bytes, .n = m.n}};
  assert(library_bus_call(&c, &observed.redraw));
  assert(library_bus_pending() && !observed.replies && observed.calls == 1);
  assert(call("ImportPlaylist", "s", &m));
  assert(observed.errors == 1 && !strcmp(observed.error, ERROR "Busy"));
  assert(observed.calls == 1);
  strcpy(sender, ":1.99");
  memset(m.bytes, 0, m.n);
  clear_observation();
  library_bus_complete(NULL, 73);
  Reader r = reader("u");
  assert(read32(&r) == 73 && !r.bad && observed.serial == 55 &&
         !strcmp(observed.sender, ":1.23") && observed.flags == 1);
  assert(!library_bus_pending());
  library_bus_complete(NULL, 74);
  assert(observed.replies == 1);

  prep(LB_BROWSE_SECTION);
  expected_request.text = "MPADabc";
  expected_request.params = "params";
  expected_reply.deferred = true;
  m = (Message){0};
  put_text(&m, expected_request.text);
  put_text(&m, expected_request.params);
  assert(call("BrowseSection", "ss", &m));
  assert(library_bus_pending());
  library_bus_complete(ERROR "LookupFailed", 0);
  assert(!library_bus_pending() && observed.errors == 1 &&
         !strcmp(observed.error, ERROR "LookupFailed"));
}

static void bad(const char *method, const char *sig, Message *m) {
  clear_observation();
  assert(call(method, sig, m));
  assert(observed.errors == 1 && !strcmp(observed.error, INVALID) &&
         !observed.calls && !observed.replies);
}

static void test_invalid(void) {
  Message m = {0};
  put32(&m, 1);
  put32(&m, 0);
  put32(&m, 100);
  put32(&m, 2); // D-Bus booleans are exactly 0 or 1
  bad("ListPlaylistTracks", "uuub", &m);
  m = (Message){0};
  put32(&m, 0);
  put32(&m, 101);
  bad("ListPlaylists", "uu", &m);
  m = (Message){0};
  put32(&m, UINT32_MAX);
  put32(&m, 2);
  bad("ListPlaylists", "uu", &m);
  m = (Message){0};
  put32(&m, 0);
  bad("DeletePlaylist", "u", &m);
  bad("CreatePlaylist", "u", &m);
  m = (Message){0};
  put32(&m, 1);
  put32(&m, 2);
  bad("DeletePlaylist", "u", &m);
  m = (Message){0};
  put_text(&m, " \t ");
  bad("CreatePlaylist", "s", &m);
  m = (Message){0};
  put_text(&m, "\xc0\x80");
  bad("CreatePlaylist", "s", &m);
  m = (Message){0};
  put32(&m, 17);
  put_text(&m, "bad-id");
  bad("HidePlaylistTrack", "us", &m);

  clear_observation();
  assert(!call("UnknownMethod", "", NULL));
  assert(!observed.replies && !observed.errors && !observed.calls);
}

int main(void) {
  assert(strstr(library_xml, "name='PlayPlaylist'") != NULL);
  assert(strstr(library_xml, "type='a(usssss)'") != NULL);
  library_bus_init(&expected_request, command);
  test_list();
  test_tracks();
  test_info_and_links();
  test_mutation();
  test_deferred();
  test_invalid();
  library_bus_close();
  puts("Library D-Bus adapter tests passed");
}
