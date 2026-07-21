// WiFi (SoftAP + STA), mDNS, HTTP server and WebSocket control channel.
// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Brings up WiFi (always-on SoftAP "StompLink" + STA if credentials are
// stored in NVS), mDNS (stomplink.local), and the web server.
void web_ui_start(void);

// Stores new STA credentials in NVS and reconnects. Empty ssid clears them.
void wifi_mgr_set_credentials(const char *ssid, const char *pass);

#ifdef __cplusplus
}
#endif
