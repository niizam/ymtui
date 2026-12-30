#ifndef YMTUI_QUEUE_BUS_H
#define YMTUI_QUEUE_BUS_H
#include "bus.h"
#include "watch.h"

#define QUEUE_INTERFACE "org.ymtui.Queue"
#define PLAYER_PATH "/org/mpris/MediaPlayer2"
extern const char queue_xml[];
enum QueueAction {
  ADD_ID,
  NEXT_ID,
  PLAY_ID,
  PLAY_AT,
  REMOVE_AT,
  MOVE_ENTRY,
  SAVE_ID,
  UNSAVE_ID,
  PLAY_SAVED,
  PLAY_LOCAL,
  START_AUTOPLAY,
  CLEAR_QUEUE
};
void queue_bus_init(const Queue *, const Order *, const Results *saved);
void queue_bus_close(void);
void queue_bus_download_done(const char *error);
void queue_bus_saved_changed(void);
const char *queue_download(const Track *, const char *dir, const char *name);
bool queue_bus_call(Call *);
void queue_bus_poll(void);
void queue_bus_changed(void);
// Applied by the TUI, using the same editing and playback paths as key presses.
const char *queue_command(enum QueueAction, const Track *, size_t, size_t);
#endif
