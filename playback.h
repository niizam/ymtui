#ifndef PLAYBACK_H
#define PLAYBACK_H

#include "engine.h"
#include <stdbool.h>

void playback_restore(const Track *track, int ms, int total);
bool playback_start(const Track *track, int ms, bool local_only);
bool audio_run(int file, int fd, int volume, bool validate_only);
typedef struct {
  int ms, total, volume;
  bool paused;
} Player;
extern Player player;
void playback_pause(bool value);
void playback_seek(int ms);
void playback_volume(int volume);
bool download_defaults(const Track *t, char *dir, size_t dirsize, char *name,
                       size_t namesize);
bool download_start(const Track *t, const char *folder, const char *name,
                    char *message, size_t size);
bool download_active(void);
void download_cancel(void);
void playback_library(Results *tracks);
const Track *playback_current(void);
void playback_stop(void);
bool playback_active(void);
enum SaveStatus { SAVE_NONE, SAVE_OK, SAVE_FAILED };
const char *download_path(void);
/* Reads worker updates. Returns true when the screen should be redrawn. */
bool playback_poll(char *message, size_t size, bool *finished,
                   enum SaveStatus *saved);

#endif
