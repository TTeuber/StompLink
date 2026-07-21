idf_component_register(
    SRCS "oled_ui.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES pedal_state
    PRIV_REQUIRES esp_lcd esp_driver_i2c
)
