// MSX PICOVERSE PROJECT
// (c) 2025 Cristiano Goncalves
// The Retro Hacker
//
// explorer.c - PicoVerse 2350 Explorer firmware (ROM loader + SD support)
//
// This work is licensed  under a "Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International
// License". https://creativecommons.org/licenses/by-nc-sa/4.0/

#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include <stdarg.h>
#include <errno.h>
#include "ff.h"
#include "diskio.h"
#include "my_rtc.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/unique_id.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/structs/qmi.h"
#include "hardware/regs/qmi.h"
#include "hardware/structs/xip_ctrl.h"
#include "hardware/sync.h"
#include "hardware/uart.h"
#include "hardware/regs/uart.h"
#include "hardware/irq.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#include "hw_config.h"
#include "core/explorer.h"
#define MAPPER_DETECT_MAX_ROM_SIZE PICO_FLASH_SIZE_BYTES
#include "romdb/mapper_detect.h"
#include "mp3/mp3.h"
#include "mappers/c2_emu.h"
#include "audio/chips/emu2212.h"
#include "audio/chips/emu2149.h"
#include "audio/chips/sn76489.h"
#include "audio/chips/emu2413.h"
#include "audio/chips/emu2151.h"
#include "audio/chips/emu278b.h"
#include "audio/chips/emu2608.h"
#include "audio/chips/emuy8950.h"
#include "audio/chips/emuymfm2413.h"
#include "msx_bus.pio.h"
#include "pico/audio_i2s.h"
#include "storage/sunrise_ide.h"
#include "storage/sunrise_sd.h"
#include "storage/sunrise_dsk.h"
#include "storage/sd_activity.h"
#include "debug/audio_trace.h"
#include "picoamp/picoamp.h"
#include "menu/help_text.h"
#include "../../../sms/map.h"

// ---------------------------------------------------------------------------
// Firmware units
//
// Source layout (everything below src/ is found through the include path):
//   core/        build configuration, shared state, boot patches, main()
//   bus/         MSX bus PIO program and bus helpers
//   memory/      external PSRAM
//   menu/        MSX menu protocol, launcher and help text
//   browser/     ROM list, paths, navigation, refresh, per-ROM options
//   storage/     microSD / USB / Sunrise IDE backends, ROM loading from card
//   flash_store/ ROM copy to flash;  file_ops/  rename, delete, move
//   net/         ESP-01 WiFi (esp01/) and File Hunter (filehunter/)
//   mp3/         MP3/WAV player;  wavegame/  WaveGame sound card
//   mappers/     ROM mapper loaders and bus handlers, bank cache, FlashROM
//   audio/       audio profiles (PSG, MSX-MUSIC, SCC, OPL4, ...); chips/ holds
//                the emulator cores
//   romdb/       ROM SHA1 database and mapper detection
//   debug/       optional bus/audio tracing;  picoamp/  PicoAmp engine
//
// The firmware is ONE translation unit: the .inc files below are included in
// dependency order (definitions before use) and are not compiled on their own.
// A single unit lets the compiler inline across features and keeps every
// __not_in_flash_func() hot path where it is, so the per-feature layout has no
// effect on the generated image. Do not list the .inc files in CMakeLists.txt
// and do not reorder the includes without a clean build.
// ---------------------------------------------------------------------------

