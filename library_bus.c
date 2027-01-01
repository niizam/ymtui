#include "library_bus.h"
#include <stdlib.h>
#include <string.h>

#define INTERFACE "org.ymtui.Queue"
#define PATH "/org/mpris/MediaPlayer2"
#define INVALID "org.freedesktop.DBus.Error.InvalidArgs"
#define NO_MEMORY "org.freedesktop.DBus.Error.NoMemory"
#define LIMITS "org.freedesktop.DBus.Error.LimitsExceeded"
#define FAILED "org.freedesktop.DBus.Error.Failed"
#define BUSY INTERFACE ".Error.Busy"

#define PLAYLIST_ROWS "a(ussuu)"
#define TRACK_ROWS "a(usssssssb)"
#define LINK_ROWS "a(usssss)"
#define INFO_SIG "ssssuu"

#define ARG(name, type) "<arg name='" name "' type='" type "'/>"
#define OUT(name, type) "<arg name='" name "' type='" type "' direction='out'/>"
#define ID ARG("playlist_id", "u")
#define PAGE ARG("offset", "u") ARG("limit", "u")
#define HANDLE ARG("handle", "u")
#define TRACK ARG("video_id", "s")
#define INDEX ARG("index", "u")
#define NAME ARG("name", "s")
#define ID_OUT OUT("playlist_id", "u")
#define GEN_OUT OUT("handle", "u")

#define METHOD(name, args) "<method name='" name "'>" args "</method>"
// clang-format off
const char library_xml[] =
    METHOD("ListPlaylists", PAGE OUT("playlists", PLAYLIST_ROWS))
    METHOD("CreatePlaylist", NAME ID_OUT)
    METHOD("RenamePlaylist", ID NAME)
    METHOD("DeletePlaylist", ID)
    METHOD("AddPlaylistTrack", ID TRACK)
    METHOD("RemovePlaylistTrack", ID INDEX)
    METHOD("MovePlaylistTrack", ID ARG("from", "u") ARG("to", "u"))
    METHOD("PlayPlaylist", ID INDEX)
    METHOD("ListPlaylistTracks",
           ID PAGE ARG("include_hidden", "b") OUT("tracks", TRACK_ROWS))
    METHOD("ImportPlaylist", ARG("url_or_id", "s") ID_OUT)
    METHOD("RefreshPlaylist", ID ID_OUT)
    METHOD("HidePlaylistTrack", ID TRACK)
    METHOD("ShowPlaylistTrack", ID TRACK)
    METHOD("BrowseArtist", ARG("url_or_id", "s") GEN_OUT)
    METHOD("BrowseAlbum", ARG("id", "s") GEN_OUT)
    METHOD("SaveAlbumPlaylist", HANDLE ID_OUT)
    METHOD("BrowseSection", ARG("id", "s") ARG("params", "s") GEN_OUT)
    METHOD("GetBrowseInfo",
           HANDLE OUT("browse_id", "s") OUT("title", "s")
           OUT("subtitle", "s") OUT("description", "s")
           OUT("track_count", "u") OUT("link_count", "u"))
    METHOD("ListBrowseTracks", HANDLE PAGE OUT("tracks", TRACK_ROWS))
    METHOD("ListBrowseLinks", HANDLE PAGE OUT("links", LINK_ROWS))
    "<signal name='PlaylistsChanged'>" ID "</signal>";
// clang-format on

static void *callback_ctx;
static LibraryCommand on_command;
static struct {
  Call call;
  char sender[256];
} pending;

void library_bus_init(void *ctx, LibraryCommand command) {
  library_bus_close();
  callback_ctx = ctx;
  on_command = command;
}

void library_bus_close(void) {
  callback_ctx = NULL;
  on_command = NULL;
  pending.call.serial = 0;
}

bool library_bus_pending(void) { return pending.call.serial != 0; }

void library_bus_changed(uint32_t playlist_id) {
  Message m = {0};
  put32(&m, playlist_id);
  bus_signal(PATH, INTERFACE, "PlaylistsChanged", "u", &m);
}

static void reply_id(Call *c, uint32_t id) {
  if (!id) {
    bus_error(c, FAILED);
    return;
  }
  Message m = {0};
  put32(&m, id);
  bus_reply(c, "u", &m);
}

void library_bus_complete(const char *error, uint32_t id) {
  if (!library_bus_pending())
    return;
  Call c = pending.call;
  pending.call.serial = 0;
  if (error)
    bus_error(&c, error);
  else
    reply_id(&c, id);
}

/* D-Bus strings must be valid UTF-8. Keep each field bounded before packing
 * and reject malformed code points, including overlong encodings and
 * surrogate values. No locale or independent UTF-8 dependency is required. */
