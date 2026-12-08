cmake_minimum_required(VERSION 3.16)

set(ENV{RMAKER_PATH} "C:/esp/esp-rainmaker")

set(EXTRA_COMPONENT_DIRS "")
foreach(dir
    "$ENV{RMAKER_PATH}/components/esp_rainmaker"
    "$ENV{RMAKER_PATH}/components/esp_schedule"
    "$ENV{RMAKER_PATH}/components/rmaker_common"
    "$ENV{RMAKER_PATH}/components/json_parser"
    "$ENV{RMAKER_PATH}/components/json_generator"
    "$ENV{RMAKER_PATH}/components/esp_insights"
    "$ENV{RMAKER_PATH}/components/esp_diagnostics"
    "$ENV{RMAKER_PATH}/components/rtc_store"
    "$ENV{RMAKER_PATH}/examples/common/rmaker_app_network"
    "$ENV{RMAKER_PATH}/examples/common/rmaker_app_insights"
    "$ENV{RMAKER_PATH}/examples/common/rmaker_app_reset"
)
    if(EXISTS "${dir}")
        list(APPEND EXTRA_COMPONENT_DIRS "${dir}")
    endif()
endforeach()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(PROJECT_VER "1.2")
project(SmartRoomClimate)