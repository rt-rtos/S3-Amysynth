# The synth's SSD1306 panel driver and the module screen renderer, registered
# by file so both firmwares build the same source.
set(disp ${CMAKE_CURRENT_LIST_DIR}/../../../components/display)
idf_component_register(
    SRCS "${disp}/priv_i2c_u8g2.c" "${disp}/display_flush.c" "${disp}/display_flush_runs.c"
         "${disp}/display_ctrl.c"
    INCLUDE_DIRS "${disp}"
    KCONFIG "${disp}/Kconfig"
    REQUIRES esp_driver_i2c esp_driver_gpio u8g2 ext_ctrl_proto
)
