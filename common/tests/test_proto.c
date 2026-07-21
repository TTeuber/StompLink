// Host-side unit tests for stomplink_proto.h — build and run with `make test`.
// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../stomplink_proto.h"

#include <math.h>
#include <stdio.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    ++checks;                                                           \
    if (!(cond)) {                                                      \
      ++failures;                                                       \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                   \
  } while (0)

#define CHECK_NEAR(a, b) CHECK(fabsf((a) - (b)) < 5e-4f)

static void test_downstream_round_trip(void) {
  char buf[SL_MAX_LINE];
  sl_msg_t m;

  for (int p = 0; p < SL_PARAM_COUNT; ++p) {
    float v = (float)p / (SL_PARAM_COUNT - 1);
    CHECK(sl_fmt_set_param(buf, sizeof(buf), p, v) > 0);
    CHECK(sl_parse_line(buf, &m) == 1);
    CHECK(m.type == SL_MSG_SET_PARAM);
    CHECK(m.u.set_param.param == p);
    CHECK_NEAR(m.u.set_param.value, v);
  }

  for (int fx = 0; fx < SL_EFFECT_COUNT; ++fx) {
    CHECK(sl_fmt_set_enable(buf, sizeof(buf), fx, fx & 1) > 0);
    CHECK(sl_parse_line(buf, &m) == 1);
    CHECK(m.type == SL_MSG_SET_ENABLE);
    CHECK(m.u.set_enable.effect == fx);
    CHECK(m.u.set_enable.on == (fx & 1));
  }

  CHECK(sl_fmt_set_bypass(buf, sizeof(buf), 1) > 0);
  CHECK(sl_parse_line(buf, &m) == 1 && m.type == SL_MSG_SET_BYPASS);
  CHECK(m.u.set_bypass.on == 1);

  CHECK(sl_fmt_tap(buf, sizeof(buf)) > 0);
  CHECK(sl_parse_line(buf, &m) == 1 && m.type == SL_MSG_TAP);

  CHECK(sl_fmt_get_state(buf, sizeof(buf)) > 0);
  CHECK(sl_parse_line(buf, &m) == 1 && m.type == SL_MSG_GET_STATE);

  CHECK(sl_fmt_get_version(buf, sizeof(buf)) > 0);
  CHECK(sl_parse_line(buf, &m) == 1 && m.type == SL_MSG_GET_VERSION);
}

static void test_upstream_round_trip(void) {
  char buf[SL_MAX_LINE];
  sl_msg_t m;

  sl_state_t s;
  memset(&s, 0, sizeof(s));
  s.bypass = 1;
  s.enable_mask = 0x5;   // od + dl
  s.owner_mask = 0xA3;
  for (int p = 0; p < SL_PARAM_COUNT; ++p) {
    s.params[p] = 1.0f - (float)p / SL_PARAM_COUNT;
  }
  int n = sl_fmt_state(buf, sizeof(buf), &s);
  CHECK(n > 0 && buf[n - 1] == '\n');
  CHECK(sl_parse_line(buf, &m) == 1);
  CHECK(m.type == SL_MSG_STATE);
  CHECK(m.u.state.bypass == 1);
  CHECK(m.u.state.enable_mask == 0x5);
  CHECK(m.u.state.owner_mask == 0xA3);
  for (int p = 0; p < SL_PARAM_COUNT; ++p) {
    CHECK_NEAR(m.u.state.params[p], s.params[p]);
  }

  CHECK(sl_fmt_knob(buf, sizeof(buf), 5, 0.25f) > 0);
  CHECK(sl_parse_line(buf, &m) == 1 && m.type == SL_MSG_KNOB);
  CHECK(m.u.knob.idx == 5);
  CHECK_NEAR(m.u.knob.value, 0.25f);

  CHECK(sl_fmt_toggle(buf, sizeof(buf), 2, 1) > 0);
  CHECK(sl_parse_line(buf, &m) == 1 && m.type == SL_MSG_TOGGLE);
  CHECK(m.u.toggle.idx == 2 && m.u.toggle.pos == 1);

  CHECK(sl_fmt_footswitch(buf, sizeof(buf), 0, SL_FS_LONG) > 0);
  CHECK(sl_parse_line(buf, &m) == 1 && m.type == SL_MSG_FOOTSWITCH);
  CHECK(m.u.footswitch.idx == 0 && m.u.footswitch.event == SL_FS_LONG);

  CHECK(sl_fmt_version(buf, sizeof(buf), "daisy-1.0.0") > 0);
  CHECK(sl_parse_line(buf, &m) == 1 && m.type == SL_MSG_VERSION);
  CHECK(m.u.version.proto == SL_PROTO_VERSION);
  CHECK(strcmp(m.u.version.fw, "daisy-1.0.0") == 0);
}

