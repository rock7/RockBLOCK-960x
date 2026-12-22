# rockblock960x for the Raspberry Pi Pico (pico-sdk). Added by the top-level
# CMakeLists.txt; see "Raspberry Pi Pico" in README.md.
#
# An INTERFACE library, like the pico-sdk's own: the sources are compiled
# into each program that links it. That way they get the program's own
# compile definitions, so overriding a value from rockblock960x_config.h with
# target_compile_definitions() reaches the driver too.

if(NOT TARGET pico_stdlib)
    message(FATAL_ERROR "rockblock960x: the pico port needs the pico-sdk. Call pico_sdk_init() "
                        "before add_subdirectory(), or see examples/pico for a complete project.")
endif()

get_filename_component(_rb960x_root ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)

add_library(rockblock960x INTERFACE)
target_sources(rockblock960x INTERFACE
    ${_rb960x_root}/src/at_client.c
    ${_rb960x_root}/src/rockblock960x.c
    ${_rb960x_root}/src/rockblock960x_begin.c
    ${_rb960x_root}/src/util.c
    ${CMAKE_CURRENT_LIST_DIR}/at_port_pico.c)
target_include_directories(rockblock960x INTERFACE
    ${_rb960x_root}/src
    ${CMAKE_CURRENT_LIST_DIR})
target_compile_definitions(rockblock960x INTERFACE
    AT_PORT_HEADER="at_port_pico.h"
    RB960X_PLATFORM_HEADER="rb960x_platform_pico.h")
target_link_libraries(rockblock960x INTERFACE
    pico_stdlib
    hardware_gpio
    hardware_irq
    hardware_sync
    hardware_uart)
