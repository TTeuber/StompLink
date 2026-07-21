// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HTTP + WebSocket server. The WS payload in both directions is the same
// newline-terminated ASCII protocol that runs over USB (stomplink_proto.h),
// so the browser dev console doubles as a protocol monitor. Downstream
// browser lines are validated before being forwarded to the Daisy; upstream
// state is broadcast to every connected WS client, coalesced to <= 20 Hz.
// Bridge-local status lines (not part of the USB protocol) are prefixed 'L':
//   L usb <0|1>          Daisy link up
//   L ip <addr|->        STA IP when connected
//   L ap <ssid>          SoftAP name
//   L fw <version>       Daisy firmware version
//   L fs <idx> <ev> <n>  footswitch event counter (n bumps per event)

#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pedal_state.h"
#include "stomplink_proto.h"
#include "usb_bridge.h"
#include "web_ui.h"

void wifi_mgr_start(void);  // wifi_mgr.c (component-private)

static const char *TAG = "http_server";

static httpd_handle_t s_server;

extern const uint8_t index_html_gz_start[] asm("_binary_index_html_gz_start");
extern const uint8_t index_html_gz_end[] asm("_binary_index_html_gz_end");

// --- Static page ------------------------------------------------------------

static esp_err_t index_get_handler(httpd_req_t *req) {
  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  return httpd_resp_send(req, (const char *)index_html_gz_start,
                         index_html_gz_end - index_html_gz_start);
}

// --- WiFi provisioning ------------------------------------------------------

static void url_decode(char *s) {
  char *out = s;
  for (; *s; ++s) {
    if (*s == '+') {
      *out++ = ' ';
    } else if (*s == '%' && s[1] && s[2]) {
      char hex[3] = {s[1], s[2], '\0'};
      *out++ = (char)strtol(hex, NULL, 16);
      s += 2;
    } else {
      *out++ = *s;
    }
  }
  *out = '\0';
}

static esp_err_t wifi_post_handler(httpd_req_t *req) {
  char body[256];
  int len = httpd_req_recv(req, body, sizeof(body) - 1);
  if (len <= 0) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty");
  body[len] = '\0';

  char ssid[33] = {0}, pass[65] = {0};
  // The urlencoded form body has the same key=value&... shape as a query
  if (httpd_query_key_value(body, "ssid", ssid, sizeof(ssid)) != ESP_OK) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing ssid");
  }
  httpd_query_key_value(body, "pass", pass, sizeof(pass));  // may be empty
  url_decode(ssid);
  url_decode(pass);

  wifi_mgr_set_credentials(ssid, pass);
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_sendstr(req, "OK: connecting; check the OLED for the IP");
}

// --- WebSocket: browser -> Daisy -------------------------------------------

static bool is_downstream(const sl_msg_t *msg) {
  switch (msg->type) {
    case SL_MSG_SET_PARAM:
    case SL_MSG_SET_ENABLE:
    case SL_MSG_SET_BYPASS:
    case SL_MSG_TAP:
    case SL_MSG_GET_STATE:
    case SL_MSG_GET_VERSION:
      return true;
    default:
      return false;
  }
}

static void forward_ws_text(const char *text, size_t len) {
  sl_line_asm_t assembler;
  sl_line_asm_init(&assembler);
  char line[SL_MAX_LINE];
  char out[SL_MAX_LINE + 1];
  sl_msg_t msg;

  for (size_t i = 0; i <= len; ++i) {
    char c = i < len ? text[i] : '\n';  // trailing flush
    if (!sl_line_feed(&assembler, c, line)) continue;
    if (!sl_parse_line(line, &msg) || !is_downstream(&msg)) {
      ESP_LOGW(TAG, "dropping non-downstream WS line: '%s'", line);
      continue;
    }
    int n = snprintf(out, sizeof(out), "%s\n", line);
    usb_bridge_send(out, (size_t)n);
    if (msg.type == SL_MSG_GET_STATE) {
      // Serve cached state too, in case the Daisy is unplugged
      xEventGroupSetBits(pedal_state_events(), PEDAL_EVT_DIRTY_WS);
    }
  }
}

static esp_err_t ws_handler(httpd_req_t *req) {
  if (req->method == HTTP_GET) {
    // Handshake complete; push a full snapshot to the new client soon
    ESP_LOGI(TAG, "WS client connected (fd=%d)", httpd_req_to_sockfd(req));
    xEventGroupSetBits(pedal_state_events(), PEDAL_EVT_DIRTY_WS);
    return ESP_OK;
  }

  httpd_ws_frame_t frame = {.type = HTTPD_WS_TYPE_TEXT};
  esp_err_t err = httpd_ws_recv_frame(req, &frame, 0);  // query length
  if (err != ESP_OK) return err;
  if (frame.len == 0 || frame.len > 512) {
    ESP_LOGW(TAG, "oversized/empty WS frame (%u)", (unsigned)frame.len);
    return ESP_FAIL;
  }

  uint8_t payload[513];
  frame.payload = payload;
  err = httpd_ws_recv_frame(req, &frame, frame.len);
  if (err != ESP_OK) return err;

  if (frame.type == HTTPD_WS_TYPE_TEXT) {
    forward_ws_text((const char *)payload, frame.len);
  }
  return ESP_OK;
}

