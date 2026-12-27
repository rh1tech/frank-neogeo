# frank-neogeo — the SNK Neo-Geo (AES, the UniBIOS) for RP2350 boards with PSRAM, on frank-sdk
# SPDX-License-Identifier: GPL-3.0-or-later
#
# ./build.sh BOARD   (BOARD: M2 Z0; FRANK_SDK may point at another frank-sdk)
cmake_minimum_required(VERSION 3.19)

set(FRANK_BOARD "M2" CACHE STRING "Board: M2 PB Z0 M1 OP FN FZ NA NB OL AF DV")
if(NOT FRANK_SDK)
    set(FRANK_SDK ${CMAKE_CURRENT_LIST_DIR}/frank-sdk)
endif()
include(${FRANK_SDK}/cmake/board.cmake)
include(${FRANK_SDK_DIR}/pico_sdk_import.cmake)

project(frank_neogeo C CXX ASM)

# The game kept in the flash after the firmware ends at 0x10FB0000: the last
# 260 KB (from 0x10FBF000) are frank-kickstart's, when it was installed from
# there, and the game is written in whole 64 KB blocks
add_link_options(-Wl,--defsym=__frank_flash_reserve=0xFB0000)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
pico_sdk_init()

# 504 MHz at 1.65 V; the memories start at their safe 66 MHz and move to the
# settings' clocks (126 / 126 by default) once they are read (src/app/speed.c)
add_compile_definitions(FRANK_CPU_MHZ=504 FRANK_VREG=VREG_VOLTAGE_1_65 FRANK_PSRAM_MHZ=66 FRANK_FLASH_MHZ=66)
# core 1: the video's interrupts and the YM2610's synthesis between them
add_compile_definitions(FRANK_CORE1_STACK=4096)
# a frame's sound comes at once (735 samples, from core 1)
add_compile_definitions(FRANK_HDMI_AUDIO_RING=2048)
# no PS/2 mouse: on M2 its pins, GPIO 0/1, are the UART console's
add_compile_definitions(FRANK_INPUT_NO_MOUSE=1)

# PIO HDMI: frank-sdk's hdmi_pio, as frank-genesis's PIO build, on a board
# whose HDMI is PIO's (Z0: GPIO32-39) or on an HSTX board when asked
# (./build.sh M2 -pio). It shows 320x240 rows of colour numbers on one palette
# a frame (neo_video.c makes them of the game's rows) and the menus' 640x480.
if(FRANK_BOARD_VIDEO_BACKEND STREQUAL "pio")
    add_compile_definitions(NEO_VIDEO_PIO=1)
    set(NEO_FW_NAME frank-neogeo)
elseif(FRANK_HDMI_BACKEND STREQUAL "pio")
    add_compile_definitions(NEO_VIDEO_PIO=1)
    set(NEO_FW_NAME frank-neogeo-pio)
else()
    set(NEO_FW_NAME frank-neogeo)
endif()

add_subdirectory(${FRANK_SDK_DIR} frank-sdk)

file(READ ${CMAKE_CURRENT_LIST_DIR}/version.txt FW_VERSION)
string(STRIP "${FW_VERSION}" FW_VERSION)

# ---- the core: pico-neogeo's (src/ng), MAME's neogeo driver, Musashi, MAME's Z80 and YM2610 ----
set(NG ${CMAKE_CURRENT_LIST_DIR}/src/ng)
set(NG_CORE_SRC
    ${NG}/ng.c
    ${NG}/ng_rtc.c
    ${NG}/ng_prot.c
    ${NG}/ng_video.c
    ${NG}/ng_fetch.c
    ${NG}/ng_vcache.c
    ${NG}/ng_cpager.c
    ${NG}/ng_ym.c
    ${NG}/ng_synth.c
    ${NG}/ng_fm.c
    ${NG}/ym_ssg.c
    ${NG}/z80.c
    ${NG}/musashi/m68kcpu.c
    ${NG}/musashi/m68kops.c
)
# pico-neogeo's: -O2; no memcpy calls made of copy loops (memcpy is in flash);
# the 68000 core reads its RAM as words and bytes
set_source_files_properties(${NG_CORE_SRC} PROPERTIES
    COMPILE_OPTIONS "-O2;-fno-tree-loop-distribute-patterns;-fno-strict-aliasing;-w")
# miniz: inflate and CRC-32 only (the flash's check; MAME's zips later)
set(MINIZ ${CMAKE_CURRENT_LIST_DIR}/third_party/miniz)
set_source_files_properties(${MINIZ}/miniz.c PROPERTIES COMPILE_OPTIONS "-w")

