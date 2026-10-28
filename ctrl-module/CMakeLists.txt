# Control module firmware (ESP32-H2): encoders and buttons in, quick-slot
# screen out, over UART1 to the synth. Shares the protocol codec, the encoder
# driver and the panel driver with the synth (components/oled registers the
# panel driver by file).
cmake_minimum_required(VERSION 4.0)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(EXTRA_COMPONENT_DIRS ../components/ext_ctrl_proto ../components/rotary_encoder ../components/u8g2)
idf_build_set_property(MINIMAL_BUILD ON)
project(ctrl-module)
