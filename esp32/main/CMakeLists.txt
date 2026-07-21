idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES pedal_state usb_bridge oled_ui web_ui nvs_flash
)
