// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pedal_state.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/semphr.h"

static const char *TAG = "pedal_state";

static pedal_snapshot_t s_state;
static SemaphoreHandle_t s_mutex;
static EventGroupHandle_t s_events;
static uint32_t s_bad_lines;

static void mark_dirty(void) {
  xEventGroupSetBits(s_events, PEDAL_EVT_DIRTY_OLED | PEDAL_EVT_DIRTY_WS);
}

void pedal_state_init(void) {
  s_mutex = xSemaphoreCreateMutex();
  s_events = xEventGroupCreate();
  memset(&s_state, 0, sizeof(s_state));
  strncpy(s_state.daisy_fw, "?", sizeof(s_state.daisy_fw) - 1);
}

void pedal_state_snapshot(pedal_snapshot_t *out) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  *out = s_state;
  xSemaphoreGive(s_mutex);
}

void pedal_state_apply_daisy_line(const char *line) {
  sl_msg_t msg;
  if (!sl_parse_line(line, &msg)) {
    if (++s_bad_lines % 100 == 1) {
      ESP_LOGW(TAG, "dropped malformed line (%lu total): '%s'",
               (unsigned long)s_bad_lines, line);
    }
    return;
  }

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  switch (msg.type) {
    case SL_MSG_STATE:
      s_state.state = msg.u.state;
      break;
    case SL_MSG_KNOB:
      if (msg.u.knob.idx < PEDAL_NUM_KNOBS) {
        s_state.knobs[msg.u.knob.idx] = msg.u.knob.value;
      }
      break;
    case SL_MSG_TOGGLE:
      if (msg.u.toggle.idx < PEDAL_NUM_TOGGLES) {
        s_state.toggles[msg.u.toggle.idx] = msg.u.toggle.pos;
      }
      break;
    case SL_MSG_FOOTSWITCH:
      s_state.fs_event_count++;
      s_state.last_fs_idx = msg.u.footswitch.idx;
      s_state.last_fs_event = msg.u.footswitch.event;
      break;
    case SL_MSG_VERSION:
      strncpy(s_state.daisy_fw, msg.u.version.fw,
              sizeof(s_state.daisy_fw) - 1);
      break;
    default:
      break;  // downstream message echoed back? ignore
  }
  xSemaphoreGive(s_mutex);
  mark_dirty();
}

void pedal_state_set_daisy_connected(bool connected) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_state.daisy_connected = connected;
  xSemaphoreGive(s_mutex);
  mark_dirty();
}

void pedal_state_set_sta(bool connected, const char *ip) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_state.sta_connected = connected;
  memset(s_state.sta_ip, 0, sizeof(s_state.sta_ip));
  if (connected && ip != NULL) {
    strncpy(s_state.sta_ip, ip, sizeof(s_state.sta_ip) - 1);
  }
  xSemaphoreGive(s_mutex);
  mark_dirty();
}

void pedal_state_set_ap_ssid(const char *ssid) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  strncpy(s_state.ap_ssid, ssid, sizeof(s_state.ap_ssid) - 1);
  xSemaphoreGive(s_mutex);
  mark_dirty();
}

EventGroupHandle_t pedal_state_events(void) { return s_events; }
