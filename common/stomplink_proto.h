// StompLink serial protocol — shared between the Daisy Seed firmware, the
// ESP32-S3 bridge firmware, and the host-side unit tests.
// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.
//
// Wire format: newline-terminated ASCII lines, human-debuggable from any
// serial terminal. The same lines travel over three hops unchanged:
//
//   browser <--WebSocket--> ESP32-S3 <--USB CDC-ACM--> Daisy Seed
//
// Downstream (controller -> pedal):
//   p <od|tr|dl> <name> <0..1>   set parameter (normalized)
//   e <od|tr|dl> <0|1>           enable/disable an effect block
//   b <0|1>                      global bypass
//   t                            tap-tempo tick
//   ?                            request a full state line
//   v                            request version
//
// Upstream (pedal -> controller):
//   S <bypass> <enmask> <ownmask> <p0> ... <p7>
//                                full state; enmask bit i = effect i enabled,
//                                ownmask bit i = param i is web-owned
//   K <0-5> <0..1>               physical knob moved (raw position)
//   T <0-2> <0|1|2>              toggleswitch position (up/middle/down)
//   F <0-1> <0|1|2>              footswitch event (press/double/long)
//   V <proto> <fw>               version reply
//
// All functions are static inline; the header has no dependencies beyond
// <stdio.h>/<stdlib.h>/<string.h> and is compiled as C99 or C++.

#ifndef STOMPLINK_PROTO_H
#define STOMPLINK_PROTO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SL_PROTO_VERSION 1

// Longest legal line including '\n' and NUL. 'S' with 8 params is the widest:
// "S 1 7 255 0.000 ... 0.000\n" < 64 bytes with margin.
#define SL_MAX_LINE 96

typedef enum {
  SL_EFFECT_OD = 0,  // overdrive
  SL_EFFECT_TR,      // tremolo
  SL_EFFECT_DL,      // delay
  SL_EFFECT_COUNT,
} sl_effect_t;

typedef enum {
  SL_P_OD_DRIVE = 0,
  SL_P_OD_LEVEL,
  SL_P_TR_RATE,
  SL_P_TR_DEPTH,
  SL_P_TR_WAVE,  // 0..1, quantized by the firmware to a waveform index
  SL_P_DL_TIME,
  SL_P_DL_FEEDBACK,
  SL_P_DL_MIX,
  SL_PARAM_COUNT,
} sl_param_t;

typedef enum {
  SL_FS_PRESS = 0,
  SL_FS_DOUBLE,
  SL_FS_LONG,
} sl_fs_event_t;

typedef enum {
  SL_MSG_NONE = 0,
  // Downstream
  SL_MSG_SET_PARAM,    // p
  SL_MSG_SET_ENABLE,   // e
  SL_MSG_SET_BYPASS,   // b
  SL_MSG_TAP,          // t
  SL_MSG_GET_STATE,    // ?
  SL_MSG_GET_VERSION,  // v
  // Upstream
  SL_MSG_STATE,       // S
  SL_MSG_KNOB,        // K
  SL_MSG_TOGGLE,      // T
  SL_MSG_FOOTSWITCH,  // F
  SL_MSG_VERSION,     // V
} sl_msg_type_t;

// Full pedal state as carried by an 'S' line.
typedef struct {
  float params[SL_PARAM_COUNT];  // normalized 0..1
  uint8_t enable_mask;           // bit per sl_effect_t
  uint8_t owner_mask;            // bit per sl_param_t; 1 = web-owned
  uint8_t bypass;                // 1 = bypassed
} sl_state_t;

typedef struct {
  sl_msg_type_t type;
  union {
    struct { uint8_t param; float value; } set_param;   // param: sl_param_t
    struct { uint8_t effect; uint8_t on; } set_enable;  // effect: sl_effect_t
    struct { uint8_t on; } set_bypass;
    sl_state_t state;
    struct { uint8_t idx; float value; } knob;
    struct { uint8_t idx; uint8_t pos; } toggle;
    struct { uint8_t idx; uint8_t event; } footswitch;  // sl_fs_event_t
    struct { int proto; char fw[24]; } version;
  } u;
} sl_msg_t;

static inline float sl_clamp01(float x) {
  return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
}

// --- Token tables ---------------------------------------------------------

