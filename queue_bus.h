#ifndef YMTUI_QUEUE_BUS_H
#define YMTUI_QUEUE_BUS_H
#include "bus.h"
#include "watch.h"

#define QUEUE_INTERFACE "org.ymtui.Queue"
#define PLAYER_PATH "/org/mpris/MediaPlayer2"
/* Opening interface and existing members; extension and closing tag follow. */
extern const char queue_xml[];
Track queue_bus_lookup(const char *id);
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
typedef const char *(*QueueCommand)(void *, enum QueueAction, const Track *,
                                    size_t, size_t);
typedef const char *(*QueueDownload)(void *, const Track *, const char *,
                                     const char *);
void queue_bus_init(const Queue *, const Order *, const Results *saved,
                    void *ctx, QueueCommand command, QueueDownload save);
void queue_bus_close(void);
void queue_bus_download_done(const char *error);
void queue_bus_saved_changed(void);
bool queue_bus_call(Call *);
void queue_bus_poll(void);
void queue_bus_changed(void);
#endif
