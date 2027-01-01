#include "app_library.h"
#include "app.h"
#include "library_bus.h"
#include "queue_bus.h"
#include "tracks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ERROR QUEUE_INTERFACE ".Error."
#define INVALID "org.freedesktop.DBus.Error.InvalidArgs"

const char *app_library_model_error(const char *err) {
  if (!err)
    return NULL;
  if (strstr(err, "not found"))
    return ERROR "NotFound";
  if (strstr(err, "read-only") || strstr(err, "Only imported"))
    return ERROR "ReadOnly";
  if (strstr(err, "name") || strstr(err, "already exists"))
    return ERROR "InvalidName";
  if (strstr(err, "full") || strstr(err, "limit"))
    return ERROR "Full";
  if (strstr(err, "Invalid"))
    return INVALID;
  if (strstr(err, "allocate"))
    return "org.freedesktop.DBus.Error.NoMemory";
  return ERROR "Storage";
}

static const Track *find_track(const Track *tracks, size_t count,
                               const char *id) {
  size_t i = track_index(tracks, count, id);
  return i < count ? tracks + i : NULL;
}

static Track track_for(App *app, const char *id) {
  const Track *t = NULL;
  const struct {
    const Track *tracks;
    size_t count;
  } lists[] = {{app->search.results.tracks, app->search.results.count},
               {app->saved.tracks, app->saved.count},
               {app->local.tracks, app->local.count},
               {app->queue.tracks, app->queue.count},
               {app->bus_catalog.tracks, app->bus_catalog.count}};
  for (size_t i = 0; i < sizeof lists / sizeof *lists && !t; i++)
    t = find_track(lists[i].tracks, lists[i].count, id);
  for (size_t i = 0; i < app->catalog.depth && !t; i++) {
    const BrowseResult *r = &app->catalog.pages[i].result;
    t = find_track(r->tracks, r->count, id);
  }
  for (size_t i = 0; i < app->playlists.count && !t; i++) {
    const Playlist *p = &app->playlists.items[i];
    t = find_track(p->tracks, p->count, id);
  }
  if (t)
    return *t;
  Track result = queue_bus_lookup(id);
  if (!*result.title)
    strcpy(result.title, id);
  track_defaults(&result);
  return result;
}

static LibraryTrackRow track_row(const Track *t, size_t i, bool hidden) {
  return (LibraryTrackRow){.index = (uint32_t)i,
                           .video_id = t->id,
                           .title = t->title,
                           .artists = t->artists,
                           .album = t->album,
                           .duration = t->duration,
                           .artist_id = t->artist_id,
                           .album_id = t->album_id,
                           .hidden = hidden};
}

static const char *remote_command(App *app, const LibraryRequest *r,
                                  LibraryReply *reply) {
  if (app->metadata_action != META_NONE || browse_pending())
    return ERROR "Busy";
  const char *error = NULL;
  const Playlist *p;
  switch (r->op) {
  case LB_IMPORT_PLAYLIST: {
    if (!app->playlists.ready)
      return ERROR "Storage";
    char id[BROWSE_ID_SIZE];
    if (!browse_playlist_id(r->text, id))
      return INVALID;
    error = app_import_playlist(app, r->text);
    break;
  }
  case LB_REFRESH_PLAYLIST:
    if (!app->playlists.ready)
      return ERROR "Storage";
    p = playlist_get_const(&app->playlists, r->id);
    if (!p)
      return ERROR "NotFound";
    if (!*p->source)
      return ERROR "ReadOnly";
    error = app_refresh_playlist(app, r->id);
    break;
  case LB_BROWSE_ARTIST:
  case LB_BROWSE_ALBUM:
  case LB_BROWSE_SECTION:
    error = app_browse_page(app,
                            r->op == LB_BROWSE_ARTIST  ? BROWSE_ARTIST
                            : r->op == LB_BROWSE_ALBUM ? BROWSE_ALBUM
                                                       : BROWSE_SECTION,
                            r->text, r->params, NULL);
    break;
  default:
    return INVALID;
  }
  if (error)
    return strstr(error, "Invalid") ? INVALID : ERROR "LookupFailed";
  app->metadata_bus = true;
  reply->deferred = true;
  return NULL;
}

static const char *browse_rows(App *app, const LibraryRequest *r,
                               LibraryReply *reply) {
  const BrowseResult *b = &app->bus_catalog;
  if (!app->bus_catalog_id || app->bus_catalog_id != r->id)
    return ERROR "NotFound";
  if (r->op == LB_BROWSE_INFO) {
    reply->info = (LibraryBrowseInfo){
        b->id,          b->title,           b->subtitle,
        b->description, (uint32_t)b->count, (uint32_t)b->link_count};
    return NULL;
  }
  size_t count = r->op == LB_BROWSE_TRACKS ? b->count : b->link_count;
  for (size_t i = r->offset; i < count && reply->count < r->limit; i++) {
    size_t row = reply->count++;
    if (r->op == LB_BROWSE_TRACKS)
      reply->tracks[row] = track_row(&b->tracks[i], i, false);
    else {
      const BrowseLink *l = &b->links[i];
      reply->links[row] = (LibraryLinkRow){l->kind,  l->id,       l->params,
                                           l->title, l->subtitle, l->section};
    }
  }
  return NULL;
}

