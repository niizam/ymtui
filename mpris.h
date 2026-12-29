#ifndef MPRIS_H
#define MPRIS_H
#include "engine.h"
void mpris_init(void (*next)(void));
void mpris_set_track(const Track *track);
void mpris_stop(void);
bool mpris_poll(bool can_next);
void mpris_close(void);
#endif