// --- WebSocket: state broadcast --------------------------------------------

typedef struct {
  size_t len;
  char data[];
} ws_msg_t;

static void ws_broadcast_work(void *arg) {
  ws_msg_t *msg = (ws_msg_t *)arg;
  int fds[CONFIG_LWIP_MAX_SOCKETS];
  size_t count = CONFIG_LWIP_MAX_SOCKETS;
  if (httpd_get_client_list(s_server, &count, fds) == ESP_OK) {
    for (size_t i = 0; i < count; ++i) {
      if (httpd_ws_get_fd_info(s_server, fds[i]) != HTTPD_WS_CLIENT_WEBSOCKET) {
        continue;
      }
      httpd_ws_frame_t frame = {
          .type = HTTPD_WS_TYPE_TEXT,
          .payload = (uint8_t *)msg->data,
          .len = msg->len,
      };
      httpd_ws_send_frame_async(s_server, fds[i], &frame);
    }
  }
  free(msg);
}

// Renders the full state as protocol lines + 'L' bridge-status lines.
static int compose_broadcast(char *buf, size_t cap) {
  pedal_snapshot_t snap;
  pedal_state_snapshot(&snap);

  int n = sl_fmt_state(buf, cap, &snap.state);
  if (n < 0) return -1;
  for (int k = 0; k < PEDAL_NUM_KNOBS; ++k) {
    int m = sl_fmt_knob(buf + n, cap - (size_t)n, k, snap.knobs[k]);
    if (m < 0) return -1;
    n += m;
  }
  for (int t = 0; t < PEDAL_NUM_TOGGLES; ++t) {
    int m = sl_fmt_toggle(buf + n, cap - (size_t)n, t, snap.toggles[t]);
    if (m < 0) return -1;
    n += m;
  }
  int m = snprintf(buf + n, cap - (size_t)n,
                   "L usb %d\nL ip %s\nL ap %s\nL fw %s\nL fs %d %d %u\n",
                   snap.daisy_connected ? 1 : 0,
                   snap.sta_connected ? snap.sta_ip : "-", snap.ap_ssid,
                   snap.daisy_fw, snap.last_fs_idx, snap.last_fs_event,
                   (unsigned)snap.fs_event_count);
  if (m < 0 || (size_t)(n + m) >= cap) return -1;
  return n + m;
}

static void ws_broadcaster_task(void *arg) {
  while (true) {
    // Wake on changes; 1 s timeout keeps link status fresh for new clients
    xEventGroupWaitBits(pedal_state_events(), PEDAL_EVT_DIRTY_WS, pdTRUE,
                        pdFALSE, pdMS_TO_TICKS(1000));

    ws_msg_t *msg = malloc(sizeof(ws_msg_t) + 512);
    if (msg == NULL) continue;
    int n = compose_broadcast(msg->data, 512);
    if (n <= 0) {
      free(msg);
      continue;
    }
    msg->len = (size_t)n;
    if (httpd_queue_work(s_server, ws_broadcast_work, msg) != ESP_OK) {
      free(msg);
    }
    vTaskDelay(pdMS_TO_TICKS(50));  // coalesce bursts to <= 20 Hz
  }
}

// --- Startup ----------------------------------------------------------------

static const httpd_uri_t kUriIndex = {
    .uri = "/", .method = HTTP_GET, .handler = index_get_handler};
static const httpd_uri_t kUriWifi = {
    .uri = "/wifi", .method = HTTP_POST, .handler = wifi_post_handler};
static const httpd_uri_t kUriWs = {.uri = "/ws",
                                   .method = HTTP_GET,
                                   .handler = ws_handler,
                                   .is_websocket = true};

void web_ui_start(void) {
  wifi_mgr_start();

  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.lru_purge_enable = true;
  ESP_ERROR_CHECK(httpd_start(&s_server, &config));
  httpd_register_uri_handler(s_server, &kUriIndex);
  httpd_register_uri_handler(s_server, &kUriWifi);
  httpd_register_uri_handler(s_server, &kUriWs);

  xTaskCreate(ws_broadcaster_task, "ws_broadcast", 4096, NULL, 4, NULL);
  ESP_LOGI(TAG, "web UI at http://stomplink.local/ (or the SoftAP gateway)");
}
