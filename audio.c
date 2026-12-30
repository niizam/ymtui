#define _POSIX_C_SOURCE 200809L
#include "output.h"
#include "playback.h"
#include <limits.h>
#include <opus/opus.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
  const unsigned char *p, *end;
} Bytes;
typedef struct {
  const unsigned char *p;
  int size;
  int64_t start;
} Packet;
typedef struct {
  Packet *packets;
  size_t count, capacity;
  uint64_t number;
  int64_t frames;
  int skip, gain;
} Stream;

// EBML IDs retain their length bit. Sizes and block track numbers strip it.
static bool vint(Bytes *src, bool id, uint64_t *value) {
  if (src->p == src->end || !*src->p)
    return false;
  unsigned mask = 128, n = 1;
  while (!(*src->p & mask)) {
    mask >>= 1;
    n++;
  }
  if ((id && n > 4) || src->end - src->p < n)
    return false;
  uint64_t v = *src->p++;
  if (!id)
    v ^= mask;
  for (unsigned i = 1; i < n; i++)
    v = (v << 8) | *src->p++;
  *value = (!id && v == ((UINT64_C(1) << (7 * n)) - 1)) ? UINT64_MAX : v;
  return true;
}
static bool element(Bytes *src, uint64_t *id, Bytes *body) {
  uint64_t size;
  if (!vint(src, true, id) || !vint(src, false, &size))
    return false;
  if (size == UINT64_MAX && (*id == 0x18538067 || *id == 0x1f43b675))
    size = src->end - src->p;
  if (size > (uint64_t)(src->end - src->p))
    return false;
  body->p = src->p;
  src->p += size;
  body->end = src->p;
  return true;
}
static uint64_t integer(Bytes b) {
  uint64_t v = 0;
  if (b.end - b.p > 8)
    return 0;
  while (b.p < b.end)
    v = (v << 8) | *b.p++;
  return v;
}
static bool track(Stream *s, Bytes data) {
  uint64_t id, number = 0;
  Bytes b;
  const unsigned char *head = NULL;
  bool opus = false;
  while (data.p < data.end) {
    if (!element(&data, &id, &b))
      return false;
    if (id == 0xd7)
      number = integer(b);
    if (id == 0x86)
      opus = b.end - b.p == 6 && !memcmp(b.p, "A_OPUS", 6);
    if (id == 0x63a2 && b.end - b.p >= 19 && !memcmp(b.p, "OpusHead", 8))
      head = b.p;
  }
  if (!s->number && opus && number && head && (head[9] == 1 || head[9] == 2) &&
      head[18] == 0) {
    s->number = number;
    s->skip = head[10] + 256 * head[11];
    s->gain = (int16_t)(head[16] + 256 * head[17]);
  }
  return true;
}
static bool block(Stream *s, Bytes b) {
  uint64_t number;
  if (!vint(&b, false, &number) || b.end - b.p < 4)
    return false;
  if (!s->number || number != s->number)
    return true;
  // YouTube audio uses one Opus packet per block (no Matroska lacing).
  if (b.p[2] & 6 || b.end - b.p > INT_MAX)
    return false;
  b.p += 3;
  int size = (int)(b.end - b.p);
  int n = opus_packet_get_nb_samples(b.p, size, 48000);
  if (n <= 0)
    return false;
  if (s->count == s->capacity) {
    size_t cap = s->capacity ? s->capacity * 2 : 1024;
    if (cap > 4194304)
      return false;
    Packet *p = realloc(s->packets, cap * sizeof *p);
    if (!p)
      return false;
    s->packets = p;
    s->capacity = cap;
  }
  s->packets[s->count++] = (Packet){b.p, size, s->frames};
  s->frames += n;
  return true;
}
static bool index_webm(Stream *s, Bytes data, unsigned depth) {
  if (depth > 6)
    return false;
  while (data.p < data.end) {
    uint64_t id;
    Bytes b;
    if (!element(&data, &id, &b))
      return false;
    switch (id) {
    case 0x18538067:
    case 0x1654ae6b:
    case 0x1f43b675:
    case 0xa0:
      if (!index_webm(s, b, depth + 1))
        return false;
      break;
    case 0xae:
      if (!track(s, b))
        return false;
      break;
    case 0xa3:
    case 0xa1:
      if (!block(s, b))
        return false;
      break;
    case 0x75a2: {
      uint64_t ns = integer(b);
      if (ns < 120000000 && s->count &&
          (int64_t)(ns * 48 / 1000000) <
              s->frames - s->packets[s->count - 1].start)
        s->frames -= ns * 48 / 1000000;
      break;
    }
    }
  }
  return true;
}

static size_t preroll(Stream *s, int64_t target) {
  size_t lo = 0, hi = s->count;
  while (lo + 1 < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (s->packets[mid].start <= target - 3840)
      lo = mid;
    else
      hi = mid;
  }
  return lo;
}

// The device consumes the ring on its audio thread. miniaudio's ring data
// source pads an underrun with silence. Decoding and IPC stay in the worker.
static void render_pcm(ma_device *device, void *out, const void *in,
                       ma_uint32 frames) {
  (void)in;
  ma_data_source_read_pcm_frames(device->pUserData, out, frames, NULL);
}

static bool queue_pcm(ma_pcm_rb *ring, const int16_t *samples,
                      ma_uint32 frames) {
  while (frames) {
    ma_uint32 count = frames;
    void *dst;
    if (ma_pcm_rb_acquire_write(ring, &count, &dst) != MA_SUCCESS || !count)
      return false;
    memcpy(dst, samples, count * 2 * sizeof *samples);
    if (ma_pcm_rb_commit_write(ring, count) != MA_SUCCESS)
      return false;
    samples += count * 2;
    frames -= count;
  }
  return true;
}

