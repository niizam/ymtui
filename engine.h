#ifndef ENGINE_H
#define ENGINE_H
#include <stdbool.h>
#include <stddef.h>

#define LIMIT 50
#define WATCH "https://music.youtube.com/watch?v="
typedef struct {
  char id[12], title[512], artists[512], album[512], duration[24];
  char thumbnail[2048];
  char artist_id[128], album_id[128];
} Track;
typedef struct {
  Track tracks[LIMIT];
  size_t count;
  char error[256];
} Results;

void parse_results(Results *, const char *);
typedef enum { UI_SEARCH, BUS_SEARCH } SearchSlot;
bool valid_id(const char *id);
bool start_search(SearchSlot slot, const char *, Results *);
bool searching(SearchSlot slot);
void cancel_search(SearchSlot slot);
/* Advances HTTP and waits for input on fd (-1 for batch mode). */
int pump(SearchSlot slot, int fd, int timeout_ms);
#endif
