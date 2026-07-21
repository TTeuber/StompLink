// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Always-on WIFI_MODE_APSTA: the SoftAP is permanently available for
// provisioning and demos, while the STA side connects to a home network when
// credentials exist in NVS (settable from the web UI). Reconnects use a 5 s
// one-shot timer rather than hammering esp_wifi_connect() from the event
// handler. Known APSTA quirk: the SoftAP hops to the STA's channel on STA
// connect, briefly dropping SoftAP clients.

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "nvs.h"
#include "pedal_state.h"
#include "web_ui.h"

static const char *TAG = "wifi_mgr";

#define AP_SSID "StompLink"
#define AP_PASS "letsstomp"  // WPA2; >= 8 chars
#define NVS_NAMESPACE "stomplink"
#define RECONNECT_DELAY_US (5 * 1000 * 1000)

static esp_timer_handle_t s_reconnect_timer;
static bool s_have_creds;

static void reconnect_timer_cb(void *arg) { esp_wifi_connect(); }

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id,
                          void *data) {
  switch (id) {
    case WIFI_EVENT_STA_START:
      if (s_have_creds) esp_wifi_connect();
      break;
    case WIFI_EVENT_STA_DISCONNECTED:
      pedal_state_set_sta(false, NULL);
      if (s_have_creds) {
        esp_timer_start_once(s_reconnect_timer, RECONNECT_DELAY_US);
      }
      break;
    default:
      break;
  }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id,
                        void *data) {
  if (id == IP_EVENT_STA_GOT_IP) {
    const ip_event_got_ip_t *evt = (const ip_event_got_ip_t *)data;
    char ip[16];
    snprintf(ip, sizeof(ip), IPSTR, IP2STR(&evt->ip_info.ip));
    ESP_LOGI(TAG, "STA got IP %s", ip);
    pedal_state_set_sta(true, ip);
  }
}

static bool load_credentials(wifi_config_t *sta_config) {
  nvs_handle_t nvs;
  if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) return false;
  size_t ssid_len = sizeof(sta_config->sta.ssid);
  size_t pass_len = sizeof(sta_config->sta.password);
  bool ok = nvs_get_str(nvs, "ssid", (char *)sta_config->sta.ssid,
                        &ssid_len) == ESP_OK &&
            nvs_get_str(nvs, "pass", (char *)sta_config->sta.password,
                        &pass_len) == ESP_OK &&
            sta_config->sta.ssid[0] != '\0';
  nvs_close(nvs);
  return ok;
}

void wifi_mgr_set_credentials(const char *ssid, const char *pass) {
  nvs_handle_t nvs;
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs) != ESP_OK) {
    ESP_LOGE(TAG, "NVS open failed");
    return;
  }
  nvs_set_str(nvs, "ssid", ssid);
  nvs_set_str(nvs, "pass", pass);
  nvs_commit(nvs);
  nvs_close(nvs);

  wifi_config_t sta_config = {0};
  strncpy((char *)sta_config.sta.ssid, ssid, sizeof(sta_config.sta.ssid) - 1);
  strncpy((char *)sta_config.sta.password, pass,
          sizeof(sta_config.sta.password) - 1);
  s_have_creds = ssid[0] != '\0';

  esp_wifi_disconnect();
  if (s_have_creds) {
    esp_wifi_set_config(WIFI_IF_STA, &sta_config);
    esp_wifi_connect();
    ESP_LOGI(TAG, "STA credentials updated (ssid='%s'), connecting", ssid);
  }
}

void wifi_mgr_start(void) {
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_ap();
  esp_netif_create_default_wifi_sta();

  wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init_config));

  const esp_timer_create_args_t timer_args = {
      .callback = reconnect_timer_cb, .name = "wifi_reconnect"};
  ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_reconnect_timer));

  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             on_wifi_event, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                             on_ip_event, NULL));

  wifi_config_t ap_config = {
      .ap = {.ssid = AP_SSID,
             .password = AP_PASS,
             .ssid_len = strlen(AP_SSID),
             .channel = 1,
             .authmode = WIFI_AUTH_WPA2_PSK,
             .max_connection = 4},
  };

  wifi_config_t sta_config = {0};
  s_have_creds = load_credentials(&sta_config);

  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
  if (s_have_creds) {
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));
    ESP_LOGI(TAG, "STA credentials found (ssid='%s')", sta_config.sta.ssid);
  } else {
    ESP_LOGI(TAG, "no STA credentials; SoftAP '%s' only", AP_SSID);
  }
  ESP_ERROR_CHECK(esp_wifi_start());

  pedal_state_set_ap_ssid(AP_SSID);

  ESP_ERROR_CHECK(mdns_init());
  mdns_hostname_set("stomplink");
  mdns_instance_name_set("StompLink Pedal");
  mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
}
