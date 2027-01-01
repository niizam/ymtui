#include "json.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// hojson places stack nodes directly after variable length strings. Tell
// Clang and GCC that their pointer fields can start at unaligned addresses.
#pragma pack(push, 1)
#define HOJSON_IMPLEMENTATION
#include "vendor/hojson.h"
#pragma pack(pop)

// Preorder index. Each span skips an entire subtree in one step. Tokens and
// strings live until json_free, independent of hojson's transient workspace.
struct Json {
  const char *key;
  union {
    const char *text;
    long integer;
  };
  unsigned span, count;
  hojson_code_t kind;
  hojson_type_t type;
};

void json_free(JsonDoc *doc) {
  free(doc->root);
  free(doc->strings);
  *doc = (JsonDoc){0};
}

static char *copy(char **cursor, const char *end, const char *s) {
  size_t len = strlen(s) + 1;
  if (len > (size_t)(end - *cursor))
    return NULL;
  char *p = *cursor;
  memcpy(p, s, len);
  *cursor += len;
  return p;
}

static int hex4(const char *p) {
  int n = 0;
  for (int i = 0; i < 4; i++) {
    int c = (unsigned char)p[i];
    if (c >= '0' && c <= '9')
      n = n * 16 + c - '0';
    else if (c >= 'a' && c <= 'f')
      n = n * 16 + c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      n = n * 16 + c - 'A' + 10;
    else
      return -1;
  }
  return n;
}

// Upstream handles raw UTF-8, but drops escaped surrogate pairs and
// misencodes two-byte escapes. Normalize only non-ASCII escapes, leaving
// escaped quotes, backslashes and other JSON syntax to hojson.
static bool normalize(const char *s, char *p) {
  while (*s) {
    if (*s != '\\') {
      *p++ = *s++;
      continue;
    }
    if (!s[1])
      return false;
    if (s[1] != 'u') {
      *p++ = *s++;
      *p++ = *s++;
      continue;
    }
    int u = hex4(s + 2);
    if (u <= 0)
      return false;
    if (u < 128) {
      memcpy(p, s, 6);
      p += 6;
      s += 6;
      continue;
    }
    s += 6;
    if (u >= 0xd800 && u <= 0xdfff) {
      if (u >= 0xdc00 || strncmp(s, "\\u", 2))
        return false;
      int low = hex4(s + 2);
      if (low < 0xdc00 || low > 0xdfff)
        return false;
      u = 0x10000 + ((u - 0xd800) << 10) + (low - 0xdc00);
      s += 6;
    }
    if (u >= 0x10000) {
      *p++ = (char)(0xf0 | (u >> 18));
      *p++ = (char)(0x80 | ((u >> 12) & 63));
    } else if (u >= 0x800)
      *p++ = (char)(0xe0 | (u >> 12));
    else
      *p++ = (char)(0xc0 | (u >> 6));
    if (u >= 0x800)
      *p++ = (char)(0x80 | ((u >> 6) & 63));
    *p++ = (char)(0x80 | (u & 63));
  }
  *p = 0;
  return true;
}