#include "core/config.inc"                          // Build constants, protocol definitions and shared types
#include "net/esp01/uart_bridge.inc"                // ESP-01 UART bridge (MSX Sunrise WiFi UART emulation)
#include "core/state.inc"                           // Shared runtime state: browser, options, WaveGame, File Hunter
#include "net/esp01/link_monitor.inc"               // ESP-01 link status monitor
#include "audio/state.inc"                          // Audio engine state and forward declarations
#include "audio/rom_handoff.inc"                    // I2S audio pool handoff between menu and launched ROM
#include "mappers/classification.inc"               // Mapper capabilities and audio mode resolution
#include "browser/records.inc"                      // ROM record list: filter, sort and page buffer
#include "browser/paths.inc"                        // Path and file name helpers
#include "storage/fat_time.inc"                     // FAT timestamps
#include "storage/sidecar_paths.inc"                // Sidecar (.PVC) and ROM source paths
#include "browser/navigation.inc"                   // Directory navigation and partition status text
#include "browser/rom_options.inc"                  // Per-ROM options and last selection
#include "storage/mount.inc"                        // microSD card and partition mounting
#include "file_ops/delete.inc"                      // Delete folder and file
#include "flash_store/store.inc"                    // Flash ROM store: records and space management
#include "flash_store/copy_job.inc"                 // Flash ROM store: background copy job
#include "file_ops/rename.inc"                      // Rename microSD and flash entries
#include "file_ops/folders_move.inc"                // Create folder, move and download directory
#include "browser/refresh.inc"                      // Directory scan and record refresh
#include "core/chip_id.inc"                         // Board unique ID
#include "mp3/playback.inc"                         // MP3 menu playback control
#include "wavegame/io.inc"                          // WaveGame sound card I/O
#include "mp3/core1_control.inc"                    // Core 1 handoff and background work
#include "storage/rom_loader.inc"                   // Loading ROMs from microSD
#include "core/hw_utils.inc"                        // GPIO setup and flash record helpers
#include "core/system_clock.inc"                    // System clock: 210 MHz base, 300 MHz for the OPL4 profile
#include "memory/psram.inc"                         // External PSRAM bring-up and allocator
#include "core/boot_patches.inc"                    // Boot stub and INIT patches
#include "core/rom_source.inc"                      // ROM source preparation
#include "bus/pio_bus.inc"                          // MSX bus PIO setup and token helpers
#include "audio/mixing.inc"                         // Audio mixing helpers
#include "audio/psg.inc"                            // Main and Dual PSG audio
#include "audio/system_audio.inc"                   // SYSTEM audio profile dispatch
#include "audio/msx_music.inc"                      // MSX-MUSIC (YM2413) audio
#include "audio/ym2151.inc"                         // YM2151 (SFG) audio
#include "audio/makoto.inc"                         // Makoto YM2608 audio
#include "mappers/bus_handlers.inc"                 // Mapper bus handlers and banked loops
#include "mappers/sms.inc"
#include "menu/command_handler.inc"                 // MSX menu command handling
#include "net/filehunter/menu_window.inc"           // File Hunter menu window reads
#include "net/esp01/client.inc"                     // ESP-01 network client (DNS and TCP)
#include "net/filehunter/catalog.inc"               // File Hunter catalog, download and publish
#include "net/esp01/link_probe.inc"                 // ESP-01 link probing and status text
#include "net/filehunter/loader.inc"                // File Hunter launcher
#include "menu/loader.inc"                          // MSX menu launcher
#include "mappers/simple_loaders.inc"               // Plain 16/32KB, linear 48KB and Konami (SCC-banked, no SCC audio) loaders
#include "audio/scc.inc"                            // SCC audio on Core 1
#include "mappers/konami_ascii_neo.inc"             // Konami SCC, Konami, ASCII and NEO loaders
#include "mappers/sunrise.inc"                      // Sunrise IDE (microSD / DSK) loaders
#include "mappers/c2.inc"                           // C2 memory loader
#include "mappers/megaram.inc"                      // MegaRAM loaders
#include "mappers/sunrise_wifi.inc"                 // Sunrise WiFi loaders
#include "mappers/bank_cache.inc"                   // Bank cache for large ROMs
#include "mappers/ascii16x.inc"                     // ASCII16-X mapper
#include "mappers/ascii16x_flash.inc"               // ASCII16-X FlashROM device and microSD image
#include "mappers/planar64.inc"                     // Planar 64KB loader
#include "mappers/manbow2.inc"                      // Manbow2 mapper and flash emulation
#include "mappers/fmpac.inc"                        // FM-PAC loader
#include "mappers/external_scc.inc"                 // External SCC / MegaRAM SCC loader
#include "mappers/external_sfg.inc"                 // External SFG bus
#include "audio/opl4.inc"                           // OPL4 / MoonSound audio
#include "audio/msxaudio.inc"                       // MSX-AUDIO (Y8950) audio
#include "audio/msx_stereo.inc"                     // MSX-STEREO (YM2413 left, Y8950 right) audio
#include "audio/auto.inc"                           // Register-only automatic audio selection
#include "mappers/external_fm.inc"                  // External FM profiles: game access and loaders (OPL4, Makoto, MSX-AUDIO, MSX-STEREO)
#include "mappers/sfg.inc"                          // SFG loaders
#include "mappers/sunrise_fmpac.inc"                // Sunrise FM-PAC loaders
#include "mappers/sunrise_scc_sfg.inc"              // Sunrise SCC and SFG loaders
#include "mappers/manbow2_loaders.inc"              // Manbow2 loaders
#include "mappers/wifi_config_picoamp.inc"          // WiFi config and PicoAmp loaders
#include "core/main.inc"                            // Firmware entry point
