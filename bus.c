#include "bus.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define DAEMON "org.freedesktop.DBus"
#define SERVICE "org.mpris.MediaPlayer2.ymtui"

enum { METHOD_CALL = 1, METHOD_RETURN = 2, ERROR_REPLY = 3, SIGNAL = 4 };
enum {
  FIELD_PATH = 1,
  FIELD_INTERFACE = 2,
  FIELD_MEMBER = 3,
  FIELD_ERROR_NAME = 4,
  FIELD_REPLY_SERIAL = 5,
  FIELD_DESTINATION = 6,
  FIELD_SENDER = 7,
  FIELD_SIGNATURE = 8
};

// The bus transports a byte stream. Keep incomplete frames across UI ticks.
static struct {
  int fd;
  enum { AUTH, HELLO, CLAIM, READY } state;
  uint32_t serial, waiting;
  unsigned char in[131072], out[1024 * 1024];
  size_t received, queued;
} bus = {.fd = -1};

static size_t align_to(size_t n, size_t a) { return (n + a - 1) & ~(a - 1); }
static void append(Message *m, const void *data, size_t n) {
  size_t capacity = m->external ? m->capacity : sizeof m->bytes;
  if (n > capacity - m->n) {
    m->bad = true;
    return;
  }
  if (n)
    memcpy((m->external ? m->external : m->bytes) + m->n, data, n);
  m->n += n;
}
static void pad(Message *m, size_t a) {
  static const char zero[8] = {0};
  append(m, zero, align_to(m->n, a) - m->n);
}
void begin_struct(Message *m) { pad(m, 8); }
static void byte(Message *m, unsigned char b) { append(m, &b, 1); }
static void patch32(Message *m, size_t at, uint32_t v) {
  if (m->bad || at + 4 > m->n) {
    m->bad = true;
    return;
  }
  for (int i = 0; i < 4; i++)
    (m->external ? m->external : m->bytes)[at + i] =
        (unsigned char)(v >> (8 * i));
}
void put32(Message *m, uint32_t v) {
  pad(m, 4);
  for (int i = 0; i < 4; i++)
    byte(m, v >> (8 * i));
}
void put64(Message *m, uint64_t v) {
  pad(m, 8);
  put32(m, (uint32_t)v);
  put32(m, v >> 32);
}
void put_text(Message *m, const char *s) {
  size_t n = strlen(s);
  put32(m, (uint32_t)n);
  append(m, s, n + 1);
}
void put_sig(Message *m, const char *s) {
  size_t n = strlen(s);
  if (n > 255) {
    m->bad = true;
    return;
  }
  byte(m, (unsigned char)n);
  append(m, s, n + 1);
}
// Array lengths omit the padding preceding the first element.
size_t begin_array(Message *m, size_t alignment) {
  put32(m, 0);
  size_t at = m->n;
  pad(m, alignment);
  return (at << 4) | (m->n - at);
}
void end_array(Message *m, size_t start) {
  // All arrays here are aligned to 4 or 8. Store the length offset and
  // the leading padding separately in the marker.
  size_t offset = start >> 4, padding = start & 15;
  patch32(m, offset - 4, (uint32_t)(m->n - offset - padding));
}
void put_key(Message *m, const char *key, const char *sig) {
  pad(m, 8);
  put_text(m, key);
  put_sig(m, sig);
}
static uint64_t number(Reader *r, size_t n) {
  r->at = align_to(r->at, n);
  if (r->bad || r->at > r->n || n > r->n - r->at) {
    r->bad = true;
    return 0;
  }
  uint64_t v = 0;
  for (size_t i = 0; i < n; i++)
    v |= (uint64_t)r->p[r->at + i] << (8 * (r->big ? n - i - 1 : i));
  r->at += n;
  return v;
}
uint32_t read32(Reader *r) { return (uint32_t)number(r, 4); }
uint64_t read64(Reader *r) { return number(r, 8); }
static const char *string(Reader *r, size_t width) {
  size_t n = number(r, width);
  if (r->bad || n >= r->n - r->at || r->p[r->at + n] ||
      memchr(r->p + r->at, 0, n)) {
    r->bad = true;
    return "";
  }
  const char *s = (const char *)r->p + r->at;
  r->at += n + 1;
  return s;
}
const char *read_text(Reader *r) { return string(r, 4); }
const char *read_sig(Reader *r) { return string(r, 1); }

