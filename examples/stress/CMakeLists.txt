cmake_minimum_required(VERSION 3.16)

set(BOARD_COMPONENT "${CMAKE_CURRENT_LIST_DIR}/../../components/esps31_32_board")
set(EXTRA_COMPONENT_DIRS "${BOARD_COMPONENT}" "${BOARD_COMPONENT}/../st7102" "${BOARD_COMPONENT}/../esps31_32_camera" "${BOARD_COMPONENT}/../esps31_32_audio")
set(SDKCONFIG_DEFAULTS "${BOARD_COMPONENT}/sdkconfig.defaults.board;sdkconfig.defaults")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esps31_32_stress)
