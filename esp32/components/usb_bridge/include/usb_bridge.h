// USB host bridge: owns the USB host library task and the CDC-ACM link to
// the Daisy Seed (VID 0x0483 / PID 0x5740), with hot-plug reconnect.
// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

void usb_bridge_start(void);

// Sends one newline-terminated protocol line to the Daisy. Returns
// ESP_ERR_INVALID_STATE when the pedal is not connected. Thread-safe.
esp_err_t usb_bridge_send(const char *data, size_t len);

#ifdef __cplusplus
}
#endif
