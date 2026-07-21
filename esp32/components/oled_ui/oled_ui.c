// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Hand-rolled 1bpp UI: a 1 KB framebuffer in the SSD1306's page layout,
// text from the public-domain font8x8, flushed with a single
// esp_lcd_panel_draw_bitmap() per frame. Deliberately no LVGL — four lines
// of status and six bar graphs don't justify the dependency.
//
// Screen layout (128x64):
//   y  0..7   "StompLink"            USB link status (right)
//   y 10..17  WiFi status (STA IP or SoftAP name), footswitch flash (right)
//   y 20..27  effect chain summary or bypass banner
//   y 34..63  six knob bars in a 2x3 grid (label + bar per knob)

#include "oled_ui.h"

#include <stdio.h>
#include <string.h>

#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "font8x8_basic.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pedal_state.h"

static const char *TAG = "oled_ui";

#define OLED_W 128
#define OLED_H 64
#define OLED_SCL 40
#define OLED_SDA 41
#define OLED_ADDR 0x3C

static esp_lcd_panel_handle_t s_panel;
static uint8_t s_fb[OLED_W * OLED_H / 8];  // SSD1306 page layout

// --- Framebuffer primitives -------------------------------------------------

static inline void fb_px(int x, int y, bool on) {
  if (x < 0 || x >= OLED_W || y < 0 || y >= OLED_H) return;
  uint8_t *byte = &s_fb[x + (y / 8) * OLED_W];
  if (on) {
    *byte |= (uint8_t)(1u << (y % 8));
  } else {
    *byte &= (uint8_t)~(1u << (y % 8));
  }
}

static void fb_rect(int x, int y, int w, int h, bool on) {
  for (int yy = y; yy < y + h; ++yy) {
    for (int xx = x; xx < x + w; ++xx) {
      fb_px(xx, yy, on);
    }
  }
}

static void fb_char(int x, int y, char c) {
  if ((unsigned char)c >= 128) c = '?';
  const char *glyph = font8x8_basic[(int)c];
  for (int row = 0; row < 8; ++row) {
    for (int col = 0; col < 8; ++col) {
      if ((glyph[row] >> col) & 1) {
        fb_px(x + col, y + row, true);
      }
    }
  }
}

static void fb_text(int x, int y, const char *s) {
  for (; *s; ++s, x += 8) {
    fb_char(x, y, *s);
  }
}

// Horizontal progress bar with a 1px outline.
static void fb_bar(int x, int y, int w, int h, float value) {
  fb_rect(x, y, w, 1, true);
  fb_rect(x, y + h - 1, w, 1, true);
  fb_rect(x, y, 1, h, true);
  fb_rect(x + w - 1, y, 1, h, true);
  int fill = (int)(value * (float)(w - 2) + 0.5f);
  fb_rect(x + 1, y + 1, fill, h - 2, true);
}

// --- Rendering --------------------------------------------------------------

static const char *kKnobLabels[PEDAL_NUM_KNOBS] = {"DR", "LV", "RT",
                                                   "DP", "TM", "MX"};

static const char *WaveName(float wave_param) {
  if (wave_param < 0.3333f) return "sin";
  if (wave_param < 0.6667f) return "sqr";
  return "rmp";
}

static void render(const pedal_snapshot_t *snap, bool fs_flash) {
  char line[40];  // wide enough for "AP:" + a 32-char SSID; drawing clips
  memset(s_fb, 0, sizeof(s_fb));

  fb_text(0, 0, "StompLink");
  fb_text(96, 0, snap->daisy_connected ? "USB" : "---");

  if (snap->sta_connected) {
    snprintf(line, sizeof(line), "%s", snap->sta_ip);
  } else {
    snprintf(line, sizeof(line), "AP:%s", snap->ap_ssid[0] ? snap->ap_ssid : "off");
  }
  fb_text(0, 10, line);
  if (fs_flash) {
    snprintf(line, sizeof(line), "FS%d", snap->last_fs_idx + 1);
    fb_text(104, 10, line);
  }

  if (snap->state.bypass) {
    fb_text(0, 20, "** BYPASSED **");
  } else {
    snprintf(line, sizeof(line), "OD%c TR:%s%c DL%c",
             (snap->state.enable_mask & (1 << SL_EFFECT_OD)) ? '+' : '-',
             WaveName(snap->state.params[SL_P_TR_WAVE]),
             (snap->state.enable_mask & (1 << SL_EFFECT_TR)) ? '+' : '-',
             (snap->state.enable_mask & (1 << SL_EFFECT_DL)) ? '+' : '-');
    fb_text(0, 20, line);
  }

  // 2x3 grid of knob bars
  for (int k = 0; k < PEDAL_NUM_KNOBS; ++k) {
    int col = k % 2;
    int row = k / 2;
    int x = col * 64;
    int y = 34 + row * 10;
    fb_text(x, y, kKnobLabels[k]);
    fb_bar(x + 18, y, 44, 8, snap->knobs[k]);
  }

  esp_lcd_panel_draw_bitmap(s_panel, 0, 0, OLED_W, OLED_H, s_fb);
}

// --- Panel bring-up ---------------------------------------------------------

static esp_err_t panel_init(void) {
  i2c_master_bus_handle_t bus = NULL;
  const i2c_master_bus_config_t bus_config = {
      .i2c_port = I2C_NUM_0,
      .scl_io_num = OLED_SCL,
      .sda_io_num = OLED_SDA,
      .clk_source = I2C_CLK_SRC_DEFAULT,
      .glitch_ignore_cnt = 7,
      .flags = {.enable_internal_pullup = true},
  };
  ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &bus), TAG, "i2c bus");

  esp_lcd_panel_io_handle_t io = NULL;
  const esp_lcd_panel_io_i2c_config_t io_config = {
      .dev_addr = OLED_ADDR,
      .scl_speed_hz = 400000,
      .control_phase_bytes = 1,
      .dc_bit_offset = 6,
      .lcd_cmd_bits = 8,
      .lcd_param_bits = 8,
  };
  ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(bus, &io_config, &io), TAG,
                      "panel io");

  const esp_lcd_panel_ssd1306_config_t ssd1306_config = {.height = OLED_H};
  const esp_lcd_panel_dev_config_t panel_config = {
      .bits_per_pixel = 1,
      .reset_gpio_num = -1,
      .vendor_config = (void *)&ssd1306_config,
  };
  ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ssd1306(io, &panel_config, &s_panel),
                      TAG, "panel");
  ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
  ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");
  ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "on");
  return ESP_OK;
}

static void oled_task(void *arg) {
  pedal_snapshot_t snap;
  uint32_t last_fs_count = 0;
  TickType_t fs_flash_until = 0;

  while (true) {
    // Wake on state changes; time out so spinners/flashes still animate
    xEventGroupWaitBits(pedal_state_events(), PEDAL_EVT_DIRTY_OLED, pdTRUE,
                        pdFALSE, pdMS_TO_TICKS(250));
    pedal_state_snapshot(&snap);

    TickType_t now = xTaskGetTickCount();
    if (snap.fs_event_count != last_fs_count) {
      last_fs_count = snap.fs_event_count;
      fs_flash_until = now + pdMS_TO_TICKS(1000);
    }
    render(&snap, now < fs_flash_until);
  }
}

void oled_ui_start(void) {
  if (panel_init() != ESP_OK) {
    ESP_LOGE(TAG, "OLED init failed; continuing without display");
    return;
  }
  xTaskCreatePinnedToCore(oled_task, "oled_ui", 4096, NULL, 3, NULL, 1);
}
