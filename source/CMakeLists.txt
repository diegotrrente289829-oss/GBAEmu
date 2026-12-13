cmake_minimum_required(VERSION 3.20)
project(GBAEmu C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(SDL3 REQUIRED CONFIG)

add_executable(GBAEmu
    src/main.c
    src/rom.c
    src/bus.c
    src/cpu.c
    src/bios.c
    src/hw.c
    src/ppu.c
    src/eeprom.c
    src/audio.c
    src/config.c
    src/menu.c
)

target_include_directories(GBAEmu PRIVATE src)
target_link_libraries(GBAEmu PRIVATE SDL3::SDL3)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(GBAEmu PRIVATE -Wall -Wextra -O2)
endif()