static bool valid_text(const char *s, size_t max) {
  if (!s)
    return false;
  size_t n = strnlen(s, max + 1);
  if (n > max)
    return false;
  const unsigned char *p = (const unsigned char *)s;
  while (n) {
    unsigned v = *p++, rest, low = 0x80, high = 0xbf;
    n--;
    if (v < 0x80)
      continue;
    if (v >= 0xc2 && v <= 0xdf)
      rest = 1;
    else if (v >= 0xe0 && v <= 0xef) {
      rest = 2;
      if (v == 0xe0)
        low = 0xa0;
      if (v == 0xed)
        high = 0x9f;
    } else if (v >= 0xf0 && v <= 0xf4) {
      rest = 3;
      if (v == 0xf0)
        low = 0x90;
      if (v == 0xf4)
        high = 0x8f;
    } else
      return false;
    if (n < rest || *p < low || *p > high)
      return false;
    p++;
    n--;
    while (--rest) {
      if (*p < 0x80 || *p > 0xbf)
        return false;
      p++;
      n--;
    }
  }
  return true;
}

static void text(Message *m, const char *s, size_t max) {
  if (!s)
    s = "";
  if (!valid_text(s, max)) {
    m->bad = true;
    return;
  }
  put_text(m, s);
}

static bool video_id(const char *s) {
  return strlen(s) == 11 && strspn(s, "0123456789abcdefghijklmnopqrstuvwxyz"
                                      "ABCDEFGHIJKLMNOPQRSTUVWXYZ_-") == 11;
}

static void pack_track(Message *m, const LibraryTrackRow *row) {
  begin_struct(m);
  put32(m, row->index);
  text(m, row->video_id, 11);
  text(m, row->title, 511);
  text(m, row->artists, 511);
  text(m, row->album, 511);
  text(m, row->duration, 23);
  text(m, row->artist_id, 127);
  text(m, row->album_id, 127);
  put32(m, row->hidden);
}

static void pack_playlist(Message *m, const LibraryPlaylistRow *row) {
  begin_struct(m);
  if (!row->id || row->hidden > row->total) {
    m->bad = true;
    return;
  }
  put32(m, row->id);
  text(m, row->name, 127);
  text(m, row->source, 127);
  put32(m, row->total);
  put32(m, row->hidden);
}

static void pack_link(Message *m, const LibraryLinkRow *row) {
  begin_struct(m);
  put32(m, row->kind);
  text(m, row->id, 127);
  text(m, row->params, 1023);
  text(m, row->title, 511);
  text(m, row->subtitle, 511);
  text(m, row->section, 127);
}

static void reply_list(Call *c, const LibraryRequest *r,
                       const LibraryReply *reply) {
  if (reply->count > r->limit || reply->count > LIBRARY_PAGE_MAX) {
    bus_error(c, LIMITS);
    return;
  }
  /* Even the largest allowed page (links) is bounded by the field sizes
   * above to < 256 KiB, safely within the bus transport's 1 MiB buffer. */
  size_t cap = 256 * 1024;
  unsigned char *data = malloc(cap);
  if (!data) {
    bus_error(c, NO_MEMORY);
    return;
  }
  Message m = {.external = data, .capacity = cap};
  size_t a = begin_array(&m, 8);
  const char *sig = r->op == LB_LIST_PLAYLISTS ? PLAYLIST_ROWS
                    : r->op == LB_BROWSE_LINKS ? LINK_ROWS
                                               : TRACK_ROWS;
  for (size_t i = 0; i < reply->count && !m.bad; i++) {
    if (r->op == LB_LIST_PLAYLISTS)
      pack_playlist(&m, &reply->playlists[i]);
    else if (r->op == LB_BROWSE_LINKS)
      pack_link(&m, &reply->links[i]);
    else
      pack_track(&m, &reply->tracks[i]);
  }
  end_array(&m, a);
  if (m.bad)
    bus_error(c, LIMITS);
  else
    bus_reply(c, sig, &m);
  free(data);
}

static void reply_info(Call *c, const LibraryBrowseInfo *info) {
  Message m = {0};
  text(&m, info->id, 127);
  text(&m, info->title, 511);
  text(&m, info->subtitle, 511);
  text(&m, info->description, 2047);
  put32(&m, info->tracks);
  put32(&m, info->links);
  if (m.bad)
    bus_error(c, LIMITS);
  else
    bus_reply(c, INFO_SIG, &m);
}

static bool deferred_op(enum LibraryOp op) {
  return op == LB_IMPORT_PLAYLIST || op == LB_REFRESH_PLAYLIST ||
         op == LB_BROWSE_ARTIST || op == LB_BROWSE_ALBUM ||
         op == LB_BROWSE_SECTION;
}

static bool page_op(enum LibraryOp op) {
  return op == LB_LIST_PLAYLISTS || op == LB_LIST_TRACKS ||
         op == LB_BROWSE_TRACKS || op == LB_BROWSE_LINKS;
}

