#define _POSIX_C_SOURCE 200809L
#include "roman.h"
#include "http_buffer.h"
#include "json.h"
#include <curl/curl.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define ROMAN_PREFIX                                                           \
  "https://clients5.google.com/translate_a/"                                   \
  "single?client=dict-chrome-ex&sl=auto&q="
#define ROMAN_SUFFIX "&dj=1&ie=UTF-8&oe=UTF-8&dt=rm"

typedef struct {
  char *data;
  size_t size;
  bool failed;
} Text;

static void put(Text *t, const char *s, size_t n) {
  if (t->failed)
    return;
  char *p = realloc(t->data, t->size + n + 1);
  if (!p) {
    t->failed = true;
    return;
  }
  t->data = p;
  memcpy(p + t->size, s, n);
  t->size += n;
  p[t->size] = 0;
}
static void puts_text(Text *t, const char *s) { put(t, s, strlen(s)); }

static size_t decode(const unsigned char *s, size_t n, unsigned *cp) {
  *cp = s[0];
  size_t len = s[0] >= 0xf0 && s[0] <= 0xf4 ? 4
               : s[0] >= 0xe0               ? 3
               : s[0] >= 0xc0               ? 2
                                            : 1;
  if (len == 1 || len > n || s[0] > 0xf4)
    return 1;
  unsigned c = s[0] & (0x7f >> len);
  for (size_t i = 1; i < len; i++) {
    if ((s[i] & 0xc0) != 0x80)
      return 1;
    c = (c << 6) | (s[i] & 0x3f);
  }
  *cp = c;
  return len;
}
static bool cjk(unsigned c) {
  return (c >= 0x1100 && c <= 0x11ff) || (c >= 0x2e80 && c <= 0x2fdf) ||
         c == 0x3005 || c == 0x3006 || c == 0x3007 ||
         (c >= 0x3040 && c <= 0x30ff) || (c >= 0x3100 && c <= 0x312f) ||
         (c >= 0x3130 && c <= 0x318f) || (c >= 0x3190 && c <= 0x31ff) ||
         (c >= 0x3400 && c <= 0x4dbf) || (c >= 0x4e00 && c <= 0x9fff) ||
         (c >= 0xa960 && c <= 0xa97f) || (c >= 0xac00 && c <= 0xd7af) ||
         (c >= 0xd7b0 && c <= 0xd7ff) || (c >= 0xf900 && c <= 0xfaff) ||
         (c >= 0xff66 && c <= 0xff9f) || (c >= 0x20000 && c <= 0x323af);
}
bool roman_has_cjk(const char *text, size_t length) {
  for (size_t i = 0; i < length;) {
    unsigned cp;
    i += decode((const unsigned char *)text + i, length - i, &cp);
    if (cjk(cp))
      return true;
  }
  return false;
}

char *parse_roman(const char *data) {
  JsonDoc doc = json_parse(data);
  Json *sentences = get(doc.root, "sentences");
  Text t = {0};
  for (size_t i = 0; i < length(sentences); i++)
    puts_text(&t, str(at(sentences, i), "src_translit"));
  json_free(&doc);
  if (t.failed || !t.data || !*t.data) {
    free(t.data);
    return NULL;
  }
  return t.data;
}

bool roman_map(const char *data, const char *separator, const size_t *lines,
               size_t count, char **outputs) {
  char *text = parse_roman(data);
  if (!text)
    return false;
  bool ok = true;
  size_t parts = 1;
  for (const char *p = text; (p = strstr(p, separator)); p += strlen(separator))
    parts++;
  if (parts != count) {
    free(text);
    return false;
  }
  char *p = text;
  for (size_t i = 0; i < count && ok; i++) {
    char *next = strstr(p, separator);
    char *end = next ? next : p + strlen(p);
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
      p++;
    while (end > p && (end[-1] == ' ' || end[-1] == '\n' || end[-1] == '\r' ||
                       end[-1] == '\t'))
      end--;
    if (p == end) {
      ok = false;
      break;
    }
    size_t line = lines[i];
    const char *old = outputs[line];
    size_t used = old ? strlen(old) : 0;
    char *joined = realloc(outputs[line], used + (size_t)(end - p) + 2);
    if (!joined) {
      ok = false;
      break;
    }
    if (used)
      joined[used++] = ' ';
    memcpy(joined + used, p, (size_t)(end - p));
    joined[used + (size_t)(end - p)] = 0;
    outputs[line] = joined;
    if (next)
      p = next + strlen(separator);
  }
  free(text);
  return ok;
}