# NEO_CORE: geo (the default) the new core - src/geo, Geolith's machine (BSD-3-Clause)
# run by events, its 68000 with const tables and fast memory, the packed sprite renderer;
# pico: pico-neogeo's core (src/ng), the first bring-up, kept for comparison;
# geolith: Geolith unmodified as a speed test (src/geo_speed.c)
set(NEO_CORE "geo" CACHE STRING "Core: geo, pico or geolith")
if(NEO_CORE STREQUAL "geo")
    set(GEO ${CMAKE_CURRENT_LIST_DIR}/src/geo)
    set(GEO_SRC ${GEO}/geo.c ${GEO}/geo_lspc.c ${GEO}/geo_m68k.c ${GEO}/geo_z80.c ${GEO}/geo_ymfm.c
        ${GEO}/geo_mixer.c ${GEO}/geo_neo.c ${GEO}/geo_rtc.c ${GEO}/geo_memcard.c ${GEO}/geo_serial.c
        ${GEO}/m68k/m68kcpu.c ${GEO}/m68k/m68kops_neo.c ${GEO}/z80/z80.c
        ${GEO}/ymfm/ymfm_adpcm.c ${GEO}/ymfm/ymfm_opn.c ${GEO}/ymfm/ymfm_ssg.c
        ${CMAKE_CURRENT_LIST_DIR}/third_party/geolith_miniz/miniz.c
        ${CMAKE_CURRENT_LIST_DIR}/third_party/geolith_speex/resample.c)
    # the Z80: z80-core in assembly (src/geo/z80_core), or Geolith's own
    set(NEO_Z80 "CORE" CACHE STRING "Z80: CORE or GEO")
    if(NEO_Z80 STREQUAL "CORE")
        list(REMOVE_ITEM GEO_SRC ${GEO}/z80/z80.c)
        list(APPEND GEO_SRC ${GEO}/z80_core/z80_core.c)
    endif()
    set_source_files_properties(${GEO_SRC} PROPERTIES COMPILE_OPTIONS "-O2;-w")
    if(NEO_Z80 STREQUAL "CORE")
        list(APPEND GEO_SRC ${GEO}/z80_core/z80_run_m33.S)
    endif()
    # GEO_YM_SPLIT: the sound on core 1 - ymfm a second time, every symbol renamed (src/neo_ym1.c)
    set(YM1_SRC ${CMAKE_CURRENT_BINARY_DIR}/ym1_opn.c ${CMAKE_CURRENT_BINARY_DIR}/ym1_adpcm.c
        ${CMAKE_CURRENT_BINARY_DIR}/ym1_ssg.c)
    foreach(f opn adpcm ssg)
        string(TOUPPER ${f} F)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/ym1_${f}.c.in
            "#define YM1_${F}\n#include \"${CMAKE_CURRENT_LIST_DIR}/src/neo_ym1_hot.h\"\n#include \"${GEO}/ymfm/ymfm_${f}.c\"\n")
        configure_file(${CMAKE_CURRENT_BINARY_DIR}/ym1_${f}.c.in ${CMAKE_CURRENT_BINARY_DIR}/ym1_${f}.c COPYONLY)
    endforeach()
    set_source_files_properties(${YM1_SRC} src/neo_ym1.c PROPERTIES
        COMPILE_OPTIONS "-O2;-w;-include;${GEO}/ymfm/ymfm_core1_rename.h")
    # the menus: frank-genesis's src/ui and src/app, the board's side in src/ui_hal_neo.c
    set(UI_SRC src/ui/art.c src/ui/browser.c src/ui/browser_view.c src/ui/fonts.c src/ui/gfx.c src/ui/ingame.c
        src/ui/padart.c src/ui/padview.c src/ui/palette.c src/ui/pixfont.c src/ui/settings_ui.c src/ui/theme.c src/ui/ui_core.c src/ui/welcome.c
        src/app/romdb.c src/app/settings.c src/app/settings_io.c src/app/speed.c src/ui_hal_neo.c)
    add_executable(frank_neogeo src/nc_main.c src/neo_video.c src/neo_input.c src/neo_vpage.c src/geo_stubs.c src/neo_arena.c src/neo_arena.S ${UI_SRC} ${GEO_SRC}
        src/neo_ym1.c ${YM1_SRC})
    target_include_directories(frank_neogeo PRIVATE src src/ui ${GEO} ${GEO}/m68k ${GEO}/z80 ${GEO}/ymfm
        ${CMAKE_CURRENT_LIST_DIR}/third_party/geolith_miniz ${CMAKE_CURRENT_LIST_DIR}/third_party/geolith_speex)
    target_compile_definitions(frank_neogeo PRIVATE FW_NAME="frank-neogeo" FW_VERSION="${FW_VERSION}"
        M68K_CONST_TABLES=1 M68K_FAST_MEM=1 GEO_CPACK_INPLACE=1 GEO_YM_SPLIT=1 GEO_ARENA=1 MINIZ_NO_STDIO MINIZ_NO_TIME)
    if(NEO_Z80 STREQUAL "CORE")
        target_include_directories(frank_neogeo PRIVATE ${GEO}/z80_core)
        target_compile_definitions(frank_neogeo PRIVATE GEO_Z80_CORE=1 Z80_CONFIG_H="z80_config.h")
    endif()
    set(NEO_DEFS "" CACHE STRING "Extra compile definitions (bench variants)")
    if(NEO_DEFS)
        target_compile_definitions(frank_neogeo PRIVATE ${NEO_DEFS})
    endif()
    target_link_libraries(frank_neogeo frank_video frank_audio frank_storage frank_input frank_flash)
    frank_firmware(frank_neogeo NAME ${NEO_FW_NAME})
    frank_linker_script(frank_neogeo STACK_KB 16)
    return()
