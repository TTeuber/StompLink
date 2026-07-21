// Central pedal/bridge state hub: single mutex-guarded struct written by the
// USB bridge and WiFi manager, read by the OLED task and the WS broadcaster.
// Consumers are woken through an event group with per-consumer dirty bits.
// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "stomplink_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PEDAL_EVT_DIRTY_OLED BIT0
#define PEDAL_EVT_DIRTY_WS BIT1

#define PEDAL_NUM_KNOBS 6
#define PEDAL_NUM_TOGGLES 3

typedef struct {
  sl_state_t state;                     // params + masks + bypass (from 'S')
  float knobs[PEDAL_NUM_KNOBS];         // raw physical knob positions
  uint8_t toggles[PEDAL_NUM_TOGGLES];   // 0=up 1=middle 2=down
  char daisy_fw[24];                    // from 'V'
  bool daisy_connected;
  bool sta_connected;
  char sta_ip[16];                      // dotted quad when sta_connected
  char ap_ssid[32];
  uint32_t fs_event_count;              // bumps on every footswitch event
  uint8_t last_fs_idx;
  uint8_t last_fs_event;                // sl_fs_event_t
} pedal_snapshot_t;

void pedal_state_init(void);

// Thread-safe copy of the whole state.
void pedal_state_snapshot(pedal_snapshot_t *out);

// Parses one upstream protocol line from the Daisy (S/K/T/F/V) and merges it.
// Unknown/malformed lines are counted and dropped. Safe from any task.
void pedal_state_apply_daisy_line(const char *line);

void pedal_state_set_daisy_connected(bool connected);
void pedal_state_set_sta(bool connected, const char *ip);
void pedal_state_set_ap_ssid(const char *ssid);

// Event group carrying PEDAL_EVT_DIRTY_* bits (set on every mutation).
EventGroupHandle_t pedal_state_events(void);

#ifdef __cplusplus
}
#endif
