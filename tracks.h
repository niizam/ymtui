#ifndef YMTUI_TRACKS_H
#define YMTUI_TRACKS_H

#include "engine.h"
#include "json.h"
#include <string.h>

// Return count on a miss, including for an empty list.
static inline size_t track_index(const Track *tracks, size_t count,
                                 const char *id) {
  for (size_t i = 0; i < count; i++)
    if (!strcmp(tracks[i].id, id))
      return i;
  return count;
}

static inline void track_defaults(Track *track) {
  if (!*track->artists)
    strcpy(track->artists, "Unknown artist");
  if (!*track->duration)
    strcpy(track->duration, "--:--");
}

// Browse endpoints are references only; never infer them from display text.
static inline bool browse_id_valid(const char *id, const char *prefix) {
  size_t n = strlen(id), p = strlen(prefix);
  return n > p && n < sizeof ((Track *)0)->artist_id &&
         !strncmp(id, prefix, p) &&
         strspn(id, "0123456789abcdefghijklmnopqrstuvwxyz"
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZ_-") == n;
}

static inline void track_browse_endpoint(Track *t, Json *endpoint) {
  const char *id = str(get(endpoint, "browseEndpoint"), "browseId");
  if (!*t->artist_id && browse_id_valid(id, "UC"))
    strcpy(t->artist_id, id);
  else if (!*t->album_id && browse_id_valid(id, "MPRE"))
    strcpy(t->album_id, id);
}

static inline void track_browse_text(Track *t, Json *text) {
  Json *runs = get(text, "runs");
  for (size_t i = 0; i < length(runs); i++)
    track_browse_endpoint(t, get(at(runs, i), "navigationEndpoint"));
}

static inline void track_browse_menu(Track *t, Json *row) {
  Json *items = get(get(get(row, "menu"), "menuRenderer"), "items");
  for (size_t i = 0; i < length(items); i++) {
    Json *item = get(at(items, i), "menuNavigationItemRenderer");
    track_browse_endpoint(t, get(item, "navigationEndpoint"));
  }
}

static inline void track_browse_columns(Track *t, Json *row) {
  Json *cols = get(row, "flexColumns");
  for (size_t i = 0; i < length(cols); i++)
    track_browse_text(t,
        get(get(at(cols, i), "musicResponsiveListItemFlexColumnRenderer"),
            "text"));
  track_browse_menu(t, row);
}

#endif
