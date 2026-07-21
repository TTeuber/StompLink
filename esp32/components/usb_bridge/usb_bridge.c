// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two tasks, both pinned to core 1 (away from WiFi on core 0):
//  - usb_events: pumps usb_host_lib_handle_events() forever.
//  - usb_bridge: open -> query state/version -> block until disconnect ->
//    close is done in the event callback -> retry. This is the canonical
//    hot-plug pattern from the esp-usb cdc_acm_host examples, so a Daisy
//    reboot (or cable yank) recovers automatically.

#include "usb_bridge.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "pedal_state.h"
#include "stomplink_proto.h"
#include "usb/cdc_acm_host.h"
#include "usb/usb_host.h"

static const char *TAG = "usb_bridge";

#define DAISY_VID 0x0483  // STMicroelectronics
#define DAISY_PID 0x5740  // CDC in FS mode (libDaisy default)

static cdc_acm_dev_hdl_t s_cdc_dev;
static SemaphoreHandle_t s_disconnect_sem;
static SemaphoreHandle_t s_tx_mutex;
static volatile bool s_connected;

// RX bytes arrive in arbitrary chunks in the cdc-acm driver task context;
// reassemble protocol lines here and hand them to the state hub.
static sl_line_asm_t s_line_asm;

static bool handle_rx(const uint8_t *data, size_t data_len, void *arg) {
  char line[SL_MAX_LINE];
  for (size_t i = 0; i < data_len; ++i) {
    if (sl_line_feed(&s_line_asm, (char)data[i], line)) {
      pedal_state_apply_daisy_line(line);
    }
  }
  return true;  // data handled; do not buffer
}

static void handle_event(const cdc_acm_host_dev_event_data_t *event,
                         void *user_ctx) {
  switch (event->type) {
    case CDC_ACM_HOST_ERROR:
      ESP_LOGW(TAG, "CDC-ACM error %d", event->data.error);
      break;
    case CDC_ACM_HOST_DEVICE_DISCONNECTED:
      ESP_LOGI(TAG, "Daisy disconnected");
      s_connected = false;
      pedal_state_set_daisy_connected(false);
      // Documented as safe from this callback context
      cdc_acm_host_close(event->data.cdc_hdl);
      xSemaphoreGive(s_disconnect_sem);
      break;
    default:
      break;
  }
}

static void usb_events_task(void *arg) {
  while (true) {
    uint32_t event_flags;
    usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
    if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
      usb_host_device_free_all();
    }
  }
}

esp_err_t usb_bridge_send(const char *data, size_t len) {
  if (!s_connected || s_cdc_dev == NULL) {
    return ESP_ERR_INVALID_STATE;
  }
  xSemaphoreTake(s_tx_mutex, portMAX_DELAY);
  esp_err_t err = cdc_acm_host_data_tx_blocking(
      s_cdc_dev, (const uint8_t *)data, len, pdMS_TO_TICKS(500));
  xSemaphoreGive(s_tx_mutex);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "tx failed: %s", esp_err_to_name(err));
  }
  return err;
}

static void usb_bridge_task(void *arg) {
  const cdc_acm_host_device_config_t dev_config = {
      .connection_timeout_ms = 1000,
      .out_buffer_size = 256,
      .in_buffer_size = 512,
      .event_cb = handle_event,
      .data_cb = handle_rx,
      .user_arg = NULL,
  };

  while (true) {
    cdc_acm_dev_hdl_t dev = NULL;
    sl_line_asm_init(&s_line_asm);
    esp_err_t err =
        cdc_acm_host_open(DAISY_VID, DAISY_PID, 0, &dev_config, &dev);
    if (err != ESP_OK) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;  // not plugged in yet; keep polling
    }

    ESP_LOGI(TAG, "Daisy connected");
    s_cdc_dev = dev;
    s_connected = true;
    // DTR high, like a serial monitor would; harmless for libDaisy CDC
    cdc_acm_host_set_control_line_state(dev, true, false);
    pedal_state_set_daisy_connected(true);

    // Prime the state hub
    usb_bridge_send("v\n", 2);
    usb_bridge_send("?\n", 2);

    xSemaphoreTake(s_disconnect_sem, portMAX_DELAY);
    s_cdc_dev = NULL;
  }
}

void usb_bridge_start(void) {
  s_disconnect_sem = xSemaphoreCreateBinary();
  s_tx_mutex = xSemaphoreCreateMutex();

  const usb_host_config_t host_config = {
      .skip_phy_setup = false,
      .intr_flags = ESP_INTR_FLAG_LEVEL1,
  };
  ESP_ERROR_CHECK(usb_host_install(&host_config));
  xTaskCreatePinnedToCore(usb_events_task, "usb_events", 4096, NULL, 10, NULL,
                          1);

  ESP_ERROR_CHECK(cdc_acm_host_install(NULL));
  xTaskCreatePinnedToCore(usb_bridge_task, "usb_bridge", 4096, NULL, 6, NULL,
                          1);
}