void bus_close(void) {
  if (bus.fd >= 0)
    close(bus.fd);
  bus.fd = -1;
  bus.received = bus.queued = 0;
}
static void enqueue(const void *p, size_t n) {
  if (bus.fd < 0)
    return;
  if (n > sizeof bus.out - bus.queued) {
    bus_close();
    return;
  }
  memcpy(bus.out + bus.queued, p, n);
  bus.queued += n;
}
static void flush(void) {
  while (bus.fd >= 0 && bus.queued) {
    ssize_t n = send(bus.fd, bus.out, bus.queued, MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      return;
    if (n <= 0) {
      bus_close();
      return;
    }
    bus.queued -= n;
    memmove(bus.out, bus.out + n, bus.queued);
  }
}
static void field(Message *m, int code, const char *sig, const char *s) {
  if (!s || !*s)
    return;
  pad(m, 8);
  byte(m, code);
  put_sig(m, sig);
  if (*sig == 'g')
    put_sig(m, s);
  else
    put_text(m, s);
}
// The body begins at an eight-byte boundary, so it can be encoded separately.
static void emit(int kind, const Call *c, const char *path, const char *iface,
                 const char *member, const char *error, const char *sig,
                 const Message *body) {
  if (bus.fd < 0 || (c && (c->flags & 1)) || (body && body->bad))
    return;
  Message h = {0};
  byte(&h, 'l');
  byte(&h, kind);
  byte(&h, kind == METHOD_CALL ? 0 : 1);
  byte(&h, 1);
  put32(&h, body ? (uint32_t)body->n : 0);
  if (!++bus.serial)
    ++bus.serial;
  put32(&h, bus.serial);
  put32(&h, 0);
  field(&h, FIELD_PATH, "o", path);
  field(&h, FIELD_INTERFACE, "s", iface);
  field(&h, FIELD_MEMBER, "s", member);
  field(&h, FIELD_ERROR_NAME, "s", error);
  if (c) {
    pad(&h, 8);
    byte(&h, FIELD_REPLY_SERIAL);
    put_sig(&h, "u");
    put32(&h, c->serial);
    field(&h, FIELD_DESTINATION, "s", c->sender);
  } else if (kind == METHOD_CALL)
    field(&h, FIELD_DESTINATION, "s", DAEMON);
  field(&h, FIELD_SIGNATURE, "g", sig);
  patch32(&h, 12, (uint32_t)h.n - 16);
  pad(&h, 8);
  if (h.bad)
    return;
  enqueue(h.bytes, h.n);
  if (body)
    enqueue(body->external ? body->external : body->bytes, body->n);
}
void bus_reply(const Call *c, const char *sig, const Message *m) {
  emit(METHOD_RETURN, c, NULL, NULL, NULL, NULL, sig, m);
}
void bus_error(const Call *c, const char *name) {
  Message m = {0};
  put_text(&m, name);
  emit(ERROR_REPLY, c, NULL, NULL, NULL, name, "s", &m);
}
void bus_signal(const char *path, const char *iface, const char *member,
                const char *sig, const Message *m) {
  if (bus.state == READY)
    emit(SIGNAL, NULL, path, iface, member, NULL, sig, m);
}
static void registration(bool claim) {
  Message m = {0};
  if (claim) {
    put_text(&m, SERVICE);
    put32(&m, 4); // DO_NOT_QUEUE
  }
  emit(METHOD_CALL, NULL, "/org/freedesktop/DBus", DAEMON,
       claim ? "RequestName" : "Hello", NULL, claim ? "su" : "", &m);
  bus.waiting = bus.serial;
  bus.state = claim ? CLAIM : HELLO;
}

static bool connect_unix(const char *address, size_t len, bool abstract) {
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  size_t used = abstract ? 1 : 0;
  for (size_t i = 0; i < len; i++) {
    if (used >= sizeof addr.sun_path - 1)
      return false;
    char ch = address[i];
    if (ch == '%') {
      if (i + 2 >= len)
        return false;
      char hex[] = {address[i + 1], address[i + 2], 0}, *end;
      long v = strtol(hex, &end, 16);
      if (*end || v <= 0 || v > 255)
        return false;
      ch = (char)v;
      i += 2;
    }
    addr.sun_path[used++] = ch;
  }
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0)
    return false;
  socklen_t size =
      (socklen_t)(offsetof(struct sockaddr_un, sun_path) + used + !abstract);
  if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ||
      fcntl(fd, F_SETFL, O_NONBLOCK) < 0 ||
      connect(fd, (struct sockaddr *)&addr, size) < 0) {
    close(fd);
    return false;
  }
  bus.fd = fd;
  return true;
}
void bus_open(void) {
  bus_close();
  const char *address = getenv("DBUS_SESSION_BUS_ADDRESS");
  char fallback[256];
  if (!address || !*address) {
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime)
      snprintf(fallback, sizeof fallback, "unix:path=%s/bus", runtime);
    else
      snprintf(fallback, sizeof fallback, "unix:path=/run/user/%lu/bus",
               (unsigned long)getuid());
    address = fallback;
  }
  while (*address) {
    size_t n = strcspn(address, ";");
    bool abstract = !strncmp(address, "unix:abstract=", 14);
    size_t prefix = abstract ? 14 : 10;
    if ((abstract || !strncmp(address, "unix:path=", 10)) &&
        connect_unix(address + prefix, strcspn(address + prefix, ",;"),
                     abstract))
      break;
    address += n;
    if (*address)
      address++;
  }
  if (bus.fd < 0)
    return;
  bus.state = AUTH;
  char uid[32], hex[64] = {0};
  snprintf(uid, sizeof uid, "%lu", (unsigned long)getuid());
  for (size_t i = 0; uid[i]; i++)
    snprintf(hex + 2 * i, 3, "%02x", (unsigned char)uid[i]);
  enqueue("\0AUTH EXTERNAL ", 15);
  enqueue(hex, strlen(hex));
  enqueue("\r\n", 2);
  flush();
}

