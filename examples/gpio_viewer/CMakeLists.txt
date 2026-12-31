cmake_minimum_required(VERSION 3.16)

set(BOARD_COMPONENT "${CMAKE_CURRENT_LIST_DIR}/../../components/esps31_32_board")
set(EXTRA_COMPONENT_DIRS "${BOARD_COMPONENT}" "${BOARD_COMPONENT}/../st7102")
set(SDKCONFIG_DEFAULTS "${BOARD_COMPONENT}/sdkconfig.defaults.board;sdkconfig.defaults")
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../deps/arduino-esp32/cores/esp32/Arduino.h"
   OR NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../deps/gpio_viewer/src/gpio_viewer.h")
    message(FATAL_ERROR "Run python3 ../../tools/setup_network.py gpio_viewer")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esps31_32_gpio_viewer)