static inline const char *sl_effect_token(int effect) {
  switch (effect) {
    case SL_EFFECT_OD: return "od";
    case SL_EFFECT_TR: return "tr";
    case SL_EFFECT_DL: return "dl";
    default: return NULL;
  }
}

static inline int sl_effect_from_token(const char *tok) {
  if (strcmp(tok, "od") == 0) return SL_EFFECT_OD;
  if (strcmp(tok, "tr") == 0) return SL_EFFECT_TR;
  if (strcmp(tok, "dl") == 0) return SL_EFFECT_DL;
  return -1;
}

static inline const char *sl_param_name(int param) {
  switch (param) {
    case SL_P_OD_DRIVE: return "drive";
    case SL_P_OD_LEVEL: return "level";
    case SL_P_TR_RATE: return "rate";
    case SL_P_TR_DEPTH: return "depth";
    case SL_P_TR_WAVE: return "wave";
    case SL_P_DL_TIME: return "time";
    case SL_P_DL_FEEDBACK: return "fb";
    case SL_P_DL_MIX: return "mix";
    default: return NULL;
  }
}

static inline int sl_param_effect(int param) {
  switch (param) {
    case SL_P_OD_DRIVE:
    case SL_P_OD_LEVEL: return SL_EFFECT_OD;
    case SL_P_TR_RATE:
    case SL_P_TR_DEPTH:
    case SL_P_TR_WAVE: return SL_EFFECT_TR;
    default: return SL_EFFECT_DL;
  }
}

static inline int sl_param_from_tokens(const char *effect, const char *name) {
  int fx = sl_effect_from_token(effect);
  if (fx < 0) return -1;
  for (int p = 0; p < SL_PARAM_COUNT; ++p) {
    if (sl_param_effect(p) == fx && strcmp(sl_param_name(p), name) == 0) {
      return p;
    }
  }
  return -1;
}

// --- Encoders -------------------------------------------------------------
// Each writes a complete '\n'-terminated line into buf and returns its length,
// or -1 if cap is too small. cap should be >= SL_MAX_LINE.
//
// Values are rendered with integer math ("0.000".."1.000") instead of
// printf %f: newlib-nano (the default libc on the Daisy) ships without float
// printf support and silently prints nothing for %f.

static inline const char *sl__fmt_f01(char out[8], float v) {
  int mv = (int)(sl_clamp01(v) * 1000.0f + 0.5f);
  // Re-clamp in integer space: the compiler can't bound a float->int cast, and
  // gcc's -Wformat-truncation otherwise flags a possible overflow of out[8].
  if (mv < 0) mv = 0;
  if (mv > 1000) mv = 1000;
  snprintf(out, 8, "%d.%03d", mv / 1000, mv % 1000);
  return out;
}

