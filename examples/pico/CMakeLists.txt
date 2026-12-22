# RockBLOCK 9604 example for the Raspberry Pi Pico. See README.md.
cmake_minimum_required(VERSION 3.14)

if(NOT PICO_SDK_PATH)
    set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
if(NOT PICO_SDK_PATH)
    message(FATAL_ERROR "Set PICO_SDK_PATH to your copy of the pico-sdk, in the environment or with -D")
endif()
include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake) # before project()

project(rb960x_pico_example C CXX ASM)

option(RB960X_EXAMPLE_SEND "Send one SBD message (uses credits)" OFF)
option(RB960X_EXAMPLE_TRACE "Print every AT command and reply" OFF)

pico_sdk_init()

# After pico_sdk_init(), so the library knows to build its Pico port.
add_subdirectory(../.. RockBLOCK-960x)

add_executable(rb960x_pico main.c)
target_link_libraries(rb960x_pico PRIVATE pico_stdlib rockblock960x)
target_compile_options(rb960x_pico PRIVATE -Wall -Wextra)
target_compile_definitions(rb960x_pico PRIVATE
    EXAMPLE_SEND=$<BOOL:${RB960X_EXAMPLE_SEND}>
    EXAMPLE_TRACE=$<BOOL:${RB960X_EXAMPLE_TRACE}>)

# printf() goes to the Pico's own USB port.
pico_enable_stdio_usb(rb960x_pico 1)
pico_enable_stdio_uart(rb960x_pico 0)

# Also make the .uf2 file for drag-and-drop flashing.
pico_add_extra_outputs(rb960x_pico)
