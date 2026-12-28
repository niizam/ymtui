#ifndef PLAYBACK_H
#define PLAYBACK_H

#include "engine.h"
#include <stdbool.h>

bool playback_start(const Track *track);
void playback_library(Results *tracks);
const Track *playback_current(void);
void playback_stop(void);
bool playback_active(void);
/* Reads worker updates. Returns true when the screen should be redrawn. */
bool playback_poll(char *message, size_t size);

#endif
