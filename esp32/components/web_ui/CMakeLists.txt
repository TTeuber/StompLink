idf_component_register(
    SRCS "wifi_mgr.c" "http_server.c"
    INCLUDE_DIRS "include"
    EMBED_FILES "assets/index.html.gz"
    REQUIRES pedal_state usb_bridge sl_proto
    PRIV_REQUIRES esp_http_server esp_wifi nvs_flash esp_netif esp_timer
)