JsonDoc json_parse(const char *data) {
  JsonDoc doc = {0};
  size_t len = strlen(data);
  if (!len || len > 8 * 1024 * 1024)
    return doc;
  // Strings use at most their source length including quotes. Leave space
  // for the parser's stack even when most of the input is a single value.
  size_t size = len + 8192;
  char *workspace = malloc(size);
  char *normalized = NULL;
  doc.strings = malloc(len + 1);
  if (!workspace || !doc.strings)
    goto fail;
  if (strstr(data, "\\u")) {
    normalized = malloc(len + 1);
    if (!normalized || !normalize(data, normalized))
      goto fail;
    data = normalized;
    len = strlen(data);
  }
  char *next = doc.strings;
  const char *end = doc.strings + len + 1;
  hojson_context_t ctx;
  hojson_init(&ctx, workspace, size);
  size_t parents[128], depth = 0, used = 0, capacity = 0;
  for (;;) {
    hojson_code_t code = hojson_parse(&ctx, data, len);
    if (code <= HOJSON_NO_OP)
      goto fail;
    if (code == HOJSON_END_OF_DOCUMENT) {
      if (depth || !used || ctx.iterator[strspn(ctx.iterator, " \t\r\n")])
        goto fail;
      break;
    }
    if (code == HOJSON_NAME)
      continue;
    if (code == HOJSON_OBJECT_END || code == HOJSON_ARRAY_END) {
      if (!depth)
        goto fail;
      size_t start = parents[--depth];
      doc.root[start].span = (unsigned)(used - start);
      continue;
    }
    if (depth >= 128 || used >= 1048576)
      goto fail;
    if (used == capacity) {
      capacity = capacity ? capacity * 2 : 128;
      Json *p = realloc(doc.root, capacity * sizeof *p);
      if (!p)
        goto fail;
      doc.root = p;
    }
    if (depth)
      doc.root[parents[depth - 1]].count++;
    Json *v = doc.root + used;
    *v = (Json){.kind = code, .span = 1};
    if (ctx.name && !(v->key = copy(&next, end, ctx.name)))
      goto fail;
    if (code == HOJSON_VALUE) {
      v->type = ctx.value_type;
      if (v->type == HOJSON_TYPE_STRING) {
        v->text = copy(&next, end, ctx.string_value ? ctx.string_value : "");
        if (!v->text)
          goto fail;
      } else if (v->type == HOJSON_TYPE_INTEGER)
        v->integer = ctx.integer_value;
    } else
      parents[depth++] = used;
    used++;
  }
  free(normalized);
  free(workspace);
  return doc;
fail:
  free(normalized);
  free(workspace);
  json_free(&doc);
  return doc;
}
Json *get(Json *obj, const char *key) {
  if (!obj || obj->kind != HOJSON_OBJECT_BEGIN)
    return NULL;
  for (Json *p = obj + 1; p < obj + obj->span; p += p->span)
    if (p->key && !strcmp(p->key, key))
      return p;
  return NULL;
}
bool is_array(Json *a) { return a && a->kind == HOJSON_ARRAY_BEGIN; }
size_t length(Json *a) { return is_array(a) ? a->count : 0; }
Json *at(Json *a, size_t index) {
  if (index >= length(a))
    return NULL;
  Json *p = a + 1;
  while (index--)
    p += p->span;
  return p;
}
const char *str(Json *obj, const char *key) {
  Json *v = get(obj, key);
  return v && v->type == HOJSON_TYPE_STRING ? v->text : "";
}
bool json_integer_checked(Json *obj, const char *key, long long *out) {
  Json *v = get(obj, key);
  if (!v)
    return false;
  if (v->type == HOJSON_TYPE_INTEGER) {
    *out = v->integer;
    return true;
  }
  if (v->type != HOJSON_TYPE_STRING || !*v->text)
    return false;
  const char *digits = v->text + (*v->text == '-');
  if (!*digits || strspn(digits, "0123456789") != strlen(digits))
    return false;
  char *end;
  errno = 0;
  long long n = strtoll(v->text, &end, 10);
  if (errno || *end)
    return false;
  *out = n;
  return true;
}

long long json_integer(Json *obj, const char *key) {
  long long out = 0;
  return json_integer_checked(obj, key, &out) ? out : 0;
}

char *json_quote(const char *s) {
  size_t n = strlen(s);
  if (n > (SIZE_MAX - 3) / 6)
    return NULL;
  char *out = malloc(n * 6 + 3);
  if (!out)
    return NULL;
  char *p = out;
  *p++ = '"';
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c < 32) {
      snprintf(p, 7, "\\u%04x", (unsigned)c);
      p += 6;
    } else {
      if (c == '"' || c == '\\')
        *p++ = '\\';
      *p++ = *s;
    }
  }
  *p++ = '"';
  *p = 0;
  return out;
}
