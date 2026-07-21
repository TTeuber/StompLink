// StompLink ESP32-S3 bridge — entry point.
// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// USB-host side of the StompLink pedal: talks CDC-ACM to the Daisy Seed,
// mirrors pedal state on an SSD1306 OLED, and serves a WebSocket web UI
// over WiFi (SoftAP + optional home-network STA).

#include "esp_log.h"
#include "nvs_flash.h"

#include "oled_ui.h"
#include "pedal_state.h"
#include "usb_bridge.h"
#include "web_ui.h"

static const char *TAG = "stomplink";

void app_main(void) {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    ESP_ERROR_CHECK(nvs_flash_init());
  }

  pedal_state_init();
  oled_ui_start();    // show something immediately, even with no USB/WiFi
  usb_bridge_start();
  web_ui_start();

  ESP_LOGI(TAG, "StompLink bridge up");
}
