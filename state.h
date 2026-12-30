#ifndef STATE_H
#define STATE_H
#include "watch.h"
#include <limits.h>
bool cache_path(char path[PATH_MAX], const char *id);
bool state_load(Queue *q, Results *saved);
bool state_store(const Queue *q, const Results *saved);
#endif
