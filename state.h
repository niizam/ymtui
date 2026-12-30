#ifndef STATE_H
#define STATE_H
#include "watch.h"
#include <limits.h>
typedef struct {
  Track track;
  int volume, ms, total;
  bool shuffle;
  enum Repeat repeat;
} Session;
bool session_load(Session *session);
bool session_store(const Session *session);
bool cache_path(char path[PATH_MAX], const char *id);
bool state_load(Queue *q, Results *saved);
bool state_store(const Queue *q, const Results *saved);
#endif
