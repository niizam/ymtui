#ifndef YMTUI_HTTP_BUFFER_H
#define YMTUI_HTTP_BUFFER_H

#include <stdlib.h>
#include <string.h>

// libcurl write callback for bounded, NUL-terminated text responses.
// The caller sets the byte limit and frees data even on transfer failure.
typedef struct {
  char *data;
  size_t size, limit;
} HttpBuffer;

static size_t receive_text(char *data, size_t size, size_t count, void *user) {
  HttpBuffer *buffer = user;
  if (!size || !count || count > (buffer->limit - buffer->size) / size)
    return 0;

  size_t bytes = size * count;
  char *resized = realloc(buffer->data, buffer->size + bytes + 1);
  if (!resized)
    return 0;
  buffer->data = resized;
  memcpy(buffer->data + buffer->size, data, bytes);
  buffer->size += bytes;
  buffer->data[buffer->size] = 0;
  return bytes;
}

#endif
