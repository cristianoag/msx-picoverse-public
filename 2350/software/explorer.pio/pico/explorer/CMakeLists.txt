# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 14_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
set(PICO_BOARD pico2 CACHE STRING "Board type")
set(PICO_COPY_TO_RAM 0)
# The PicoVerse 2350 boards carry 16 MB of QSPI flash, not the 4 MB of the
# pico2 board definition. The firmware writes ROMs into the space above the
# image (Explorer "copy to flash"), so the SDK flash routines must accept it.
set(EXPLORER_FLASH_SIZE_BYTES 16777216)
set(PICO_FLASH_SIZE_BYTES ${EXPLORER_FLASH_SIZE_BYTES})

# Pull in Raspberry Pi Pico SDK (must be before project)
include(cmake/pico_sdk_import.cmake)

# Fetch pico-extras if not available locally
set(PICO_EXTRAS_FETCH_FROM_GIT ON)
include(cmake/pico_extras_import.cmake)

project(explorer C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Set to 1 to enable USB stdio debug output, 0 to disable. If enabled, the pico will appear as a USB CDC device when connected to a host, and printf output will be sent over USB instead of UART. Note that enabling this will prevent the use of the USB host stack, so it is not recommended for normal use.
# I used to debug some pico crashes during development...
# The optional audio bus tracer (src/debug/audio_trace.c) records MSX
# I/O writes, PSG register traffic, SCC register writes, YM2413/FM-PAC register
# traffic and the MSX-MUSIC output level history into per-core ring buffers and
# reports them over the same CDC link.
set(EXPLORER_USB_STDIO_DEBUG 0)
# Keep the FM/PSG trace buffers off while diagnosing MP3 memory/startup.
set(EXPLORER_AUDIO_TRACE 0)
# Set to 1 to build the MSX-STEREO profile with its diagnostics: cycles per
# frame of each chip, core utilisation, late buffers, queue depth and overflow
# and Y8950 read latency (msxstereo_diag_t in src/audio/msx_stereo.inc; with
# EXPLORER_USB_STDIO_DEBUG the report is printed when 'm' is sent to the CDC port).
set(EXPLORER_MSXSTEREO_DIAG 0)

# Add executable. Default name is the project name, version 0.1
set(EXPLORER_SOURCES
    src/storage/hw_config.c
    src/storage/sunrise_ide.c
    src/storage/sunrise_sd.c
    src/storage/sunrise_dsk.c
    src/mappers/c2_emu.c
    src/explorer.c 
    src/mp3/mp3.c
    src/audio/chips/emu2212.c
    src/audio/chips/emu2149.c
    src/audio/chips/sn76489.c
    src/audio/chips/emu2413.c
    src/audio/chips/emu2151.cpp
    src/audio/chips/ymfm/ymfm_opm.cpp
    src/audio/chips/emu278b.cpp
    src/audio/chips/emuy8950.cpp
    src/audio/chips/emuymfm2413.cpp
    src/audio/chips/ymfm/ymfm_opl.cpp
    src/audio/chips/ymfm/ymfm_pcm.cpp
    src/audio/chips/ymfm/ymfm_adpcm.cpp
    src/audio/chips/emu2608.cpp
    src/audio/chips/ymfm/ymfm_opn.cpp
    src/audio/chips/ymfm/ymfm_ssg.cpp
    src/debug/audio_trace.c
    src/picoamp/picoamp.c
    src/picoamp/mp3_alloc_dispatch.c
    src/picoamp/pvaudio/pva_window.c
    src/picoamp/pvaudio/pva_engine.c
    src/picoamp/pvaudio/pva_decode.c
    src/picoamp/pvaudio/pva_net.c
    src/picoamp/pvaudio/pva_esp.c
    src/picoamp/pvaudio/pva_dir.c
    src/picoamp/pvaudio/pva_eq.c
    src/picoamp/pvaudio/pva_viz.c
    src/picoamp/pvaudio/pva_json.c
    src/picoamp/pvaudio/pva_web.c
    src/picoamp/pvaudio/pva_sonos.c
    src/picoamp/pvaudio/pva_media.c
    src/picoamp/pvaudio/pva_cfg.c
    src/picoamp/pvaudio/pva_clock.c
    src/picoamp/pvaudio/pva_news.c
    src/picoamp/pvaudio/pva_news_cat.c
    src/picoamp/pvaudio/pva_markets.c
    src/picoamp/pvaudio/pva_markets_cat.c
    src/picoamp/pvaudio/pva_art.c
    src/picoamp/pvaudio/pva_art_defaults.c
    src/picoamp/pvaudio/pva_pics.c
    src/picoamp/pvaudio/pva_cover.c
    src/picoamp/pvaudio/pva_game.c
    src/picoamp/pvaudio/tjpgd/tjpgd.c
    src/picoamp/pvaudio/pva_hal_pico.c
    src/bus/msx_bus.pio
)

if (NOT EXPLORER_USB_STDIO_DEBUG)
    list(APPEND EXPLORER_SOURCES ${PICO_SDK_PATH}/lib/tinyusb/src/tusb.c)
endif()

add_executable(explorer ${EXPLORER_SOURCES})

pico_generate_pio_header(explorer ${CMAKE_CURRENT_SOURCE_DIR}/src/bus/msx_bus.pio)

# OPL4 / MoonSound profile (22.05 kHz). The YMF278B sources share ymfm_fm.ipp
# with the YM2151 core, whose behaviour must stay stock: OPL4_OUTPUT_STEP=2
# makes each generated sample cover two native sample periods (pitch and tempo
# unchanged, half the work), and the "skip inactive" options only apply here.
# These units are the hottest path of the profile, so they are built -O3.
set_source_files_properties(
    src/audio/chips/emu278b.cpp
    src/audio/chips/ymfm/ymfm_opl.cpp
    src/audio/chips/ymfm/ymfm_pcm.cpp
    src/audio/chips/ymfm/ymfm_adpcm.cpp
    PROPERTIES
        COMPILE_DEFINITIONS "OPL4_OUTPUT_STEP=2;OPL4_SKIP_INACTIVE_FM=1;OPL4_SKIP_INACTIVE_PCM=1;OPL4_OUTPUT_GAIN_NUM=96;OPL4_OUTPUT_GAIN_SHIFT=5"
        COMPILE_OPTIONS "-O3;-funroll-loops"
)
set_source_files_properties(
    src/audio/chips/emu2151.cpp
    src/audio/chips/ymfm/ymfm_opm.cpp
    PROPERTIES COMPILE_DEFINITIONS "OPL4_OUTPUT_STEP=1;OPL4_SKIP_INACTIVE_FM=0;OPL4_SKIP_INACTIVE_PCM=0"
)
# MSX-AUDIO (Y8950) and MSX-STEREO (YM2413 + Y8950) profiles: native 49716 Hz.
# The Y8950 and the YM2413 live in ymfm_opl.cpp next to the OPL4 and run at native
# rate even though that unit is built with OPL4_OUTPUT_STEP=2: the step is
# selected per register set (fm_output_step in ymfm_fm.h), and only the OPL4
# one is reduced.
set_source_files_properties(
    src/audio/chips/emuy8950.cpp
    src/audio/chips/emuymfm2413.cpp
    PROPERTIES COMPILE_OPTIONS "-O3;-funroll-loops"
)
# Makoto YM2608 profile: the FM engine runs at half its native rate (step 2: each
# generated frame covers two native periods, pitch and tempo unchanged) and is
# interpolated to 44.1 kHz; released channels are skipped. The OPN core is the
# other hot path of the profile.
set_source_files_properties(
    src/audio/chips/emu2608.cpp
    src/audio/chips/ymfm/ymfm_opn.cpp
    src/audio/chips/ymfm/ymfm_ssg.cpp
    PROPERTIES
        COMPILE_DEFINITIONS "OPL4_OUTPUT_STEP=2;OPL4_SKIP_INACTIVE_FM=1;OPL4_SKIP_INACTIVE_PCM=0"
        COMPILE_OPTIONS "-O3;-funroll-loops"
)

add_subdirectory(lib/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico/src build)
add_subdirectory(lib/picomp3lib/src picomp3lib_build)

# Helix fixed-point AAC decoder (src/picoamp/pvaudio/helixaac: AAC-LC, ADTS and .M4A); its
# memory is the MP3 decoder's pool (helix_malloc in pva_decode.c)
file(GLOB HELIXAAC_SRC ${CMAKE_CURRENT_LIST_DIR}/src/picoamp/pvaudio/helixaac/*.c)
add_library(helixaac STATIC ${HELIXAAC_SRC})
target_include_directories(helixaac PUBLIC ${CMAKE_CURRENT_LIST_DIR}/src/picoamp/pvaudio/helixaac)
target_compile_definitions(helixaac PRIVATE ARDUINO=1)
target_compile_options(helixaac PRIVATE -O2 -w)

set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/lib/picomp3lib/src/buffers.c PROPERTIES
    COMPILE_DEFINITIONS "MPDEC_ALLOCATOR=pv_mp3_alloc"
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_LIST_DIR}/src/picoamp/mp3_alloc_dispatch.h")

pico_set_program_name(explorer "explorer")
pico_set_program_version(explorer "${EXPLORER_VERSION}")

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(explorer 0)
pico_enable_stdio_usb(explorer ${EXPLORER_USB_STDIO_DEBUG})

# Add the standard library to the build
target_link_libraries(explorer
        pico_stdlib
    pico_unique_id
        no-OS-FatFS-SD-SDIO-SPI-RPi-Pico
        pico_multicore
    hardware_flash
    hardware_watchdog
    pico_audio_i2s
    picomp3lib
    helixaac
    hardware_pio
    tinyusb_board
        )

if (NOT EXPLORER_USB_STDIO_DEBUG)
    target_link_libraries(explorer tinyusb_host)
endif()

# FatFs' buffer allocations must fail with NULL, not panic (see __wrap_ff_memalloc in src/file_ops/folders_move.inc).
target_link_options(explorer PRIVATE -Wl,--wrap=ff_memalloc)

target_compile_definitions(explorer PRIVATE
    # MP3: 6*1152*4 producer PCM + 2*256*4 I2S PCM + 13KB allocation reserve.
    # Make SRAM growth fail at link time rather than during menu playback.
    PICO_HEAP_SIZE=0xA800
    PICO_AUDIO_I2S_PIO=1
    PICO_FLASH_SIZE_BYTES=${EXPLORER_FLASH_SIZE_BYTES}
    EXPLORER_USB_STDIO_DEBUG=$<BOOL:${EXPLORER_USB_STDIO_DEBUG}>
    EXPLORER_AUDIO_TRACE=$<BOOL:${EXPLORER_AUDIO_TRACE}>
    MSXSTEREO_DIAG=$<BOOL:${EXPLORER_MSXSTEREO_DIAG}>
    EXPLORER_VERSION="${EXPLORER_VERSION}"
    PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=5000
    PICO_STDIO_USB_ENABLE_RESET_VIA_VENDOR_INTERFACE=0
    PICO_STDIO_USB_STDOUT_TIMEOUT_US=10000
    USBD_PID=0x00E1
    USBD_PRODUCT="PicoVerse USB Debug CDC"
)

# Add the standard include files to the build
target_include_directories(explorer PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src
    ${CMAKE_CURRENT_LIST_DIR}/src/core
)

pico_add_extra_outputs(explorer)
