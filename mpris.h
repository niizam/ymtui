#ifndef MPRIS_H
#define MPRIS_H
#include "watch.h"
void mpris_init(Order *modes, void *ctx, void (*next)(void *),
                void (*previous)(void *), void (*pause)(void *, bool),
                void (*stop)(void *));
void mpris_set_track(const Track *track);
void mpris_stop(void);
bool mpris_poll(bool can_play, bool can_next, bool can_previous);
void mpris_close(void);
#endif