static bool play(Stream *s, int fd, int volume) {
  OpusDecoder *decoder = opus_decoder_create(48000, 2, NULL);
  if (!decoder)
    return false;
  opus_decoder_ctl(decoder, OPUS_SET_GAIN(s->gain));
  // Room for 100 ms of queued audio plus a maximum 120 ms Opus packet.
  ma_pcm_rb ring;
  if (ma_pcm_rb_init(ma_format_s16, 2, 16384, NULL, NULL, &ring) !=
      MA_SUCCESS) {
    dprintf(fd, "ERROR Cannot allocate audio queue\n");
    opus_decoder_destroy(decoder);
    return false;
  }
  ma_device_config config = ma_device_config_init(ma_device_type_playback);
  config.playback.format = ma_format_s16;
  config.playback.channels = 2;
  config.sampleRate = 48000;
  config.periodSizeInFrames = 480;
  config.dataCallback = render_pcm;
  config.pUserData = &ring;
  ma_device dev;
  ma_result result = ma_device_init(NULL, &config, &dev);
  if (result != MA_SUCCESS) {
    dprintf(fd, "ERROR Audio device - %.160s\n", ma_result_description(result));
    ma_pcm_rb_uninit(&ring);
    opus_decoder_destroy(decoder);
    return false;
  }
  // The worker inherits the starting offset at fork. Seek before starting
  // the device so resume never plays the beginning of the track.
  int64_t target = s->skip + (int64_t)player.ms * 48;
  if (target >= s->frames)
    target = s->skip;
  int64_t written = target;
  size_t i = preroll(s, target);
  bool paused = false, ok = true;
  int last = -1;
  struct pollfd control = {fd, POLLIN, 0};
  ma_device_set_master_volume(&dev, volume / 100.0f);
  result = ma_device_start(&dev);
  while (result == MA_SUCCESS) {
    int64_t pos = written - ma_pcm_rb_available_read(&ring);
    char command[64];
    ssize_t len = recv(fd, command, sizeof command - 1, MSG_DONTWAIT);
    if (!len)
      break;
    if (len > 0) {
      command[len] = 0;
      long v = strtol(command + 1, NULL, 10);
      switch (command[0]) {
      case 'V':
        result = ma_device_set_master_volume(&dev, (float)v / 100.0f);
        break;
      case 'P':
        if (paused != (v != 0)) {
          paused = v != 0;
          result = paused ? ma_device_stop(&dev) : ma_device_start(&dev);
        }
        break;
      case 'S':
        target = s->skip + (int64_t)v * 48;
        if (target < s->skip)
          target = s->skip;
        if (target > s->frames)
          target = s->frames;
        // Reset both ring cursors only while the callback is stopped.
        if (!paused && (result = ma_device_stop(&dev)) != MA_SUCCESS)
          break;
        ma_pcm_rb_reset(&ring);
        opus_decoder_ctl(decoder, OPUS_RESET_STATE);
        i = preroll(s, target);
        written = target;
        if (!paused)
          result = ma_device_start(&dev);
        break;
      }
      last = -1;
      continue;
    }
    int ms = (int)((pos - s->skip) / 48);
    if (last < 0 || ms / 250 != last / 250) {
      dprintf(fd, "TIME %d %d %d\n", ms, (int)((s->frames - s->skip) / 48),
              paused);
      last = ms;
    }
    if (paused || written - pos >= 4800) {
      poll(&control, 1, paused ? 100 : 10);
      continue;
    }
    if (i >= s->count) {
      if (written == pos) {
        poll(NULL, 0, 50);
        break;
      }
      poll(&control, 1, 10);
      continue;
    }
    Packet *p = &s->packets[i++];
    int16_t samples[5760 * 2];
    int n = opus_decode(decoder, p->p, p->size, samples, 5760, 0);
    if (n < 0) {
      ok = false;
      break;
    }
    if (p->start + n > s->frames)
      n = (int)(s->frames - p->start);
    if (p->start + n <= target)
      continue;
    int offset = target > p->start ? (int)(target - p->start) : 0;
    if (!queue_pcm(&ring, samples + offset * 2, (ma_uint32)(n - offset))) {
      ok = false;
      break;
    }
    written = p->start + n;
  }
  ma_device_uninit(&dev);
  ma_pcm_rb_uninit(&ring);
  opus_decoder_destroy(decoder);
  if (result != MA_SUCCESS) {
    dprintf(fd, "ERROR Audio device - %.160s\n", ma_result_description(result));
    return false;
  }
  if (!ok)
    dprintf(fd, "ERROR Opus playback failed\n");
  return ok;
}

bool audio_run(int file, int fd, int volume, bool validate_only) {
  struct stat st;
  if (fstat(file, &st) || st.st_size <= 0 ||
      (uintmax_t)st.st_size > PTRDIFF_MAX)
    return false;
  size_t size = (size_t)st.st_size;
  unsigned char *data = mmap(NULL, size, PROT_READ, MAP_PRIVATE, file, 0);
  if (data == MAP_FAILED)
    return false;
  Stream s = {0};
  bool ok = index_webm(&s, (Bytes){data, data + size}, 0) && s.frames > s.skip;
  if (!ok)
    dprintf(fd, "ERROR Unsupported or incomplete Opus/WebM\n");
  else if (!validate_only)
    ok = play(&s, fd, volume);
  free(s.packets);
  munmap(data, size);
  return ok;
}