static bool headers(Reader r, Call *c) {
  while (r.at < r.n) {
    r.at = align_to(r.at, 8);
    unsigned code = (unsigned)number(&r, 1);
    const char *sig = read_sig(&r);
    if (r.bad)
      return false;
    if (!strcmp(sig, "u")) {
      uint32_t u = read32(&r);
      if (code == FIELD_REPLY_SERIAL)
        c->reply = u;
    } else {
      const char *s;
      if (!strcmp(sig, "s") || !strcmp(sig, "o"))
        s = read_text(&r);
      else if (!strcmp(sig, "g"))
        s = read_sig(&r);
      else
        return false;
      switch (code) {
      case FIELD_PATH:
        c->path = s;
        break;
      case FIELD_INTERFACE:
        c->interface = s;
        break;
      case FIELD_MEMBER:
        c->member = s;
        break;
      case FIELD_SENDER:
        c->sender = s;
        break;
      case FIELD_SIGNATURE:
        c->sig = s;
        break;
      }
    }
    if (r.bad)
      return false;
  }
  return true;
}
static size_t consume(void (*dispatch)(Call *)) {
  if (bus.state == AUTH) {
    unsigned char *nl = memchr(bus.in, '\n', bus.received);
    if (!nl)
      return 0;
    if (nl - bus.in < 4 || memcmp(bus.in, "OK ", 3)) {
      bus_close();
      return 0;
    }
    enqueue("BEGIN\r\n", 7);
    registration(false);
    return (size_t)(nl - bus.in) + 1;
  }
  if (bus.received < 16)
    return 0;
  if ((bus.in[0] != 'l' && bus.in[0] != 'B') || bus.in[3] != 1) {
    bus_close();
    return 0;
  }
  Reader r = {bus.in, 16, 4, bus.in[0] == 'B', false};
  Call c = {.type = bus.in[1],
            .flags = bus.in[2],
            .sig = "",
            .interface = "",
            .path = "",
            .member = ""};
  size_t body = read32(&r);
  c.serial = read32(&r);
  size_t fields = read32(&r);
  if (fields > sizeof bus.in - 16 ||
      body > sizeof bus.in - 16 - align_to(fields, 8)) {
    bus_close();
    return 0;
  }
  size_t at = 16 + align_to(fields, 8);
  if (bus.received < at + body)
    return 0;
  r.n = 16 + fields;
  if (!headers(r, &c))
    return at + body;
  c.body = (Reader){bus.in + at, body, 0, r.big, false};
  if (bus.state != READY && c.reply == bus.waiting && c.sender &&
      !strcmp(c.sender, DAEMON)) {
    if (c.type == METHOD_RETURN && bus.state == HELLO)
      registration(true);
    else if (c.type == METHOD_RETURN && read32(&c.body) == 1)
      bus.state = READY;
    else
      bus_close();
  } else if (bus.state == READY && c.type == METHOD_CALL && c.sender &&
             c.serial)
    dispatch(&c);
  return at + body;
}
struct pollfd bus_pollfd(void) {
  return (struct pollfd){bus.fd, POLLIN | (bus.queued ? POLLOUT : 0), 0};
}

bool bus_poll(void (*dispatch)(Call *)) {
  flush();
  for (int budget = 0; bus.fd >= 0 && budget < 128; budget++) {
    size_t n = consume(dispatch);
    if (bus.fd < 0)
      break;
    if (n) {
      bus.received -= n;
      memmove(bus.in, bus.in + n, bus.received);
      continue;
    }
    ssize_t got =
        recv(bus.fd, bus.in + bus.received, sizeof bus.in - bus.received, 0);
    if (got < 0 && errno == EINTR)
      continue;
    if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      break;
    if (got <= 0) {
      bus_close();
      break;
    }
    bus.received += (size_t)got;
  }
  flush();
  return bus.fd >= 0 && bus.state == READY;
}
