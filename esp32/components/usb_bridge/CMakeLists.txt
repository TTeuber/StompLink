idf_component_register(
    SRCS "usb_bridge.c"
    INCLUDE_DIRS "include"
    REQUIRES sl_proto pedal_state usb
)
