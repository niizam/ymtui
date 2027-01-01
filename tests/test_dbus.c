#include "../bus.h"
#include "proc.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;

#define DEST "org.mpris.MediaPlayer2.ymtui"
#define PATH "/org/mpris/MediaPlayer2"
#define QUEUE "org.ymtui.Queue"
#define DAEMON "org.freedesktop.DBus"
#define CALL_TIMEOUT 5000
#define ROWS 512

enum { METHOD_CALL = 1, METHOD_RETURN = 2, ERROR_REPLY = 3 };

// A minimal D-Bus client on the session bus, using the marshalling in bus.c.
typedef struct {
  int fd;
  uint32_t serial;
  unsigned char *in;
  size_t len, cap;
} Client;

typedef struct {
  unsigned type;
  uint32_t reply;
  char error[128], sig[64];
  Reader body;
  unsigned char *raw;
} Reply;

typedef struct {
  char id[64], title[1024];
} Row;

typedef struct {
  Session session;
  Client client;
  Proc *bus, *app;
  int proxy;
  unsigned short port;
  char home[512], library[600], cache[600], address[256];
  char *env[256];
  size_t env_count;
  Row rows[ROWS];
  size_t count;
} Test;

static void put_field(Message *m, int code, const char *sig, const char *s) {
  while (m->n % 8)
    m->bytes[m->n++] = 0;
  m->bytes[m->n++] = (unsigned char)code;
  put_sig(m, sig);
  if (*sig == 'g')
    put_sig(m, s);
  else
    put_text(m, s);
}

static void client_send(Client *c, const void *data, size_t n) {
  const unsigned char *p = data;
  while (n) {
    ssize_t sent = send(c->fd, p, n, MSG_NOSIGNAL);
    if (sent < 0 && errno == EINTR)
      continue;
    if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      struct pollfd f = {c->fd, POLLOUT, 0};
      poll(&f, 1, 100);
      continue;
    }
    CHECK(sent > 0);
    p += sent;
    n -= (size_t)sent;
  }
}

static bool connect_bus(Client *c, const char *address) {
  bool abstract = !strncmp(address, "unix:abstract=", 14);
  if (!abstract && strncmp(address, "unix:path=", 10))
    return false;
  const char *path = address + (abstract ? 14 : 10);
  size_t len = strcspn(path, ",;");
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  size_t used = abstract ? 1 : 0;
  CHECK(len < sizeof addr.sun_path - 1);
  memcpy(addr.sun_path + used, path, len);
  used += len;
  c->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  CHECK(c->fd >= 0);
  return connect(c->fd, (struct sockaddr *)&addr,
                 (socklen_t)(offsetof(struct sockaddr_un, sun_path) + used +
                             !abstract)) == 0;
}

static void client_fill(Test *t, Client *c, long long until) {
  if (c->cap - c->len < 65536) {
    size_t cap = c->cap ? c->cap * 2 : 131072;
    unsigned char *in = realloc(c->in, cap);
    CHECK(in);
    c->in = in;
    c->cap = cap;
  }
  struct pollfd f = {c->fd, POLLIN, 0};
  long long left = proc_left(&t->session, until);
  int ready = poll(&f, 1, left > 50 ? 50 : (int)left);
  if (ready < 0 && errno != EINTR)
    CHECK(false);
  if (ready > 0) {
    ssize_t n = recv(c->fd, c->in + c->len, c->cap - c->len, 0);
    if (n < 0 && (errno == EINTR || errno == EAGAIN))
      return;
    CHECK(n > 0);
    c->len += (size_t)n;
  }
  // Drain child output without sleeping between chunks of a large reply.
  proc_pump(&t->session, now_ms());
  CHECK(proc_left(&t->session, until) > 0);
}

static void client_drop(Client *c, size_t n) {
  memmove(c->in, c->in + n, c->len - n);
  c->len -= n;
}

static void client_open(Test *t, const char *address) {
  Client *c = &t->client;
  c->fd = -1;
  CHECK(connect_bus(c, address));
  t->session.fd[t->session.fds++] = c->fd;
  char uid[32], hex[80] = {0}, auth[128];
  snprintf(uid, sizeof uid, "%lu", (unsigned long)getuid());
  for (size_t i = 0; uid[i]; i++)
    snprintf(hex + 2 * i, 3, "%02x", (unsigned char)uid[i]);
  int n = snprintf(auth, sizeof auth, "%cAUTH EXTERNAL %s\r\n", 0, hex);
  client_send(c, auth, (size_t)n);
  long long until = proc_until(&t->session, CALL_TIMEOUT);
  unsigned char *nl;
  while (!(c->len && (nl = memchr(c->in, '\n', c->len))))
    client_fill(t, c, until);
  CHECK(nl - c->in >= 3 && !memcmp(c->in, "OK ", 3));
  client_drop(c, (size_t)(nl - c->in) + 1);
  client_send(c, "BEGIN\r\n", 7);
}