endif()
if(NEO_CORE STREQUAL "geolith")
    set(GEO ${CMAKE_CURRENT_LIST_DIR}/src/geo)
    set(GEO_SRC ${GEO}/geo.c ${GEO}/geo_lspc.c ${GEO}/geo_m68k.c ${GEO}/geo_z80.c ${GEO}/geo_ymfm.c
        ${GEO}/geo_mixer.c ${GEO}/geo_neo.c ${GEO}/geo_rtc.c ${GEO}/geo_memcard.c ${GEO}/geo_serial.c
        ${GEO}/m68k/m68kcpu.c ${GEO}/m68k/m68kops.c ${GEO}/z80/z80.c
        ${GEO}/ymfm/ymfm_adpcm.c ${GEO}/ymfm/ymfm_opn.c ${GEO}/ymfm/ymfm_ssg.c
        ${CMAKE_CURRENT_LIST_DIR}/third_party/geolith_miniz/miniz.c
        ${CMAKE_CURRENT_LIST_DIR}/third_party/geolith_speex/resample.c)
    set_source_files_properties(${GEO_SRC} PROPERTIES COMPILE_OPTIONS "-O2;-w")
    add_executable(frank_neogeo src/geo_speed.c src/neo_video.c src/geo_stubs.c ${GEO_SRC})
    target_include_directories(frank_neogeo PRIVATE src ${GEO} ${GEO}/m68k ${GEO}/z80 ${GEO}/ymfm
        ${CMAKE_CURRENT_LIST_DIR}/third_party/geolith_miniz ${CMAKE_CURRENT_LIST_DIR}/third_party/geolith_speex)
    target_compile_definitions(frank_neogeo PRIVATE FW_NAME="frank-neogeo-geolith" FW_VERSION="${FW_VERSION}"
        MINIZ_NO_STDIO MINIZ_NO_TIME)
    target_link_libraries(frank_neogeo frank_video frank_storage frank_flash)
    frank_firmware(frank_neogeo NAME frank-neogeo-geolith)
    frank_linker_script(frank_neogeo STACK_KB 16)
    return()
endif()

add_executable(frank_neogeo
    src/main.c
    src/neo_video.c
    src/neo_audio.c
    src/neo_input.c
    src/neo_game.c
    src/ng_host/ngo.c
    ${NG_CORE_SRC}
    ${MINIZ}/miniz.c
)
target_include_directories(frank_neogeo PRIVATE src ${NG} ${NG}/musashi src/ng_host ${MINIZ})
target_compile_definitions(frank_neogeo PRIVATE
    FW_NAME="frank-neogeo" FW_VERSION="${FW_VERSION}"
    PICO_ON_DEVICE=1
    NG_PEN_BGR=1             # the pens as frank-sdk's FRANK_PX_RGB555 (BGR555)
    NG_Z80_SPLIT=1           # the Z80's hot cases in SRAM (tools/z80_hot.txt), the rest in flash
    MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ARCHIVE_APIS MINIZ_NO_DEFLATE_APIS MINIZ_NO_ZLIB_APIS
    MINIZ_NO_ZLIB_COMPATIBLE_NAMES
)
# bench variants: cmake -DNEO_DEFS="NAME=1;OTHER=2"
set(NEO_DEFS "" CACHE STRING "Extra compile definitions (bench variants)")
if(NEO_DEFS)
    target_compile_definitions(frank_neogeo PRIVATE ${NEO_DEFS})
endif()
target_link_libraries(frank_neogeo frank_video frank_audio frank_storage frank_input frank_flash)
frank_firmware(frank_neogeo NAME frank-neogeo)
# a 16 KB main stack, as frank-genesis
frank_linker_script(frank_neogeo STACK_KB 16)
