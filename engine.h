#ifndef ENGINE_H
#define ENGINE_H
#include <stdbool.h>
#include <stddef.h>

#define LIMIT 50
#define WATCH "https://music.youtube.com/watch?v="
typedef struct {
  char id[12], title[512], artists[512], album[512], duration[24];
  char thumbnail[2048];
} Track;
typedef struct {
  Track tracks[LIMIT];
  size_t count;
  char error[256];
} Results;

void parse_results(Results *, const char *);
bool start_search(const char *, Results *);
bool searching(void);
void cancel_search(void);
/* Advances HTTP and waits for input on fd (-1 for batch mode). */
int pump(int fd, int timeout_ms);
#endif