static const struct Method {
  const char *name, *sig;
  enum LibraryOp op;
} methods[] = {{"ListPlaylists", "uu", LB_LIST_PLAYLISTS},
               {"CreatePlaylist", "s", LB_CREATE_PLAYLIST},
               {"RenamePlaylist", "us", LB_RENAME_PLAYLIST},
               {"DeletePlaylist", "u", LB_DELETE_PLAYLIST},
               {"AddPlaylistTrack", "us", LB_ADD_TRACK},
               {"RemovePlaylistTrack", "uu", LB_REMOVE_TRACK},
               {"MovePlaylistTrack", "uuu", LB_MOVE_TRACK},
               {"PlayPlaylist", "uu", LB_PLAY_PLAYLIST},
               {"ListPlaylistTracks", "uuub", LB_LIST_TRACKS},
               {"ImportPlaylist", "s", LB_IMPORT_PLAYLIST},
               {"RefreshPlaylist", "u", LB_REFRESH_PLAYLIST},
               {"HidePlaylistTrack", "us", LB_HIDE_TRACK},
               {"ShowPlaylistTrack", "us", LB_SHOW_TRACK},
               {"BrowseArtist", "s", LB_BROWSE_ARTIST},
               {"BrowseAlbum", "s", LB_BROWSE_ALBUM},
               {"SaveAlbumPlaylist", "u", LB_SAVE_ALBUM},
               {"BrowseSection", "ss", LB_BROWSE_SECTION},
               {"GetBrowseInfo", "u", LB_BROWSE_INFO},
               {"ListBrowseTracks", "uuu", LB_BROWSE_TRACKS},
               {"ListBrowseLinks", "uuu", LB_BROWSE_LINKS}};

static bool read_request(Call *c, const struct Method *method,
                         LibraryRequest *out) {
  if (strcmp(c->sig, method->sig))
    return false;
  Reader *r = &c->body;
  *out = (LibraryRequest){.op = method->op, .text = "", .params = ""};
  enum LibraryOp op = out->op;
  if (op != LB_LIST_PLAYLISTS && method->sig[0] == 'u') {
    out->id = read32(r);
    if (!out->id)
      return false;
  }
  if (page_op(op)) {
    out->offset = read32(r);
    out->limit = read32(r);
    if (!out->limit)
      out->limit = LIBRARY_PAGE_MAX;
    if (out->limit > LIBRARY_PAGE_MAX || out->offset > UINT32_MAX - out->limit)
      return false;
    if (op == LB_LIST_TRACKS) {
      uint32_t b = read32(r);
      if (b > 1)
        return false;
      out->include_hidden = b != 0;
    }
  } else if (op == LB_REMOVE_TRACK || op == LB_MOVE_TRACK ||
             op == LB_PLAY_PLAYLIST) {
    out->index = read32(r);
    if (op == LB_MOVE_TRACK)
      out->to = read32(r);
  } else if (strchr(method->sig, 's')) {
    out->text = read_text(r);
    if (op == LB_CREATE_PLAYLIST || op == LB_RENAME_PLAYLIST) {
      if (!valid_text(out->text, 127) ||
          !out->text[strspn(out->text, " \t\r\n")])
        return false;
    } else if (op == LB_ADD_TRACK || op == LB_HIDE_TRACK ||
               op == LB_SHOW_TRACK) {
      if (!video_id(out->text))
        return false;
    } else {
      if (!*out->text || !valid_text(out->text, 2048))
        return false;
      if (op == LB_BROWSE_SECTION) {
        out->params = read_text(r);
        if (!valid_text(out->params, 1023))
          return false;
      }
    }
  }
  return !r->bad && r->at == r->n;
}

bool library_bus_call(Call *c, bool *changed) {
  *changed = false;
  const struct Method *method = NULL;
  for (size_t i = 0; i < sizeof methods / sizeof *methods; i++)
    if (!strcmp(c->member, methods[i].name)) {
      method = &methods[i];
      break;
    }
  if (!method)
    return false;

  LibraryRequest request;
  if (!read_request(c, method, &request)) {
    bus_error(c, INVALID);
    return true;
  }

  bool asynchronous = deferred_op(request.op);
  if (asynchronous &&
      (!*c->sender || strlen(c->sender) >= sizeof pending.sender)) {
    bus_error(c, INVALID);
    return true;
  }
  if (asynchronous && library_bus_pending()) {
    bus_error(c, BUSY);
    return true;
  }
  if (!on_command) {
    bus_error(c, FAILED);
    return true;
  }

  LibraryReply reply = {0};
  const char *error = on_command(callback_ctx, &request, &reply);
  if (error)
    bus_error(c, error);
  else if (reply.deferred) {
    if (!asynchronous)
      bus_error(c, FAILED);
    else {
      strcpy(pending.sender, c->sender);
      pending.call = (Call){
          .sender = pending.sender, .serial = c->serial, .flags = c->flags};
    }
  } else {
    if (page_op(request.op))
      reply_list(c, &request, &reply);
    else if (request.op == LB_BROWSE_INFO)
      reply_info(c, &reply.info);
    else if (asynchronous || request.op == LB_CREATE_PLAYLIST ||
             request.op == LB_SAVE_ALBUM)
      reply_id(c, reply.id);
    else
      bus_reply(c, "", NULL);
  }
  if (!error && reply.changed) {
    *changed = true;
    if (reply.changed_id)
      library_bus_changed(reply.changed_id);
  }
  return true;
}
