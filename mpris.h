#ifndef MPRIS_H
#define MPRIS_H
#include "engine.h"
void mpris_init(void (*next)(void), void (*previous)(void));
void mpris_set_track(const Track *track);
void mpris_stop(void);
bool mpris_poll(bool can_next, bool can_previous);
void mpris_close(void);
#endif