static const char *library_command(void *ctx, const LibraryRequest *r,
                                   LibraryReply *reply) {
  App *app = ctx;
  PlaylistSet *set = &app->playlists;
  switch (r->op) {
  case LB_IMPORT_PLAYLIST:
  case LB_REFRESH_PLAYLIST:
  case LB_BROWSE_ARTIST:
  case LB_BROWSE_ALBUM:
  case LB_BROWSE_SECTION:
    return remote_command(app, r, reply);
  case LB_BROWSE_INFO:
  case LB_BROWSE_TRACKS:
  case LB_BROWSE_LINKS:
    return browse_rows(app, r, reply);
  default:
    break;
  }
  if (!set->ready)
    return ERROR "Storage";
  if (r->op == LB_LIST_PLAYLISTS) {
    for (size_t i = r->offset; i < set->count && reply->count < r->limit; i++) {
      const Playlist *p = &set->items[i];
      reply->playlists[reply->count++] =
          (LibraryPlaylistRow){p->id, p->name, p->source, (uint32_t)p->count,
                               (uint32_t)playlist_hidden_rows(p)};
    }
    return NULL;
  }
  PlaylistId id = r->id;
  const char *error = NULL;
  if (r->op == LB_SAVE_ALBUM) {
    if (!app->bus_catalog_id || app->bus_catalog_id != r->id)
      return ERROR "NotFound";
    if (app->bus_catalog_kind != BROWSE_ALBUM)
      return INVALID;
    const BrowseResult *b = &app->bus_catalog;
    error = playlist_snapshot(set, b->title, "", b->tracks, b->count, &id);
    if (!error)
      reply->id = id;
  } else if (r->op == LB_CREATE_PLAYLIST) {
    error = playlist_create(set, r->text, NULL, &id);
    if (!error)
      reply->id = id;
  } else {
    const Playlist *p = playlist_get_const(set, id);
    if (!p)
      return ERROR "NotFound";
    switch (r->op) {
    case LB_LIST_TRACKS: {
      size_t seen = 0;
      for (size_t i = 0; i < p->count && reply->count < r->limit; i++) {
        bool hidden = playlist_hidden(p, p->tracks[i].id);
        if (hidden && !r->include_hidden)
          continue;
        if (seen++ < r->offset)
          continue;
        reply->tracks[reply->count++] = track_row(&p->tracks[i], i, hidden);
      }
      return NULL;
    }
    case LB_RENAME_PLAYLIST:
      error = playlist_rename(set, id, r->text);
      break;
    case LB_DELETE_PLAYLIST:
      error = playlist_delete(set, id);
      if (!error && app->playlist_id == id) {
        app->playlist_id = 0;
        app->playlist_show_hidden = false;
      }
      break;
    case LB_ADD_TRACK: {
      if (*p->source)
        return ERROR "ReadOnly";
      Track t = track_for(app, r->text);
      error = playlist_add(set, id, &t);
      break;
    }
    case LB_REMOVE_TRACK:
    case LB_MOVE_TRACK:
      if (*p->source)
        return ERROR "ReadOnly";
      if (r->index >= p->count || (r->op == LB_MOVE_TRACK && r->to >= p->count))
        return ERROR "OutOfRange";
      error = r->op == LB_REMOVE_TRACK
                  ? playlist_remove(set, id, r->index)
                  : playlist_move(set, id, r->index, r->to);
      break;
    case LB_HIDE_TRACK:
    case LB_SHOW_TRACK:
      if (!*p->source)
        return ERROR "ReadOnly";
      if (r->op == LB_HIDE_TRACK && !find_track(p->tracks, p->count, r->text))
        return ERROR "NotFound";
      error = playlist_set_hidden(set, id, r->text, r->op == LB_HIDE_TRACK);
      break;
    case LB_PLAY_PLAYLIST:
      if (r->index >= p->count)
        return ERROR "OutOfRange";
      if (playlist_hidden(p, p->tracks[r->index].id))
        return ERROR "ReadOnly";
      error = app_play_playlist(app, id, r->index);
      reply->changed = !error;
      return error ? ERROR "Playback" : NULL;
    default:
      return INVALID;
    }
  }
  if (error)
    return app_library_model_error(error);
  reply->changed = true;
  reply->changed_id = id;
  return NULL;
}

void app_library_init(App *app) { library_bus_init(app, library_command); }

void app_library_publish_browse(App *app, BrowseResult *result) {
  browse_free(&app->bus_catalog);
  app->bus_catalog = *result;
  app->bus_catalog_kind = app->metadata_kind;
  if (!*app->bus_catalog.title)
    snprintf(app->bus_catalog.title, sizeof app->bus_catalog.title, "%s",
             catalog_kind_name(app->bus_catalog_kind));
  *result = (BrowseResult){0};
  if (++app->bus_catalog_id == 0)
    app->bus_catalog_id = 1;
  library_bus_complete(NULL, app->bus_catalog_id);
}
