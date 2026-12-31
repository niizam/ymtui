#ifndef YMTUI_BUS_H
#define YMTUI_BUS_H
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
  unsigned char bytes[32768];
  unsigned char *external;
  size_t capacity;
  size_t n;
  bool bad;
} Message;
typedef struct {
  const unsigned char *p;
  size_t n, at;
  bool big, bad;
} Reader;
typedef struct {
  const char *path, *interface, *member, *sender, *sig;
  uint32_t serial, reply;
  unsigned type, flags;
  Reader body;
} Call;

void bus_open(void);
void bus_close(void);
struct pollfd bus_pollfd(void);
bool bus_poll(void (*dispatch)(Call *));
void bus_reply(const Call *, const char *sig, const Message *);
void bus_error(const Call *, const char *name);
void bus_signal(const char *path, const char *iface, const char *member,
                const char *sig, const Message *);
void begin_struct(Message *);
void put32(Message *, uint32_t);
void put64(Message *, uint64_t);
void put_text(Message *, const char *);
void put_sig(Message *, const char *);
size_t begin_array(Message *, size_t alignment);
void end_array(Message *, size_t start);
void put_key(Message *, const char *, const char *);
uint32_t read32(Reader *);
uint64_t read64(Reader *);
const char *read_text(Reader *);
const char *read_sig(Reader *);
#endif