static bool plain(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
}
static size_t encoded(const char *s, size_t n) {
  size_t size = 0;
  for (size_t i = 0; i < n; i++)
    size += plain((unsigned char)s[i]) ? 1 : 3;
  return size;
}
static void encode(Text *t, const char *s, size_t n) {
  static const char hex[] = "0123456789ABCDEF";
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (plain(c))
      put(t, s + i, 1);
    else {
      char e[3] = {'%', hex[c >> 4], hex[c & 15]};
      put(t, e, 3);
    }
  }
}
static char *fetch_roman(CURL *curl, const char *url, char error[160]) {
  HttpBuffer response = {.limit = 8 * 1024 * 1024};
  curl_easy_setopt(curl, CURLOPT_URL, url);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
  CURLcode code = curl_easy_perform(curl);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  if (code != CURLE_OK)
    snprintf(error, 160, "Romanization failed: %.100s",
             curl_easy_strerror(code));
  else if (status != 200)
    snprintf(error, 160, "Romanization failed: HTTP %ld", status);
  else if (response.data)
    return response.data;
  else
    strcpy(error, "Romanization failed: unexpected response");
  free(response.data);
  return NULL;
}

typedef struct {
  size_t start, length;
} Line;
typedef struct {
  const char *text;
  size_t length, line, size;
} Segment;

// Split long CJK lines only at UTF-8 boundaries. Each segment remembers
// its original line so the response can restore the original layout.
static size_t split_lines(const char *lyrics, Line *lines, size_t count,
                          Segment *segments, size_t capacity) {
  size_t nsegments = 0;
  size_t start = 0;
  for (size_t i = 0; i < count; i++) {
    const char *nl = strchr(lyrics + start, '\n');
    size_t end = nl ? (size_t)(nl - lyrics) : strlen(lyrics);
    lines[i] = (Line){start, end - start};
    if (roman_has_cjk(lyrics + start, end - start)) {
      size_t limit = end;
      while (limit > start && lyrics[limit - 1] == '\r')
        limit--;
      size_t seg = start, used = 0;
      for (size_t p = start; p < limit;) {
        unsigned cp;
        size_t n = decode((const unsigned char *)lyrics + p, limit - p, &cp);
        size_t e = encoded(lyrics + p, n);
        if (used + e > capacity) {
          segments[nsegments++] = (Segment){lyrics + seg, p - seg, i, used};
          seg = p;
          used = 0;
        }
        used += e;
        p += n;
      }
      if (limit > seg)
        segments[nsegments++] = (Segment){lyrics + seg, limit - seg, i, used};
    }
    start = end + 1;
  }
  return nsegments;
}