static uint32_t client_call(Client *c, const char *dest, const char *iface,
                            const char *member, const char *sig,
                            const Message *body) {
  Message h = {0};
  h.bytes[h.n++] = 'l';
  h.bytes[h.n++] = METHOD_CALL;
  h.bytes[h.n++] = 0;
  h.bytes[h.n++] = 1;
  put32(&h, body ? (uint32_t)body->n : 0);
  if (!++c->serial)
    ++c->serial;
  put32(&h, c->serial);
  size_t length_at = h.n;
  put32(&h, 0);
  put_field(&h, 1, "o", PATH);
  put_field(&h, 2, "s", iface);
  put_field(&h, 3, "s", member);
  put_field(&h, 6, "s", dest);
  if (sig && *sig)
    put_field(&h, 8, "g", sig);
  uint32_t fields = (uint32_t)h.n - 16;
  for (int i = 0; i < 4; i++)
    h.bytes[length_at + i] = (unsigned char)(fields >> (8 * i));
  while (h.n % 8)
    h.bytes[h.n++] = 0;
  CHECK(!h.bad);
  client_send(c, h.bytes, h.n);
  if (body)
    client_send(c, body->bytes, body->n);
  return c->serial;
}

static uint32_t le32(const unsigned char *p, bool big) {
  return big ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
                   (uint32_t)p[2] << 8 | p[3]
             : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 |
                   (uint32_t)p[1] << 8 | p[0];
}

// Takes the next complete message, or returns false.
static bool client_next(Client *c, Reply *r) {
  if (c->len < 16)
    return false;
  bool big = c->in[0] == 'B';
  size_t body = le32(c->in + 4, big), fields = le32(c->in + 12, big);
  size_t at = 16 + ((fields + 7) & ~(size_t)7);
  CHECK(fields < 65536 && body < 64 * 1024 * 1024);
  if (c->len < at + body)
    return false;
  *r = (Reply){.type = c->in[1]};
  Reader h = {c->in, 16 + fields, 12, big, false};
  // Walk the header fields.
  h.at = 12;
  read32(&h);
  while (h.at < h.n && !h.bad) {
    h.at = (h.at + 7) & ~(size_t)7;
    unsigned code = h.at < h.n ? h.p[h.at++] : 0;
    const char *vsig = read_sig(&h);
    if (!strcmp(vsig, "u")) {
      uint32_t v = read32(&h);
      if (code == 5)
        r->reply = v;
    } else if (!strcmp(vsig, "g")) {
      const char *s = read_sig(&h);
      if (code == 8)
        snprintf(r->sig, sizeof r->sig, "%s", s);
    } else {
      const char *s = read_text(&h);
      if (code == 4)
        snprintf(r->error, sizeof r->error, "%s", s);
    }
  }
  CHECK(!h.bad);
  r->raw = malloc(body + 1);
  CHECK(r->raw);
  memcpy(r->raw, c->in + at, body);
  r->body = (Reader){r->raw, body, 0, big, false};
  client_drop(c, at + body);
  return true;
}

// Waits for the reply to serial. Signals and other replies are dropped.
static void client_reply(Test *t, uint32_t serial, Reply *r, long long until) {
  Client *c = &t->client;
  for (;;) {
    while (client_next(c, r)) {
      if (r->reply == serial &&
          (r->type == METHOD_RETURN || r->type == ERROR_REPLY))
        return;
      free(r->raw);
    }
    client_fill(t, c, until);
    CHECK(proc_left(&t->session, until) > 0);
  }
}

static void hello(Test *t) {
  Client *c = &t->client;
  uint32_t serial = client_call(c, DAEMON, DAEMON, "Hello", "", NULL);
  Reply r;
  client_reply(t, serial, &r, proc_until(&t->session, CALL_TIMEOUT));
  CHECK(r.type == METHOD_RETURN);
  free(r.raw);
}

static uint32_t send_queue(Test *t, const char *method, const char *sig,
                           const char *const *strings, const uint32_t *nums,
                           size_t nnums) {
  Message m = {0};
  size_t n = 0, ns = 0;
  for (size_t i = 0; sig[i]; i++) {
    if (sig[i] == 's') {
      CHECK(strings && strings[ns]);
      put_text(&m, strings[ns++]);
    } else {
      CHECK(sig[i] == 'u' || sig[i] == 'b');
      CHECK(nums && n < nnums);
      put32(&m, nums[n++]);
    }
  }
  CHECK(n == nnums);
  CHECK(!m.bad);
  return client_call(&t->client, DEST, QUEUE, method, sig, sig[0] ? &m : NULL);
}

// Calls a queue method and waits for its reply.
static void call(Test *t, Reply *r, const char *method, const char *sig,
                 const char *const *strings, const uint32_t *nums,
                 size_t nnums) {
  uint32_t serial = send_queue(t, method, sig, strings, nums, nnums);
  client_reply(t, serial, r, proc_until(&t->session, CALL_TIMEOUT));
}

static void expect_ok(Reply *r) {
  if (r->type != METHOD_RETURN)
    fprintf(stderr, "unexpected error %s\n", r->error);
  CHECK(r->type == METHOD_RETURN);
  free(r->raw);
}

static void rejected(Test *t, const char *error, const char *method,
                     const char *sig, const char *const *strings,
                     const uint32_t *nums, size_t nnums) {
  Reply r;
  call(t, &r, method, sig, strings, nums, nnums);
  if (r.type != ERROR_REPLY || !strstr(r.error, error))
    fprintf(stderr, "%s: expected %s, got type %u %s\n", method, error, r.type,
            r.error);
  CHECK(r.type == ERROR_REPLY && strstr(r.error, error));
  free(r.raw);
}

