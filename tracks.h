#ifndef YMTUI_TRACKS_H
#define YMTUI_TRACKS_H

#include "engine.h"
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

#endif