static inline int sl_fmt_set_param(char *buf, size_t cap, int param, float v) {
  const char *fx = sl_effect_token(sl_param_effect(param));
  const char *name = sl_param_name(param);
  if (!fx || !name) return -1;
  char vs[8];
  int n = snprintf(buf, cap, "p %s %s %s\n", fx, name, sl__fmt_f01(vs, v));
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

static inline int sl_fmt_set_enable(char *buf, size_t cap, int effect, int on) {
  const char *fx = sl_effect_token(effect);
  if (!fx) return -1;
  int n = snprintf(buf, cap, "e %s %d\n", fx, on ? 1 : 0);
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

static inline int sl_fmt_set_bypass(char *buf, size_t cap, int on) {
  int n = snprintf(buf, cap, "b %d\n", on ? 1 : 0);
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

static inline int sl_fmt_tap(char *buf, size_t cap) {
  int n = snprintf(buf, cap, "t\n");
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

static inline int sl_fmt_get_state(char *buf, size_t cap) {
  int n = snprintf(buf, cap, "?\n");
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

static inline int sl_fmt_get_version(char *buf, size_t cap) {
  int n = snprintf(buf, cap, "v\n");
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

static inline int sl_fmt_state(char *buf, size_t cap, const sl_state_t *s) {
  int n = snprintf(buf, cap, "S %d %u %u", s->bypass ? 1 : 0,
                   (unsigned)s->enable_mask, (unsigned)s->owner_mask);
  if (n < 0 || (size_t)n >= cap) return -1;
  for (int p = 0; p < SL_PARAM_COUNT; ++p) {
    char vs[8];
    int m = snprintf(buf + n, cap - (size_t)n, " %s",
                     sl__fmt_f01(vs, s->params[p]));
    if (m < 0 || (size_t)(n + m) >= cap) return -1;
    n += m;
  }
  int m = snprintf(buf + n, cap - (size_t)n, "\n");
  if (m < 0 || (size_t)(n + m) >= cap) return -1;
  return n + m;
}

static inline int sl_fmt_knob(char *buf, size_t cap, int idx, float v) {
  char vs[8];
  int n = snprintf(buf, cap, "K %d %s\n", idx, sl__fmt_f01(vs, v));
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

static inline int sl_fmt_toggle(char *buf, size_t cap, int idx, int pos) {
  int n = snprintf(buf, cap, "T %d %d\n", idx, pos);
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

static inline int sl_fmt_footswitch(char *buf, size_t cap, int idx, int ev) {
  int n = snprintf(buf, cap, "F %d %d\n", idx, ev);
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

static inline int sl_fmt_version(char *buf, size_t cap, const char *fw) {
  int n = snprintf(buf, cap, "V %d %s\n", SL_PROTO_VERSION, fw);
  return (n > 0 && (size_t)n < cap) ? n : -1;
}

// --- Parser ---------------------------------------------------------------

// Splits line (NUL-terminated, no '\n' required) into whitespace-separated
// tokens in place. Returns token count. line is modified.
static inline int sl__tokenize(char *line, char *tok[], int max_tok) {
  int n = 0;
  char *p = line;
  while (*p && n < max_tok) {
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p || *p == '\n' || *p == '\r') break;
    tok[n++] = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') ++p;
    if (*p) *p++ = '\0';
  }
  return n;
}

// Strict small-int parse; returns -1 on any non-digit garbage.
static inline int sl__parse_u8(const char *s, int max) {
  char *end = NULL;
  long v = strtol(s, &end, 10);
  if (end == s || *end != '\0' || v < 0 || v > max) return -1;
  return (int)v;
}

static inline int sl__parse_f01(const char *s, float *out) {
  char *end = NULL;
  float v = strtof(s, &end);
  if (end == s || *end != '\0') return -1;
  *out = sl_clamp01(v);
  return 0;
}

// Parses one line (with or without trailing newline) into *msg.
// Returns 1 on success, 0 on malformed/unknown input (msg->type = SL_MSG_NONE).
static inline int sl_parse_line(const char *line, sl_msg_t *msg) {
  char work[SL_MAX_LINE];
  // Widest line is 'S' (4 + SL_PARAM_COUNT tokens); one extra slot so a
  // trailing-garbage token bumps ntok past the expected count and is rejected.
  char *tok[5 + SL_PARAM_COUNT];
  memset(msg, 0, sizeof(*msg));
  msg->type = SL_MSG_NONE;

  size_t len = strlen(line);
  if (len == 0 || len >= sizeof(work)) return 0;
  memcpy(work, line, len + 1);

  int ntok = sl__tokenize(work, tok, (int)(sizeof(tok) / sizeof(tok[0])));
  if (ntok == 0 || strlen(tok[0]) != 1) return 0;

  switch (tok[0][0]) {
    case 'p': {
      if (ntok != 4) return 0;
      int param = sl_param_from_tokens(tok[1], tok[2]);
      float v;
      if (param < 0 || sl__parse_f01(tok[3], &v) != 0) return 0;
      msg->type = SL_MSG_SET_PARAM;
      msg->u.set_param.param = (uint8_t)param;
      msg->u.set_param.value = v;
      return 1;
    }
    case 'e': {
      if (ntok != 3) return 0;
      int fx = sl_effect_from_token(tok[1]);
      int on = sl__parse_u8(tok[2], 1);
      if (fx < 0 || on < 0) return 0;
      msg->type = SL_MSG_SET_ENABLE;
      msg->u.set_enable.effect = (uint8_t)fx;
      msg->u.set_enable.on = (uint8_t)on;
      return 1;
    }
    case 'b': {
      if (ntok != 2) return 0;
      int on = sl__parse_u8(tok[1], 1);
      if (on < 0) return 0;
      msg->type = SL_MSG_SET_BYPASS;
      msg->u.set_bypass.on = (uint8_t)on;
      return 1;
    }
    case 't':
      if (ntok != 1) return 0;
      msg->type = SL_MSG_TAP;
      return 1;
    case '?':
      if (ntok != 1) return 0;
      msg->type = SL_MSG_GET_STATE;
      return 1;
    case 'v':
      if (ntok != 1) return 0;
      msg->type = SL_MSG_GET_VERSION;
      return 1;
    case 'S': {
      if (ntok != 4 + SL_PARAM_COUNT) return 0;
      int bypass = sl__parse_u8(tok[1], 1);
      int enmask = sl__parse_u8(tok[2], (1 << SL_EFFECT_COUNT) - 1);
      int ownmask = sl__parse_u8(tok[3], (1 << SL_PARAM_COUNT) - 1);
      if (bypass < 0 || enmask < 0 || ownmask < 0) return 0;
      msg->u.state.bypass = (uint8_t)bypass;
      msg->u.state.enable_mask = (uint8_t)enmask;
      msg->u.state.owner_mask = (uint8_t)ownmask;
      for (int p = 0; p < SL_PARAM_COUNT; ++p) {
        if (sl__parse_f01(tok[4 + p], &msg->u.state.params[p]) != 0) return 0;
      }
      msg->type = SL_MSG_STATE;
      return 1;
    }
    case 'K': {
      if (ntok != 3) return 0;
      int idx = sl__parse_u8(tok[1], 5);
      float v;
      if (idx < 0 || sl__parse_f01(tok[2], &v) != 0) return 0;
      msg->type = SL_MSG_KNOB;
      msg->u.knob.idx = (uint8_t)idx;
      msg->u.knob.value = v;
      return 1;
    }
    case 'T': {
      if (ntok != 3) return 0;
      int idx = sl__parse_u8(tok[1], 2);
      int pos = sl__parse_u8(tok[2], 2);
      if (idx < 0 || pos < 0) return 0;
      msg->type = SL_MSG_TOGGLE;
      msg->u.toggle.idx = (uint8_t)idx;
      msg->u.toggle.pos = (uint8_t)pos;
      return 1;
    }
    case 'F': {
      if (ntok != 3) return 0;
      int idx = sl__parse_u8(tok[1], 1);
      int ev = sl__parse_u8(tok[2], 2);
      if (idx < 0 || ev < 0) return 0;
      msg->type = SL_MSG_FOOTSWITCH;
      msg->u.footswitch.idx = (uint8_t)idx;
      msg->u.footswitch.event = (uint8_t)ev;
      return 1;
    }
    case 'V': {
      if (ntok != 3) return 0;
      int proto = sl__parse_u8(tok[1], 255);
      if (proto < 0) return 0;
      msg->type = SL_MSG_VERSION;
      msg->u.version.proto = proto;
      strncpy(msg->u.version.fw, tok[2], sizeof(msg->u.version.fw) - 1);
      return 1;
    }
    default:
      return 0;
  }
}

// --- Line assembler -------------------------------------------------------
// Accumulates bytes from an arbitrary transport (USB chunks, WS frames)
// into complete lines. Overlong lines are discarded up to the next newline.

typedef struct {
  char buf[SL_MAX_LINE];
  size_t len;
  uint8_t overflow;
} sl_line_asm_t;

static inline void sl_line_asm_init(sl_line_asm_t *a) {
  a->len = 0;
  a->overflow = 0;
}

// Feeds one byte. Returns 1 and copies a NUL-terminated line (newline
// stripped) into out[SL_MAX_LINE] when a complete non-empty line is ready.
static inline int sl_line_feed(sl_line_asm_t *a, char c, char *out) {
  if (c == '\n' || c == '\r') {
    int ready = 0;
    if (!a->overflow && a->len > 0) {
      memcpy(out, a->buf, a->len);
      out[a->len] = '\0';
      ready = 1;
    }
    a->len = 0;
    a->overflow = 0;
    return ready;
  }
  if (a->overflow) return 0;
  if (a->len >= sizeof(a->buf) - 1) {
    a->overflow = 1;  // discard until next newline
    return 0;
  }
  a->buf[a->len++] = c;
  return 0;
}

#ifdef __cplusplus
}  // extern "C"
#endif

#endif  // STOMPLINK_PROTO_H
