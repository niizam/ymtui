#ifndef MPRIS_H
#define MPRIS_H
#include "engine.h"
void mpris_init(void);
void mpris_set_track(const Track *track);
void mpris_stop(void);
bool mpris_poll(void);
void mpris_close(void);
#endif
