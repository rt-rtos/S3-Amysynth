idf_component_register(
    SRCS "main.c"
    PRIV_REQUIRES oled rotary_encoder ext_ctrl_proto esp_driver_uart esp_driver_gpio esp_timer esp_app_format
)
