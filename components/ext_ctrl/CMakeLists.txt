idf_component_register(
    SRCS "ext_ctrl.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_driver_uart esp_driver_gpio ext_ctrl_proto synth_core
)