char *romanize_with(const char *lyrics, char error[160], RomanFetch fetch) {
  size_t count = 1;
  for (const char *p = lyrics; *p; p++)
    if (*p == '\n')
      count++;
  Line *lines = calloc(count, sizeof *lines);
  char **out = calloc(count, sizeof *out);
  size_t max_segments = strlen(lyrics) + 1;
  Segment *segments = calloc(max_segments, sizeof *segments);
  size_t *map = calloc(max_segments, sizeof *map);
  char *result = NULL;
  CURL *curl = curl_easy_init();

  // Google joins newline-separated input, so insert a separator that survives.
  const char *separator = "|";
  char numeric[32] = "9876543210";
  if (strchr(lyrics, '|') || strstr(lyrics, "｜")) {
    for (unsigned i = 1; strstr(lyrics, numeric); i++)
      snprintf(numeric, sizeof numeric, "9876543210%u", i);
    separator = numeric;
  }

  if (!lines || !out || !segments || !map || !curl) {
    strcpy(error, "Cannot initialize romanization");
    goto done;
  }
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive_text);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

  size_t capacity =
      ROMAN_URL_LIMIT - strlen(ROMAN_PREFIX) - strlen(ROMAN_SUFFIX);
  size_t sep_size = encoded(" ", 1) * 2 + encoded(separator, strlen(separator));
  size_t nsegments = split_lines(lyrics, lines, count, segments, capacity);

  for (size_t first = 0; first < nsegments;) {
    Text url = {0};
    puts_text(&url, ROMAN_PREFIX);
    size_t last = first, used = 0;
    while (last < nsegments) {
      size_t need = segments[last].size + (last > first ? sep_size : 0);
      if (last > first && used + need > capacity)
        break;
      if (last > first) {
        puts_text(&url, "%20");
        encode(&url, separator, strlen(separator));
        puts_text(&url, "%20");
      }
      encode(&url, segments[last].text, segments[last].length);
      used += need;
      map[last - first] = segments[last].line;
      last++;
    }
    puts_text(&url, ROMAN_SUFFIX);
    if (url.failed) {
      strcpy(error, "Out of memory");
      free(url.data);
      goto done;
    }
    char *response =
        fetch ? fetch(url.data, error) : fetch_roman(curl, url.data, error);
    free(url.data);
    if (!response)
      goto done;
    bool mapped = roman_map(response, separator, map, last - first, out);
    free(response);
    if (!mapped) {
      strcpy(error, "Romanization failed: unexpected response");
      goto done;
    }
    first = last;
  }

  Text all = {0};
  for (size_t i = 0; i < count; i++) {
    if (out[i]) {
      puts_text(&all, out[i]);
      size_t end = lines[i].start + lines[i].length;
      if (lines[i].length && lyrics[end - 1] == '\r')
        put(&all, "\r", 1);
    } else
      put(&all, lyrics + lines[i].start, lines[i].length);
    if (i + 1 < count)
      put(&all, "\n", 1);
  }
  if (all.failed) {
    free(all.data);
    strcpy(error, "Out of memory");
  } else
    result = all.data;
done:
  if (out)
    for (size_t i = 0; i < count; i++)
      free(out[i]);
  free(out);
  free(lines);
  free(segments);
  free(map);
  if (curl)
    curl_easy_cleanup(curl);
  return result;
}

static struct {
  pid_t pid;
  FILE *file;
} job;

void roman_cancel(void) {
  if (job.pid > 0) {
    kill(job.pid, SIGKILL);
    while (waitpid(job.pid, NULL, 0) < 0 && errno == EINTR) {
    }
    fclose(job.file);
  }
  job.pid = 0;
  job.file = NULL;
}
bool roman_pending(void) { return job.pid > 0; }

bool roman_start(const char *lyrics) {
  roman_cancel();
  FILE *file = tmpfile();
  if (!file)
    return false;
  pid_t pid = fork();
  if (pid < 0) {
    fclose(file);
    return false;
  }
  if (!pid) {
    signal(SIGTERM, SIG_DFL);
    char error[160] = "Romanization failed";
    char *result = romanize_with(lyrics, error, NULL);
    bool ok = fputc(result ? 1 : 0, file) != EOF &&
              fputs(result ? result : error, file) != EOF && fflush(file) == 0;
    _exit(ok ? 0 : 1);
  }
  job.pid = pid;
  job.file = file;
  return true;
}

bool roman_poll(char **result, char error[160]) {
  if (!job.pid)
    return false;
  int status;
  pid_t done = waitpid(job.pid, &status, WNOHANG);
  if (done == 0 || (done < 0 && errno == EINTR))
    return false;
  *result = NULL;
  strcpy(error, "Romanization failed");
  if (done == job.pid && WIFEXITED(status) && !WEXITSTATUS(status) &&
      fseek(job.file, 0, SEEK_END) == 0) {
    long size = ftell(job.file);
    if (size > 0 && fseek(job.file, 0, SEEK_SET) == 0) {
      char *data = calloc((size_t)size, 1);
      int kind = fgetc(job.file);
      if (data &&
          fread(data, 1, (size_t)size - 1, job.file) == (size_t)size - 1) {
        if (kind == 1) {
          *result = data;
          data = NULL;
          *error = 0;
        } else
          snprintf(error, 160, "%.159s", data);
      }
      free(data);
    }
  }
  fclose(job.file);
  job.pid = 0;
  job.file = NULL;
  return true;
}
