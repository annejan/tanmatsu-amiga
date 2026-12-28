cmake_minimum_required(VERSION 3.10)
# The emulator: esp32ami's amiga component and esp32emu's Musashi and
# debugger components, from the git submodules in external/. The build
# patches copies of them in core/ (tools/get-core.sh, patches/); the
# submodules stay unchanged. Only these three: esp32emu's other components
# would replace ESP-IDF's esp_lcd and fatfs.
set(CORE ${CMAKE_CURRENT_LIST_DIR}/core)
execute_process(
    COMMAND bash ${CMAKE_CURRENT_LIST_DIR}/tools/get-core.sh
    RESULT_VARIABLE get_core_result
)
if(NOT get_core_result EQUAL 0)
    message(FATAL_ERROR "tools/get-core.sh failed: is git submodule update --init done?")
endif()
# A new or changed patch, or another submodule commit: configure again
# (get-core.sh then makes core/ again). This also holds for idf.py build
# without make; make build runs get-core.sh every time.
file(GLOB core_patches CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/patches/*.diff)
set(core_heads)
foreach(sub external/esp32ami external/esp32emu)
    execute_process(
        COMMAND git rev-parse --path-format=absolute --git-path HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/${sub}
        OUTPUT_VARIABLE sub_head
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(EXISTS "${sub_head}")
        list(APPEND core_heads ${sub_head})
    endif()
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${core_patches}
    ${core_heads}
    ${CMAKE_CURRENT_LIST_DIR}/tools/get-core.sh
    ${CMAKE_CURRENT_LIST_DIR}/.gitmodules
)
set(EXTRA_COMPONENT_DIRS
    ${CORE}/esp32ami/components/amiga
    ${CORE}/esp32emu/components/musashi
    ${CORE}/esp32emu/components/emudbg
    # Of the port kit only the menu and the USB library that it reads
    ${CMAKE_CURRENT_LIST_DIR}/port-kit/components/tpk_menu
    ${CMAKE_CURRENT_LIST_DIR}/port-kit/components/tpk_badge_hid
)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# The version, for the log: metadata/metadata.json's
file(READ ${CMAKE_CURRENT_LIST_DIR}/metadata/metadata.json app_metadata)
string(JSON app_version GET "${app_metadata}" version)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/metadata/metadata.json)
idf_build_set_property(COMPILE_DEFINITIONS "APP_VERSION=\"${app_version}\"" APPEND)
# make build RELEASE=1: leave out the debugging aids (see the Makefile)
if(AMIGA_RELEASE)
    idf_build_set_property(COMPILE_DEFINITIONS "AMIGA_RELEASE" APPEND)
endif()
if(AMIGA_TEST)
    idf_build_set_property(COMPILE_DEFINITIONS "AMIGA_TEST" APPEND)
endif()
if(AMIGA_TEST_LEAVE)
    # (make ... TEST=1 LEAVE=<seconds>: main.c, test_leave_task())
    idf_build_set_property(COMPILE_DEFINITIONS "AMIGA_TEST_LEAVE=${AMIGA_TEST_LEAVE}" APPEND)
endif()
if(AMIGA_TEST_STATE)
    # (make ... TEST=1 STATE=1: the save state test, port.c)
    idf_build_set_property(COMPILE_DEFINITIONS "AMIGA_TEST_STATE" APPEND)
endif()
project(application)