static void list(Test *t, const char *method) {
  Reply r;
  call(t, &r, method, "", NULL, NULL, 0);
  CHECK(r.type == METHOD_RETURN && !strcmp(r.sig, "a(usssssb)"));
  Reader *b = &r.body;
  size_t bytes = read32(b), end;
  b->at = (b->at + 7) & ~(size_t)7;
  end = b->at + bytes;
  CHECK(end <= b->n);
  t->count = 0;
  while (b->at < end && !b->bad) {
    CHECK(t->count < ROWS);
    b->at = (b->at + 7) & ~(size_t)7;
    read32(b);
    Row *row = &t->rows[t->count++];
    snprintf(row->id, sizeof row->id, "%s", read_text(b));
    snprintf(row->title, sizeof row->title, "%s", read_text(b));
    read_text(b);
    read_text(b);
    read_text(b);
    read32(b);
  }
  CHECK(!b->bad);
  free(r.raw);
}

static size_t row_index(const Test *t, const char *id) {
  for (size_t i = 0; i < t->count; i++)
    if (!strcmp(t->rows[i].id, id))
      return i;
  return t->count;
}

static bool has_title(const Test *t, const char *title) {
  for (size_t i = 0; i < t->count; i++)
    if (strstr(t->rows[i].title, title))
      return true;
  return false;
}

static size_t count_id(const Test *t, const char *id) {
  size_t n = 0;
  for (size_t i = 0; i < t->count; i++)
    n += !strcmp(t->rows[i].id, id);
  return n;
}

static void simple(Test *t, const char *method, const char *arg) {
  Reply r;
  const char *s[] = {arg};
  call(t, &r, method, "s", s, NULL, 0);
  expect_ok(&r);
}

static void index_call(Test *t, const char *method, uint32_t a, uint32_t b,
                       bool two) {
  Reply r;
  uint32_t n[] = {a, b};
  call(t, &r, method, two ? "uu" : "u", NULL, n, two ? 2 : 1);
  expect_ok(&r);
}

static char *slurp(const char *path, size_t *len) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    if (len)
      *len = 0;
    return NULL;
  }
  static char data[1 << 20];
  size_t n = fread(data, 1, sizeof data - 1, f);
  fclose(f);
  data[n] = 0;
  if (len)
    *len = n;
  return data;
}

static void write_file(const char *path, const void *data, size_t n) {
  FILE *f = fopen(path, "wb");
  CHECK(f);
  CHECK(fwrite(data, 1, n, f) == n);
  CHECK(!fclose(f));
}

static bool exists(const char *path) {
  struct stat st;
  return !stat(path, &st);
}

static bool same_file(const char *path, const unsigned char *data, size_t n) {
  size_t len;
  char *got = slurp(path, &len);
  return got && len == n && !memcmp(got, data, n);
}