static void test_clamping(void) {
  char buf[SL_MAX_LINE];
  sl_msg_t m;

  CHECK(sl_fmt_set_param(buf, sizeof(buf), SL_P_OD_DRIVE, 7.5f) > 0);
  CHECK(sl_parse_line(buf, &m) == 1);
  CHECK_NEAR(m.u.set_param.value, 1.0f);

  // Out-of-range values arriving on the wire are clamped, not rejected
  CHECK(sl_parse_line("p od drive -3.0", &m) == 1);
  CHECK_NEAR(m.u.set_param.value, 0.0f);
  CHECK(sl_parse_line("K 0 42.0", &m) == 1);
  CHECK_NEAR(m.u.knob.value, 1.0f);
}

static void test_malformed_rejected(void) {
  sl_msg_t m;
  const char *bad[] = {
      "",                        // empty
      "x",                       // unknown command
      "pp od drive 0.5",         // long command token
      "p od drive",              // missing value
      "p od bogus 0.5",          // unknown param
      "p zz drive 0.5",          // unknown effect
      "p od rate 0.5",           // param belongs to another effect
      "p od drive abc",          // non-numeric value
      "e od 2",                  // enable out of range
      "e od 1x",                 // trailing garbage on int
      "b 3",                     // bypass out of range
      "t 1",                     // tap takes no args
      "K 6 0.5",                 // knob index out of range
      "T 3 0",                   // toggle index out of range
      "T 0 3",                   // toggle position out of range
      "F 2 0",                   // footswitch index out of range
      "F 0 5",                   // footswitch event out of range
      "S 1 7",                   // truncated state line
      "S 2 7 0 0 0 0 0 0 0 0 0", // bypass out of range
  };
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    CHECK(sl_parse_line(bad[i], &m) == 0);
    CHECK(m.type == SL_MSG_NONE);
  }
}

static void test_whitespace_tolerance(void) {
  sl_msg_t m;
  CHECK(sl_parse_line("  p   od  drive   0.500  ", &m) == 1);
  CHECK(m.type == SL_MSG_SET_PARAM && m.u.set_param.param == SL_P_OD_DRIVE);
  CHECK(sl_parse_line("b 1\r", &m) == 1 && m.type == SL_MSG_SET_BYPASS);
}

static void test_line_assembler(void) {
  sl_line_asm_t a;
  char line[SL_MAX_LINE];
  sl_line_asm_init(&a);

  // Two lines split across arbitrary chunk boundaries, CRLF and LF endings
  const char *stream = "b 1\r\nK 3 0.";
  int got = 0;
  for (const char *p = stream; *p; ++p) {
    if (sl_line_feed(&a, *p, line)) {
      ++got;
      CHECK(strcmp(line, "b 1") == 0);
    }
  }
  CHECK(got == 1);
  const char *rest = "125\n";
  for (const char *p = rest; *p; ++p) {
    if (sl_line_feed(&a, *p, line)) {
      ++got;
      CHECK(strcmp(line, "K 3 0.125") == 0);
    }
  }
  CHECK(got == 2);

  // Blank lines produce nothing
  CHECK(sl_line_feed(&a, '\n', line) == 0);
  CHECK(sl_line_feed(&a, '\r', line) == 0);

  // Overlong line is discarded; the next line still parses
  for (int i = 0; i < SL_MAX_LINE + 32; ++i) {
    CHECK(sl_line_feed(&a, 'x', line) == 0);
  }
  CHECK(sl_line_feed(&a, '\n', line) == 0);
  const char *after = "t\n";
  got = 0;
  for (const char *p = after; *p; ++p) {
    if (sl_line_feed(&a, *p, line)) {
      ++got;
      CHECK(strcmp(line, "t") == 0);
    }
  }
  CHECK(got == 1);
}

static void test_state_line_fits(void) {
  // The widest possible state line must fit in SL_MAX_LINE
  char buf[SL_MAX_LINE];
  sl_state_t s;
  s.bypass = 1;
  s.enable_mask = (1 << SL_EFFECT_COUNT) - 1;
  s.owner_mask = (1 << SL_PARAM_COUNT) - 1;
  for (int p = 0; p < SL_PARAM_COUNT; ++p) s.params[p] = 1.0f;
  int n = sl_fmt_state(buf, sizeof(buf), &s);
  CHECK(n > 0 && n < SL_MAX_LINE);
}

int main(void) {
  test_downstream_round_trip();
  test_upstream_round_trip();
  test_clamping();
  test_malformed_rejected();
  test_whitespace_tolerance();
  test_line_assembler();
  test_state_line_fits();

  if (failures == 0) {
    printf("OK: %d checks passed\n", checks);
    return 0;
  }
  fprintf(stderr, "%d/%d checks FAILED\n", failures, checks);
  return 1;
}
