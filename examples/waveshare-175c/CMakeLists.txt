cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../sdk/components"
    "${CMAKE_CURRENT_LIST_DIR}/components"
)
if(J26_COMPONENT)
    list(APPEND EXTRA_COMPONENT_DIRS "${J26_COMPONENT}")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(open_gadget_waveshare_175c)