// Holds the proxy connection open while the caller inspects pending replies.
static int proxy_accept(Test *t) {
  long long until = proc_until(&t->session, CALL_TIMEOUT);
  for (;;) {
    int fd = accept(t->proxy, NULL, NULL);
    if (fd >= 0) {
      session_fd(&t->session, fd);
      return fd;
    }
    CHECK(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
    CHECK(proc_pump(&t->session, until));
  }
}

static void download(Test *t, const char *dir, const char *name, char *path,
                     size_t size) {
  Reply r;
  const char *s[] = {"ddddddddddd", dir, name};
  call(t, &r, "Download", "sss", s, NULL, 0);
  CHECK(r.type == METHOD_RETURN);
  snprintf(path, size, "%s", read_text(&r.body));
  free(r.raw);
}

static void check_library(Test *t) {
  // A minimal WebM track and one silent Opus packet, for offline copy tests.
  static const unsigned char audio[] = {
      0xae, 0xa1, 0xd7, 0x81, 0x01, 0x86, 0x86, 'A',  '_',  'O',  'P',
      'U',  'S',  0x63, 0xa2, 0x93, 'O',  'p',  'u',  's',  'H',  'e',
      'a',  'd',  0x01, 0x02, 0x00, 0x00, 0x80, 0xbb, 0x00, 0x00, 0x00,
      0x00, 0x00, 0xa3, 0x87, 0x81, 0x00, 0x00, 0x80, 0xf8, 0xff, 0xfe};
  char path[1024], dest[1024], saved[1024], cache[1024];
  snprintf(path, sizeof path, "%s/Artist - Local title [ddddddddddd].webm",
           t->library);
  write_file(path, audio, sizeof audio);
  list(t, "ListLocal");
  CHECK(has_title(t, "Local title"));
  uint32_t one[] = {1}, zero[] = {0};
  const char *short_id[] = {"short"};
  rejected(t, "OutOfRange", "PlayLocal", "u", NULL, one, 1);
  rejected(t, "OutOfRange", "PlaySaved", "u", NULL, zero, 1);
  rejected(t, "InvalidArgs", "Save", "s", short_id, NULL, 0);
  simple(t, "Save", "ddddddddddd");
  simple(t, "Save", "ddddddddddd");
  list(t, "ListSaved");
  CHECK(has_title(t, "Local title") && count_id(t, "ddddddddddd") == 1);
  snprintf(saved, sizeof saved, "%s/saved", t->cache);
  CHECK(strstr(slurp(saved, NULL), "\"artists\":\"Artist\""));
  simple(t, "Unsave", "ddddddddddd");
  simple(t, "Unsave", "ddddddddddd");
  size_t len;
  char *text = slurp(saved, &len);
  CHECK(text && !len);
  list(t, "ListSaved");
  CHECK(t->count == 0);

  snprintf(dest, sizeof dest, "%s/new dir", t->home);
  char expect[1200];
  snprintf(expect, sizeof expect, "%s/test copy.webm", dest);
  download(t, dest, "test copy", path, sizeof path);
  CHECK(!strcmp(path, expect));
  CHECK(same_file(expect, audio, sizeof audio));
  const char *again[] = {"ddddddddddd", dest, "test copy.webm"};
  rejected(t, "DownloadFailed", "Download", "sss", again, NULL, 0);
  const char *up[] = {"ddddddddddd", dest, "../x"};
  rejected(t, "InvalidArgs", "Download", "sss", up, NULL, 0);
  snprintf(cache, sizeof cache, "%s/cache", t->cache);
  CHECK(!mkdir(cache, 0700) || errno == EEXIST);
  char source[1024], cached[1024];
  snprintf(source, sizeof source, "%s/Artist - Local title [ddddddddddd].webm",
           t->library);
  snprintf(cached, sizeof cached, "%s/ddddddddddd.webm", cache);
  CHECK(!rename(source, cached));
  snprintf(expect, sizeof expect, "%s/cached.webm", dest);
  download(t, dest, "cached.webm", path, sizeof path);
  CHECK(!strcmp(path, expect));
  CHECK(same_file(expect, audio, sizeof audio));
  write_file(cached, "incomplete", 10);
  const char *broken[] = {"ddddddddddd", dest, "broken"};
  rejected(t, "DownloadFailed", "Download", "sss", broken, NULL, 0);
  snprintf(expect, sizeof expect, "%s/broken.webm", dest);
  CHECK(!exists(expect));

  static const char *const methods[] = {"Autoplay", "Recommendations", "Lyrics",
                                        "RomanizedLyrics"};
  const char *bad[] = {"bad"}, *id[] = {"ddddddddddd"};
  for (size_t i = 0; i < sizeof methods / sizeof *methods; i++) {
    rejected(t, "InvalidArgs", methods[i], "s", bad, NULL, 0);
    rejected(t, "InvalidArgs", methods[i], "u", NULL, zero, 1);
    uint32_t serial = send_queue(t, methods[i], "s", id, NULL, 0);
    int conn = proxy_accept(t);
    rejected(t, "Busy", methods[i], "s", id, NULL, 0);
    list(t, "ListQueue");
    CHECK(row_index(t, "bbbbbbbbbbb") < t->count);
    session_close(&t->session, conn);
    Reply r;
    client_reply(t, serial, &r, proc_until(&t->session, CALL_TIMEOUT));
    CHECK(r.type == ERROR_REPLY && strstr(r.error, "LookupFailed"));
    free(r.raw);
  }
}

static void wait_queue_ready(Test *t) {
  // Wait until ymtui owns its bus name.
  long long until = proc_until(&t->session, 10000);
  for (;;) {
    Reply r;
    uint32_t serial = send_queue(t, "ListQueue", "", NULL, NULL, 0);
    client_reply(t, serial, &r, until);
    bool ready = r.type == METHOD_RETURN;
    free(r.raw);
    if (ready)
      break;
    CHECK(!t->app->reaped);
    CHECK(proc_left(&t->session, until) > 0);
  }
}

static void check_queue(Test *t) {
  wait_queue_ready(t);
  list(t, "ListQueue");
  CHECK(t->count == 250 && row_index(t, "00000000249") < t->count);
  const char *a[] = {"aaaaaaaaaaa"}, *bad[] = {"bad"}, *blank[] = {"   "};
  rejected(t, "Full", "Add", "s", a, NULL, 0);
  Reply r;
  call(t, &r, "Clear", "", NULL, NULL, 0);
  expect_ok(&r);
  list(t, "ListQueue");
  CHECK(t->count == 0);
  simple(t, "Add", "aaaaaaaaaaa");
  simple(t, "Add", "bbbbbbbbbbb");
  simple(t, "PlayNext", "ccccccccccc");
  list(t, "ListQueue");
  CHECK(row_index(t, "ccccccccccc") < row_index(t, "aaaaaaaaaaa") &&
        row_index(t, "aaaaaaaaaaa") < row_index(t, "bbbbbbbbbbb"));
  index_call(t, "Move", 2, 0, true);
  index_call(t, "Remove", 1, 0, false);
  list(t, "ListQueue");
  CHECK(row_index(t, "bbbbbbbbbbb") < row_index(t, "aaaaaaaaaaa") &&
        row_index(t, "ccccccccccc") == t->count);
  uint32_t two[] = {2}, move[] = {0, 2};
  rejected(t, "InvalidArgs", "Add", "s", bad, NULL, 0);
  rejected(t, "OutOfRange", "PlayAt", "u", NULL, two, 1);
  rejected(t, "OutOfRange", "Move", "uu", NULL, move, 2);
  rejected(t, "InvalidArgs", "Search", "s", blank, NULL, 0);

  // Hold the search connection open to exercise deferred replies and make
  // sure the receiver still accepts calls while waiting for the server.
  const char *query[] = {"test"}, *more[] = {"more"};
  uint32_t serial = send_queue(t, "Search", "s", query, NULL, 0);
  int conn = proxy_accept(t);
  rejected(t, "Busy", "Search", "s", more, NULL, 0);
  list(t, "ListQueue");
  CHECK(row_index(t, "aaaaaaaaaaa") < t->count);
  session_close(&t->session, conn);
  client_reply(t, serial, &r, proc_until(&t->session, CALL_TIMEOUT));
  CHECK(r.type == ERROR_REPLY && strstr(r.error, "SearchFailed"));
  free(r.raw);
}

/*
 * Exercise the real remote interface with synthetic metadata. HTTPS_PROXY
 * points to the test loopback listener; nothing is fetched or played.
 */
#define IMPORT_ID 1u
#define IMPORT_SOURCE "PLsynthetic0000000000000000000000"
#define IMPORT_FIRST "hidden00001"
#define IMPORT_SECOND "visible0002"
#define IMPORT_THIRD "visible0003"

typedef struct {
  uint32_t id, total, hidden;
  char name[128], source[128];
} PlaylistRow;

typedef struct {
  uint32_t index;
  char id[12];
  bool hidden;
} PlaylistTrackRow;

static size_t read_array(Reader *b) {
  size_t bytes = read32(b);
  b->at = (b->at + 7) & ~(size_t)7;
  CHECK(!b->bad && b->at <= b->n && bytes == b->n - b->at);
  return b->at + bytes;
}

static size_t playlist_list(Test *t, uint32_t offset, uint32_t limit,
                            PlaylistRow *rows, size_t cap) {
  Reply r;
  uint32_t args[] = {offset, limit};
  call(t, &r, "ListPlaylists", "uu", NULL, args, 2);
  CHECK(r.type == METHOD_RETURN && !strcmp(r.sig, "a(ussuu)"));
  Reader *b = &r.body;
  size_t end = read_array(b), n = 0;
  while (b->at < end && !b->bad) {
    CHECK(n < cap);
    b->at = (b->at + 7) & ~(size_t)7;
    PlaylistRow *row = &rows[n++];
    row->id = read32(b);
    snprintf(row->name, sizeof row->name, "%s", read_text(b));
    snprintf(row->source, sizeof row->source, "%s", read_text(b));
    row->total = read32(b);
    row->hidden = read32(b);
    CHECK(row->id && row->hidden <= row->total);
  }
  CHECK(!b->bad && b->at == end);
  free(r.raw);
  return n;
}

static size_t playlist_tracks(Test *t, uint32_t id, uint32_t offset,
                              uint32_t limit, bool hidden,
                              PlaylistTrackRow *rows, size_t cap) {
  Reply r;
  uint32_t args[] = {id, offset, limit, hidden};
  call(t, &r, "ListPlaylistTracks", "uuub", NULL, args, 4);
  CHECK(r.type == METHOD_RETURN && !strcmp(r.sig, "a(usssssssb)"));
  Reader *b = &r.body;
  size_t end = read_array(b), n = 0;
  while (b->at < end && !b->bad) {
    CHECK(n < cap);
    b->at = (b->at + 7) & ~(size_t)7;
    PlaylistTrackRow *row = &rows[n++];
    row->index = read32(b);
    snprintf(row->id, sizeof row->id, "%s", read_text(b));
    for (int k = 0; k < 6; k++)
      read_text(b);
    uint32_t value = read32(b);
    CHECK(value <= 1);
    row->hidden = value != 0;
  }
  CHECK(!b->bad && b->at == end);
  free(r.raw);
  return n;
}

static const PlaylistRow *find_playlist(const PlaylistRow *rows, size_t n,
                                        uint32_t id) {
  for (size_t i = 0; i < n; i++)
    if (rows[i].id == id)
      return &rows[i];
  return NULL;
}

static void seed_playlists(Test *t) {
  static const char seed[] =
      "{\"version\":2,\"next_id\":\"2\"}\n"
      "{\"type\":\"playlist\",\"id\":\"1\",\"count\":3,\"name\":\"Imported "
      "fixture\","
      "\"source\":\"" IMPORT_SOURCE "\",\"hidden_count\":1}\n"
      "{\"type\":\"track\",\"id\":\"" IMPORT_FIRST "\",\"title\":\"One\","
      "\"artists\":\"Synthetic\",\"album\":\"Fixture\",\"duration\":\"1:00\","
      "\"thumbnail\":\"\",\"artist_id\":\"\",\"album_id\":\"\"}\n"
      "{\"type\":\"track\",\"id\":\"" IMPORT_SECOND "\",\"title\":\"Two\","
      "\"artists\":\"Synthetic\",\"album\":\"Fixture\",\"duration\":\"2:00\","
      "\"thumbnail\":\"\",\"artist_id\":\"\",\"album_id\":\"\"}\n"
      "{\"type\":\"track\",\"id\":\"" IMPORT_THIRD "\",\"title\":\"Three\","
      "\"artists\":\"Synthetic\",\"album\":\"Fixture\",\"duration\":\"3:00\","
      "\"thumbnail\":\"\",\"artist_id\":\"\",\"album_id\":\"\"}\n"
      "{\"type\":\"hidden\",\"id\":\"" IMPORT_FIRST "\"}\n";
  char path[1024];
  snprintf(path, sizeof path, "%s/playlists", t->cache);
  write_file(path, seed, sizeof seed - 1);
}

static uint32_t create_playlist(Test *t, const char *name) {
  Reply r;
  const char *args[] = {name};
  call(t, &r, "CreatePlaylist", "s", args, NULL, 0);
  CHECK(r.type == METHOD_RETURN && !strcmp(r.sig, "u"));
  uint32_t id = read32(&r.body);
  CHECK(id && !r.body.bad && r.body.at == r.body.n);
  free(r.raw);
  return id;
}

static void playlist_string(Test *t, const char *method, uint32_t id,
                            const char *text) {
  Reply r;
  uint32_t nums[] = {id};
  const char *args[] = {text};
  call(t, &r, method, "us", args, nums, 1);
  expect_ok(&r);
}

static void playlist_numbers(Test *t, const char *method, const char *sig,
                             const uint32_t *args, size_t n) {
  Reply r;
  call(t, &r, method, sig, NULL, args, n);
  expect_ok(&r);
}

static void check_introspection(Test *t) {
  uint32_t serial =
      client_call(&t->client, DEST, "org.freedesktop.DBus.Introspectable",
                  "Introspect", "", NULL);
  Reply r;
  client_reply(t, serial, &r, proc_until(&t->session, CALL_TIMEOUT));
  CHECK(r.type == METHOD_RETURN && !strcmp(r.sig, "s"));
  const char *xml = read_text(&r.body);
  const char *members[] = {
      "ListQueue",           "ListPlaylists",     "CreatePlaylist",
      "RenamePlaylist",      "DeletePlaylist",    "AddPlaylistTrack",
      "RemovePlaylistTrack", "MovePlaylistTrack", "PlayPlaylist",
      "ListPlaylistTracks",  "ImportPlaylist",    "RefreshPlaylist",
      "HidePlaylistTrack",   "ShowPlaylistTrack", "BrowseArtist",
      "BrowseAlbum",         "SaveAlbumPlaylist", "BrowseSection",
      "GetBrowseInfo",
      "ListBrowseTracks",    "ListBrowseLinks",   "PlaylistsChanged"};
  for (size_t i = 0; i < sizeof members / sizeof *members; i++) {
    char member[128];
    snprintf(member, sizeof member, "name='%s'", members[i]);
    CHECK(strstr(xml, member));
  }
  CHECK(strstr(xml, "a(usssssssb)") && strstr(xml, "a(usssss)") &&
        strstr(xml, "</node>") && !r.body.bad && r.body.at == r.body.n);
  free(r.raw);
}

static void check_imported_fixture(Test *t) {
  PlaylistRow pl[8];
  size_t n = playlist_list(t, 0, 0, pl, 8);
  const PlaylistRow *row = find_playlist(pl, n, IMPORT_ID);
  CHECK(row && !strcmp(row->source, IMPORT_SOURCE) && row->total == 3 &&
        row->hidden == 1);
  PlaylistTrackRow tracks[4];
  CHECK(playlist_tracks(t, IMPORT_ID, 0, 0, false, tracks, 4) == 2);
  CHECK(tracks[0].index == 1 && !strcmp(tracks[0].id, IMPORT_SECOND) &&
        !tracks[0].hidden && tracks[1].index == 2 &&
        !strcmp(tracks[1].id, IMPORT_THIRD) && !tracks[1].hidden);
  CHECK(playlist_tracks(t, IMPORT_ID, 0, 1, true, tracks, 4) == 1);
  CHECK(tracks[0].index == 0 && !strcmp(tracks[0].id, IMPORT_FIRST) &&
        tracks[0].hidden);
  CHECK(playlist_tracks(t, IMPORT_ID, 1, 1, false, tracks, 4) == 1);
  CHECK(tracks[0].index == 2 && !strcmp(tracks[0].id, IMPORT_THIRD));
}

static void remote_failure(Test *t, const char *method, const char *sig,
                           const char *const *strings, const uint32_t *nums,
                           size_t nnums) {
  uint32_t serial = send_queue(t, method, sig, strings, nums, nnums);
  int conn = proxy_accept(t);
  // A second remote operation is rejected while the first one is pending;
  // independent metadata/local listing calls remain responsive.
  const char *artist[] = {"UCsynthetic"};
  rejected(t, "Busy", "BrowseArtist", "s", artist, NULL, 0);
  PlaylistRow rows[8];
  CHECK(playlist_list(t, 0, 0, rows, 8) == 2);
  session_close(&t->session, conn);
  Reply r;
  client_reply(t, serial, &r, proc_until(&t->session, CALL_TIMEOUT));
  CHECK(r.type == ERROR_REPLY && strstr(r.error, "LookupFailed"));
  free(r.raw);
}

static uint32_t check_playlists(Test *t) {
  check_introspection(t);
  check_imported_fixture(t);
  uint32_t imported[] = {IMPORT_ID}, imported_index[] = {IMPORT_ID, 0};
  uint32_t imported_move[] = {IMPORT_ID, 0, 1};
  const char *video[] = {"aaaaaaaaaaa"};
  // Imported membership is immutable on the wire; hiding is separate.
  rejected(t, "ReadOnly", "RemovePlaylistTrack", "uu", NULL, imported_index, 2);
  rejected(t, "ReadOnly", "MovePlaylistTrack", "uuu", NULL, imported_move, 3);
  rejected(t, "ReadOnly", "AddPlaylistTrack", "us", video, imported, 1);
  playlist_string(t, "ShowPlaylistTrack", IMPORT_ID, IMPORT_FIRST);
  PlaylistTrackRow tracks[4];
  CHECK(playlist_tracks(t, IMPORT_ID, 0, 0, false, tracks, 4) == 3);
  CHECK(tracks[0].index == 0 && !tracks[0].hidden);
  playlist_string(t, "HidePlaylistTrack", IMPORT_ID, IMPORT_FIRST);
  check_imported_fixture(t);

  uint32_t first = create_playlist(t, "Local fixture");
  uint32_t second = create_playlist(t, "Other");
  CHECK(first != second && first != IMPORT_ID && second != IMPORT_ID);
  PlaylistRow pl[8];
  CHECK(playlist_list(t, 0, 1, pl, 8) == 1);
  uint32_t page0 = pl[0].id;
  CHECK(playlist_list(t, 1, 1, pl, 8) == 1 && pl[0].id != page0);
  CHECK(playlist_list(t, 0, 0, pl, 8) == 3);
  playlist_string(t, "RenamePlaylist", first, "Renamed fixture");
  playlist_string(t, "AddPlaylistTrack", first, "aaaaaaaaaaa");
  playlist_string(t, "AddPlaylistTrack", first, "bbbbbbbbbbb");
  uint32_t move[] = {first, 1, 0}, remove[] = {first, 1};
  playlist_numbers(t, "MovePlaylistTrack", "uuu", move, 3);
  CHECK(playlist_tracks(t, first, 0, 1, false, tracks, 4) == 1);
  CHECK(tracks[0].index == 0 && !strcmp(tracks[0].id, "bbbbbbbbbbb"));
  CHECK(playlist_tracks(t, first, 1, 1, false, tracks, 4) == 1);
  CHECK(tracks[0].index == 1 && !strcmp(tracks[0].id, "aaaaaaaaaaa"));
  playlist_numbers(t, "RemovePlaylistTrack", "uu", remove, 2);
  CHECK(playlist_tracks(t, first, 0, 0, false, tracks, 4) == 1 &&
        !strcmp(tracks[0].id, "bbbbbbbbbbb"));
  CHECK(playlist_tracks(t, first, 1, 0, false, tracks, 4) == 0);

  uint32_t delete_id[] = {second};
  playlist_numbers(t, "DeletePlaylist", "u", delete_id, 1);
  uint32_t replacement = create_playlist(t, "Replacement");
  CHECK(replacement != first && replacement != second &&
        replacement != IMPORT_ID);
  delete_id[0] = replacement;
  playlist_numbers(t, "DeletePlaylist", "u", delete_id, 1);

  uint32_t bad_page[] = {0, 101};
  uint32_t bad_index[] = {first, 99}, unknown[] = {second};
  const char *blank[] = {"   "}, *bad_id[] = {"bad"};
  rejected(t, "InvalidArgs", "ListPlaylists", "uu", NULL, bad_page, 2);
  rejected(t, "InvalidArgs", "CreatePlaylist", "s", blank, NULL, 0);
  rejected(t, "InvalidArgs", "AddPlaylistTrack", "us", bad_id, &first, 1);
  rejected(t, "OutOfRange", "RemovePlaylistTrack", "uu", NULL, bad_index, 2);
  rejected(t, "OutOfRange", "PlayPlaylist", "uu", NULL, bad_index, 2);
  rejected(t, "NotFound", "DeletePlaylist", "u", NULL, unknown, 1);
  rejected(t, "NotFound", "GetBrowseInfo", "u", NULL, imported, 1);
  rejected(t, "NotFound", "SaveAlbumPlaylist", "u", NULL, imported, 1);

  const char *import[] = {
      "https://music.youtube.com/playlist?list=PLotherSynthetic"};
  const char *artist[] = {"UCsynthetic"}, *album[] = {"MPREb_synthetic"};
  const char *section[] = {"MPADUCsynthetic", "params"};
  remote_failure(t, "ImportPlaylist", "s", import, NULL, 0);
  remote_failure(t, "RefreshPlaylist", "u", NULL, imported, 1);
  remote_failure(t, "BrowseArtist", "s", artist, NULL, 0);
  remote_failure(t, "BrowseAlbum", "s", album, NULL, 0);
  remote_failure(t, "BrowseSection", "ss", section, NULL, 0);
  check_imported_fixture(t);
  return first;
}

static void check_playlist_reload(Test *t, uint32_t local_id) {
  PlaylistRow pl[8];
  size_t n = playlist_list(t, 0, 0, pl, 8);
  CHECK(n == 2);
  const PlaylistRow *row = find_playlist(pl, n, local_id);
  CHECK(row && !strcmp(row->name, "Renamed fixture") && !*row->source &&
        row->total == 1 && !row->hidden);
  PlaylistTrackRow tracks[4];
  CHECK(playlist_tracks(t, local_id, 0, 0, false, tracks, 4) == 1 &&
        !strcmp(tracks[0].id, "bbbbbbbbbbb"));
  check_imported_fixture(t);
}

static void add_env(Test *t, const char *entry) {
  CHECK(t->env_count + 1 < sizeof t->env / sizeof *t->env);
  t->env[t->env_count++] = strdup(entry);
}

static void build_env(Test *t) {
  char buf[1024];
  for (char **e = environ; *e; e++)
    if (strncmp(*e, "HOME=", 5) && strncmp(*e, "DBUS_", 5) &&
        strncmp(*e, "XDG_", 4) && strncmp(*e, "YMTUI_LIBRARY=", 14) &&
        strncasecmp(*e, "https_proxy=", 12) && strncasecmp(*e, "no_proxy=", 9))
      add_env(t, *e);
  snprintf(buf, sizeof buf, "HOME=%s", t->home);
  add_env(t, buf);
  snprintf(buf, sizeof buf, "YMTUI_LIBRARY=%s", t->library);
  add_env(t, buf);
  snprintf(buf, sizeof buf, "https_proxy=http://127.0.0.1:%u", t->port);
  add_env(t, buf);
  snprintf(buf, sizeof buf, "HTTPS_PROXY=http://127.0.0.1:%u", t->port);
  add_env(t, buf);
  add_env(t, "no_proxy=");
  add_env(t, "NO_PROXY=");
  const char *dirs[] = {"XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
                        "XDG_RUNTIME_DIR"};
  for (size_t i = 0; i < 4; i++) {
    snprintf(buf, sizeof buf, "%s=%s/%s", dirs[i], t->home, dirs[i]);
    add_env(t, buf);
    snprintf(buf, sizeof buf, "%s/%s", t->home, dirs[i]);
    CHECK(!mkdir(buf, 0700));
  }
}

static void start_bus(Test *t) {
  char *argv[] = {"dbus-daemon", "--session", "--nofork", "--print-address=1",
                  NULL};
  t->bus = proc_spawn(&t->session, "dbus-daemon", argv, t->env, false);
  long long until = proc_until(&t->session, CALL_TIMEOUT);
  while (!memchr(t->bus->output.data ? t->bus->output.data : "", '\n',
                 t->bus->output.len)) {
    CHECK(!t->bus->reaped);
    CHECK(proc_pump(&t->session, until));
  }
  size_t n =
      (size_t)((char *)memchr(t->bus->output.data, '\n', t->bus->output.len) -
               t->bus->output.data);
  CHECK(n < sizeof t->address);
  memcpy(t->address, t->bus->output.data, n);
  t->address[n] = 0;
  char buf[512];
  snprintf(buf, sizeof buf, "DBUS_SESSION_BUS_ADDRESS=%s", t->address);
  add_env(t, buf);
}

int main(int argc, char **argv) {
  static Test t;
  const char *mode = argc > 1 ? argv[1] : "";
  Session *s = &t.session;
  session_init(s, !strcmp(mode, "--timeout") ? 4000 : 90000);
  session_temp(s, "/tmp");
  snprintf(t.home, sizeof t.home, "%s", s->temp);
  snprintf(t.library, sizeof t.library, "%s", t.home);
  snprintf(t.cache, sizeof t.cache, "%s/.cache/ytm", t.home);

  t.proxy = socket(AF_INET, SOCK_STREAM, 0);
  CHECK(t.proxy >= 0);
  session_fd(s, t.proxy);
  CHECK(!fcntl(t.proxy, F_SETFL, O_NONBLOCK));
  struct sockaddr_in addr = {.sin_family = AF_INET};
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  CHECK(!bind(t.proxy, (struct sockaddr *)&addr, sizeof addr) &&
        !listen(t.proxy, 8));
  socklen_t alen = sizeof addr;
  CHECK(!getsockname(t.proxy, (struct sockaddr *)&addr, &alen));
  t.port = ntohs(addr.sin_port);
  char pathbuf[1024];
  build_env(&t);

  snprintf(pathbuf, sizeof pathbuf, "%s/.cache", t.home);
  CHECK(!mkdir(pathbuf, 0700));
  CHECK(!mkdir(t.cache, 0700));
  snprintf(t.cache, sizeof t.cache, "%s/.cache/ytm", t.home);
  char queue[1024];
  snprintf(queue, sizeof queue, "%s/queue", t.cache);
  FILE *f = fopen(queue, "w");
  CHECK(f);
  char text[512];
  for (int i = 0; i < 250; i++) {
    fprintf(f, "{\"kind\":\"%c\",\"id\":\"%011d\"", i < 50 ? '+' : '*', i);
    const char *keys[] = {"title", "artists", "album"};
    for (int k = 0; k < 3; k++) {
      memset(text, 'a' + k, 511);
      text[511] = 0;
      fprintf(f, ",\"%s\":\"%s\"", keys[k], text);
    }
    fprintf(f, ",\"duration\":\"3:05\"}\n");
  }
  CHECK(!fclose(f));

  seed_playlists(&t);
  start_bus(&t);
  client_open(&t, t.address);
  hello(&t);

  char *app_argv[] = {"./ymtui", "--local", NULL};
  t.app = proc_spawn(s, "ymtui", app_argv, t.env, true);
  if (!strcmp(mode, "--fail")) {
    // Let both children start, then fail like a broken assertion.
    long long until = proc_until(s, 1000);
    while (proc_left(s, until))
      proc_pump(s, until);
    CHECK(!"forced failure");
  }
  if (!strcmp(mode, "--abort")) {
    long long until = proc_until(s, 1000);
    while (proc_left(s, until))
      proc_pump(s, until);
    abort();
  }
  if (!strcmp(mode, "--timeout")) {
    for (;;)
      CHECK(proc_pump(s, proc_until(s, 1000)));
  }
  if (!strcmp(mode, "--hang")) {
    // A child that ignores SIGTERM must still be killed after the grace.
    kill(t.app->pid, SIGSTOP);
    for (;;)
      CHECK(proc_pump(s, proc_until(s, 1000)));
  }

  check_queue(&t);
  check_library(&t);
  uint32_t local_id = check_playlists(&t);

  proc_stop(s, t.app);
  CHECK(t.app->reaped && !t.app->killed);
  CHECK(WIFEXITED(t.app->status) || WIFSIGNALED(t.app->status));

  size_t len;
  char *lines = slurp(queue, &len);
  CHECK(lines);
  char ids[2][64] = {{0}};
  size_t n = 0;
  for (char *line = strtok(lines, "\n"); line; line = strtok(NULL, "\n")) {
    char *id = strstr(line, "\"id\":\"");
    CHECK(id && n < 2);
    snprintf(ids[n++], sizeof ids[0], "%.11s", id + 6);
  }
  CHECK(n == 2 && !strcmp(ids[0], "bbbbbbbbbbb") &&
        !strcmp(ids[1], "aaaaaaaaaaa"));
  // Restart against the same disposable HOME and prove local/imported
  // playlist state survives a new application process.
  t.app = proc_spawn(s, "ymtui", app_argv, t.env, true);
  wait_queue_ready(&t);
  check_playlist_reload(&t, local_id);
  proc_stop(s, t.app);
  CHECK(t.app->reaped && !t.app->killed);
  puts("D-Bus queue and playlist tests passed");
  return 0;
}
