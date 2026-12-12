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
#include "explorer.h"
#define MAPPER_DETECT_MAX_ROM_SIZE PICO_FLASH_SIZE_BYTES
#include "mapper_detect.h"
#include "audio/mp3.h"
#include "memory/c2_emu.h"
#include "audio/emu2212.h"
#include "audio/emu2149.h"
#include "audio/sn76489.h"
#include "audio/emu2413.h"
#include "audio/emu2151.h"
#include "audio/emu278b.h"
#include "audio/emu2608.h"
#include "audio/emuy8950.h"
#include "msx_bus.pio.h"
#include "pico/audio_i2s.h"
#include "storage/sunrise_ide.h"
#include "storage/sunrise_sd.h"
#include "storage/sunrise_dsk.h"
#include "storage/sd_activity.h"
#include "debug/audio_trace.h"
#include "picoamp/picoamp.h"
#include "help_text.h"

// config area and buffer for the ROM data
#define ROM_NAME_MAX    71          // Maximum size of the ROM name on the 80-column detail screen
#define MAX_ROM_RECORDS 1024        // Maximum ROM files supported (flash + SD)
#define MAX_FLASH_RECORDS 128       // Maximum ROM files stored in flash
#define ROM_RECORD_SIZE (ROM_NAME_MAX + 1 + (sizeof(uint32_t) * 2)) // Name + mapper + size + offset
#define MENU_ROM_SIZE   (32u * 1024u) // Full menu ROM size stored before config records
#define CONFIG_AREA_SIZE (16u * 1024u)
#define ROM_SELECT_MENU 0xFEu
#define ROM_SELECT_WIFI_CONFIG 0xFFF0u
#define WIFI_CONFIG_FLASH_OFFSET (MENU_ROM_SIZE + CONFIG_AREA_SIZE)
#define WIFI_CONFIG_ROM_SIZE (8u * 1024u)
#define WIFI_BIOS_FLASH_OFFSET (WIFI_CONFIG_FLASH_OFFSET + WIFI_CONFIG_ROM_SIZE)
#define WIFI_BIOS_ROM_SIZE (16u * 1024u)
#define FMPAC_BIOS_FLASH_OFFSET (WIFI_BIOS_FLASH_OFFSET + WIFI_BIOS_ROM_SIZE)
#define FMPAC_BIOS_ROM_SIZE (64u * 1024u)
#define SFG_BIOS_FLASH_OFFSET (FMPAC_BIOS_FLASH_OFFSET + FMPAC_BIOS_ROM_SIZE)
#define SFG_BIOS_ROM_SIZE (64u * 1024u)
// Hidden Nextor Sunrise IDE kernel used to boot .DSK images from the microSD.
#define NEXTOR_DSK_FLASH_OFFSET (SFG_BIOS_FLASH_OFFSET + SFG_BIOS_ROM_SIZE)
#define NEXTOR_DSK_ROM_SIZE (128u * 1024u)
// Hidden Yamaha YRW801-M wave ROM read by the OPL4 / MoonSound audio profile.
#define YRW801_FLASH_OFFSET (NEXTOR_DSK_FLASH_OFFSET + NEXTOR_DSK_ROM_SIZE)
#define YRW801_ROM_SIZE (2048u * 1024u)
// Hidden MSX-AUDIO (Philips NMS-1205) BIOS served in its own subslot by the MSX-AUDIO profile.
#define MSXAUDIO_BIOS_FLASH_OFFSET (YRW801_FLASH_OFFSET + YRW801_ROM_SIZE)
#define MSXAUDIO_BIOS_ROM_SIZE (48u * 1024u)
#define WIFI_CONFIG_RETURN_MENU 0xE0u
#define MONITOR_ADDR    (0xBF7F)    // ROM select register just below the menu control window
#define CACHE_SIZE      (256u * 1024u)     // 256KB cache size for ROM data

// System clock and the QMI timings that follow it. 300 MHz is what the dedicated
// OPL4 and MSX-AUDIO firmwares run at; flash (QMI M0) and PSRAM (QMI M1) keep the
// same absolute speed as at 210 MHz by moving their dividers 2 -> 3 (about 100 MHz),
// with PSRAM RXDELAY, MAX_SELECT and MIN_DESELECT scaled to the faster system clock.
// Set EXPLORER_SYS_CLOCK_KHZ to 210000 to go back to the old timings. The MSX bus PIO
// delays (msx_bus.pio) are written for 300 MHz; they must be rescaled with it.
#ifndef EXPLORER_SYS_CLOCK_KHZ
#define EXPLORER_SYS_CLOCK_KHZ 300000u
#endif
#if EXPLORER_SYS_CLOCK_KHZ == 300000u
#define EXPLORER_QMI_M0_TIMING        0x40000203u
#define EXPLORER_PSRAM_CLKDIV         3u
#define EXPLORER_PSRAM_RXDELAY        3u
#define EXPLORER_PSRAM_MAX_SELECT     37u
#define EXPLORER_PSRAM_MIN_DESELECT   7u
#elif EXPLORER_SYS_CLOCK_KHZ == 210000u
#define EXPLORER_QMI_M0_TIMING        0x40000202u
#define EXPLORER_PSRAM_CLKDIV         2u
#define EXPLORER_PSRAM_RXDELAY        2u
#define EXPLORER_PSRAM_MAX_SELECT     26u
#define EXPLORER_PSRAM_MIN_DESELECT   5u
#else
#error "EXPLORER_SYS_CLOCK_KHZ must be 210000 or 300000 (QMI and PIO timings are tuned for those)"
#endif

#define SOURCE_SD_FLAG  0x80 // Flag in the mapper byte indicating the ROM is on SD
#define FOLDER_FLAG     0x40 // Flag in the mapper byte indicating the record is a folder
#define MP3_FLAG        0x20 // Flag in the mapper byte indicating the record is an MP3 file
// Bits 0-4 of the mapper byte hold the mapper code (up to 31). 0x10 was once
// reserved as an "override" flag, which would have collided with every mapper
// code from 16 up, including MAPPER_ASCII16X_FR.
#define AUDIO_TYPE_MASK 0x0F // Low bits identify audio subtypes when MP3_FLAG is set
#define AUDIO_TYPE_WAV  0x01 // Audio subtype: PCM WAV file

#define EXPLORER_MP3_DISABLED 0

#define FILES_PER_PAGE  19 // Maximum files per page on the menu
#define CTRL_BASE_ADDR  0xBFF0 // Control registers base address
#define CTRL_COUNT_L    (CTRL_BASE_ADDR + 0) // Control: total record count low byte
#define CTRL_COUNT_H    (CTRL_BASE_ADDR + 1) // Control: total record count high byte
#define CTRL_PAGE       (CTRL_BASE_ADDR + 2) // Control: current page index
#define CTRL_STATUS     (CTRL_BASE_ADDR + 3) // Control: status register
#define CTRL_CMD        (CTRL_BASE_ADDR + 4) // Control: command register
#define CTRL_MATCH_L    (CTRL_BASE_ADDR + 5) // Control: match index low byte
#define CTRL_MATCH_H    (CTRL_BASE_ADDR + 6) // Control: match index high byte
#define CTRL_MAPPER     (CTRL_BASE_ADDR + 7) // Control: mapper value
#define CTRL_ACK        (CTRL_BASE_ADDR + 8) // Control: command ack
#define CTRL_MAGIC      0xA5 // Control: magic value to indicate valid command
#define CTRL_STATUS_SD_MISSING 0x5D // Control: selected source is microSD but no card is available
#define CTRL_QUERY_BASE 0xBFC0 // Control: query string base address
#define CTRL_QUERY_SIZE 32 // Control: query string size
#define CMD_APPLY_FILTER 0x01 // Command: apply filter
#define CMD_FIND_FIRST   0x02 // Command: find first match
#define CMD_ENTER_DIR    0x03 // Command: enter directory
#define CMD_DETECT_MAPPER 0x04 // Command: detect mapper on demand
#define CMD_SET_MAPPER    0x05 // Command: set mapper override
#define CMD_SET_SOURCE    0x06 // Command: switch visible source set
#define CMD_LOAD_OPTIONS  0x07 // Command: load ROM options from microSD .PVC file
#define CMD_SAVE_OPTIONS  0x08 // Command: save ROM options to microSD .PVC file
#define CMD_PREPARE_QUICK_RUN 0x09 // Command: load saved/default launch options for quick-run
#define CMD_CYCLE_SD_PARTITION 0x0A // Command: cycle Explorer microSD browse partition
#define CMD_DELETE_SD_FILE 0x0B // Command: delete the selected microSD file or flash ROM entry
#define CMD_LOAD_LAST_SELECTION 0x0C // Command: load the last executed entry from microSD
#define CMD_SAVE_LAST_SELECTION 0x0D // Command: save the entry being executed to microSD
#define CMD_COPY_TO_FLASH 0x0E // Command: copy the selected microSD ROM into the flash ROM area
#define CMD_RENAME_ENTRY 0x0F // Command: rename the selected microSD ROM/DSK or flash entry
#define CMD_PREPARE_FLASH_ROM 0x10 // Command: copy/reuse a microSD ROM and select its flash entry
#define CMD_CREATE_FOLDER 0x11 // Command: create a folder in the current microSD directory
#define CMD_MOVE_MARK 0x12 // Command: remember the selected microSD file as the one to move
#define CMD_MOVE_PASTE 0x13 // Command: move the marked file into the current microSD directory
#define MOVE_ERR_EXISTS 1u // CTRL_MAPPER after a failed CMD_MOVE_PASTE: the destination name is taken
#define MOVE_ERR_SAME 2u // CTRL_MAPPER after CMD_MOVE_PASTE: the file already is in this directory
#define DELETE_ERR_IO 1u // CTRL_MAPPER after a failed CMD_DELETE_SD_FILE: generic failure
#define DELETE_ERR_NOT_EMPTY 2u // CTRL_MAPPER after CMD_DELETE_SD_FILE on a folder that still has content
#define CMD_HELP_PAGE 0x14 // Command: put one help page in the data window (query: page, 1 = 80 columns)
#define CMD_HELP_END 0x15 // Command: the menu has read the help; rebuild the list page the window held
#define CMD_SET_DOWNLOAD_DIR 0x16 // Command: use the folder being browsed for File Hunter downloads
#define DOWNLOAD_DIR_ERR_LONG 1u // CTRL_MAPPER after a failed CMD_SET_DOWNLOAD_DIR: path too long
#define DOWNLOAD_DIR_ERR_IO 2u // CTRL_MAPPER after a failed CMD_SET_DOWNLOAD_DIR: could not save
#define FLASH_COPY_DETECTING 0x7Fu
#define FLASH_COPY_NO_SPACE  0x80u
#define FLASH_COPY_TOO_LARGE 0x81u
#define FLASH_COPY_DUPLICATE 0x82u
#define FLASH_COPY_MAPPER    0x83u
#define FLASH_COPY_IO        0x84u
#define CMD_FH_LIST_PAGE   0x40 // Command: File Hunter list page from menu ROM
#define CMD_FH_DOWNLOAD    0x41 // Command: File Hunter download/save from menu ROM
#define CMD_FH_SEARCH      0x42 // Command: File Hunter search from menu ROM
#define CMD_FH_WIFI_STATUS 0x43 // Command: File Hunter WiFi status from menu ROM
#define CMD_FH_WIFI_CONFIG 0x44 // Command: File Hunter WiFi setup from menu ROM
#define CMD_FH_DOWNLOAD_DIR 0x45 // Command: put the File Hunter download folder in the status text

#define FH_CTRL_BASE    0xBFF0
#define FH_COUNT_L      (FH_CTRL_BASE + 0)
#define FH_COUNT_H      (FH_CTRL_BASE + 1)
#define FH_PAGE         (FH_CTRL_BASE + 2)
#define FH_STATUS       (FH_CTRL_BASE + 3)
#define FH_CMD          (FH_CTRL_BASE + 4)
#define FH_SELECT_L     (FH_CTRL_BASE + 5)
#define FH_SELECT_H     (FH_CTRL_BASE + 6)
#define FH_PROGRESS_L   (FH_CTRL_BASE + 7)
#define FH_PROGRESS_H   (FH_CTRL_BASE + 8)
#define FH_RESULT       (FH_CTRL_BASE + 9)
#define FH_QUERY_BASE   0xBFC0
#define FH_QUERY_SIZE   32
#define FH_QUERY_TYPE_OFFSET (FH_QUERY_SIZE - 1u) // Last query byte: catalog type for the next search
#define FH_TYPE_ROM     0u
#define FH_TYPE_DSK     1u
#define FH_STATUS_TEXT_BASE 0xBF80
#define FH_STATUS_TEXT_SIZE 64
#define CTRL_CHIP_ID_BASE (FH_STATUS_TEXT_BASE + FH_STATUS_TEXT_SIZE - 17u) // Control: Pico unique board ID string
#define CTRL_CHIP_ID_SIZE 17u // Control: 16 hex digits plus terminator
#define CTRL_SD_PARTITION_INFO_BASE FH_STATUS_TEXT_BASE
#define CTRL_SD_PARTITION_INFO_SIZE 32u
#define CTRL_VDP_FREQ   0xBFA0 // Control: per-ROM VDP 50/60Hz load read-back (Pico -> MSX)
#define CTRL_NET_STATUS 0xBFA1 // Control: ESP-01 network link state read-back (Pico -> MSX)
#define NET_STATUS_OFFLINE 0u  // ESP-01 missing, not answering or not joined to an access point
#define NET_STATUS_ONLINE  1u  // ESP-01 answered and reports an active access point connection
#define VDP_FREQ_DEFAULT 0u
#define VDP_FREQ_60HZ    1u
#define VDP_FREQ_50HZ    2u
#define CTRL_CPU_MODE   0xBFA2 // Control: per-ROM CPU speed load read-back (Pico -> MSX)
#define CTRL_DISK_ACT   0xBFA3 // Control: microSD activity counter read-back (Pico -> MSX)
#define CTRL_FLASH_FREE_KB 0xBFA4
#define CTRL_FLASH_LARGEST_KB 0xBFA6
#define CTRL_MEGARAM    0xBFA8 // Control: per-DSK MegaRAM option (0=No, 1=Yes); load read-back and launch write
#define CPU_MODE_DEFAULT 0u    // Leave the CPU as the BIOS boots it
#define CPU_MODE_TURBO   1u    // Panasonic MSX2+/turbo R switched-I/O 5.37MHz Z80 turbo
#define CPU_MODE_R800    2u    // MSX turbo R R800 ROM mode via the CHGCPU BIOS entry
#define FH_DATA_BASE    0xB900
#define FH_RECORD_FLAG_OFFSET ROM_NAME_MAX
#define FH_RECORD_SIZE_OFFSET (FH_RECORD_FLAG_OFFSET + 1u)
#define FH_RECORD_SIZE  (ROM_NAME_MAX + 3u)
#define FH_FILES_PER_PAGE 19
#define FH_MAX_RESULTS 384
#define FH_HTTP_BUFFER_SIZE (256u * 1024u)
#define FH_HTTP_CHUNK_SIZE 2048u
#define FH_HOST "msxpico.file-hunter.com"
#define FH_ENDPOINT "/picoverse.php"        // Name-filtered catalog, used by the search key
#define FH_LATEST_ENDPOINT "/new-pico.php"  // Latest releases (newest first), used when File Hunter opens
                                            // An empty query selects FH_LATEST_ENDPOINT; see fh_build_http_path()
#define FH_WIFI_CONNECT_WAIT_US 30000000u
#define FH_STATUS_READY 0xA5
#define FH_STATUS_BUSY  0x5A
#define FH_RESULT_SAVING 0x02
#define FH_RECORD_FLAG_MESSAGE 0x80u
#define FH_CMD_LIST_PAGE 0x01
#define FH_CMD_DOWNLOAD  0x02
#define FH_CMD_EXIT      0x03
#define FH_CMD_SEARCH    0x04
#define FH_CMD_WIFI_STATUS 0x05

#define SOURCE_MODE_ALL   0x00
#define SOURCE_MODE_FLASH 0x01
#define SOURCE_MODE_SD    0x02
#define SOURCE_MODE_FILEHUNTER 0x03

#define CTRL_AUDIO      (CTRL_BASE_ADDR + 9) // Control: audio profile selection
#define CTRL_WIFI_SUPPORT (CTRL_BASE_ADDR + 10) // Control: Sunrise WiFi support (0=No, 1=Yes)
#define CTRL_PSG_EMULATION (CTRL_BASE_ADDR + 11) // Control: primary PSG emulation (0=No, 1=Yes)
#define CTRL_WAVEGAME_ROM (CTRL_BASE_ADDR + 12) // Control: selected SD ROM has WAVEGAME sidecar audio
#define CTRL_SD_PARTITION (CTRL_BASE_ADDR + 13) // Control: selected Sunrise SD partition number
#define CTRL_SD_BROWSE_PARTITION (CTRL_BASE_ADDR + 14) // Control: selected Explorer microSD partition number
#define CTRL_AUDIO_VOLUME (CTRL_BASE_ADDR + 15) // Control: per-ROM audio volume percent

#define AUDIO_PROFILE_NONE       0u
#define AUDIO_PROFILE_SCC        1u
#define AUDIO_PROFILE_SCC_PLUS   2u
#define AUDIO_PROFILE_DUAL_PSG 3u
#define AUDIO_PROFILE_MSX_MUSIC 4u
#define AUDIO_PROFILE_SCC_EXTERNAL 5u
#define AUDIO_PROFILE_SCC_PLUS_EXTERNAL 6u
#define AUDIO_PROFILE_YM2151_SFG05 7u
#define AUDIO_PROFILE_YM2151_SFG01 8u
#define AUDIO_PROFILE_MEGARAM_SCC 9u
#define AUDIO_PROFILE_MEGARAM_SCC_PLUS 10u
// Same SFG05/SFG01 surfaces, but the emulated OPM/OPP core is clocked at 4 MHz
// instead of the MSX 3.579545 MHz, matching the arcade boards most YM2151 music
// was written for.
#define AUDIO_PROFILE_YM2151_SFG05_4MHZ 11u
#define AUDIO_PROFILE_YM2151_SFG01_4MHZ 12u
#define AUDIO_PROFILE_SN76489_FRANKY 13u
// Profile 14 was a short-lived SN76489AN MMM profile and is never reused.
// OPL4 / MoonSound (YMF278B) with the YRW801-M wave ROM, rendered at 22.05 kHz.
#define AUDIO_PROFILE_OPL4_22K 15u
// Makoto YM2608 (OPNA) at 8 MHz on ports 0x14-0x17, as VGMPlay MSX drives it.
#define AUDIO_PROFILE_MAKOTO_OPNA 16u
// MSX-AUDIO (Yamaha Y8950 with 256 KB of ADPCM RAM) on ports 0xC0/0xC1, at the
// chip's native 49716 Hz.
#define AUDIO_PROFILE_MSX_AUDIO 17u

#define PSG_SAMPLE_RATE 44100
#define PSG_CLOCK       1789773
#define PSG_VOLUME_SHIFT 2
#define PSG_QUALITY_FAST 0
#define PSG_QUALITY_HIGH 1
#define PSG_PORT_REG    0x10u
#define PSG_PORT_DATA   0x11u
#define MAIN_PSG_PORT_REG  0xA0u
#define MAIN_PSG_PORT_DATA 0xA1u

/* Run the FM output stage at the YM2413's own native rate, clock/72.
 *
 * emu2413 otherwise inserts a 16-tap windowed-sinc resampler to convert its
 * native 49716 Hz to the output rate, and that resampler is written in double
 * precision. The RP2350's FPU is single-precision only, so every one of those
 * operations becomes a soft-float library call: an on-target measurement showed
 * OPLL_calc consuming 5229 us of the 5805 us a 256-sample buffer represents -
 * 90% of real time - almost all of it inside the resampler rather than in the
 * FM synthesis. Matching the output rate to clock/72 makes emu2413 skip the
 * converter entirely (see the note above OPLL_RateConv_new) and drops the
 * synthesis to exactly one chip update per output sample, which is both faster
 * and higher quality than resampling. */
#define MSX_MUSIC_SAMPLE_RATE 49716
#define MSX_MUSIC_CLOCK       3579545
/* Output gain applied to the raw OPLL sample. emu2413 halves the six melody
 * slots but not the five rhythm slots, so OPLL_calc() reaches +/-27340 in
 * practice (structural bound +/-32757, melody-only maximum +/-18500). The
 * former 4x shift pushed that to +/-109360, more than three times what the
 * output stage can carry, leaving the soft limiter permanently engaged on dense
 * music: measured on the host, a nine-channel chord at maximum volume had up to
 * 21.8% of its samples compressed by as much as 7.0 dB, heard as the FM level
 * pumping. 56/32 (1.75x) maps the melody-mode maximum onto +/-32375 so ordinary
 * music never reaches the knee, while loud passages keep almost exactly the peak
 * level they had before - they were being limited down to it anyway. */
#define MSX_MUSIC_GAIN_NUM    56
#define MSX_MUSIC_GAIN_SHIFT  5
/* The mirrored PSG keeps unity gain. emu2149 output is unipolar, so removing its
 * DC pedestal (see msx_music_calc_psg_sample) already leaves the same audio
 * amplitude the separate PSG channel carried before. */
#define MSX_MUSIC_PSG_VOLUME_SHIFT 0
/* Soft-knee limiter for the FM + PSG sum: below the knee the mix is bit-exact;
 * above the knee it is smoothly compressed toward the ceiling instead of
 * hard-clipping (which produced a robotic, low-volume tone on heavy
 * arrangements like Aleste Gaiden). With the corrected gain this is a safety net
 * for the rhythm-mode extreme rather than something normal music sits inside. */
#define MSX_MUSIC_LIMIT_KNEE  24000
#define MSX_MUSIC_LIMIT_CEIL  32767
#define MSX_MUSIC_PORT_REG    0x7Cu
#define MSX_MUSIC_PORT_DATA   0x7Du
#define FMPAC_BIOS_SIZE       FMPAC_BIOS_ROM_SIZE
#define SFG_BIOS_SIZE         SFG_BIOS_ROM_SIZE
#define SFG_BIOS_VARIANT_SIZE (32u * 1024u)

#define AUDIO_VOLUME_DEFAULT 100u
#define AUDIO_VOLUME_MAX     200u

#define YM2151_SAMPLE_RATE    44100
#define YM2151_CLOCK          3579545u
#define YM2151_CLOCK_4MHZ     4000000u
#define YM2151_FRAME_DIVIDER  64u
#define YM2151_CYCLES_PER_FRAME 1u
#define YM2151_WRITE_APPLY_CYCLES 0u
#define YM2151_WRITE_SERVICE_BUDGET 4u
#define YM2151_WRITE_QUEUE_SIZE 512u
#define YM2151_WRITE_QUEUE_MASK (YM2151_WRITE_QUEUE_SIZE - 1u)
#define YM2151_PSG_VOLUME_SHIFT 0
#define YM2151_BASE_VOLUME_PERCENT 200u

#define WIFI_MEM_F2_ADDR      0x7F05u
#define WIFI_MEM_CMD_ADDR     0x7F06u
#define WIFI_MEM_DATA_ADDR    0x7F07u
#define WIFI_F2_FORCE_SETUP   0xF1u
// Power-of-two sizes: the RX ring is advanced from the UART ISR, so the index
// wrap has to be a mask rather than a modulo by a non-power-of-two constant.
#define WIFI_RX_FIFO_SIZE     2048u
#define WIFI_RX_FIFO_MASK     (WIFI_RX_FIFO_SIZE - 1u)
// Software TX ring. The MSX BIOS sends without ever checking the TX-busy bit
// ("just send, no need to wait response"), and a Z80 store loop produces a byte
// roughly every 11 us against the 11.6 us an 8N1 byte takes at 859372 baud, so
// a sustained send outruns the 32-byte hardware FIFO. Buffering here keeps the
// memory-write handler non-blocking; blocking in it stalls the bus loop and
// overflows the 8-entry PIO write FIFO, which silently drops MSX writes -
// including the 0xFFFF subslot and mapper bank registers.
#define WIFI_TX_FIFO_SIZE     1024u
#define WIFI_TX_FIFO_MASK     (WIFI_TX_FIFO_SIZE - 1u)
#define WIFI_RX_SERVICE_BUDGET 32u
#define WIFI_QUICK_WAIT_US    25000u
#define WIFI_UART_DEFAULT_BAUD 859372u
// The UART RX interrupt must outrank every other core0 interrupt. The audio
// profiles enable the pico_audio_i2s DMA IRQ on core0 as well, and the SDK
// gives every IRQ the same default priority (0x80); a same-priority handler
// cannot be preempted, so the audio DMA handler would mask RX service for its
// whole duration. The hardware FIFO only holds 32 bytes, about 370 us.
#define WIFI_UART_IRQ_PRIORITY 0x40u
#define WIFI_STATUS_RX_READY  0x01u
#define WIFI_STATUS_TX_BUSY   0x02u
#define WIFI_STATUS_RX_FULL   0x04u
#define WIFI_STATUS_QUICK_RX  0x08u
#define WIFI_STATUS_UNDERRUN  0x10u
#define WIFI_STATUS_FREE_BITS 0x80u
#define WIFI_UART_INSTANCE    uart1

#define DATA_BASE_ADDR   0xB900 // Data buffer base address
#define DATA_BUFFER_SIZE (FH_STATUS_TEXT_BASE - DATA_BASE_ADDR) // Data buffer size
#define DATA_MAGIC_0     'P' // Data header magic bytes
#define DATA_MAGIC_1     'V' // Data header magic bytes
#define DATA_MAGIC_2     'E' // Data header magic bytes
#define DATA_MAGIC_3     'X' // Data header magic bytes
#define DATA_VERSION     1 // Data header version
#define DATA_HEADER_SIZE 24 // Data header size in bytes
#define DATA_RECORD_TABLE_ENTRY_SIZE 4 // Size of each record table entry
#define DATA_RECORD_PAYLOAD_SIZE 13 // Minimum size of each record payload
#define TLV_NAME_OFFSET  0x01 // Type-Length-Value: Name offset
#define TLV_MAPPER       0x02 // Type-Length-Value: Mapper
#define TLV_SIZE         0x03 // Type-Length-Value: Size

#define PVC_OPTIONS_MAGIC_0 'P'
#define PVC_OPTIONS_MAGIC_1 'V'
#define PVC_OPTIONS_MAGIC_2 'C'
#define PVC_OPTIONS_MAGIC_3 '1'
#define PVC_OPTIONS_LEGACY_SIZE 6u
#define PVC_OPTIONS_MAPPER_SIZE 7u
#define PVC_OPTIONS_PARTITION_SIZE 8u
#define PVC_OPTIONS_VOLUME_SIZE 9u
#define PVC_OPTIONS_FREQ_SIZE 10u
#define PVC_OPTIONS_CPU_SIZE 11u
// v6: + DSK memory (0 = plain Nextor, 1 = Nextor + 1MB PSRAM mapper).
#define PVC_OPTIONS_DSK_SIZE 12u
// v7: + DSK MegaRAM (0 = none, 1 = 1MB PSRAM MegaRAM in subslot 3).
#define PVC_OPTIONS_SIZE 13u

#define PV_CONFIG_MAGIC_0 'P'
#define PV_CONFIG_MAGIC_1 'V'
#define PV_CONFIG_MAGIC_2 'C'
#define PV_CONFIG_MAGIC_3 'F'
#define PV_CONFIG_SIZE 5u
#define PV_CONFIG_PATH "/PICOVERSE.PVC"
#define PV_DOWNLOAD_DIR_PATH "/PICOVERSE.PVD" // File Hunter download folder (path text), in the root of the browse partition
#define FH_DOWNLOAD_DIR_MAX 96u // Longest download folder path, so the whole save path stays small
#define MKDIR_WATCHDOG_MS 8000u // Longest f_mkdir may take before the Pico reboots instead of hanging the MSX

// Last executed Flash/microSD entry, remembered across power cycles.
#define PV_LAST_MAGIC_0 'P'
#define PV_LAST_MAGIC_1 'V'
#define PV_LAST_MAGIC_2 'L'
#define PV_LAST_MAGIC_3 'S'
#define PV_LAST_VERSION 1u
#define PV_LAST_HEADER_SIZE 8u
#define PV_LAST_PATH "/PICOVERSE.PVL"


// MP3 control registers
#define MP3_CTRL_BASE      0xBFE0 // MP3 control registers base address
#define MP3_CTRL_CMD       (MP3_CTRL_BASE + 0)
#define MP3_CTRL_STATUS    (MP3_CTRL_BASE + 1)
#define MP3_CTRL_INDEX_L   (MP3_CTRL_BASE + 2)
#define MP3_CTRL_INDEX_H   (MP3_CTRL_BASE + 3)
#define MP3_CTRL_ELAPSED_L (MP3_CTRL_BASE + 4)
#define MP3_CTRL_ELAPSED_H (MP3_CTRL_BASE + 5)
#define MP3_CTRL_TOTAL_L   (MP3_CTRL_BASE + 6)
#define MP3_CTRL_TOTAL_H   (MP3_CTRL_BASE + 7)
#define MP3_CTRL_MODE      (MP3_CTRL_BASE + 8)

// MSX protocol command code for MP3 file selection (local to explorer.c)
#define MP3_CMD_SELECT      0x01

typedef struct {
    PIO pio;
    uint sm_read;
    uint sm_write;
    uint offset_read;
    uint offset_write;
} msx_pio_bus_t;

typedef struct {
    PIO pio_read;
    PIO pio_write;
    uint sm_io_read;
    uint sm_io_write;
    uint offset_io_read;
    uint offset_io_write;
} msx_pio_io_bus_t;

static msx_pio_bus_t msx_bus;
static bool msx_bus_programs_loaded = false;
static msx_pio_io_bus_t msx_io_bus;
static bool msx_io_read_program_loaded = false;
static bool msx_io_read_wait_loaded = false;
static bool msx_io_write_program_loaded = false;

typedef struct {
    uint16_t rom_index;
    bool rom_selected;
} menu_select_ctx_t;

typedef struct {
    uint8_t *bank_regs;
} bank8_ctx_t;

typedef struct {
    uint16_t *bank_regs;
} bank16_ctx_t;

typedef struct {
    uint8_t page;
    uint8_t control;
    uint8_t sram_key_5ffe;
    uint8_t sram_key_5fff;
    uint8_t sram[8192];
} fmpac_state_t;

// Game and SYSTEM launchers are mutually exclusive. Keep one SRAM image so
// the menu's MP3/I2S buffer allocations retain their heap headroom.
static fmpac_state_t system_fmpac;
#if EXPLORER_USB_STDIO_DEBUG
static volatile uint32_t fmpac_signature_reads;
static volatile uint32_t fmpac_memory_fm_writes;
static volatile uint32_t fmpac_io_fm_writes;
#endif

// This symbol marks the end of the main program in flash.
// Custom data starts right after it
extern const uint8_t __flash_binary_end[];

// PSRAM-backed buffer to cache ROM data
static uint8_t *rom_sram = NULL;
static uint32_t active_rom_size = 0;
static uint32_t rom_cached_size = 0; // Added for PIO implementation
// Effective cache capacity used by prepare_rom_source(). Some mappers (e.g.
// Manbow2) reduce this so the tail of rom_sram can be repurposed (writable
// flash sector emulation), matching multirom's behaviour.
static uint32_t rom_cache_capacity = CACHE_SIZE;
static uint8_t page_buffer[DATA_BUFFER_SIZE];

// pointer to the custom data. The tool starts the menu ROM on the first flash
// sector boundary after the firmware (so the config area owns whole sectors);
// main() rounds __flash_binary_end up the same way.
#define FLASH_PAYLOAD_ALIGN 4096u
static const uint8_t *flash_rom = (const uint8_t *)&__flash_binary_end;
static const uint8_t *rom_data = (const uint8_t *)&__flash_binary_end;
static bool rom_data_in_ram = false;

static uint8_t wifi_rx_fifo[WIFI_RX_FIFO_SIZE];
static volatile uint16_t wifi_rx_head = 0u;
static volatile uint16_t wifi_rx_tail = 0u;
static volatile uint16_t wifi_rx_count = 0u;
static uint8_t wifi_tx_fifo[WIFI_TX_FIFO_SIZE];
static uint16_t wifi_tx_head = 0u;
static uint16_t wifi_tx_tail = 0u;
static uint16_t wifi_tx_count = 0u;
static uint8_t wifi_f2_state = 0xFFu;
static bool wifi_uart_ready = false;
static uint32_t wifi_uart_baud = WIFI_UART_DEFAULT_BAUD;
static uint32_t wifi_tx_busy_deadline_us = 0u;
static bool wifi_rx_underrun = false;
static volatile bool wifi_rx_overflow = false;

static void debug_trace(const char *fmt, ...)
{
#if EXPLORER_USB_STDIO_DEBUG
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    printf("\r\n");
    fflush(stdout);
#else
    (void)fmt;
#endif
}

static inline void __not_in_flash_func(wifi_reset_fifo)(void)
{
    uint32_t irq_state = save_and_disable_interrupts();
    wifi_rx_head = 0u;
    wifi_rx_tail = 0u;
    wifi_rx_count = 0u;
    wifi_rx_underrun = false;
    wifi_rx_overflow = false;
    restore_interrupts(irq_state);
}

static inline bool __not_in_flash_func(wifi_push_rx_byte_locked)(uint8_t data)
{
    if (wifi_rx_count >= WIFI_RX_FIFO_SIZE) return false;
    wifi_rx_fifo[wifi_rx_head] = data;
    wifi_rx_head = (uint16_t)((wifi_rx_head + 1u) & WIFI_RX_FIFO_MASK);
    ++wifi_rx_count;
    return true;
}

static inline bool __not_in_flash_func(wifi_push_rx_byte)(uint8_t data)
{
    uint32_t irq_state = save_and_disable_interrupts();
    bool pushed = wifi_push_rx_byte_locked(data);
    restore_interrupts(irq_state);
    return pushed;
}

static inline bool __not_in_flash_func(wifi_pop_rx_byte)(uint8_t *data_out)
{
    uint32_t irq_state = save_and_disable_interrupts();
    if (wifi_rx_count == 0u)
    {
        restore_interrupts(irq_state);
        return false;
    }
    *data_out = wifi_rx_fifo[wifi_rx_tail];
    wifi_rx_tail = (uint16_t)((wifi_rx_tail + 1u) & WIFI_RX_FIFO_MASK);
    --wifi_rx_count;
    restore_interrupts(irq_state);
    return true;
}

static inline uint16_t __not_in_flash_func(wifi_rx_count_snapshot)(void)
{
    uint32_t irq_state = save_and_disable_interrupts();
    uint16_t count = wifi_rx_count;
    restore_interrupts(irq_state);
    return count;
}

static inline bool __not_in_flash_func(wifi_hw_tx_busy)(void)
{
    return (uart_get_hw(WIFI_UART_INSTANCE)->fr & UART_UARTFR_BUSY_BITS) != 0u;
}

static inline uint32_t __not_in_flash_func(wifi_uart_frame_time_us)(void)
{
    return (10000000u + (wifi_uart_baud - 1u)) / wifi_uart_baud;
}

// The PL011 latches a sticky overrun flag once the 32-byte RX FIFO fills. It has
// to be cleared or it stays set for the rest of the session, and it is the only
// direct evidence that bytes were lost on the wire rather than in software.
static inline void __not_in_flash_func(wifi_clear_hw_overrun)(void)
{
    if ((uart_get_hw(WIFI_UART_INSTANCE)->rsr & UART_UARTRSR_OE_BITS) != 0u)
    {
        uart_get_hw(WIFI_UART_INSTANCE)->rsr = 0xFu;
        wifi_rx_overflow = true;
    }
}

static inline void __not_in_flash_func(wifi_hw_rx_drain)(void)
{
    uint32_t irq_state = save_and_disable_interrupts();
    while (uart_is_readable(WIFI_UART_INSTANCE))
    {
        (void)uart_getc(WIFI_UART_INSTANCE);
    }
    wifi_clear_hw_overrun();
    wifi_rx_overflow = false;
    restore_interrupts(irq_state);
}

static inline void __not_in_flash_func(wifi_pio_rx_reset)(void)
{
    wifi_hw_rx_drain();
}

static inline bool __not_in_flash_func(wifi_pop_tx_byte)(uint8_t *data_out)
{
    if (wifi_tx_count == 0u) return false;
    *data_out = wifi_tx_fifo[wifi_tx_tail];
    wifi_tx_tail = (uint16_t)((wifi_tx_tail + 1u) & WIFI_TX_FIFO_MASK);
    --wifi_tx_count;
    return true;
}

// Moves as many queued bytes into the hardware FIFO as it will take without
// waiting. Called from the bus-serving loops, so the ring drains continuously
// while the MSX is doing something else.
static inline void __not_in_flash_func(wifi_service_tx)(void)
{
    uint8_t data;
    while (wifi_tx_count != 0u && uart_is_writable(WIFI_UART_INSTANCE))
    {
        (void)wifi_pop_tx_byte(&data);
        uart_get_hw(WIFI_UART_INSTANCE)->dr = data;
        wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();
    }
}

static inline void __not_in_flash_func(wifi_push_tx_byte)(uint8_t data)
{
    // Fast path: nothing queued and the hardware FIFO has room.
    if (wifi_tx_count == 0u && uart_is_writable(WIFI_UART_INSTANCE))
    {
        uart_get_hw(WIFI_UART_INSTANCE)->dr = data;
        wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();
        return;
    }

    wifi_service_tx();

    if (wifi_tx_count >= WIFI_TX_FIFO_SIZE)
    {
        // 1 KB behind the wire already; the only alternative to waiting here is
        // discarding a byte the BIOS believes it sent, which corrupts the
        // UNAPI stream. One byte time is ~11.6 us.
        while (wifi_tx_count >= WIFI_TX_FIFO_SIZE)
            wifi_service_tx();
    }

    wifi_tx_fifo[wifi_tx_head] = data;
    wifi_tx_head = (uint16_t)((wifi_tx_head + 1u) & WIFI_TX_FIFO_MASK);
    ++wifi_tx_count;
    wifi_service_tx();
}

static inline void __not_in_flash_func(wifi_pio_tx_reset)(void)
{
    while (wifi_tx_count != 0u)
        wifi_service_tx();
    while (wifi_hw_tx_busy()) { }
    wifi_tx_busy_deadline_us = 0u;
}

static inline void __not_in_flash_func(wifi_service_rx)(void)
{
    uint16_t budget = WIFI_RX_SERVICE_BUDGET;
    uint32_t irq_state;

    if (!wifi_uart_ready) return;
    irq_state = save_and_disable_interrupts();
    while (budget-- != 0u && uart_is_readable(WIFI_UART_INSTANCE))
    {
        // Keep emptying the hardware FIFO even when the software ring is full.
        // Leaving bytes behind only converts a software drop into a hardware
        // overrun, which also corrupts the byte that follows it.
        if (!wifi_push_rx_byte_locked((uint8_t)uart_getc(WIFI_UART_INSTANCE)))
            wifi_rx_overflow = true;
    }
    wifi_clear_hw_overrun();
    restore_interrupts(irq_state);
}

// Single entry point for the bus-serving loops: keeps both directions moving.
static inline void __not_in_flash_func(wifi_service)(void)
{
    if (!wifi_uart_ready) return;
    wifi_service_rx();
    wifi_service_tx();
}

static void __not_in_flash_func(wifi_uart_rx_irq)(void)
{
    while (uart_is_readable(WIFI_UART_INSTANCE))
    {
        uint8_t data = (uint8_t)uart_getc(WIFI_UART_INSTANCE);
        if (!wifi_push_rx_byte_locked(data))
            wifi_rx_overflow = true;
    }
    wifi_clear_hw_overrun();
}

static inline void __not_in_flash_func(wifi_uart_init_once)(void)
{
    if (wifi_uart_ready) return;

    (void)uart_init(WIFI_UART_INSTANCE, wifi_uart_baud);
    gpio_set_function(PIN_ESP_UART_TX, GPIO_FUNC_UART_AUX);
    gpio_set_function(PIN_ESP_UART_RX, GPIO_FUNC_UART_AUX);
    uart_set_format(WIFI_UART_INSTANCE, 8, 1, UART_PARITY_NONE);
    uart_set_hw_flow(WIFI_UART_INSTANCE, false, false);
    uart_set_fifo_enabled(WIFI_UART_INSTANCE, true);

    wifi_hw_rx_drain();
    wifi_f2_state = 0xFFu;
    wifi_reset_fifo();
    wifi_tx_head = 0u;
    wifi_tx_tail = 0u;
    wifi_tx_count = 0u;
    wifi_tx_busy_deadline_us = 0u;
    wifi_uart_ready = true;

    int uart_irq = (WIFI_UART_INSTANCE == uart0) ? UART0_IRQ : UART1_IRQ;
    irq_set_exclusive_handler(uart_irq, wifi_uart_rx_irq);
    irq_set_priority(uart_irq, WIFI_UART_IRQ_PRIORITY);
    irq_set_enabled(uart_irq, true);
    uart_set_irq_enables(WIFI_UART_INSTANCE, true, false);
}

static inline void __not_in_flash_func(wifi_handle_cmd_write)(uint8_t cmd)
{
    wifi_uart_init_once();
    if (cmd == 20u)
    {
        wifi_reset_fifo();
        wifi_pio_tx_reset();
        wifi_pio_rx_reset();
    }
}

static inline uint8_t __not_in_flash_func(wifi_status_read)(void)
{
    wifi_uart_init_once();
    wifi_service();
    // SymbOS probes bits 7 and 3 before sending any ESP commands.
    uint8_t status = WIFI_STATUS_QUICK_RX | WIFI_STATUS_FREE_BITS;
    uint16_t rx_count = wifi_rx_count_snapshot();
    if (rx_count != 0u) status |= WIFI_STATUS_RX_READY;
    if (rx_count >= WIFI_RX_FIFO_SIZE) status |= WIFI_STATUS_RX_FULL;
    if (wifi_tx_count != 0u || wifi_hw_tx_busy() || !uart_is_writable(WIFI_UART_INSTANCE) ||
        (int32_t)(time_us_32() - wifi_tx_busy_deadline_us) < 0)
    {
        status |= WIFI_STATUS_TX_BUSY;
    }
    if (wifi_rx_underrun || wifi_rx_overflow)
    {
        status |= WIFI_STATUS_UNDERRUN;
        wifi_rx_underrun = false;
        wifi_rx_overflow = false;
    }
    return status;
}

static inline uint8_t __not_in_flash_func(wifi_data_read)(void)
{
    wifi_uart_init_once();

    uint8_t data;
    wifi_service();
    if (wifi_pop_rx_byte(&data)) return data;

    uint32_t deadline = time_us_32() + WIFI_QUICK_WAIT_US;
    while ((int32_t)(time_us_32() - deadline) < 0)
    {
        wifi_service();
        if (wifi_pop_rx_byte(&data)) return data;
    }

    wifi_rx_underrun = true;
    return 0xFFu;
}

static inline bool __not_in_flash_func(wifi_handle_mem_write)(uint16_t addr, uint8_t data)
{
    if (addr == WIFI_MEM_F2_ADDR) { wifi_f2_state = data; return true; }
    if (addr == WIFI_MEM_CMD_ADDR) { wifi_handle_cmd_write(data); return true; }
    if (addr == WIFI_MEM_DATA_ADDR)
    {
        wifi_uart_init_once();
        wifi_push_tx_byte(data);
        return true;
    }
    return false;
}

static inline uint8_t __not_in_flash_func(wifi_handle_mem_read)(const uint8_t *wifi_rom_base, uint32_t wifi_rom_size, uint16_t addr)
{
    if (addr == WIFI_MEM_F2_ADDR) return wifi_f2_state;
    if (addr == WIFI_MEM_CMD_ADDR) return wifi_data_read();
    if (addr == WIFI_MEM_DATA_ADDR) return wifi_status_read();
    if (addr >= 0x4000u && addr <= 0x7FFFu)
    {
        uint32_t rel = (uint32_t)(addr - 0x4000u);
        if (rel < wifi_rom_size) return wifi_rom_base[rel];
    }
    return 0xFFu;
}

// External PSRAM region used to buffer SD-loaded ROMs. Defined later
// alongside the PSRAM bring-up code; declared here for use by earlier
// functions such as load_rom_from_sd().
static psram_region_t sd_rom_region;
static psram_region_t rom_cache_region;
static psram_region_t mapper_region;
static psram_region_t c2_rom_region;
static psram_region_t megaram_region;
static psram_region_t flash_region;
static psram_region_t mp3_buffer_region;
static psram_region_t fh_list_region;
static bool psram_bring_up_once(void);
static bool psram_prepare_mp3_buffer(void);

uint8_t ctr_val = 0xFF;    
BYTE const pdrv = 0;  // Physical drive number
DSTATUS ds = 1; // Disk status (1 = not initialized)

// Structure to represent a ROM record
// The ROM record will contain the name of the ROM, the mapper code, the size of the ROM and the offset in the flash memory
// Name: ROM_NAME_MAX bytes
// Mapper: 1 byte
// Size: 4 bytes
// Offset: 4 bytes
typedef struct {
    char Name[ROM_NAME_MAX];
    unsigned char Mapper;
    unsigned long Size;
    unsigned long Offset;
} ROMRecord;

ROMRecord records[MAX_ROM_RECORDS] __attribute__((aligned(8))); // Retired as PicoAmp ROM/stack storage after launch
_Static_assert(sizeof(records) >= PICOAMP_ROM_SIZE + PICOAMP_STACK_SIZE + PICOAMP_ESP_RX_SIZE, "PicoAmp launch workspace");

#define SD_PATH_MAX        256
#define SD_PATH_BUFFER_SIZE 19000
#define MIN_ROM_SIZE       8192
#define MAX_ROM_SIZE       MAPPER_DETECT_MAX_ROM_SIZE
#define SD_ROM_MAX_SIZE    (4u * 1024u * 1024u) // PSRAM region capacity for SD-loaded ROMs
#define SD_BROWSE_PARTITION_MAX 20u
#define MP3_PSRAM_BUFFER_SIZE 65536u
#define MAPPER_SUNRISE_USB        10
#define MAPPER_SUNRISE_MAPPER_USB 11
#define MAPPER_SYSTEM             MAPPER_SUNRISE_USB
#define MAPPER_SUNRISE_SD         15
#define MAPPER_SUNRISE_MAPPER_SD  16
#define MAPPER_C2_SD              17
#define MAPPER_C2_USB             18
#define MAPPER_MEGARAM_SD         19
#define MAPPER_MEGARAM_USB        20
#define MAPPER_MEGARAM            21
#define MAPPER_ASCII16X_FR        22
#define MAPPER_PICOAMP           24
// SD-only .DSK disk image, booted through the hidden Nextor kernel. It sits
// past MAPPER_DESCRIPTIONS on purpose: it is never a filename tag or override.
#define MAPPER_DSK                23
// A .DSK is one or more standard floppies joined together (360KB: 1DD, 720KB:
// 2DD), so its size is always a multiple of 360KB. Several disks boot in Nextor
// disk emulation mode with number-key swapping. The generated header sectors
// sit in front of the file in the PSRAM staging region.
#define DSK_SIZE_360K             (360u * 1024u)
#define DSK_HEADER_BYTES          (SUNRISE_DSK_HEADER_SECTORS * SUNRISE_DSK_SECTOR_SIZE)

// Indexed by mapper number - 1. Entries 15-21 are reserved for the system
// (Nextor/Sunrise/C2/MegaRAM) ROMs, which are never user selectable, so they
// are held by "SYSTEM" placeholders that the tag matcher and the menu skip.
static const char *MAPPER_DESCRIPTIONS[] = {
    "PLA-16", "PLA-32", "KonSCC", "PLN-48", "ASC-08",
    "ASC-16", "Konami", "NEO-8", "NEO-16", "SYSTEM",
    "SYSTEM", "ASC16X", "PLN-64", "MANBW2",
    "SYSTEM", "SYSTEM", "SYSTEM", "SYSTEM", "SYSTEM",
    "SYSTEM", "SYSTEM", "ASC16X-FR"
};

#define MAPPER_DESCRIPTION_COUNT (sizeof(MAPPER_DESCRIPTIONS) / sizeof(MAPPER_DESCRIPTIONS[0]))

// True for the reserved slots that must never be produced by a filename tag
// or offered as a user override.
static bool mapper_tag_is_placeholder(const char *tag)
{
    return tag == NULL || tag[0] == '\0' ||
           (tag[0] == 'S' && tag[1] == 'Y' && tag[2] == 'S' && tag[3] == 'T' &&
            tag[4] == 'E' && tag[5] == 'M' && tag[6] == '\0');
}

static char sd_path_buffer[SD_PATH_BUFFER_SIZE];
static uint16_t sd_path_offsets[MAX_ROM_RECORDS];
static uint16_t sd_path_buffer_used = 0;
static uint16_t sd_record_count = 0;
static bool sd_mounted = false;
static uint8_t sd_mounted_partition = 0;
static uint8_t sd_browse_partition = 0;
static bool sd_config_loaded = false;
static sd_card_t *sd_card = NULL;
// Bumped by every microSD transfer and published at CTRL_DISK_ACT so the MSX
// menu can blink the keyboard CAPS LED while the card is being accessed.
volatile uint8_t sd_activity_counter = 0;
static uint16_t total_record_count = 0;
static uint16_t full_record_count = 0;
static uint8_t current_page = 0;
static uint16_t filtered_indices[MAX_ROM_RECORDS];
static char filter_query[CTRL_QUERY_SIZE];
static volatile uint8_t ctrl_cmd_state = 0;
static volatile uint8_t ctrl_mapper_value = 0;
static volatile uint8_t ctrl_ack_value = 0;
static uint16_t match_index = 0xFFFF;
static ROMRecord flash_records[MAX_FLASH_RECORDS];
static uint16_t flash_record_count = 0;
// Config-area slot each flash_records[] entry was read from, and the number of
// slots consumed so far (live + deleted). Slots are append-only: deleting an
// entry only clears its first name byte, so neither operation needs an erase.
static uint8_t flash_record_slot[MAX_FLASH_RECORDS];
static uint16_t flash_slots_used = 0;
static uint16_t flash_free_kb = 0;
static uint16_t flash_largest_kb = 0;
static char sd_current_path[SD_PATH_MAX] = "/";
// File marked with M, waiting to be moved into the directory being browsed.
// It is only valid on the browse partition it was marked on.
static char move_src_path[SD_PATH_MAX];
static bool move_src_valid = false;
// Folder File Hunter saves downloads in (PV_DOWNLOAD_DIR_PATH, read lazily once
// the card is mounted); "/" is the root of the browse partition.
static char fh_download_dir[FH_DOWNLOAD_DIR_MAX + 1u] = "/";
static bool fh_download_dir_loaded = false;
static uint8_t browse_source_mode = SOURCE_MODE_FLASH;
// Last executed entry: source, full microSD path (or flash display name) and the
// folder it lives in, so the menu can reopen on it after a power cycle.
static uint8_t last_selection_source = 0;
static char last_selection_path[SD_PATH_MAX];
static char last_selection_dir[SD_PATH_MAX] = "/";
static bool last_selection_restore_pending = false;
static uint8_t ctrl_status_value = CTRL_MAGIC;
static volatile bool refresh_requested = false;
static volatile bool refresh_in_progress = false;
static bool refresh_worker_started = false;
static volatile bool detect_mapper_pending = false;

// Chunked directory scan state machine (yields back to MP3 loop between chunks)
#define REFRESH_CHUNK_SIZE 8
typedef enum {
    REFRESH_IDLE = 0,
    REFRESH_INIT,
    REFRESH_SCAN_FOLDERS,
    REFRESH_SORT_FOLDERS,
    REFRESH_SCAN_FILES,
    REFRESH_FINALIZE
} refresh_state_t;
static refresh_state_t refresh_state = REFRESH_IDLE;
static DIR refresh_dir;
static uint16_t refresh_record_index = 0;
static uint16_t refresh_folder_count = 0;
static bool refresh_has_parent = false;
static volatile uint16_t detect_mapper_index = 0;
static volatile uint16_t mp3_selected_index = 0;
static volatile bool mp3_pending_select = false;
static volatile uint16_t mp3_pending_index = 0;
static volatile uint8_t mp3_pending_cmd = 0;
static volatile uint8_t mp3_play_mode = MP3_PLAY_MODE_SINGLE;
static uint16_t mp3_playing_filtered_index = 0xFFFF;
static volatile uint8_t ctrl_audio_selection = AUDIO_PROFILE_NONE;
static volatile uint8_t ctrl_wifi_support = 0; // 0=disabled, 1=enabled for Sunrise Nextor launches
static volatile uint8_t ctrl_megaram = 0; // .DSK only: 0=none, 1=add a 1MB MegaRAM
static volatile uint8_t ctrl_psg_emulation = 0; // 0=disabled, 1=primary PSG over I2S
static volatile uint8_t ctrl_wavegame_rom = 0; // 0=normal ROM, 1=WAVEGAME sidecars detected
static volatile uint8_t ctrl_sd_partition = 0; // 0=auto/default, 1-4=MBR primary, 5=whole disk
static volatile uint8_t ctrl_audio_volume = AUDIO_VOLUME_DEFAULT; // per-ROM audio volume percent
static volatile uint8_t ctrl_vdp_frequency = VDP_FREQ_DEFAULT; // per-ROM VDP 50/60Hz option (0=default,1=60,2=50)
static volatile uint8_t vdp_freq_launch = VDP_FREQ_DEFAULT; // 50/60Hz to inject into the game ROM or DSK kernel INIT
static volatile uint8_t ctrl_cpu_mode = CPU_MODE_DEFAULT; // per-ROM CPU speed option (0=default,1=turbo,2=R800)
static volatile uint8_t cpu_mode_launch = CPU_MODE_DEFAULT; // CPU speed to inject into the launched game's INIT (regular game mappers only)
static uint8_t ctrl_sd_partition_info[CTRL_SD_PARTITION_INFO_SIZE];
static char pico_chip_id[CTRL_CHIP_ID_SIZE] = "0000000000000000";
static bool wavegame_active = false;
static bool wavegame_psg_mirror_active = false;
static char wavegame_dir[SD_PATH_MAX];
static bool wavegame_effect_next = false;       // 0xD1 prefix: the next command targets the effects stream
static int8_t wavegame_defer_stream = -1;        // stream whose next command waits for the current one to end
static bool wavegame_deferred_valid[2];
static uint8_t wavegame_deferred_data[2];
static uint8_t wavegame_detect_step = 0;         // WaveGame V2 handshake: 0 idle, 1 signature, 2 version, 3 status
static uint8_t fh_page_index = 0;
static uint8_t fh_status = FH_STATUS_READY;
static uint8_t fh_result = 0;
static uint16_t fh_progress_percent = 0;
static uint8_t fh_query[FH_QUERY_SIZE];
static uint16_t fh_selected_index = 0;
static char fh_wifi_status_text[FH_STATUS_TEXT_SIZE];
static uint8_t fh_tcp_last_error = 0;
static uint8_t fh_active_type = FH_TYPE_ROM;   // Catalog type of the loaded listing (ROM or DSK)
static FIL fh_download_file;
static FILINFO fh_download_timestamp;
static volatile bool fh_menu_window_active = false;
static volatile bool fh_service_menu_window = false;

typedef struct {
    char name[ROM_NAME_MAX + 1];
    uint16_t size_kb;
} fh_catalog_record_t;

static fh_catalog_record_t fh_catalog[FH_MAX_RESULTS];
static uint16_t fh_catalog_count = 0;
static bool fh_catalog_loaded = false;
static bool fh_catalog_message = false;
static uint8_t fh_tcp_buffer[FH_HTTP_CHUNK_SIZE + 2u];
static char fh_active_query[FH_QUERY_SIZE];

// ESP-01 link monitor -------------------------------------------------------
// The MSX File Hunter screen shows a Network Online/Offline indicator. All of
// the decision making happens on this side so the MSX only reads one byte
// (CTRL_NET_STATUS) instead of interpreting ESP-01 answers by itself.
#define ESP_STATION_CONNECTING   1u        // wifi_station_get_connect_status() values
#define ESP_STATION_GOT_IP       5u        // reported by the ESP-01 UNAPI firmware
#define ESP_PROBE_TIMEOUT_US     250000u   // per attempt; the ESP answers 'g' within a few ms
#define ESP_PROBE_ATTEMPTS       3u        // retries recover from a desynchronized ESP parser
#define ESP_PARSER_RESET_US      300000u   // ESP-01 RX parser drops partial frames after 250 ms
#define ESP_PROBE_QUIET_US       3000u     // UART must be idle before the probe is sent
#define ESP_PROBE_QUIET_MAX_US   50000u    // bound on the pre-probe drain
#define ESP_CONNECTING_WAIT_US   3000000u  // keep polling while the ESP is still joining an AP
#define ESP_CACHE_PRESENT_US     3000000u  // re-probe interval while the module answers
#define ESP_CACHE_ABSENT_US      30000000u // back-off when no module answered at all
#define ESP_TRAFFIC_STICKY_US    10000000u // recent transfer keeps the link reported as online

static volatile uint8_t esp_net_status = NET_STATUS_OFFLINE;
static bool esp_link_probed = false;
static bool esp_link_module_present = false;
static uint32_t esp_link_checked_us = 0;
static bool esp_link_traffic_valid = false;
static uint32_t esp_link_traffic_us = 0;
static char esp_link_ssid[33];

// Stores the outcome of a link check. "answered" means the module replied at
// all (used to pick the re-probe interval), "online" that it is joined to an
// access point. A transfer that completed moments ago outranks a status query
// the module was too busy to answer, which keeps the indicator from flapping.
static void esp_link_store(bool answered, bool online)
{
    if (!online && esp_link_traffic_valid &&
        (uint32_t)(time_us_32() - esp_link_traffic_us) < ESP_TRAFFIC_STICKY_US)
    {
        online = true;
    }
    esp_link_module_present = answered || online;
    esp_net_status = online ? NET_STATUS_ONLINE : NET_STATUS_OFFLINE;
    esp_link_probed = true;
    esp_link_checked_us = time_us_32();
}

// A completed HTTP transfer proves the link far better than any status query.
static void esp_link_note_traffic(void)
{
    esp_link_traffic_valid = true;
    esp_link_traffic_us = time_us_32();
    esp_link_store(true, true);
}

// SCC emulation state + I2S audio
//
// SCC output headroom: a channel peaks at volume(15) * wave(-128) = -1920, so
// all five channels together span +/-9600.  The old 4x shift mapped that to
// +/-38400 and hard-clipped everything above 32767, which turned a sustained
// loud chord into continuous buzz.  9600 * 109/32 = 32700 instead fills the
// output range exactly without the SCC ever clipping on its own.
#define SCC_GAIN_NUM   109
#define SCC_GAIN_SHIFT 5
#define SCC_AUDIO_BUFFER_SAMPLES 256
static SCC scc_instance;
static struct audio_buffer_pool *scc_audio_pool;
static bool scc_audio_started = false;
static struct audio_buffer_pool *rom_audio_handoff_pool;

#if EXPLORER_AUDIO_TRACE
// Route every SCC register write in this file through the tracer.  The wrapper
// is defined before the macro so the call below still reaches the real
// emulator entry point rather than recursing into itself.
static inline void __not_in_flash_func(scc_write_traced)(SCC *scc, uint32_t adr, uint32_t val)
{
    atrace_note_scc_write((uint16_t)adr, (uint8_t)val);
    SCC_write(scc, adr, val);
}
#define SCC_write(scc, adr, val) scc_write_traced((scc), (adr), (val))
#endif

static union {
    PSG ay;
    struct {
        sn76489_t chip;
        sn76489_bus_t bus;
    } sn;
} secondary_psg;
_Static_assert(sizeof(secondary_psg) == sizeof(PSG), "Secondary audio must not grow the AY state allocation");
#define psg_instance secondary_psg.ay
#define sn_chip secondary_psg.sn.chip
#define sn_bus secondary_psg.sn.bus

static bool sn_audio_selected(void)
{
    return ctrl_audio_selection == AUDIO_PROFILE_SN76489_FRANKY;
}

// Profiles that answer I/O reads themselves and therefore need /WAIT held on
// every I/O read cycle (the SN76489 discovery reads, the OPL4 ports, the
// Makoto status port and the MSX-AUDIO ports).
static bool io_wait_reads_selected(void)
{
    return ctrl_audio_selection == AUDIO_PROFILE_SN76489_FRANKY ||
           ctrl_audio_selection == AUDIO_PROFILE_OPL4_22K ||
           ctrl_audio_selection == AUDIO_PROFILE_MAKOTO_OPNA ||
           ctrl_audio_selection == AUDIO_PROFILE_MSX_AUDIO;
}

static spin_lock_t *dual_psg_lock = NULL;
static struct audio_buffer_pool *dual_psg_audio_pool;
static bool dual_psg_ready = false;
static bool dual_psg_audio_started = false;
static bool dual_psg_core1_services_io = true;

static PSG main_psg_instance;
static spin_lock_t *main_psg_lock = NULL;
static struct audio_buffer_pool *main_psg_audio_pool;
static bool main_psg_ready = false;
static bool main_psg_audio_started = false;
static bool main_psg_core1_services_io = true;

// Lock-free single-producer/single-consumer ring used when core0 owns the MSX
// I/O write FIFO (Sunrise mapper mode). core0 pushes primary-PSG port writes
// here without taking main_psg_lock so it can never stall and drop the mapper
// segment-register writes (0xFC-0xFF) that share the lossy I/O capture FIFO.
// core1 drains the ring and applies the PSG writes while producing audio.
#define MAIN_PSG_WRITE_RING_SIZE 128u
#define MAIN_PSG_WRITE_RING_MASK (MAIN_PSG_WRITE_RING_SIZE - 1u)
static volatile uint16_t main_psg_write_ring[MAIN_PSG_WRITE_RING_SIZE];
static volatile uint16_t main_psg_write_stamp[MAIN_PSG_WRITE_RING_SIZE]; // time_us_32() & 0xFFFF at capture
static volatile uint32_t main_psg_write_ring_head; // written by producer (core0)
static volatile uint32_t main_psg_write_ring_tail; // written by consumer (core1)

// Volume-register digitized sound (e.g. Snake It's speech) toggles a volume
// register every ~50-300 us. Core 1 renders audio in bursts far faster than
// real time, so applying the writes at render time collapses a whole buffer of
// them onto one state. While such a stream is detected the writes are applied
// against a virtual clock that follows the rendered samples and trails real time
// by MAIN_PSG_PCM_LAG_US, which restores their original spacing. Ordinary music
// keeps the immediate path, with no added latency.
#define MAIN_PSG_PCM_LAG_US        8000u
#define MAIN_PSG_PCM_MIN_LAG_US    (-3000)
#define MAIN_PSG_PCM_MAX_LAG_US    20000
#define MAIN_PSG_PCM_GAP_US        1500u
#define MAIN_PSG_PCM_DETECT_WRITES 12u
#define MAIN_PSG_PCM_IDLE_US       40000u
static volatile bool main_psg_pcm_detected;     // producer: sustained volume-register writes seen
static volatile uint32_t main_psg_pcm_last_us;  // producer: time of the last volume-register write
static uint8_t main_psg_pcm_score;              // producer
static uint8_t main_psg_reg_latch;              // producer: register selected through port 0xA0
static bool main_psg_pcm_paced;                 // consumer: writes are timed against main_psg_pcm_v
static uint32_t main_psg_pcm_v;                 // consumer: virtual time in us
static uint32_t main_psg_pcm_frac;              // consumer: Q16 fraction of main_psg_pcm_v
static uint32_t main_psg_pcm_step;              // consumer: Q16 microseconds per sample
static uint32_t main_psg_pcm_step_rate;

// Same decoupling for the secondary (Dual PSG) and MSX-MUSIC (YM2413) audio
// register writes: in Sunrise mapper mode core0 must never block on an audio
// spinlock while it owns the lossy MSX I/O write FIFO, otherwise queued mapper
// segment writes (0xFC-0xFF) get dropped. core0 enqueues these chip writes and
// core1 applies them next to audio generation.
#define DUAL_PSG_WRITE_RING_SIZE 256u
#define DUAL_PSG_WRITE_RING_MASK (DUAL_PSG_WRITE_RING_SIZE - 1u)
static volatile uint16_t dual_psg_write_ring[DUAL_PSG_WRITE_RING_SIZE];
static volatile uint32_t dual_psg_write_ring_head; // written by producer (core0)
static volatile uint32_t dual_psg_write_ring_tail; // written by consumer (core1)

#define MSX_MUSIC_WRITE_RING_SIZE 256u
#define MSX_MUSIC_WRITE_RING_MASK (MSX_MUSIC_WRITE_RING_SIZE - 1u)
static volatile uint16_t msx_music_write_ring[MSX_MUSIC_WRITE_RING_SIZE];
static volatile uint32_t msx_music_write_ring_head; // written by producer (core0)
static volatile uint32_t msx_music_write_ring_tail; // written by consumer (core1)

typedef enum {
    SYSTEM_AUDIO_PROFILE_NONE = 0,
    SYSTEM_AUDIO_PROFILE_MAIN_PSG,
    SYSTEM_AUDIO_PROFILE_DUAL_PSG,
    SYSTEM_AUDIO_PROFILE_MSX_MUSIC,
    SYSTEM_AUDIO_PROFILE_YM2151_SFG05,
    SYSTEM_AUDIO_PROFILE_YM2151_SFG01,
    SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL,
    SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL,
    SYSTEM_AUDIO_PROFILE_MAKOTO,
    SYSTEM_AUDIO_PROFILE_OPL4,
    SYSTEM_AUDIO_PROFILE_MSX_AUDIO,
} system_audio_profile_t;

static system_audio_profile_t system_audio_profile = SYSTEM_AUDIO_PROFILE_NONE;

static OPLL *msx_music_instance = NULL;
static spin_lock_t *msx_music_lock = NULL;
static struct audio_buffer_pool *msx_music_audio_pool;
static bool msx_music_ready = false;
static bool msx_music_audio_started = false;
static bool msx_music_core1_services_io = true;
#if EXPLORER_AUDIO_TRACE || EXPLORER_USB_STDIO_DEBUG
static void audio_trace_dump_opll_state(void);
#endif

typedef enum {
    YM2151_SFG05 = 0,
    YM2151_SFG01 = 1,
} ym2151_sfg_variant_t;

static opm_t ym2151_instance;
static spin_lock_t *ym2151_lock = NULL;
static struct audio_buffer_pool *ym2151_audio_pool;
static bool ym2151_ready = false;
static bool ym2151_audio_started = false;
static uint32_t ym2151_clock_hz = YM2151_CLOCK;
static uint32_t ym2151_clock_accum = 0;
static int32_t ym2151_last_output[2] = {0, 0};
static volatile uint8_t ym2151_status_latch = 0;
static uint8_t ym2151_address_latch = 0;
static uint8_t ym2151_write_queue_reg[YM2151_WRITE_QUEUE_SIZE];
static uint8_t ym2151_write_queue_data[YM2151_WRITE_QUEUE_SIZE];
static uint16_t ym2151_write_queue_head = 0;
static uint16_t ym2151_write_queue_tail = 0;
static bool ym2151_write_queue_overflow = false;
static uint8_t ym2151_irq_vector = 0xFFu;
static uint8_t ym2151_midi_irq_vector = 0xFFu;
static uint8_t ym2151_midi_status = 0x03u;

static void msx_music_init(void);
static void msx_music_audio_init(void);
static inline void __not_in_flash_func(msx_music_write_io)(uint8_t port, uint8_t data);
static void i2s_audio_init_scc(void);
static void scc_audio_init_for_type(uint32_t scc_type);
static inline void __not_in_flash_func(scc_audio_service_buffer)(void);
static inline void __not_in_flash_func(msx_music_service_io)(void);
static inline void __not_in_flash_func(msx_music_write_stereo_sample)(int16_t *samples, int index);
static inline void msx_music_reset_filters(void);
static inline void __not_in_flash_func(msx_music_audio_service_buffer)(void);
static void ym2151_init(ym2151_sfg_variant_t variant);
static void ym2151_audio_init(void);
static inline void __not_in_flash_func(ym2151_audio_service_buffer)(bool service_psg_io);
static void start_ym2151_audio_output(void);
static void __attribute__((noinline)) makoto_init(bool core1_services_io);
static bool makoto_handle_io_write(uint8_t port, uint8_t data);
static bool makoto_handle_io_read(uint8_t port, uint8_t *data);
static void makoto_audio_service_buffer(void);
static bool __attribute__((noinline)) opl4_start(bool core1_owns_io);
static bool opl4_handle_io_write(uint8_t port, uint8_t data);
static bool opl4_handle_io_read(uint8_t port, uint8_t *data);
static void __attribute__((noinline)) opl4_audio_service_buffer(void);
static bool __attribute__((noinline)) msxaudio_start(bool core1_owns_io);
static bool msxaudio_handle_io_write(uint8_t port, uint8_t data);
static bool msxaudio_handle_io_read(uint8_t port, uint8_t *data);
static void __attribute__((noinline)) msxaudio_audio_service_buffer(void);
static inline bool __not_in_flash_func(pio_try_get_io_write)(uint16_t *addr_out, uint8_t *data_out);
static inline bool __not_in_flash_func(pio_try_get_io_read)(uint16_t *addr_out);
static inline void __not_in_flash_func(io_read_respond)(bool in_window, uint8_t data);
static inline bool __not_in_flash_func(external_scc_read)(uint16_t addr, uint8_t *data);
static inline bool __not_in_flash_func(megaram_scc_audio_selected)(void);
static inline uint32_t __not_in_flash_func(megaram_scc_type_selected)(void);
static inline bool __not_in_flash_func(megaram_scc_write)(uint16_t addr, uint8_t data);
static inline bool __not_in_flash_func(megaram_scc_read)(uint16_t addr, uint8_t *data);
static inline void __not_in_flash_func(sfg_write)(uint16_t addr, uint8_t data);
static inline bool __not_in_flash_func(sfg_read)(const uint8_t *bios_base, uint16_t addr, uint8_t *data);
// Expanded-slot "BIOS" subslot shared by the SFG and MSX-AUDIO profiles: the
// loops that host it call these two, which pick the device by msxaudio_bios_slot.
static bool msxaudio_bios_slot;
static void __no_inline_not_in_flash_func(bios_slot_write)(uint16_t addr, uint8_t data);
static bool __no_inline_not_in_flash_func(bios_slot_read)(const uint8_t *sfg_bios_base, uint16_t addr, uint8_t *data);

static void prepare_rom_audio_handoff_pool(void)
{
    struct audio_buffer_pool *pool = rom_audio_handoff_pool;
    if (!pool)
        return;

    // Core 1 has stopped and /WAIT is held. Keep the I2S connection, but
    // discard queued music and compact only producer buffers we can acquire.
    // A buffer retained by the copying connection must remain untouched.
    audio_i2s_set_enabled(false);
    struct audio_buffer *buffer;
    while ((buffer = get_full_audio_buffer(pool, false)) != NULL)
    {
        buffer->sample_count = 0;
        queue_free_audio_buffer(pool, buffer);
    }

    struct audio_buffer *pending = NULL;
    uint32_t released = 0;
    while ((buffer = get_free_audio_buffer(pool, false)) != NULL)
    {
        released += buffer->buffer->size;
        free(buffer->buffer->bytes);
        free(buffer->buffer);
        buffer->buffer = NULL;
        buffer->sample_count = 0;
        buffer->next = pending;
        pending = buffer;
    }

    // Free all acquired payloads first so the allocator can coalesce a region
    // large enough for OPLL, rather than leaving one hole per MP3 buffer.
    uint32_t retained = 0;
    while (pending)
    {
        buffer = pending;
        pending = buffer->next;
        buffer->next = NULL;
        size_t bytes = SCC_AUDIO_BUFFER_SAMPLES * buffer->format->sample_stride;
        buffer->buffer = pico_buffer_alloc(bytes);
        if (!buffer->buffer)
            panic("Audio handoff: cannot allocate game buffer");
        buffer->max_sample_count = SCC_AUDIO_BUFFER_SAMPLES;
        retained += bytes;
        queue_free_audio_buffer(pool, buffer);
    }
    debug_trace("DBG compact_pool released=%lu retained=%lu",
                (unsigned long)released, (unsigned long)retained);
    // The selected renderer re-enables I2S when it claims the pool.
}

static struct audio_buffer_pool *claim_rom_audio_handoff_pool(void)
{
    struct audio_buffer_pool *pool = rom_audio_handoff_pool;
    rom_audio_handoff_pool = NULL;
    debug_trace("DBG claim_pool pool=%p", (void *)pool);
    if (pool)
    {
        debug_trace("DBG claim_pool i2s off/on");
        audio_i2s_set_enabled(false);
        audio_i2s_set_enabled(true);
        gpio_put(I2S_MUTE_PIN, 0);
    }
    return pool;
}

typedef enum {
    AUDIO_MODE_NONE = 0,
    AUDIO_MODE_SCC,
    AUDIO_MODE_SCC_PLUS,
    AUDIO_MODE_SCC_EXTERNAL,
    AUDIO_MODE_SCC_PLUS_EXTERNAL,
    AUDIO_MODE_MEGARAM_SCC,
    AUDIO_MODE_MEGARAM_SCC_PLUS,
    AUDIO_MODE_DUAL_PSG,
    AUDIO_MODE_MSX_MUSIC,
    AUDIO_MODE_YM2151_SFG05,
    AUDIO_MODE_YM2151_SFG01,
    AUDIO_MODE_SN76489_FRANKY,
    AUDIO_MODE_OPL4_22K,
    AUDIO_MODE_MAKOTO_OPNA,
    AUDIO_MODE_MSX_AUDIO,
} audio_mode_t;

static const char *EXCLUDED_SD_FOLDERS[] = {
    "System Volume Information"
};
static const size_t EXCLUDED_SD_FOLDER_COUNT = sizeof(EXCLUDED_SD_FOLDERS) / sizeof(EXCLUDED_SD_FOLDERS[0]);

static void write_u32_le(uint8_t *ptr, uint32_t value);
static void write_u16_le(uint8_t *ptr, uint16_t value);
static void build_page_buffer(uint8_t page_index);
static void refresh_records_for_current_path(void);
static bool sd_prepare_card(void);
static bool sd_mount_card(void);
static void sd_unmount_card(void);
static void cancel_refresh_work(void);
static void process_cycle_sd_partition_request(void);
static void process_delete_sd_file_request(void);
static void process_detect_mapper_request(uint16_t filtered_index);
static void quiesce_mp3_core1_before_sd_work(void);

static bool is_system_mapper(uint8_t mapper) {
    return mapper == MAPPER_SUNRISE_USB ||
           mapper == MAPPER_SUNRISE_MAPPER_USB ||
           mapper == MAPPER_SUNRISE_SD ||
           mapper == MAPPER_SUNRISE_MAPPER_SD ||
           mapper == MAPPER_C2_SD ||
           mapper == MAPPER_C2_USB ||
           mapper == MAPPER_MEGARAM_SD ||
           mapper == MAPPER_MEGARAM_USB ||
           mapper == MAPPER_MEGARAM ||
           mapper == MAPPER_PICOAMP;
}

static bool is_sunrise_sd_mapper(uint8_t mapper) {
    return mapper == MAPPER_SUNRISE_SD || mapper == MAPPER_SUNRISE_MAPPER_SD ||
           mapper == MAPPER_C2_SD || mapper == MAPPER_MEGARAM_SD;
}

static bool is_megaram_mapper(uint8_t mapper) {
    return mapper == MAPPER_MEGARAM_SD || mapper == MAPPER_MEGARAM_USB || mapper == MAPPER_MEGARAM;
}

static bool is_audio_system_mapper(uint8_t mapper) {
    return mapper == 9u || is_system_mapper(mapper);
}

static bool mapper_supports_scc_audio(uint8_t mapper) {
    return mapper == 3u || mapper == 14u;
}

// .DSK entries boot through the Nextor Sunrise loaders, which provide the same
// cartridge audio profiles as the Sunrise SYSTEM entries: External SCC/SCC+
// (Sunrise SCC loader), MSX-MUSIC (Sunrise FM-PAC loader), YM2151/SFG (Sunrise
// SFG loader) and Dual PSG (the plain/mapper Nextor loops' system audio). The
// native SCC/SCC+ (game mapper) profiles do not apply. With the DSK MegaRAM
// option the Nextor MegaRAM loaders apply instead: MSX-MUSIC (Sunrise FM-PAC
// loader with MegaRAM) and MegaRAM SCC/SCC+ (Sunrise MegaRAM loader); the
// others have no MegaRAM variant.
static bool dsk_audio_mode_supported(audio_mode_t mode, bool megaram) {
    if (megaram)
        return mode == AUDIO_MODE_MSX_MUSIC || mode == AUDIO_MODE_MEGARAM_SCC ||
               mode == AUDIO_MODE_MEGARAM_SCC_PLUS;
    return mode == AUDIO_MODE_SCC_EXTERNAL || mode == AUDIO_MODE_SCC_PLUS_EXTERNAL ||
           mode == AUDIO_MODE_MSX_MUSIC || mode == AUDIO_MODE_DUAL_PSG ||
           mode == AUDIO_MODE_YM2151_SFG05 || mode == AUDIO_MODE_YM2151_SFG01 ||
           mode == AUDIO_MODE_SN76489_FRANKY || mode == AUDIO_MODE_MAKOTO_OPNA ||
           mode == AUDIO_MODE_OPL4_22K || mode == AUDIO_MODE_MSX_AUDIO;
}

static bool opl4_game_mapper_supported(uint8_t mapper) {
    // Game ROMs served by external_scc_game_* (mapper 22, ASCII16-X FR, through
    // the shared FlashROM device); mapper 9 (Neo-16) is treated as a system
    // mapper by the menu and takes no audio profile.
    return (mapper >= 1u && mapper <= 8u) || mapper == 12u || mapper == 13u || mapper == 14u ||
           mapper == MAPPER_ASCII16X_FR;
}

// The OPL4 also runs next to the Nextor Sunrise loaders (with or without the
// 1 MB mapper) and the plain .DSK ones, which start it through
// system_audio_init_for_sunrise(). Carnivore2 and MegaRAM entries allocate
// mapper/C2/MegaRAM regions that leave no room for the 2 MB sample RAM at the
// top of the PSRAM, and PicoAmp has no path.
static bool opl4_mapper_supported(uint8_t mapper) {
    return opl4_game_mapper_supported(mapper) || mapper == MAPPER_DSK ||
           mapper == MAPPER_SUNRISE_USB || mapper == MAPPER_SUNRISE_MAPPER_USB ||
           mapper == MAPPER_SUNRISE_SD || mapper == MAPPER_SUNRISE_MAPPER_SD;
}

// The Makoto answers plain I/O ports, so besides the game ROMs it runs next to
// the Nextor/Sunrise and Carnivore2 loaders and the DSK ones, which start it
// through system_audio_init_for_sunrise(). MegaRAM and PicoAmp have no path.
static bool makoto_mapper_supported(uint8_t mapper) {
    return opl4_game_mapper_supported(mapper) || mapper == MAPPER_DSK ||
           mapper == MAPPER_SUNRISE_USB || mapper == MAPPER_SUNRISE_MAPPER_USB ||
           mapper == MAPPER_SUNRISE_SD || mapper == MAPPER_SUNRISE_MAPPER_SD ||
           mapper == MAPPER_C2_SD || mapper == MAPPER_C2_USB;
}

// The MSX-AUDIO needs only plain I/O ports and 256 KB of ADPCM RAM, so it runs
// wherever the Makoto does: the game ROMs, the Sunrise and Carnivore2 Nextor
// loaders and the DSK ones. MegaRAM and PicoAmp have no path.
static bool msxaudio_mapper_supported(uint8_t mapper) {
    return makoto_mapper_supported(mapper);
}

static audio_mode_t resolve_audio_mode(uint8_t mapper, uint8_t requested_profile) {
    if (mapper == MAPPER_PICOAMP)
        return AUDIO_MODE_NONE;
    if (requested_profile == AUDIO_PROFILE_MSX_AUDIO)
        return msxaudio_mapper_supported(mapper) ? AUDIO_MODE_MSX_AUDIO : AUDIO_MODE_NONE;
    if (requested_profile == AUDIO_PROFILE_OPL4_22K)
        return opl4_mapper_supported(mapper) ? AUDIO_MODE_OPL4_22K : AUDIO_MODE_NONE;
    if (requested_profile == AUDIO_PROFILE_MAKOTO_OPNA)
        return makoto_mapper_supported(mapper) ? AUDIO_MODE_MAKOTO_OPNA : AUDIO_MODE_NONE;
    if (requested_profile == AUDIO_PROFILE_SN76489_FRANKY &&
        ((mapper > 0u && mapper <= MAPPER_C2_USB) || mapper == MAPPER_ASCII16X_FR || mapper == MAPPER_DSK))
        return AUDIO_MODE_SN76489_FRANKY;
    if (mapper == MAPPER_DSK) {
        if (requested_profile == AUDIO_PROFILE_MEGARAM_SCC_PLUS)
            return AUDIO_MODE_MEGARAM_SCC_PLUS;
        if (requested_profile == AUDIO_PROFILE_MEGARAM_SCC)
            return AUDIO_MODE_MEGARAM_SCC;
    }
    if (is_system_mapper(mapper)) {
        if (requested_profile == AUDIO_PROFILE_MSX_MUSIC && mapper != MAPPER_MEGARAM)
            return AUDIO_MODE_MSX_MUSIC;
        if (is_megaram_mapper(mapper)) {
            if (requested_profile == AUDIO_PROFILE_MEGARAM_SCC_PLUS)
                return AUDIO_MODE_MEGARAM_SCC_PLUS;
            if (requested_profile == AUDIO_PROFILE_MEGARAM_SCC)
                return AUDIO_MODE_MEGARAM_SCC;
            return AUDIO_MODE_NONE;
        }
        if (requested_profile == AUDIO_PROFILE_SCC_PLUS_EXTERNAL)
            return AUDIO_MODE_SCC_PLUS_EXTERNAL;
        if (requested_profile == AUDIO_PROFILE_SCC_EXTERNAL)
            return AUDIO_MODE_SCC_EXTERNAL;
        if (requested_profile == AUDIO_PROFILE_DUAL_PSG)
            return AUDIO_MODE_DUAL_PSG;
        if (requested_profile == AUDIO_PROFILE_YM2151_SFG05 || requested_profile == AUDIO_PROFILE_YM2151_SFG05_4MHZ)
            return AUDIO_MODE_YM2151_SFG05;
        if (requested_profile == AUDIO_PROFILE_YM2151_SFG01 || requested_profile == AUDIO_PROFILE_YM2151_SFG01_4MHZ)
            return AUDIO_MODE_YM2151_SFG01;
        return AUDIO_MODE_NONE;
    }
    if (requested_profile == AUDIO_PROFILE_SCC_PLUS_EXTERNAL) {
        return AUDIO_MODE_SCC_PLUS_EXTERNAL;
    }
    if (requested_profile == AUDIO_PROFILE_SCC_EXTERNAL) {
        return AUDIO_MODE_SCC_EXTERNAL;
    }
    if (requested_profile == AUDIO_PROFILE_YM2151_SFG05 || requested_profile == AUDIO_PROFILE_YM2151_SFG05_4MHZ) {
        return AUDIO_MODE_YM2151_SFG05;
    }
    if (requested_profile == AUDIO_PROFILE_YM2151_SFG01 || requested_profile == AUDIO_PROFILE_YM2151_SFG01_4MHZ) {
        return AUDIO_MODE_YM2151_SFG01;
    }
    if (is_audio_system_mapper(mapper)) {
        return AUDIO_MODE_NONE;
    }
    if (requested_profile == AUDIO_PROFILE_MSX_MUSIC) {
        return AUDIO_MODE_MSX_MUSIC;
    }
    if (mapper_supports_scc_audio(mapper)) {
        if (requested_profile == AUDIO_PROFILE_SCC_PLUS) {
            return AUDIO_MODE_SCC_PLUS;
        }
        if (requested_profile == AUDIO_PROFILE_SCC) {
            return AUDIO_MODE_SCC;
        }
        return AUDIO_MODE_NONE;
    }
    if (requested_profile == AUDIO_PROFILE_DUAL_PSG) {
        return AUDIO_MODE_DUAL_PSG;
    }
    return AUDIO_MODE_NONE;
}

static uint8_t mapper_code_from_record_byte(uint8_t mapper) {
    return (uint8_t)(mapper & ~(SOURCE_SD_FLAG | FOLDER_FLAG | MP3_FLAG));
}

static int compare_record_names(const ROMRecord *a, const ROMRecord *b) {
    return strncmp(a->Name, b->Name, ROM_NAME_MAX);
}

static bool is_system_record(const ROMRecord *record) {
    return is_system_mapper(mapper_code_from_record_byte(record->Mapper));
}

static bool is_dsk_record(const ROMRecord *record) {
    return (record->Mapper & (FOLDER_FLAG | MP3_FLAG)) == 0 &&
           mapper_code_from_record_byte(record->Mapper) == MAPPER_DSK;
}

static bool is_folder_record(const ROMRecord *record) {
    return (record->Mapper & FOLDER_FLAG) != 0;
}

static bool record_matches_source_mode(const ROMRecord *record) {
    switch (browse_source_mode) {
        case SOURCE_MODE_FLASH:
            return !is_folder_record(record) && ((record->Mapper & SOURCE_SD_FLAG) == 0);
        case SOURCE_MODE_SD:
            return is_folder_record(record) || ((record->Mapper & SOURCE_SD_FLAG) != 0);
        default:
            return true;
    }
}

static size_t trim_name_copy(char *dest, const char *src) {
    size_t len = 0;
    for (size_t i = 0; i < ROM_NAME_MAX; i++) {
        dest[i] = src[i];
    }
    dest[ROM_NAME_MAX] = '\0';
    len = ROM_NAME_MAX;
    while (len > 0 && dest[len - 1] == ' ') {
        dest[len - 1] = '\0';
        len--;
    }
    return len;
}

static bool contains_ignore_case(const char *text, const char *query) {
    if (!query || query[0] == '\0') {
        return true;
    }
    size_t text_len = strlen(text);
    size_t query_len = strlen(query);
    if (query_len == 0 || query_len > text_len) {
        return false;
    }
    for (size_t i = 0; i + query_len <= text_len; i++) {
        size_t j = 0;
        while (j < query_len) {
            char a = text[i + j];
            char b = query[j];
            if (toupper((unsigned char)a) != toupper((unsigned char)b)) {
                break;
            }
            j++;
        }
        if (j == query_len) {
            return true;
        }
    }
    return false;
}

static void apply_filter(void) {
    total_record_count = 0;
    if (filter_query[0] == '\0') {
        for (uint16_t i = 0; i < full_record_count; i++) {
            if (record_matches_source_mode(&records[i])) {
                filtered_indices[total_record_count++] = i;
            }
        }
        return;
    }

    char name_buf[ROM_NAME_MAX + 1];
    for (uint16_t i = 0; i < full_record_count; i++) {
        if (!record_matches_source_mode(&records[i])) {
            continue;
        }
        trim_name_copy(name_buf, records[i].Name);
        if (contains_ignore_case(name_buf, filter_query)) {
            filtered_indices[total_record_count++] = i;
        }
    }
}

static void find_first_match(void) {
    match_index = 0xFFFF;
    if (filter_query[0] == '\0') {
        return;
    }

    char name_buf[ROM_NAME_MAX + 1];
    for (uint16_t i = 0; i < total_record_count; i++) {
        uint16_t record_index = filtered_indices[i];
        if (record_index >= full_record_count) {
            continue;
        }
        trim_name_copy(name_buf, records[record_index].Name);
        if (contains_ignore_case(name_buf, filter_query)) {
            match_index = i;
            return;
        }
    }
}

static void swap_records(uint16_t a, uint16_t b) {
    if (a == b) {
        return;
    }
    ROMRecord temp = records[a];
    records[a] = records[b];
    records[b] = temp;
    uint16_t path_temp = sd_path_offsets[a];
    sd_path_offsets[a] = sd_path_offsets[b];
    sd_path_offsets[b] = path_temp;
}

static void sort_records_range(uint16_t start, uint16_t count) {
    if (count < 2) {
        return;
    }
    uint16_t end = (uint16_t)(start + count);
    for (uint16_t i = start; i + 1 < end; i++) {
        for (uint16_t j = i + 1; j < end; j++) {
            if (compare_record_names(&records[i], &records[j]) > 0) {
                swap_records(i, j);
            }
        }
    }
}

static void write_config_area(uint8_t *config_area, const ROMRecord *list, uint16_t count) {
    for (uint16_t i = 0; i < count; i++) {
        uint8_t *entry = config_area + (i * ROM_RECORD_SIZE);
        memset(entry, 0xFF, ROM_RECORD_SIZE);
        memset(entry, ' ', ROM_NAME_MAX);
        size_t name_len = strlen(list[i].Name);
        if (name_len > ROM_NAME_MAX) {
            name_len = ROM_NAME_MAX;
        }
        memcpy(entry, list[i].Name, name_len);
        entry[ROM_NAME_MAX] = list[i].Mapper;
        write_u32_le(entry + ROM_NAME_MAX + 1, (uint32_t)list[i].Size);
        write_u32_le(entry + ROM_NAME_MAX + 1 + sizeof(uint32_t), (uint32_t)list[i].Offset);
    }

    if (count < MAX_ROM_RECORDS) {
        memset(config_area + (count * ROM_RECORD_SIZE), 0xFF,
               (MAX_ROM_RECORDS - count) * ROM_RECORD_SIZE);
    }
}

static void build_page_buffer(uint8_t page_index) {
    uint8_t *buffer = page_buffer;
    const uint16_t buffer_size = DATA_BUFFER_SIZE;
    uint16_t start_index = (uint16_t)page_index * FILES_PER_PAGE;
    uint16_t record_count = 0;

    if (start_index < total_record_count) {
        uint16_t remaining = (uint16_t)(total_record_count - start_index);
        record_count = (remaining > FILES_PER_PAGE) ? FILES_PER_PAGE : remaining;
    }

    memset(buffer, 0xFF, buffer_size);

    uint16_t table_offset = DATA_HEADER_SIZE;
    uint16_t table_size = (uint16_t)(record_count * DATA_RECORD_TABLE_ENTRY_SIZE);
    uint16_t payload_size = (uint16_t)(record_count * DATA_RECORD_PAYLOAD_SIZE);
    uint16_t string_pool_offset = (uint16_t)(table_offset + table_size);
    uint16_t max_string_pool = 0;
    if ((uint32_t)string_pool_offset + payload_size <= buffer_size) {
        max_string_pool = (uint16_t)(buffer_size - (string_pool_offset + payload_size));
    }

    uint16_t name_offsets[FILES_PER_PAGE];
    uint16_t string_cursor = 0;
    uint16_t max_name_bytes = record_count ? (uint16_t)(max_string_pool / record_count) : 0;
    for (uint16_t i = 0; i < record_count; i++) {
        uint16_t filtered_index = (uint16_t)(start_index + i);
        uint16_t record_index = filtered_indices[filtered_index];
        char name_buf[ROM_NAME_MAX + 1];
        size_t name_len = trim_name_copy(name_buf, records[record_index].Name);
        if (max_name_bytes != 0u && name_len + 1u > max_name_bytes) {
            name_len = max_name_bytes - 1u;
            name_buf[name_len] = '\0';
        }
        if (name_len + 1 <= (size_t)(max_string_pool - string_cursor)) {
            name_offsets[i] = string_cursor;
            memcpy(buffer + string_pool_offset + string_cursor, name_buf, name_len);
            buffer[string_pool_offset + string_cursor + name_len] = '\0';
            string_cursor = (uint16_t)(string_cursor + name_len + 1);
        } else {
            name_offsets[i] = 0xFFFF;
        }
    }

    uint16_t string_pool_size = string_cursor;
    uint16_t payload_offset = (uint16_t)(string_pool_offset + string_pool_size);
    uint16_t payload_cursor = 0;

    for (uint16_t i = 0; i < record_count; i++) {
        uint16_t filtered_index = (uint16_t)(start_index + i);
        uint16_t record_index = filtered_indices[filtered_index];
        uint8_t *entry = buffer + table_offset + (i * DATA_RECORD_TABLE_ENTRY_SIZE);
        uint16_t record_offset = (uint16_t)(payload_offset + payload_cursor);
        uint16_t record_length = DATA_RECORD_PAYLOAD_SIZE;

        write_u16_le(entry, record_offset);
        write_u16_le(entry + 2, record_length);

        uint8_t *rec = buffer + record_offset;
        rec[0] = TLV_NAME_OFFSET;
        rec[1] = 2;
        write_u16_le(rec + 2, name_offsets[i]);
        rec[4] = TLV_MAPPER;
        rec[5] = 1;
        rec[6] = records[record_index].Mapper;
        rec[7] = TLV_SIZE;
        rec[8] = 4;
        write_u32_le(rec + 9, (uint32_t)records[record_index].Size);

        payload_cursor = (uint16_t)(payload_cursor + record_length);
    }

    buffer[0] = DATA_MAGIC_0;
    buffer[1] = DATA_MAGIC_1;
    buffer[2] = DATA_MAGIC_2;
    buffer[3] = DATA_MAGIC_3;
    buffer[4] = DATA_VERSION;
    buffer[5] = 0;
    write_u16_le(buffer + 6, DATA_HEADER_SIZE);
    write_u16_le(buffer + 8, total_record_count);
    write_u16_le(buffer + 10, page_index);
    write_u16_le(buffer + 12, record_count);
    write_u16_le(buffer + 14, table_offset);
    write_u16_le(buffer + 16, table_size);
    write_u16_le(buffer + 18, string_pool_offset);
    write_u16_le(buffer + 20, string_pool_size);
    write_u16_le(buffer + 22, payload_offset);
}

static bool equals_ignore_case(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static bool is_excluded_folder(const char *name) {
    if (!name || name[0] == '\0') {
        return true;
    }
    if (equals_ignore_case(name, ".") || equals_ignore_case(name, "..")) {
        return true;
    }
    for (size_t i = 0; i < EXCLUDED_SD_FOLDER_COUNT; i++) {
        if (equals_ignore_case(name, EXCLUDED_SD_FOLDERS[i])) {
            return true;
        }
    }
    return false;
}

static bool is_root_path(const char *path) {
    if (!path || path[0] == '\0') {
        return true;
    }
    if (path[0] == '/' && path[1] == '\0') {
        return true;
    }
    return false;
}

static void set_root_path(void) {
    sd_current_path[0] = '/';
    sd_current_path[1] = '\0';
}

static void go_up_one_level(void) {
    if (is_root_path(sd_current_path)) {
        set_root_path();
        return;
    }

    size_t len = strlen(sd_current_path);
    if (len == 0) {
        set_root_path();
        return;
    }

    while (len > 1 && sd_current_path[len - 1] == '/') {
        sd_current_path[len - 1] = '\0';
        len--;
    }

    char *slash = strrchr(sd_current_path, '/');
    if (!slash || slash == sd_current_path) {
        set_root_path();
    } else {
        *slash = '\0';
    }
}

static void append_folder_to_path(const char *folder) {
    if (!folder || folder[0] == '\0') {
        return;
    }
    if (equals_ignore_case(folder, "..")) {
        go_up_one_level();
        return;
    }

    size_t base_len = strlen(sd_current_path);
    size_t folder_len = strlen(folder);
    if (base_len + folder_len + 2 >= sizeof(sd_current_path)) {
        return;
    }

    if (!is_root_path(sd_current_path)) {
        sd_current_path[base_len] = '/';
        base_len++;
    }
    memcpy(sd_current_path + base_len, folder, folder_len + 1);
}

static void write_u32_le(uint8_t *ptr, uint32_t value) {
    ptr[0] = (uint8_t)(value & 0xFFu);
    ptr[1] = (uint8_t)((value >> 8) & 0xFFu);
    ptr[2] = (uint8_t)((value >> 16) & 0xFFu);
    ptr[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static void write_u16_le(uint8_t *ptr, uint16_t value) {
    ptr[0] = (uint8_t)(value & 0xFFu);
    ptr[1] = (uint8_t)((value >> 8) & 0xFFu);
}

static const char *basename_from_path(const char *path) {
    if (!path) {
        return "";
    }
    const char *slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static uint8_t mapper_number_from_filename(const char *filename) {
    char name_copy[SD_PATH_MAX];
    strncpy(name_copy, filename, sizeof(name_copy));
    name_copy[sizeof(name_copy) - 1] = '\0';

    char *dot = strrchr(name_copy, '.');
    if (dot) {
        *dot = '\0';
    }

    size_t name_len = strlen(name_copy);
    for (size_t i = 0; i < MAPPER_DESCRIPTION_COUNT; ++i) {
        const char *tag = MAPPER_DESCRIPTIONS[i];
        if (mapper_tag_is_placeholder(tag)) continue;
        size_t tag_len = strlen(tag);
        if (name_len > tag_len + 1 && name_copy[name_len - tag_len - 1] == '.') {
            if (equals_ignore_case(name_copy + name_len - tag_len, tag)) {
                return (uint8_t)(i + 1);
            }
        }
    }
    return 0;
}

// display_name_length - Length of the part of a microSD file name shown in the
// menu: everything before the extension and an optional ".<mapper tag>". The
// rest (tag + extension) is kept when the file is renamed.
static size_t display_name_length(const char *filename) {
    char name_copy[SD_PATH_MAX];
    strncpy(name_copy, filename, sizeof(name_copy));
    name_copy[sizeof(name_copy) - 1] = '\0';

    char *dot = strrchr(name_copy, '.');
    if (dot) {
        *dot = '\0';
    }

    size_t name_len = strlen(name_copy);
    for (size_t i = 0; i < MAPPER_DESCRIPTION_COUNT; ++i) {
        const char *tag = MAPPER_DESCRIPTIONS[i];
        if (mapper_tag_is_placeholder(tag)) continue;
        size_t tag_len = strlen(tag);
        if (name_len > tag_len + 1 && name_copy[name_len - tag_len - 1] == '.') {
            if (equals_ignore_case(name_copy + name_len - tag_len, tag)) {
                return name_len - tag_len - 1;
            }
        }
    }
    return name_len;
}

static void build_display_name(const char *filename, char *out, size_t out_size) {
    size_t len = display_name_length(filename);
    if (len >= out_size) {
        len = out_size - 1;
    }
    memcpy(out, filename, len);
    out[len] = '\0';
}

static bool has_rom_extension(const char *filename) {
    const char *dot = strrchr(filename, '.');
    if (!dot || dot[1] == '\0') {
        return false;
    }
    return equals_ignore_case(dot + 1, "ROM");
}

static bool has_mp3_extension(const char *filename) {
    const char *dot = strrchr(filename, '.');
    if (!dot || dot[1] == '\0') {
        return false;
    }
    return equals_ignore_case(dot + 1, "MP3");
}

static bool has_dsk_extension(const char *filename) {
    const char *dot = strrchr(filename, '.');
    if (!dot || dot[1] == '\0') {
        return false;
    }
    return equals_ignore_case(dot + 1, "DSK");
}

// .DSK images boot through the hidden Nextor payload; a UF2 built without it
// (for example an older tool) must not list images it cannot launch.
static bool dsk_support_available(void) {
    const uint8_t *nextor = flash_rom + NEXTOR_DSK_FLASH_OFFSET;
    return nextor[0] == 'A' && nextor[1] == 'B';
}

static bool dsk_size_supported(uint32_t size) {
    return size != 0u && (size % DSK_SIZE_360K) == 0u && size <= SD_ROM_MAX_SIZE - DSK_HEADER_BYTES;
}

static bool has_wav_extension(const char *filename) {
    const char *dot = strrchr(filename, '.');
    if (!dot || dot[1] == '\0') {
        return false;
    }
    return equals_ignore_case(dot + 1, "WAV");
}

// --- File timestamps ---------------------------------------------------------
// The Pico has no battery-backed clock and the MSX does not supply the time, so
// FatFS would stamp every file the firmware creates with a null date. A wall
// clock is therefore seeded from the WiFi module: the "Date" header of any File
// Hunter HTTP response carries the server's current time, and the Pico's own
// microsecond timer keeps it running from there. Files written before any
// network access fall back to a related file's date, or to the FAT epoch.

#define FATTIME_EPOCH_1980 0x00210000u // 1980-01-01 00:00:00 in FAT encoding

static bool file_clock_valid = false;
static uint64_t file_clock_base_secs = 0; // seconds since 1970-01-01 UTC
static uint64_t file_clock_base_us = 0;   // time_us_64() when the base was set

// days_from_civil / civil_from_days - Proleptic Gregorian date <-> days since
// 1970-01-01, using only integer arithmetic so the clock does not depend on the
// C library's time zone handling.
static int32_t days_from_civil(int32_t y, uint32_t m, uint32_t d) {
    y -= (m <= 2u) ? 1 : 0;
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    uint32_t yoe = (uint32_t)(y - era * 400);
    uint32_t doy = (153u * (m + (m > 2u ? (uint32_t)-3 : 9u)) + 2u) / 5u + d - 1u;
    uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

static void civil_from_days(int32_t z, int32_t *y, uint32_t *m, uint32_t *d) {
    z += 719468;
    int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    *d = doy - (153u * mp + 2u) / 5u + 1u;
    *m = mp + (mp < 10u ? 3u : (uint32_t)-9);
    *y = (int32_t)yoe + era * 400 + ((*m <= 2u) ? 1 : 0);
}

// file_clock_set_from_fattime - Seed the wall clock from an absolute date and
// time. Implausible values are ignored so a malformed source cannot poison it.
static void file_clock_set_from_fattime(uint32_t fattime) {
    uint32_t year = ((fattime >> 25) & 0x7Fu) + 1980u;
    uint32_t month = (fattime >> 21) & 0x0Fu;
    uint32_t day = (fattime >> 16) & 0x1Fu;
    uint32_t hour = (fattime >> 11) & 0x1Fu;
    uint32_t minute = (fattime >> 5) & 0x3Fu;
    uint32_t second = (fattime & 0x1Fu) * 2u;

    if (month < 1u || month > 12u || day < 1u || day > 31u ||
        hour > 23u || minute > 59u || second > 59u) {
        return;
    }

    int32_t days = days_from_civil((int32_t)year, month, day);
    if (days < 0) {
        return;
    }
    file_clock_base_secs = (uint64_t)days * 86400ull + hour * 3600u + minute * 60u + second;
    file_clock_base_us = time_us_64();
    file_clock_valid = true;
}

// file_clock_now_fattime - Current wall clock time, or 0 when it was never set.
static uint32_t file_clock_now_fattime(void) {
    if (!file_clock_valid) {
        return 0u;
    }
    uint64_t secs = file_clock_base_secs + (time_us_64() - file_clock_base_us) / 1000000ull;
    int32_t days = (int32_t)(secs / 86400ull);
    uint32_t rem = (uint32_t)(secs % 86400ull);
    int32_t year;
    uint32_t month;
    uint32_t day;

    civil_from_days(days, &year, &month, &day);
    if (year < 1980 || year > 2107) {
        return 0u;
    }
    return ((uint32_t)(year - 1980) << 25) | (month << 21) | (day << 16) |
           ((rem / 3600u) << 11) | (((rem % 3600u) / 60u) << 5) | ((rem % 60u) / 2u);
}

// file_write_fattime - Timestamp for a file the firmware is about to create.
// The WiFi module's time wins, then the caller's fallback (the date of a
// related file), then the FAT epoch. Never returns 0, which FatFS reads as
// "no timestamp at all".
static uint32_t file_write_fattime(uint32_t fallback) {
    uint32_t stamp = file_clock_now_fattime();
    if (stamp == 0u) {
        stamp = fallback;
    }
    return stamp != 0u ? stamp : FATTIME_EPOCH_1980;
}

// file_download_fattime - Timestamp for a downloaded file. The date the server
// reported for the file itself is more meaningful than the current time, so it
// takes priority here.
static uint32_t file_download_fattime(uint32_t reported) {
    if (reported != 0u) {
        return reported;
    }
    return file_write_fattime(0u);
}

// sd_pvc_path_from_rom - .PVC options path of a microSD ROM/DSK: the extension
// is replaced, except for .DSK, which keeps it so GAME.DSK and GAME.ROM never
// share GAME.PVC. out may be rom_path itself.
static bool sd_pvc_path_from_rom(const char *rom_path, bool is_dsk, char *out, size_t out_size) {
    size_t len = strlen(rom_path);
    if (len + 1 > out_size) {
        return false;
    }
    memmove(out, rom_path, len + 1);
    char *slash = strrchr(out, '/');
    char *dot = strrchr(out, '.');
    if (!dot || (slash && dot < slash) || is_dsk) {
        dot = out + len;
    }
    if ((size_t)(dot - out) + 5u > out_size) {
        return false;
    }
    memcpy(dot, ".PVC", 5u);
    return true;
}

static bool build_pvc_options_path(uint16_t record_index, char *out, size_t out_size) {
    if (!out || out_size == 0 || record_index >= full_record_count) {
        return false;
    }
    ROMRecord *rec = &records[record_index];
    if ((rec->Mapper & (FOLDER_FLAG | MP3_FLAG)) != 0) {
        return false;
    }

    if (mapper_code_from_record_byte(rec->Mapper) == MAPPER_MEGARAM) {
        int written = snprintf(out, out_size, "/%s.flash.PVC", rec->Name);
        return written > 0 && (size_t)written < out_size;
    }

    if ((rec->Mapper & SOURCE_SD_FLAG) != 0) {
        if (sd_path_offsets[record_index] == 0xFFFF) {
            return false;
        }
        return sd_pvc_path_from_rom(sd_path_buffer + sd_path_offsets[record_index], is_dsk_record(rec), out, out_size);
    }

    int written = snprintf(out, out_size, "/%s.flash.PVC", rec->Name);
    return written > 0 && (size_t)written < out_size;
}

// build_rom_source_path - Return the microSD path of the ROM a record was
// loaded from. Flash entries have no file on the card, so they have no path.
static bool build_rom_source_path(uint16_t record_index, char *out, size_t out_size) {
    if (!out || out_size == 0 || record_index >= full_record_count) {
        return false;
    }
    ROMRecord *rec = &records[record_index];
    if ((rec->Mapper & SOURCE_SD_FLAG) == 0 || (rec->Mapper & FOLDER_FLAG) != 0) {
        return false;
    }
    if (sd_path_offsets[record_index] == 0xFFFF) {
        return false;
    }
    const char *rom_path = sd_path_buffer + sd_path_offsets[record_index];
    size_t len = strlen(rom_path);
    if (len + 1 > out_size) {
        return false;
    }
    memcpy(out, rom_path, len + 1);
    return true;
}

// pvc_options_fattime - Timestamp for the .PVC options file of a record. When
// the firmware has no network time the options file inherits the date of the
// ROM it belongs to; flash entries have no file on the card, so they end up on
// the FAT epoch.
static uint32_t pvc_options_fattime(uint16_t record_index) {
    if (file_clock_valid) {
        return file_write_fattime(0u);
    }
    char rom_path[SD_PATH_MAX];
    if (!build_rom_source_path(record_index, rom_path, sizeof(rom_path))) {
        return FATTIME_EPOCH_1980;
    }
    FILINFO info;
    if (f_stat(rom_path, &info) != FR_OK || info.fdate == 0) {
        return FATTIME_EPOCH_1980;
    }
    return file_write_fattime(((uint32_t)info.fdate << 16) | info.ftime);
}

static uint16_t query_filtered_index(void) {
    return (uint16_t)((uint8_t)filter_query[0]) |
           (uint16_t)(((uint8_t)filter_query[1]) << 8);
}

static void process_enter_dir_request(void) {
    filter_query[CTRL_QUERY_SIZE - 1] = '\0';
    if ((uint8_t)filter_query[2] == CTRL_MAGIC) {
        uint16_t filtered_index = query_filtered_index();
        if (filtered_index < total_record_count) {
            uint16_t record_index = filtered_indices[filtered_index];
            if (record_index < full_record_count && (records[record_index].Mapper & FOLDER_FLAG)) {
                append_folder_to_path(records[record_index].Name);
            }
        }
    } else if (filter_query[0] == '\0') {
        go_up_one_level();
    } else {
        append_folder_to_path(filter_query);
    }
    refresh_requested = true;
}

static void cancel_refresh_work(void) {
    if (refresh_state == REFRESH_SCAN_FOLDERS || refresh_state == REFRESH_SCAN_FILES) {
        f_closedir(&refresh_dir);
    }
    refresh_state = REFRESH_IDLE;
    refresh_in_progress = false;
    refresh_requested = false;
}

static bool wavegame_assets_detected_for_record(uint16_t record_index);

static void set_sunrise_partition_text(const char *text) {
    size_t len = text ? strlen(text) : 0;
    if (len > CTRL_SD_PARTITION_INFO_SIZE - 3u) {
        len = CTRL_SD_PARTITION_INFO_SIZE - 3u;
    }
    memset(ctrl_sd_partition_info + 2, 0, CTRL_SD_PARTITION_INFO_SIZE - 2u);
    if (len) memcpy(ctrl_sd_partition_info + 2, text, len);
}

static void update_sunrise_partition_text(const sunrise_sd_partition_t *parts, uint8_t part_count) {
    if (ctrl_sd_partition == SD_PART_WHOLE_DISK) {
        set_sunrise_partition_text("WHOLE DISK");
        return;
    }
    if (part_count == 0) {
        set_sunrise_partition_text("NO FAT16 PARTITION AVAILABLE");
        return;
    }
    for (uint8_t i = 0; i < part_count; i++) {
        if (parts[i].number == ctrl_sd_partition) {
            if (parts[i].label[0]) {
                set_sunrise_partition_text(parts[i].label);
            } else {
                char fallback[16];
                snprintf(fallback, sizeof(fallback), "PARTITION%u", parts[i].number);
                set_sunrise_partition_text(fallback);
            }
            return;
        }
    }
    set_sunrise_partition_text("PARTITION");
}

static bool read_mounted_partition_free_mb(uint8_t selected_partition, uint32_t *free_mb, uint8_t *free_tenth) {
    if (!free_mb || !free_tenth || !sd_mounted || sd_mounted_partition != selected_partition) {
        return false;
    }

    DWORD free_clusters = 0;
    FATFS *fatfs = NULL;
    if (f_getfree("", &free_clusters, &fatfs) != FR_OK || !fatfs || fatfs->csize == 0) {
        return false;
    }

    uint64_t sectors = (uint64_t)free_clusters * (uint64_t)fatfs->csize;
    uint64_t mb = sectors / 2048u;
    *free_mb = (mb > UINT32_MAX) ? UINT32_MAX : (uint32_t)mb;
    *free_tenth = (mb > UINT32_MAX) ? 0u : (uint8_t)((sectors % 2048u) * 10u / 2048u);
    return true;
}

static void set_browse_partition_status_text(const char *label, uint8_t selected_partition) {
    uint32_t free_mb = 0;
    uint8_t free_tenth = 0;
    if (!read_mounted_partition_free_mb(selected_partition, &free_mb, &free_tenth)) {
        set_sunrise_partition_text(label);
        return;
    }

    char suffix[24];
    char text[CTRL_SD_PARTITION_INFO_SIZE - 2u];
    snprintf(suffix, sizeof(suffix), " (%lu.%uMB FREE)", (unsigned long)free_mb, (unsigned int)free_tenth);

    size_t max_len = CTRL_SD_PARTITION_INFO_SIZE - 3u;
    size_t label_len = strlen(label);
    size_t suffix_len = strlen(suffix);
    if (suffix_len < max_len && label_len > max_len - suffix_len) {
        label_len = max_len - suffix_len;
    }

    memcpy(text, label, label_len);
    memcpy(text + label_len, suffix, suffix_len + 1u);
    set_sunrise_partition_text(text);
}

static void update_browse_partition_text(const sunrise_sd_partition_t *parts, uint8_t part_count, uint8_t selected_partition) {
    if (part_count == 0) {
        set_sunrise_partition_text("");
        return;
    }
    for (uint8_t i = 0; i < part_count; i++) {
        if (parts[i].number == selected_partition) {
            if (parts[i].label[0]) {
                set_browse_partition_status_text(parts[i].label, selected_partition);
            } else {
                char fallback[16];
                snprintf(fallback, sizeof(fallback), "PARTITION%u", parts[i].number);
                set_browse_partition_status_text(fallback, selected_partition);
            }
            return;
        }
    }
    set_sunrise_partition_text("PARTITION");
}

static void refresh_browse_partition_text(void) {
    sunrise_sd_partition_t parts[SD_BROWSE_PARTITION_MAX];
    uint8_t count = sunrise_sd_list_supported_partitions(parts, SD_BROWSE_PARTITION_MAX);
    if (count) {
        update_browse_partition_text(parts, count, sd_browse_partition ? sd_browse_partition : sd_mounted_partition);
    }
}

static void refresh_sunrise_partition_info(uint8_t selected_partition) {
    memset(ctrl_sd_partition_info, 0, sizeof(ctrl_sd_partition_info));
    ctrl_sd_partition = 0;
    if (!sd_prepare_card() || sd_card->get_num_sectors(sd_card) == 0) {
        set_sunrise_partition_text("NO SD CARD AVAILABLE");
        return;
    }

    sunrise_sd_partition_t parts[4];
    uint8_t part_count = sunrise_sd_list_fat16_partitions(parts, 4);
    ctrl_sd_partition_info[0] = (uint8_t)(part_count + 1u);
    ctrl_sd_partition_info[1] = (uint8_t)(1u << (SD_PART_WHOLE_DISK - 1u));
    if (selected_partition == SD_PART_WHOLE_DISK || part_count == 0) {
        ctrl_sd_partition = SD_PART_WHOLE_DISK;
    }

    for (uint8_t i = 0; i < part_count; i++) {
        ctrl_sd_partition_info[1] |= (uint8_t)(1u << (parts[i].number - 1u));
        if (selected_partition == parts[i].number) {
            ctrl_sd_partition = selected_partition;
        }
    }

    if (ctrl_sd_partition == 0 && part_count != 0) {
        ctrl_sd_partition = parts[0].number;
    }
    update_sunrise_partition_text(parts, part_count);
}

static void process_load_options_request(void) {
    ctrl_ack_value = 0;
    ctrl_mapper_value = 0;
    ctrl_wavegame_rom = 0;
    ctrl_audio_selection = AUDIO_PROFILE_NONE;
    ctrl_psg_emulation = 1;
    ctrl_wifi_support = 0;
    ctrl_megaram = 0;
    ctrl_sd_partition = 0;
    ctrl_audio_volume = AUDIO_VOLUME_DEFAULT;
    ctrl_vdp_frequency = VDP_FREQ_DEFAULT;
    ctrl_cpu_mode = CPU_MODE_DEFAULT;
    memset(ctrl_sd_partition_info, 0, sizeof(ctrl_sd_partition_info));
    quiesce_mp3_core1_before_sd_work();

    uint16_t index = query_filtered_index();
    if (index >= total_record_count) {
        return;
    }
    uint16_t record_index = filtered_indices[index];
    ROMRecord *rec = &records[record_index];
    bool sunrise_sd_options = is_sunrise_sd_mapper(mapper_code_from_record_byte(rec->Mapper));
    if (!sd_mount_card()) {
        if (sunrise_sd_options) {
            refresh_sunrise_partition_info(0);
            ctrl_ack_value = ctrl_sd_partition_info[0] ? 1u : 0u;
        }
        return;
    }
    ctrl_wavegame_rom = wavegame_assets_detected_for_record(record_index) ? 1u : 0u;
    if (sunrise_sd_options) {
        refresh_sunrise_partition_info(0);
    }
    char path[SD_PATH_MAX];
    if (!build_pvc_options_path(record_index, path, sizeof(path))) {
        if (sunrise_sd_options) {
            ctrl_ack_value = 1;
        }
        return;
    }

    FIL fil;
    if (f_open(&fil, path, FA_READ) != FR_OK) {
        if (sunrise_sd_options) {
            ctrl_ack_value = 1;
        }
        return;
    }
    sd_activity_note();
    uint8_t data[PVC_OPTIONS_SIZE];
    UINT br = 0;
    FRESULT fr = f_read(&fil, data, sizeof(data), &br);
    f_close(&fil);
    if (fr != FR_OK || br < PVC_OPTIONS_LEGACY_SIZE) {
        return;
    }
    if (data[0] != PVC_OPTIONS_MAGIC_0 || data[1] != PVC_OPTIONS_MAGIC_1 ||
        data[2] != PVC_OPTIONS_MAGIC_2 || data[3] != PVC_OPTIONS_MAGIC_3) {
        return;
    }

    ctrl_audio_selection = data[4];
    ctrl_psg_emulation = data[5] ? 1u : 0u;
    if (ctrl_wavegame_rom) {
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    if (br >= PVC_OPTIONS_MAPPER_SIZE && data[6] != 0 && !is_system_mapper(data[6]) && data[6] <= MAPPER_DESCRIPTION_COUNT && !is_dsk_record(rec) &&
        mapper_code_from_record_byte(rec->Mapper) != MAPPER_PICOAMP) {
        uint8_t flags = rec->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG | MP3_FLAG);
        if ((flags & (FOLDER_FLAG | MP3_FLAG)) == 0) {
            rec->Mapper = (uint8_t)(flags | data[6]);
            ctrl_mapper_value = data[6];
        }
    }
    if (sunrise_sd_options && br >= PVC_OPTIONS_PARTITION_SIZE) {
        refresh_sunrise_partition_info(data[7]);
    }
    if (br >= PVC_OPTIONS_VOLUME_SIZE) {
        ctrl_audio_volume = data[8] <= AUDIO_VOLUME_MAX ? data[8] : AUDIO_VOLUME_DEFAULT;
    }
    if (br >= PVC_OPTIONS_FREQ_SIZE) {
        ctrl_vdp_frequency = data[9] <= VDP_FREQ_50HZ ? data[9] : VDP_FREQ_DEFAULT;
    }
    if (br >= PVC_OPTIONS_CPU_SIZE) {
        ctrl_cpu_mode = data[10] <= CPU_MODE_R800 ? data[10] : CPU_MODE_DEFAULT;
    }
    // .DSK entries reuse the menu's on/off option row (CTRL_WIFI_SUPPORT) for
    // their "1MB Mapper" memory choice; no DSK entry offers WiFi.
    if (br >= PVC_OPTIONS_DSK_SIZE && (is_dsk_record(rec) || mapper_code_from_record_byte(rec->Mapper) == MAPPER_PICOAMP)) {
        ctrl_wifi_support = data[11] ? 1u : 0u;
    }
    if (br >= PVC_OPTIONS_SIZE && is_dsk_record(rec)) {
        ctrl_megaram = data[12] ? 1u : 0u;
    }
    ctrl_ack_value = 1;
}

static void process_save_options_request(void) {
    ctrl_ack_value = 0;
    quiesce_mp3_core1_before_sd_work();
    if (!sd_mount_card()) {
        return;
    }

    uint16_t index = query_filtered_index();
    if (index >= total_record_count) {
        return;
    }
    uint16_t record_index = filtered_indices[index];
    uint8_t audio_selection = wavegame_assets_detected_for_record(record_index) ? AUDIO_PROFILE_NONE : (uint8_t)filter_query[2];
    uint8_t sd_partition = (uint8_t)filter_query[5];
    uint8_t audio_volume = (uint8_t)filter_query[6];
    if (audio_volume > AUDIO_VOLUME_MAX) {
        audio_volume = AUDIO_VOLUME_DEFAULT;
    }
    uint8_t vdp_frequency = (uint8_t)filter_query[7];
    if (vdp_frequency > VDP_FREQ_50HZ) {
        vdp_frequency = VDP_FREQ_DEFAULT;
    }
    uint8_t cpu_mode = (uint8_t)filter_query[8];
    if (cpu_mode > CPU_MODE_R800) {
        cpu_mode = CPU_MODE_DEFAULT;
    }
    char path[SD_PATH_MAX];
    if (!build_pvc_options_path(record_index, path, sizeof(path))) {
        return;
    }

    FIL fil;
    fatfs_set_fattime_override(pvc_options_fattime(record_index));
    if (f_open(&fil, path, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
        fatfs_set_fattime_override(0u);
        return;
    }
    sd_activity_note();
    uint8_t data[PVC_OPTIONS_SIZE] = {
        PVC_OPTIONS_MAGIC_0, PVC_OPTIONS_MAGIC_1, PVC_OPTIONS_MAGIC_2, PVC_OPTIONS_MAGIC_3,
        audio_selection, (uint8_t)(filter_query[3] ? 1u : 0u), (uint8_t)filter_query[4], sd_partition,
        audio_volume, vdp_frequency, cpu_mode, (uint8_t)(filter_query[9] ? 1u : 0u),
        (uint8_t)(filter_query[10] ? 1u : 0u)
    };
    UINT written = 0;
    FRESULT fr = f_write(&fil, data, sizeof(data), &written);
    FRESULT close_fr = f_close(&fil);
    fatfs_set_fattime_override(0u);
    if (fr == FR_OK && close_fr == FR_OK && written == sizeof(data)) {
        ctrl_audio_selection = data[4];
        ctrl_psg_emulation = data[5];
        ctrl_mapper_value = data[6];
        ctrl_sd_partition = data[7];
        ctrl_audio_volume = data[8];
        ctrl_vdp_frequency = data[9];
        ctrl_cpu_mode = data[10];
        ctrl_ack_value = 1;
    }
}

// --- Last executed entry -----------------------------------------------------
// The menu asks the Pico to store the Flash/microSD entry it is about to run so
// the next boot can reopen the same source, folder and cursor position. The
// state lives in a small file on the root of the browse partition.

static void split_last_selection_dir(void) {
    last_selection_dir[0] = '/';
    last_selection_dir[1] = '\0';
    if (last_selection_source != SOURCE_MODE_SD) {
        return;
    }
    const char *slash = strrchr(last_selection_path, '/');
    if (!slash || slash == last_selection_path) {
        return;
    }
    size_t len = (size_t)(slash - last_selection_path);
    memcpy(last_selection_dir, last_selection_path, len);
    last_selection_dir[len] = '\0';
}

static void process_save_last_selection_request(void) {
    ctrl_ack_value = 0;

    uint16_t index = query_filtered_index();
    if (index >= total_record_count) {
        return;
    }
    uint16_t record_index = filtered_indices[index];
    if (record_index >= full_record_count) {
        return;
    }

    ROMRecord const *rec = &records[record_index];
    if ((rec->Mapper & FOLDER_FLAG) != 0) {
        return;
    }

    char path[SD_PATH_MAX];
    uint8_t source;
    if ((rec->Mapper & SOURCE_SD_FLAG) != 0) {
        if (sd_path_offsets[record_index] == 0xFFFF) {
            return;
        }
        source = SOURCE_MODE_SD;
        const char *rom_path = sd_path_buffer + sd_path_offsets[record_index];
        if (strlen(rom_path) >= sizeof(path)) {
            return;
        }
        strcpy(path, rom_path);
    } else {
        source = SOURCE_MODE_FLASH;
        trim_name_copy(path, rec->Name);
    }

    if (source == last_selection_source && strcmp(path, last_selection_path) == 0) {
        ctrl_ack_value = 1; // already stored, keep the card untouched
        return;
    }

    quiesce_mp3_core1_before_sd_work();
    if (!sd_mount_card()) {
        return;
    }

    FIL fil;
    fatfs_set_fattime_override(file_write_fattime(0u));
    if (f_open(&fil, PV_LAST_PATH, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
        fatfs_set_fattime_override(0u);
        return;
    }
    sd_activity_note();
    uint8_t header[PV_LAST_HEADER_SIZE] = {
        PV_LAST_MAGIC_0, PV_LAST_MAGIC_1, PV_LAST_MAGIC_2, PV_LAST_MAGIC_3,
        PV_LAST_VERSION, source, 0, 0
    };
    UINT path_len = (UINT)(strlen(path) + 1u);
    UINT written = 0;
    bool ok = f_write(&fil, header, sizeof(header), &written) == FR_OK && written == sizeof(header);
    if (ok) {
        ok = f_write(&fil, path, path_len, &written) == FR_OK && written == path_len;
    }
    FRESULT close_fr = f_close(&fil);
    fatfs_set_fattime_override(0u);
    if (close_fr != FR_OK || !ok) {
        return;
    }

    last_selection_source = source;
    strcpy(last_selection_path, path);
    split_last_selection_dir();
    ctrl_ack_value = 1;
}

static void process_load_last_selection_request(void) {
    ctrl_ack_value = 0;
    ctrl_mapper_value = 0;
    last_selection_source = 0;
    last_selection_path[0] = '\0';
    last_selection_dir[0] = '/';
    last_selection_dir[1] = '\0';
    last_selection_restore_pending = false;

    quiesce_mp3_core1_before_sd_work();
    if (!sd_mount_card()) {
        return;
    }

    FIL fil;
    if (f_open(&fil, PV_LAST_PATH, FA_READ) != FR_OK) {
        return;
    }
    sd_activity_note();
    uint8_t header[PV_LAST_HEADER_SIZE];
    char path[SD_PATH_MAX];
    UINT br = 0;
    memset(path, 0, sizeof(path));
    bool ok = f_read(&fil, header, sizeof(header), &br) == FR_OK && br == sizeof(header);
    if (ok) {
        ok = f_read(&fil, path, sizeof(path) - 1u, &br) == FR_OK && br >= 2u;
    }
    f_close(&fil);
    if (!ok) {
        return;
    }
    if (header[0] != PV_LAST_MAGIC_0 || header[1] != PV_LAST_MAGIC_1 ||
        header[2] != PV_LAST_MAGIC_2 || header[3] != PV_LAST_MAGIC_3 ||
        header[4] != PV_LAST_VERSION) {
        return;
    }

    uint8_t source = header[5];
    if (source != SOURCE_MODE_FLASH && source != SOURCE_MODE_SD) {
        return;
    }
    if (source == SOURCE_MODE_SD) {
        FILINFO fno;
        if (f_stat(path, &fno) != FR_OK) {
            return; // file was deleted or the card changed: fall back to flash
        }
    }

    last_selection_source = source;
    strcpy(last_selection_path, path);
    split_last_selection_dir();
    last_selection_restore_pending = true;
    ctrl_mapper_value = source;
    ctrl_ack_value = 1;
}

// Point match_index at the last executed entry once the list it belongs to has
// been rebuilt, so the menu can place the cursor on it. ctrl_ack_value is set to
// CTRL_MAGIC to tell the menu the restore is resolved.
static void resolve_last_selection_match(void) {
    if (!last_selection_restore_pending) {
        return;
    }
    last_selection_restore_pending = false;
    match_index = 0xFFFF;

    char name_buf[ROM_NAME_MAX + 1];
    for (uint16_t i = 0; i < total_record_count; i++) {
        uint16_t record_index = filtered_indices[i];
        if (record_index >= full_record_count) {
            continue;
        }
        ROMRecord const *rec = &records[record_index];
        if ((rec->Mapper & FOLDER_FLAG) != 0) {
            continue;
        }
        if (last_selection_source == SOURCE_MODE_SD) {
            if ((rec->Mapper & SOURCE_SD_FLAG) == 0 || sd_path_offsets[record_index] == 0xFFFF) {
                continue;
            }
            if (equals_ignore_case(sd_path_buffer + sd_path_offsets[record_index], last_selection_path)) {
                match_index = i;
                break;
            }
        } else if ((rec->Mapper & SOURCE_SD_FLAG) == 0) {
            trim_name_copy(name_buf, rec->Name);
            if (strcmp(name_buf, last_selection_path) == 0) {
                match_index = i;
                break;
            }
        }
    }
    ctrl_ack_value = CTRL_MAGIC;
}

static void process_prepare_quick_run_request(void) {
    uint16_t index = query_filtered_index();
    ctrl_ack_value = 0;
    ctrl_mapper_value = 0;
    ctrl_audio_selection = AUDIO_PROFILE_NONE;
    ctrl_psg_emulation = 1;
    ctrl_wifi_support = 0;
    ctrl_megaram = 0;
    ctrl_wavegame_rom = 0;
    ctrl_audio_volume = AUDIO_VOLUME_DEFAULT;
    ctrl_vdp_frequency = VDP_FREQ_DEFAULT;
    ctrl_cpu_mode = CPU_MODE_DEFAULT;

    if (index >= total_record_count) {
        return;
    }

    uint16_t record_index = filtered_indices[index];
    if (record_index >= full_record_count) {
        return;
    }

    ROMRecord *rec = &records[record_index];
    uint8_t mapper = mapper_code_from_record_byte(rec->Mapper);
    if (mapper_supports_scc_audio(mapper)) {
        ctrl_audio_selection = AUDIO_PROFILE_SCC;
    }

    process_load_options_request();
    bool options_loaded = (ctrl_ack_value != 0);

    mapper = mapper_code_from_record_byte(rec->Mapper);
    if (mapper == 0) {
        process_detect_mapper_request(index);
        mapper = ctrl_mapper_value;
    } else {
        ctrl_mapper_value = mapper;
    }

    if (!options_loaded) {
        ctrl_audio_selection = mapper_supports_scc_audio(mapper) ? AUDIO_PROFILE_SCC : AUDIO_PROFILE_NONE;
        ctrl_psg_emulation = 1;
    }
    // Quick run never enables WiFi, but keeps a DSK entry's saved memory choices.
    if (!is_dsk_record(rec)) {
        ctrl_wifi_support = 0;
        ctrl_megaram = 0;
    }
    ctrl_ack_value = 1;
}

// FatFS-backed reader callback for the shared streaming detector.
typedef struct {
    FIL *fil;
    uint32_t cur_offset; // current file pointer (best-effort cache to avoid redundant f_lseek)
    bool failed;
} fatfs_reader_ctx_t;

static uint32_t fatfs_reader_cb(void *user, uint32_t offset, void *buf, uint32_t len) {
    fatfs_reader_ctx_t *ctx = (fatfs_reader_ctx_t *)user;
    if (ctx->failed || !ctx->fil) {
        return 0;
    }
    sd_activity_note();
    if (offset != ctx->cur_offset) {
        if (f_lseek(ctx->fil, offset) != FR_OK) {
            ctx->failed = true;
            return 0;
        }
        ctx->cur_offset = offset;
    }
    UINT br = 0;
    if (f_read(ctx->fil, buf, (UINT)len, &br) != FR_OK) {
        ctx->failed = true;
        return 0;
    }
    ctx->cur_offset += br;
    return (uint32_t)br;
}

// Stream a ROM file from the SD card through the shared mapper detector.
// Uses the same SHA1 + heuristic algorithm as the PC tool so that the firmware
// produces identical mapper guesses for ROMs executed straight from microSD.
static uint8_t detect_rom_type_from_file(const char *path, uint32_t size) {
    if (size > MAX_ROM_SIZE || size < MIN_ROM_SIZE) {
        return 0;
    }

    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ);
    if (fr != FR_OK) {
        return 0;
    }

    fatfs_reader_ctx_t ctx = { .fil = &fil, .cur_offset = 0, .failed = false };
    uint8_t mapper = mapper_detect_stream(size, fatfs_reader_cb, &ctx);
    f_close(&fil);
    if (ctx.failed) {
        return 0;
    }
    return mapper;
}

static bool sd_prepare_card(void) {
    if (!sd_init_driver()) return false;
    sd_card = sd_get_by_num(0);
    if (!sd_card) return false;
    return disk_initialize(pdrv) == 0;
}

static bool sd_partition_supported(const sunrise_sd_partition_t *parts, uint8_t count, uint8_t number) {
    for (uint8_t i = 0; i < count; i++) {
        if (parts[i].number == number) return true;
    }
    return false;
}

static int sd_find_partition_index(const sunrise_sd_partition_t *parts, uint8_t count, uint8_t number) {
    for (uint8_t i = 0; i < count; i++) {
        if (parts[i].number == number) return (int)i;
    }
    return -1;
}

static void sd_unmount_card(void) {
    if (sd_mounted) {
        f_mount(NULL, "", 0);
    }
    sd_mounted = false;
    sd_mounted_partition = 0;
    fh_download_dir_loaded = false; // The folder belongs to the partition that was mounted
    disk_set_partition_window(0, 0);
}

static bool sd_mount_partition(const sunrise_sd_partition_t *parts, uint8_t count, uint8_t number) {
    int index = sd_find_partition_index(parts, count, number);
    if (index < 0) return false;

    sd_unmount_card();
    disk_set_partition_window((LBA_t)parts[index].start_lba, (LBA_t)parts[index].sector_count);
    sd_activity_note();
    FRESULT fr = f_mount(&sd_card->state.fatfs, "", 1);
    if (fr != FR_OK) {
        sd_unmount_card();
        return false;
    }
    sd_mounted = true;
    sd_mounted_partition = parts[index].number;
    return true;
}

static uint8_t sd_load_saved_browse_partition(const sunrise_sd_partition_t *parts, uint8_t count) {
    uint8_t selected = count ? parts[0].number : 0;
    if (!count || !sd_mount_partition(parts, count, parts[0].number)) return selected;

    FIL fil;
    if (f_open(&fil, PV_CONFIG_PATH, FA_READ) == FR_OK) {
        uint8_t data[PV_CONFIG_SIZE];
        UINT br = 0;
        if (f_read(&fil, data, sizeof(data), &br) == FR_OK && br == sizeof(data) &&
            data[0] == PV_CONFIG_MAGIC_0 && data[1] == PV_CONFIG_MAGIC_1 &&
            data[2] == PV_CONFIG_MAGIC_2 && data[3] == PV_CONFIG_MAGIC_3 &&
            sd_partition_supported(parts, count, data[4])) {
            selected = data[4];
        }
        f_close(&fil);
    }
    sd_unmount_card();
    return selected;
}

static void sd_save_browse_partition(uint8_t selected) {
    sunrise_sd_partition_t parts[SD_BROWSE_PARTITION_MAX];
    uint8_t count = sunrise_sd_list_supported_partitions(parts, SD_BROWSE_PARTITION_MAX);
    if (!count || !sd_mount_partition(parts, count, parts[0].number)) return;

    FIL fil;
    fatfs_set_fattime_override(file_write_fattime(0u));
    if (f_open(&fil, PV_CONFIG_PATH, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
        uint8_t data[PV_CONFIG_SIZE] = {
            PV_CONFIG_MAGIC_0, PV_CONFIG_MAGIC_1, PV_CONFIG_MAGIC_2, PV_CONFIG_MAGIC_3, selected
        };
        UINT written = 0;
        (void)f_write(&fil, data, sizeof(data), &written);
        f_close(&fil);
    }
    fatfs_set_fattime_override(0u);
    sd_unmount_card();
}

static bool sd_mount_card(void) {
    if (sd_mounted) {
        refresh_browse_partition_text();
        return true;
    }
    if (!sd_prepare_card()) return false;

    sunrise_sd_partition_t parts[SD_BROWSE_PARTITION_MAX];
    uint8_t count = sunrise_sd_list_supported_partitions(parts, SD_BROWSE_PARTITION_MAX);
    if (!count) return false;

    if (!sd_config_loaded) {
        sd_browse_partition = sd_load_saved_browse_partition(parts, count);
        sd_config_loaded = true;
    }
    if (!sd_partition_supported(parts, count, sd_browse_partition)) {
        sd_browse_partition = parts[0].number;
    }
    if (!sd_mount_partition(parts, count, sd_browse_partition)) return false;
    sd_browse_partition = sd_mounted_partition;
    update_browse_partition_text(parts, count, sd_browse_partition);
    return true;
}

static void process_cycle_sd_partition_request(void) {
    ctrl_ack_value = 0;
    cancel_refresh_work();
    if (!sd_prepare_card()) return;

    sunrise_sd_partition_t parts[SD_BROWSE_PARTITION_MAX];
    uint8_t count = sunrise_sd_list_supported_partitions(parts, SD_BROWSE_PARTITION_MAX);
    if (!count) return;

    int index = sd_find_partition_index(parts, count, sd_browse_partition ? sd_browse_partition : sd_mounted_partition);
    index++;
    if ((uint8_t)index >= count) index = 0;

    sd_browse_partition = parts[index].number;
    move_src_valid = false;
    sd_save_browse_partition(sd_browse_partition);
    sd_unmount_card();
    (void)sd_mount_card();
    set_root_path();
    browse_source_mode = SOURCE_MODE_SD;
    fh_menu_window_active = false;
    memset(filter_query, 0, sizeof(filter_query));
    refresh_requested = true;
    ctrl_ack_value = 1;
}

static bool flash_store_delete_entry(uint16_t record_index);

// D on a folder: remove it only when it is empty (f_unlink refuses otherwise).
// CTRL_MAPPER tells the menu why a delete failed (DELETE_ERR_*).
static void __noinline process_delete_folder_request(const char *name) {
    char path[SD_PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s/%s", is_root_path(sd_current_path) ? "" : sd_current_path, name);

    ctrl_mapper_value = DELETE_ERR_IO;
    if (is_excluded_folder(name) || !sd_mount_card() || written <= 0 || (size_t)written >= sizeof(path)) {
        ctrl_cmd_state = 0;
        return;
    }
    sd_activity_note();
    FRESULT fr = f_unlink(path);
    if (fr == FR_OK) {
        printf("RMDIR: %s removed\n", path);
        ctrl_mapper_value = 0;
        refresh_requested = true;
        ctrl_ack_value = 1;
    } else {
        printf("RMDIR: %s failed fr=%d\n", path, (int)fr);
        if (fr == FR_DENIED) {
            ctrl_mapper_value = DELETE_ERR_NOT_EMPTY;
        }
        ctrl_cmd_state = 0;
    }
}

static void process_delete_sd_file_request(void) {
    ctrl_ack_value = 0;
    ctrl_mapper_value = 0;
    cancel_refresh_work();

    uint16_t index = query_filtered_index();
    if (index >= total_record_count) {
        ctrl_cmd_state = 0;
        return;
    }

    uint16_t record_index = filtered_indices[index];
    if (record_index >= full_record_count) {
        ctrl_cmd_state = 0;
        return;
    }
    if ((records[record_index].Mapper & FOLDER_FLAG) != 0) {
        char folder[sizeof(records[0].Name) + 1];
        memcpy(folder, records[record_index].Name, sizeof(records[0].Name));
        folder[sizeof(records[0].Name)] = '\0';
        process_delete_folder_request(folder);
        return;
    }

    if ((records[record_index].Mapper & SOURCE_SD_FLAG) == 0) {
        if (flash_store_delete_entry(record_index)) {
            refresh_requested = true;
            ctrl_ack_value = 1;
        } else {
            ctrl_cmd_state = 0;
        }
        return;
    }

    if (!sd_mount_card() || sd_path_offsets[record_index] == 0xFFFF) {
        ctrl_cmd_state = 0;
        return;
    }

    char pvc_path[SD_PATH_MAX];
    bool has_pvc_path = build_pvc_options_path(record_index, pvc_path, sizeof(pvc_path));
    sd_activity_note();
    if (f_unlink(sd_path_buffer + sd_path_offsets[record_index]) == FR_OK) {
        refresh_requested = true;
        FRESULT pvc_result = has_pvc_path ? f_unlink(pvc_path) : FR_NO_FILE;
        if (pvc_result == FR_OK || pvc_result == FR_NO_FILE || pvc_result == FR_NO_PATH) {
            ctrl_ack_value = 1;
        } else {
            ctrl_cmd_state = 0;
        }
    } else {
        ctrl_cmd_state = 0;
    }
}

// -----------------------------------------------------------------------
// Flash ROM store: F copies a microSD ROM into the flash ROM area and D
// removes a flash entry.
//
// Layout, relative to flash_rom (__flash_binary_end rounded up to 4 KB):
//   [menu ROM][config area: 80-byte slots][hidden payloads][ROM images...]
// A copied image is written 4 KB aligned into the first gap between live
// entries that can hold it, and only then is its entry appended to the next
// empty (all 0xFF) config slot, so an interrupted copy leaves no entry behind.
// Deleting an entry programs its first name byte to 0x00. Neither needs an
// erase of the config area; only once every slot has been consumed are the
// four config sectors rewritten with the live entries.
// -----------------------------------------------------------------------
#define FLASH_STORE_SIZE      PICO_FLASH_SIZE_BYTES
#define FLASH_CONFIG_SLOTS    (CONFIG_AREA_SIZE / ROM_RECORD_SIZE)
#define FLASH_ROM_AREA_OFFSET (MSXAUDIO_BIOS_FLASH_OFFSET + MSXAUDIO_BIOS_ROM_SIZE)
#define FLASH_RECORD_DELETED  0x00u
#define FLASH_STORE_CHUNK     2048u
#define FLASH_STORE_BLOCK     65536u

typedef enum {
    FLASH_JOB_IDLE = 0,
    FLASH_JOB_START,
    FLASH_JOB_MATCH,
    FLASH_JOB_WRITE,
    FLASH_JOB_DETECT,
    FLASH_JOB_COMMIT
} flash_job_state_t;

// Program source buffer. It has to be in SRAM: flash and
// PSRAM (both XIP) are unreachable while the flash is being programmed.
static uint8_t flash_store_buf[FLASH_STORE_CHUNK];
// Set when the config area holds more live entries than flash_records[] can
// take (the tool can write up to 138). Space and slots of the unloaded entries
// are unknown, so copying and compaction are refused while it is set.
static bool flash_store_overflow = false;
static volatile flash_job_state_t flash_job_state = FLASH_JOB_IDLE;
static uint16_t flash_job_index = 0;
static uint16_t flash_job_record = 0;
static FIL flash_job_file;
static bool flash_job_file_open = false;
static ROMRecord flash_job_entry;
static uint32_t flash_job_addr = 0;    // Absolute flash offset of the image
static uint32_t flash_job_span = 0;    // Image size rounded up to whole sectors
static uint32_t flash_job_erased = 0;  // Bytes of the span erased so far
static uint32_t flash_job_written = 0; // Image bytes programmed so far
static bool flash_job_show_details = false;
static void flash_store_update_space(void);
static uint8_t __no_inline_not_in_flash_func(menu_read_byte)(uint16_t addr, bool *in_window);
static inline uint16_t __not_in_flash_func(pio_build_token)(bool drive, uint8_t data);

static inline uint32_t flash_store_align_up(uint32_t value, uint32_t align) {
    return (value + align - 1u) & ~(align - 1u);
}

static inline uint32_t flash_store_base(void) {
    return (uint32_t)((uintptr_t)flash_rom - XIP_BASE);
}

static inline uint32_t flash_store_config_base(void) {
    return flash_store_base() + MENU_ROM_SIZE;
}

// Erase (data == NULL) or program a flash range from SRAM with interrupts off.
// Core 1 must already be stopped. The SDK re-enters XIP with the boot-time QMI
// settings, so the faster flash timing set in main() and the PSRAM (CS1)
// window setup are put back before anything touches XIP again.
static void __no_inline_not_in_flash_func(flash_store_op)(uint32_t addr, const uint8_t *data, uint32_t len) {
    uint32_t m0_timing = qmi_hw->m[0].timing;
    uint32_t m1_timing = qmi_hw->m[1].timing;
    uint32_t m1_rfmt = qmi_hw->m[1].rfmt;
    uint32_t m1_rcmd = qmi_hw->m[1].rcmd;
    uint32_t m1_wfmt = qmi_hw->m[1].wfmt;
    uint32_t m1_wcmd = qmi_hw->m[1].wcmd;
    uint32_t xip_ctrl = xip_ctrl_hw->ctrl;
    uint32_t irq_state = save_and_disable_interrupts();
    if (data) {
        flash_range_program(addr, data, len);
    } else {
        flash_range_erase(addr, len);
    }
    qmi_hw->m[0].timing = m0_timing;
    qmi_hw->m[1].timing = m1_timing;
    qmi_hw->m[1].rfmt = m1_rfmt;
    qmi_hw->m[1].rcmd = m1_rcmd;
    qmi_hw->m[1].wfmt = m1_wfmt;
    qmi_hw->m[1].wcmd = m1_wcmd;
    xip_ctrl_hw->ctrl = xip_ctrl;
    restore_interrupts(irq_state);
}

static void flash_store_serialize(const ROMRecord *rec, uint8_t *out) {
    memset(out, 0, ROM_NAME_MAX);
    memcpy(out, rec->Name, strnlen(rec->Name, ROM_NAME_MAX));
    out[ROM_NAME_MAX] = rec->Mapper;
    write_u32_le(out + ROM_NAME_MAX + 1, (uint32_t)rec->Size);
    write_u32_le(out + ROM_NAME_MAX + 5, (uint32_t)rec->Offset);
}

// Read the flash entries from the config area, skipping deleted slots.
static void flash_store_load_records(void) {
    const uint8_t *slot_ptr = flash_rom + MENU_ROM_SIZE;
    uint16_t count = 0;
    uint16_t slot = 0;
    flash_store_overflow = false;
    for (; slot < FLASH_CONFIG_SLOTS; slot++, slot_ptr += ROM_RECORD_SIZE) {
        if (isEndOfData(slot_ptr)) {
            break;
        }
        if (slot_ptr[0] == FLASH_RECORD_DELETED) {
            continue;
        }
        if (count >= MAX_FLASH_RECORDS) {
            flash_store_overflow = true;
            continue;
        }
        char flash_name[ROM_NAME_MAX + 1];
        memcpy(flash_name, slot_ptr, ROM_NAME_MAX);
        flash_name[ROM_NAME_MAX] = '\0';
        ROMRecord *rec = &flash_records[count];
        memset(rec->Name, 0, sizeof(rec->Name));
        trim_name_copy(rec->Name, flash_name);
        rec->Mapper = slot_ptr[ROM_NAME_MAX];
        rec->Size = read_ulong(slot_ptr + ROM_NAME_MAX + 1);
        rec->Offset = read_ulong(slot_ptr + ROM_NAME_MAX + 5);
        flash_record_slot[count] = (uint8_t)slot;
        count++;
    }
    flash_slots_used = slot;
    flash_record_count = count;
    flash_store_update_space();
}

// Name comparison as the microSD card sees it: case-insensitive, and bounded
// because a full 71-character flash name has no terminator.
static bool flash_names_equal(const char *a, const char *b) {
    for (size_t i = 0; i < ROM_NAME_MAX; i++) {
        if (toupper((unsigned char)a[i]) != toupper((unsigned char)b[i])) {
            return false;
        }
        if (a[i] == '\0') {
            return true;
        }
    }
    return true;
}

static int flash_store_find_entry(const ROMRecord *rec) {
    for (uint16_t i = 0; i < flash_record_count; i++) {
        const ROMRecord *entry = &flash_records[i];
        if (entry->Offset == rec->Offset && entry->Size == rec->Size &&
            strncmp(entry->Name, rec->Name, ROM_NAME_MAX) == 0) {
            return (int)i;
        }
    }
    return -1;
}

// Program bytes at any flash offset, one page at a time. The rest of each page
// is programmed as 0xFF, which leaves the existing contents untouched.
static bool flash_store_patch(uint32_t addr, const uint8_t *data, uint32_t len) {
    uint32_t pos = addr;
    uint32_t done = 0;
    while (done < len) {
        uint32_t page = pos & ~(FLASH_PAGE_SIZE - 1u);
        uint32_t count = page + FLASH_PAGE_SIZE - pos;
        if (count > len - done) {
            count = len - done;
        }
        memset(flash_store_buf, 0xFF, FLASH_PAGE_SIZE);
        memcpy(flash_store_buf + (pos - page), data + done, count);
        flash_store_op(page, flash_store_buf, FLASH_PAGE_SIZE);
        pos += count;
        done += count;
    }
    return memcmp((const void *)(XIP_BASE + addr), data, len) == 0;
}

// Rewrite the config area with only the live entries. The tool starts the menu
// ROM on a sector boundary, so the config area is exactly four sectors of its
// own and nothing else is erased. The new contents are staged in PSRAM.
static bool flash_store_compact(void) {
    uint32_t cfg = flash_store_config_base();
    if ((cfg & (FLASH_SECTOR_SIZE - 1u)) != 0 || flash_store_overflow ||
        !psram_bring_up_once() || !sd_rom_region.ptr || sd_rom_region.size < CONFIG_AREA_SIZE) {
        return false;
    }
    uint8_t *stage = sd_rom_region.ptr;
    printf("FLASHSTORE: compacting %u live of %u slots\n", (unsigned)flash_record_count, (unsigned)flash_slots_used);
    memset(stage, 0xFF, CONFIG_AREA_SIZE);
    for (uint16_t i = 0; i < flash_record_count; i++) {
        flash_store_serialize(&flash_records[i], stage + (uint32_t)i * ROM_RECORD_SIZE);
    }
    for (uint32_t sector = 0; sector < CONFIG_AREA_SIZE; sector += FLASH_SECTOR_SIZE) {
        flash_store_op(cfg + sector, NULL, FLASH_SECTOR_SIZE);
        for (uint32_t done = 0; done < FLASH_SECTOR_SIZE; done += FLASH_STORE_CHUNK) {
            memcpy(flash_store_buf, stage + sector + done, FLASH_STORE_CHUNK);
            flash_store_op(cfg + sector + done, flash_store_buf, FLASH_STORE_CHUNK);
        }
    }
    bool ok = memcmp((const void *)(XIP_BASE + cfg), stage, CONFIG_AREA_SIZE) == 0;
    if (!ok) {
        printf("FLASHSTORE: compaction verify failed\n");
    }
    flash_store_load_records();
    return ok;
}

// Allocation and capacity reporting use the same sector-safe gaps.
static bool flash_store_next_gap(uint32_t *cursor, uint32_t *length) {
    uint32_t base = flash_store_base();
    uint32_t limit = FLASH_STORE_SIZE & ~(FLASH_SECTOR_SIZE - 1u);
    while (*cursor < limit) {
        uint32_t next = limit;
        uint32_t after = *cursor;
        for (uint16_t i = 0; i < flash_record_count; i++) {
            const ROMRecord *rec = &flash_records[i];
            if (rec->Size == 0) {
                continue;
            }
            uint32_t start = base + (uint32_t)rec->Offset;
            uint32_t end = flash_store_align_up(start + (uint32_t)rec->Size, FLASH_SECTOR_SIZE);
            start &= ~(FLASH_SECTOR_SIZE - 1u);
            if (start <= *cursor && end > after) {
                after = end;
            } else if (start > *cursor && start < next) {
                next = start;
            }
        }
        if (after == *cursor) {
            *length = next - *cursor;
            return true;
        }
        *cursor = after;
    }
    return false;
}

static bool flash_store_find_space(uint32_t size, uint32_t *out_addr) {
    if (size == 0 || size > FLASH_STORE_SIZE || flash_store_overflow) {
        return false;
    }
    uint32_t span = flash_store_align_up(size, FLASH_SECTOR_SIZE);
    uint32_t cursor = flash_store_align_up(flash_store_base() + FLASH_ROM_AREA_OFFSET, FLASH_SECTOR_SIZE);
    uint32_t length;
    while (flash_store_next_gap(&cursor, &length)) {
        if (length >= span) {
            *out_addr = cursor;
            return true;
        }
        cursor += length;
    }
    return false;
}

static void flash_store_update_space(void) {
    uint32_t total = 0;
    uint32_t largest = 0;
    uint32_t cursor = flash_store_align_up(flash_store_base() + FLASH_ROM_AREA_OFFSET, FLASH_SECTOR_SIZE);
    uint32_t length;
    if (!flash_store_overflow) {
        while (flash_store_next_gap(&cursor, &length)) {
            total += length;
            if (length > largest) largest = length;
            cursor += length;
        }
    }
    flash_free_kb = flash_store_overflow ? UINT16_MAX : (uint16_t)(total / 1024u);
    flash_largest_kb = (uint16_t)(largest / 1024u);
}

// Mark a config slot as deleted by programming its first name byte to 0x00.
static bool flash_store_tombstone(uint8_t slot) {
    uint8_t tombstone = FLASH_RECORD_DELETED;
    return flash_store_patch(flash_store_config_base() + (uint32_t)slot * ROM_RECORD_SIZE, &tombstone, 1u);
}

// Program rec into the next empty config slot. The caller re-reads the list.
static bool flash_store_append(const ROMRecord *rec) {
    uint16_t slot = flash_slots_used;
    if (slot >= FLASH_CONFIG_SLOTS) {
        return false;
    }
    uint8_t entry[ROM_RECORD_SIZE];
    flash_store_serialize(rec, entry);
    // Any programming attempt dirties the slot, so it is consumed either way.
    flash_slots_used = (uint16_t)(slot + 1u);
    if (!flash_store_patch(flash_store_config_base() + (uint32_t)slot * ROM_RECORD_SIZE, entry, ROM_RECORD_SIZE)) {
        printf("FLASHSTORE: entry write failed slot=%u\n", (unsigned)slot);
        return false;
    }
    return true;
}

static bool flash_store_delete_entry(uint16_t record_index) {
    if (flash_job_state != FLASH_JOB_IDLE) {
        return false;
    }
    int entry = flash_store_find_entry(&records[record_index]);
    if (entry < 0) {
        return false;
    }
    quiesce_mp3_core1_before_sd_work();

    if (!flash_store_tombstone(flash_record_slot[entry])) {
        printf("FLASHSTORE: delete failed slot=%u\n", (unsigned)flash_record_slot[entry]);
        return false;
    }
    printf("FLASHSTORE: deleted '%s' slot=%u\n", flash_records[entry].Name, (unsigned)flash_record_slot[entry]);

    // The entry's .PVC options go with it, as for a deleted microSD file.
    char pvc_path[SD_PATH_MAX];
    if (build_pvc_options_path(record_index, pvc_path, sizeof(pvc_path)) && sd_mount_card()) {
        sd_activity_note();
        (void)f_unlink(pvc_path);
    }

    // Re-read the list from flash: an entry the 128-entry list could not hold
    // before may fit now.
    flash_store_load_records();
    return true;
}

static void __noinline process_copy_to_flash_request(bool show_details) {
    ctrl_ack_value = 0;
    ctrl_mapper_value = 0;
    if (flash_job_state != FLASH_JOB_IDLE) {
        printf("FLASHSTORE: another storage operation is running\n");
        ctrl_mapper_value = FLASH_COPY_IO;
        ctrl_cmd_state = 0;
        return;
    }
    cancel_refresh_work();
    flash_job_show_details = show_details;
    flash_job_index = query_filtered_index();
    flash_job_state = FLASH_JOB_START;
}

static bool flash_job_start(void) {
    quiesce_mp3_core1_before_sd_work();
    ctrl_mapper_value = FLASH_COPY_IO;
    if (!sd_mount_card() || flash_job_index >= total_record_count) {
        printf("FLASHSTORE: microSD or selected entry unavailable\n");
        return false;
    }
    uint16_t record_index = filtered_indices[flash_job_index];
    if (record_index >= full_record_count || sd_path_offsets[record_index] == 0xFFFF) {
        printf("FLASHSTORE: selected entry has no microSD path\n");
        return false;
    }
    ROMRecord *rec = &records[record_index];
    if ((rec->Mapper & SOURCE_SD_FLAG) == 0 || (rec->Mapper & (FOLDER_FLAG | MP3_FLAG)) != 0 ||
        rec->Size < MIN_ROM_SIZE) {
        printf("FLASHSTORE: selected entry is not a supported ROM\n");
        ctrl_mapper_value = FLASH_COPY_MAPPER;
        return false;
    }
    uint32_t first = flash_store_align_up(flash_store_base() + FLASH_ROM_AREA_OFFSET, FLASH_SECTOR_SIZE);
    if (first >= FLASH_STORE_SIZE || rec->Size > FLASH_STORE_SIZE - first) {
        printf("FLASHSTORE: ROM exceeds cartridge payload capacity\n");
        ctrl_mapper_value = FLASH_COPY_TOO_LARGE;
        return false;
    }
    int existing = -1;
    for (uint16_t i = 0; i < flash_record_count; i++) {
        if (flash_names_equal(flash_records[i].Name, rec->Name)) {
            if (!flash_job_show_details || flash_records[i].Size != rec->Size) {
                printf("FLASHSTORE: '%s' is already in flash\n", rec->Name);
                ctrl_mapper_value = FLASH_COPY_DUPLICATE;
                return false;
            }
            existing = (int)i;
            break;
        }
    }

    const char *path = sd_path_buffer + sd_path_offsets[record_index];
    if (is_dsk_record(rec)) {
        printf("FLASHSTORE: disk images cannot be copied as ROMs\n");
        ctrl_mapper_value = FLASH_COPY_MAPPER;
        return false;
    }
    if (existing < 0) {
        if (flash_record_count >= MAX_FLASH_RECORDS || flash_store_overflow) {
            printf("FLASHSTORE: flash entry list is full\n");
            ctrl_mapper_value = FLASH_COPY_NO_SPACE;
            return false;
        }
        if (!flash_store_find_space((uint32_t)rec->Size, &flash_job_addr)) {
            printf("FLASHSTORE: no contiguous room for %lu bytes\n", (unsigned long)rec->Size);
            ctrl_mapper_value = FLASH_COPY_NO_SPACE;
            return false;
        }
        if (flash_slots_used >= FLASH_CONFIG_SLOTS && !flash_store_compact()) {
            printf("FLASHSTORE: metadata compaction failed\n");
            return false;
        }
    } else {
        flash_job_addr = flash_store_base() + (uint32_t)flash_records[existing].Offset;
    }

    sd_activity_note();
    if (f_open(&flash_job_file, path, FA_READ) != FR_OK) {
        printf("FLASHSTORE: cannot open %s\n", path);
        return false;
    }
    flash_job_file_open = true;
    if (f_size(&flash_job_file) != rec->Size) {
        printf("FLASHSTORE: file size changed for %s\n", path);
        return false;
    }
    memset(&flash_job_entry, 0, sizeof(flash_job_entry));
    memcpy(flash_job_entry.Name, rec->Name, strnlen(rec->Name, ROM_NAME_MAX));
    flash_job_entry.Mapper = mapper_code_from_record_byte(rec->Mapper);
    flash_job_entry.Size = rec->Size;
    flash_job_entry.Offset = flash_job_addr - flash_store_base();
    flash_job_record = record_index;
    flash_job_span = flash_store_align_up((uint32_t)rec->Size, FLASH_SECTOR_SIZE);
    flash_job_erased = 0;
    flash_job_written = 0;
    ctrl_mapper_value = 0;
    if (existing >= 0) {
        flash_job_state = FLASH_JOB_MATCH;
        printf("FLASHSTORE: checking existing '%s'\n", rec->Name);
        return true;
    }
    printf("FLASHSTORE: copying %s (%lu bytes) to 0x%08lx\n", path,
           (unsigned long)rec->Size, (unsigned long)flash_job_addr);
    return true;
}

static bool flash_job_match_step(void) {
    uint32_t size = (uint32_t)flash_job_entry.Size;
    uint32_t stop = flash_job_written + FLASH_SECTOR_SIZE;
    if (stop > size) stop = size;
    while (flash_job_written < stop) {
        uint32_t want = stop - flash_job_written;
        if (want > FLASH_STORE_CHUNK) want = FLASH_STORE_CHUNK;
        UINT br = 0;
        sd_activity_note();
        if (f_read(&flash_job_file, flash_store_buf, want, &br) != FR_OK || br != want) {
            printf("FLASHSTORE: existing-image check read failed\n");
            ctrl_mapper_value = FLASH_COPY_IO;
            return false;
        }
        if (memcmp((const void *)(XIP_BASE + flash_job_addr + flash_job_written), flash_store_buf, want) != 0) {
            printf("FLASHSTORE: another image already uses '%s'\n", flash_job_entry.Name);
            ctrl_mapper_value = FLASH_COPY_DUPLICATE;
            return false;
        }
        flash_job_written += want;
    }
    ctrl_mapper_value = (uint8_t)((flash_job_written * 100u) / size);
    return true;
}

// One erase (4 KB sector, or a 64 KB block when aligned) or one sector of
// programming per call, so the MSX keeps running between steps.
static bool flash_job_write_step(void) {
    uint32_t size = (uint32_t)flash_job_entry.Size;
    if (flash_job_written >= flash_job_erased) {
        uint32_t addr = flash_job_addr + flash_job_erased;
        uint32_t len = FLASH_SECTOR_SIZE;
        if ((addr & (FLASH_STORE_BLOCK - 1u)) == 0 && flash_job_span - flash_job_erased >= FLASH_STORE_BLOCK) {
            len = FLASH_STORE_BLOCK;
        }
        flash_store_op(addr, NULL, len);
        flash_job_erased += len;
        return true;
    }

    uint32_t stop = flash_job_written + FLASH_SECTOR_SIZE;
    if (stop > flash_job_erased) {
        stop = flash_job_erased;
    }
    while (flash_job_written < stop && flash_job_written < size) {
        uint32_t want = size - flash_job_written;
        if (want > stop - flash_job_written) {
            want = stop - flash_job_written;
        }
        if (want > FLASH_STORE_CHUNK) {
            want = FLASH_STORE_CHUNK;
        }
        UINT br = 0;
        sd_activity_note();
        if (f_read(&flash_job_file, flash_store_buf, want, &br) != FR_OK || br != want) {
            printf("FLASHSTORE: read failed at %lu\n", (unsigned long)flash_job_written);
            return false;
        }
        uint32_t len = flash_store_align_up(want, FLASH_PAGE_SIZE);
        if (len > want) {
            memset(flash_store_buf + want, 0xFF, len - want);
        }
        uint32_t addr = flash_job_addr + flash_job_written;
        flash_store_op(addr, flash_store_buf, len);
        if (memcmp((const void *)(XIP_BASE + addr), flash_store_buf, want) != 0) {
            printf("FLASHSTORE: verify failed at 0x%08lx\n", (unsigned long)addr);
            return false;
        }
        flash_job_written += want;
    }
    // The cartridge's 16 MB flash bounds written * 100 below UINT32_MAX.
    ctrl_mapper_value = (uint8_t)((flash_job_written * 100u) / size);
    if (flash_job_written >= size) {
        ctrl_mapper_value = FLASH_COPY_DETECTING;
        flash_job_state = FLASH_JOB_DETECT;
    }
    return true;
}

static void flash_job_service_msx_reads(void) {
    while (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read)) {
        uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
        bool in_window;
        uint8_t data = menu_read_byte(addr, &in_window);
        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

static uint32_t flash_job_mapper_reader(void *user, uint32_t offset, void *buf, uint32_t len) {
    uint32_t got = mapper_detect_membuf_reader(user, offset, buf, len);
    flash_job_service_msx_reads();
    return got;
}

static bool flash_job_detect_mapper(void) {
    uint8_t mapper = flash_job_entry.Mapper;
    if (mapper == 0) {
        const char *path = sd_path_buffer + sd_path_offsets[flash_job_record];
        mapper = mapper_number_from_filename(basename_from_path(path));
    }
    if (mapper == 0) {
        mapper_detect_membuf_t image = {
            .data = (const uint8_t *)(XIP_BASE + flash_job_addr),
            .size = (uint32_t)flash_job_entry.Size
        };
        mapper = mapper_detect_stream(image.size, flash_job_mapper_reader, &image);
    }
    if (mapper == 0 || mapper == MAPPER_DSK || is_system_mapper(mapper)) {
        printf("FLASHSTORE: copied image has unsupported mapper %u\n", (unsigned)mapper);
        ctrl_mapper_value = FLASH_COPY_MAPPER;
        return false;
    }
    flash_job_entry.Mapper = mapper;
    ctrl_mapper_value = 100;
    printf("FLASHSTORE: copied image mapper %u\n", (unsigned)mapper);
    return true;
}

// Carry the ROM's .PVC options over to the new flash entry.
static void flash_job_copy_options(void) {
    char src[SD_PATH_MAX];
    char dst[SD_PATH_MAX];
    if (!build_pvc_options_path(flash_job_record, src, sizeof(src))) {
        return;
    }
    int written = snprintf(dst, sizeof(dst), "/%s.flash.PVC", flash_job_entry.Name);
    if (written <= 0 || (size_t)written >= sizeof(dst)) {
        return;
    }
    FIL file;
    uint8_t data[64];
    UINT br = 0;
    UINT bw = 0;
    sd_activity_note();
    if (f_open(&file, src, FA_READ) != FR_OK) {
        return;
    }
    FRESULT fr = f_read(&file, data, sizeof(data), &br);
    f_close(&file);
    if (fr != FR_OK || br == 0 || f_open(&file, dst, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
        return;
    }
    (void)f_write(&file, data, br, &bw);
    f_close(&file);
}

static bool flash_job_commit(void) {
    FRESULT fr = f_close(&flash_job_file);
    flash_job_file_open = false;
    if (fr != FR_OK) {
        printf("FLASHSTORE: source close failed: %u\n", (unsigned)fr);
        return false;
    }

    uint16_t slot = flash_slots_used;
    if (flash_record_count >= MAX_FLASH_RECORDS || flash_store_overflow) {
        return false;
    }
    bool ok = flash_store_append(&flash_job_entry);
    // Re-read the list either way: a failed write may still have dirtied the slot.
    flash_store_load_records();
    if (!ok) {
        return false;
    }
    flash_job_copy_options();
    printf("FLASHSTORE: stored '%s' slot=%u\n", flash_job_entry.Name, (unsigned)slot);
    return true;
}

static void flash_job_finish(bool ok) {
    if (flash_job_file_open) {
        FRESULT fr = f_close(&flash_job_file);
        if (fr != FR_OK) {
            printf("FLASHSTORE: cleanup close failed: %u\n", (unsigned)fr);
            ok = false;
        }
        flash_job_file_open = false;
    }
    flash_job_state = FLASH_JOB_IDLE;
    if (ok) {
        if (flash_job_show_details) {
            browse_source_mode = SOURCE_MODE_FLASH;
            set_root_path();
        }
        ctrl_ack_value = flash_job_show_details ? 0 : 1;
        // Keep the command busy until the refreshed list contains the entry.
        refresh_requested = true;
    } else {
        flash_job_show_details = false;
        if (ctrl_mapper_value < FLASH_COPY_NO_SPACE) ctrl_mapper_value = FLASH_COPY_IO;
        ctrl_ack_value = 0;
        ctrl_cmd_state = 0;
    }
}

static void resolve_flash_copy_match(void) {
    if (!flash_job_show_details) return;
    flash_job_show_details = false;
    match_index = 0xFFFF;
    for (uint16_t i = 0; i < total_record_count; i++) {
        uint16_t record_index = filtered_indices[i];
        if (record_index >= full_record_count) continue;
        const ROMRecord *rec = &records[record_index];
        if ((rec->Mapper & SOURCE_SD_FLAG) == 0 &&
            rec->Offset == flash_job_entry.Offset && rec->Size == flash_job_entry.Size) {
            match_index = i;
            ctrl_ack_value = CTRL_MAGIC;
            return;
        }
    }
    printf("FLASHSTORE: copied entry missing from refreshed flash list\n");
    ctrl_mapper_value = FLASH_COPY_IO;
    ctrl_ack_value = 0;
}

// The menu loop calls this whenever the PIO read FIFO is empty, which happens
// between every two MSX bus reads. Without a pause the next step would start
// right after the Pico answers a single read, and the MSX (running its menu
// from the cartridge) would be starved until the copy ends, never getting to
// draw the progress. Each step is therefore followed by a short MSX time slice.
#define FLASH_JOB_YIELD_US 1000u
static uint32_t flash_job_resume_us = 0;

static void __noinline flash_job_background_work(void) {
    if ((int32_t)(time_us_32() - flash_job_resume_us) < 0) {
        return;
    }
    switch (flash_job_state) {
        case FLASH_JOB_START:
            if (flash_job_start()) {
                if (flash_job_state == FLASH_JOB_START) flash_job_state = FLASH_JOB_WRITE;
            } else {
                flash_job_finish(false);
            }
            break;
        case FLASH_JOB_MATCH:
            if (!flash_job_match_step()) {
                flash_job_finish(false);
            } else if (flash_job_written >= flash_job_entry.Size) {
                flash_job_finish(true);
            }
            break;
        case FLASH_JOB_WRITE:
            if (!flash_job_write_step()) {
                flash_job_finish(false);
            }
            break;
        case FLASH_JOB_DETECT:
            if (flash_job_detect_mapper()) {
                flash_job_state = FLASH_JOB_COMMIT;
            } else {
                flash_job_finish(false);
            }
            break;
        case FLASH_JOB_COMMIT:
            flash_job_finish(flash_job_commit());
            break;
        default:
            flash_job_state = FLASH_JOB_IDLE;
            break;
    }
    flash_job_resume_us = time_us_32() + FLASH_JOB_YIELD_US;
}

// -----------------------------------------------------------------------
// Rename (R): microSD ROM/DSK files and flash entries.
//
// The menu writes the new name (NUL terminated) to the start of the data
// window (DATA_BASE_ADDR), then sends CMD_RENAME_ENTRY with the list index in
// the query buffer. After the list is rebuilt, match_index points at the
// renamed entry and ctrl_ack_value is CTRL_MAGIC, so the menu keeps the cursor
// on it.
// -----------------------------------------------------------------------
#define RENAME_NAME_MAX (ROM_NAME_MAX - 1u) // Longest name: matches the microSD record name field

static char rename_buf[ROM_NAME_MAX];
static bool rename_select_pending = false;
static bool rename_select_sd = false;
static bool rename_select_folder = false;
static uint32_t rename_select_size = 0;

static void flash_store_build_path(const char *rom_name);
static char flash_image_path[SD_PATH_MAX];

// Trim the requested name and reject anything a FAT name or the menu cannot
// hold. Names are printable ASCII without \ / : * ? " < > |.
static bool rename_clean_name(char *name) {
    static const char reserved[] = "\\/:*?\"<>|";
    name[RENAME_NAME_MAX] = '\0';
    char *start = name;
    while (*start == ' ') {
        start++;
    }
    size_t len = strlen(start);
    // Trailing dots and spaces are dropped by FAT.
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '.')) {
        len--;
    }
    if (len == 0) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)start[i];
        if (c < 0x20u || c > 0x7Eu || strchr(reserved, (char)c) != NULL) {
            return false;
        }
    }
    memmove(name, start, len);
    name[len] = '\0';
    return true;
}

// New path for a microSD ROM/DSK renamed to name: same folder, and the mapper
// tag and extension of the old file name are kept.
static bool build_renamed_path(const char *old_path, const char *name, char *out, size_t out_size) {
    const char *base = basename_from_path(old_path);
    const char *suffix = base + display_name_length(base);
    int written = snprintf(out, out_size, "%.*s%s%s", (int)(base - old_path), old_path, name, suffix);
    return written > 0 && (size_t)written < out_size;
}

// Move an optional sidecar file along with its ROM. A missing sidecar is not an
// error. replace_stale lets a file already using the new name be replaced; it
// is only safe where that file cannot belong to another live ROM.
static void sd_rename_sidecar(const char *from, const char *to, bool replace_stale) {
    if (strcmp(from, to) == 0) {
        return;
    }
    sd_activity_note();
    if (f_rename(from, to) == FR_EXIST && replace_stale && f_unlink(to) == FR_OK) {
        (void)f_rename(from, to);
    }
}

// True when the ROM runs as ASC16X-FR: from its list mapper (file name tag or a
// mapper chosen this session) or from the mapper saved in its .PVC options.
static bool __noinline rom_uses_flashrom(const ROMRecord *rec, const char *pvc_path) {
    if (mapper_code_from_record_byte(rec->Mapper) == MAPPER_ASCII16X_FR) {
        return true;
    }
    FIL fil;
    uint8_t data[PVC_OPTIONS_MAPPER_SIZE];
    UINT br = 0;
    if (!pvc_path || f_open(&fil, pvc_path, FA_READ) != FR_OK) {
        return false;
    }
    sd_activity_note();
    FRESULT fr = f_read(&fil, data, sizeof(data), &br);
    f_close(&fil);
    return fr == FR_OK && br == sizeof(data) &&
           data[0] == PVC_OPTIONS_MAGIC_0 && data[1] == PVC_OPTIONS_MAGIC_1 &&
           data[2] == PVC_OPTIONS_MAGIC_2 && data[3] == PVC_OPTIONS_MAGIC_3 &&
           data[6] == MAPPER_ASCII16X_FR;
}

// ASC16X-FR saves live in "/<name>.FLA", keyed by the name alone, so another
// ROM with the new name may already own that file. Never overwrite it: such a
// rename is refused.
static bool fla_rename_allowed(const char *old_name, const char *new_name, char *scratch) {
    FILINFO info;
    flash_store_build_path(old_name);
    strcpy(scratch, flash_image_path);
    flash_store_build_path(new_name);
    return equals_ignore_case(scratch, flash_image_path) || f_stat(flash_image_path, &info) != FR_OK;
}

static void rename_fla_image(const char *old_name, const char *new_name, char *scratch) {
    flash_store_build_path(old_name);
    strcpy(scratch, flash_image_path);
    flash_store_build_path(new_name);
    sd_rename_sidecar(scratch, flash_image_path, false);
}

// Before a flash entry is renamed: false when its FlashROM save would land on
// another ROM's file. *flashrom tells rename_flash_sidecars() to move the save.
static bool flash_rename_sidecars_allowed(const ROMRecord *rec, const char *old_name, const char *new_name, bool *flashrom) {
    char path[SD_PATH_MAX];
    *flashrom = false;
    if (!sd_mount_card()) {
        return true;
    }
    snprintf(path, sizeof(path), "/%s.flash.PVC", old_name);
    *flashrom = rom_uses_flashrom(rec, path);
    return !*flashrom || fla_rename_allowed(old_name, new_name, path);
}

static void rename_flash_sidecars(const char *old_name, const char *new_name, bool flashrom) {
    char from[SD_PATH_MAX];
    char to[SD_PATH_MAX];
    if (!sd_mount_card()) {
        return;
    }
    snprintf(from, sizeof(from), "/%s.flash.PVC", old_name);
    snprintf(to, sizeof(to), "/%s.flash.PVC", new_name);
    sd_rename_sidecar(from, to, false);
    if (flashrom) {
        rename_fla_image(old_name, new_name, from);
    }
}

// Rename a flash entry: the renamed entry is appended first and the old slot
// deleted afterwards, so a power cut in between leaves a duplicate entry but
// never loses the ROM. The image itself does not move.
static bool flash_store_rename_entry(uint16_t record_index, const char *name) {
    if (flash_job_state != FLASH_JOB_IDLE || flash_store_overflow) {
        return false;
    }
    int entry = flash_store_find_entry(&records[record_index]);
    if (entry < 0) {
        return false;
    }
    if (strncmp(flash_records[entry].Name, name, ROM_NAME_MAX) == 0) {
        return true;
    }
    // Flash entries share name-keyed sidecars on a case-insensitive card.
    for (uint16_t i = 0; i < flash_record_count; i++) {
        if (i != (uint16_t)entry && flash_names_equal(flash_records[i].Name, name)) {
            return false;
        }
    }
    if (flash_slots_used >= FLASH_CONFIG_SLOTS) {
        if (!flash_store_compact()) {
            return false;
        }
        entry = flash_store_find_entry(&records[record_index]);
        if (entry < 0) {
            return false;
        }
    }

    ROMRecord renamed = flash_records[entry];
    char old_name[ROM_NAME_MAX + 1];
    memcpy(old_name, renamed.Name, ROM_NAME_MAX);
    old_name[ROM_NAME_MAX] = '\0';
    memset(renamed.Name, 0, sizeof(renamed.Name));
    memcpy(renamed.Name, name, strnlen(name, RENAME_NAME_MAX));
    uint8_t old_slot = flash_record_slot[entry];
    bool flashrom = false;
    if (!flash_rename_sidecars_allowed(&renamed, old_name, renamed.Name, &flashrom)) {
        printf("FLASHSTORE: rename refused, '%s' already has a FlashROM save\n", renamed.Name);
        return false;
    }

    bool ok = flash_store_append(&renamed) && flash_store_tombstone(old_slot);
    flash_store_load_records();
    if (!ok) {
        return false;
    }
    printf("FLASHSTORE: renamed '%s' to '%s'\n", old_name, renamed.Name);
    rename_flash_sidecars(old_name, renamed.Name, flashrom);
    return true;
}

static bool sd_rename_entry(uint16_t record_index, const char *name) {
    if (sd_path_offsets[record_index] == 0xFFFF || !sd_mount_card()) {
        return false;
    }
    const ROMRecord *rec = &records[record_index];
    const char *old_path = sd_path_buffer + sd_path_offsets[record_index];
    char new_path[SD_PATH_MAX];
    char scratch[SD_PATH_MAX];
    if (!build_renamed_path(old_path, name, new_path, sizeof(new_path))) {
        return false;
    }
    if (strcmp(old_path, new_path) == 0) {
        return true;
    }
    bool is_dsk = is_dsk_record(rec);
    bool has_pvc = sd_pvc_path_from_rom(old_path, is_dsk, scratch, sizeof(scratch));
    bool flashrom = !is_dsk && rom_uses_flashrom(rec, has_pvc ? scratch : NULL);
    if (flashrom && !fla_rename_allowed(rec->Name, name, scratch)) {
        printf("RENAME: refused, '%s' already has a FlashROM save\n", name);
        return false;
    }
    has_pvc = sd_pvc_path_from_rom(old_path, is_dsk, scratch, sizeof(scratch));

    sd_activity_note();
    FRESULT fr = f_rename(old_path, new_path);
    if (fr != FR_OK) {
        printf("RENAME: %s -> %s failed fr=%d\n", old_path, new_path, (int)fr);
        return false;
    }
    printf("RENAME: %s -> %s\n", old_path, new_path);
    // The .PVC sits next to the ROM and is named after its full file name, so
    // a file already using the new .PVC name is an orphan and may be replaced.
    if (has_pvc && sd_pvc_path_from_rom(new_path, is_dsk, new_path, sizeof(new_path))) {
        sd_rename_sidecar(scratch, new_path, true);
    }
    if (flashrom) {
        rename_fla_image(rec->Name, name, scratch);
    }
    return true;
}

// Called from the RAM-resident menu write handler: kept out of line so the
// rename code stays in flash instead of being inlined into SRAM.
static void __noinline process_rename_request(void) {
    ctrl_ack_value = 0;
    cancel_refresh_work();

    bool ok = false;
    uint16_t index = query_filtered_index();
    if (index < total_record_count && rename_clean_name(rename_buf)) {
        uint16_t record_index = filtered_indices[index];
        if (record_index < full_record_count &&
            (records[record_index].Mapper & (FOLDER_FLAG | MP3_FLAG)) == 0) {
            bool sd = (records[record_index].Mapper & SOURCE_SD_FLAG) != 0;
            uint32_t size = (uint32_t)records[record_index].Size;
            quiesce_mp3_core1_before_sd_work();
            ok = sd ? sd_rename_entry(record_index, rename_buf)
                    : flash_store_rename_entry(record_index, rename_buf);
            if (ok) {
                rename_select_sd = sd;
                rename_select_folder = false;
                rename_select_size = size;
                rename_select_pending = true;
            }
        }
    }

    if (ok) {
        // The rebuilt list clears ctrl_cmd_state and resolve_rename_match()
        // reports the renamed entry.
        refresh_requested = true;
        ctrl_ack_value = 1;
    } else {
        ctrl_cmd_state = 0;
    }
}

// FatFs allocates its working buffers with ff_memalloc() and is written to cope
// with a NULL result: dir_clear() (f_mkdir) asks for up to 32 KB and halves the
// request until it fits. The SDK wraps malloc() so a failure panics ("Out of
// memory") and the Pico hangs instead, which is what happened when creating a
// folder on a card with big clusters while the heap (shared with the MP3
// buffers) was a few hundred bytes short. Allocate without the panic wrapper
// (the link wraps ff_memalloc to this) and report a failure as NULL.
extern void *__real_malloc(size_t size);
extern char __StackLimit;

void *__wrap_ff_memalloc(UINT msize) {
    void *block = __real_malloc((size_t)msize);

    if (block != NULL && (char *)block + msize > &__StackLimit) {
        free(block);
        block = NULL;
    }
    return block;
}

// Called from the RAM-resident menu write handler like process_rename_request().
// The menu writes the folder name to the data window; the folder is created in
// the directory currently listed on the browse partition.
static void __noinline process_create_folder_request(void) {
    ctrl_ack_value = 0;
    cancel_refresh_work();

    bool ok = false;
    if (browse_source_mode != SOURCE_MODE_FLASH && rename_clean_name(rename_buf) &&
        !is_excluded_folder(rename_buf)) {
        quiesce_mp3_core1_before_sd_work();
        char path[SD_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s/%s", is_root_path(sd_current_path) ? "" : sd_current_path,
                               rename_buf);
        if (sd_mount_card() && written > 0 && (size_t)written < sizeof(path)) {
            sd_activity_note();
            // Unlike the other writers, f_mkdir used to run without a timestamp
            // override, so FatFs asked the RTC code (which asserts on a time it
            // cannot convert). Stamp it like every other file the firmware creates.
            fatfs_set_fattime_override(file_write_fattime(0u));
            // f_mkdir clears a whole cluster and syncs the volume, which can take
            // seconds on a slow card, and the MSX waits on the bus meanwhile. If
            // the card or driver never answers, reboot the Pico instead of leaving
            // both machines frozen (8 s is the longest the watchdog accepts).
            watchdog_enable(MKDIR_WATCHDOG_MS, true);
            printf("MKDIR: creating %s\n", path);
            uint32_t started_us = time_us_32();
            FRESULT fr = f_mkdir(path);
            watchdog_disable();
            fatfs_set_fattime_override(0u);
            uint32_t elapsed_ms = (time_us_32() - started_us) / 1000u;
            if (fr == FR_OK) {
                printf("MKDIR: %s done in %u ms\n", path, (unsigned)elapsed_ms);
                ok = true;
            } else {
                printf("MKDIR: %s failed fr=%d after %u ms\n", path, (int)fr, (unsigned)elapsed_ms);
            }
        }
    }

    if (ok) {
        rename_select_folder = true;
        rename_select_pending = true;
        refresh_requested = true;
        ctrl_ack_value = 1;
    } else {
        ctrl_cmd_state = 0;
    }
}

// M, step 1: remember the selected microSD file. Only files can be marked.
static void __noinline process_move_mark_request(void) {
    uint16_t index = query_filtered_index();

    ctrl_ack_value = 0;
    move_src_valid = false;
    if (index < total_record_count) {
        move_src_valid = build_rom_source_path(filtered_indices[index], move_src_path, sizeof(move_src_path));
        ctrl_ack_value = move_src_valid;
    }
}

// M, step 2: move the marked file into the directory being browsed. Its .PVC
// options file follows a ROM/DSK. On failure CTRL_MAPPER tells the menu why
// (MOVE_ERR_*) and the file stays marked, except when it already is here.
static void __noinline process_move_paste_request(void) {
    char dest[SD_PATH_MAX];
    const char *name = basename_from_path(move_src_path);
    bool ok = false;

    ctrl_ack_value = 0;
    ctrl_mapper_value = 0;
    cancel_refresh_work();
    if (move_src_valid && browse_source_mode != SOURCE_MODE_FLASH) {
        int written = snprintf(dest, sizeof(dest), "%s/%s", is_root_path(sd_current_path) ? "" : sd_current_path, name);
        if (written <= 0 || (size_t)written >= sizeof(dest)) {
            written = 0;
        }
        if (written && equals_ignore_case(dest, move_src_path)) {
            move_src_valid = false;
            ctrl_mapper_value = MOVE_ERR_SAME;
        } else if (written) {
            FILINFO info;
            quiesce_mp3_core1_before_sd_work();
            if (!sd_mount_card()) {
                // Reported as a plain failure.
            } else if (f_stat(dest, &info) == FR_OK) {
                ctrl_mapper_value = MOVE_ERR_EXISTS;
            } else if (f_stat(move_src_path, &info) == FR_OK) {
                sd_activity_note();
                FRESULT fr = f_rename(move_src_path, dest);
                if (fr == FR_OK) {
                    printf("MOVE: %s -> %s\n", move_src_path, dest);
                    ok = true;
                } else {
                    printf("MOVE: %s -> %s failed fr=%d\n", move_src_path, dest, (int)fr);
                }
            }
            if (ok) {
                char from_pvc[SD_PATH_MAX];
                char to_pvc[SD_PATH_MAX];
                bool is_dsk = has_dsk_extension(name);
                // Audio files have no options file, and "<name>.PVC" may belong to a ROM there.
                if (!has_mp3_extension(name) && !has_wav_extension(name) &&
                    sd_pvc_path_from_rom(move_src_path, is_dsk, from_pvc, sizeof(from_pvc)) &&
                    sd_pvc_path_from_rom(dest, is_dsk, to_pvc, sizeof(to_pvc))) {
                    sd_rename_sidecar(from_pvc, to_pvc, true);
                }
                build_display_name(name, rename_buf, ROM_NAME_MAX);
                rename_select_sd = true;
                rename_select_folder = false;
                rename_select_size = (uint32_t)info.fsize;
                rename_select_pending = true;
                move_src_valid = false;
            }
        }
    }

    if (ok) {
        refresh_requested = true;
        ctrl_ack_value = 1;
    } else {
        ctrl_cmd_state = 0;
    }
}

// File Hunter download folder. It is kept as plain text in PV_DOWNLOAD_DIR_PATH
// on the browse partition ("/" or absent: the root). A folder that was deleted
// or renamed since falls back to the root, which the menu reports.
static void __noinline fh_download_dir_load(void) {
    FIL fil;
    UINT br = 0;
    char text[FH_DOWNLOAD_DIR_MAX + 2u];

    fh_download_dir_loaded = true;
    strcpy(fh_download_dir, "/");
    if (f_open(&fil, PV_DOWNLOAD_DIR_PATH, FA_READ) != FR_OK) {
        return;
    }
    if (f_read(&fil, text, sizeof(text) - 1u, &br) == FR_OK && br > 0u) {
        text[br] = '\0';
        while (br > 1u && (text[br - 1u] == '\r' || text[br - 1u] == '\n' || text[br - 1u] == ' ')) {
            text[--br] = '\0';
        }
        if (text[0] == '/' && br <= FH_DOWNLOAD_DIR_MAX) {
            strcpy(fh_download_dir, text);
        }
    }
    f_close(&fil);
}

// The folder to save in now (card mounted): the saved one while it exists, else
// the root, with *missing set. out holds FH_DOWNLOAD_DIR_MAX + 1 bytes.
static void __noinline fh_download_dir_resolve(char *out, bool *missing) {
    FILINFO info;

    if (!fh_download_dir_loaded) {
        fh_download_dir_load();
    }
    strcpy(out, fh_download_dir);
    *missing = false;
    if (strcmp(out, "/") != 0 && !(f_stat(out, &info) == FR_OK && (info.fattrib & AM_DIR) != 0)) {
        strcpy(out, "/");
        *missing = true;
    }
}

// A: make the folder being browsed the File Hunter download folder.
static void __noinline process_set_download_dir_request(void) {
    ctrl_ack_value = 0;
    ctrl_mapper_value = 0;
    if (browse_source_mode == SOURCE_MODE_SD && sd_mount_card()) {
        size_t length = strlen(sd_current_path);
        if (length > FH_DOWNLOAD_DIR_MAX) {
            ctrl_mapper_value = DOWNLOAD_DIR_ERR_LONG;
            return;
        }
        FIL fil;
        UINT written = 0;
        sd_activity_note();
        fatfs_set_fattime_override(file_write_fattime(0u));
        FRESULT fr = f_open(&fil, PV_DOWNLOAD_DIR_PATH, FA_CREATE_ALWAYS | FA_WRITE);
        if (fr == FR_OK) {
            fr = f_write(&fil, sd_current_path, length, &written);
            if (f_close(&fil) != FR_OK) {
                fr = FR_DISK_ERR;
            }
        }
        fatfs_set_fattime_override(0u);
        if (fr == FR_OK && written == length) {
            strcpy(fh_download_dir, sd_current_path);
            fh_download_dir_loaded = true;
            ctrl_ack_value = 1;
            printf("DOWNLOADDIR: %s\n", fh_download_dir);
        } else {
            ctrl_mapper_value = DOWNLOAD_DIR_ERR_IO;
        }
    }
}

// File Hunter detail screen: the current download folder, ready to print after
// "Folder: " (at most 30 characters; a long path keeps its end).
static void __noinline fh_update_download_dir_text(void) {
    char dir[FH_DOWNLOAD_DIR_MAX + 1u];
    bool missing = false;
    size_t length;

    if (!sd_mount_card()) {
        snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "No microSD card");
        return;
    }
    fh_download_dir_resolve(dir, &missing);
    length = strlen(dir);
    if (missing) {
        snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "/ (folder missing)");
    } else if (length > 30u) {
        snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "...%s", dir + length - 27u);
    } else {
        snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "%s", dir);
    }
}

// Point match_index at the renamed or new entry once the list has been rebuilt.
static void resolve_rename_match(void) {
    if (!rename_select_pending) {
        return;
    }
    rename_select_pending = false;
    match_index = 0xFFFF;
    for (uint16_t i = 0; i < total_record_count; i++) {
        uint16_t record_index = filtered_indices[i];
        if (record_index >= full_record_count) {
            continue;
        }
        ROMRecord const *rec = &records[record_index];
        bool is_folder = (rec->Mapper & FOLDER_FLAG) != 0;
        if (is_folder != rename_select_folder) {
            continue;
        }
        if (is_folder) {
            if (equals_ignore_case(rec->Name, rename_buf)) {
                match_index = i;
                break;
            }
            continue;
        }
        if (((rec->Mapper & SOURCE_SD_FLAG) != 0) != rename_select_sd || (uint32_t)rec->Size != rename_select_size) {
            continue;
        }
        if (strncmp(rec->Name, rename_buf, ROM_NAME_MAX) == 0) {
            match_index = i;
            break;
        }
    }
    ctrl_ack_value = CTRL_MAGIC;
}

static bool sd_is_mounted(void) {
    return sd_mounted && sd_card != NULL;
}

static uint16_t add_folder_record(uint16_t record_index, const char *name) {
    if (record_index >= MAX_ROM_RECORDS) {
        return record_index;
    }
    memset(records[record_index].Name, 0, sizeof(records[record_index].Name));
    strncpy(records[record_index].Name, name, sizeof(records[record_index].Name) - 1);
    records[record_index].Mapper = (unsigned char)(FOLDER_FLAG | SOURCE_SD_FLAG);
    records[record_index].Size = 0;
    records[record_index].Offset = 0;
    sd_path_offsets[record_index] = 0xFFFF;
    return (uint16_t)(record_index + 1);
}

static bool wavegame_asset_exists_in_dir(const char *dir, const char *name) {
    char path[SD_PATH_MAX];
    int written;
    if (!dir || !name || dir[0] == '\0') {
        return false;
    }
    if (strcmp(dir, "/") == 0) {
        written = snprintf(path, sizeof(path), "/%s", name);
    } else {
        written = snprintf(path, sizeof(path), "%s/%s", dir, name);
    }
    if (written <= 0 || (size_t)written >= sizeof(path)) {
        return false;
    }
    FILINFO info;
    return f_stat(path, &info) == FR_OK && !(info.fattrib & AM_DIR) && info.fsize > 0;
}

static bool wavegame_assets_detected_for_record(uint16_t record_index) {
    if (record_index >= full_record_count || sd_path_offsets[record_index] == 0xFFFF) {
        return false;
    }
    ROMRecord const *rec = &records[record_index];
    uint8_t flags = rec->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG | MP3_FLAG);
    if (!(flags & SOURCE_SD_FLAG) || (flags & (FOLDER_FLAG | MP3_FLAG)) || is_system_record(rec)) {
        return false;
    }

    char dir[SD_PATH_MAX];
    const char *rom_path = sd_path_buffer + sd_path_offsets[record_index];
    size_t len = strlen(rom_path);
    if (len == 0 || len >= sizeof(dir)) {
        return false;
    }
    memcpy(dir, rom_path, len + 1);
    char *slash = strrchr(dir, '/');
    if (!slash) {
        return false;
    }
    if (slash == dir) {
        slash[1] = '\0';
    } else {
        *slash = '\0';
    }

    if (wavegame_asset_exists_in_dir(dir, "multi.wav") || wavegame_asset_exists_in_dir(dir, "pause.wav")) {
        return true;
    }
    for (uint8_t i = 0; i < 64; i++) {
        char name[7];
        snprintf(name, sizeof(name), "%02u.wav", (unsigned)i);
        if (wavegame_asset_exists_in_dir(dir, name)) {
            return true;
        }
    }
    return false;
}

static uint16_t add_sd_rom_record(uint16_t record_index, const char *path, const char *filename, uint32_t size, uint8_t mapper) {
    if (record_index >= MAX_ROM_RECORDS) {
        return record_index;
    }
    size_t path_len = strlen(path);
    if (sd_path_buffer_used + path_len + 1 > SD_PATH_BUFFER_SIZE) {
        return record_index;
    }
    sd_path_offsets[record_index] = sd_path_buffer_used;
    memcpy(sd_path_buffer + sd_path_buffer_used, path, path_len + 1);
    sd_path_buffer_used = (uint16_t)(sd_path_buffer_used + path_len + 1);

    char display_name[ROM_NAME_MAX + 1];
    build_display_name(filename, display_name, sizeof(display_name));

    memset(records[record_index].Name, 0, sizeof(records[record_index].Name));
    strncpy(records[record_index].Name, display_name, sizeof(records[record_index].Name) - 1);
    records[record_index].Mapper = (unsigned char)(mapper | SOURCE_SD_FLAG);
    records[record_index].Size = (unsigned long)size;
    records[record_index].Offset = (unsigned long)record_index;
    return (uint16_t)(record_index + 1);
}

static uint16_t add_sd_mp3_record(uint16_t record_index, const char *path, const char *filename, uint32_t size, bool is_wav) {
    if (record_index >= MAX_ROM_RECORDS) {
        return record_index;
    }
    size_t path_len = strlen(path);
    if (sd_path_buffer_used + path_len + 1 > SD_PATH_BUFFER_SIZE) {
        return record_index;
    }
    sd_path_offsets[record_index] = sd_path_buffer_used;
    memcpy(sd_path_buffer + sd_path_buffer_used, path, path_len + 1);
    sd_path_buffer_used = (uint16_t)(sd_path_buffer_used + path_len + 1);

    char display_name[ROM_NAME_MAX + 1];
    build_display_name(filename, display_name, sizeof(display_name));

    memset(records[record_index].Name, 0, sizeof(records[record_index].Name));
    strncpy(records[record_index].Name, display_name, sizeof(records[record_index].Name) - 1);
    records[record_index].Mapper = (unsigned char)(MP3_FLAG | SOURCE_SD_FLAG | (is_wav ? AUDIO_TYPE_WAV : 0u));
    records[record_index].Size = (unsigned long)size;
    records[record_index].Offset = (unsigned long)record_index;
    return (uint16_t)(record_index + 1);
}

static void refresh_records_for_current_path(void) {
    sd_record_count = 0;
    sd_path_buffer_used = 0;
    for (uint16_t i = 0; i < MAX_ROM_RECORDS; i++) {
        sd_path_offsets[i] = 0xFFFF;
    }

    uint16_t record_index = 0;
    bool has_parent = !is_root_path(sd_current_path);

    if (has_parent) {
        record_index = add_folder_record(record_index, "..");
    }

    uint16_t folder_count = record_index;
    if (sd_mount_card()) {
        DIR dir;
        FILINFO fno;
        FRESULT fr = f_opendir(&dir, sd_current_path);
        if (fr == FR_OK) {
            while (record_index < MAX_ROM_RECORDS) {
                fr = f_readdir(&dir, &fno);
                sd_activity_note();
                if (fr != FR_OK || fno.fname[0] == '\0') {
                    break;
                }
                if (!(fno.fattrib & AM_DIR)) {
                    continue;
                }
                if (is_excluded_folder(fno.fname)) {
                    continue;
                }
                record_index = add_folder_record(record_index, fno.fname);
            }
        }
        f_closedir(&dir);

        folder_count = record_index;
        uint16_t folder_sort_start = has_parent ? 1u : 0u;
        if (folder_count > folder_sort_start) {
            sort_records_range(folder_sort_start, (uint16_t)(folder_count - folder_sort_start));
        }

        fr = f_opendir(&dir, sd_current_path);
        if (fr == FR_OK) {
            while (record_index < MAX_ROM_RECORDS) {
                fr = f_readdir(&dir, &fno);
                sd_activity_note();
                if (fr != FR_OK || fno.fname[0] == '\0') {
                    break;
                }
                if (fno.fattrib & AM_DIR) {
                    continue;
                }
                bool is_mp3 = has_mp3_extension(fno.fname);
                bool is_wav = has_wav_extension(fno.fname);
                bool is_rom = has_rom_extension(fno.fname);
                bool is_dsk = has_dsk_extension(fno.fname) && dsk_support_available();
#if EXPLORER_MP3_DISABLED
                // MP3 player temporarily disabled â€” skip MP3 entries.
                if (is_mp3 || is_wav) continue;
#endif

                if (!is_mp3 && !is_wav && !is_rom && !is_dsk) {
                    continue;
                }

                char path[SD_PATH_MAX];
                int written;
                if (is_root_path(sd_current_path)) {
                    written = snprintf(path, sizeof(path), "/%s", fno.fname);
                } else {
                    written = snprintf(path, sizeof(path), "%s/%s", sd_current_path, fno.fname);
                }
                if (written <= 0 || (size_t)written >= sizeof(path)) {
                    continue;
                }

                if (is_mp3 || is_wav) {
                    if (fno.fsize == 0) {
                        continue;
                    }
                    record_index = add_sd_mp3_record(record_index, path, fno.fname, (uint32_t)fno.fsize, is_wav);
                    sd_record_count++;
                    continue;
                }

                if (is_dsk) {
                    if (dsk_size_supported((uint32_t)fno.fsize)) {
                        record_index = add_sd_rom_record(record_index, path, fno.fname, (uint32_t)fno.fsize, MAPPER_DSK);
                        sd_record_count++;
                    }
                    continue;
                }

                if (fno.fsize < MIN_ROM_SIZE) {
                    continue;
                }
                if (fno.fsize > UINT32_MAX) {
                    printf("SDLIST: ROM exceeds the 32-bit menu size field: %s\n", path);
                    continue;
                }

                uint8_t mapper = mapper_number_from_filename(fno.fname);
                record_index = add_sd_rom_record(record_index, path, fno.fname, (uint32_t)fno.fsize, mapper);
                sd_record_count++;
            }
        }
        f_closedir(&dir);
    }

    if (is_root_path(sd_current_path) && flash_record_count > 0) {
        for (uint16_t i = 0; i < flash_record_count && record_index < MAX_ROM_RECORDS; i++) {
            records[record_index] = flash_records[i];
            sd_path_offsets[record_index] = 0xFFFF;
            record_index++;
        }
    }

    uint16_t rom_count = (uint16_t)(record_index - folder_count);
    if (rom_count > 1) {
        uint16_t system_insert = folder_count;
        for (uint16_t i = folder_count; i < record_index; i++) {
            if (is_system_record(&records[i])) {
                swap_records(i, system_insert);
                system_insert++;
            }
        }

        uint16_t system_count = (uint16_t)(system_insert - folder_count);
        uint16_t non_system_count = (uint16_t)(record_index - system_insert);
        if (non_system_count > 1) {
            sort_records_range(system_insert, non_system_count);
        }
    }

    full_record_count = record_index;
    memset(filter_query, 0, sizeof(filter_query));
    apply_filter();
    current_page = 0;
    build_page_buffer(current_page);
}

// Chunked version of refresh_records_for_current_path.
// Processes up to REFRESH_CHUNK_SIZE SD reads per call, then returns false
// to yield back to the MP3 decode loop. Returns true when done (or idle).
static bool refresh_records_chunked(void) {
    FILINFO fno;
    FRESULT fr;

    switch (refresh_state) {
    case REFRESH_IDLE:
        return true;

    case REFRESH_INIT:
        sd_record_count = 0;
        sd_path_buffer_used = 0;
        for (uint16_t i = 0; i < MAX_ROM_RECORDS; i++) {
            sd_path_offsets[i] = 0xFFFF;
        }
        refresh_record_index = 0;
        refresh_has_parent = !is_root_path(sd_current_path);
        if (refresh_has_parent) {
            refresh_record_index = add_folder_record(refresh_record_index, "..");
        }
        refresh_folder_count = refresh_record_index;
        ctrl_status_value = CTRL_MAGIC;
        if (browse_source_mode == SOURCE_MODE_FLASH) {
            refresh_state = REFRESH_FINALIZE;
            return false;
        }
        if (!sd_mount_card()) {
            if (browse_source_mode == SOURCE_MODE_SD) {
                ctrl_status_value = CTRL_STATUS_SD_MISSING;
            }
            refresh_state = REFRESH_FINALIZE;
            return false;
        }
        fr = f_opendir(&refresh_dir, sd_current_path);
        if (fr != FR_OK) {
            if (browse_source_mode == SOURCE_MODE_SD) {
                ctrl_status_value = CTRL_STATUS_SD_MISSING;
            }
            refresh_state = REFRESH_FINALIZE;
            return false;
        }
        refresh_state = REFRESH_SCAN_FOLDERS;
        return false;

    case REFRESH_SCAN_FOLDERS: {
        int reads = 0;
        while (reads < REFRESH_CHUNK_SIZE && refresh_record_index < MAX_ROM_RECORDS) {
            fr = f_readdir(&refresh_dir, &fno);
            reads++;
            sd_activity_note();
            if (fr != FR_OK || fno.fname[0] == '\0') {
                f_closedir(&refresh_dir);
                refresh_state = REFRESH_SORT_FOLDERS;
                return false;
            }
            if (!(fno.fattrib & AM_DIR)) continue;
            if (is_excluded_folder(fno.fname)) continue;
            refresh_record_index = add_folder_record(refresh_record_index, fno.fname);
        }
        if (refresh_record_index >= MAX_ROM_RECORDS) {
            f_closedir(&refresh_dir);
            refresh_state = REFRESH_SORT_FOLDERS;
        }
        return false;
    }

    case REFRESH_SORT_FOLDERS: {
        refresh_folder_count = refresh_record_index;
        uint16_t folder_sort_start = refresh_has_parent ? 1u : 0u;
        if (refresh_folder_count > folder_sort_start) {
            sort_records_range(folder_sort_start, (uint16_t)(refresh_folder_count - folder_sort_start));
        }
        fr = f_opendir(&refresh_dir, sd_current_path);
        if (fr != FR_OK) {
            refresh_state = REFRESH_FINALIZE;
            return false;
        }
        refresh_state = REFRESH_SCAN_FILES;
        return false;
    }

    case REFRESH_SCAN_FILES: {
        int reads = 0;
        while (reads < REFRESH_CHUNK_SIZE && refresh_record_index < MAX_ROM_RECORDS) {
            fr = f_readdir(&refresh_dir, &fno);
            reads++;
            sd_activity_note();
            if (fr != FR_OK || fno.fname[0] == '\0') {
                f_closedir(&refresh_dir);
                refresh_state = REFRESH_FINALIZE;
                return false;
            }
            if (fno.fattrib & AM_DIR) continue;
            bool is_mp3 = has_mp3_extension(fno.fname);
            bool is_wav = has_wav_extension(fno.fname);
            bool is_rom = has_rom_extension(fno.fname);
            bool is_dsk = has_dsk_extension(fno.fname) && dsk_support_available();
#if EXPLORER_MP3_DISABLED
            // MP3 player temporarily disabled â€” skip MP3 entries.
            if (is_mp3 || is_wav) continue;
#endif
            if (!is_mp3 && !is_wav && !is_rom && !is_dsk) continue;

            char path[SD_PATH_MAX];
            int written;
            if (is_root_path(sd_current_path)) {
                written = snprintf(path, sizeof(path), "/%s", fno.fname);
            } else {
                written = snprintf(path, sizeof(path), "%s/%s", sd_current_path, fno.fname);
            }
            if (written <= 0 || (size_t)written >= sizeof(path)) {
                continue;
            }

            if (is_mp3 || is_wav) {
                if (fno.fsize == 0) continue;
                refresh_record_index = add_sd_mp3_record(refresh_record_index, path, fno.fname, (uint32_t)fno.fsize, is_wav);
                sd_record_count++;
                continue;
            }

            if (is_dsk) {
                if (dsk_size_supported((uint32_t)fno.fsize)) {
                    refresh_record_index = add_sd_rom_record(refresh_record_index, path, fno.fname, (uint32_t)fno.fsize, MAPPER_DSK);
                    sd_record_count++;
                }
                continue;
            }

            if (fno.fsize < MIN_ROM_SIZE) continue;
            if (fno.fsize > UINT32_MAX) {
                printf("SDLIST: ROM exceeds the 32-bit menu size field: %s\n", path);
                continue;
            }

            uint8_t mapper = mapper_number_from_filename(fno.fname);
            refresh_record_index = add_sd_rom_record(refresh_record_index, path, fno.fname, (uint32_t)fno.fsize, mapper);
            sd_record_count++;
        }
        if (refresh_record_index >= MAX_ROM_RECORDS) {
            f_closedir(&refresh_dir);
            refresh_state = REFRESH_FINALIZE;
        }
        return false;
    }

    case REFRESH_FINALIZE: {
        if (is_root_path(sd_current_path) && flash_record_count > 0) {
            for (uint16_t i = 0; i < flash_record_count && refresh_record_index < MAX_ROM_RECORDS; i++) {
                records[refresh_record_index] = flash_records[i];
                sd_path_offsets[refresh_record_index] = 0xFFFF;
                refresh_record_index++;
            }
        }

        uint16_t rom_count = (uint16_t)(refresh_record_index - refresh_folder_count);
        if (rom_count > 1) {
            uint16_t system_insert = refresh_folder_count;
            for (uint16_t i = refresh_folder_count; i < refresh_record_index; i++) {
                if (is_system_record(&records[i])) {
                    swap_records(i, system_insert);
                    system_insert++;
                }
            }
            uint16_t system_count = (uint16_t)(system_insert - refresh_folder_count);
            uint16_t non_system_count = (uint16_t)(refresh_record_index - system_insert);
            if (non_system_count > 1) {
                sort_records_range(system_insert, non_system_count);
            }
        }

        full_record_count = refresh_record_index;
        memset(filter_query, 0, sizeof(filter_query));
        apply_filter();
        resolve_last_selection_match();
        resolve_rename_match();
        resolve_flash_copy_match();
        current_page = 0;
        build_page_buffer(current_page);
        refresh_state = REFRESH_IDLE;
        return true;
    }

    default:
        refresh_state = REFRESH_IDLE;
        return true;
    }
}

static void process_detect_mapper_request(uint16_t filtered_index) {
    ctrl_mapper_value = 0;
    quiesce_mp3_core1_before_sd_work();

    if (!sd_mount_card()) {
        ctrl_cmd_state = 0;
        return;
    }

    if (filtered_index >= total_record_count) {
        ctrl_cmd_state = 0;
        return;
    }

    uint16_t record_index = filtered_indices[filtered_index];
    if (record_index >= full_record_count) {
        ctrl_cmd_state = 0;
        return;
    }

    ROMRecord *rec = &records[record_index];
    uint8_t flags = rec->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG | MP3_FLAG);

    if (!(flags & SOURCE_SD_FLAG) || (flags & (FOLDER_FLAG | MP3_FLAG)) || sd_path_offsets[record_index] == 0xFFFF) {
        ctrl_mapper_value = mapper_code_from_record_byte(rec->Mapper);
        ctrl_cmd_state = 0;
        return;
    }

    const char *path = sd_path_buffer + sd_path_offsets[record_index];
    const char *filename = basename_from_path(path);

    uint8_t mapper = mapper_number_from_filename(filename);
    if (mapper == 0) {
        mapper = detect_rom_type_from_file(path, (uint32_t)rec->Size);
    }

    ctrl_mapper_value = mapper;
    if (mapper != 0) {
        rec->Mapper = (uint8_t)(flags | mapper);
    } else {
        rec->Mapper = flags;
    }

    ctrl_cmd_state = 0;
}

static void init_pico_chip_id(void) {
    pico_get_unique_board_id_string(pico_chip_id, sizeof(pico_chip_id));
    pico_chip_id[CTRL_CHIP_ID_SIZE - 1u] = '\0';
}

static void ensure_mp3_core1_started(void);

// Find an audio filtered index for auto-advance and manual skip.
// mode: MP3_PLAY_MODE_ALL = sequential wrap, MP3_PLAY_MODE_RANDOM = random pick.
static uint16_t find_mp3_filtered_index(uint16_t current, uint8_t mode, int direction) {
    if (total_record_count == 0) return 0xFFFF;

    if (mode == MP3_PLAY_MODE_RANDOM) {
        uint16_t mp3_count = 0;
        for (uint16_t i = 0; i < total_record_count; i++) {
            uint16_t ri = filtered_indices[i];
            if (ri < full_record_count && (records[ri].Mapper & MP3_FLAG))
                mp3_count++;
        }
        if (mp3_count == 0) return 0xFFFF;

        // Use microsecond timer as entropy for random pick
        uint16_t target = (uint16_t)(time_us_32() % mp3_count);
        uint16_t ord = 0;
        for (uint16_t i = 0; i < total_record_count; i++) {
            uint16_t ri = filtered_indices[i];
            if (ri < full_record_count && (records[ri].Mapper & MP3_FLAG)) {
                if (ord == target) return i;
                ord++;
            }
        }
        return 0xFFFF;
    }

    if (direction < 0) {
        uint16_t start = (current != 0xFFFF && current > 0) ? (uint16_t)(current - 1u) : (uint16_t)(total_record_count - 1u);
        for (uint16_t count = 0; count < total_record_count; count++) {
            uint16_t i = (uint16_t)((start + total_record_count - count) % total_record_count);
            uint16_t ri = filtered_indices[i];
            if (ri < full_record_count && (records[ri].Mapper & MP3_FLAG)) {
                return i;
            }
        }
        return 0xFFFF;
    }

    uint16_t start = (current != 0xFFFF && current + 1 < total_record_count) ? (uint16_t)(current + 1u) : 0;
    for (uint16_t count = 0; count < total_record_count; count++) {
        uint16_t i = (start + count) % total_record_count;
        uint16_t ri = filtered_indices[i];
        if (ri < full_record_count && (records[ri].Mapper & MP3_FLAG)) {
            return i;
        }
    }
    return 0xFFFF;
}

static bool mp3_play_filtered_index(uint16_t filtered_index) {
    if (filtered_index >= total_record_count) {
        return false;
    }
    uint16_t record_index = filtered_indices[filtered_index];
    if (record_index >= full_record_count || !(records[record_index].Mapper & MP3_FLAG) || sd_path_offsets[record_index] == 0xFFFF) {
        return false;
    }
    const char *path = sd_path_buffer + sd_path_offsets[record_index];
    printf("MP3: play filtered=%u path=%s\n", (unsigned)filtered_index, path);
    ensure_mp3_core1_started();
    mp3_select_file(path, (uint32_t)records[record_index].Size);
    mp3_send_cmd(MP3_CMD_PLAY);
    mp3_playing_filtered_index = filtered_index;
    mp3_selected_index = filtered_index;
    return true;
}

// Lazy non-blocking launch of Core 1 + MP3 stack. Called from
// core1_bg_work() the first time the MSX dispatches an MP3 command.
// We deliberately do NOT spin Core 0 waiting for Core 1 to finish
// mp3_init() â€” Core 0 is servicing the MSX PIO bus and any block
// here freezes the cartridge. The cross-core command queue is a
// small ring buffer so SELECT and PLAY (issued ~10 ms apart) both
// fit while Core 1 is still initialising.
static bool mp3_core1_started = false;

static void hold_msx_wait(void) {
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);
}

static void ensure_mp3_core1_started(void) {
#if EXPLORER_MP3_DISABLED
    // MP3 player disabled: never launch Core 1 from the menu, so the
    // SD card stays single-owner on Core 0 with no risk of cross-core
    // FatFS / I2S / DMA contention.
    return;
#else
    if (mp3_core1_started) return;
    // Keep MP3 stream buffering out of SRAM so MSX-MUSIC can allocate its OPLL state later.
    psram_prepare_mp3_buffer();
    // If a prior File Hunter operation (or ROM launch) quiesced the audio core
    // and handed off the live I2S pool, re-adopt it so the relaunched core
    // reuses the pico_audio_i2s pipeline instead of re-running audio_i2s_setup()
    // (which leaks PIO/IRQ-handler slots on the vendored singleton and is
    // unreliable as a re-setup). claim_rom_audio_handoff_pool() also re-arms the
    // I2S DMA. ROM-launch paths consume the pool themselves before calling here,
    // so this is a no-op for them.
    {
        struct audio_buffer_pool *handoff = claim_rom_audio_handoff_pool();
        if (handoff)
            mp3_adopt_i2s_audio_pool(handoff);
    }
    mp3_core1_started = true;
    multicore_launch_core1(mp3_core1_loop);
#endif
}

#define WAVEGAME_PORT 0x92u

static bool __no_inline_not_in_flash_func(main_psg_handle_io_write)(uint8_t port, uint8_t data);

static void wavegame_clear(void)
{
    wavegame_active = false;
    wavegame_psg_mirror_active = false;
    wavegame_dir[0] = '\0';
    wavegame_effect_next = false;
    wavegame_defer_stream = -1;
    wavegame_deferred_valid[0] = wavegame_deferred_valid[1] = false;
    wavegame_deferred_data[0] = wavegame_deferred_data[1] = 0;
    wavegame_detect_step = 0;
    mp3_wavegame_set_psg_callbacks(NULL, NULL);
}

static void wavegame_prepare_for_rom(uint16_t record_index, bool enabled)
{
    wavegame_clear();
    if (!enabled || record_index >= MAX_ROM_RECORDS || sd_path_offsets[record_index] == 0xFFFF)
        return;

    const char *rom_path = sd_path_buffer + sd_path_offsets[record_index];
    size_t len = strlen(rom_path);
    if (len == 0 || len >= sizeof(wavegame_dir))
        return;

    memcpy(wavegame_dir, rom_path, len + 1);
    char *slash = strrchr(wavegame_dir, '/');
    if (!slash)
        return;
    if (slash == wavegame_dir)
        slash[1] = '\0';
    else
        slash[0] = '\0';
    wavegame_active = true;
    printf("WAVEGAME: active dir=%s\n", wavegame_dir);
}

static bool wavegame_stream_busy(uint8_t stream)
{
    return mp3_core1_started && mp3_wavegame_stream_busy(stream);
}

static void wavegame_execute_command(uint8_t stream, uint8_t data, bool allow_defer)
{
    uint8_t kind = (uint8_t)(data & 0xC0u);
    uint8_t number = (uint8_t)(data & 0x3Fu);

    if (kind == 0x40u || kind == 0x80u)
    {
        ensure_mp3_core1_started();
        if (stream)
            mp3_wavegame_fx_play_index(wavegame_dir, number, kind == 0x80u);
        else
            mp3_wavegame_play_index(wavegame_dir, number, kind == 0x80u);
        return;
    }
    if (kind == 0x00u)
    {
        // 00tttttt: fade out over tttttt seconds, 0 meaning one second.
        // WaveGame V1 firmware only decoded the low four bits.
        ensure_mp3_core1_started();
        if (stream)
            mp3_wavegame_fx_fade_out(number);
        else
            mp3_wavegame_fade_out(number);
        return;
    }

    switch (data)
    {
        case 0xC0u:
            ensure_mp3_core1_started();
            if (stream)
                mp3_wavegame_fx_toggle_pause();
            else
                mp3_wavegame_toggle_pause();
            break;
        case 0xD0u:
            if (allow_defer)
                wavegame_defer_stream = (int8_t)stream;
            break;
        case 0xE0u:
            ensure_mp3_core1_started();
            if (stream)
                mp3_wavegame_fx_resume_previous(wavegame_dir);
            else
                mp3_wavegame_resume_previous();
            break;
        case 0xF0u:
            // pause.wav is a music-stream feature.
            if (!stream)
            {
                ensure_mp3_core1_started();
                mp3_wavegame_play_pause(wavegame_dir);
            }
            break;
        default:
            break;
    }
}

// One byte written to port 0x92 (other than the 0xD2 identification request,
// which wavegame_service_io_run() handles itself to answer the reads that
// follow it immediately). 0xD1 selects the effects stream for the next command.
static void wavegame_handle_command(uint8_t data)
{
#if EXPLORER_USB_STDIO_DEBUG
    printf("WAVEGAME: port=92 data=%02x\n", (unsigned)data);
#endif
    if (data == 0xD1u)
    {
        wavegame_effect_next = true;
        return;
    }

    uint8_t stream = 0;
    if (wavegame_effect_next)
    {
        stream = 1;
        wavegame_effect_next = false;
    }
    else if (wavegame_defer_stream >= 0)
    {
        stream = (uint8_t)wavegame_defer_stream;
    }

    if (wavegame_defer_stream >= 0)
    {
        // The byte after 0xD0 is held back until the stream's current audio ends.
        wavegame_defer_stream = -1;
        wavegame_deferred_data[stream] = data;
        wavegame_deferred_valid[stream] = true;
        if (!wavegame_stream_busy(stream))
        {
            wavegame_deferred_valid[stream] = false;
            wavegame_execute_command(stream, data, false);
        }
        return;
    }

    wavegame_execute_command(stream, data, true);
}

static void wavegame_run_deferred(void)
{
    for (uint8_t stream = 0; stream < 2u; ++stream)
    {
        if (wavegame_deferred_valid[stream] && !wavegame_stream_busy(stream))
        {
            wavegame_deferred_valid[stream] = false;
#if EXPLORER_USB_STDIO_DEBUG
            printf("WAVEGAME: deferred stream=%u data=%02x\n", (unsigned)stream, (unsigned)wavegame_deferred_data[stream]);
#endif
            wavegame_execute_command(stream, wavegame_deferred_data[stream], false);
        }
    }
}

#define WAVEGAME_V2_SIGNATURE 0xAFu
#define WAVEGAME_V2_VERSION   0x02u

// Services the WaveGame I/O traffic: port 0x92 writes (commands), port 0x92
// reads (V2 handshake and status) and any other captured I/O read, which is
// released so the MSX's own device answers it. Kept out of line so the many
// mapper loops that call wavegame_service_io() share one RAM-resident copy.
static void __no_inline_not_in_flash_func(wavegame_service_io_run)(void)
{
    uint16_t io_addr;
    uint8_t io_data;
    while (pio_try_get_io_write(&io_addr, &io_data))
    {
        uint8_t port = (uint8_t)(io_addr & 0xFFu);
        if (port == WAVEGAME_PORT)
        {
            if (io_data == 0xD2u)
            {
                wavegame_effect_next = false;
                wavegame_detect_step = 1;
            }
            else
            {
                wavegame_handle_command(io_data);
            }
        }
        else if (wavegame_psg_mirror_active)
        {
            (void)main_psg_handle_io_write(port, io_data);
        }
    }

    while (pio_try_get_io_read(&io_addr))
    {
        bool drive = false;
        uint8_t data = 0xFFu;
        // Until a game has identified itself with 0xD2, port 0x92 stays silent
        // exactly like a WaveGame V1 cartridge.
        if ((uint8_t)io_addr == WAVEGAME_PORT && wavegame_detect_step != 0u)
        {
            drive = true;
            if (wavegame_detect_step == 1u)
            {
                data = WAVEGAME_V2_SIGNATURE;
                wavegame_detect_step = 2u;
            }
            else if (wavegame_detect_step == 2u)
            {
                data = WAVEGAME_V2_VERSION;
                wavegame_detect_step = 3u;
            }
            else
            {
                data = mp3_wavegame_status;
            }
        }
        io_read_respond(drive, data);
    }

    if (wavegame_deferred_valid[0] || wavegame_deferred_valid[1])
        wavegame_run_deferred();
}

static inline void __not_in_flash_func(wavegame_service_io)(void)
{
    if (wavegame_active)
        wavegame_service_io_run();
}

// Next memory read address for the mapper loops that do not use
// pio_get_read_draining_writes(). A WaveGame ROM polls instead of blocking so a
// port 0x92 read (which the CPU issues while no cartridge read is pending) is
// answered within the I/O cycle.
static inline uint16_t __not_in_flash_func(wavegame_get_read_addr)(void)
{
    if (!wavegame_active)
        return (uint16_t)pio_sm_get_blocking(msx_bus.pio, msx_bus.sm_read);

    while (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        wavegame_service_io_run();
    return (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
}

static void shutdown_mp3_core1_before_rom_launch(void) {
#if EXPLORER_MP3_DISABLED
    return;
#else
    debug_trace("DBG shutdown_mp3 enter started=%u", mp3_core1_started ? 1u : 0u);
    if (!mp3_core1_started) {
        return;
    }

    debug_trace("DBG shutdown_mp3 request");
    mp3_request_shutdown();
    uint32_t deadline = time_us_32() + 2000000u;
    while (!mp3_core1_has_stopped() && (int32_t)(deadline - time_us_32()) > 0) {
        sleep_us(200);
    }

    debug_trace("DBG shutdown_mp3 stopped=%u", mp3_core1_has_stopped() ? 1u : 0u);
    if (!mp3_core1_has_stopped()) {
        debug_trace("DBG shutdown_mp3 reset/deinit");
        multicore_reset_core1();
        mp3_deinit();
    } else {
        debug_trace("DBG shutdown_mp3 take pool");
        rom_audio_handoff_pool = mp3_take_i2s_audio_pool();
        multicore_reset_core1();
    }
    mp3_core1_started = false;
    debug_trace("DBG shutdown_mp3 done pool=%p", (void *)rom_audio_handoff_pool);
#endif
}

static void force_mp3_core1_handoff_before_rom_launch(void) {
#if EXPLORER_MP3_DISABLED
    return;
#else
    debug_trace("DBG force_mp3 enter started=%u", mp3_core1_started ? 1u : 0u);
    if (!mp3_core1_started) {
        return;
    }

    debug_trace("DBG force_mp3 reset core1");
    multicore_reset_core1();
    debug_trace("DBG force_mp3 take pool");
    rom_audio_handoff_pool = mp3_force_i2s_handoff_from_core0();
    mp3_core1_started = false;
    debug_trace("DBG force_mp3 done pool=%p", (void *)rom_audio_handoff_pool);
#endif
}

static void quiesce_mp3_core1_before_sd_work(void) {
#if EXPLORER_MP3_DISABLED
    return;
#else
    if (!mp3_core1_started) {
        return;
    }

    mp3_pending_cmd = 0;
    mp3_pending_select = false;
    shutdown_mp3_core1_before_rom_launch();
#endif
}

// Background work pump. Runs on Core 0 from the menu loop idle branch
// (no PIO traffic from the MSX). Single-core ownership of the SD card
// avoids FatFS reentrancy issues and removes the freeze observed when
// folder navigation raced with MP3 work on Core 1.
static void core1_bg_work(void) {
    if (flash_job_state != FLASH_JOB_IDLE) {
        flash_job_background_work();
        return;
    }

    // Bridge MP3 commands queued by handle_menu_write_explorer() to the
    // mp3.c command queue. Lazy-launch Core 1 the first time an MP3
    // command actually arrives.
    if (mp3_pending_select) {
        uint16_t pending_index = mp3_pending_index;
        mp3_pending_select = false;
        if (pending_index < total_record_count) {
            uint16_t record_index = filtered_indices[pending_index];
            if (record_index < full_record_count) {
                ROMRecord const *rec = &records[record_index];
                if ((rec->Mapper & MP3_FLAG) && (sd_path_offsets[record_index] != 0xFFFF)) {
                    const char *path = sd_path_buffer + sd_path_offsets[record_index];
                    printf("MP3: select path=%s size=%lu\n", path, (unsigned long)rec->Size);
                    ensure_mp3_core1_started();
                    mp3_select_file(path, (uint32_t)rec->Size);
                    mp3_playing_filtered_index = pending_index;
                } else {
                    printf("MP3: select ignored (not audio or no path)\n");
                }
            } else {
                printf("MP3: select index out of range\n");
            }
        } else {
            printf("MP3: select index invalid (total=%u)\n", (unsigned int)total_record_count);
        }
    }
    if (mp3_pending_cmd != 0) {
        uint8_t cmd = mp3_pending_cmd;
        mp3_pending_cmd = 0;
        if (cmd == MP3_CMD_NEXT || cmd == MP3_CMD_PREVIOUS) {
            uint16_t next = find_mp3_filtered_index(mp3_playing_filtered_index, mp3_play_mode,
                                                    (cmd == MP3_CMD_PREVIOUS) ? -1 : 1);
            if (next != 0xFFFF) {
                (void)mp3_play_filtered_index(next);
            }
        } else if (mp3_core1_started || cmd == MP3_CMD_PLAY) {
            ensure_mp3_core1_started();
            mp3_send_cmd(cmd);
        }
    }

    // Auto-advance: when current track ends and mode is ALL or RANDOM,
    // automatically select and play the next track.
    if (mp3_play_mode != MP3_PLAY_MODE_SINGLE) {
        uint8_t st = mp3_get_status();
        if ((st & MP3_STATUS_EOF) && !(st & MP3_STATUS_PLAYING)) {
            uint16_t next = find_mp3_filtered_index(mp3_playing_filtered_index, mp3_play_mode, 1);
            if (next != 0xFFFF) {
                uint16_t ri = filtered_indices[next];
                const char *path = sd_path_buffer + sd_path_offsets[ri];
                printf("MP3: auto-advance to index %u path=%s\n", (unsigned)next, path);
                mp3_auto_play(path, (uint32_t)records[ri].Size);
                mp3_playing_filtered_index = next;
                mp3_selected_index = next;
            }
        }
    }

    // Defer SD-heavy work while MP3 is actively playing to avoid
    // SPI bus contention between directory reads and MP3 file reads.
    if (mp3_get_status() & MP3_STATUS_PLAYING) {
        return;
    }

    // Chunked directory refresh â€” process one chunk then yield
    if (refresh_state != REFRESH_IDLE) {
        bool done = refresh_records_chunked();
        if (done) {
            refresh_in_progress = false;
            ctrl_cmd_state = 0;
        }
        return;
    }

    if (refresh_requested) {
        refresh_requested = false;
        refresh_in_progress = true;
        refresh_state = REFRESH_INIT;
        return;
    }

    if (detect_mapper_pending && !refresh_in_progress) {
        uint16_t pending_index = detect_mapper_index;
        detect_mapper_pending = false;
        process_detect_mapper_request(pending_index);
    }
}

// dest_offset leaves room at the start of the PSRAM region (the .DSK path puts
// its generated disk-emulation header sectors there).
static bool load_rom_from_sd(uint16_t record_index, uint32_t size, uint32_t dest_offset) {
    if (!sd_mount_card()) {
        printf("SDLOAD: mount failed\n");
        return false;
    }
    if (record_index >= full_record_count || record_index >= MAX_ROM_RECORDS) {
        printf("SDLOAD: bad record=%u full=%u\n", (unsigned)record_index, (unsigned)full_record_count);
        return false;
    }
    if (sd_path_offsets[record_index] == 0xFFFF) {
        printf("SDLOAD: missing path record=%u\n", (unsigned)record_index);
        return false;
    }

    // SD ROMs are streamed into the 4MB PSRAM region so rom_sram remains
    // available for flash-resident mapper caching. Bring PSRAM up lazily.
    if (!psram_bring_up_once()) {
        printf("SDLOAD: psram bring-up failed\n");
        return false;
    }
    if (dest_offset > sd_rom_region.size || size > sd_rom_region.size - dest_offset) {
        printf("SDLOAD: too large size=%lu offset=%lu region=%lu\n", (unsigned long)size,
               (unsigned long)dest_offset, (unsigned long)sd_rom_region.size);
        return false;
    }

    const char *path = sd_path_buffer + sd_path_offsets[record_index];
    printf("SDLOAD: record=%u size=%lu path=%s\n", (unsigned)record_index, (unsigned long)size, path);

    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ);
    if (fr != FR_OK) {
        printf("SDLOAD: open failed fr=%d\n", (int)fr);
        return false;
    }

    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    uint8_t *dst = sd_rom_region.ptr + dest_offset;
    memset(dst, 0, size);

    UINT total = 0;
    while (total < size) {
        UINT to_read = (UINT)((size - total) > 4096 ? 4096 : (size - total));
        UINT br = 0;
        sd_activity_note();
        fr = f_read(&fil, dst + total, to_read, &br);
        if (fr != FR_OK || br == 0) {
            printf("SDLOAD: read stopped fr=%d br=%u total=%u target=%lu\n", (int)fr, (unsigned)br, (unsigned)total, (unsigned long)size);
            break;
        }
        total += br;
    }

    f_close(&fil);
    gpio_set_dir(PIN_WAIT, GPIO_IN);

    if (total != size) {
        printf("SDLOAD: short read total=%u target=%lu\n", (unsigned)total, (unsigned long)size);
        return false;
    }
    printf("SDLOAD: loaded %u bytes\n", (unsigned)total);
    return true;
}

// Map the staged .DSK image back to its sectors on the card so Core 1 can
// write each MSX write through in place. FatFs fast seek resolves the cluster
// chain once here, while Core 0 still owns FatFs. Returns the extent count; 0
// means the image runs read-only (read-only file, too fragmented, or error).
static uint8_t dsk_build_write_map(uint16_t record_index, uint32_t size, sunrise_dsk_extent_t *extents) {
#if FF_MAX_SS != 512
    (void)record_index; (void)size; (void)extents;
    return 0;
#else
    if (record_index >= full_record_count || sd_path_offsets[record_index] == 0xFFFF) {
        return 0;
    }
    const char *path = sd_path_buffer + sd_path_offsets[record_index];
    // Opening for write makes FatFs refuse read-only files and write-protected
    // cards (FR_DENIED / FR_WRITE_PROTECTED); nothing is written on close.
    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ | FA_WRITE);
    if (fr != FR_OK) {
        printf("DSK: %s not writable (fr=%d), booting read-only\n", path, (int)fr);
        return 0;
    }
    DWORD clmt[1 + 2u * SUNRISE_DSK_MAX_EXTENTS + 1];
    clmt[0] = (DWORD)(sizeof(clmt) / sizeof(clmt[0]));
    fil.cltbl = clmt;
    fr = f_lseek(&fil, CREATE_LINKMAP);
    FATFS *fs = fil.obj.fs;
    uint8_t count = 0;
    uint32_t mapped = 0;
    if (fr == FR_OK) {
        const DWORD *tbl = &clmt[1];
        while (tbl[0] != 0 && count < SUNRISE_DSK_MAX_EXTENTS) {
            uint32_t sectors = (uint32_t)tbl[0] * fs->csize;
            extents[count].image_sector = mapped;
            extents[count].lba = (uint32_t)(fs->database + (LBA_t)fs->csize * (tbl[1] - 2u));
            extents[count].count = sectors;
            mapped += sectors;
            count++;
            tbl += 2;
        }
    } else {
        printf("DSK: link map failed fr=%d (fragmented?)\n", (int)fr);
    }
    fil.cltbl = NULL;
    f_close(&fil);

    if (count == 0 || mapped < size / SUNRISE_DSK_SECTOR_SIZE) {
        return 0;
    }
    return count;
#endif
}

// Initialize GPIO pins
static inline void setup_gpio()
{

    for (int i = 0; i <= 23; i++) {
        gpio_init(i);
        gpio_set_input_hysteresis_enabled(i, true);
    }

    for (int i = 0; i <= 15; i++) {
        gpio_set_dir(i, GPIO_IN);
    }

    // Initialize control pins as input
    gpio_init(PIN_RD); gpio_set_dir(PIN_RD, GPIO_IN);    
    gpio_init(PIN_WR); gpio_set_dir(PIN_WR, GPIO_IN); 
    gpio_init(PIN_IORQ); gpio_set_dir(PIN_IORQ, GPIO_IN); 
    gpio_init(PIN_SLTSL); gpio_set_dir(PIN_SLTSL, GPIO_IN); 
    gpio_init(PIN_BUSSDIR); gpio_set_dir(PIN_BUSSDIR, GPIO_IN); 

    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);
}

// read_ulong - Read a 4-byte value from the memory area
// This function will read a 4-byte value from the memory area pointed by ptr and return the value as an unsigned long
// Parameters:
//   ptr - Pointer to the memory area to read the value from
// Returns:
//   The 4-byte value as an unsigned long 
unsigned long __no_inline_not_in_flash_func(read_ulong)(const unsigned char *ptr) {
    return (unsigned long)ptr[0] |
           ((unsigned long)ptr[1] << 8) |
           ((unsigned long)ptr[2] << 16) |
           ((unsigned long)ptr[3] << 24);
}

// isEndOfData - Check if the memory area is the end of the data
// This function will check if the memory area pointed by memory is the end of the data. The end of the data is defined by all bytes being 0xFF.
// Parameters:
//   memory - Pointer to the memory area to check
// Returns:
//   1 if the memory area is the end of the data, 0 otherwise
int __no_inline_not_in_flash_func(isEndOfData)(const unsigned char *memory) {
    for (int i = 0; i < ROM_RECORD_SIZE; i++) {
        if (memory[i] != 0xFF) {
            return 0;
        }
    }
    return 1;
}

// -----------------------------------------------------------------------
// External PSRAM (QMI CS1) - hardware init + bump allocator.
// Mirrors the implementation in multirom so the same code paths work
// across the two firmwares. Used for SD-cached ROM storage so that
// rom_sram remains fully available for flash-resident mapper caching.
// -----------------------------------------------------------------------
static inline void __not_in_flash_func(psram_delay_cycles)(uint32_t cycles)
{
    for (volatile uint32_t cycle = 0; cycle < cycles; ++cycle)
    {
        __asm volatile ("nop");
    }
}

static inline void __not_in_flash_func(psram_wait_direct_done)(void)
{
    while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_TXEMPTY_BITS) == 0) { }
    while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) { }
}

static inline void __not_in_flash_func(psram_send_direct_cmd)(uint8_t cmd, bool quad_width)
{
    qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    if (quad_width)
    {
        qmi_hw->direct_tx = QMI_DIRECT_TX_OE_BITS |
                            (QMI_DIRECT_TX_IWIDTH_VALUE_Q << QMI_DIRECT_TX_IWIDTH_LSB) |
                            cmd;
    }
    else
    {
        qmi_hw->direct_tx = cmd;
    }
    psram_wait_direct_done();
    qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    (void)qmi_hw->direct_rx;
}

static bool __no_inline_not_in_flash_func(psram_init)(void)
{
    gpio_set_function(PIN_PSRAM, GPIO_FUNC_XIP_CS1);

    uint32_t irq_state = save_and_disable_interrupts();

    qmi_hw->direct_csr = (30u << QMI_DIRECT_CSR_CLKDIV_LSB) | QMI_DIRECT_CSR_EN_BITS;
    while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) { }

    // Warm restart path: if PSRAM remained powered it may still be in QPI mode.
    psram_send_direct_cmd(0xF5u, true);
    psram_delay_cycles(128u);

    psram_send_direct_cmd(0x66u, false);
    psram_delay_cycles(128u);
    psram_send_direct_cmd(0x99u, false);
    psram_delay_cycles(50000u);
    psram_send_direct_cmd(0x35u, false);
    psram_delay_cycles(128u);
    // LY68L6400S PSRAM compatibility: Ludovic Avot reported that this chip
    // does not tolerate the optional 0xC0 post-QPI initialization command.
    // psram_send_direct_cmd(0xC0u, false);
    // psram_delay_cycles(128u);

    qmi_hw->direct_csr &= ~(QMI_DIRECT_CSR_ASSERT_CS1N_BITS | QMI_DIRECT_CSR_EN_BITS);

    // PSRAM QMI timing for the system clock (see EXPLORER_SYS_CLOCK_KHZ). The
    // 64 x CLKDIV-cycle select window must stay under the APS6404 8 us tCEM.
    qmi_hw->m[1].timing =
        (QMI_M0_TIMING_PAGEBREAK_VALUE_1024 << QMI_M0_TIMING_PAGEBREAK_LSB) |
        (1u << QMI_M0_TIMING_SELECT_HOLD_LSB) |
        (1u << QMI_M0_TIMING_COOLDOWN_LSB) |
        (EXPLORER_PSRAM_RXDELAY << QMI_M0_TIMING_RXDELAY_LSB) |
        (EXPLORER_PSRAM_MAX_SELECT << QMI_M0_TIMING_MAX_SELECT_LSB) |
        (EXPLORER_PSRAM_MIN_DESELECT << QMI_M0_TIMING_MIN_DESELECT_LSB) |
        (EXPLORER_PSRAM_CLKDIV << QMI_M0_TIMING_CLKDIV_LSB);
    qmi_hw->m[1].rfmt =
        (QMI_M0_RFMT_PREFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_PREFIX_WIDTH_LSB) |
        (QMI_M0_RFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_RFMT_ADDR_WIDTH_LSB) |
        (QMI_M0_RFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_SUFFIX_WIDTH_LSB) |
        (QMI_M0_RFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_RFMT_DUMMY_WIDTH_LSB) |
        (QMI_M0_RFMT_DUMMY_LEN_VALUE_24 << QMI_M0_RFMT_DUMMY_LEN_LSB) |
        (QMI_M0_RFMT_DATA_WIDTH_VALUE_Q << QMI_M0_RFMT_DATA_WIDTH_LSB) |
        (QMI_M0_RFMT_PREFIX_LEN_VALUE_8 << QMI_M0_RFMT_PREFIX_LEN_LSB) |
        (QMI_M0_RFMT_SUFFIX_LEN_VALUE_NONE << QMI_M0_RFMT_SUFFIX_LEN_LSB);
    qmi_hw->m[1].rcmd = (0xEBu << QMI_M0_RCMD_PREFIX_LSB);
    qmi_hw->m[1].wfmt =
        (QMI_M0_WFMT_PREFIX_WIDTH_VALUE_Q << QMI_M0_WFMT_PREFIX_WIDTH_LSB) |
        (QMI_M0_WFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_WFMT_ADDR_WIDTH_LSB) |
        (QMI_M0_WFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_WFMT_SUFFIX_WIDTH_LSB) |
        (QMI_M0_WFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_WFMT_DUMMY_WIDTH_LSB) |
        (QMI_M0_WFMT_DUMMY_LEN_VALUE_NONE << QMI_M0_WFMT_DUMMY_LEN_LSB) |
        (QMI_M0_WFMT_DATA_WIDTH_VALUE_Q << QMI_M0_WFMT_DATA_WIDTH_LSB) |
        (QMI_M0_WFMT_PREFIX_LEN_VALUE_8 << QMI_M0_WFMT_PREFIX_LEN_LSB) |
        (QMI_M0_WFMT_SUFFIX_LEN_VALUE_NONE << QMI_M0_WFMT_SUFFIX_LEN_LSB);
    qmi_hw->m[1].wcmd = (0x38u << QMI_M0_WCMD_PREFIX_LSB);

    xip_ctrl_hw->ctrl |= XIP_CTRL_WRITABLE_M1_BITS;

    restore_interrupts(irq_state);

    // Verify PSRAM via uncached window (bypass XIP cache).
    volatile uint32_t *psram_test = (volatile uint32_t *)0x15000000u;
    psram_test[0] = 0x12345678u;
    return psram_test[0] == 0x12345678u;
}

// -----------------------------------------------------------------------
// PSRAM Memory Manager - bump allocator for 8MB external PSRAM.
// -----------------------------------------------------------------------
static struct {
    uint32_t next_free;
    uint32_t reserved_top; // bytes at the top of the PSRAM kept out of the allocator (OPL4 sample RAM)
    bool initialised;
} psram_mgr;

static void psram_mem_init(void)
{
    psram_mgr.next_free = 0;
    psram_mgr.reserved_top = 0;
    memset(&sd_rom_region, 0, sizeof(sd_rom_region));
    memset(&rom_cache_region, 0, sizeof(rom_cache_region));
    rom_sram = NULL;
    memset(&mapper_region, 0, sizeof(mapper_region));
    memset(&c2_rom_region, 0, sizeof(c2_rom_region));
    memset(&megaram_region, 0, sizeof(megaram_region));
    memset(&flash_region, 0, sizeof(flash_region));
    memset(&mp3_buffer_region, 0, sizeof(mp3_buffer_region));
    memset(&fh_list_region, 0, sizeof(fh_list_region));
}

static bool psram_alloc(uint32_t size, psram_region_t *region)
{
    if (psram_mgr.next_free + size + psram_mgr.reserved_top > PSRAM_TOTAL_SIZE)
        return false;
    region->offset = psram_mgr.next_free;
    region->size   = size;
    region->ptr    = (uint8_t *)(PSRAM_BASE_ADDR + psram_mgr.next_free);
    psram_mgr.next_free += size;
    return true;
}

// One-time PSRAM bring-up + region carve-out. Idempotent. Returns false if
// the hardware probe fails or any allocation cannot be satisfied.
static bool psram_bring_up_once(void)
{
    if (psram_mgr.initialised) return true;
    if (!psram_init()) return false;
    psram_mem_init();
    // 4MB region for SD-loaded ROMs.
    if (!psram_alloc(SD_ROM_MAX_SIZE, &sd_rom_region)) return false;
    psram_mgr.initialised = true;
    return true;
}

static bool psram_prepare_mapper_region(void)
{
    if (!psram_bring_up_once()) return false;
    if (mapper_region.size == MAPPER_SIZE) return true;
    return psram_alloc(MAPPER_SIZE, &mapper_region);
}

static bool psram_prepare_c2_region(void)
{
    if (!psram_bring_up_once()) return false;
    if (c2_rom_region.size == MAPPER_SIZE) return true;
    return psram_alloc(MAPPER_SIZE, &c2_rom_region);
}

static bool psram_prepare_megaram_region(void)
{
    if (!psram_bring_up_once()) return false;
    if (megaram_region.size == MEGARAM_SIZE) return true;
    return psram_alloc(MEGARAM_SIZE, &megaram_region);
}

static bool psram_prepare_mp3_buffer(void)
{
    if (!psram_bring_up_once()) return false;
    if (mp3_buffer_region.ptr && mp3_buffer_region.size >= MP3_PSRAM_BUFFER_SIZE) return true;
    if (!psram_alloc(MP3_PSRAM_BUFFER_SIZE, &mp3_buffer_region)) return false;
    mp3_set_external_buffer(mp3_buffer_region.ptr, mp3_buffer_region.size);
    return true;
}

// Reclaim the PSRAM pool for the ASCII16-X flash array.
//
// The array is by far the largest PSRAM consumer, and every other region is
// dead by the time a ROM is running: the menu's 256KB ROM cache only serves
// the menu ROM, the 4MB SD staging region is unused for a flash-resident ROM
// (and *is* the array for an SD-loaded one), MP3 playback is shut down before
// launch, and File Hunter cannot run while a game is up. Without this the
// bump allocator still holds the menu cache and the SD region, leaving under
// 4MB free, so anything but a small device fails to allocate.
static bool psram_prepare_flash_region(uint32_t size)
{
    if (!psram_bring_up_once()) return false;
    if (flash_region.size >= size) return true;

    psram_mgr.next_free = 0;
    memset(&sd_rom_region, 0, sizeof(sd_rom_region));
    memset(&rom_cache_region, 0, sizeof(rom_cache_region));
    rom_sram = NULL;
    memset(&mapper_region, 0, sizeof(mapper_region));
    memset(&c2_rom_region, 0, sizeof(c2_rom_region));
    memset(&megaram_region, 0, sizeof(megaram_region));
    memset(&mp3_buffer_region, 0, sizeof(mp3_buffer_region));
    memset(&fh_list_region, 0, sizeof(fh_list_region));
    memset(&flash_region, 0, sizeof(flash_region));

    return psram_alloc(size, &flash_region);
}

static bool psram_prepare_rom_cache(void)
{
    if (!psram_bring_up_once()) return false;
    if (rom_cache_region.size == CACHE_SIZE)
    {
        rom_sram = rom_cache_region.ptr;
        return true;
    }
    if (!psram_alloc(CACHE_SIZE, &rom_cache_region)) return false;
    rom_sram = rom_cache_region.ptr;
    return true;
}

static bool fh_prepare_list_region(void)
{
    if (!psram_bring_up_once()) return false;
    if (fh_list_region.ptr && fh_list_region.size >= FH_HTTP_BUFFER_SIZE) return true;
    return psram_alloc(FH_HTTP_BUFFER_SIZE, &fh_list_region);
}

// Per-ROM boot patch: the launched game's cartridge INIT is redirected through a
// small stub that applies the 50/60Hz and CPU speed options before jumping to the
// original entry point. The menu cannot do this itself because the warm RST 00h
// reset that boots the ROM re-initialises VDP R9 and returns the turbo R to Z80
// mode. The stub runs as the cartridge INIT with the BIOS in page 0, so the
// main-ROM calls below are valid.
//
//   50/60Hz : the current RG9SAV (0xFFE8) is read back, only bit 1 is flipped
//             (0 = 60Hz/NTSC, 1 = 50Hz/PAL) so the register's other bits survive,
//             and the BIOS WRTVDP entry (0x0047) applies it. On MSX2 WRTVDP
//             routes register 9 through the SUB-ROM, which performs the full
//             machine-correct update of the register and its shadow; a raw port
//             0x99 write does not, and had no effect on real hardware. This is
//             the sequence the Carnivore2 boot menu uses.
//   Turbo   : Panasonic switched-I/O device 8, port 0x41 bit 0 (0 = 5.37MHz),
//             then CIEL Expert3 turbo switch, port 0xB6 bit 7 (1 = turbo on). The
//             Panasonic jr skips only its own write, so the 0xB6 write always runs.
//   R800    : CHGCPU (0x0180) with A=0x81 (R800 ROM mode + turbo LED).
//
// Both CPU fragments re-verify the machine at run time (MSXVER for the turbo R,
// the port 0x40 read-back for Panasonic) because the quick-run path replays a
// stored option without the detail screen's machine check, and the microSD card
// may have been configured on a different computer.
//
// The stub is served by the Pico rather than hidden in the ROM's own padding.
// Earlier releases searched the image for a run of 0x00/0xFF big enough to hold
// the code, which fails on densely packed ROMs -- DSK2ROM images in particular,
// whose reachable block 0 may hold nothing longer than a 6-byte run. Instead the
// stub is now written straight over the bytes that follow the cartridge header,
// their previous contents are kept in boot_patch_saved[], and the Pico restores
// them the instant the MSX reads the stub's last byte. The MSX therefore sees
// the stub only while the BIOS is calling INIT; from the game's first
// instruction onwards the image is byte-for-byte original, so no padding is
// needed and any ROM can be patched. This mirrors how SofaRun applies the
// setting from outside the ROM image, adapted to a cartridge that has to survive
// the launch reset.
#define BOOT_STUB_MAX 32u

// Where the stub is written inside the image. Every cached mapper has image
// block 0 mapped at 0x4000 when the BIOS calls a page-1 INIT (ASCII8 resets all
// four 8 KB windows to block 0; the linear, Konami/Konami-SCC and ASCII16
// layouts all start with sequential blocks), so any offset below 8 KB is
// reachable at 0x4000 + offset, and 0x5FF0 is not a bank-switch address for any
// of them.
//
// The top of that 8 KB is used rather than the bytes just after the header.
// Offset 0x10 is the conventional cartridge entry-point area -- on a disk ROM,
// including everything DSK2ROM produces, it holds the driver jump table
// (INIHRD / INIENV / DRIVES / DSKIO / ...). The stub is only visible between
// being installed and the BIOS calling INIT, but during that window the BIOS may
// call one of those entries, which would run stub bytes as a driver routine.
// Nothing calls into the top of block 0 that early.
// The stub must lie wholly inside image block 0 (the first 8 KB). ASCII8 maps
// block 0 into every 8 KB window at reset, so image offset 0x2000 is not what
// follows 0x1FFF at the bus -- a stub straddling that boundary would run off
// into the wrong bytes. It is therefore anchored to end exactly at 0x2000,
// which also keeps it as far from the header entry points as block 0 allows.
#define BOOT_STUB_BLOCK0_END      0x2000u
#define BOOT_STUB_FALLBACK_OFFSET 16u

// Live state for the restore. `boot_patch_trigger_rel` is the image offset of the
// stub's final byte; read_rom_byte() compares against it on every cartridge read,
// so it is set to BOOT_PATCH_TRIGGER_OFF (an offset no read can produce) whenever
// no restore is pending.
#define BOOT_PATCH_TRIGGER_OFF 0xFFFFFFFFu
static volatile uint32_t boot_patch_trigger_rel = BOOT_PATCH_TRIGGER_OFF;
static uint8_t boot_patch_saved[BOOT_STUB_MAX];  // bytes the stub overwrote
static uint8_t boot_patch_saved_len = 0;
static uint8_t boot_patch_saved_init[2];         // original INIT vector
static uint8_t *boot_patch_image = NULL;         // writable cache the stub lives in
static uint32_t boot_patch_offset = 0;           // image offset the stub was written to

// Flash-resident: pure byte assembly, called once per launch, and kept out of SRAM.
static uint8_t __noinline build_boot_stub(uint8_t *stub, uint16_t orig_init)
{
    uint8_t n = 0;

    if (vdp_freq_launch != VDP_FREQ_DEFAULT)
    {
        uint8_t bitop = (vdp_freq_launch == VDP_FREQ_50HZ) ? 0xCFu : 0x8Fu; // set/res 1,a
        stub[n++] = 0x3Au; stub[n++] = 0xE8u; stub[n++] = 0xFFu;             // ld a,(0FFE8h) RG9SAV
        stub[n++] = 0xCBu; stub[n++] = bitop;                                // set 1,a / res 1,a
        stub[n++] = 0x47u;                                                   // ld b,a
        stub[n++] = 0x0Eu; stub[n++] = 0x09u;                                // ld c,9
        stub[n++] = 0xCDu; stub[n++] = 0x47u; stub[n++] = 0x00u;             // call 0047h WRTVDP
    }

    if (cpu_mode_launch == CPU_MODE_R800)
    {
        stub[n++] = 0x3Au; stub[n++] = 0x2Du; stub[n++] = 0x00u;             // ld a,(002Dh) MSXVER
        stub[n++] = 0xFEu; stub[n++] = 0x03u;                                // cp 3 (turbo R)
        stub[n++] = 0x20u; stub[n++] = 0x05u;                                // jr nz,+5
        stub[n++] = 0x3Eu; stub[n++] = 0x81u;                                // ld a,81h (R800 ROM + LED)
        stub[n++] = 0xCDu; stub[n++] = 0x80u; stub[n++] = 0x01u;             // call 0180h (CHGCPU)
    }
    else if (cpu_mode_launch == CPU_MODE_TURBO)
    {
        stub[n++] = 0x3Eu; stub[n++] = 0x08u;                                // ld a,8 (Matsushita id)
        stub[n++] = 0xD3u; stub[n++] = 0x40u;                                // out (40h),a
        stub[n++] = 0xDBu; stub[n++] = 0x40u;                                // in a,(40h)
        stub[n++] = 0xFEu; stub[n++] = 0xF7u;                                // cp ~8
        stub[n++] = 0x20u; stub[n++] = 0x04u;                                // jr nz,+4
        stub[n++] = 0x3Eu; stub[n++] = 0x80u;                                // ld a,80h (bit0=0 -> 5.37MHz)
        stub[n++] = 0xD3u; stub[n++] = 0x41u;                                // out (41h),a
        stub[n++] = 0x3Eu; stub[n++] = 0x80u;                                // ld a,80h (Expert3: bit7 = turbo on)
        stub[n++] = 0xD3u; stub[n++] = 0xB6u;                                // out (0B6h),a
    }

    stub[n++] = 0xC3u;                                                       // jp orig_init
    stub[n++] = (uint8_t)(orig_init & 0xFFu);
    stub[n++] = (uint8_t)(orig_init >> 8);
    return n;
}

// Drops any pending patch without touching the image. Called at the start of a
// launch so state left over from an earlier one can never arm a restore against
// a cache that has since been refilled with a different ROM.
static void __not_in_flash_func(boot_patch_disarm)(void)
{
    boot_patch_trigger_rel = BOOT_PATCH_TRIGGER_OFF;
    boot_patch_image = NULL;
    boot_patch_saved_len = 0;
}

// Puts the ROM image back exactly as it was: the bytes the stub overwrote and the
// original INIT vector. Called from read_rom_byte() the moment the MSX reads the
// stub's last byte, which is the high half of its `jp orig_init` operand -- the
// Z80 has the whole jump by then and never reads the stub again. Restoring the
// INIT vector too means a later soft reset re-runs the untouched game rather than
// jumping into bytes that are no longer a stub.
static void __not_in_flash_func(boot_patch_restore)(void)
{
    boot_patch_trigger_rel = BOOT_PATCH_TRIGGER_OFF;

    uint8_t *img = boot_patch_image;
    if (!img) return;

    for (uint8_t i = 0; i < boot_patch_saved_len; i++)
    {
        img[boot_patch_offset + i] = boot_patch_saved[i];
    }
    img[2] = boot_patch_saved_init[0];
    img[3] = boot_patch_saved_init[1];

    boot_patch_image = NULL;
    boot_patch_saved_len = 0;
}

static void __not_in_flash_func(apply_boot_patches)(uint8_t *img, uint32_t cached_len)
{
    boot_patch_disarm();

    if (vdp_freq_launch == VDP_FREQ_DEFAULT && cpu_mode_launch == CPU_MODE_DEFAULT) return;
    if (cached_len < 16u || img[0] != 'A' || img[1] != 'B') return;

    uint16_t orig_init = (uint16_t)img[2] | ((uint16_t)img[3] << 8);
    // The stub is served from page 1, which the BIOS only has mapped when it
    // calls an INIT that lives there. A page-2 INIT would run with page 1 still
    // holding RAM, so those ROMs are left alone.
    if (orig_init < 0x4000u || orig_init > 0x7FFFu) return;

    uint8_t stub[BOOT_STUB_MAX];
    uint8_t len = build_boot_stub(stub, orig_init);
    // Sit the stub against the end of block 0; fall back to just after the header
    // on images too small to reach it.
    uint32_t offset;
    if (cached_len >= BOOT_STUB_BLOCK0_END)
    {
        offset = BOOT_STUB_BLOCK0_END - (uint32_t)len;
    }
    else
    {
        offset = BOOT_STUB_FALLBACK_OFFSET;
        if (cached_len < offset + (uint32_t)len) return;
    }
    uint16_t stub_addr = (uint16_t)(0x4000u + offset);

    // Keep what the stub is about to cover, including the INIT vector, so the
    // image can be put back byte-for-byte once the stub has run.
    for (uint8_t i = 0; i < len; i++)
    {
        boot_patch_saved[i] = img[offset + i];
        img[offset + i] = stub[i];
    }
    boot_patch_saved_len = len;
    boot_patch_saved_init[0] = img[2];
    boot_patch_saved_init[1] = img[3];
    boot_patch_image = img;
    boot_patch_offset = offset;

    img[2] = (uint8_t)(stub_addr & 0xFFu);                                   // INIT vector -> stub
    img[3] = (uint8_t)(stub_addr >> 8);

    // Arm the restore on the stub's final byte. Set last so a read racing this
    // setup cannot see a trigger for a half-installed stub.
    boot_patch_trigger_rel = offset + (uint32_t)len - 1u;
}

static inline void __not_in_flash_func(prepare_rom_source)(
    uint32_t offset,
    bool cache_enable,
    uint32_t preferred_size,
    const uint8_t **rom_base_out,
    uint32_t *available_length_out)
{
    // Clear any pending boot patch up front. apply_boot_patches() below is only
    // reached on the caching path, so without this a mapper that skips caching
    // would inherit an armed trigger from a previous launch.
    boot_patch_disarm();

    const uint8_t *rom_base = rom_data + offset;
    uint32_t available_length = active_rom_size;

    // For SD-loaded ROMs rom_data points at PSRAM (sd_rom_region.ptr) with
    // offset 0; for flash-resident ROMs it points at QSPI flash. In both
    // cases we copy the leading rom_cache_capacity bytes into the PSRAM ROM
    // cache, leaving the tail to be served from the source via XIP.
    if (preferred_size != 0u && (available_length == 0u || available_length > preferred_size))
    {
        available_length = preferred_size;
    }

    if (cache_enable && available_length > 0u && psram_prepare_rom_cache())
    {
        uint32_t cap = rom_cache_capacity;
        if (cap > CACHE_SIZE) cap = CACHE_SIZE;
        uint32_t bytes_to_cache = (available_length > cap) ? cap : available_length;

        gpio_init(PIN_WAIT);
        gpio_set_dir(PIN_WAIT, GPIO_OUT);
        gpio_put(PIN_WAIT, 0);

        // DMA bulk copy from flash XIP to SRAM (matches multirom). A
        // CPU memcpy() can stall or get truncated for large transfers
        // when this function runs in the PSRAM/QMI-active path.
        int dma_chan = dma_claim_unused_channel(true);
        dma_channel_config dma_cfg = dma_channel_get_default_config(dma_chan);
        channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_8);
        channel_config_set_read_increment(&dma_cfg, true);
        channel_config_set_write_increment(&dma_cfg, true);
        dma_channel_configure(dma_chan, &dma_cfg,
            rom_sram,
            rom_base,
            bytes_to_cache,
            true);
        dma_channel_wait_for_finish_blocking(dma_chan);
        dma_channel_unclaim(dma_chan);

        rom_cached_size = bytes_to_cache;
        // If we cached everything, we can just point to SRAM
        if (active_rom_size <= cap)
        {
            rom_base = rom_sram;
        }

        // Per-ROM 50/60Hz and CPU speed: patch the launched game's cartridge
        // INIT so the options are applied right after the BIOS boot, when the
        // ROM's INIT runs. System entries keep both options zeroed; DSKs use
        // the same frequency patch on their cached Nextor kernel below.
        apply_boot_patches(rom_sram, bytes_to_cache);

        // Release /WAIT only once the cache bookkeeping and the boot patch are
        // in place. The MSX can be stalled mid-read of the cartridge header, so
        // releasing earlier lets that read complete against the unpatched image.
        gpio_set_dir(PIN_WAIT, GPIO_IN);
    }
    else
    {
        rom_cached_size = 0;
    }

    *rom_base_out = rom_base;
    *available_length_out = available_length;
}

static inline void __not_in_flash_func(prepare_sunrise_mapper_rom_source)(
    uint32_t offset,
    bool cache_enable,
    const uint8_t **rom_base_out,
    uint32_t *available_length_out)
{
    const uint8_t *rom_base = rom_data + offset;
    uint32_t available_length = active_rom_size;

    if (cache_enable && available_length > 0u && psram_prepare_rom_cache())
    {
        uint32_t bytes_to_cache = (available_length > CACHE_SIZE)
                                  ? CACHE_SIZE
                                  : available_length;

        int dma_chan = dma_claim_unused_channel(true);
        dma_channel_config dma_cfg = dma_channel_get_default_config(dma_chan);
        channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_8);
        channel_config_set_read_increment(&dma_cfg, true);
        channel_config_set_write_increment(&dma_cfg, true);
        dma_channel_configure(dma_chan, &dma_cfg,
            rom_sram,
            rom_base,
            bytes_to_cache,
            true);
        dma_channel_wait_for_finish_blocking(dma_chan);
        dma_channel_unclaim(dma_chan);

        rom_cached_size = bytes_to_cache;
        if (available_length <= CACHE_SIZE)
        {
            rom_base = rom_sram;
        }
        apply_boot_patches(rom_sram, bytes_to_cache);
    }
    else
    {
        boot_patch_disarm();
        rom_cached_size = 0;
    }

    *rom_base_out = rom_base;
    *available_length_out = available_length;
}


static void msx_pio_bus_init(void)
{
    msx_bus.pio = pio0;
    msx_bus.sm_read  = 0;
    msx_bus.sm_write = 1;

    if (!msx_bus_programs_loaded)
    {
        msx_bus.offset_read = pio_add_program(msx_bus.pio, &msx_read_responder_program);
        msx_bus.offset_write = pio_add_program(msx_bus.pio, &msx_write_captor_program);
        msx_bus_programs_loaded = true;
    }

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    pio_sm_clear_fifos(msx_bus.pio, msx_bus.sm_read);
    pio_sm_clear_fifos(msx_bus.pio, msx_bus.sm_write);
    pio_sm_restart(msx_bus.pio, msx_bus.sm_read);
    pio_sm_restart(msx_bus.pio, msx_bus.sm_write);

    pio_sm_config cfg_read = msx_read_responder_program_get_default_config(msx_bus.offset_read);
    sm_config_set_in_pins(&cfg_read, PIN_A0);
    sm_config_set_in_shift(&cfg_read, false, false, 16);
    sm_config_set_out_pins(&cfg_read, PIN_D0, 8);
    sm_config_set_out_shift(&cfg_read, true, false, 32);
    sm_config_set_set_pins(&cfg_read, PIN_WAIT, 1);
    sm_config_set_jmp_pin(&cfg_read, PIN_RD);
    sm_config_set_clkdiv(&cfg_read, 1.0f);
    pio_sm_init(msx_bus.pio, msx_bus.sm_read, msx_bus.offset_read, &cfg_read);

    pio_sm_config cfg_write = msx_write_captor_program_get_default_config(msx_bus.offset_write);
    sm_config_set_in_pins(&cfg_write, PIN_A0);
    sm_config_set_in_shift(&cfg_write, false, false, 32);
    sm_config_set_fifo_join(&cfg_write, PIO_FIFO_JOIN_RX);
    sm_config_set_jmp_pin(&cfg_write, PIN_WR);
    sm_config_set_clkdiv(&cfg_write, 1.0f);
    pio_sm_init(msx_bus.pio, msx_bus.sm_write, msx_bus.offset_write, &cfg_write);

    pio_sm_set_pins_with_mask(msx_bus.pio, msx_bus.sm_read, 0u, (1u << PIN_WAIT));
    pio_gpio_init(msx_bus.pio, PIN_WAIT);
    pio_sm_set_consecutive_pindirs(msx_bus.pio, msx_bus.sm_read, PIN_WAIT, 1, false);

    for (uint pin = PIN_D0; pin <= PIN_D7; ++pin)
    {
        pio_gpio_init(msx_bus.pio, pin);
    }

    pio_sm_set_consecutive_pindirs(msx_bus.pio, msx_bus.sm_read, PIN_D0, 8, false);
    pio_sm_set_consecutive_pindirs(msx_bus.pio, msx_bus.sm_write, PIN_D0, 8, false);

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, true);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, true);
}

static void msx_pio_io_bus_init(void)
{
    // The I/O read responder must live on pio0: D0..D7 are muxed to pio0 (the
    // memory read responder), and only the PIO block a pin is muxed to can
    // drive it. On pio2 its answers never reached the bus, so mapper-port
    // (0xFC-0xFF) and C2 (0xF0-0xF3) readback always came back as 0xFF.
    // Memory and I/O cycles never overlap, so both SMs can share D0..D7.
    // pio0 instruction memory: 13 (mem read) + 6 (mem write) + 13 (I/O read) = 32.
    msx_io_bus.pio_read = pio0;
    msx_io_bus.pio_write = pio2;
    msx_io_bus.sm_io_read  = 2;
    msx_io_bus.sm_io_write = 1;

    bool wait_reads = io_wait_reads_selected();
    if (msx_io_read_program_loaded && msx_io_read_wait_loaded != wait_reads)
    {
        pio_sm_set_enabled(msx_io_bus.pio_read, msx_io_bus.sm_io_read, false);
        pio_remove_program(msx_io_bus.pio_read, msx_io_read_wait_loaded ? &msx_io_read_wait_responder_program
                                                                    : &msx_io_read_responder_program,
                           msx_io_bus.offset_io_read);
        msx_io_read_program_loaded = false;
    }
    if (!msx_io_read_program_loaded)
    {
        const struct pio_program *program = wait_reads ? &msx_io_read_wait_responder_program
                                                     : &msx_io_read_responder_program;
        msx_io_bus.offset_io_read = pio_add_program(msx_io_bus.pio_read, program);
        msx_io_read_wait_loaded = wait_reads;
        msx_io_read_program_loaded = true;
    }
    if (!msx_io_write_program_loaded)
    {
        msx_io_bus.offset_io_write = pio_add_program(msx_io_bus.pio_write, &msx_io_write_captor_program);
        msx_io_write_program_loaded = true;
    }

    pio_sm_set_enabled(msx_io_bus.pio_read, msx_io_bus.sm_io_read, false);
    pio_sm_set_enabled(msx_io_bus.pio_write, msx_io_bus.sm_io_write, false);
    pio_sm_clear_fifos(msx_io_bus.pio_read, msx_io_bus.sm_io_read);
    pio_sm_clear_fifos(msx_io_bus.pio_write, msx_io_bus.sm_io_write);
    pio_sm_restart(msx_io_bus.pio_read, msx_io_bus.sm_io_read);
    pio_sm_restart(msx_io_bus.pio_write, msx_io_bus.sm_io_write);

    pio_sm_config cfg_io_read = wait_reads
        ? msx_io_read_wait_responder_program_get_default_config(msx_io_bus.offset_io_read)
        : msx_io_read_responder_program_get_default_config(msx_io_bus.offset_io_read);
    sm_config_set_in_pins(&cfg_io_read, PIN_A0);
    sm_config_set_in_shift(&cfg_io_read, false, false, 16);
    sm_config_set_out_pins(&cfg_io_read, PIN_D0, 8);
    sm_config_set_out_shift(&cfg_io_read, true, false, 32);
    sm_config_set_jmp_pin(&cfg_io_read, PIN_IORQ);
    if (wait_reads)
        sm_config_set_set_pins(&cfg_io_read, PIN_WAIT, 1);
    sm_config_set_clkdiv(&cfg_io_read, 1.0f);
    pio_sm_init(msx_io_bus.pio_read, msx_io_bus.sm_io_read, msx_io_bus.offset_io_read, &cfg_io_read);

    pio_sm_config cfg_io_write = msx_io_write_captor_program_get_default_config(msx_io_bus.offset_io_write);
    sm_config_set_in_pins(&cfg_io_write, PIN_A0);
    sm_config_set_in_shift(&cfg_io_write, false, false, 32);
    sm_config_set_fifo_join(&cfg_io_write, PIO_FIFO_JOIN_RX);
    sm_config_set_jmp_pin(&cfg_io_write, PIN_WR);
    sm_config_set_clkdiv(&cfg_io_write, 1.0f);
    pio_sm_init(msx_io_bus.pio_write, msx_io_bus.sm_io_write, msx_io_bus.offset_io_write, &cfg_io_write);

    for (uint pin = PIN_D0; pin <= PIN_D7; ++pin)
    {
        pio_gpio_init(msx_io_bus.pio_read, pin);
    }
    pio_sm_set_consecutive_pindirs(msx_io_bus.pio_read, msx_io_bus.sm_io_read, PIN_D0, 8, false);

    // /BUSDIR is driven push-pull (released = high), like the Carnivore2 CPLD.
    // Preload the output high before enabling the driver so it never glitches low.
    gpio_init(PIN_BUSSDIR);
    gpio_put(PIN_BUSSDIR, 1);
    gpio_set_dir(PIN_BUSSDIR, GPIO_OUT);

    pio_sm_set_enabled(msx_io_bus.pio_read, msx_io_bus.sm_io_read, true);
    pio_sm_set_enabled(msx_io_bus.pio_write, msx_io_bus.sm_io_write, true);
}

static inline uint8_t __not_in_flash_func(read_rom_byte)(const uint8_t *rom_base, uint32_t rel)
{
    uint8_t value = (rel < rom_cached_size) ? rom_sram[rel] : rom_base[rel];
    // Boot-patch restore. Normally a single compare against a sentinel that no
    // read can match; it only fires on the stub's final byte, once per launch.
    if (rel == boot_patch_trigger_rel) boot_patch_restore();
    return value;
}

static inline uint16_t __not_in_flash_func(pio_build_token)(bool drive, uint8_t data)
{
    uint8_t dir_mask = drive ? 0xFFu : 0x00u;
    return (uint16_t)data | ((uint16_t)dir_mask << 8);
}

static inline bool __not_in_flash_func(pio_try_get_write)(uint16_t *addr_out, uint8_t *data_out)
{
    if (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_write))
        return false;

    uint32_t sample = pio_sm_get(msx_bus.pio, msx_bus.sm_write);
    *addr_out = (uint16_t)(sample & 0xFFFFu);
    *data_out = (uint8_t)((sample >> 16) & 0xFFu);
    return true;
}

static inline bool __not_in_flash_func(pio_try_get_io_write)(uint16_t *addr_out, uint8_t *data_out)
{
    if (pio_sm_is_rx_fifo_empty(msx_io_bus.pio_write, msx_io_bus.sm_io_write))
        return false;

    uint32_t sample = pio_sm_get(msx_io_bus.pio_write, msx_io_bus.sm_io_write);
    *addr_out = (uint16_t)(sample & 0xFFFFu);
    *data_out = (uint8_t)((sample >> 16) & 0xFFu);
    atrace_note_io_write(*addr_out, *data_out);
    return true;
}

static inline bool __not_in_flash_func(pio_try_get_io_read)(uint16_t *addr_out)
{
    if (pio_sm_is_rx_fifo_empty(msx_io_bus.pio_read, msx_io_bus.sm_io_read))
        return false;

    *addr_out = (uint16_t)pio_sm_get(msx_io_bus.pio_read, msx_io_bus.sm_io_read);
    return true;
}

// Answer an I/O read captured by msx_io_read_responder. When we drive the data
// bus, /BUSDIR is pulled low for the rest of the cycle, as the Carnivore2 does
// for its mapper (0xFC-0xFF) and config ports. Machines that buffer the
// cartridge data bus (such as the Philips NMS 8245) otherwise never pass the
// answer to the Z80: the sub-ROM sizes "USER RAM" on the boot logo by reading
// back port 0xFC, so it only saw the internal 128KB mapper.
#define IO_READ_BUSDIR_SPIN_LIMIT 4096u
static inline void __not_in_flash_func(io_read_respond)(bool in_window, uint8_t data)
{
    if (!in_window)
    {
        pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read, pio_build_token(false, data));
        return;
    }

    gpio_put(PIN_BUSSDIR, 0);
    pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read, pio_build_token(true, data));
    // Hold until the I/O cycle ends (/RD or /IORQ high). Nothing else can use
    // the bus meanwhile; the bound only guards against a stuck bus.
    const uint32_t cycle_mask = (1u << PIN_RD) | (1u << PIN_IORQ);
    for (uint32_t spin = 0; spin < IO_READ_BUSDIR_SPIN_LIMIT; ++spin)
    {
        if (sio_hw->gpio_in & cycle_mask)
            break;
    }
    gpio_put(PIN_BUSSDIR, 1);
}

// Called once per audio buffer (never per sample): samples the PIO stall flags
// that prove whether MSX bus writes were lost, then handles reporting.  Both
// are far too slow for the per-sample path.
static inline void audio_trace_service(void)
{
#if EXPLORER_AUDIO_TRACE
    atrace_check_stalls(msx_bus.pio, msx_bus.sm_write,
                        msx_io_bus.pio_write, msx_io_bus.sm_io_write,
                        msx_io_bus.pio_read, msx_io_bus.sm_io_read);
    atrace_poll();
#elif EXPLORER_USB_STDIO_DEBUG
    // On-demand only: continuous CDC printing can itself cause lost writes.
    if (msx_music_audio_started && getchar_timeout_us(0) == 'f')
        audio_trace_dump_opll_state();
#endif
}

static inline int16_t __not_in_flash_func(clamp_i16)(int32_t sample)
{
    if (sample > 32767) return 32767;
    if (sample < -32768) return -32768;
    return (int16_t)sample;
}

static inline int32_t __not_in_flash_func(scale_sample_percent_i32)(int32_t sample, uint8_t percent)
{
    // 100% is the default and by far the common case, so short-circuit it.
    if (percent == 100u)
        return sample;
    // Every caller passes a mixer output bounded well inside +/-2^23 and
    // percent is capped at 200, so the product cannot overflow 32 bits. Staying
    // in 32-bit matters: a 64-bit divide is a library call on Cortex-M33, while
    // a 32-bit divide by the constant 100 compiles to a multiply and shift.
    return (sample * (int32_t)percent) / 100;
}

static inline int16_t __not_in_flash_func(apply_audio_volume)(int32_t sample)
{
    return clamp_i16(scale_sample_percent_i32(sample, ctrl_audio_volume));
}

static inline int32_t __not_in_flash_func(scc_apply_gain)(int16_t raw)
{
    return ((int32_t)raw * SCC_GAIN_NUM) >> SCC_GAIN_SHIFT;
}

// Soft limiter for the SCC + PSG sum.  Both sources are scaled to fill the
// output range on their own, so summing them can exceed full scale.  Hard
// clamping that sum squares off sustained chords and is what the SCC "noise"
// reports come down to.  Below the threshold the signal is passed through
// untouched; above it the excess is compressed along an asymptote that
// approaches, but never reaches, full scale, so no clamp is needed.
#define AUDIO_LIMIT_THRESHOLD 26000
#define AUDIO_LIMIT_KNEE      12000

static inline int16_t __not_in_flash_func(soft_limit_i16)(int32_t sample)
{
    int32_t mag = (sample < 0) ? -sample : sample;
    if (mag <= AUDIO_LIMIT_THRESHOLD)
        return (int16_t)sample;

    int32_t over = mag - AUDIO_LIMIT_THRESHOLD;
    int32_t headroom = 32767 - AUDIO_LIMIT_THRESHOLD;
    int32_t limited = AUDIO_LIMIT_THRESHOLD + (headroom * over) / (over + AUDIO_LIMIT_KNEE);
    return (int16_t)((sample < 0) ? -limited : limited);
}

static void __attribute__((noinline)) dual_psg_init(void)
{
    if (dual_psg_ready)
        return;

    if (!dual_psg_lock)
        dual_psg_lock = spin_lock_init(spin_lock_claim_unused(true));

    memset(&secondary_psg, 0, sizeof(secondary_psg));
    if (sn_audio_selected())
    {
        sn76489_reset(&sn_chip);
    }
    else
    {
        psg_instance.rate = PSG_SAMPLE_RATE;
        PSG_setVolumeMode(&psg_instance, 2);
        PSG_setClock(&psg_instance, PSG_CLOCK);
        PSG_setQuality(&psg_instance, 1);
        PSG_reset(&psg_instance);
    }
    msx_pio_io_bus_init();
    dual_psg_ready = true;
}

static inline void __not_in_flash_func(dual_psg_write_ring_push)(uint8_t port, uint8_t data)
{
    uint32_t head = dual_psg_write_ring_head;
    uint32_t next = (head + 1u) & DUAL_PSG_WRITE_RING_MASK;
    if (next == dual_psg_write_ring_tail)
    {
        if (sn_audio_selected())
            ++sn_bus.dropped;
        return; // ring full: drop write (audio only; mapper state unaffected)
    }
    dual_psg_write_ring[head] = (uint16_t)(((uint16_t)port << 8) | data);
    __dmb();
    dual_psg_write_ring_head = next;
}

static inline void __not_in_flash_func(dual_psg_drain_write_ring)(void)
{
    if (!dual_psg_ready)
        return;
    uint32_t tail = dual_psg_write_ring_tail;
    while (tail != dual_psg_write_ring_head)
    {
        __dmb();
        uint16_t entry = dual_psg_write_ring[tail];
        uint8_t port = (uint8_t)(entry >> 8);
        uint8_t data = (uint8_t)(entry & 0xFFu);
        uint32_t save = spin_lock_blocking(dual_psg_lock);
        if (sn_audio_selected())
            sn76489_write(&sn_chip, data);
        else
            PSG_writeIO(&psg_instance, port, data);
        spin_unlock(dual_psg_lock, save);
        tail = (tail + 1u) & DUAL_PSG_WRITE_RING_MASK;
    }
    dual_psg_write_ring_tail = tail;
}

static bool __attribute__((noinline)) sn_handle_io_write(uint8_t port, uint8_t data)
{
    if (port == 0x89u)
    {
        sn76489_franky_write(&sn_bus, port);
        return true;
    }
    if (port != 0x48u && port != 0x49u)
        return false;
    if (!dual_psg_core1_services_io)
        dual_psg_write_ring_push(port, data);
    else
    {
        uint32_t save = spin_lock_blocking(dual_psg_lock);
        sn76489_write(&sn_chip, data);
        spin_unlock(dual_psg_lock, save);
    }
    return true;
}

// Spare scratch SRAM keeps the secondary-audio hot path below the Core 1 stack
// without reducing the heap reserved for menu playback and audio handoff.
static bool __attribute__((noinline)) __scratch_x("secondary_audio") dual_psg_handle_io_write(uint8_t port, uint8_t data)
{
    if (!dual_psg_ready)
        return false;
    if (sn_audio_selected())
        return sn_handle_io_write(port, data);
    bool sound_port = port == PSG_PORT_REG || port == PSG_PORT_DATA;
    if (sound_port)
    {
        if (!dual_psg_core1_services_io)
        {
            // core0 owns the MSX I/O write FIFO (mapper mode): defer to core1
            // through the lock-free ring instead of taking dual_psg_lock.
            dual_psg_write_ring_push(port, data);
            return true;
        }
        uint32_t save = spin_lock_blocking(dual_psg_lock);
        PSG_writeIO(&psg_instance, port, data);
        spin_unlock(dual_psg_lock, save);
        return true;
    }
    return false;
}

static bool __attribute__((noinline)) sn_handle_io_read(uint8_t port, uint8_t *data)
{
    return ctrl_audio_selection == AUDIO_PROFILE_SN76489_FRANKY &&
           sn76489_franky_read(&sn_bus, port, time_us_64(), data);
}

static void __attribute__((noinline)) main_psg_init_with_io(uint8_t quality, bool init_io_bus)
{
    if (main_psg_ready)
    {
        PSG_setQuality(&main_psg_instance, quality);
        return;
    }

    if (!main_psg_lock)
        main_psg_lock = spin_lock_init(spin_lock_claim_unused(true));

    memset(&main_psg_instance, 0, sizeof(main_psg_instance));
    main_psg_instance.rate = PSG_SAMPLE_RATE;
    PSG_setVolumeMode(&main_psg_instance, 2);
    PSG_setClock(&main_psg_instance, PSG_CLOCK);
    PSG_setQuality(&main_psg_instance, quality);
    PSG_reset(&main_psg_instance);
    if (init_io_bus)
        msx_pio_io_bus_init();
    main_psg_ready = true;
}

static void __not_in_flash_func(main_psg_init)(uint8_t quality)
{
    main_psg_init_with_io(quality, true);
}

static void __no_inline_not_in_flash_func(main_psg_write_ring_push)(uint8_t port, uint8_t data)
{
    uint32_t head = main_psg_write_ring_head;
    uint32_t next = (head + 1u) & MAIN_PSG_WRITE_RING_MASK;
    if (next == main_psg_write_ring_tail)
    {
        atrace_note_psg_drop();
        return; // ring full: drop PSG write (audio only; mapper state unaffected)
    }
    uint32_t now = time_us_32();
    if (port == MAIN_PSG_PORT_REG)
    {
        main_psg_reg_latch = data & 0x1Fu;
    }
    else if (main_psg_reg_latch >= 8u && main_psg_reg_latch <= 10u)
    {
        if ((uint32_t)(now - main_psg_pcm_last_us) < MAIN_PSG_PCM_GAP_US)
        {
            if (main_psg_pcm_score < 255u && ++main_psg_pcm_score >= MAIN_PSG_PCM_DETECT_WRITES)
                main_psg_pcm_detected = true;
        }
        else
        {
            main_psg_pcm_score = 0;
        }
        main_psg_pcm_last_us = now;
    }
    main_psg_write_ring[head] = (uint16_t)(((uint16_t)port << 8) | data);
    main_psg_write_stamp[head] = (uint16_t)now;
    __dmb();
    main_psg_write_ring_head = next;
}

// Applies queued writes to the mirrored PSG; the caller holds main_psg_lock.
// While a volume-register sample stream is being replayed a write waits until
// the virtual clock reaches its capture time; otherwise everything is applied.
static void __no_inline_not_in_flash_func(main_psg_apply_ring_locked)(uint32_t budget)
{
    uint32_t tail = main_psg_write_ring_tail;
    const uint32_t head = main_psg_write_ring_head;
    __dmb();
    const bool paced = main_psg_pcm_paced &&
                       ((head - tail) & MAIN_PSG_WRITE_RING_MASK) < MAIN_PSG_WRITE_RING_SIZE - 16u;
    while (tail != head && budget-- != 0u)
    {
        if (paced && (uint16_t)(main_psg_pcm_v - main_psg_write_stamp[tail]) >= 0x8000u)
            break; // captured after the virtual clock: not due yet
        uint16_t entry = main_psg_write_ring[tail];
        PSG_writeIO(&main_psg_instance, (uint8_t)(entry >> 8), (uint8_t)entry);
        tail = (tail + 1u) & MAIN_PSG_WRITE_RING_MASK;
    }
    main_psg_write_ring_tail = tail;
}

// Advances the virtual clock by one rendered sample; the caller holds main_psg_lock.
static void __no_inline_not_in_flash_func(main_psg_pcm_tick_locked)(void)
{
    if (!main_psg_pcm_detected)
    {
        main_psg_pcm_paced = false;
        return;
    }

    const uint32_t now = time_us_32();
    if ((uint32_t)(now - main_psg_pcm_last_us) > MAIN_PSG_PCM_IDLE_US)
    {
        main_psg_pcm_detected = false;
        main_psg_pcm_score = 0;
        main_psg_pcm_paced = false;
        return;
    }

    if (!main_psg_pcm_paced)
    {
        main_psg_pcm_paced = true;
        main_psg_pcm_v = now - MAIN_PSG_PCM_LAG_US;
        main_psg_pcm_frac = 0;
        return;
    }

    uint32_t rate = main_psg_instance.rate;
    if (rate != main_psg_pcm_step_rate)
    {
        main_psg_pcm_step_rate = rate;
        main_psg_pcm_step = (uint32_t)(((uint64_t)1000000u << 16) / rate);
    }
    main_psg_pcm_frac += main_psg_pcm_step;
    main_psg_pcm_v += main_psg_pcm_frac >> 16;
    main_psg_pcm_frac &= 0xFFFFu;

    int32_t lag = (int32_t)(now - main_psg_pcm_v);
    if (lag < MAIN_PSG_PCM_MIN_LAG_US || lag > MAIN_PSG_PCM_MAX_LAG_US)
    {
        // The renderer stalled or ran far ahead: flush what is queued and restart the clock.
        main_psg_pcm_paced = false;
        main_psg_apply_ring_locked(UINT32_MAX);
        main_psg_pcm_paced = true;
        main_psg_pcm_v = now - MAIN_PSG_PCM_LAG_US;
        main_psg_pcm_frac = 0;
    }
}

static void __no_inline_not_in_flash_func(main_psg_drain_write_ring)(void)
{
    uint32_t save = spin_lock_blocking(main_psg_lock);
    main_psg_apply_ring_locked(UINT32_MAX);
    spin_unlock(main_psg_lock, save);
}

static bool __no_inline_not_in_flash_func(main_psg_handle_io_write)(uint8_t port, uint8_t data)
{
    if (!main_psg_ready)
        return false;
    if (port == MAIN_PSG_PORT_REG || port == MAIN_PSG_PORT_DATA)
    {
        // Core 0 (mapper mode) or core 1 queues the write, stamped with its capture
        // time, without taking main_psg_lock, so core 0 never stalls and drops
        // mapper writes. The audio renderer applies it in main_psg_calc_sample*().
        main_psg_write_ring_push(port, data);
        return true;
    }
    return false;
}

static void __no_inline_not_in_flash_func(main_psg_service_io)(void)
{
    if (!main_psg_ready)
        return;

    if (!main_psg_core1_services_io)
    {
        // core0 owns the MSX I/O write FIFO (mapper mode); apply the PSG writes
        // it queued for us here on core1, next to audio generation.
        main_psg_drain_write_ring();
        return;
    }

    uint16_t io_addr;
    uint8_t io_data;
    while (pio_try_get_io_write(&io_addr, &io_data))
        main_psg_handle_io_write((uint8_t)(io_addr & 0xFFu), io_data);

    while (pio_try_get_io_read(&io_addr))
    {
        pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read,
                            pio_build_token(false, 0xFFu));
    }
}

static void __no_inline_not_in_flash_func(dual_psg_service_io)(void)
{
    if (!dual_psg_ready)
        return;

    if (!dual_psg_core1_services_io)
    {
        // core0 owns the MSX I/O write FIFO (mapper mode); apply the writes it
        // queued for the mirrored PSG and the secondary PSG here on core1.
        main_psg_drain_write_ring();
        dual_psg_drain_write_ring();
        return;
    }

    uint16_t io_addr;
    uint8_t io_data;
    while (pio_try_get_io_write(&io_addr, &io_data))
    {
        uint8_t port = io_addr & 0xFFu;
        if (main_psg_handle_io_write(port, io_data))
            continue;
        (void)dual_psg_handle_io_write(port, io_data);
    }

    while (pio_try_get_io_read(&io_addr))
    {
        uint8_t data = 0xFFu;
        bool respond = sn_handle_io_read((uint8_t)io_addr, &data);
        io_read_respond(respond, data);
    }
}

static inline int16_t __not_in_flash_func(dual_psg_calc_sample)(void)
{
    if (!dual_psg_ready)
        return 0;

    uint32_t save = spin_lock_blocking(dual_psg_lock);
    int16_t sample = sn_audio_selected() ? sn76489_sample(&sn_chip)
                                       : clamp_i16((int32_t)PSG_calc(&psg_instance) << PSG_VOLUME_SHIFT);
    spin_unlock(dual_psg_lock, save);
    return sample;
}

static int16_t __no_inline_not_in_flash_func(main_psg_calc_sample_shifted)(uint8_t volume_shift)
{
    if (!main_psg_ready)
        return 0;

    uint32_t save = spin_lock_blocking(main_psg_lock);
    main_psg_pcm_tick_locked();
    main_psg_apply_ring_locked(UINT32_MAX);
    int16_t sample = clamp_i16((int32_t)PSG_calc(&main_psg_instance) << volume_shift);
    spin_unlock(main_psg_lock, save);
    return sample;
}

static inline int16_t __not_in_flash_func(main_psg_calc_sample)(void)
{
    return main_psg_calc_sample_shifted(PSG_VOLUME_SHIFT);
}

static int16_t __not_in_flash_func(wavegame_psg_calc_sample)(void)
{
    if (!wavegame_psg_mirror_active)
        return 0;
    main_psg_drain_write_ring();
    return apply_audio_volume(main_psg_calc_sample());
}

static void __not_in_flash_func(wavegame_psg_set_sample_rate)(uint32_t sample_rate)
{
    if (!wavegame_psg_mirror_active || !main_psg_ready || sample_rate == 0)
        return;
    uint32_t save = spin_lock_blocking(main_psg_lock);
    PSG_setRate(&main_psg_instance, sample_rate);
    spin_unlock(main_psg_lock, save);
}

static inline bool __not_in_flash_func(main_psg_has_audible_channels_unlocked)(void)
{
    uint8_t mixer = main_psg_instance.reg[7];
    for (uint8_t channel = 0; channel < 3; channel++)
    {
        uint8_t volume = main_psg_instance.reg[8 + channel] & 0x1Fu;
        if ((volume & 0x10u) != 0u)
        {
            if (main_psg_instance.env_freq == 0u)
                continue;
        }
        else if ((volume & 0x0Fu) == 0u)
        {
            continue;
        }

        bool tone_enabled = (mixer & (1u << channel)) == 0u;
        bool noise_enabled = (mixer & (1u << (channel + 3u))) == 0u;
        if (tone_enabled || noise_enabled)
            return true;
    }
    return false;
}

// Renders the mirrored PSG unconditionally and reports, separately, whether any
// channel is nominally audible.
//
// The audible flag must NOT be used to gate the audio. emu2149's volume table
// starts at 0 (`voltbl[x][0] == 0x00`), so a channel at volume 0 already
// renders as exactly 0 - verified on the host, where a silent channel produced
// 0 non-zero samples in a full second. Gating therefore removes nothing, while
// forcing the output to 0 whenever the flag drops hard-switches the signal
// feeding the DC blocker in the MSX-MUSIC mixer. Mixing unconditionally also
// matches the SCC and dual-PSG paths, which have never gated.
static int16_t __no_inline_not_in_flash_func(main_psg_calc_sample_reporting)(uint8_t volume_shift,
                                                                          bool *audible_out)
{
    if (!main_psg_ready)
    {
        *audible_out = false;
        return 0;
    }

    uint32_t save = spin_lock_blocking(main_psg_lock);
    main_psg_pcm_tick_locked();
    main_psg_apply_ring_locked(UINT32_MAX);
    bool audible = main_psg_has_audible_channels_unlocked();
    // Clock the emulator on every sample regardless: skipping PSG_calc() would
    // freeze the tone, noise and envelope phase and resume mid-cycle later.
    int16_t raw;
    ATRACE_TIME_PSG(raw = PSG_calc(&main_psg_instance));
    int16_t sample = clamp_i16((int32_t)raw << volume_shift);
    spin_unlock(main_psg_lock, save);
    *audible_out = audible;
    return sample;
}

static void __attribute__((noinline)) sn_write_stereo_sample(int16_t *samples, int index)
{
    int16_t secondary = dual_psg_calc_sample();
    int16_t sample = apply_audio_volume(soft_limit_i16((int32_t)secondary + main_psg_calc_sample()));
    samples[index * 2] = sample;
    samples[index * 2 + 1] = sample;
}

static void __attribute__((noinline)) __scratch_x("secondary_audio") dual_psg_write_stereo_sample(int16_t *samples, int index)
{
    if (sn_audio_selected())
    {
        sn_write_stereo_sample(samples, index);
        return;
    }
    int16_t secondary = dual_psg_calc_sample();
    if (ctrl_psg_emulation != 0u && main_psg_ready)
    {
        samples[index * 2] = apply_audio_volume(main_psg_calc_sample());
        samples[index * 2 + 1] = apply_audio_volume(secondary);
        return;
    }

    int16_t sample = clamp_i16((int32_t)secondary + main_psg_calc_sample());
    sample = apply_audio_volume(sample);
    samples[index * 2] = sample;
    samples[index * 2 + 1] = sample;
}

static void __attribute__((noinline)) sn_report_drops(void)
{
    if (sn_audio_selected() && sn_bus.dropped != sn_bus.reported)
    {
        sn_bus.reported = sn_bus.dropped;
        printf("SN76489: write queue overflow (%lu writes lost)\n", (unsigned long)sn_bus.reported);
    }
}

static void __no_inline_not_in_flash_func(core1_dual_psg_audio)(void)
{
    while (true)
    {
        while (true)
        {
            dual_psg_service_io();
            struct audio_buffer *buffer = take_audio_buffer(dual_psg_audio_pool, false);
            if (buffer)
            {
                int16_t *samples = (int16_t *)buffer->buffer->bytes;
                for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
                {
                    dual_psg_service_io();
                    dual_psg_write_stereo_sample(samples, i);
                }
                buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
                give_audio_buffer(dual_psg_audio_pool, buffer);
                sn_report_drops();
                break;
            }
            tight_loop_contents();
        }
    }
}

static void dual_psg_audio_init(void)
{
    if (dual_psg_audio_started)
        return;

    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        dual_psg_audio_pool = handoff_pool;
        dual_psg_audio_started = true;
        return;
    }

    static audio_format_t dual_psg_audio_format = {
        .sample_freq = PSG_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    static struct audio_buffer_format dual_psg_producer_format = {
        .format = &dual_psg_audio_format,
        .sample_stride = 4,
    };

    dual_psg_audio_pool = audio_new_producer_pool(&dual_psg_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        dual_psg_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config dual_psg_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    dual_psg_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&dual_psg_audio_format, &dual_psg_i2s_config);
    audio_i2s_connect(dual_psg_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    dual_psg_audio_started = true;
}

static void start_dual_psg_audio(void)
{
    dual_psg_init();
    dual_psg_core1_services_io = true;
    dual_psg_audio_init();
    if (sn_audio_selected() && !dual_psg_audio_pool)
        panic("SN76489: cannot allocate audio");
    if (dual_psg_audio_pool)
        multicore_launch_core1(core1_dual_psg_audio);
}

static void dual_psg_audio_init_for_system(bool service_io_on_core1)
{
    dual_psg_init();
    dual_psg_core1_services_io = service_io_on_core1;
    if (ctrl_psg_emulation != 0u)
    {
        main_psg_init(PSG_QUALITY_HIGH);
        main_psg_core1_services_io = service_io_on_core1;
    }
    dual_psg_audio_init();
}

static void __attribute__((noinline)) dual_psg_audio_service_buffer(void)
{
    if (!dual_psg_audio_started || !dual_psg_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(dual_psg_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        dual_psg_service_io();
        dual_psg_write_stereo_sample(samples, i);
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(dual_psg_audio_pool, buffer);
    sn_report_drops();
}

static void __no_inline_not_in_flash_func(core1_main_psg_audio)(void)
{
    while (true)
    {
        while (true)
        {
            main_psg_service_io();
            struct audio_buffer *buffer = take_audio_buffer(main_psg_audio_pool, false);
            if (buffer)
            {
                int16_t *samples = (int16_t *)buffer->buffer->bytes;
                for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
                {
                    main_psg_service_io();
                    int16_t sample = apply_audio_volume(main_psg_calc_sample());
                    samples[i * 2] = sample;
                    samples[i * 2 + 1] = sample;
                }
                buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
                give_audio_buffer(main_psg_audio_pool, buffer);
                break;
            }
            tight_loop_contents();
        }
    }
}

static void main_psg_audio_init(void)
{
    if (main_psg_audio_started)
        return;

    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        main_psg_audio_pool = handoff_pool;
        main_psg_audio_started = true;
        return;
    }

    static audio_format_t main_psg_audio_format = {
        .sample_freq = PSG_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    static struct audio_buffer_format main_psg_producer_format = {
        .format = &main_psg_audio_format,
        .sample_stride = 4,
    };

    main_psg_audio_pool = audio_new_producer_pool(&main_psg_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        main_psg_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config main_psg_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    main_psg_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&main_psg_audio_format, &main_psg_i2s_config);
    audio_i2s_connect(main_psg_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    main_psg_audio_started = true;
}

static void main_psg_audio_init_for_system(bool service_io_on_core1)
{
    main_psg_init(PSG_QUALITY_HIGH);
    main_psg_core1_services_io = service_io_on_core1;
    main_psg_audio_init();
}

static inline void __not_in_flash_func(main_psg_audio_service_buffer)(void)
{
    if (!main_psg_audio_started || !main_psg_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(main_psg_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        main_psg_service_io();
        int16_t sample = apply_audio_volume(main_psg_calc_sample());
        samples[i * 2] = sample;
        samples[i * 2 + 1] = sample;
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(main_psg_audio_pool, buffer);
}

static void start_main_psg_audio(bool service_io_on_core1)
{
    main_psg_audio_init_for_system(service_io_on_core1);
    if (main_psg_audio_pool)
        multicore_launch_core1(core1_main_psg_audio);
}

static system_audio_profile_t system_audio_resolve_profile(void)
{
    if (sn_audio_selected())
        return SYSTEM_AUDIO_PROFILE_DUAL_PSG;
    if (ctrl_audio_selection == AUDIO_PROFILE_MAKOTO_OPNA)
        return SYSTEM_AUDIO_PROFILE_MAKOTO;
    if (ctrl_audio_selection == AUDIO_PROFILE_OPL4_22K)
        return SYSTEM_AUDIO_PROFILE_OPL4;
    if (ctrl_audio_selection == AUDIO_PROFILE_MSX_AUDIO)
        return SYSTEM_AUDIO_PROFILE_MSX_AUDIO;
    if (ctrl_audio_selection == AUDIO_PROFILE_MSX_MUSIC)
        return SYSTEM_AUDIO_PROFILE_MSX_MUSIC;
    if (ctrl_audio_selection == AUDIO_PROFILE_DUAL_PSG)
        return SYSTEM_AUDIO_PROFILE_DUAL_PSG;
    if (ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG05 || ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG05_4MHZ)
        return SYSTEM_AUDIO_PROFILE_YM2151_SFG05;
    if (ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG01 || ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG01_4MHZ)
        return SYSTEM_AUDIO_PROFILE_YM2151_SFG01;
    if (ctrl_audio_selection == AUDIO_PROFILE_SCC_EXTERNAL)
        return SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL;
    if (ctrl_audio_selection == AUDIO_PROFILE_SCC_PLUS_EXTERNAL)
        return SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL;
    if (ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC)
        return SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL;
    if (ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC_PLUS)
        return SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL;
    if (ctrl_psg_emulation != 0u)
        return SYSTEM_AUDIO_PROFILE_MAIN_PSG;
    return SYSTEM_AUDIO_PROFILE_NONE;
}

// Shared Core 1 yields to the storage backend between these render slices.
#define MSX_MUSIC_SHARED_SLICE_SAMPLES 16u
#define MSX_MUSIC_SHARED_IO_BUDGET 16u
static bool msx_music_shared_audio = false;

// One-shot setup of the audio profile: kept out of line, since it is called from
// every Nextor loader (all in SRAM) and each inlined copy carries the whole switch.
static void __attribute__((noinline)) system_audio_init_for_sunrise(bool service_io_on_core1)
{
    system_audio_profile_t profile = system_audio_resolve_profile();
    switch (profile)
    {
    case SYSTEM_AUDIO_PROFILE_MSX_MUSIC:
        msx_music_shared_audio = true;
        msx_music_core1_services_io = service_io_on_core1;
        msx_music_init();
        if (ctrl_psg_emulation != 0u)
        {
            // Use the same high-quality PSG renderer as every other profile.
            // The fast renderer point-samples the ~1.79 MHz PSG once per output
            // sample and disables emu2149's Nyquist guard (`freq_limit = 0`),
            // which aliases badly - measured at 3.4% non-harmonic energy at
            // 1.7 kHz rising to 18.9% at 14 kHz, against 1.2% and 7.2% here.
            // Noise-based effects, which is what the reported ROM plays, are
            // the worst case and cannot be helped by the Nyquist guard at all.
            main_psg_init(PSG_QUALITY_HIGH);
            // The mixer runs at the YM2413's native rate, so the mirrored PSG
            // has to render at that rate too or every PSG note is transposed.
            PSG_setRate(&main_psg_instance, MSX_MUSIC_SAMPLE_RATE);
            main_psg_core1_services_io = service_io_on_core1;
        }
        msx_music_audio_init();
        break;
    case SYSTEM_AUDIO_PROFILE_DUAL_PSG:
        dual_psg_audio_init_for_system(service_io_on_core1);
        if (sn_audio_selected() && !dual_psg_audio_pool)
            panic("SN76489: cannot allocate audio");
        break;
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG05:
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG01:
        ym2151_init(profile == SYSTEM_AUDIO_PROFILE_YM2151_SFG01 ? YM2151_SFG01 : YM2151_SFG05);
        if (ctrl_psg_emulation != 0u)
        {
            main_psg_init(PSG_QUALITY_HIGH);
            main_psg_core1_services_io = service_io_on_core1;
        }
        ym2151_audio_init();
        break;
    case SYSTEM_AUDIO_PROFILE_MAKOTO:
        // Only the OPNA is served: its SSG replaces the PSG mirror.
        makoto_init(service_io_on_core1);
        ym2151_audio_init();
        break;
    case SYSTEM_AUDIO_PROFILE_OPL4:
        // No PSG mirror (forced off at launch). If the chip cannot be built the
        // profile stays inactive and the I/O bus untouched: the entry runs silent.
        if (!opl4_start(service_io_on_core1))
            profile = SYSTEM_AUDIO_PROFILE_NONE;
        break;
    case SYSTEM_AUDIO_PROFILE_MSX_AUDIO:
        // Same rule: no PSG mirror, and a failed start leaves the bus untouched.
        if (!msxaudio_start(service_io_on_core1))
            profile = SYSTEM_AUDIO_PROFILE_NONE;
        break;
    case SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL:
    case SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL:
        scc_audio_init_for_type(profile == SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL ? SCC_ENHANCED : SCC_STANDARD);
        if (ctrl_psg_emulation != 0u)
        {
            main_psg_init(PSG_QUALITY_HIGH);
            main_psg_core1_services_io = service_io_on_core1;
        }
        i2s_audio_init_scc();
        break;
    case SYSTEM_AUDIO_PROFILE_MAIN_PSG:
        main_psg_audio_init_for_system(service_io_on_core1);
        break;
    default:
        break;
    }
    __dmb();
    system_audio_profile = profile;
}

static inline bool __not_in_flash_func(system_audio_handle_io_write)(uint8_t port, uint8_t data)
{
    switch (system_audio_profile)
    {
    case SYSTEM_AUDIO_PROFILE_MSX_MUSIC:
        if (main_psg_handle_io_write(port, data))
            return true;
        if (port == MSX_MUSIC_PORT_REG || port == MSX_MUSIC_PORT_DATA)
        {
            atrace_note_opll_write(port, port == MSX_MUSIC_PORT_DATA, data);
            msx_music_write_io(port, data);
            return true;
        }
        return false;
    case SYSTEM_AUDIO_PROFILE_DUAL_PSG:
        if (main_psg_handle_io_write(port, data))
            return true;
        return dual_psg_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_MAIN_PSG:
        return main_psg_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_MAKOTO:
        return makoto_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_OPL4:
        return opl4_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_MSX_AUDIO:
        return msxaudio_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG05:
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG01:
    case SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL:
    case SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL:
        return main_psg_handle_io_write(port, data);
    default:
        return false;
    }
}

static bool __no_inline_not_in_flash_func(system_audio_handle_io_read)(uint8_t port, uint8_t *data)
{
    if (system_audio_profile == SYSTEM_AUDIO_PROFILE_MAKOTO)
        return makoto_handle_io_read(port, data);
    if (system_audio_profile == SYSTEM_AUDIO_PROFILE_OPL4)
        return opl4_handle_io_read(port, data);
    if (system_audio_profile == SYSTEM_AUDIO_PROFILE_MSX_AUDIO)
        return msxaudio_handle_io_read(port, data);
    return sn_handle_io_read(port, data);
}

static inline void __not_in_flash_func(system_audio_service_core1)(void)
{
    switch (system_audio_profile)
    {
    case SYSTEM_AUDIO_PROFILE_MSX_MUSIC:
        msx_music_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_DUAL_PSG:
        dual_psg_service_io();
        dual_psg_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_MAIN_PSG:
        main_psg_service_io();
        main_psg_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG05:
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG01:
        // service_psg_io drains the primary-PSG ring core0 queued in mapper mode
        // (no-op when PSG Mirror is off), keeping mirrored PSG audio alive.
        ym2151_audio_service_buffer(true);
        break;
    case SYSTEM_AUDIO_PROFILE_MAKOTO:
        makoto_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_OPL4:
        opl4_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_MSX_AUDIO:
        msxaudio_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL:
    case SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL:
        main_psg_service_io();
        scc_audio_service_buffer();
        break;
    default:
        break;
    }
}

static void __not_in_flash_func(msx_music_init)(void)
{
    debug_trace("DBG music_init enter ready=%u opll=%p lock=%p", msx_music_ready ? 1u : 0u,
                (void *)msx_music_instance, (void *)msx_music_lock);
    if (msx_music_ready)
        return;

    if (!msx_music_instance) {
        debug_trace("DBG music_init alloc");
        msx_music_instance = OPLL_new(MSX_MUSIC_CLOCK, MSX_MUSIC_SAMPLE_RATE);
    }
    debug_trace("DBG music_init allocated=%p", (void *)msx_music_instance);
    if (!msx_music_instance)
        panic("MSX-MUSIC: cannot allocate OPLL state");

    if (!msx_music_lock) {
        debug_trace("DBG music_init lock claim");
        msx_music_lock = spin_lock_instance(spin_lock_claim_unused(true));
    }
    debug_trace("DBG music_init lock=%p", (void *)msx_music_lock);

    debug_trace("DBG music_init reset");
    OPLL_reset(msx_music_instance);
    OPLL_setChipType(msx_music_instance, OPLL_2413_TONE);
    OPLL_resetPatch(msx_music_instance, OPLL_2413_TONE);
    msx_music_reset_filters();
    debug_trace("DBG music_init pio");
    msx_pio_io_bus_init();
    msx_music_ready = true;
    debug_trace("DBG music_init done");
}

/* Output conditioning to narrow the quality gap with openMSX, whose final mix
 * passes through a DC blocker plus output filtering. We do the same on the raw
 * OPLL sample (before gain/limiting): a ~35 Hz DC blocker removes any constant
 * offset that would otherwise add a steady hiss/thump through the DAC, and a
 * gentle 1-pole low-pass (~16 kHz) softens the YM2413 exponential-DAC
 * quantization noise without dulling the music. */
static float msx_music_dc_x1 = 0.0f;   /* DC blocker previous input  */
static float msx_music_dc_y1 = 0.0f;   /* DC blocker previous output */
static float msx_music_lp_y1 = 0.0f;   /* low-pass previous output   */
static float msx_music_psg_dc_x1 = 0.0f; /* mirrored-PSG DC blocker previous input  */
static float msx_music_psg_dc_y1 = 0.0f; /* mirrored-PSG DC blocker previous output */
#define MSX_MUSIC_DC_R   0.995f         /* DC blocker pole (~35 Hz cutoff) */
#define MSX_MUSIC_LP_A   0.70f          /* 1-pole LPF coeff (~16 kHz cutoff) */

static inline void msx_music_reset_filters(void)
{
    msx_music_dc_x1 = 0.0f;
    msx_music_dc_y1 = 0.0f;
    msx_music_lp_y1 = 0.0f;
    msx_music_psg_dc_x1 = 0.0f;
    msx_music_psg_dc_y1 = 0.0f;
}

static inline int32_t __not_in_flash_func(msx_music_filter_sample)(int16_t in)
{
    float x = (float)in;
    /* DC blocker: y = x - x1 + R*y1 */
    float dc = x - msx_music_dc_x1 + MSX_MUSIC_DC_R * msx_music_dc_y1;
    msx_music_dc_x1 = x;
    msx_music_dc_y1 = dc;
    /* 1-pole low-pass: y += A*(x - y) */
    msx_music_lp_y1 += MSX_MUSIC_LP_A * (dc - msx_music_lp_y1);
    return (int32_t)msx_music_lp_y1;
}

static inline int16_t __not_in_flash_func(msx_music_soft_limit)(int32_t g)
{
    int32_t mag = (g < 0) ? -g : g;
    if (mag <= MSX_MUSIC_LIMIT_KNEE)
        return (int16_t)g;

    const int32_t range = MSX_MUSIC_LIMIT_CEIL - MSX_MUSIC_LIMIT_KNEE;
    int32_t excess = mag - MSX_MUSIC_LIMIT_KNEE;
    int32_t compressed = (int32_t)(((int64_t)range * excess) / (range + excess));
    int32_t out = MSX_MUSIC_LIMIT_KNEE + compressed;
    if (out > MSX_MUSIC_LIMIT_CEIL)
        out = MSX_MUSIC_LIMIT_CEIL;
    return (int16_t)((g < 0) ? -out : out);
}

static inline int32_t __not_in_flash_func(msx_music_calc_sample)(void)
{
    if (!msx_music_ready)
        return 0;

    int16_t sample;
    if (msx_music_shared_audio && !msx_music_core1_services_io)
    {
        // SYSTEM producers only queue writes; Core 1 exclusively owns OPLL.
        // Avoid disabling interrupts and taking a spinlock at every native tick.
        ATRACE_TIME_FM(sample = OPLL_calc(msx_music_instance));
    }
    else
    {
        uint32_t save = spin_lock_blocking(msx_music_lock);
        ATRACE_TIME_FM(sample = OPLL_calc(msx_music_instance));
        spin_unlock(msx_music_lock, save);
    }
    int32_t filtered = msx_music_filter_sample(sample);
    return (filtered * MSX_MUSIC_GAIN_NUM) >> MSX_MUSIC_GAIN_SHIFT;
}

static inline void __not_in_flash_func(msx_music_write_ring_push)(uint8_t port, uint8_t data)
{
    uint32_t head = msx_music_write_ring_head;
    uint32_t next = (head + 1u) & MSX_MUSIC_WRITE_RING_MASK;
    if (next == msx_music_write_ring_tail)
    {
        atrace_note_opll_drop();
        return; // ring full: drop write (audio only; mapper state unaffected)
    }
    msx_music_write_ring[head] = (uint16_t)(((uint16_t)port << 8) | data);
    __dmb();
    msx_music_write_ring_head = next;
}

static inline void __not_in_flash_func(msx_music_drain_write_ring)(void)
{
    if (!msx_music_ready)
        return;
    uint32_t tail = msx_music_write_ring_tail;
    const uint32_t head = msx_music_write_ring_head;
    __dmb();
    if (tail == head)
        return;

    uint32_t remaining = msx_music_shared_audio ? MSX_MUSIC_SHARED_IO_BUDGET : UINT32_MAX;
    uint32_t save = spin_lock_blocking(msx_music_lock);
    while (tail != head && remaining-- != 0u)
    {
        uint16_t entry = msx_music_write_ring[tail];
        uint8_t port = (uint8_t)(entry >> 8);
        uint8_t data = (uint8_t)(entry & 0xFFu);
        OPLL_writeIO(msx_music_instance, port, data);
        tail = (tail + 1u) & MSX_MUSIC_WRITE_RING_MASK;
        __dmb();
        msx_music_write_ring_tail = tail;
    }
    spin_unlock(msx_music_lock, save);
}

static inline void __not_in_flash_func(msx_music_drain_psg_write_ring)(void)
{
    if (!main_psg_ready)
        return;
    uint32_t tail = main_psg_write_ring_tail;
    const uint32_t head = main_psg_write_ring_head;
    __dmb();
    if (tail == head)
        return;

    uint32_t remaining = msx_music_shared_audio ? MSX_MUSIC_SHARED_IO_BUDGET : UINT32_MAX;
    uint32_t save = spin_lock_blocking(main_psg_lock);
    main_psg_apply_ring_locked(remaining);
    spin_unlock(main_psg_lock, save);
}

static inline void __not_in_flash_func(msx_music_write_io)(uint8_t port, uint8_t data)
{
    if (!msx_music_ready)
        return;

    // The YM2413 has a single address latch: a register write is an address
    // write followed by a data write, and the two must be applied by the same
    // core. Core 1 owns the emulator, so anything originating on Core 0 - the
    // memory-mapped FM-PAC aperture (0x7FF4/0x7FF5) dispatched from the bus
    // loop - is queued for Core 1 rather than applied here.
    //
    // Applying it directly, which is what the FM-PAC loaders used to do
    // whenever Core 1 owned the I/O FIFO, let the two cores interleave halves
    // of different register writes: Core 1 latches 0x30, Core 0 overwrites the
    // latch with 0x21, and Core 1's data byte then lands in 0x21. The intended
    // write is lost and a stray value is poked into a key/block register, which
    // is heard as missing or wrong instruments and notes that never stop.
    if (get_core_num() != 1u)
    {
        msx_music_write_ring_push(port, data);
        return;
    }

    uint32_t save = spin_lock_blocking(msx_music_lock);
    OPLL_writeIO(msx_music_instance, port, data);
    spin_unlock(msx_music_lock, save);
}

static inline void __not_in_flash_func(msx_music_service_io)(void)
{
    if (!msx_music_ready)
        return;

    // Core 0 queues its memory-mapped FM-PAC register writes in both ownership
    // modes, so the hand-off rings are drained here regardless of which core
    // owns the I/O FIFO.
    msx_music_drain_psg_write_ring();
    msx_music_drain_write_ring();

    if (!msx_music_core1_services_io)
        return;

    uint16_t io_addr;
    uint8_t io_data;
    uint32_t remaining = msx_music_shared_audio ? MSX_MUSIC_SHARED_IO_BUDGET : UINT32_MAX;
    while (remaining-- != 0u && pio_try_get_io_write(&io_addr, &io_data))
    {
        uint8_t port = io_addr & 0xFFu;
        if (main_psg_handle_io_write(port, io_data))
            continue;
        if (port == MSX_MUSIC_PORT_REG || port == MSX_MUSIC_PORT_DATA)
        {
#if EXPLORER_USB_STDIO_DEBUG
            fmpac_io_fm_writes++;
#endif
            atrace_note_opll_write(port, port == MSX_MUSIC_PORT_DATA, io_data);
            msx_music_write_io(port, io_data);
        }
    }

    remaining = msx_music_shared_audio ? MSX_MUSIC_SHARED_IO_BUDGET : UINT32_MAX;
    while (remaining-- != 0u && pio_try_get_io_read(&io_addr))
    {
        pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read,
                            pio_build_token(false, 0xFFu));
    }
}

static inline int32_t __not_in_flash_func(msx_music_calc_psg_sample)(bool *audible_out)
{
    /* Mix the mirrored PSG unconditionally. It was previously forced to 0
     * whenever no channel looked audible; that gate is provably redundant,
     * because a silent PSG channel already renders as 0, so removing it is a
     * simplification rather than an audible change. */
    int16_t psg_sample = main_psg_calc_sample_reporting(MSX_MUSIC_PSG_VOLUME_SHIFT, audible_out);

    /* emu2149 output is unipolar (three 0..4080 channel levels summed), so the
     * mirrored PSG carries a DC pedestal roughly half its own amplitude. Summing
     * that straight into the FM mix would offset the whole signal and step every
     * time a channel starts or stops, so strip it with the same ~35 Hz blocker
     * used on the FM side. */
    float x = (float)psg_sample;
    float dc = x - msx_music_psg_dc_x1 + MSX_MUSIC_DC_R * msx_music_psg_dc_y1;
    msx_music_psg_dc_x1 = x;
    msx_music_psg_dc_y1 = dc;
    return (int32_t)dc;
}

static inline void __not_in_flash_func(msx_music_write_stereo_sample)(int16_t *samples, int index)
{
    int32_t music = msx_music_calc_sample();
    msx_music_service_io();
    bool psg_audible = false;
    int32_t psg = msx_music_calc_psg_sample(&psg_audible);

    /* Sum both sources into both channels, the way a real FM-PAC and the
     * machine's own PSG both reach the MSX audio bus. The previous code routed
     * FM to the left channel and the PSG to the right *only while the PSG had
     * audible channels*, and sent FM to both channels otherwise, so every time a
     * sound effect started or stopped the FM level moved by 6 dB in a mono sum
     * and the right channel cut between two unrelated signals. */
    int16_t mixed = apply_audio_volume(msx_music_soft_limit(music + psg));
    samples[index * 2] = mixed;
    samples[index * 2 + 1] = mixed;

    int32_t sum = music + psg;
    int32_t mag = sum < 0 ? -sum : sum;
    atrace_note_fm_sample(music, psg, mixed, mag > MSX_MUSIC_LIMIT_KNEE, psg_audible);
}

#if EXPLORER_AUDIO_TRACE || EXPLORER_USB_STDIO_DEBUG
// The full tracer calls this periodically; CDC-only builds request it with
// 'f' so register inspection does not continuously interrupt audio service.
static void audio_trace_dump_opll_state(void)
{
    // Read sticky flags before printing: the snapshot output can itself stall
    // servicing, so flags from subsequent snapshots may include this overhead.
    uint32_t mem_debug = msx_bus.pio ? msx_bus.pio->fdebug : 0;
    uint32_t io_debug = msx_io_bus.pio_write ? msx_io_bus.pio_write->fdebug : 0;
#if EXPLORER_USB_STDIO_DEBUG
    const uint8_t *bios = flash_rom + FMPAC_BIOS_FLASH_OFFSET;
    printf("[fm.bios] header=%02X%02X signature=%.8s bank=%u control=%02X keys=%02X/%02X reads=%lu io_wr=%lu mem_wr=%lu\n",
           bios[0], bios[1], (const char *)(bios + 0x18),
           (unsigned)system_fmpac.page, (unsigned)system_fmpac.control,
           (unsigned)system_fmpac.sram_key_5ffe, (unsigned)system_fmpac.sram_key_5fff,
           (unsigned long)fmpac_signature_reads, (unsigned long)fmpac_io_fm_writes,
           (unsigned long)fmpac_memory_fm_writes);
#endif
    printf("[fm.bus] mem_fdebug=%08lX io_fdebug=%08lX io_core1=%u shared=%u\n",
           (unsigned long)mem_debug, (unsigned long)io_debug,
           (unsigned)msx_music_core1_services_io, (unsigned)msx_music_shared_audio);
    printf("[fm.rate] output=%lu opll_clk=%lu opll_rate=%lu resampler=%u mask=%08lX\n",
           (unsigned long)(msx_music_audio_pool ? msx_music_audio_pool->format->sample_freq : 0),
           (unsigned long)(msx_music_instance ? msx_music_instance->clk : 0),
           (unsigned long)(msx_music_instance ? msx_music_instance->rate : 0),
           (unsigned)(msx_music_instance && msx_music_instance->conv),
           (unsigned long)(msx_music_instance ? msx_music_instance->mask : 0));
    printf("[fm.cfg] ready=%u audio=%u gain=%u/%u knee=%d vol=%u%% | FMring depth=%lu/%lu | "
           "PSGmirror=%s ready=%u PSGring depth=%lu/%lu\r\n",
           (unsigned)msx_music_ready, (unsigned)msx_music_audio_started,
           MSX_MUSIC_GAIN_NUM, 1u << MSX_MUSIC_GAIN_SHIFT,
           MSX_MUSIC_LIMIT_KNEE, (unsigned)ctrl_audio_volume,
           (unsigned long)((msx_music_write_ring_head - msx_music_write_ring_tail) &
                           MSX_MUSIC_WRITE_RING_MASK),
           (unsigned long)MSX_MUSIC_WRITE_RING_SIZE,
           ctrl_psg_emulation ? "ON" : "off", (unsigned)main_psg_ready,
           (unsigned long)((main_psg_write_ring_head - main_psg_write_ring_tail) &
                           MAIN_PSG_WRITE_RING_MASK),
           (unsigned long)MAIN_PSG_WRITE_RING_SIZE);

    if (msx_music_instance)
    {
        uint8_t reg[0x40];
        uint32_t save = spin_lock_blocking(msx_music_lock);
        memcpy(reg, msx_music_instance->reg, sizeof(reg));
        uint8_t rhythm = msx_music_instance->rhythm_mode;
        spin_unlock(msx_music_lock, save);

        printf("[fm.reg00-0f]");
        for (uint8_t i = 0; i < 16; i++)
            printf(" %02X", reg[i]);
        printf("\n");

        // One line for all nine channels: F-number, block, key and volume are
        // what tell us whether the FM is being driven sensibly.
        printf("[fm.ch] rhythm=%u", (unsigned)rhythm);
        for (uint8_t ch = 0; ch < 9u; ch++)
        {
            uint8_t hi = reg[0x20u + ch];
            uint8_t iv = reg[0x30u + ch];
            printf(" %u:f=%03X/%u%s i=%u v=%u", ch,
                   (unsigned)(((hi & 1u) << 8) | reg[0x10u + ch]),
                   (unsigned)((hi >> 1) & 7u), ((hi >> 4) & 1u) ? "*" : "",
                   (unsigned)((iv >> 4) & 15u), (unsigned)(iv & 15u));
        }
        printf("\r\n");
    }

    if (main_psg_ready)
    {
        printf("[fm.psg_rate] clock=%lu rate=%lu quality=%u mask=%08lX\n",
               (unsigned long)main_psg_instance.clk, (unsigned long)main_psg_instance.rate,
               (unsigned)main_psg_instance.quality, (unsigned long)main_psg_instance.mask);
        uint32_t psave = spin_lock_blocking(main_psg_lock);
        uint8_t preg[16];
        memcpy(preg, main_psg_instance.reg, sizeof(preg));
        bool audible = main_psg_has_audible_channels_unlocked();
        spin_unlock(main_psg_lock, psave);
        printf("[fm.psg00-0f]");
        for (uint8_t i = 0; i < 16; i++)
            printf(" %02X", preg[i]);
        printf("\n");
        printf("[fm.psg] mixer=%02X volA=%02X volB=%02X volC=%02X env=%02X/%02X%02X gate=%s\r\n",
               preg[7], preg[8], preg[9], preg[10], preg[13], preg[12], preg[11],
               audible ? "OPEN" : "closed");
    }
    fflush(stdout);
}
#endif

static void __no_inline_not_in_flash_func(core1_msx_music_audio)(void)
{
    msx_music_reset_filters();
    while (true)
    {
        while (true)
        {
            msx_music_service_io();
            struct audio_buffer *buffer = take_audio_buffer(msx_music_audio_pool, false);
            if (buffer)
            {
                uint32_t busy_t0 = timer_hw->timerawl;
                int16_t *samples = (int16_t *)buffer->buffer->bytes;
                for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
                {
                    ATRACE_TIME_IO(msx_music_service_io());
                    msx_music_write_stereo_sample(samples, i);
                }
                buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
                give_audio_buffer(msx_music_audio_pool, buffer);
                // Measured before the reporting call below, so the tracer's own
                // printf cost is excluded from the utilisation figure.
                atrace_note_fm_busy(timer_hw->timerawl - busy_t0);
                atrace_fm_buffer_done();
                // Reporting is far too slow for the sample loop, so it runs
                // here, between buffers, exactly like the SCC tracer does.
                audio_trace_service();
                break;
            }
            // No free buffer means core1 is running ahead of the DAC, which is
            // the healthy steady state - not something to count. Real underruns
            // are detected in atrace_fm_buffer_done() from the interval between
            // completed buffers.
            tight_loop_contents();
        }
    }
}

static void msx_music_audio_init(void)
{
    debug_trace("DBG music_audio_init started=%u", msx_music_audio_started ? 1u : 0u);
    if (msx_music_audio_started)
        return;

    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    static audio_format_t msx_music_audio_format = {
        .sample_freq = MSX_MUSIC_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        // pico_audio_i2s retunes the PIO from producer_pool->format->sample_freq
        // on the next take/give (see wrap_consumer_take), so writing the rate in
        // place is all that is needed - no disable/reconnect dance.
        //
        // Write the frequency into the existing struct rather than repointing
        // the pool at ours: the struct belongs to whoever handed the pool over
        // (mp3.c), and leaving the pool pointing into this file's statics would
        // mistune MP3 playback for the rest of the session. mp3.c rewrites this
        // field from the file header every time it starts a track, so borrowing
        // it here is self-correcting.
        debug_trace("DBG music_audio_init handoff pool, retuning i2s");
        ((audio_format_t *)handoff_pool->format)->sample_freq = MSX_MUSIC_SAMPLE_RATE;
        msx_music_audio_pool = handoff_pool;
        gpio_put(I2S_MUTE_PIN, 0);
        msx_music_audio_started = true;
        return;
    }

    static struct audio_buffer_format msx_music_producer_format = {
        .format = &msx_music_audio_format,
        .sample_stride = 4,
    };

    msx_music_audio_pool = audio_new_producer_pool(&msx_music_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        debug_trace("DBG music_audio_init no dma");
        msx_music_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config msx_music_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    msx_music_i2s_config.dma_channel = (uint)dma_channel;

    debug_trace("DBG music_audio_init setup dma=%d", dma_channel);
    audio_i2s_setup(&msx_music_audio_format, &msx_music_i2s_config);
    audio_i2s_connect(msx_music_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    msx_music_audio_started = true;
}

static void start_msx_music_audio(void)
{
    debug_trace("DBG start_music init");
    msx_music_init();
    debug_trace("DBG start_music ready=%u", msx_music_ready ? 1u : 0u);
}

static void start_msx_music_audio_output(void)
{
    debug_trace("DBG start_music_output init");
    // Standalone FM-PAC renders whole buffers, so there is no storage backend
    // to yield to: clear the shared-audio flag, which is set when a SYSTEM ROM
    // shares Core 1 with a backend and was never cleared, so a later game
    // launch in the same power cycle inherited the bounded drain budgets that
    // only the shared scheduler needs.
    msx_music_shared_audio = false;

    // Core 0 owns the MSX I/O write FIFO, exactly as the SYSTEM FM-PAC loader
    // does. The FIFO is only eight entries deep and a Z80 OUT burst fills it in
    // roughly 35 us, but Core 1 could only drain it once per rendered sample
    // (~20 us) and not at all while it was swapping audio buffers, so bursts of
    // FM register writes were silently lost - heard as missing or wrong
    // instruments and notes that never stop. Core 0's bus loop polls
    // continuously, which is why the same game is correct under a Nextor
    // SYSTEM ROM and wrong launched directly. Core 1 now only drains the
    // hand-off rings and renders.
    msx_music_core1_services_io = false;
    main_psg_core1_services_io = false;

    msx_music_audio_init();
    debug_trace("DBG start_music_output pool=%p", (void *)msx_music_audio_pool);
    if (msx_music_audio_pool) {
#if EXPLORER_USB_STDIO_DEBUG && !EXPLORER_AUDIO_TRACE
        debug_trace("DBG FM diagnostic: send lowercase f for one register/rate/FIFO snapshot");
#endif
        debug_trace("DBG start_music_output launch core1");
        multicore_launch_core1(core1_msx_music_audio);
    }
}

static inline void __not_in_flash_func(msx_music_audio_service_buffer)(void)
{
    static struct audio_buffer *buffer = NULL;
    static uint32_t rendered = 0;

    if (!msx_music_audio_started || !msx_music_audio_pool)
        return;

    msx_music_service_io();
    if (!buffer)
    {
        buffer = take_audio_buffer(msx_music_audio_pool, false);
        rendered = 0;
    }
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    uint32_t end = rendered + MSX_MUSIC_SHARED_SLICE_SAMPLES;
    if (end > SCC_AUDIO_BUFFER_SAMPLES)
        end = SCC_AUDIO_BUFFER_SAMPLES;
    for (; rendered < end; rendered++)
    {
        msx_music_write_stereo_sample(samples, rendered);
    }
    if (rendered == SCC_AUDIO_BUFFER_SAMPLES)
    {
        buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
        give_audio_buffer(msx_music_audio_pool, buffer);
        buffer = NULL;
    }
}

static void ym2151_init(ym2151_sfg_variant_t variant)
{
    if (!ym2151_lock)
        ym2151_lock = spin_lock_init(spin_lock_claim_unused(true));

    // The SFG cartridges feed the OPM/OPP the 3.579545 MHz MSX clock, but the
    // arcade boards most YM2151 music was written for run the chip at 4 MHz.
    // The whole chip (pitch, envelopes, LFO and timers) is derived from that
    // clock, so the 4 MHz profiles only need to raise the rate at which native
    // chip frames are generated from the fixed 44.1 kHz output stream.
    bool clock_4mhz = (ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG05_4MHZ ||
                       ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG01_4MHZ);

    uint32_t save = spin_lock_blocking(ym2151_lock);
    OPM_Reset(&ym2151_instance, variant == YM2151_SFG05 ? opm_flags_ym2164 : opm_flags_none);
    ym2151_clock_hz = clock_4mhz ? YM2151_CLOCK_4MHZ : YM2151_CLOCK;
    ym2151_clock_accum = 0;
    ym2151_last_output[0] = 0;
    ym2151_last_output[1] = 0;
    ym2151_status_latch = 0;
    ym2151_address_latch = 0;
    ym2151_write_queue_head = 0;
    ym2151_write_queue_tail = 0;
    ym2151_write_queue_overflow = false;
    ym2151_irq_vector = 0xFFu;
    ym2151_midi_irq_vector = 0xFFu;
    ym2151_midi_status = 0x03u;
    ym2151_ready = true;
    spin_unlock(ym2151_lock, save);
}

static inline void __not_in_flash_func(ym2151_clock_cycles_locked)(uint32_t cycles)
{
    for (uint32_t i = 0; i < cycles; ++i)
    {
        OPM_Clock(&ym2151_instance, ym2151_last_output, NULL, NULL, NULL);
    }
}

static inline void __not_in_flash_func(ym2151_clock_frame_locked)(void)
{
    ym2151_clock_cycles_locked(YM2151_CYCLES_PER_FRAME);
}

static inline void __not_in_flash_func(ym2151_queue_register_write_locked)(uint8_t reg, uint8_t data)
{
    uint16_t next_head = (uint16_t)((ym2151_write_queue_head + 1u) & YM2151_WRITE_QUEUE_MASK);
    if (next_head == ym2151_write_queue_tail)
    {
        ym2151_write_queue_tail = (uint16_t)((ym2151_write_queue_tail + 1u) & YM2151_WRITE_QUEUE_MASK);
        ym2151_write_queue_overflow = true;
    }

    ym2151_write_queue_reg[ym2151_write_queue_head] = reg;
    ym2151_write_queue_data[ym2151_write_queue_head] = data;
    ym2151_write_queue_head = next_head;
}

static inline void __not_in_flash_func(ym2151_service_writes_locked)(uint32_t budget)
{
    while (budget--)
    {
        uint8_t reg;
        uint8_t data;

        uint32_t save = spin_lock_blocking(ym2151_lock);
        if (ym2151_write_queue_tail == ym2151_write_queue_head)
        {
            spin_unlock(ym2151_lock, save);
            break;
        }

        reg = ym2151_write_queue_reg[ym2151_write_queue_tail];
        data = ym2151_write_queue_data[ym2151_write_queue_tail];
        ym2151_write_queue_tail = (uint16_t)((ym2151_write_queue_tail + 1u) & YM2151_WRITE_QUEUE_MASK);
        spin_unlock(ym2151_lock, save);

        OPM_Write(&ym2151_instance, 0u, reg);
        ym2151_clock_cycles_locked(YM2151_WRITE_APPLY_CYCLES);
        OPM_Write(&ym2151_instance, 1u, data);
        ym2151_clock_cycles_locked(YM2151_WRITE_APPLY_CYCLES);
        ym2151_status_latch = (uint8_t)(OPM_Read(&ym2151_instance, 1u) & 0x7Fu);
    }
}

static inline uint8_t __not_in_flash_func(ym2151_read_status)(void)
{
    if (!ym2151_ready)
        return 0xFFu;

    ym2151_write_queue_overflow = false;
    return ym2151_status_latch;
}

static inline void __not_in_flash_func(ym2151_select_register)(uint8_t reg)
{
    ym2151_address_latch = reg;
}

static inline void __not_in_flash_func(ym2151_write_register_data)(uint8_t data)
{
    if (!ym2151_ready)
        return;

    uint32_t save = spin_lock_blocking(ym2151_lock);
    ym2151_queue_register_write_locked(ym2151_address_latch, data);
    spin_unlock(ym2151_lock, save);
}

static inline void __not_in_flash_func(ym2151_calc_stereo_sample)(int16_t *samples, int index)
{
    int32_t opm_out[2] = {0, 0};

    if (ym2151_ready)
    {
        ym2151_service_writes_locked(YM2151_WRITE_SERVICE_BUDGET);
        ym2151_clock_accum += ym2151_clock_hz;
        while (ym2151_clock_accum >= (YM2151_SAMPLE_RATE * YM2151_FRAME_DIVIDER))
        {
            ym2151_clock_frame_locked();
            ym2151_clock_accum -= (YM2151_SAMPLE_RATE * YM2151_FRAME_DIVIDER);
        }
        ym2151_status_latch = (uint8_t)(OPM_Read(&ym2151_instance, 1u) & 0x7Fu);
        opm_out[0] = scale_sample_percent_i32(ym2151_last_output[0], YM2151_BASE_VOLUME_PERCENT);
        opm_out[1] = scale_sample_percent_i32(ym2151_last_output[1], YM2151_BASE_VOLUME_PERCENT);
    }

    // The mirrored PSG is summed unconditionally here too, matching the
    // MSX-MUSIC path; the old audible test gated a signal that is already 0
    // when silent.
    bool psg_audible = false;
    int16_t psg = main_psg_calc_sample_reporting(YM2151_PSG_VOLUME_SHIFT, &psg_audible);
    samples[index * 2] = apply_audio_volume(opm_out[0] + psg);
    samples[index * 2 + 1] = apply_audio_volume(opm_out[1] + psg);
}

static inline void __not_in_flash_func(ym2151_audio_service_buffer)(bool service_psg_io)
{
    if (!ym2151_audio_started || !ym2151_audio_pool)
        return;

    if (service_psg_io)
        main_psg_service_io();

    struct audio_buffer *buffer = take_audio_buffer(ym2151_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        if (service_psg_io)
            main_psg_service_io();
        ym2151_calc_stereo_sample(samples, i);
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(ym2151_audio_pool, buffer);
}

static void __no_inline_not_in_flash_func(core1_ym2151_audio)(void)
{
    while (true)
    {
        ym2151_audio_service_buffer(true);
        tight_loop_contents();
    }
}

static void ym2151_audio_init(void)
{
    if (ym2151_audio_started)
        return;

    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        ym2151_audio_pool = handoff_pool;
        ym2151_audio_started = true;
        return;
    }

    static audio_format_t ym2151_audio_format = {
        .sample_freq = YM2151_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    static struct audio_buffer_format ym2151_producer_format = {
        .format = &ym2151_audio_format,
        .sample_stride = 4,
    };

    ym2151_audio_pool = audio_new_producer_pool(&ym2151_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        ym2151_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config ym2151_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    ym2151_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&ym2151_audio_format, &ym2151_i2s_config);
    audio_i2s_connect(ym2151_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    ym2151_audio_started = true;
}

static void start_ym2151_audio_output(void)
{
    ym2151_audio_init();
    if (ym2151_audio_pool)
        multicore_launch_core1(core1_ym2151_audio);
}

// -----------------------------------------------------------------------
// Makoto YM2608 (OPNA) audio profile.
//
// The cartridge answers the Makoto ports that VGMPlay MSX drives:
//   0x14/0x15 FM1 address/data (registers 0x00-0xFF, SSG included),
//   0x16/0x17 FM2 address/data (registers 0x100-0x1FF, ADPCM-B included),
//   reading 0x16 returns the extended status (bit 7 busy, never set).
// The chip (ymfm, 8 MHz) is touched only by Core 1. Where Core 0 owns the MSX
// I/O FIFOs (game ROMs and the mapper-style loops) it queues the writes and
// reads the status latch Core 1 keeps; where Core 1 owns them (plain Nextor
// loops) it applies them directly. A status read that follows a write which
// changes the ADPCM-B or timer flags waits for the queue to drain, so VGMPlay's
// detection (start ADPCM, read status) sees the result.
// The ADPCM-B sample RAM is the top 256 KB of the PSRAM when it is free; the
// chip state and the queue live in the borrowed OPLL table arena. The internal
// rhythm ROM of a real OPNA is not available, so ADPCM-A is silent.
// -----------------------------------------------------------------------
#define MAKOTO_PORT_FM1_ADDR  0x14u
#define MAKOTO_PORT_FM2_DATA  0x17u
#define MAKOTO_ADPCM_RAM_SIZE (256u * 1024u)
#define MAKOTO_ARENA_SIZE     (128u * 1024u)
// The FM chip profiles keep their chip state and queue in the first 32 KB of the
// borrowed OPLL table arena; the rest is free for an ASCII16-X bank cache.
#define FM_ARENA_CHIP_LIMIT   (32u * 1024u)
#define MAKOTO_QUEUE_SIZE     2048u
#define MAKOTO_QUEUE_MASK     (MAKOTO_QUEUE_SIZE - 1u)
#define MAKOTO_QUEUE_FULL_SPINS 4096u
#define MAKOTO_SYNC_TIMEOUT_US 2000u
#define MAKOTO_APPLY_PER_SAMPLE 32u

typedef struct {
    volatile uint32_t head;          // written by Core 0
    volatile uint32_t tail;          // written by Core 1
    volatile uint32_t status;        // extended status latch, written by Core 1
    uint16_t queue[MAKOTO_QUEUE_SIZE]; // (port offset << 8) | data
} makoto_shared_t;

static makoto_shared_t *makoto_sh;
static bool makoto_ready;
static bool makoto_core1_services_io;
static bool makoto_sync_pending;
static uint8_t makoto_addr_fm1;
static uint8_t makoto_addr_fm2;

static void makoto_init(bool core1_services_io)
{
    makoto_ready = false;

    uint8_t *ram = NULL;
    if (psram_bring_up_once())
    {
        const uint32_t ram_offset = PSRAM_TOTAL_SIZE - MAKOTO_ADPCM_RAM_SIZE;
        if (psram_mgr.next_free <= ram_offset)
            ram = (uint8_t *)(PSRAM_BASE_ADDR + ram_offset);
    }

    uint8_t *arena = OPLL_borrow_table_memory(MAKOTO_ARENA_SIZE);
    if (!arena)
        return;
    uintptr_t chip_at = ((uintptr_t)arena + 15u) & ~(uintptr_t)15u;
    uintptr_t shared_at = (chip_at + OPNA_StateSize() + 15u) & ~(uintptr_t)15u;
    if (shared_at + sizeof(makoto_shared_t) > (uintptr_t)arena + FM_ARENA_CHIP_LIMIT)
        return;
    if (!OPNA_Attach((void *)chip_at, OPNA_StateSize()))
        return;
    makoto_sh = (makoto_shared_t *)shared_at;
    memset(makoto_sh, 0, sizeof(*makoto_sh));

    OPNA_Reset(ram, ram ? MAKOTO_ADPCM_RAM_SIZE : 0u);
    makoto_core1_services_io = core1_services_io;
    makoto_sync_pending = false;
    makoto_addr_fm1 = 0;
    makoto_addr_fm2 = 0;
    msx_pio_io_bus_init();
    makoto_ready = true;
}

// Core 1 only.
static void makoto_apply(uint8_t offset, uint8_t data)
{
    OPNA_Write(offset, data);
    makoto_sh->status = OPNA_Read(2u);
}

static void makoto_core1_apply_writes(uint32_t budget)
{
    uint32_t tail = makoto_sh->tail;
    if (tail == makoto_sh->head)
        return;
    while (budget-- != 0u && tail != makoto_sh->head)
    {
        uint16_t entry = makoto_sh->queue[tail];
        OPNA_Write(entry >> 8, (uint8_t)entry);
        tail = (tail + 1u) & MAKOTO_QUEUE_MASK;
    }
    makoto_sh->status = OPNA_Read(2u);
    __dmb();
    makoto_sh->tail = tail;
}

static void makoto_queue_write(uint8_t offset, uint8_t data)
{
    uint32_t head = makoto_sh->head;
    uint32_t next = (head + 1u) & MAKOTO_QUEUE_MASK;
    uint32_t spins = 0;
    while (next == makoto_sh->tail)
    {
        if (++spins > MAKOTO_QUEUE_FULL_SPINS)
            return; // Core 1 is stalled: drop the write rather than the bus
    }
    makoto_sh->queue[head] = (uint16_t)(((uint16_t)offset << 8) | data);
    __dmb();
    makoto_sh->head = next;
}

static bool makoto_handle_io_write(uint8_t port, uint8_t data)
{
    if (!makoto_ready || port < MAKOTO_PORT_FM1_ADDR || port > MAKOTO_PORT_FM2_DATA)
        return false;

    uint8_t offset = (uint8_t)(port - MAKOTO_PORT_FM1_ADDR);
    if (makoto_core1_services_io)
    {
        makoto_apply(offset, data);
        return true;
    }

    switch (offset)
    {
    case 0u: makoto_addr_fm1 = data; break;
    case 2u: makoto_addr_fm2 = data; break;
    case 1u:
        if (makoto_addr_fm1 == 0x27u) // timer control
            makoto_sync_pending = true;
        break;
    default:
        // ADPCM-B control, misc control and flag control change the status.
        if (makoto_addr_fm2 <= 0x01u || makoto_addr_fm2 == 0x10u)
            makoto_sync_pending = true;
        break;
    }
    makoto_queue_write(offset, data);
    return true;
}

static bool makoto_handle_io_read(uint8_t port, uint8_t *data)
{
    // Only the extended status is answered: the plain status port conflicts
    // with other expansions, as VGMPlay's own driver notes.
    if (!makoto_ready || port != (MAKOTO_PORT_FM1_ADDR + 2u))
        return false;

    if (makoto_sync_pending)
    {
        uint32_t start = time_us_32();
        while (makoto_sh->tail != makoto_sh->head)
        {
            if ((uint32_t)(time_us_32() - start) > MAKOTO_SYNC_TIMEOUT_US)
                break;
        }
        if (makoto_sh->tail == makoto_sh->head)
            makoto_sync_pending = false;
    }
    *data = (uint8_t)makoto_sh->status;
    return true;
}

// Core 1 owns the I/O FIFOs (plain Nextor loops).
static void makoto_service_io(void)
{
    uint16_t io_addr;
    uint8_t io_data;
    while (pio_try_get_io_write(&io_addr, &io_data))
        makoto_handle_io_write((uint8_t)io_addr, io_data);

    while (pio_try_get_io_read(&io_addr))
    {
        uint8_t data = 0xFFu;
        bool respond = makoto_handle_io_read((uint8_t)io_addr, &data);
        io_read_respond(respond, data);
    }
}

static void makoto_audio_service_buffer(void)
{
    if (!makoto_ready)
        return;

    // Answer I/O first, even when the audio pool is missing: /WAIT is held
    // on every read until it is.
    if (makoto_core1_services_io)
        makoto_service_io();

    if (!ym2151_audio_started || !ym2151_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(ym2151_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        if (makoto_core1_services_io)
            makoto_service_io();
        else
            makoto_core1_apply_writes(MAKOTO_APPLY_PER_SAMPLE);

        int32_t out[2];
        OPNA_Clock(out);
        makoto_sh->status = OPNA_Read(2u);
        samples[i * 2] = apply_audio_volume(out[0]);
        samples[i * 2 + 1] = apply_audio_volume(out[1]);
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(ym2151_audio_pool, buffer);
}

static inline uint8_t __not_in_flash_func(mapper_page_from_reg)(uint8_t reg)
{
    return (uint8_t)(reg % MAPPER_PAGES);
}

static inline void __not_in_flash_func(pio_drain_writes)(void (*handler)(uint16_t addr, uint8_t data, void *ctx), void *ctx)
{
    uint16_t addr;
    uint8_t data;
    wavegame_service_io();
    while (pio_try_get_write(&addr, &data))
    {
        handler(addr, data, ctx);
    }
    wavegame_service_io();
}

// Drain the write captor FIFO without touching the WaveGame I/O path.
// Used by the mappers that can never run a WaveGame (ASCII16-X, Neo-8,
// Neo-16, Konami SCC with SCC audio) so their bus loop stays as short as
// possible.
static inline void __not_in_flash_func(pio_drain_writes_only)(void (*handler)(uint16_t addr, uint8_t data, void *ctx), void *ctx)
{
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_write(&addr, &data))
    {
        handler(addr, data, ctx);
    }
}

// Wait for the next memory read address, draining the write captor FIFO
// while idle.  Mandatory for every banked mapper: game code running from
// MSX RAM can issue long bursts of bank-switch writes without a single
// cartridge read in between, and the write captor RX FIFO is only 8
// entries deep.  Once it fills, the PIO stalls on "push block" and every
// further bank switch is silently lost, leaving the mapper registers on a
// stale segment.  Blocking on the read FIFO alone therefore drops writes.
//
// The idle loop reads FSTAT exactly once per iteration and tests both FIFO
// flags from that single sample, and does nothing else.  A PIO register
// access dominates the loop cost, so any extra work here (a second FIFO
// poll, or a WaveGame I/O service call) directly stretches /WAIT on every
// cartridge read and slows down VDP transfer loops.  WaveGame I/O is left
// to the pio_drain_writes() call that the WaveGame-capable mapper loops
// perform after taking the read address, which keeps it at its original
// rate.
static inline uint16_t __not_in_flash_func(pio_get_read_draining_writes)(
    void (*handler)(uint16_t addr, uint8_t data, void *ctx), void *ctx)
{
    PIO pio = msx_bus.pio;
    const uint32_t read_empty  = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_read);
    const uint32_t write_empty = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_write);

    while (true)
    {
        uint32_t fstat = pio->fstat;

        if (!(fstat & read_empty))
            return (uint16_t)pio_sm_get(pio, msx_bus.sm_read);

        if (!(fstat & write_empty))
            pio_drain_writes_only(handler, ctx);
    }
}

// Variant of pio_get_read_draining_writes() for a WaveGame ROM: the idle loop
// also services the WaveGame I/O traffic, so a port 0x92 read from code that
// is not executing from the cartridge is still answered in time.
static inline uint16_t __not_in_flash_func(pio_get_read_serving_wavegame)(
    void (*handler)(uint16_t addr, uint8_t data, void *ctx), void *ctx)
{
    PIO pio = msx_bus.pio;
    const uint32_t read_empty  = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_read);
    const uint32_t write_empty = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_write);

    while (true)
    {
        uint32_t fstat = pio->fstat;

        if (!(fstat & read_empty))
            return (uint16_t)pio_sm_get(pio, msx_bus.sm_read);

        if (!(fstat & write_empty))
            pio_drain_writes_only(handler, ctx);

        wavegame_service_io_run();
    }
}

static void __not_in_flash_func(mapper_fill_ff)(void)
{
    uint32_t *words = (uint32_t *)mapper_region.ptr;
    for (uint32_t index = 0; index < (mapper_region.size / sizeof(uint32_t)); ++index)
    {
        words[index] = 0xFFFFFFFFu;
    }
}

static inline void __not_in_flash_func(mapper_write_byte)(uint32_t offset, uint8_t data)
{
    mapper_region.ptr[offset] = data;
}

static inline uint8_t __not_in_flash_func(mapper_read_byte)(uint32_t offset)
{
    return mapper_region.ptr[offset];
}

static void __not_in_flash_func(megaram_fill_ff)(void)
{
    uint32_t *words = (uint32_t *)megaram_region.ptr;
    for (uint32_t index = 0; index < (megaram_region.size / sizeof(uint32_t)); ++index)
    {
        words[index] = 0xFFFFFFFFu;
    }
}

static inline uint8_t __not_in_flash_func(megaram_page_from_addr)(uint16_t addr)
{
    return (uint8_t)((addr >> 13) & 0x03u);
}

static inline void __not_in_flash_func(megaram_bank_switch_write)(uint16_t addr, uint8_t data, uint8_t bank_reg[4])
{
    bank_reg[megaram_page_from_addr(addr)] = data & 0x7Fu;
}

static inline void __not_in_flash_func(megaram_write_byte)(uint16_t addr, uint8_t data, const uint8_t bank_reg[4])
{
    uint8_t page = megaram_page_from_addr(addr);
    uint32_t offset = ((uint32_t)(bank_reg[page] & 0x7Fu) << 13) | (addr & 0x1FFFu);
    megaram_region.ptr[offset] = data;
}

static inline uint8_t __not_in_flash_func(megaram_read_byte)(uint16_t addr, const uint8_t bank_reg[4])
{
    uint8_t page = megaram_page_from_addr(addr);
    uint32_t offset = ((uint32_t)(bank_reg[page] & 0x7Fu) << 13) | (addr & 0x1FFFu);
    return megaram_region.ptr[offset];
}

// MegaRAM slot access with the optional MegaRAM SCC. In write mode (after an
// IN from 8Eh) the slot is plain RAM: no bank switching and no SCC overlay.
static inline void __not_in_flash_func(megaram_handle_write)(uint16_t addr, uint8_t data, uint8_t bank_reg[4],
                                                            bool write_enabled, bool scc_audio)
{
    if (write_enabled)
        megaram_write_byte(addr, data, bank_reg);
    else if (!scc_audio || !megaram_scc_write(addr, data))
        megaram_bank_switch_write(addr, data, bank_reg);
}

static inline uint8_t __not_in_flash_func(megaram_handle_read)(uint16_t addr, const uint8_t bank_reg[4],
                                                              bool write_enabled, bool scc_audio)
{
    uint8_t data;
    if (scc_audio && !write_enabled && megaram_scc_read(addr, &data))
        return data;
    return megaram_read_byte(addr, bank_reg);
}

// Standalone MegaRAM: every captured write targets the MegaRAM slot.
static void __no_inline_not_in_flash_func(megaram_drain_writes)(uint8_t bank_reg[4], bool write_enabled, bool scc_audio)
{
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_write(&addr, &data))
    {
        if (addr >= 0x4000u && addr <= 0xBFFFu)
            megaram_handle_write(addr, data, bank_reg, write_enabled, scc_audio);
    }
}

typedef struct {
    sunrise_ide_t *ide;
} sunrise_ctx_t;

static inline void __not_in_flash_func(handle_sunrise_write)(uint16_t addr, uint8_t data, void *ctx)
{
    sunrise_ctx_t *sctx = (sunrise_ctx_t *)ctx;
    if (addr >= 0x4000u && addr <= 0x7FFFu)
    {
        sunrise_ide_handle_write(sctx->ide, addr, data);
    }
}

static inline bool __not_in_flash_func(fmpac_sram_enabled)(const fmpac_state_t *fmpac)
{
    return fmpac->sram_key_5ffe == 0x4Du && fmpac->sram_key_5fff == 0x69u;
}

static inline void __not_in_flash_func(fmpac_handle_write)(fmpac_state_t *fmpac, uint16_t addr, uint8_t data)
{
#if EXPLORER_USB_STDIO_DEBUG
    if (addr == 0x7FF4u || addr == 0x7FF5u)
        fmpac_memory_fm_writes++;
#endif
    if (addr == 0x7FF4u)
    {
        atrace_note_opll_write(addr, false, data);
        msx_music_write_io(MSX_MUSIC_PORT_REG, data);
    }
    else if (addr == 0x7FF5u)
    {
        atrace_note_opll_write(addr, true, data);
        msx_music_write_io(MSX_MUSIC_PORT_DATA, data);
    }
    else if (addr == 0x7FF6u)
    {
        atrace_note_fmpac_ctl(addr, data);
        fmpac->control = data;
    }
    else if (addr == 0x7FF7u)
    {
        atrace_note_fmpac_ctl(addr, data);
        fmpac->page = data & 0x03u;
    }
    else if (addr == 0x5FFEu)
    {
        atrace_note_fmpac_ctl(addr, data);
        fmpac->sram_key_5ffe = data;
    }
    else if (addr == 0x5FFFu)
    {
        atrace_note_fmpac_ctl(addr, data);
        fmpac->sram_key_5fff = data;
    }
    else if (fmpac_sram_enabled(fmpac) && addr >= 0x4000u && addr <= 0x5FFFu)
    {
        fmpac->sram[addr - 0x4000u] = data;
    }
}

static inline uint8_t __not_in_flash_func(fmpac_handle_read)(const fmpac_state_t *fmpac, const uint8_t *bios_base, uint16_t addr)
{
#if EXPLORER_USB_STDIO_DEBUG
    if (addr >= 0x4018u && addr <= 0x401Fu)
        fmpac_signature_reads++;
#endif
    if (addr == 0x7FF6u)
        return fmpac->control;
    if (addr == 0x7FF7u)
        return fmpac->page;
    if (fmpac_sram_enabled(fmpac) && addr >= 0x4000u && addr <= 0x5FFFu)
        return fmpac->sram[addr - 0x4000u];

    if (addr >= 0x4000u && addr <= 0x7FFFu)
    {
        uint32_t rel = ((uint32_t)(fmpac->page & 0x03u) << 14) | (addr & 0x3FFFu);
        if (rel < FMPAC_BIOS_SIZE)
            return bios_base[rel];
    }
    return 0xFFu;
}

static inline void __not_in_flash_func(handle_menu_write)(uint16_t addr, uint8_t data, void *ctx)
{
    menu_select_ctx_t *menu_ctx = (menu_select_ctx_t *)ctx;
    
    // Original explorer menu handling logic needs to be adapted here
    // However, the original menu loop was complex handling many registers.
    // The handle_menu_write in multirom only checks MONITOR_ADDR.
    // Explorer needs to handle CTRL registers and MP3 registers too.

    // For now, I'll only put the basic MONITOR_ADDR check here 
    // AND I will have to implement a more complex handler or just use the main loop 
    // inside loadrom_msx_menu which will be refactored anyway.
    
    if (addr == MONITOR_ADDR)
    {
        if (data == ROM_SELECT_MENU) {
            menu_ctx->rom_selected = false;
            return;
        }
        menu_ctx->rom_index = data;
        menu_ctx->rom_selected = true;
    }
}

static inline void __not_in_flash_func(handle_konamiscc_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint8_t *regs = ((bank8_ctx_t *)ctx)->bank_regs;
    if      (addr >= 0x5000u && addr <= 0x57FFu) regs[0] = data;
    else if (addr >= 0x7000u && addr <= 0x77FFu) regs[1] = data;
    else if (addr >= 0x9000u && addr <= 0x97FFu) regs[2] = data;
    else if (addr >= 0xB000u && addr <= 0xB7FFu) regs[3] = data;
}

static inline void __not_in_flash_func(handle_konami_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint8_t *regs = ((bank8_ctx_t *)ctx)->bank_regs;
    if      (addr >= 0x6000u && addr <= 0x67FFu) regs[1] = data;
    else if (addr >= 0x8000u && addr <= 0x87FFu) regs[2] = data;
    else if (addr >= 0xA000u && addr <= 0xA7FFu) regs[3] = data;
}

static inline void __not_in_flash_func(handle_ascii8_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint8_t *regs = ((bank8_ctx_t *)ctx)->bank_regs;
    if      (addr >= 0x6000u && addr <= 0x67FFu) regs[0] = data;
    else if (addr >= 0x6800u && addr <= 0x6FFFu) regs[1] = data;
    else if (addr >= 0x7000u && addr <= 0x77FFu) regs[2] = data;
    else if (addr >= 0x7800u && addr <= 0x7FFFu) regs[3] = data;
}

static inline void __not_in_flash_func(handle_ascii16_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint8_t *regs = ((bank8_ctx_t *)ctx)->bank_regs;
    if      (addr >= 0x6000u && addr <= 0x67FFu) regs[0] = data;
    else if (addr >= 0x7000u && addr <= 0x77FFu) regs[1] = data;
}

static inline void __not_in_flash_func(handle_neo8_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint16_t *regs = ((bank16_ctx_t *)ctx)->bank_regs;
    uint16_t base_addr = addr & 0xF800u;
    uint8_t bank_index = 6;

    switch (base_addr)
    {
        case 0x5000: case 0x1000: case 0x9000: case 0xD000: bank_index = 0; break;
        case 0x5800: case 0x1800: case 0x9800: case 0xD800: bank_index = 1; break;
        case 0x6000: case 0x2000: case 0xA000: case 0xE000: bank_index = 2; break;
        case 0x6800: case 0x2800: case 0xA800: case 0xE800: bank_index = 3; break;
        case 0x7000: case 0x3000: case 0xB000: case 0xF000: bank_index = 4; break;
        case 0x7800: case 0x3800: case 0xB800: case 0xF800: bank_index = 5; break;
    }

    if (bank_index < 6u)
    {
        if (addr & 0x01u)
            regs[bank_index] = (regs[bank_index] & 0x00FFu) | ((uint16_t)data << 8);
        else
            regs[bank_index] = (regs[bank_index] & 0xFF00u) | data;
        regs[bank_index] &= 0x0FFFu;
    }
}

static inline void __not_in_flash_func(handle_neo16_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint16_t *regs = ((bank16_ctx_t *)ctx)->bank_regs;
    uint16_t base_addr = addr & 0xF800u;
    uint8_t bank_index = 3;

    switch (base_addr)
    {
        case 0x5000: case 0x1000: case 0x9000: case 0xD000: bank_index = 0; break;
        case 0x6000: case 0x2000: case 0xA000: case 0xE000: bank_index = 1; break;
        case 0x7000: case 0x3000: case 0xB000: case 0xF000: bank_index = 2; break;
    }

    if (bank_index < 3u)
    {
        if (addr & 0x01u)
            regs[bank_index] = (regs[bank_index] & 0x00FFu) | ((uint16_t)data << 8);
        else
            regs[bank_index] = (regs[bank_index] & 0xFF00u) | data;
        regs[bank_index] &= 0x0FFFu;
    }
}

static void __no_inline_not_in_flash_func(banked8_loop)(
    const uint8_t *rom_base,
    uint32_t available_length,
    uint8_t *bank_regs,
    void (*write_handler)(uint16_t, uint8_t, void *))
{
    bank8_ctx_t ctx = { .bank_regs = bank_regs };

    // openMSX-style block handling for non power-of-two ROMs (RomBlocks):
    // the image is treated as nrBlocks 8 KB blocks. A selected block that is
    // out of range wraps through blockMask (nrBlocks - 1) instead of reading
    // 0xFF, which lets odd-sized ASCII8 images (e.g. 264 KB / 33 blocks) run.
    uint32_t nrBlocks  = (available_length != 0u) ? ((available_length + 0x1FFFu) >> 13) : 0u;
    uint32_t blockMask = (nrBlocks != 0u) ? (nrBlocks - 1u) : 0u;

    while (true)
    {
        uint16_t addr = wavegame_active
            ? pio_get_read_serving_wavegame(write_handler, &ctx)
            : pio_get_read_draining_writes(write_handler, &ctx);

        pio_drain_writes(write_handler, &ctx);

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint32_t block = bank_regs[(addr - 0x4000u) >> 13];
            if (nrBlocks != 0u && block >= nrBlocks)
                block &= blockMask;
            uint32_t rel = (block << 13) | (addr & 0x1FFFu);
            if (available_length == 0u || rel < available_length)
                data = read_rom_byte(rom_base, rel);
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

typedef struct {
    bool rom_selected;
    uint16_t rom_index;
} explorer_menu_ctx_t;

static void fh_copy_query_from_buffer(char *out, size_t out_size);
static bool fh_fetch_catalog(const char *query);
static void fh_set_catalog_message(const char *message);
static void fh_set_empty_catalog_message(void);
static void fh_build_page_buffer(void);
static bool fh_download_selected(void);
static void fh_update_wifi_status_text(void);
static void nexus_tracker_checkin_once(void);

static void __not_in_flash_func(handle_menu_fh_command)(uint8_t data, explorer_menu_ctx_t *menu_ctx)
{
    fh_menu_window_active = true;
    fh_service_menu_window = true;
    fh_status = FH_STATUS_BUSY;

    if (data == CMD_FH_LIST_PAGE || data == CMD_FH_SEARCH)
    {
        printf("[nexus] menu File Hunter command 0x%02X received, catalog_loaded=%u\n", data, fh_catalog_loaded ? 1u : 0u);
        fflush(stdout);
        if (data == CMD_FH_SEARCH || !fh_catalog_loaded)
        {
            fh_copy_query_from_buffer(fh_active_query, sizeof(fh_active_query));
            printf("[nexus] menu fetching File Hunter catalog, query='%s'\n", fh_active_query);
            fflush(stdout);
            if (!fh_fetch_catalog(fh_active_query))
            {
                printf("[nexus] menu File Hunter catalog fetch failed\n");
                fflush(stdout);
                fh_set_catalog_message("Offline or File Hunter unavailable");
            }
            else if (fh_catalog_count == 0u)
            {
                printf("[nexus] menu File Hunter catalog fetched, count=0\n");
                fflush(stdout);
                nexus_tracker_checkin_once();
                fh_set_empty_catalog_message();
            }
            else
            {
                printf("[nexus] menu File Hunter catalog fetched, count=%u\n", fh_catalog_count);
                fflush(stdout);
                nexus_tracker_checkin_once();
            }
        }
        else
        {
            printf("[nexus] menu using cached File Hunter catalog, count=%u\n", fh_catalog_count);
            fflush(stdout);
            nexus_tracker_checkin_once();
        }
        fh_build_page_buffer();
        fh_result = fh_catalog_count ? 1u : 0u;
    }
    else if (data == CMD_FH_DOWNLOAD)
    {
        fh_selected_index = (uint16_t)((uint8_t)fh_query[0]) |
                            (uint16_t)(((uint8_t)fh_query[1]) << 8);
        fh_progress_percent = 0;
        fh_result = 0;
        if (!fh_download_selected())
            fh_result = 0u;
    }
    else if (data == CMD_FH_WIFI_STATUS)
    {
        fh_update_wifi_status_text();
        fh_result = 1u;
    }
    else if (data == CMD_FH_DOWNLOAD_DIR)
    {
        fh_update_download_dir_text();
        fh_result = 1u;
    }
    else if (data == CMD_FH_WIFI_CONFIG)
    {
        wifi_f2_state = WIFI_F2_FORCE_SETUP;
        fh_result = 1u;
        if (menu_ctx)
        {
            menu_ctx->rom_index = ROM_SELECT_WIFI_CONFIG;
            menu_ctx->rom_selected = true;
        }
    }

    fh_status = FH_STATUS_READY;
    fh_service_menu_window = false;
}

// F5 help: the pages live in help_text.h. The window starts with the number of
// pages (CTRL_ACK cannot carry it: File Hunter maps another value there),
// followed by the lines. The page replaces the window the menu reads its list
// from, so the menu sends CMD_HELP_END once it has drawn the page (or the user
// left the help) and the window is rebuilt from the list state.
static void __noinline process_help_page_request(void) {
    uint8_t page = (uint8_t)filter_query[0];
    const help_page_t *pages = filter_query[1] ? help_pages_80 : help_pages_40;

    if (page >= HELP_PAGE_COUNT) {
        page = HELP_PAGE_COUNT - 1u;
    }
    memset(page_buffer, 0, DATA_BUFFER_SIZE);
    page_buffer[0] = HELP_PAGE_COUNT;
    memcpy(page_buffer + 1, pages[page].text, pages[page].size);
    if (page == HELP_PAGE_ABOUT) {
        char *end = (char *)page_buffer + 1 + pages[page].size;
        // snprintf leaves its NUL in place; the zeroed buffer ends the page.
        end += snprintf(end, 80, "\1This cartridge") + 1;
        end += snprintf(end, 80, "Firmware   %s", EXPLORER_VERSION) + 1;
        (void)snprintf(end, 80, "Chip ID    %s", pico_chip_id);
    }
}

static void __noinline process_help_end_request(void) {
    if (fh_menu_window_active) {
        fh_build_page_buffer();
    } else {
        build_page_buffer(current_page);
    }
}

static inline void __not_in_flash_func(handle_menu_write_explorer)(uint16_t addr, uint8_t data, void *ctx)
{
    explorer_menu_ctx_t *menu_ctx = (explorer_menu_ctx_t *)ctx;

    if (addr >= CTRL_QUERY_BASE && addr < (CTRL_QUERY_BASE + CTRL_QUERY_SIZE))
    {
        uint16_t query_offset = addr - CTRL_QUERY_BASE;
        filter_query[query_offset] = (char)data;
        if (query_offset < FH_QUERY_SIZE)
            fh_query[query_offset] = data;
        return;
    }

    // New name for CMD_RENAME_ENTRY, written to the start of the data window.
    if (addr >= DATA_BASE_ADDR && addr < (DATA_BASE_ADDR + sizeof(rename_buf)))
    {
        rename_buf[addr - DATA_BASE_ADDR] = (char)data;
        return;
    }

    if (addr == CTRL_CMD)
    {
        ctrl_cmd_state = data;
        if (data == CMD_APPLY_FILTER)
        {
            filter_query[CTRL_QUERY_SIZE - 1] = '\0';
            apply_filter();
            current_page = 0;
            build_page_buffer(current_page);
        }
        else if (data == CMD_FIND_FIRST)
        {
            filter_query[CTRL_QUERY_SIZE - 1] = '\0';
            find_first_match();
        }
        else if (data == CMD_ENTER_DIR)
        {
            process_enter_dir_request();
            // Keep ctrl_cmd_state as CMD_ENTER_DIR to signal busy/done?
            // Original code: ctrl_cmd_state = CMD_ENTER_DIR;
            // Then it checked if (cmd != CMD_ENTER_DIR...) ctrl_cmd_state = 0;
            // Here data is CMD_ENTER_DIR.
        }
        else if (data == CMD_DETECT_MAPPER)
        {
             uint16_t index = (uint16_t)((uint8_t)filter_query[0]) |
                                         (uint16_t)(((uint8_t)filter_query[1]) << 8);
             detect_mapper_index = index;
             detect_mapper_pending = true;
             ctrl_mapper_value = 0;
        }
        else if (data == CMD_SET_MAPPER)
        {
             uint16_t index = (uint16_t)((uint8_t)filter_query[0]) |
                                         (uint16_t)(((uint8_t)filter_query[1]) << 8);
             uint8_t mapper = (uint8_t)filter_query[2];
             
             ctrl_ack_value = 0;
             if (index < total_record_count && mapper != 0 && !is_system_mapper(mapper) && mapper <= MAPPER_DESCRIPTION_COUNT) {
                 uint16_t record_index = filtered_indices[index];
                 if (record_index < full_record_count) {
                    ROMRecord *rec = &records[record_index];
                    uint8_t flags = rec->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG | MP3_FLAG);
                    if ((flags & (FOLDER_FLAG | MP3_FLAG)) == 0 && !is_dsk_record(rec)) {
                        rec->Mapper = (uint8_t)(flags | mapper);
                        ctrl_ack_value = 1;
                    }
                 }
             }
        }
        else if (data == CMD_SET_SOURCE)
        {
            uint8_t mode = (uint8_t)filter_query[0];
            if (mode > SOURCE_MODE_SD) {
                mode = SOURCE_MODE_ALL;
            }
            cancel_refresh_work();
            fh_menu_window_active = false;
            browse_source_mode = mode;
            if (mode != SOURCE_MODE_SD) {
                move_src_valid = false;
            }
            sd_current_path[0] = '/';
            sd_current_path[1] = '\0';
            if (last_selection_restore_pending && mode == last_selection_source) {
                strcpy(sd_current_path, last_selection_dir);
            }
            memset(filter_query, 0, sizeof(filter_query));
            refresh_requested = true;
        }
        else if (data == CMD_LOAD_OPTIONS)
        {
            process_load_options_request();
        }
        else if (data == CMD_SAVE_OPTIONS)
        {
            process_save_options_request();
        }
        else if (data == CMD_PREPARE_QUICK_RUN)
        {
            process_prepare_quick_run_request();
        }
        else if (data == CMD_CYCLE_SD_PARTITION)
        {
            process_cycle_sd_partition_request();
        }
        else if (data == CMD_DELETE_SD_FILE)
        {
            process_delete_sd_file_request();
        }
        else if (data == CMD_COPY_TO_FLASH)
        {
            process_copy_to_flash_request(false);
        }
        else if (data == CMD_PREPARE_FLASH_ROM)
        {
            process_copy_to_flash_request(true);
        }
        else if (data == CMD_RENAME_ENTRY)
        {
            process_rename_request();
        }
        else if (data == CMD_CREATE_FOLDER)
        {
            process_create_folder_request();
        }
        else if (data == CMD_MOVE_MARK)
        {
            process_move_mark_request();
        }
        else if (data == CMD_MOVE_PASTE)
        {
            process_move_paste_request();
        }
        else if (data == CMD_HELP_PAGE)
        {
            process_help_page_request();
        }
        else if (data == CMD_HELP_END)
        {
            process_help_end_request();
        }
        else if (data == CMD_SET_DOWNLOAD_DIR)
        {
            process_set_download_dir_request();
        }
        else if (data == CMD_LOAD_LAST_SELECTION)
        {
            process_load_last_selection_request();
        }
        else if (data == CMD_SAVE_LAST_SELECTION)
        {
            process_save_last_selection_request();
        }
        else if (data == CMD_FH_LIST_PAGE || data == CMD_FH_SEARCH ||
                 data == CMD_FH_DOWNLOAD || data == CMD_FH_WIFI_STATUS ||
                 data == CMD_FH_WIFI_CONFIG || data == CMD_FH_DOWNLOAD_DIR)
        {
            cancel_refresh_work();
            handle_menu_fh_command(data, menu_ctx);
        }
        
           if (data != CMD_ENTER_DIR && data != CMD_DETECT_MAPPER && data != CMD_DELETE_SD_FILE &&
               data != CMD_COPY_TO_FLASH && data != CMD_RENAME_ENTRY && data != CMD_PREPARE_FLASH_ROM &&
               data != CMD_CREATE_FOLDER && data != CMD_MOVE_PASTE) {
             ctrl_cmd_state = 0;
        }
        return;
    }

    if (addr == MP3_CTRL_INDEX_L) {
        mp3_selected_index = (uint16_t)((mp3_selected_index & 0xFF00u) | data);
        return;
    }
    if (addr == MP3_CTRL_INDEX_H) {
        mp3_selected_index = (uint16_t)((mp3_selected_index & 0x00FFu) | ((uint16_t)data << 8));
        return;
    }

    if (addr == MP3_CTRL_CMD) {
        if (data == MP3_CMD_SELECT) {
             if (mp3_selected_index < total_record_count) {
                 mp3_pending_index = mp3_selected_index;
                 mp3_pending_select = true;
             }
         } else if (data == MP3_CMD_PLAY || data == MP3_CMD_STOP ||
                    data == MP3_CMD_PAUSE || data == MP3_CMD_RESUME ||
                data == MP3_CMD_TOGGLE_MUTE || data == MP3_CMD_NEXT ||
                data == MP3_CMD_PREVIOUS) {
             mp3_pending_cmd = data;
        }
        return;
    }

    if (addr == MP3_CTRL_MODE) {
        if (data <= MP3_PLAY_MODE_RANDOM) {
            mp3_play_mode = data;
        }
        return;
    }

    if (addr == CTRL_AUDIO) {
        ctrl_audio_selection = data;
        return;
    }

    if (addr == CTRL_WIFI_SUPPORT) {
        ctrl_wifi_support = data ? 1u : 0u;
        return;
    }

    if (addr == CTRL_MEGARAM) {
        ctrl_megaram = data ? 1u : 0u;
        return;
    }

    if (addr == CTRL_PSG_EMULATION) {
        ctrl_psg_emulation = data ? 1u : 0u;
        return;
    }

    if (addr == CTRL_SD_PARTITION) {
        ctrl_sd_partition = (data >= 1u && data <= SD_PART_WHOLE_DISK) ? data : 0u;
        refresh_sunrise_partition_info(ctrl_sd_partition);
        return;
    }

    if (addr == CTRL_AUDIO_VOLUME) {
        ctrl_audio_volume = data <= AUDIO_VOLUME_MAX ? data : AUDIO_VOLUME_DEFAULT;
        return;
    }

    if (addr == CTRL_PAGE) {
        if (fh_menu_window_active) {
            fh_page_index = data;
        } else if (data != current_page) {
            current_page = data;
            build_page_buffer(current_page);
        }
        return;
    }

    if (addr == MONITOR_ADDR) {
        uint16_t selected_index = data;
        if (selected_index == ROM_SELECT_MENU) {
            menu_ctx->rom_selected = false;
            return;
        }
        if (selected_index < total_record_count) {
            uint16_t record_index = filtered_indices[selected_index];
            const ROMRecord *rec = &records[record_index];
            if ((rec->Mapper & SOURCE_SD_FLAG) && rec->Size > SD_ROM_MAX_SIZE &&
                !is_dsk_record(rec)) {
                printf("FLASHSTORE: large ROM must be selected from the flash list\n");
                ctrl_ack_value = 0;
                ctrl_mapper_value = FLASH_COPY_IO;
                return;
            }
            menu_ctx->rom_index = record_index;
            menu_ctx->rom_selected = true;
        }
        return;
    }
}

static uint16_t fh_read_le16(const uint8_t *ptr)
{
    return (uint16_t)ptr[0] | ((uint16_t)ptr[1] << 8);
}

static void fh_copy_status_prefix(const char *prefix);
static void fh_set_offline_status(void);
static bool fh_wifi_wait_byte(uint8_t *data_out, uint32_t deadline);
static bool fh_wifi_get_ap_connected(bool *connected);
static bool fh_wifi_wait_connected(uint32_t timeout_us);

static uint8_t __not_in_flash_func(fh_read_window_byte)(uint16_t addr, bool *in_window)
{
    uint8_t data = 0xFFu;
    *in_window = false;

    if (addr >= 0x4000u && addr <= 0xBFFFu)
    {
        *in_window = true;
        if (addr >= FH_CTRL_BASE && addr <= (FH_CTRL_BASE + 0x0Fu))
        {
            switch (addr)
            {
                case FH_COUNT_L: data = (uint8_t)(fh_catalog_count & 0xFFu); break;
                case FH_COUNT_H: data = (uint8_t)((fh_catalog_count >> 8) & 0xFFu); break;
                case FH_PAGE: data = fh_page_index; break;
                case FH_STATUS: data = fh_status; break;
                case FH_PROGRESS_L: data = (uint8_t)(fh_progress_percent & 0xFFu); break;
                case FH_PROGRESS_H: data = (uint8_t)((fh_progress_percent >> 8) & 0xFFu); break;
                case FH_RESULT: data = fh_result; break;
            }
        }
        else if (addr >= FH_DATA_BASE && addr < (FH_DATA_BASE + (FH_RECORD_SIZE * FH_FILES_PER_PAGE)))
        {
            data = page_buffer[addr - FH_DATA_BASE];
        }
        else if (addr >= CTRL_CHIP_ID_BASE && addr < (CTRL_CHIP_ID_BASE + CTRL_CHIP_ID_SIZE))
        {
            data = (uint8_t)pico_chip_id[addr - CTRL_CHIP_ID_BASE];
        }
        else if (addr == CTRL_NET_STATUS)
        {
            data = esp_net_status;
        }
        else if (addr == CTRL_DISK_ACT)
        {
            data = sd_activity_counter;
        }
        else if (addr >= FH_STATUS_TEXT_BASE && addr < (FH_STATUS_TEXT_BASE + FH_STATUS_TEXT_SIZE))
        {
            data = (uint8_t)fh_wifi_status_text[addr - FH_STATUS_TEXT_BASE];
        }
    }

    return data;
}

static uint8_t __not_in_flash_func(fh_read_menu_window_byte)(uint16_t addr, bool *in_window)
{
    uint8_t data = 0xFFu;
    *in_window = false;

    if (addr >= 0x4000u && addr <= 0xBFFFu)
    {
        *in_window = true;
        if (addr >= FH_CTRL_BASE && addr <= (FH_CTRL_BASE + 0x0Fu))
        {
            switch (addr)
            {
                case FH_COUNT_L: data = (uint8_t)(fh_catalog_count & 0xFFu); break;
                case FH_COUNT_H: data = (uint8_t)((fh_catalog_count >> 8) & 0xFFu); break;
                case FH_PAGE: data = fh_page_index; break;
                case FH_STATUS: data = fh_status; break;
                case FH_CMD: data = ctrl_cmd_state; break;
                case FH_PROGRESS_L: data = (uint8_t)(fh_progress_percent & 0xFFu); break;
                case FH_PROGRESS_H: data = (uint8_t)((fh_progress_percent >> 8) & 0xFFu); break;
                case FH_RESULT: data = fh_result; break;
            }
        }
        else if (addr >= CTRL_CHIP_ID_BASE && addr < (CTRL_CHIP_ID_BASE + CTRL_CHIP_ID_SIZE))
        {
            data = (uint8_t)pico_chip_id[addr - CTRL_CHIP_ID_BASE];
        }
        else if (addr == CTRL_NET_STATUS)
        {
            data = esp_net_status;
        }
        else if (addr == CTRL_DISK_ACT)
        {
            data = sd_activity_counter;
        }
        else if (addr >= FH_STATUS_TEXT_BASE && addr < (FH_STATUS_TEXT_BASE + FH_STATUS_TEXT_SIZE))
        {
            data = (uint8_t)fh_wifi_status_text[addr - FH_STATUS_TEXT_BASE];
        }
        else if (addr >= FH_DATA_BASE && addr < (FH_DATA_BASE + (FH_RECORD_SIZE * FH_FILES_PER_PAGE)))
        {
            data = page_buffer[addr - FH_DATA_BASE];
        }
        else
        {
            uint32_t rel = addr - 0x4000u;
            if (rel < MENU_ROM_SIZE)
                data = rom_sram[rel];
        }
    }

    return data;
}

static void __not_in_flash_func(fh_service_msx_reads)(void)
{
    while (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
    {
        uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
        bool in_window;
        uint8_t data = fh_service_menu_window ?
            fh_read_menu_window_byte(addr, &in_window) :
            fh_read_window_byte(addr, &in_window);
        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

static uint32_t fh_read_le32(const uint8_t *ptr)
{
    return (uint32_t)ptr[0] |
           ((uint32_t)ptr[1] << 8) |
           ((uint32_t)ptr[2] << 16) |
           ((uint32_t)ptr[3] << 24);
}

static void fh_set_catalog_message(const char *message)
{
    memset(fh_catalog, 0, sizeof(fh_catalog));
    fh_catalog_loaded = false;
    fh_catalog_message = message && *message;
    if (message && *message)
    {
        strncpy(fh_catalog[0].name, message, ROM_NAME_MAX);
        fh_catalog[0].name[ROM_NAME_MAX] = '\0';
        fh_catalog_count = 1;
    }
    else
    {
        fh_catalog_count = 0;
    }
}

static void __noinline fh_set_empty_catalog_message(void)
{
    fh_set_catalog_message(fh_active_type == FH_TYPE_DSK ? "No File Hunter DSKs found" : "No File Hunter ROMs found");
}

static bool fh_wifi_wait_response(uint8_t command, uint8_t *response, uint16_t response_cap,
                                  uint16_t *response_len, uint32_t timeout_us)
{
    uint8_t data;
    uint8_t rc;
    uint8_t size_hi;
    uint8_t size_lo;
    uint16_t size;
    uint16_t keep;
    uint32_t deadline;

    deadline = time_us_32() + timeout_us;
    do {
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
    } while (data != command);

    if (!fh_wifi_wait_byte(&rc, deadline) || rc != 0u) return false;
    if (!fh_wifi_wait_byte(&size_hi, deadline)) return false;
    if (!fh_wifi_wait_byte(&size_lo, deadline)) return false;
    size = (uint16_t)(((uint16_t)size_hi << 8) | size_lo);
    keep = size;
    if (keep > response_cap) keep = response_cap;
    for (uint16_t i = 0; i < size; ++i)
    {
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
        if (i < keep && response) response[i] = data;
    }
    if (response_len) *response_len = keep;
    return true;
}

static bool fh_wifi_command(uint8_t command, const uint8_t *payload, uint16_t payload_len,
                            uint8_t *response, uint16_t response_cap, uint16_t *response_len,
                            uint32_t timeout_us)
{
    wifi_uart_init_once();
    wifi_hw_rx_drain();
    wifi_reset_fifo();

    uart_putc_raw(WIFI_UART_INSTANCE, (char)command);
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len >> 8));
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len & 0xFFu));
    for (uint16_t i = 0; i < payload_len; ++i)
        uart_putc_raw(WIFI_UART_INSTANCE, (char)payload[i]);
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();

    return fh_wifi_wait_response(command, response, response_cap, response_len, timeout_us);
}

static bool fh_wifi_command_report_error(uint8_t command, const uint8_t *payload, uint16_t payload_len,
                                         uint8_t *response, uint16_t response_cap, uint16_t *response_len,
                                         uint8_t *error_code, uint32_t timeout_us)
{
    uint8_t data;
    uint8_t rc;
    uint8_t size_hi;
    uint8_t size_lo;
    uint16_t size;
    uint16_t keep;
    uint32_t deadline;

    wifi_uart_init_once();
    wifi_hw_rx_drain();
    wifi_reset_fifo();

    uart_putc_raw(WIFI_UART_INSTANCE, (char)command);
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len >> 8));
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len & 0xFFu));
    for (uint16_t i = 0; i < payload_len; ++i)
        uart_putc_raw(WIFI_UART_INSTANCE, (char)payload[i]);
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();

    deadline = time_us_32() + timeout_us;
    do {
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
    } while (data != command);

    if (!fh_wifi_wait_byte(&rc, deadline)) return false;
    if (error_code) *error_code = rc;
    if (!fh_wifi_wait_byte(&size_hi, deadline))
    {
        if (response_len) *response_len = 0;
        return rc == 0u;
    }
    if (!fh_wifi_wait_byte(&size_lo, deadline))
    {
        if (response_len) *response_len = 0;
        return rc == 0u;
    }
    size = (uint16_t)(((uint16_t)size_hi << 8) | size_lo);
    keep = size;
    if (keep > response_cap) keep = response_cap;
    for (uint16_t i = 0; i < size; ++i)
    {
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
        if (i < keep && response) response[i] = data;
    }
    if (response_len) *response_len = keep;
    return rc == 0u;
}

static bool fh_parse_ipv4_literal(const char *host, uint8_t ip[4])
{
    const char *cursor = host;

    for (uint8_t part = 0; part < 4u; ++part)
    {
        unsigned long value;
        char *end;

        if (!isdigit((unsigned char)*cursor)) return false;
        value = strtoul(cursor, &end, 10);
        if (value > 255u) return false;
        ip[part] = (uint8_t)value;
        if (part == 3u)
            return *end == '\0';
        if (*end != '.') return false;
        cursor = end + 1;
    }

    return false;
}

static bool fh_wifi_dns(const char *host, uint8_t ip[4])
{
    uint8_t payload[1 + 64];
    uint16_t host_len = (uint16_t)strlen(host);
    uint16_t response_len = 0;

    if (fh_parse_ipv4_literal(host, ip))
    {
        printf("[fh] using IPv4 literal %s -> %u.%u.%u.%u\n", host, ip[0], ip[1], ip[2], ip[3]);
        fflush(stdout);
        return true;
    }
    if (host_len > 63u)
    {
        printf("[fh] DNS skipped: host too long '%s'\n", host);
        fflush(stdout);
        return false;
    }
    payload[0] = 0;
    memcpy(&payload[1], host, host_len);
    if (!fh_wifi_command(206u, payload, (uint16_t)(host_len + 1u), ip, 4, &response_len, 15000000u))
    {
        printf("[fh] DNS failed for '%s'\n", host);
        fflush(stdout);
        return false;
    }
    printf("[fh] DNS %s -> %u.%u.%u.%u, len=%u\n", host, ip[0], ip[1], ip[2], ip[3], response_len);
    fflush(stdout);
    return response_len == 4u;
}

static bool fh_wifi_get_ipinfo(uint8_t index, uint8_t ip[4])
{
    uint16_t response_len = 0;

    if (!fh_wifi_command(2u, &index, 1u, ip, 4u, &response_len, 2000000u))
        return false;
    return response_len == 4u;
}

static void fh_wifi_print_ipinfo(void)
{
    static const char *labels[] = { "", "local", "peer", "subnet", "gateway", "dns1", "dns2" };
    uint8_t ip[4];

    for (uint8_t index = 1u; index <= 6u; ++index)
    {
        if (fh_wifi_get_ipinfo(index, ip))
            printf("[fh] IPINFO %s=%u.%u.%u.%u\n", labels[index], ip[0], ip[1], ip[2], ip[3]);
        else
            printf("[fh] IPINFO %s=failed\n", labels[index]);
        fflush(stdout);
    }
}

static bool fh_wifi_tcp_open_ex(const char *host, uint16_t port, bool tls, uint8_t *connection)
{
    uint8_t ip[4];
    uint8_t params[11 + 64];
    uint16_t params_len = 11u;
    uint8_t response[1];
    uint16_t response_len = 0;
    size_t host_len = strlen(host);

    printf("[fh] TCP open request host=%s port=%u tls=%u\n", host, port, tls ? 1u : 0u);
    fflush(stdout);
    if (host_len > 63u)
    {
        printf("[fh] TCP open failed: host too long\n");
        fflush(stdout);
        return false;
    }
    if (!fh_wifi_dns(host, ip))
    {
        printf("[fh] TCP open failed: DNS/IP step\n");
        fflush(stdout);
        return false;
    }
    memset(params, 0, sizeof(params));
    memcpy(params, ip, 4);
    params[4] = (uint8_t)(port & 0xFFu);
    params[5] = (uint8_t)(port >> 8);
    params[6] = 0xFF;
    params[7] = 0xFF;
    params[8] = 120;
    params[9] = 0;
    params[10] = tls ? 0x04u : 0u;
    if (tls)
    {
        memcpy(params + params_len, host, host_len);
        params_len = (uint16_t)(params_len + host_len);
    }

    uint8_t error_code = 0xFFu;
    if (!fh_wifi_command_report_error(13u, params, params_len, response, sizeof(response), &response_len, &error_code, 60000000u))
    {
        printf("[fh] TCP open command failed host=%s port=%u err=%u len=%u", host, port, error_code, response_len);
        if (response_len >= 1u)
            printf(" close_reason=%u", response[0]);
        printf("\n");
        fflush(stdout);
        return false;
    }
    if (response_len != 1u)
    {
        printf("[fh] TCP open bad response len=%u\n", response_len);
        fflush(stdout);
        return false;
    }
    *connection = response[0];
    printf("[fh] TCP open ok connection=%u\n", *connection);
    fflush(stdout);
    return true;
}

static bool fh_wifi_tcp_open(const char *host, uint8_t *connection)
{
    return fh_wifi_tcp_open_ex(host, 80u, false, connection);
}

static bool fh_wifi_tcp_state(uint8_t connection, uint16_t *available, uint8_t *state)
{
    uint8_t response[16];
    uint16_t response_len = 0;

    if (!fh_wifi_command(16u, &connection, 1u, response, sizeof(response), &response_len, 2000000u))
        return false;
    if (response_len < 4u) return false;
    if (state) *state = response[1];
    if (available) *available = (uint16_t)response[2] | ((uint16_t)response[3] << 8);
    return true;
}

static bool fh_wifi_tcp_send(uint8_t connection, const char *data, uint16_t len)
{
    uint8_t command = 17u;
    uint16_t payload_len = (uint16_t)(len + 2u);
    uint8_t response_dummy;
    uint16_t response_len = 0;

    wifi_uart_init_once();
    wifi_hw_rx_drain();
    wifi_reset_fifo();
    uart_putc_raw(WIFI_UART_INSTANCE, (char)command);
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len >> 8));
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len & 0xFFu));
    uart_putc_raw(WIFI_UART_INSTANCE, (char)connection);
    uart_putc_raw(WIFI_UART_INSTANCE, 1);
    for (uint16_t i = 0; i < len; ++i)
        uart_putc_raw(WIFI_UART_INSTANCE, data[i]);
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();

    return fh_wifi_wait_response(command, &response_dummy, 0, &response_len, 10000000u);
}

static bool fh_wifi_tcp_receive(uint8_t connection, uint8_t *buffer, uint16_t cap, uint16_t *bytes_read)
{
    uint8_t command = 18u;
    uint8_t payload[3];
    uint8_t data;
    uint8_t rc;
    uint8_t size_hi;
    uint8_t size_lo;
    uint16_t response_size;
    uint16_t response_len = 0;
    uint16_t keep;
    uint32_t deadline;

    if (cap > FH_HTTP_CHUNK_SIZE) cap = FH_HTTP_CHUNK_SIZE;
    fh_tcp_last_error = 0;
    payload[0] = connection;
    payload[1] = (uint8_t)(cap & 0xFFu);
    payload[2] = (uint8_t)(cap >> 8);

    wifi_uart_init_once();
    wifi_hw_rx_drain();
    wifi_reset_fifo();
    uart_putc_raw(WIFI_UART_INSTANCE, (char)command);
    uart_putc_raw(WIFI_UART_INSTANCE, 0);
    uart_putc_raw(WIFI_UART_INSTANCE, (char)sizeof(payload));
    for (uint16_t i = 0; i < sizeof(payload); ++i)
        uart_putc_raw(WIFI_UART_INSTANCE, (char)payload[i]);
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();

    deadline = time_us_32() + 20000000u;
    do {
        if (!fh_wifi_wait_byte(&data, deadline)) {
            fh_tcp_last_error = 0xFEu;
            *bytes_read = 0;
            return false;
        }
    } while (data != command);

    if (!fh_wifi_wait_byte(&rc, deadline))
    {
        fh_tcp_last_error = 0xFEu;
        *bytes_read = 0;
        return false;
    }

    if (rc == 3u)
    {
        *bytes_read = 0;
        return true;
    }
    if (rc != 0u)
    {
        fh_tcp_last_error = rc;
        *bytes_read = 0;
        return false;
    }

    if (!fh_wifi_wait_byte(&size_hi, deadline) ||
        !fh_wifi_wait_byte(&size_lo, deadline))
    {
        fh_tcp_last_error = 0xFEu;
        *bytes_read = 0;
        return false;
    }

    response_size = (uint16_t)(((uint16_t)size_hi << 8) | size_lo);
    keep = response_size;
    if (keep > cap + 2u)
    {
        fh_tcp_last_error = 0xFDu;
        keep = 0u;
    }
    for (uint16_t i = 0; i < response_size; ++i)
    {
        if (!fh_wifi_wait_byte(&data, deadline)) {
            fh_tcp_last_error = 0xFEu;
            *bytes_read = 0;
            return false;
        }
        if (i < keep) fh_tcp_buffer[i] = data;
        if ((i & 0x1Fu) == 0x1Fu) fh_service_msx_reads();
    }
    if (fh_tcp_last_error == 0xFDu)
    {
        *bytes_read = 0;
        return false;
    }
    response_len = keep;

    if (response_len <= 2u)
    {
        uint16_t available = 0;
        uint8_t state = 0;

        *bytes_read = 0;
        if (fh_wifi_tcp_state(connection, &available, &state) && available == 0u && state == 0u)
            return false;
        return true;
    }
    *bytes_read = (uint16_t)(response_len - 2u);
    memcpy(buffer, &fh_tcp_buffer[2], *bytes_read);
    return true;
}

static void fh_wifi_tcp_close(uint8_t connection)
{
    uint8_t payload = connection;
    (void)fh_wifi_command(14u, &payload, 1, NULL, 0, NULL, 2000000u);
}

typedef bool (*fh_http_body_callback_t)(const uint8_t *data, uint16_t len, void *ctx);

typedef struct {
    bool chunked;
    bool done;
    bool has_content_length;
    bool size_extension;
    uint64_t content_remaining;
    uint64_t remaining;
    char size_line[24];
    uint8_t size_len;
    uint8_t crlf_to_skip;
} fh_http_decoder_t;

typedef struct {
    char host[64];
    char path[192];
    uint16_t port;
    bool tls;
} fh_url_t;

static bool fh_starts_with(const char *text, const char *prefix)
{
    while (*prefix)
    {
        if (*text++ != *prefix++) return false;
    }
    return true;
}

static bool fh_parse_url(const char *url, fh_url_t *out)
{
    const char *host_start;
    const char *path_start;
    const char *host_end;
    const char *port_start = NULL;
    size_t host_len;
    size_t path_len;

    memset(out, 0, sizeof(*out));
    if (fh_starts_with(url, "https://"))
    {
        out->tls = true;
        out->port = 443u;
        host_start = url + 8;
    }
    else if (fh_starts_with(url, "http://"))
    {
        out->tls = false;
        out->port = 80u;
        host_start = url + 7;
    }
    else
    {
        out->tls = false;
        out->port = 80u;
        host_start = FH_HOST;
        strncpy(out->host, FH_HOST, sizeof(out->host) - 1u);
        strncpy(out->path, url && *url ? url : "/", sizeof(out->path) - 1u);
        return true;
    }

    path_start = strchr(host_start, '/');
    host_end = path_start ? path_start : (host_start + strlen(host_start));
    for (const char *scan = host_start; scan < host_end; ++scan)
    {
        if (*scan == ':')
        {
            port_start = scan + 1;
            host_end = scan;
            break;
        }
    }

    host_len = (size_t)(host_end - host_start);
    if (host_len == 0u || host_len >= sizeof(out->host)) return false;
    memcpy(out->host, host_start, host_len);
    out->host[host_len] = '\0';

    if (port_start)
    {
        unsigned long parsed_port = strtoul(port_start, NULL, 10);
        if (parsed_port == 0u || parsed_port > 65535u) return false;
        out->port = (uint16_t)parsed_port;
    }

    if (!path_start) path_start = "/";
    path_len = strlen(path_start);
    if (path_len >= sizeof(out->path)) return false;
    memcpy(out->path, path_start, path_len + 1u);
    return true;
}

static const char *fh_find_header_value(const char *headers, const char *name)
{
    size_t name_len = strlen(name);
    const char *line = headers;

    while (line && *line)
    {
        const char *line_end = strstr(line, "\r\n");
        const char *value;
        if (!line_end) line_end = line + strlen(line);
        if ((size_t)(line_end - line) > name_len && line[name_len] == ':')
        {
            bool match = true;
            for (size_t i = 0; i < name_len; ++i)
            {
                if (tolower((unsigned char)line[i]) != tolower((unsigned char)name[i]))
                {
                    match = false;
                    break;
                }
            }
            if (match)
            {
                value = line + name_len + 1u;
                while (*value == ' ' || *value == '\t') value++;
                return value;
            }
        }
        if (*line_end == '\0') break;
        line = line_end + 2;
    }
    return NULL;
}

static bool fh_header_value_is_chunked(const char *value)
{
    if (!value) return false;
    while (*value && *value != '\r' && *value != '\n')
    {
        if (tolower((unsigned char)value[0]) == 'c' &&
            tolower((unsigned char)value[1]) == 'h' &&
            tolower((unsigned char)value[2]) == 'u' &&
            tolower((unsigned char)value[3]) == 'n' &&
            tolower((unsigned char)value[4]) == 'k' &&
            tolower((unsigned char)value[5]) == 'e' &&
            tolower((unsigned char)value[6]) == 'd')
            return true;
        value++;
    }
    return false;
}

static bool fh_parse_header_u64(const char *value, uint64_t *out)
{
    if (!value || !out) return false;
    while (*value == ' ' || *value == '\t') value++;
    if (!isdigit((unsigned char)*value)) return false;
    char *end;
    errno = 0;
    uint64_t parsed = strtoull(value, &end, 10);
    if (errno == ERANGE) return false;
    while (*end == ' ' || *end == '\t') end++;
    if (*end != '\0' && *end != '\r' && *end != '\n') return false;
    *out = parsed;
    return true;
}

static int fh_http_month_number(const char *month)
{
    static const char *const months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };

    for (int i = 0; i < 12; ++i)
    {
        if (tolower((unsigned char)month[0]) == tolower((unsigned char)months[i][0]) &&
            tolower((unsigned char)month[1]) == tolower((unsigned char)months[i][1]) &&
            tolower((unsigned char)month[2]) == tolower((unsigned char)months[i][2]))
            return i + 1;
    }
    return 0;
}

static bool fh_parse_http_timestamp(const char *value, FILINFO *timestamp)
{
    char weekday[5];
    char month_name[4];
    char zone[4];
    int day;
    int year;
    int hour;
    int minute;
    int second;
    int month;

    if (!value || !timestamp) return false;
    if (sscanf(value, "%4s %d %3s %d %d:%d:%d %3s",
               weekday, &day, month_name, &year, &hour, &minute, &second, zone) != 8)
        return false;

    month = fh_http_month_number(month_name);
    if (weekday[3] != ',' || month == 0 || day < 1 || day > 31 ||
        year < 1980 || year > 2107 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59 || second < 0 || second > 59 ||
        tolower((unsigned char)zone[0]) != 'g' ||
        tolower((unsigned char)zone[1]) != 'm' ||
        tolower((unsigned char)zone[2]) != 't')
        return false;

    memset(timestamp, 0, sizeof(*timestamp));
    timestamp->fdate = (WORD)(((year - 1980) << 9) | (month << 5) | day);
    timestamp->ftime = (WORD)((hour << 11) | (minute << 5) | (second / 2));
    return true;
}

static void fh_service_msx_reads_for(uint32_t duration_us)
{
    uint32_t start = time_us_32();
    while ((uint32_t)(time_us_32() - start) < duration_us)
    {
        fh_service_msx_reads();
        tight_loop_contents();
    }
}

static bool fh_deliver_http_body(const uint8_t *data, uint16_t len, fh_http_decoder_t *decoder,
                                 fh_http_body_callback_t callback, void *ctx)
{
    if (!decoder->chunked)
    {
        uint16_t take = len;
        if (decoder->has_content_length)
        {
            if (decoder->content_remaining == 0u)
            {
                decoder->done = true;
                return true;
            }
            if (take > decoder->content_remaining)
                take = (uint16_t)decoder->content_remaining;
        }
        if (take != 0u && !callback(data, take, ctx))
            return false;
        if (decoder->has_content_length)
        {
            decoder->content_remaining -= take;
            if (decoder->content_remaining == 0u)
                decoder->done = true;
        }
        return true;
    }

    while (len > 0u && !decoder->done)
    {
        if (decoder->crlf_to_skip != 0u)
        {
            data++;
            len--;
            decoder->crlf_to_skip--;
            continue;
        }

        if (decoder->remaining == 0u)
        {
            uint8_t ch = *data++;
            len--;
            if (ch == '\n')
            {
                decoder->size_line[decoder->size_len] = '\0';
                char *end;
                errno = 0;
                decoder->remaining = strtoull(decoder->size_line, &end, 16);
                if (errno == ERANGE || end == decoder->size_line || *end != '\0')
                    return false;
                decoder->size_len = 0;
                decoder->size_extension = false;
                if (decoder->remaining == 0u)
                    decoder->done = true;
            }
            else if (ch == ';')
            {
                decoder->size_extension = true;
            }
            else if (ch != '\r' && !decoder->size_extension)
            {
                if (!isxdigit((unsigned char)ch) || decoder->size_len + 1u >= sizeof(decoder->size_line))
                    return false;
                decoder->size_line[decoder->size_len++] = (char)ch;
            }
            continue;
        }

        uint16_t take = len;
        if (take > decoder->remaining)
            take = (uint16_t)decoder->remaining;
        if (take != 0u && !callback(data, take, ctx))
            return false;
        data += take;
        len = (uint16_t)(len - take);
        decoder->remaining -= take;
        if (decoder->remaining == 0u)
            decoder->crlf_to_skip = 2u;
    }

    return true;
}

// Builds the File Hunter request path. An empty query selects the latest
// releases endpoint (newest first, no name filter); any other query goes to the
// name-filtered catalog endpoint. Both return the same packed listing struct and
// take the same &download=<index> selector against the listing they produced.
// `type` picks the ROM or DSK catalog; the server answers both in one format.
static void fh_build_http_path(char *out, size_t out_size, const char *query, uint8_t type, int download_index)
{
    size_t pos = 0;
    const char *suffix = "&download=";
    const char *type_name = (type == FH_TYPE_DSK) ? "dsk" : "rom";

    if (!query || !*query)
    {
        pos += snprintf(out + pos, out_size - pos, FH_LATEST_ENDPOINT "?base=1BA0&type=%s", type_name);
    }
    else
    {
        pos += snprintf(out + pos, out_size - pos, FH_ENDPOINT "?base=1BA0&type=%s&msx=&char=", type_name);
        for (; *query && pos + 4u < out_size; ++query)
        {
            unsigned char ch = (unsigned char)*query;
            if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.')
                out[pos++] = (char)ch;
            else if (ch == ' ')
                out[pos++] = '+';
        }
    }
    pos += snprintf(out + pos, out_size - pos, "%s", suffix);
    if (download_index >= 0)
        snprintf(out + pos, out_size - pos, "%d", download_index);
    else if (pos < out_size)
        out[pos] = '\0';
}

static bool fh_http_get_url(const char *url, fh_http_body_callback_t callback, void *ctx,
                            uint32_t idle_timeout_us, uint8_t redirect_depth, FILINFO *response_timestamp)
{
    fh_url_t parsed;
    uint8_t connection;
    char request[384];
    uint8_t chunk[FH_HTTP_CHUNK_SIZE];
    char headers[768];
    uint16_t header_len = 0;
    uint16_t bytes_read;
    uint32_t last_data;
    uint8_t header_state = 0;
    bool body_started = false;
    bool got_body = false;
    bool tcp_closed = false;
    fh_http_decoder_t decoder;
    int status_code = 0;

    memset(&decoder, 0, sizeof(decoder));
    if (!fh_parse_url(url, &parsed))
    {
        printf("[fh] HTTP parse failed: %s\n", url);
        fflush(stdout);
        return false;
    }

    printf("[fh] HTTP GET host=%s port=%u tls=%u path=%s\n", parsed.host, parsed.port, parsed.tls ? 1u : 0u, parsed.path);
    fflush(stdout);

    if (!fh_wifi_tcp_open_ex(parsed.host, parsed.port, parsed.tls, &connection))
    {
        printf("[fh] HTTP failed before send: TCP open\n");
        fflush(stdout);
        return false;
    }
    int request_len = snprintf(request, sizeof(request),
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: FHBrowser (MSX PicoVerse)\r\nConnection: close\r\n\r\n",
        parsed.path, parsed.host);
    if (request_len <= 0 || request_len >= (int)sizeof(request))
    {
        fh_wifi_tcp_close(connection);
        return false;
    }
    if (!fh_wifi_tcp_send(connection, request, (uint16_t)request_len))
    {
        printf("[fh] HTTP send failed connection=%u\n", connection);
        fflush(stdout);
        fh_wifi_tcp_close(connection);
        return false;
    }
    printf("[fh] HTTP request sent, bytes=%d\n", request_len);
    fflush(stdout);

    last_data = time_us_32();
    while ((uint32_t)(time_us_32() - last_data) < idle_timeout_us)
    {
        if (!fh_wifi_tcp_receive(connection, chunk, sizeof(chunk), &bytes_read))
        {
            tcp_closed = true;
            if (got_body || body_started) break;
            continue;
        }
        if (bytes_read == 0)
        {
            fh_service_msx_reads_for(10000u);
            continue;
        }
        last_data = time_us_32();
        if (body_started)
        {
            if (!fh_deliver_http_body(chunk, bytes_read, &decoder, callback, ctx))
            {
                fh_wifi_tcp_close(connection);
                return false;
            }
            got_body = true;
            if (decoder.done) break;
            continue;
        }
        for (uint16_t i = 0; i < bytes_read; ++i)
        {
            uint8_t ch = chunk[i];
            if (!body_started)
            {
                if (header_len + 1u < sizeof(headers))
                    headers[header_len++] = (char)ch;
                if ((header_state == 0 && ch == '\r') ||
                    (header_state == 1 && ch == '\n') ||
                    (header_state == 2 && ch == '\r') ||
                    (header_state == 3 && ch == '\n'))
                {
                    header_state++;
                    if (header_state == 4)
                    {
                        headers[header_len] = '\0';
                        if (fh_starts_with(headers, "HTTP/"))
                        {
                            char *space = strchr(headers, ' ');
                            if (space) status_code = atoi(space + 1);
                        }
                        printf("[fh] HTTP status=%d\n", status_code);
                        fflush(stdout);
                        if (status_code >= 300 && status_code < 400 && redirect_depth < 4u)
                        {
                            const char *location = fh_find_header_value(headers, "Location");
                            if (location)
                            {
                                char redirect_url[256];
                                uint16_t pos = 0;
                                while (*location && *location != '\r' && *location != '\n' && pos + 1u < sizeof(redirect_url))
                                    redirect_url[pos++] = *location++;
                                redirect_url[pos] = '\0';
                                fh_wifi_tcp_close(connection);
                                if (redirect_url[0] == '/')
                                {
                                    char absolute_url[320];
                                    snprintf(absolute_url, sizeof(absolute_url), "%s://%s%s",
                                             parsed.tls ? "https" : "http", parsed.host, redirect_url);
                                    return fh_http_get_url(absolute_url, callback, ctx, idle_timeout_us,
                                                           (uint8_t)(redirect_depth + 1u), response_timestamp);
                                }
                                return fh_http_get_url(redirect_url, callback, ctx, idle_timeout_us,
                                                       (uint8_t)(redirect_depth + 1u), response_timestamp);
                            }
                        }
                        if (response_timestamp &&
                            !fh_parse_http_timestamp(fh_find_header_value(headers, "Last-Modified"), response_timestamp))
                            (void)fh_parse_http_timestamp(fh_find_header_value(headers, "Date"), response_timestamp);
                        // Seed the firmware wall clock from the server's own
                        // clock. Only "Date" qualifies: "Last-Modified" is the
                        // age of the file being fetched, not the current time.
                        {
                            FILINFO server_now;
                            if (fh_parse_http_timestamp(fh_find_header_value(headers, "Date"), &server_now))
                                file_clock_set_from_fattime(((uint32_t)server_now.fdate << 16) | server_now.ftime);
                        }
                        decoder.chunked = fh_header_value_is_chunked(fh_find_header_value(headers, "Transfer-Encoding"));
                        const char *content_length = fh_find_header_value(headers, "Content-Length");
                        if (!decoder.chunked && content_length) {
                            if (!fh_parse_header_u64(content_length, &decoder.content_remaining)) {
                                printf("[fh] invalid HTTP Content-Length\n");
                                fh_wifi_tcp_close(connection);
                                return false;
                            }
                            decoder.has_content_length = true;
                        }
                        body_started = true;
                        if (i + 1u < bytes_read)
                        {
                            uint16_t body_len = (uint16_t)(bytes_read - i - 1u);
                            if (!fh_deliver_http_body(&chunk[i + 1u], body_len, &decoder, callback, ctx))
                            {
                                fh_wifi_tcp_close(connection);
                                return false;
                            }
                            got_body = true;
                        }
                        break;
                    }
                }
                else
                {
                    header_state = (ch == '\r') ? 1u : 0u;
                }
            }
        }
        if (body_started && !got_body)
            got_body = true;
        if (decoder.done) break;
    }

    fh_wifi_tcp_close(connection);
    if (!body_started)
    {
        printf("[fh] HTTP failed: no headers/body_started\n");
        fflush(stdout);
        return false;
    }
    if (decoder.chunked || decoder.has_content_length)
    {
        printf("[fh] HTTP done=%u chunked=%u content_length=%u remaining=%llu\n",
               decoder.done ? 1u : 0u,
               decoder.chunked ? 1u : 0u,
               decoder.has_content_length ? 1u : 0u,
               (unsigned long long)decoder.content_remaining);
        fflush(stdout);
        return decoder.done;
    }
    printf("[fh] HTTP done=%u got_body=%u tcp_closed=%u no_length=1\n",
           (got_body && tcp_closed) ? 1u : 0u,
           got_body ? 1u : 0u,
           tcp_closed ? 1u : 0u);
    fflush(stdout);
    return got_body && tcp_closed;
}

// --- RP2350 QMI dual-chip-select lockup mitigation -------------------------
// File Hunter operations make Core 0 access PSRAM (the 256KB catalog buffer and
// the ROM download/save regions) through the QMI. If the audio Core 1 is
// simultaneously fetching code from flash-XIP (also via the QMI), the RP2350
// can permanently lock the QMI, which hangs Core 1 forever (audio dies and is
// unrecoverable in-session).
//
// Mitigation: before any File Hunter WiFi/PSRAM work, fully quiesce the audio
// Core 1. shutdown_mp3_core1_before_rom_launch() hands the live I2S pool to
// rom_audio_handoff_pool and resets Core 1. A halted Core 1 never fetches from
// flash, so Core 0 becomes the sole QMI user and cannot trip the dual-CS
// lockup. The audio pipeline is preserved (not torn down), so the next
// ensure_mp3_core1_started() re-adopts the pool without re-running
// audio_i2s_setup() (no PIO program / shared-IRQ-handler leak on the vendored
// pico_audio_i2s singleton).
//
// (An earlier multicore_lockout-based attempt parked Core 1 around each PSRAM
// burst, but repeated multicore_lockout_start_blocking() calls hung Core 0
// waiting for the victim to acknowledge - the 2nd lockout cycle never
// completed - which froze the MSX bus. Quiescing the core avoids the lockout
// entirely.)
static void fh_quiesce_audio_for_qmi(void)
{
    if (mp3_core1_started)
        shutdown_mp3_core1_before_rom_launch();
}

static bool fh_http_get_with_timestamp(const char *path, fh_http_body_callback_t callback, void *ctx,
                                       uint32_t idle_timeout_us, FILINFO *response_timestamp)
{
    char url[256];
    bool http_ok;

    // Halt the audio core before touching WiFi/PSRAM (see note above).
    fh_quiesce_audio_for_qmi();

    if (!fh_wifi_wait_connected(FH_WIFI_CONNECT_WAIT_US))
    {
        fh_set_offline_status();
        return false;
    }

    if (fh_starts_with(path, "http://") || fh_starts_with(path, "https://"))
        http_ok = fh_http_get_url(path, callback, ctx, idle_timeout_us, 0, response_timestamp);
    else
    {
        snprintf(url, sizeof(url), "http://" FH_HOST "%s", path);
        http_ok = fh_http_get_url(url, callback, ctx, idle_timeout_us, 0, response_timestamp);
    }
    if (http_ok) esp_link_note_traffic();
    return http_ok;
}

static bool fh_http_get(const char *path, fh_http_body_callback_t callback, void *ctx,
                        uint32_t idle_timeout_us)
{
    return fh_http_get_with_timestamp(path, callback, ctx, idle_timeout_us, NULL);
}

#if __has_include("../../../nexus/pico/nexus_tracker.inc")
#include "../../../nexus/pico/nexus_tracker.inc"
#else
static inline void nexus_tracker_checkin_once(void) { }
#endif

typedef struct {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
    bool overflowed;
} fh_list_download_t;

static bool fh_list_body_callback(const uint8_t *data, uint16_t len, void *ctx)
{
    fh_list_download_t *download = (fh_list_download_t *)ctx;
    if (download->len + len > download->cap)
    {
        download->overflowed = true;
        return false;
    }
    memcpy(download->data + download->len, data, len);
    download->len += len;
    return true;
}

static bool fh_parse_catalog(const uint8_t *data, uint32_t len)
{
    uint16_t raw_count = 0;
    uint32_t pos = 0;
    uint32_t base_ptr;
    uint32_t string_start;

    fh_catalog_count = 0;
    fh_catalog_message = false;
    if (len < 4u) return false;

    while (pos + 4u <= len)
    {
        uint32_t name_ptr = fh_read_le32(data + pos);
        if (name_ptr == 0u) break;
        if (pos + 7u > len) return false;
        raw_count++;
        pos += 7u;
    }
    if (pos + 4u > len) return false;
    if (raw_count == 0u)
    {
        fh_catalog_loaded = true;
        return true;
    }

    base_ptr = fh_read_le32(data);
    string_start = pos + 4u;
    pos = 0;
    for (uint16_t i = 0; i < raw_count && fh_catalog_count < FH_MAX_RESULTS; ++i, pos += 7u)
    {
        uint32_t name_ptr = fh_read_le32(data + pos);
        uint32_t name_offset;
        uint32_t source;
        uint16_t out = 0;

        if (name_ptr < base_ptr) continue;
        name_offset = string_start + (name_ptr - base_ptr);
        if (name_offset >= len) continue;

        memset(&fh_catalog[fh_catalog_count], 0, sizeof(fh_catalog[fh_catalog_count]));
        source = name_offset;
        while (source < len && data[source] != 0u && out < ROM_NAME_MAX)
            fh_catalog[fh_catalog_count].name[out++] = (char)data[source++];
        fh_catalog[fh_catalog_count].name[out] = '\0';
        fh_catalog[fh_catalog_count].size_kb = fh_read_le16(data + pos + 4u);
        if (fh_catalog[fh_catalog_count].name[0] != '\0')
            fh_catalog_count++;
    }

    fh_catalog_loaded = true;
    return true;
}

// Copies the MSX-supplied query and catalog type out of the shared buffer. An
// empty query is a meaningful value here: it selects the latest-releases
// endpoint, so it must not be replaced with a name filter. The type byte sits
// after the query text and is captured with it, so a later download always uses
// the catalog its index came from. Kept out of line so it stays in flash rather
// than growing the RAM-resident command handlers that call it.
static void __noinline fh_copy_query_from_buffer(char *out, size_t out_size)
{
    size_t i;
    fh_active_type = (fh_query[FH_QUERY_TYPE_OFFSET] == FH_TYPE_DSK) ? FH_TYPE_DSK : FH_TYPE_ROM;
    if (out_size == 0) return;
    for (i = 0; i + 1u < out_size && i < FH_QUERY_TYPE_OFFSET; ++i)
    {
        char ch = (char)fh_query[i];
        if (ch == '\0') break;
        out[i] = ch;
    }
    out[i] = '\0';
}

static bool fh_fetch_catalog(const char *query)
{
    char path[192];

    if (!fh_prepare_list_region()) return false;

    fh_list_download_t download = { fh_list_region.ptr, 0, fh_list_region.size, false };

    fh_build_http_path(path, sizeof(path), query, fh_active_type, -1);
    if (!fh_http_get(path, fh_list_body_callback, &download, 3000000u))
    {
        if (download.overflowed)
        {
            fh_set_catalog_message("Too many results. Refine search");
            return true;
        }
        return false;
    }
    return fh_parse_catalog(download.data, download.len);
}

#define FH_DOWNLOAD_PATH_SIZE (FH_DOWNLOAD_DIR_MAX + ROM_NAME_MAX + 6u)

typedef struct {
    bool metadata_done;
    bool size_exact;
    bool file_open;
    bool failed;
    char metadata_line[128];
    uint8_t metadata_len;
    uint64_t expected_size;
    FSIZE_t written;
    uint16_t fallback_size_kb;
    char path[FH_DOWNLOAD_PATH_SIZE];
    char temp_path[FH_DOWNLOAD_PATH_SIZE + 5u];
} fh_sd_download_t;

static bool fh_parse_download_size(const char *line, uint16_t fallback_size_kb,
                                   uint64_t *size, bool *exact)
{
    const char *ptr = strstr(line, "size:");
    if (!ptr)
    {
        ptr = line;
        while (*ptr == ' ' || *ptr == '\t') ptr++;
        if (!(strlen(ptr) >= 5u && tolower((unsigned char)ptr[0]) == 's' &&
            tolower((unsigned char)ptr[1]) == 'i' &&
            tolower((unsigned char)ptr[2]) == 'z' &&
            tolower((unsigned char)ptr[3]) == 'e' && ptr[4] == ':'))
            ptr = NULL;
    }
    *exact = ptr != NULL;
    *size = (uint64_t)fallback_size_kb * 1024u;
    if (ptr)
    {
        ptr += 5;
        while (*ptr == ' ' || *ptr == '\t') ptr++;
        if (!isdigit((unsigned char)*ptr)) return false;
        errno = 0;
        *size = strtoull(ptr, NULL, 10);
        if (errno == ERANGE || *size > (uint64_t)(FSIZE_t)-1) return false;
    }
    return true;
}

static uint16_t fh_download_percent(uint64_t written, uint64_t expected)
{
    if (expected == 0u) return 0;
    if (written >= expected) return 100;
    uint16_t low = 0;
    uint16_t high = 100;
    while (low + 1u < high) {
        uint16_t percent = (uint16_t)((low + high) / 2u);
        uint64_t threshold = (expected / 100u) * percent +
                             ((expected % 100u) * percent + 99u) / 100u;
        if (written >= threshold) low = percent;
        else high = percent;
    }
    return low;
}

static bool fh_sd_download_body_callback(const uint8_t *data, uint16_t len, void *ctx)
{
    fh_sd_download_t *download = (fh_sd_download_t *)ctx;
    const uint8_t *ptr = data;
    uint16_t remaining = len;

    while (!download->metadata_done && remaining > 0u)
    {
        uint8_t ch = *ptr++;
        remaining--;
        if (ch == '\n')
        {
            download->metadata_line[download->metadata_len] = '\0';
            if (!fh_parse_download_size(download->metadata_line, download->fallback_size_kb,
                                        &download->expected_size, &download->size_exact))
            {
                fh_copy_status_prefix("Download failed: invalid size");
                download->failed = true;
                return false;
            }
            fatfs_set_fattime_override(file_download_fattime(((uint32_t)fh_download_timestamp.fdate << 16) |
                                                             fh_download_timestamp.ftime));
            FRESULT fr = f_open(&fh_download_file, download->temp_path, FA_CREATE_ALWAYS | FA_WRITE);
            if (fr != FR_OK) {
                snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Save open failed: %u", (unsigned)fr);
                download->failed = true;
                return false;
            }
            download->file_open = true;
            download->metadata_done = true;
            fh_progress_percent = 0;
            break;
        }
        if (ch != '\r') {
            if (download->metadata_len + 1u >= sizeof(download->metadata_line)) {
                fh_copy_status_prefix("Download failed: metadata");
                download->failed = true;
                return false;
            }
            download->metadata_line[download->metadata_len++] = (char)ch;
        }
    }

    if (!download->metadata_done)
        return true;

    if (remaining > 0u)
    {
        if ((uint64_t)remaining > (uint64_t)(FSIZE_t)-1 - download->written ||
            (download->size_exact && (download->written > download->expected_size ||
             remaining > download->expected_size - download->written))) {
            fh_copy_status_prefix("Download exceeds file size");
            download->failed = true;
            return false;
        }
        UINT written = 0;
        sd_activity_note();
        FRESULT fr = f_write(&fh_download_file, ptr, remaining, &written);
        if (fr != FR_OK || written != remaining) {
            if (fr == FR_OK) fh_copy_status_prefix("microSD full. Press key.");
            else snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Save write failed: %u", (unsigned)fr);
            download->failed = true;
            return false;
        }
        download->written += written;
    }

    fh_progress_percent = fh_download_percent(download->written, download->expected_size);
    fh_service_msx_reads();
    return true;
}

static bool fh_filename_has_extension(const char *filename, const char *ext3)
{
    size_t len = strlen(filename);
    const char *ext;
    if (len < 4u) return false;
    ext = filename + len - 4u;
    return ext[0] == '.' &&
           tolower((unsigned char)ext[1]) == ext3[0] &&
           tolower((unsigned char)ext[2]) == ext3[1] &&
           tolower((unsigned char)ext[3]) == ext3[2];
}

// Kept out of line to avoid growing the RAM-resident command handler.
static bool __noinline fh_build_download_path(const char *name, uint8_t type, const char *dir, char *path, size_t path_size)
{
    char filename[ROM_NAME_MAX + 5u];
    size_t out = 0;
    bool dsk = (type == FH_TYPE_DSK);

    if (!path || path_size == 0u) return false;
    if (!name || *name == '\0') name = "FILEHUNT";

    for (size_t i = 0; name[i] != '\0' && out + 1u < sizeof(filename); ++i)
    {
        unsigned char ch = (unsigned char)name[i];
        if (ch < 32u || ch == '/' || ch == '\\' || ch == ':' || ch == '*' ||
            ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|')
        {
            ch = '_';
        }
        filename[out++] = (char)ch;
    }

    while (out > 0u && (filename[out - 1u] == ' ' || filename[out - 1u] == '.'))
        --out;

    if (out == 0u)
    {
        memcpy(filename, "FILEHUNT", 8u);
        out = 8u;
    }

    filename[out] = '\0';
    if (!fh_filename_has_extension(filename, dsk ? "dsk" : "rom") && out + 4u < sizeof(filename))
    {
        memcpy(filename + out, dsk ? ".DSK" : ".ROM", 5u);
    }

    int length = snprintf(path, path_size, "%s/%s", strcmp(dir, "/") == 0 ? "" : dir, filename);
    return length > 0 && (size_t)length < path_size;
}

static bool fh_publish_download(const fh_sd_download_t *download)
{
    char backup[FH_DOWNLOAD_PATH_SIZE + 5u];
    FRESULT fr = f_rename(download->temp_path, download->path);
    if (fr == FR_EXIST) {
        snprintf(backup, sizeof(backup), "%s.bak", download->path);
        fr = f_rename(download->path, backup);
        if (fr != FR_OK) {
            snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Replace failed: %u", (unsigned)fr);
            return false;
        }
        fr = f_rename(download->temp_path, download->path);
        if (fr != FR_OK) {
            FRESULT restore = f_rename(backup, download->path);
            printf("[fh] publish failed %u, restore %u: %s\n", (unsigned)fr, (unsigned)restore, backup);
            fh_copy_status_prefix(restore == FR_OK ? "Save rename failed" : "Save failed; .bak kept");
            return false;
        }
        FRESULT cleanup = f_unlink(backup);
        if (cleanup != FR_OK) {
            printf("[fh] backup cleanup failed %u: %s\n", (unsigned)cleanup, backup);
            fh_copy_status_prefix("Saved; remove .bak. Press key.");
            return true;
        }
    }
    if (fr != FR_OK) {
        snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Save rename failed: %u", (unsigned)fr);
        return false;
    }
    fh_copy_status_prefix("Saved to microSD. Press key.");
    return true;
}

static bool fh_download_selected(void)
{
    char path[192];
    char save_dir[FH_DOWNLOAD_DIR_MAX + 1u];
    bool dir_missing = false;
    fh_sd_download_t download;
    fh_wifi_status_text[0] = '\0';
    if (fh_selected_index >= fh_catalog_count) {
        fh_copy_status_prefix("Invalid download selection");
        printf("[fh] invalid download index %u\n", (unsigned)fh_selected_index);
        return false;
    }
    fh_quiesce_audio_for_qmi();
    if (!sd_mount_card()) {
        fh_copy_status_prefix("No microSD card. Press key.");
        printf("[fh] microSD mount failed\n");
        return false;
    }

    fh_build_http_path(path, sizeof(path), fh_active_query, fh_active_type, (int)fh_selected_index);
    memset(&download, 0, sizeof(download));
    memset(&fh_download_timestamp, 0, sizeof(fh_download_timestamp));
    fh_download_dir_resolve(save_dir, &dir_missing);
    if (!fh_build_download_path(fh_catalog[fh_selected_index].name, fh_active_type, save_dir,
                                download.path, sizeof(download.path))) {
        fh_copy_status_prefix("Invalid download filename");
        printf("[fh] download path does not fit\n");
        return false;
    }
    snprintf(download.temp_path, sizeof(download.temp_path), "%s.part", download.path);
    download.fallback_size_kb = fh_catalog[fh_selected_index].size_kb;
    fh_progress_percent = 0;
    bool http_ok = fh_http_get_with_timestamp(path, fh_sd_download_body_callback, &download, 20000000u,
                                              &fh_download_timestamp);
    bool ok = http_ok && download.metadata_done && !download.failed && download.written != 0u &&
              (!download.size_exact || download.written == download.expected_size);
    if (!ok && !download.failed) {
        if (!http_ok)
            snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Download failed: TCP %u %u%%",
                     (unsigned)fh_tcp_last_error, (unsigned)fh_progress_percent);
        else if (!download.metadata_done)
            fh_copy_status_prefix("Download failed: no metadata");
        else
            fh_copy_status_prefix("Download failed: incomplete file");
    }
    if (ok && fh_active_type == FH_TYPE_DSK &&
        (download.written > UINT32_MAX || !dsk_size_supported((uint32_t)download.written))) {
        fh_copy_status_prefix("Unsupported DSK size. Press key.");
        ok = false;
    }
    if (ok) {
        fh_result = FH_RESULT_SAVING;
        fh_copy_status_prefix("Finalizing microSD file...");
        fh_service_msx_reads_for(250000u);
        FRESULT fr = f_close(&fh_download_file);
        if (fr != FR_OK) {
            snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Save close failed: %u", (unsigned)fr);
            ok = false;
        } else {
            download.file_open = false;
            ok = fh_publish_download(&download);
        }
    }
    if (download.file_open) {
        FRESULT fr = f_close(&fh_download_file);
        if (fr != FR_OK) printf("[fh] cleanup close failed: %u\n", (unsigned)fr);
    }
    fatfs_set_fattime_override(0u);
    if (ok) {
        fh_progress_percent = 100;
        fh_result = 1;
        // Open the microSD list in the folder the file went to.
        if (strcmp(save_dir, "/") == 0) {
            set_root_path();
        } else {
            strcpy(sd_current_path, save_dir);
        }
        refresh_requested = true;
        if (dir_missing) {
            fh_copy_status_prefix("Saved in root: folder gone. Press key.");
        }
    } else {
        FRESULT fr = f_unlink(download.temp_path);
        if (fr != FR_OK && fr != FR_NO_FILE && fr != FR_NO_PATH) {
            printf("[fh] partial file cleanup failed %u: %s\n", (unsigned)fr, download.temp_path);
        }
        printf("[fh] %s\n", fh_wifi_status_text);
        fh_result = 0;
    }
    return ok;
}

static void __not_in_flash_func(fh_build_page_buffer)(void)
{
    memset(page_buffer, 0, FH_RECORD_SIZE * FH_FILES_PER_PAGE);
    uint16_t start = (uint16_t)fh_page_index * FH_FILES_PER_PAGE;
    for (uint16_t row = 0; row < FH_FILES_PER_PAGE; row++)
    {
        uint16_t idx = start + row;
        if (idx >= fh_catalog_count)
            break;
        uint8_t *dst = &page_buffer[row * FH_RECORD_SIZE];
        strncpy((char *)dst, fh_catalog[idx].name, ROM_NAME_MAX);
        dst[FH_RECORD_FLAG_OFFSET] = fh_catalog_message ? FH_RECORD_FLAG_MESSAGE : 0u;
        uint16_t size_kb = fh_catalog[idx].size_kb;
        dst[FH_RECORD_SIZE_OFFSET] = (uint8_t)(size_kb & 0xFFu);
        dst[FH_RECORD_SIZE_OFFSET + 1u] = (uint8_t)((size_kb >> 8) & 0xFFu);
    }
}

static void __not_in_flash_func(fh_copy_status_prefix)(const char *prefix)
{
    uint16_t i = 0;
    while (i + 1u < FH_STATUS_TEXT_SIZE && prefix[i] != '\0')
    {
        fh_wifi_status_text[i] = prefix[i];
        ++i;
    }
    fh_wifi_status_text[i] = '\0';
}

static void __not_in_flash_func(fh_set_offline_status)(void)
{
    fh_copy_status_prefix("Offline");
}

static bool __not_in_flash_func(fh_wifi_wait_byte)(uint8_t *data_out, uint32_t deadline)
{
    while ((int32_t)(time_us_32() - deadline) < 0)
    {
        wifi_service_rx();
        fh_service_msx_reads();
        if (wifi_pop_rx_byte(data_out)) return true;
    }
    return false;
}

// Waits for the ESP-01 UART to fall silent before a query is sent. Leftover
// bytes from a previous transfer are the main reason a status query used to
// desynchronize and report a healthy module as offline.
static void __not_in_flash_func(esp_uart_settle)(void)
{
    uint32_t limit = time_us_32() + ESP_PROBE_QUIET_MAX_US;
    uint32_t quiet = time_us_32() + ESP_PROBE_QUIET_US;
    uint8_t drop;

    wifi_uart_init_once();
    while ((int32_t)(time_us_32() - limit) < 0)
    {
        wifi_service_rx();
        fh_service_msx_reads();
        if (wifi_pop_rx_byte(&drop))
        {
            quiet = time_us_32() + ESP_PROBE_QUIET_US;
            continue;
        }
        if ((int32_t)(time_us_32() - quiet) >= 0) break;
    }
    wifi_hw_rx_drain();
    wifi_reset_fifo();
}

// Reads one framed answer to the 'g' (get access point status) command. The
// reader keeps scanning for a plausible frame until the deadline instead of
// failing on the first mismatched byte, so a late reply from an earlier
// command cannot be mistaken for "no module".
static bool __not_in_flash_func(esp_read_ap_frame)(uint8_t *payload, uint16_t *payload_len,
                                                   uint32_t deadline)
{
    uint8_t data;

    while (fh_wifi_wait_byte(&data, deadline))
    {
        uint8_t size_hi;
        uint8_t size_lo;
        uint16_t size;
        uint16_t keep;
        bool complete = true;

        if (data != 'g') continue;                          // resync on the reply tag
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
        if (data != 0u) continue;                           // not an OK answer
        if (!fh_wifi_wait_byte(&size_hi, deadline)) return false;
        if (!fh_wifi_wait_byte(&size_lo, deadline)) return false;

        size = (uint16_t)(((uint16_t)size_hi << 8) | size_lo);
        if (size < 2u || size > 34u) continue;              // implausible frame

        keep = size;
        if (keep > 33u) keep = 33u;
        for (uint16_t i = 0; i < size; ++i)
        {
            if (!fh_wifi_wait_byte(&data, deadline)) { complete = false; break; }
            if (i < keep) payload[i] = data;
        }
        if (!complete) return false;
        if (payload[0] > ESP_STATION_GOT_IP) continue;      // not a station status byte

        *payload_len = keep;
        return true;
    }
    return false;
}

static bool __not_in_flash_func(fh_wifi_query_ap_status)(uint8_t *payload, uint16_t *payload_len,
                                                         uint32_t timeout_us)
{
    esp_uart_settle();
    uart_putc_raw(WIFI_UART_INSTANCE, 'g');
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();
    return esp_read_ap_frame(payload, payload_len, time_us_32() + timeout_us);
}

// Probes the ESP-01 with retries. Returns true when the module answered at
// all; *online tells whether it is joined to an access point.
static bool __not_in_flash_func(esp_probe_link)(bool *online)
{
    uint32_t connect_deadline = time_us_32() + ESP_CONNECTING_WAIT_US;
    // Once a thorough probe has established that no module is fitted, keep the
    // later checks short so polling the indicator never stalls the MSX.
    uint8_t max_attempts = (esp_link_probed && !esp_link_module_present) ? 1u : ESP_PROBE_ATTEMPTS;
    bool answered = false;

    *online = false;
    esp_link_ssid[0] = '\0';

    for (;;)
    {
        for (uint8_t attempt = 0; attempt < max_attempts; ++attempt)
        {
            uint8_t payload[34];
            uint16_t payload_len = 0;

            if (fh_wifi_query_ap_status(payload, &payload_len, ESP_PROBE_TIMEOUT_US))
            {
                answered = true;
                // STATION_GOT_IP is the only state that means "joined". The
                // SSID that follows is informational: the firmware can return
                // it empty while the link is perfectly up, which the previous
                // check reported as offline.
                if (payload[0] == ESP_STATION_GOT_IP)
                {
                    uint16_t i = 1u;
                    while (i < payload_len && (i - 1u) < (sizeof(esp_link_ssid) - 1u) &&
                           payload[i] != 0u)
                    {
                        esp_link_ssid[i - 1u] = (char)payload[i];
                        ++i;
                    }
                    esp_link_ssid[i - 1u] = '\0';
                    *online = true;
                    return true;
                }
                if (payload[0] != ESP_STATION_CONNECTING) return true;
                break;  // still joining: wait below and probe again
            }
            // A truncated command leaves the ESP-01 receive parser waiting for
            // data; it only falls back to idle after 250 ms, so pause before
            // retrying instead of declaring the module missing.
            if ((attempt + 1u) < max_attempts)
                fh_service_msx_reads_for(ESP_PARSER_RESET_US);
        }

        if (!answered) return false;
        if ((int32_t)(time_us_32() - connect_deadline) >= 0) return true;
        fh_service_msx_reads_for(250000u);
    }
}

// Single link check used by callers that only need a yes/no answer (the Nexus
// tracker include). Returns false when the module did not answer at all.
static bool __not_in_flash_func(fh_wifi_get_ap_connected)(bool *connected)
{
    bool online = false;
    bool answered = esp_probe_link(&online);

    esp_link_store(answered, online);
    *connected = (esp_net_status == NET_STATUS_ONLINE);
    return answered || *connected;
}

static bool __not_in_flash_func(fh_wifi_wait_connected)(uint32_t timeout_us)
{
    uint32_t deadline = time_us_32() + timeout_us;

    for (;;)
    {
        bool online = false;
        bool answered = esp_probe_link(&online);

        esp_link_store(answered, online);
        if (esp_net_status == NET_STATUS_ONLINE) return true;
        if (!answered) return false;  // no module fitted: do not stall the transfer
        if ((int32_t)(time_us_32() - deadline) >= 0) return false;
        fh_copy_status_prefix("Waiting for Wi-Fi...");
        fh_service_msx_reads_for(250000u);
    }
}

// Refreshes the cached ESP-01 link state exposed through CTRL_NET_STATUS.
// Probing is rate limited so the MSX can poll the indicator freely, and the
// back-off is much longer when no module answered at all.
static void __not_in_flash_func(esp_link_refresh)(bool force)
{
    uint32_t ttl = esp_link_module_present ? ESP_CACHE_PRESENT_US : ESP_CACHE_ABSENT_US;
    bool online = false;
    bool answered;

    if (!force && esp_link_probed && (uint32_t)(time_us_32() - esp_link_checked_us) < ttl)
        return;

    answered = esp_probe_link(&online);
    esp_link_store(answered, online);
}

static void __not_in_flash_func(fh_update_wifi_status_text)(void)
{
    esp_link_refresh(false);

    if (esp_net_status != NET_STATUS_ONLINE)
    {
        fh_set_offline_status();
        return;
    }
    if (esp_link_ssid[0] == '\0')
    {
        fh_copy_status_prefix("Connected to network");
        return;
    }

    // Kept short so the text stays clear of the control bytes that share the
    // status window (CTRL_VDP_FREQ / CTRL_NET_STATUS at 0xBFA0).
    {
        const char *prefix = "Connected to ";
        uint16_t out = 0;
        uint16_t i;

        while (out < 31u && prefix[out] != '\0')
        {
            fh_wifi_status_text[out] = prefix[out];
            ++out;
        }
        for (i = 0; out < 31u && esp_link_ssid[i] != '\0'; ++i)
            fh_wifi_status_text[out++] = esp_link_ssid[i];
        fh_wifi_status_text[out] = '\0';
    }
}

static inline void __not_in_flash_func(handle_fh_write)(uint16_t addr, uint8_t data, void *ctx)
{
    bool *exit_requested = (bool *)ctx;

    if (addr == MONITOR_ADDR && data == ROM_SELECT_MENU)
    {
        *exit_requested = true;
        fh_result = 1;
        fh_status = FH_STATUS_READY;
        return;
    }

    if (addr >= FH_QUERY_BASE && addr < (FH_QUERY_BASE + FH_QUERY_SIZE))
    {
        fh_query[addr - FH_QUERY_BASE] = data;
        return;
    }

    if (addr == FH_PAGE)
    {
        fh_page_index = data;
        return;
    }
    if (addr == FH_SELECT_L)
    {
        fh_selected_index = (uint16_t)((fh_selected_index & 0xFF00u) | data);
        return;
    }
    if (addr == FH_SELECT_H)
    {
        fh_selected_index = (uint16_t)((fh_selected_index & 0x00FFu) | ((uint16_t)data << 8));
        return;
    }
    if (addr == FH_CMD)
    {
        fh_status = FH_STATUS_BUSY;
        if (data == FH_CMD_LIST_PAGE || data == FH_CMD_SEARCH)
        {
            if (data == FH_CMD_SEARCH || !fh_catalog_loaded)
            {
                fh_copy_query_from_buffer(fh_active_query, sizeof(fh_active_query));
                if (!fh_fetch_catalog(fh_active_query))
                    fh_set_catalog_message("Offline or File Hunter unavailable");
                else
                {
                    printf("[nexus] File Hunter catalog loaded, invoking tracker\n");
                    fflush(stdout);
                    nexus_tracker_checkin_once();
                    printf("[nexus] tracker call returned\n");
                    fflush(stdout);
                    if (fh_catalog_count == 0u)
                        fh_set_empty_catalog_message();
                }
            }
            fh_build_page_buffer();
            fh_result = fh_catalog_count ? 1u : 0u;
        }
        else if (data == FH_CMD_DOWNLOAD)
        {
            fh_progress_percent = 0;
            fh_result = 0;
            if (!fh_download_selected())
                fh_result = 0u;
        }
        else if (data == FH_CMD_EXIT)
        {
            *exit_requested = true;
            fh_result = 1;
        }
        else if (data == FH_CMD_WIFI_STATUS)
        {
            fh_update_wifi_status_text();
            fh_result = 1;
        }
        fh_status = FH_STATUS_READY;
        return;
    }
}

static int __no_inline_not_in_flash_func(loadrom_filehunter)(void)
{
    msx_pio_bus_init();

    bool exit_requested = false;
    fh_page_index = 0;
    fh_result = 0;
    fh_status = FH_STATUS_READY;
    memset(fh_query, 0, sizeof(fh_query));
    memset(fh_active_query, 0, sizeof(fh_active_query));
    fh_active_type = FH_TYPE_ROM;
    fh_catalog_count = 0;
    fh_catalog_loaded = false;
    fh_set_catalog_message("Retrieving File Hunter ROMs...");
    fh_set_offline_status();
    wifi_uart_init_once();

    while (true)
    {
        wifi_service_rx();

        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
            handle_fh_write(waddr, wdata, &exit_requested);
        }

        if (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            if (exit_requested &&
                !gpio_get(PIN_RD) &&
                ((gpio_get_all() & 0xFFFFu) == 0x0000u))
            {
                return ROM_SELECT_MENU;
            }
            tight_loop_contents();
            continue;
        }

        uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
        bool in_window = false;
        uint8_t data = 0xFFu;

        if (exit_requested && addr == 0x0000u)
        {
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
            return ROM_SELECT_MENU;
        }

        data = fh_read_window_byte(addr, &in_window);

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }

    return ROM_SELECT_MENU;
}

static uint8_t __no_inline_not_in_flash_func(menu_read_byte)(uint16_t addr, bool *in_window)
{
    uint8_t data = 0xFFu;
    *in_window = addr >= 0x4000u && addr <= 0xBFFFu;
    if (!*in_window) return data;

    if (addr >= CTRL_BASE_ADDR && addr <= CTRL_BASE_ADDR + 0x0Fu)
    {
        if (fh_menu_window_active)
        {
            switch (addr)
            {
                case CTRL_COUNT_L: data = (uint8_t)(fh_catalog_count & 0xFFu); break;
                case CTRL_COUNT_H: data = (uint8_t)(fh_catalog_count >> 8); break;
                case CTRL_PAGE: data = fh_page_index; break;
                case CTRL_STATUS: data = fh_status; break;
                case CTRL_CMD: data = ctrl_cmd_state; break;
                case CTRL_MATCH_L: data = (uint8_t)(fh_selected_index & 0xFFu); break;
                case CTRL_MATCH_H: data = (uint8_t)(fh_selected_index >> 8); break;
                case CTRL_MAPPER: data = (uint8_t)(fh_progress_percent & 0xFFu); break;
                case CTRL_ACK: data = (uint8_t)(fh_progress_percent >> 8); break;
                case CTRL_AUDIO: data = fh_result; break;
                case CTRL_WIFI_SUPPORT:
                case CTRL_PSG_EMULATION:
                case CTRL_WAVEGAME_ROM:
                case CTRL_SD_PARTITION:
                case CTRL_SD_BROWSE_PARTITION:
                case CTRL_AUDIO_VOLUME: data = 0; break;
            }
        }
        else
        {
            switch (addr)
            {
                case CTRL_COUNT_L: data = (uint8_t)(total_record_count & 0xFFu); break;
                case CTRL_COUNT_H: data = (uint8_t)(total_record_count >> 8); break;
                case CTRL_PAGE: data = current_page; break;
                case CTRL_STATUS: data = ctrl_status_value; break;
                case CTRL_CMD: data = ctrl_cmd_state; break;
                case CTRL_MATCH_L: data = (uint8_t)(match_index & 0xFFu); break;
                case CTRL_MATCH_H: data = (uint8_t)(match_index >> 8); break;
                case CTRL_MAPPER: data = ctrl_mapper_value; break;
                case CTRL_ACK: data = ctrl_ack_value; break;
                case CTRL_AUDIO: data = ctrl_audio_selection; break;
                case CTRL_WIFI_SUPPORT: data = ctrl_wifi_support; break;
                case CTRL_PSG_EMULATION: data = ctrl_psg_emulation; break;
                case CTRL_WAVEGAME_ROM: data = ctrl_wavegame_rom; break;
                case CTRL_SD_PARTITION: data = ctrl_sd_partition; break;
                case CTRL_SD_BROWSE_PARTITION: data = sd_browse_partition; break;
                case CTRL_AUDIO_VOLUME: data = ctrl_audio_volume; break;
            }
        }
    }
    else if (addr >= MP3_CTRL_BASE && addr <= MP3_CTRL_BASE + 0x0Fu)
    {
        uint16_t elapsed = mp3_get_elapsed_seconds();
        uint16_t total = mp3_get_total_seconds();
        switch (addr)
        {
            case MP3_CTRL_STATUS: data = mp3_get_status(); break;
            case MP3_CTRL_ELAPSED_L: data = (uint8_t)elapsed; break;
            case MP3_CTRL_ELAPSED_H: data = (uint8_t)(elapsed >> 8); break;
            case MP3_CTRL_TOTAL_L: data = (uint8_t)total; break;
            case MP3_CTRL_TOTAL_H: data = (uint8_t)(total >> 8); break;
            case MP3_CTRL_INDEX_L: data = (uint8_t)mp3_selected_index; break;
            case MP3_CTRL_INDEX_H: data = (uint8_t)(mp3_selected_index >> 8); break;
            case MP3_CTRL_MODE: data = mp3_play_mode; break;
        }
    }
    else if (!fh_menu_window_active && addr >= CTRL_SD_PARTITION_INFO_BASE &&
             addr < CTRL_SD_PARTITION_INFO_BASE + CTRL_SD_PARTITION_INFO_SIZE)
        data = ctrl_sd_partition_info[addr - CTRL_SD_PARTITION_INFO_BASE];
    else if (addr >= CTRL_CHIP_ID_BASE && addr < CTRL_CHIP_ID_BASE + CTRL_CHIP_ID_SIZE)
        data = (uint8_t)pico_chip_id[addr - CTRL_CHIP_ID_BASE];
    else if (!fh_menu_window_active && addr == CTRL_VDP_FREQ)
        data = ctrl_vdp_frequency;
    else if (!fh_menu_window_active && addr == CTRL_CPU_MODE)
        data = ctrl_cpu_mode;
    else if (!fh_menu_window_active && addr == CTRL_MEGARAM)
        data = ctrl_megaram;
    else if (addr == CTRL_NET_STATUS)
        data = esp_net_status;
    else if (addr == CTRL_DISK_ACT)
        data = sd_activity_counter;
    else if (!fh_menu_window_active && addr >= CTRL_FLASH_FREE_KB && addr < CTRL_FLASH_FREE_KB + 2u)
        data = (uint8_t)(flash_free_kb >> ((addr - CTRL_FLASH_FREE_KB) * 8u));
    else if (!fh_menu_window_active && addr >= CTRL_FLASH_LARGEST_KB && addr < CTRL_FLASH_LARGEST_KB + 2u)
        data = (uint8_t)(flash_largest_kb >> ((addr - CTRL_FLASH_LARGEST_KB) * 8u));
    else if (fh_menu_window_active && addr >= FH_STATUS_TEXT_BASE && addr < FH_STATUS_TEXT_BASE + FH_STATUS_TEXT_SIZE)
        data = (uint8_t)fh_wifi_status_text[addr - FH_STATUS_TEXT_BASE];
    else if (addr >= DATA_BASE_ADDR && addr < DATA_BASE_ADDR + DATA_BUFFER_SIZE)
        data = page_buffer[addr - DATA_BASE_ADDR];
    else if ((uint32_t)(addr - 0x4000u) < MENU_ROM_SIZE)
        data = rom_sram[addr - 0x4000u];
    return data;
}

//load the MSX Menu ROM into the MSX
int __no_inline_not_in_flash_func(loadrom_msx_menu)(uint32_t offset)
{
    if (!psram_prepare_rom_cache())
    {
        return 0xFFFF;
    }

    //setup the rom_sram buffer for the 32KB ROM
    gpio_init(PIN_WAIT); // Init wait signal pin
    gpio_set_dir(PIN_WAIT, GPIO_OUT); // Set the WAIT signal as output
    gpio_put(PIN_WAIT, 0); // Wait until we are ready to read the ROM
    memset(rom_sram, 0, MENU_ROM_SIZE); // Clear the SRAM buffer
    memcpy(rom_sram, flash_rom + offset, MENU_ROM_SIZE); // Load full 32KB menu ROM
    gpio_set_dir(PIN_WAIT, GPIO_IN); // Lets go!

    flash_store_load_records(); // Read the flash ROM entries from the configuration area
    set_root_path();
    refresh_records_for_current_path();

    // Core 1 is intentionally NOT launched here. Folder navigation,
    // mapper detection, and SD enumeration all run on Core 0 from the
    // menu loop's idle branch, so the SD card has a single owner and
    // Core 1 cannot contend on shared buses. Core 1 is lazy-started
    // by ensure_mp3_core1_started() the first time an MP3 command is
    // dispatched. The cross-core command queue is a small FIFO so
    // SELECT+PLAY (issued ~10 ms apart by the menu) both fit while
    // mp3_init() is still running on Core 1.

    uint16_t rom_index = 0;
    gpio_set_dir_in_masked(0xFF << 16); // Set data bus to input mode
    bool rom_selected = false; // ROM selected flag
    rom_cached_size = MENU_ROM_SIZE;
    msx_pio_bus_init();

    explorer_menu_ctx_t menu_ctx = {0};

    while (true)
    {
        pio_drain_writes(handle_menu_write_explorer, &menu_ctx);

        if (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read)) {
            // PIO idle (SLTSL high).  On MSX1 the BIOS never selects
            // the cartridge at addr 0x0000 after rst 0x00, so detect
            // the reboot on the raw bus via GPIO.
            if (menu_ctx.rom_selected &&
                !gpio_get(PIN_RD) &&
                ((gpio_get_all() & 0xFFFFu) == 0x0000u))
            {
                return menu_ctx.rom_index;
            }
            // Background work runs on Core 0 during MSX bus idle: chunked
            // SD directory refresh, mapper detection, and bridging MP3
            // commands to Core 1 (lazy-launched on first MP3 command).
            core1_bg_work();
            tight_loop_contents();
            continue;
        }

        uint16_t addr = (uint16_t)pio_sm_get_blocking(msx_bus.pio, msx_bus.sm_read);

        pio_drain_writes(handle_menu_write_explorer, &menu_ctx);

        bool in_window = false;

        if (menu_ctx.rom_selected && addr == 0x0000u)
        {
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
            return menu_ctx.rom_index;
        }

        uint8_t data = menu_read_byte(addr, &in_window);
        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
    // Old implementation disabled
    /*
    while (true)
    {
        // Check control signals
        bool sltsl = !(gpio_get(PIN_SLTSL)); // Slot selected (active low)
        bool rd = !(gpio_get(PIN_RD));       // Read cycle (active low)

        uint16_t addr = gpio_get_all() & 0x00FFFF; // Read the address bus
        //uint16_t addr = sio_hw->gpio_in & 0x00FFFF;
        if (sltsl) 
        {
            bool wr = !(gpio_get(PIN_WR));       // Write cycle (active low, not used)

            if (wr && addr >= CTRL_QUERY_BASE && addr < (CTRL_QUERY_BASE + CTRL_QUERY_SIZE))
            {
                    uint8_t value = (gpio_get_all() >> 16) & 0xFF;
                    filter_query[addr - CTRL_QUERY_BASE] = (char)value;
                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == CTRL_CMD)
            {
                    uint8_t cmd = (gpio_get_all() >> 16) & 0xFF;
                    ctrl_cmd_state = cmd;
                    if (cmd == CMD_APPLY_FILTER)
                    {
                        filter_query[CTRL_QUERY_SIZE - 1] = '\0';
                        apply_filter();
                        current_page = 0;
                        build_page_buffer(current_page);
                    }
                    else if (cmd == CMD_FIND_FIRST)
                    {
                        filter_query[CTRL_QUERY_SIZE - 1] = '\0';
                        find_first_match();
                    }
                    else if (cmd == CMD_ENTER_DIR)
                    {
                        process_enter_dir_request();
                        ctrl_cmd_state = CMD_ENTER_DIR;
                    }
                    else if (cmd == CMD_DETECT_MAPPER)
                    {
                        uint16_t index = (uint16_t)((uint8_t)filter_query[0]) |
                                         (uint16_t)(((uint8_t)filter_query[1]) << 8);
                        detect_mapper_index = index;
                        detect_mapper_pending = true;
                        ctrl_mapper_value = 0;
                        ctrl_cmd_state = CMD_DETECT_MAPPER;
                    }
                    else if (cmd == CMD_SET_MAPPER)
                    {
                        uint16_t index = (uint16_t)((uint8_t)filter_query[0]) |
                                         (uint16_t)(((uint8_t)filter_query[1]) << 8);
                        uint8_t mapper = (uint8_t)filter_query[2];
                        ctrl_ack_value = 0;

                        if (index < total_record_count && mapper != 0 && !is_system_mapper(mapper) && mapper <= MAPPER_DESCRIPTION_COUNT) {
                            uint16_t record_index = filtered_indices[index];
                            if (record_index < full_record_count) {
                                ROMRecord *rec = &records[record_index];
                                uint8_t flags = rec->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG | MP3_FLAG);
                                if ((flags & (FOLDER_FLAG | MP3_FLAG)) == 0 && !is_dsk_record(rec)) {
                                    rec->Mapper = (uint8_t)(flags | mapper);
                                    ctrl_ack_value = 1;
                                }
                            }
                        }
                        ctrl_cmd_state = 0;
                    }
                    else if (cmd == CMD_SET_SOURCE)
                    {
                        uint8_t mode = (uint8_t)filter_query[0];
                        if (mode > SOURCE_MODE_SD) {
                            mode = SOURCE_MODE_ALL;
                        }
                        cancel_refresh_work();
                        browse_source_mode = mode;
                        sd_current_path[0] = '/';
                        sd_current_path[1] = '\0';
                        memset(filter_query, 0, sizeof(filter_query));
                        refresh_requested = true;
                        ctrl_cmd_state = 0;
                    }
                    else if (cmd == CMD_PREPARE_QUICK_RUN)
                    {
                        process_prepare_quick_run_request();
                        ctrl_cmd_state = 0;
                    }
                    else if (cmd == CMD_DELETE_SD_FILE)
                    {
                        process_delete_sd_file_request();
                    }
                    if (cmd != CMD_ENTER_DIR && cmd != CMD_DETECT_MAPPER && cmd != CMD_DELETE_SD_FILE) {
                        ctrl_cmd_state = 0;
                    }
                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == MP3_CTRL_INDEX_L)
            {
                    uint8_t value = (gpio_get_all() >> 16) & 0xFF;
                    mp3_selected_index = (uint16_t)((mp3_selected_index & 0xFF00u) | value);
                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == MP3_CTRL_INDEX_H)
            {
                    uint8_t value = (gpio_get_all() >> 16) & 0xFF;
                    mp3_selected_index = (uint16_t)((mp3_selected_index & 0x00FFu) | ((uint16_t)value << 8));
                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == MP3_CTRL_CMD)
            {
                    uint8_t cmd = (gpio_get_all() >> 16) & 0xFF;

                    if (cmd == MP3_CMD_SELECT)
                    {
                        if (mp3_selected_index < total_record_count)
                        {
                            mp3_pending_index = mp3_selected_index;
                            mp3_pending_select = true;
                        }
                    }
                    else if (cmd == MP3_CMD_PLAY || cmd == MP3_CMD_STOP ||
                             cmd == MP3_CMD_PAUSE || cmd == MP3_CMD_RESUME ||
                             cmd == MP3_CMD_TOGGLE_MUTE || cmd == MP3_CMD_NEXT ||
                             cmd == MP3_CMD_PREVIOUS)
                    {
                        mp3_pending_cmd = cmd;
                    }

                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == CTRL_PAGE)
            {
                    uint8_t page = (gpio_get_all() >> 16) & 0xFF;
                    if (page != current_page)
                    {
                        current_page = page;
                        build_page_buffer(current_page);
                    }
                    while (!(gpio_get(PIN_WR))) { // Wait until the write cycle completes (WR goes high)
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16); // Set data bus to input mode
            }

            if (wr && addr == MONITOR_ADDR) // Monitor ROM address to select the ROM
            {   
                    uint8_t selected_index = (gpio_get_all() >> 16) & 0xFF;
                    if (selected_index < total_record_count) {
                        rom_index = filtered_indices[selected_index];
                    } else {
                        rom_index = 0;
                    }
                    while (!(gpio_get(PIN_WR))) { // Wait until the write cycle completes (WR goes high){
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16); // Set data bus to input mode
                    rom_selected = true;    // ROM selected
            }

            if (addr >= 0x4000 && addr <= 0xBFFF) // Check if the address is within the ROM range
            {   
                if (rd)
                {
                    if (addr >= CTRL_BASE_ADDR && addr <= (CTRL_BASE_ADDR + 0x0F))
                    {
                        uint8_t ctrl_value = 0xFF;
                        switch (addr)
                        {
                            case CTRL_COUNT_L:
                                ctrl_value = (uint8_t)(total_record_count & 0xFFu);
                                break;
                            case CTRL_COUNT_H:
                                ctrl_value = (uint8_t)((total_record_count >> 8) & 0xFFu);
                                break;
                            case CTRL_PAGE:
                                ctrl_value = current_page;
                                break;
                            case CTRL_STATUS:
                                ctrl_value = ctrl_status_value;
                                break;
                            case CTRL_CMD:
                                ctrl_value = ctrl_cmd_state;
                                break;
                            case CTRL_MATCH_L:
                                ctrl_value = (uint8_t)(match_index & 0xFFu);
                                break;
                            case CTRL_MATCH_H:
                                ctrl_value = (uint8_t)((match_index >> 8) & 0xFFu);
                                break;
                            case CTRL_MAPPER:
                                ctrl_value = ctrl_mapper_value;
                                break;
                            case CTRL_ACK:
                                ctrl_value = ctrl_ack_value;
                                break;
                        }
                        gpio_set_dir_out_masked(0xFF << 16); // Set data bus to output mode
                        gpio_put_masked(0xFF0000, (uint32_t)ctrl_value << 16);
                        while (!(gpio_get(PIN_RD))) {
                            tight_loop_contents();
                        }
                        gpio_set_dir_in_masked(0xFF << 16);
                        continue;
                    }

                    if (addr >= MP3_CTRL_BASE && addr <= (MP3_CTRL_BASE + 0x0F))
                    {
                        uint8_t ctrl_value = 0xFF;
                        uint16_t elapsed = mp3_get_elapsed_seconds();
                        uint16_t total = mp3_get_total_seconds();

                        switch (addr)
                        {
                            case MP3_CTRL_STATUS:
                                ctrl_value = mp3_get_status();
                                break;
                            case MP3_CTRL_ELAPSED_L:
                                ctrl_value = (uint8_t)(elapsed & 0xFFu);
                                break;
                            case MP3_CTRL_ELAPSED_H:
                                ctrl_value = (uint8_t)((elapsed >> 8) & 0xFFu);
                                break;
                            case MP3_CTRL_TOTAL_L:
                                ctrl_value = (uint8_t)(total & 0xFFu);
                                break;
                            case MP3_CTRL_TOTAL_H:
                                ctrl_value = (uint8_t)((total >> 8) & 0xFFu);
                                break;
                            case MP3_CTRL_INDEX_L:
                                ctrl_value = (uint8_t)(mp3_selected_index & 0xFFu);
                                break;
                            case MP3_CTRL_INDEX_H:
                                ctrl_value = (uint8_t)((mp3_selected_index >> 8) & 0xFFu);
                                break;
                        }
                        gpio_set_dir_out_masked(0xFF << 16);
                        gpio_put_masked(0xFF0000, (uint32_t)ctrl_value << 16);
                        while (!(gpio_get(PIN_RD))) {
                            tight_loop_contents();
                        }
                        gpio_set_dir_in_masked(0xFF << 16);
                        continue;
                    }

                    gpio_set_dir_out_masked(0xFF << 16); // Set data bus to output mode
                    uint8_t data;
                    if (addr >= DATA_BASE_ADDR && addr < (DATA_BASE_ADDR + DATA_BUFFER_SIZE)) {
                        data = page_buffer[addr - DATA_BASE_ADDR];
                    } else {
                        uint32_t rom_addr = (uint32_t)(addr - 0x4000); // Offset within 32KB menu ROM
                        data = rom_sram[rom_addr];
                    }
                    gpio_put_masked(0xFF0000, (uint32_t)data << 16); // Write the data to the data bus
                    while (!(gpio_get(PIN_RD))) { // Wait until the read cycle completes (RD goes high)
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16); // Set data bus to input mode
                }
            } 
        }

        if (rd && addr == 0x0000 && rom_selected)   // lets return the rom_index and load the selected ROM
        {
            return rom_index;
        }
    }
    */
}

// loadrom_plain32 - Load a simple 32KB (or less) ROM into the MSX directly from the pico flash
// 32KB ROMS have two pages of 16Kb each in the following areas:
// 0x4000-0x7FFF and 0x8000-0xBFFF
// AB is on 0x0000, 0x0001
// 16KB ROMS have only one page in the 0x4000-0x7FFF area
// AB is on 0x0000, 0x0001
void __no_inline_not_in_flash_func(loadrom_plain32)(uint32_t offset, bool cache_enable)
{
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 32768u, &rom_base, &available_length);

    msx_pio_bus_init();

    while (true)
    {
        wavegame_service_io();
        uint16_t addr = wavegame_get_read_addr();
        wavegame_service_io();

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint32_t rel = addr - 0x4000u;
            if (available_length == 0u || rel < available_length)
                data = read_rom_byte(rom_base, rel);
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// loadrom_linear48 - Load a simple 48KB Linear0 ROM into the MSX directly from the pico flash
// Those ROMs have three pages of 16Kb each in the following areas:
// 0x0000-0x3FFF, 0x4000-0x7FFF and 0x8000-0xBFFF
// AB is on 0x4000, 0x4001
void __no_inline_not_in_flash_func(loadrom_linear48)(uint32_t offset, bool cache_enable)
{
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 49152u, &rom_base, &available_length);

    msx_pio_bus_init();

    while (true)
    {
        wavegame_service_io();
        uint16_t addr = wavegame_get_read_addr();
        wavegame_service_io();

        bool in_window = (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;
        if (in_window && (available_length == 0u || addr < available_length))
            data = read_rom_byte(rom_base, addr);

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// loadrom_konamiscc - Load a any Konami SCC ROM into the MSX directly from the pico flash
// The KonamiSCC ROMs are divided into 8KB segments, managed by a memory mapper that allows dynamic switching of these segments 
// into the MSX's address space. Since the size of the mapper is 8Kb, the memory banks are:
// Bank 1: 4000h - 5FFFh , Bank 2: 6000h - 7FFFh, Bank 3: 8000h - 9FFFh, Bank 4: A000h - BFFFh
// And the address to change banks are:
// Bank 1: 5000h - 57FFh (5000h used), Bank 2: 7000h - 77FFh (7000h used), Bank 3: 9000h - 97FFh (9000h used), Bank 4: B000h - B7FFh (B000h used)
// AB is on 0x0000, 0x0001
void __no_inline_not_in_flash_func(loadrom_konamiscc)(uint32_t offset, bool cache_enable)
{
    uint8_t bank_registers[4] = {0, 1, 2, 3};
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);

    msx_pio_bus_init();
    banked8_loop(rom_base, available_length, bank_registers, handle_konamiscc_write);
}

// -----------------------------------------------------------------------
// Core 1 audio entry: generates SCC samples and pushes to I2S
// -----------------------------------------------------------------------
#if EXPLORER_AUDIO_TRACE
// Printed alongside a trigger dump so the register state that is actually
// producing sound can be compared against the write sequence that led to it.
static void audio_trace_dump_state(void)
{
    printf("[atrace] PSG mirror: ready=%u core1_io=%u selected_reg=%u\r\n",
           (unsigned)main_psg_ready, (unsigned)main_psg_core1_services_io,
           (unsigned)atrace_psg_sel);
    printf("[atrace] PSG regs:");
    for (uint8_t r = 0; r < 16u; r++)
        printf(" %02X", main_psg_instance.reg[r]);
    printf("\r\n[atrace] PSG mixer=%02X volA=%02X volB=%02X volC=%02X noise=%02X envShape=%02X\r\n",
           main_psg_instance.reg[7], main_psg_instance.reg[8], main_psg_instance.reg[9],
           main_psg_instance.reg[10], main_psg_instance.reg[6], main_psg_instance.reg[13]);
    printf("[atrace] SCC: active=%lu mode=%lu type=%lu base=%04lX chEnable=%02X\r\n",
           (unsigned long)scc_instance.active, (unsigned long)scc_instance.mode,
           (unsigned long)scc_instance.type, (unsigned long)scc_instance.base_adr,
           (unsigned)scc_instance.ch_enable);
    printf("[atrace] SCC freq/vol:");
    for (int ch = 0; ch < 5; ch++)
        printf(" ch%d=%03lX/%lu", ch, (unsigned long)scc_instance.freq[ch],
               (unsigned long)scc_instance.volume[ch]);
    printf("\r\n");
    fflush(stdout);
}
#endif

static void __no_inline_not_in_flash_func(core1_scc_audio)(void)
{
    while (true)
    {
        struct audio_buffer *buffer = NULL;
        while (!buffer)
        {
            main_psg_service_io();
            buffer = take_audio_buffer(scc_audio_pool, false);
            if (!buffer)
                tight_loop_contents();
        }
        int16_t *samples = (int16_t *)buffer->buffer->bytes;
        for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
        {
            main_psg_service_io();
            int32_t scc_out = scc_apply_gain(SCC_calc(&scc_instance));
            int16_t s = apply_audio_volume(soft_limit_i16(scc_out + main_psg_calc_sample()));
            samples[i * 2]     = s;  // left
            samples[i * 2 + 1] = s;  // right
        }
        buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
        give_audio_buffer(scc_audio_pool, buffer);
        audio_trace_service();
    }
}

// -----------------------------------------------------------------------
// I2S audio initialisation for SCC emulation
// -----------------------------------------------------------------------
static void i2s_audio_init_scc(void)
{
    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        scc_audio_pool = handoff_pool;
        scc_audio_started = true;
        return;
    }

    static audio_format_t scc_audio_format = {
        .sample_freq = SCC_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    static struct audio_buffer_format scc_producer_format = {
        .format = &scc_audio_format,
        .sample_stride = 4,
    };

    scc_audio_pool = audio_new_producer_pool(&scc_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    // Find a free DMA channel (SD SPI driver claims channels at init)
    int scc_dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            scc_dma_channel = ch;
            break;
        }
    }
    if (scc_dma_channel < 0) {
        scc_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config scc_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        // Audio I2S lives on PIO1 SM2 so it never collides with the MSX
        // memory bus PIO programs (pio0 SM0/SM1) or the I/O bus
        // responder (pio2 SM0/SM1).
        .pio_sm = 2,
    };
    scc_i2s_config.dma_channel = (uint)scc_dma_channel;

    audio_i2s_setup(&scc_audio_format, &scc_i2s_config);
    audio_i2s_connect(scc_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    scc_audio_started = true;
}

static void scc_audio_init_for_type(uint32_t scc_type)
{
    scc_audio_started = false;
    scc_audio_pool = NULL;
    memset(&scc_instance, 0, sizeof(SCC));
    scc_instance.clk  = SCC_CLOCK;
    scc_instance.rate = SCC_SAMPLE_RATE;
    SCC_set_quality(&scc_instance, 1);
    scc_instance.type = scc_type;
    SCC_reset(&scc_instance);
}

static inline void __not_in_flash_func(scc_audio_service_buffer)(void)
{
    if (!scc_audio_started || !scc_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(scc_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        main_psg_service_io();
        int32_t scc_out = scc_apply_gain(SCC_calc(&scc_instance));
        int16_t sample = apply_audio_volume(soft_limit_i16(scc_out + main_psg_calc_sample()));
        samples[i * 2] = sample;
        samples[i * 2 + 1] = sample;
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(scc_audio_pool, buffer);
    audio_trace_service();
}

// -----------------------------------------------------------------------
// Konami SCC mapper with SCC sound emulation via I2S
// -----------------------------------------------------------------------

// Bank switching + SCC register writes for loadrom_konamiscc_scc().
// ctx points at the 4-entry bank register array.
static inline void __not_in_flash_func(handle_konamiscc_scc_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint8_t *regs = (uint8_t *)ctx;

    if      (addr >= 0x5000u && addr <= 0x57FFu) regs[0] = data;
    else if (addr >= 0x7000u && addr <= 0x77FFu) regs[1] = data;
    else if (addr >= 0x9000u && addr <= 0x97FFu) regs[2] = data;
    else if (addr >= 0xB000u && addr <= 0xB7FFu) regs[3] = data;

    // Forward to SCC emulator (handles enable + register writes)
    SCC_write(&scc_instance, addr, data);
}

void __no_inline_not_in_flash_func(loadrom_konamiscc_scc)(uint32_t offset, bool cache_enable, uint32_t scc_type)
{
    uint8_t bank_registers[4] = {0, 1, 2, 3};
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);

    // Hold WAIT to freeze Z80 during audio subsystem initialization,
    // preventing BIOS from scanning the slot before we are ready.
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    // Initialise SCC emulator (static allocation, no malloc)
    scc_audio_init_for_type(scc_type);

    // Start I2S audio subsystem, then launch audio on core 1
    i2s_audio_init_scc();
    multicore_launch_core1(core1_scc_audio);

    msx_pio_bus_init();

    while (true)
    {
        // --- wait for a read, draining bank/SCC writes while idle ---
        uint16_t addr = pio_get_read_draining_writes(handle_konamiscc_scc_write, bank_registers);

        // drain writes that arrived while waiting
        pio_drain_writes_only(handle_konamiscc_scc_write, bank_registers);

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            // Check if address falls in active SCC register read region.
            bool is_scc_read = false;
            if (scc_instance.active)
            {
                uint32_t scc_reg_start = scc_instance.base_adr + 0x800u;
                if (addr >= scc_reg_start && addr <= (scc_reg_start + 0xFFu))
                    is_scc_read = true;
            }
            // SCC+ mode register at 0xBFFE-0xBFFF
            if (scc_type == SCC_ENHANCED && (addr & 0xFFFEu) == 0xBFFEu)
                is_scc_read = true;

            if (is_scc_read)
            {
                data = (uint8_t)SCC_read(&scc_instance, addr);
            }
            else
            {
                uint32_t rel = ((uint32_t)bank_registers[(addr - 0x4000u) >> 13] * 0x2000u)
                             + (addr & 0x1FFFu);
                if (available_length == 0u || rel < available_length)
                    data = read_rom_byte(rom_base, rel);
            }
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// loadrom_konami - Load a Konami (without SCC) ROM into the MSX directly from the pico flash
// The Konami (without SCC) ROM is divided into 8KB segments, managed by a memory mapper that allows dynamic switching of these segments into the MSX's address space
// Since the size of the mapper is 8Kb, the memory banks are:
//  Bank 1: 4000h - 5FFFh, Bank 2: 6000h - 7FFFh, Bank 3: 8000h - 9FFFh, Bank 4: A000h - BFFFh
// And the addresses to change banks are:
//	Bank 1: <none>, Bank 2: 6000h - 67FFh (6000h used), Bank 3: 8000h - 87FFh (8000h used), Bank 4: A000h - A7FFh (A000h used)
// AB is on 0x0000, 0x0001
void __no_inline_not_in_flash_func(loadrom_konami)(uint32_t offset, bool cache_enable)
{
    uint8_t bank_registers[4] = {0, 1, 2, 3};
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);

    msx_pio_bus_init();
    banked8_loop(rom_base, available_length, bank_registers, handle_konami_write);
}

// loadrom_ascii8 - Load an ASCII8 ROM into the MSX directly from the pico flash
// The ASCII8 ROM is divided into 8KB segments, managed by a memory mapper that allows dynamic switching of these segments into the MSX's address space
// Since the size of the mapper is 8Kb, the memory banks are:
// Bank 1: 4000h - 5FFFh , Bank 2: 6000h - 7FFFh, Bank 3: 8000h - 9FFFh, Bank 4: A000h - BFFFh
// And the address to change banks are:
// Bank 1: 6000h - 67FFh (6000h used), Bank 2: 6800h - 6FFFh (6800h used), Bank 3: 7000h - 77FFh (7000h used), Bank 4: 7800h - 7FFFh (7800h used)
// AB is on 0x0000, 0x0001
void __no_inline_not_in_flash_func(loadrom_ascii8)(uint32_t offset, bool cache_enable)
{
    // openMSX RomAscii8kB::reset() maps all four switchable 8 KB windows
    // (0x4000-0xBFFF) to block 0 at startup, not to a 0,1,2,3 linear layout.
    uint8_t bank_registers[4] = {0, 0, 0, 0};
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);

    msx_pio_bus_init();
    banked8_loop(rom_base, available_length, bank_registers, handle_ascii8_write);
}

// loadrom_ascii16 - Load an ASCII16 ROM into the MSX directly from the pico flash
// The ASCII16 ROM is divided into 16KB segments, managed by a memory mapper that allows dynamic switching of these segments into the MSX's address space
// Since the size of the mapper is 16Kb, the memory banks are:
// Bank 1: 4000h - 7FFFh , Bank 2: 8000h - BFFFh
// And the address to change banks are:
// Bank 1: 6000h - 67FFh (6000h used), Bank 2: 7000h - 77FFh (7000h and 77FFh used)
void __no_inline_not_in_flash_func(loadrom_ascii16)(uint32_t offset, bool cache_enable)
{
    uint8_t bank_registers[2] = {0, 1};
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);

    msx_pio_bus_init();

    bank8_ctx_t ctx = { .bank_regs = bank_registers };

    // openMSX-style block handling for non power-of-two 16 KB ROMs.
    uint32_t nrBlocks  = (available_length != 0u) ? ((available_length + 0x3FFFu) >> 14) : 0u;
    uint32_t blockMask = (nrBlocks != 0u) ? (nrBlocks - 1u) : 0u;

    while (true)
    {
        uint16_t addr = wavegame_active
            ? pio_get_read_serving_wavegame(handle_ascii16_write, &ctx)
            : pio_get_read_draining_writes(handle_ascii16_write, &ctx);

        pio_drain_writes(handle_ascii16_write, &ctx);

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint8_t bank = (addr >> 15) & 1;
            uint32_t block = bank_registers[bank];
            if (nrBlocks != 0u && block >= nrBlocks)
                block &= blockMask;
            uint32_t rel = (block << 14) | (addr & 0x3FFFu);
            if (available_length == 0u || rel < available_length)
                data = read_rom_byte(rom_base, rel);
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}


// loadrom_neo8 - Load an NEO8 ROM into the MSX directly from the pico flash
// The NEO8 ROM is divided into 8KB segments, managed by a memory mapper that allows dynamic switching of these segments into the MSX's address space
// Size of a segment: 8 KB
// Segment switching addresses:
// Bank 0: 0000h~1FFFh, Bank 1: 2000h~3FFFh, Bank 2: 4000h~5FFFh, Bank 3: 6000h~7FFFh, Bank 4: 8000h~9FFFh, Bank 5: A000h~BFFFh
// Switching address: 
// 5000h (mirror at 1000h, 9000h and D000h), 
// 5800h (mirror at 1800h, 9800h and D800h), 
// 6000h (mirror at 2000h, A000h and E000h), 
// 6800h (mirror at 2800h, A800h and E800h), 
// 7000h (mirror at 3000h, B000h and F000h), 
// 7800h (mirror at 3800h, B800h and F800h)
void __no_inline_not_in_flash_func(loadrom_neo8)(uint32_t offset)
{
    uint16_t bank_registers[6] = {0};
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, false, 0u, &rom_base, &available_length);

    msx_pio_bus_init();

    bank16_ctx_t ctx = { .bank_regs = bank_registers };

    while (true)
    {
        uint16_t addr = pio_get_read_draining_writes(handle_neo8_write, &ctx);

        pio_drain_writes_only(handle_neo8_write, &ctx);

        bool in_window = (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint8_t bank_index = addr >> 13;
            if (bank_index < 6u)
            {
                uint32_t segment = bank_registers[bank_index] & 0x0FFFu;
                uint32_t rel = (segment << 13) + (addr & 0x1FFFu);
                if (available_length == 0u || rel < available_length)
                    data = read_rom_byte(rom_base, rel);
            }
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// loadrom_neo16 - Load an NEO16 ROM into the MSX directly from the pico flash
// The NEO16 ROM is divided into 16KB segments, managed by a memory mapper that allows dynamic switching of these segments into the MSX's address space
// Size of a segment: 16 KB
// Segment switching addresses:
// Bank 0: 0000h~3FFFh, Bank 1: 4000h~7FFFh, Bank 2: 8000h~BFFFh
// Switching address:
// 5000h (mirror at 1000h, 9000h and D000h),
// 6000h (mirror at 2000h, A000h and E000h),
// 7000h (mirror at 3000h, B000h and F000h)
void __no_inline_not_in_flash_func(loadrom_neo16)(uint32_t offset)
{
    uint16_t bank_registers[3] = {0};
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, false, 0u, &rom_base, &available_length);

    msx_pio_bus_init();

    bank16_ctx_t ctx = { .bank_regs = bank_registers };

    while (true)
    {
        uint16_t addr = pio_get_read_draining_writes(handle_neo16_write, &ctx);

        pio_drain_writes_only(handle_neo16_write, &ctx);

        bool in_window = (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint8_t bank_index = addr >> 14;
            if (bank_index < 3u)
            {
                uint32_t segment = bank_registers[bank_index] & 0x0FFFu;
                uint32_t rel = (segment << 14) + (addr & 0x3FFFu);
                if (available_length == 0u || rel < available_length)
                    data = read_rom_byte(rom_base, rel);
            }
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

void __not_in_flash_func(service_system_audio)(void)
{
    system_audio_service_core1();
}

void __no_inline_not_in_flash_func(loadrom_sunrise)(uint32_t offset, bool cache_enable)
{
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    sunrise_usb_set_ide_ctx(&ide);
    multicore_launch_core1(sunrise_usb_task);

    system_audio_init_for_sunrise(true);

    msx_pio_bus_init();

    sunrise_ctx_t ctx = { .ide = &ide };

    while (true)
    {
        uint16_t addr;
        while (true)
        {
            pio_drain_writes(handle_sunrise_write, &ctx);
            if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                break;
            }
        }

        pio_drain_writes(handle_sunrise_write, &ctx);

        bool in_window = (addr >= 0x4000u) && (addr <= 0x7FFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint8_t ide_data;
            if (sunrise_ide_handle_read(&ide, addr, &ide_data))
            {
                data = ide_data;
            }
            else
            {
                uint8_t seg = ide.segment;
                uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                if (available_length == 0u || rel < available_length)
                    data = read_rom_byte(rom_base, rel);
            }
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// Plain Nextor Sunrise IDE loader shared by the microSD partition and .DSK
// image backends; only the Core 1 storage task differs.
static void __no_inline_not_in_flash_func(loadrom_sunrise_storage)(uint32_t offset, bool cache_enable,
                                                                  void (*core1_task)(void),
                                                                  void (*attach_ctx)(sunrise_ide_t *ide))
{
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);
    multicore_launch_core1(core1_task);

    system_audio_init_for_sunrise(true);

    msx_pio_bus_init();

    sunrise_ctx_t ctx = { .ide = &ide };

    while (true)
    {
        uint16_t addr;
        while (true)
        {
            pio_drain_writes(handle_sunrise_write, &ctx);
            if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                break;
            }
        }

        pio_drain_writes(handle_sunrise_write, &ctx);

        bool in_window = (addr >= 0x4000u) && (addr <= 0x7FFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint8_t ide_data;
            if (sunrise_ide_handle_read(&ide, addr, &ide_data))
            {
                data = ide_data;
            }
            else
            {
                uint8_t seg = ide.segment;
                uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                if (available_length == 0u || rel < available_length)
                    data = read_rom_byte(rom_base, rel);
            }
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

void loadrom_sunrise_sd(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_storage(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx);
}

// Boots a .DSK image: the hidden Nextor Sunrise IDE kernel is served from
// flash (offset) while Core 1 exposes the PSRAM-staged image as the IDE disk.
void loadrom_sunrise_dsk(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_storage(offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx);
}

// Nextor Sunrise + 1MB PSRAM mapper loader shared by the microSD partition and
// .DSK image backends; only the Core 1 storage task differs.
typedef struct {
    sunrise_ide_t *ide;
    uint8_t mapper_reg[4];
    uint8_t subslot_reg;
} sunrise_mapper_bus_t;

// Nextor in subslot 0, 1MB mapper in subslot 1. Out of line: it runs twice
// per loop iteration and SRAM has little headroom.
static void __no_inline_not_in_flash_func(sunrise_mapper_drain_writes)(sunrise_mapper_bus_t *bus)
{
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_write(&addr, &data))
    {
        if (addr == 0xFFFFu)
        {
            bus->subslot_reg = data;
            continue;
        }
        uint8_t page = addr >> 14;
        uint8_t subslot = (bus->subslot_reg >> (page * 2)) & 0x03u;
        if (subslot == 0u)
        {
            if (addr >= 0x4000u && addr <= 0x7FFFu)
                sunrise_ide_handle_write(bus->ide, addr, data);
        }
        else if (subslot == 1u)
        {
            uint32_t offset = ((uint32_t)mapper_page_from_reg(bus->mapper_reg[page]) << 14) |
                              (addr & 0x3FFFu);
            mapper_write_byte(offset, data);
        }
    }
}

// Nextor Sunrise + 1MB mapper loader shared by the USB, microSD partition and
// .DSK backends; only the Core 1 storage task differs.
static void __no_inline_not_in_flash_func(loadrom_sunrise_mapper_storage)(uint32_t offset, bool cache_enable,
                                                                         void (*core1_task)(void),
                                                                         void (*attach_ctx)(sunrise_ide_t *ide))
{
    static const uint8_t bootstrap_rom[] = {
        0x41, 0x42, 0x0A, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xF3, 0xDB, 0xF4, 0xF6, 0x80, 0xD3, 0xF4, 0xC7
    };

    msx_pio_bus_init();

    bool restart_detected = false;
    bool init_called = false;

    while (!restart_detected)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            if (init_called && addr == 0x0000u)
            {
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
                restart_detected = true;
            }
            else
            {
                if (addr >= 0x400Au && addr <= 0x4011u) init_called = true;
                bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu);
                uint8_t data = 0xFFu;
                if (in_window)
                {
                    uint32_t rel = addr - 0x4000u;
                    if (rel < sizeof(bootstrap_rom)) data = bootstrap_rom[rel];
                }
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            }
        }
        else if (init_called && !gpio_get(PIN_RD) && ((gpio_get_all() & 0xFFFFu) == 0x0000u))
        {
            restart_detected = true;
        }
    }

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_sunrise_mapper_rom_source(offset, cache_enable, &rom_base, &available_length);

    // Bring up PSRAM and pre-fill the 1MB mapper region BEFORE launching
    // Core 1. psram_init() runs an interrupts-disabled QMI direct-mode
    // sequence and the subsequent 1MB fill saturates QMI/XIP traffic; if
    // Core 1's SD initialisation runs concurrently from XIP, SPI timing
    // is disrupted and `disk_initialize` fails ("Master device: not
    // found").
    if (!psram_prepare_mapper_region())
    {
        while (true) { tight_loop_contents(); }
    }

    mapper_fill_ff();

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);

    sunrise_mapper_bus_t bus = {
        .ide = &ide,
        .mapper_reg = { 3, 2, 1, 0 },
        .subslot_reg = 0x10u,
    };

    // Audio (PSG Mirror) is set up before the shared storage/audio Core 1
    // task starts, as in the C2, MegaRAM, FM-PAC and SCC loaders.
    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    multicore_launch_core1(core1_task);
    msx_pio_bus_init();

    while (true)
    {
        sunrise_mapper_drain_writes(&bus);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (port >= 0xFCu && port <= 0xFFu)
                bus.mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
        }

        while (pio_try_get_io_read(&io_addr))
        {
            uint8_t port = io_addr & 0xFFu;
            bool in_window = false;
            uint8_t data = 0xFFu;
            if (system_audio_handle_io_read(port, &data))
            {
                in_window = true;
            }
            else if (port >= 0xFCu && port <= 0xFFu)
            {
                in_window = true;
                data = (uint8_t)(0xC0u | (bus.mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read. Writes captured since the top-of-loop
            // drain (ENASLT at FFFFh, Nextor segment, mapper RAM) must be
            // applied first, or the read is answered from a stale subslot or
            // stale RAM and the MSX eventually runs garbage and freezes.
            sunrise_mapper_drain_writes(&bus);
            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~bus.subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (bus.subslot_reg >> (page * 2)) & 0x03u;
                if (active_subslot == 0)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        uint8_t ide_data;
                        if (sunrise_ide_handle_read(&ide, addr, &ide_data))
                            data = ide_data;
                        else
                        {
                            uint8_t seg = ide.segment;
                            uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                            if (available_length == 0u || rel < available_length)
                                data = read_rom_byte(rom_base, rel);
                        }
                    }
                }
                else if (active_subslot == 1)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(bus.mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

void __no_inline_not_in_flash_func(loadrom_sunrise_mapper)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_mapper_storage(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx);
}

void loadrom_sunrise_mapper_sd(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_mapper_storage(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx);
}

// Boots a .DSK image with Nextor plus the 1MB PSRAM mapper, for machines
// (such as 64KB MSX2+) where plain Nextor leaves the game too little RAM.
void loadrom_sunrise_mapper_dsk(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_mapper_storage(offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx);
}

typedef void (*sunrise_backend_task_fn_t)(void);
typedef void (*sunrise_backend_attach_fn_t)(sunrise_ide_t *ide);

static inline void __not_in_flash_func(c2_handle_memory_write)(
    c2_state_t *c2,
    sunrise_ide_t *ide,
    uint8_t mapper_reg[4],
    uint8_t *subslot_reg,
    bool external_scc_audio,
    bool sfg_audio,
    uint16_t waddr,
    uint8_t wdata)
{
    if (waddr == 0xFFFFu)
    {
        *subslot_reg = wdata;
        return;
    }

    uint8_t page = (waddr >> 14) & 0x03u;
    uint8_t active_subslot = (*subslot_reg >> (page * 2)) & 0x03u;

    if (active_subslot == 1u)
    {
        if (waddr >= 0x4000u && waddr <= 0x7FFFu)
            sunrise_ide_handle_write(ide, waddr, wdata);
    }
    else if (active_subslot == 0u)
    {
        if (c2_addr_is_regwin(c2, waddr))
        {
            c2_reg_write(c2, waddr, wdata);
        }
        else
        {
            // The external SCC/SCC+ lives only in subslot 3; C2 RAM/flash must
            // never alias it, or C2 RAM would look (and read back) like an SCC.
            c2_bank_switch_write(c2, waddr, wdata);

            uint8_t bank_idx;
            uint32_t linear;
            if (c2_decode_addr(c2, waddr, &bank_idx, &linear))
            {
                bool is_ram = c2_bank_is_ram(c2, bank_idx);
                bool is_we = c2_bank_is_we(c2, bank_idx);
                if (is_ram && is_we)
                {
                    if (linear < c2->ram_size)
                    {
                        c2->ram_ptr[linear] = wdata;
                        if (linear + 1u > c2->max_written) c2->max_written = linear + 1u;
                    }
                }
                else if (is_we && !is_ram)
                {
                    c2_flash_cmd_write(c2, waddr, wdata);
                }
            }
        }
    }
    else if (active_subslot == 2u)
    {
        uint8_t mapper_page = mapper_page_from_reg(mapper_reg[page]);
        uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (waddr & 0x3FFFu);
        mapper_write_byte(mapper_offset, wdata);
    }
    else if (active_subslot == 3u)
    {
        if (external_scc_audio)
            SCC_write(&scc_instance, waddr, wdata);
        else if (sfg_audio)
            bios_slot_write(waddr, wdata);
        else if (system_audio_profile == SYSTEM_AUDIO_PROFILE_MSX_MUSIC)
            fmpac_handle_write(&system_fmpac, waddr, wdata);
    }
}

static void __no_inline_not_in_flash_func(loadrom_c2_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx)
{
    static const uint8_t bootstrap_rom[] = {
        0x41, 0x42, 0x0A, 0x40, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xF3, 0xDB, 0xF4, 0xF6, 0x80, 0xD3,
        0xF4, 0xC7
    };

    msx_pio_bus_init();

    bool restart_detected = false;
    bool init_called = false;

    while (!restart_detected)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata)) { }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            if (init_called && addr == 0x0000u)
            {
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
                restart_detected = true;
            }
            else
            {
                if (addr >= 0x400Au && addr <= 0x4011u) init_called = true;
                bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu);
                uint8_t data = 0xFFu;
                if (in_window)
                {
                    uint32_t rel = addr - 0x4000u;
                    if (rel < sizeof(bootstrap_rom)) data = bootstrap_rom[rel];
                }
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            }
        }
        else if (init_called && !gpio_get(PIN_RD) && ((gpio_get_all() & 0xFFFFu) == 0x0000u))
        {
            restart_detected = true;
        }
    }

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_sunrise_mapper_rom_source(offset, cache_enable, &rom_base, &available_length);

    if (!psram_prepare_mapper_region() || !psram_prepare_c2_region())
    {
        while (true) { tight_loop_contents(); }
    }
    mapper_fill_ff();

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);

    uint8_t mapper_reg[4] = { 3, 2, 1, 0 };
    uint8_t subslot_reg = 0x10u;

    static c2_state_t c2;
    c2_init(&c2, c2_rom_region.ptr, c2_rom_region.size, 0x01u);

    static const uint8_t c2_descr[8] = { 'C', 'M', 'F', 'C', 'C', 'F', 'R', 'C' };
    bool c2_signature_overlay_armed = false;
    uint8_t c2_signature_overlay_index = 0u;

    msx_pio_io_bus_init();
    memset(&system_fmpac, 0, sizeof(system_fmpac));
    system_fmpac.control = 0x10u;
    system_audio_init_for_sunrise(false);
    multicore_launch_core1(core1_task);

    bool external_scc_audio = system_audio_profile == SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL ||
                              system_audio_profile == SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL;
    bool sfg_audio = system_audio_profile == SYSTEM_AUDIO_PROFILE_YM2151_SFG05 ||
                     system_audio_profile == SYSTEM_AUDIO_PROFILE_YM2151_SFG01 ||
                     system_audio_profile == SYSTEM_AUDIO_PROFILE_MSX_AUDIO; // subslot 3 hosts the BIOS subslot
    ym2151_sfg_variant_t sfg_variant = system_audio_profile == SYSTEM_AUDIO_PROFILE_YM2151_SFG01 ? YM2151_SFG01 : YM2151_SFG05;
    const uint32_t sfg_variant_offset = (sfg_variant == YM2151_SFG01) ? SFG_BIOS_VARIANT_SIZE : 0u;
    const uint8_t *sfg_bios_base = flash_rom + SFG_BIOS_FLASH_OFFSET + sfg_variant_offset;

    msx_pio_bus_init();

    while (true)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
            c2_handle_memory_write(&c2, &ide, mapper_reg, &subslot_reg, external_scc_audio, sfg_audio, waddr, wdata);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (port >= 0xFCu && port <= 0xFFu)
                mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
            else if ((port & 0xFCu) == 0xF0u && (port & 0x03u) == (c2.pfxn & 0x03u))
            {
                if (io_data == 'C' || io_data == 'S')
                {
                    c2_signature_overlay_armed = true;
                    c2_signature_overlay_index = 0u;
                }
                c2_port_write(&c2, io_data);
            }
        }

        while (pio_try_get_io_read(&io_addr))
        {
            uint8_t port = io_addr & 0xFFu;
            bool in_window = false;
            uint8_t data = 0xFFu;
            if (system_audio_handle_io_read(port, &data))
            {
                in_window = true;
            }
            else if (port >= 0xFCu && port <= 0xFFu)
            {
                in_window = true;
                data = (uint8_t)(0xC0u | (mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            else if ((port & 0xFCu) == 0xF0u &&
                     (port & 0x03u) == (c2.pfxn & 0x03u) &&
                     c2.pf0_state != C2_PF0_IDLE)
            {
                in_window = true;
                data = c2_port_read(&c2);
            }
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);

            while (pio_try_get_write(&waddr, &wdata))
                c2_handle_memory_write(&c2, &ide, mapper_reg, &subslot_reg, external_scc_audio, sfg_audio, waddr, wdata);

            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;

                if (c2_signature_overlay_armed &&
                    c2_signature_overlay_index < sizeof(c2_descr) &&
                    addr == (uint16_t)(0x4010u + c2_signature_overlay_index) &&
                    (c2.cardmdr & C2_CARDMDR_REGS_DISABLE) == 0u)
                {
                    in_window = true;
                    data = c2_descr[c2_signature_overlay_index++];
                    if (c2_signature_overlay_index >= sizeof(c2_descr))
                        c2_signature_overlay_armed = false;
                    pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
                    continue;
                }
                else if (c2_signature_overlay_armed &&
                         addr >= 0x4010u && addr <= 0x4017u &&
                         (c2.cardmdr & C2_CARDMDR_REGS_DISABLE) == 0u)
                {
                    c2_signature_overlay_armed = false;
                    c2_signature_overlay_index = 0u;
                }

                if (active_subslot == 1u)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        uint8_t ide_data;
                        if (sunrise_ide_handle_read(&ide, addr, &ide_data))
                            data = ide_data;
                        else
                        {
                            uint8_t seg = ide.segment;
                            uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                            if (available_length == 0u || rel < available_length)
                                data = read_rom_byte(rom_base, rel);
                        }
                    }
                }
                else if (active_subslot == 0u)
                {
                    bool regwin_read_active =
                        ((c2.cardmdr & C2_CARDMDR_REGS_DISABLE) == 0u) &&
                        ((c2.cardmdr & C2_CARDMDR_REG_RD_OFF) == 0u) &&
                        c2_addr_is_regwin(&c2, addr);

                    if (regwin_read_active)
                    {
                        in_window = true;
                        data = c2_reg_read(&c2, addr);
                    }
                    else
                    {
                        uint8_t bank_idx;
                        uint32_t linear;
                        if (c2_decode_addr(&c2, addr, &bank_idx, &linear))
                        {
                            in_window = true;
                            if (!c2_bank_is_ram(&c2, bank_idx))
                                data = c2_flash_read(&c2, addr, linear);
                            else
                                data = (linear < c2.ram_size) ? c2.ram_ptr[linear] : 0xFFu;
                        }
                    }
                }
                else if (active_subslot == 2u)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
                else if (active_subslot == 3u)
                {
                    if (external_scc_audio)
                        in_window = external_scc_read(addr, &data);
                    else if (sfg_audio)
                        in_window = bios_slot_read(sfg_bios_base, addr, &data);
                    else if (system_audio_profile == SYSTEM_AUDIO_PROFILE_MSX_MUSIC &&
                             addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        data = fmpac_handle_read(&system_fmpac, flash_rom + FMPAC_BIOS_FLASH_OFFSET, addr);
                    }
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

void __no_inline_not_in_flash_func(loadrom_c2_sd)(uint32_t offset, bool cache_enable)
{
    loadrom_c2_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx);
}

void __no_inline_not_in_flash_func(loadrom_c2_usb)(uint32_t offset, bool cache_enable)
{
    loadrom_c2_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx);
}

typedef struct {
    sunrise_ide_t *ide;
    uint8_t mapper_reg[4];
    uint8_t megaram_bank_reg[4];
    uint8_t subslot_reg;
    bool megaram_write_enabled;
    bool megaram_scc_audio;
    bool mapper_enable;
} sunrise_megaram_bus_t;

// Out of line: called twice per loop iteration, and SRAM has little headroom.
static void __no_inline_not_in_flash_func(sunrise_megaram_drain_writes)(sunrise_megaram_bus_t *bus)
{
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_write(&addr, &data))
    {
        if (addr == 0xFFFFu)
        {
            bus->subslot_reg = data;
            continue;
        }
        uint8_t page = addr >> 14;
        uint8_t subslot = (bus->subslot_reg >> (page * 2)) & 0x03u;
        if (subslot == 0u)
        {
            if (addr >= 0x4000u && addr <= 0x7FFFu)
                sunrise_ide_handle_write(bus->ide, addr, data);
        }
        else if (subslot == 1u && bus->mapper_enable)
        {
            uint32_t offset = ((uint32_t)mapper_page_from_reg(bus->mapper_reg[page]) << 14) |
                              (addr & 0x3FFFu);
            mapper_write_byte(offset, data);
        }
        else if (subslot == 3u && addr >= 0x4000u && addr <= 0xBFFFu)
        {
            megaram_handle_write(addr, data, bus->megaram_bank_reg,
                                 bus->megaram_write_enabled, bus->megaram_scc_audio);
        }
    }
}

static void __not_in_flash_func(loadrom_sunrise_megaram_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx,
    bool mapper_enable)
{
    static const uint8_t bootstrap_rom[] = {
        0x41, 0x42, 0x0A, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xF3, 0xDB, 0xF4, 0xF6, 0x80, 0xD3, 0xF4, 0xC7
    };

    msx_pio_bus_init();

    bool restart_detected = false;
    bool init_called = false;

    while (!restart_detected)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            if (init_called && addr == 0x0000u)
            {
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
                restart_detected = true;
            }
            else
            {
                if (addr >= 0x400Au && addr <= 0x4011u) init_called = true;
                bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu);
                uint8_t data = 0xFFu;
                if (in_window)
                {
                    uint32_t rel = addr - 0x4000u;
                    if (rel < sizeof(bootstrap_rom)) data = bootstrap_rom[rel];
                }
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            }
        }
        else if (init_called && !gpio_get(PIN_RD) && ((gpio_get_all() & 0xFFFFu) == 0x0000u))
        {
            restart_detected = true;
        }
    }

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_sunrise_mapper_rom_source(offset, cache_enable, &rom_base, &available_length);

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);

    // PSRAM fills and SCC/I2S setup finish before the shared storage/audio
    // Core 1 task starts, matching the FM-PAC MegaRAM loader.
    if ((mapper_enable && !psram_prepare_mapper_region()) || !psram_prepare_megaram_region())
    {
        while (true) { tight_loop_contents(); }
    }

    if (mapper_enable)
        mapper_fill_ff();
    megaram_fill_ff();

    sunrise_megaram_bus_t bus = {
        .ide = &ide,
        .mapper_reg = { 3, 2, 1, 0 },
        .megaram_bank_reg = { 0, 1, 2, 3 },
        .subslot_reg = 0x10u,
        .megaram_write_enabled = false,
        .megaram_scc_audio = megaram_scc_audio_selected(),
        .mapper_enable = mapper_enable,
    };

    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    multicore_launch_core1(core1_task);
    msx_pio_bus_init();

    while (true)
    {
        sunrise_megaram_drain_writes(&bus);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (port >= 0xFCu && port <= 0xFFu && mapper_enable)
                bus.mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
            else if (port == 0x8Eu || port == 0x8Fu)
                bus.megaram_write_enabled = false;
        }

        while (pio_try_get_io_read(&io_addr))
        {
            uint8_t port = io_addr & 0xFFu;
            bool in_window = false;
            uint8_t data = 0xFFu;
            if (system_audio_handle_io_read(port, &data))
            {
                in_window = true;
            }
            else if (port >= 0xFCu && port <= 0xFFu && mapper_enable)
            {
                in_window = true;
                data = (uint8_t)(0xC0u | (bus.mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            else if (port == 0x8Eu || port == 0x8Fu)
            {
                bus.megaram_write_enabled = true;
            }
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read; commit late subslot/bank/SCC writes first.
            sunrise_megaram_drain_writes(&bus);
            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~bus.subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (bus.subslot_reg >> (page * 2)) & 0x03u;

                if (active_subslot == 0)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        uint8_t ide_data;
                        if (sunrise_ide_handle_read(&ide, addr, &ide_data))
                            data = ide_data;
                        else
                        {
                            uint8_t seg = ide.segment;
                            uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                            if (available_length == 0u || rel < available_length)
                                data = read_rom_byte(rom_base, rel);
                        }
                    }
                }
                else if (active_subslot == 1 && mapper_enable)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(bus.mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
                else if (active_subslot == 3 && addr >= 0x4000u && addr <= 0xBFFFu)
                {
                    in_window = true;
                    data = megaram_handle_read(addr, bus.megaram_bank_reg,
                                               bus.megaram_write_enabled, bus.megaram_scc_audio);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

void __no_inline_not_in_flash_func(loadrom_sunrise_megaram_sd)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_megaram_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, true);
}

void __no_inline_not_in_flash_func(loadrom_sunrise_megaram_usb)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_megaram_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, true);
}

// A standalone MegaRAM has no cartridge ROM whose INIT could be patched, so the
// CPU speed stub is served as a tiny transient ROM header at 0x4000 instead:
// "AB", INIT = 0x400A, then the stub and a RET. It disappears the moment software
// starts writing to the RAM (the first MegaRAM write-enable port access).
static uint8_t __noinline megaram_build_boot_overlay(uint8_t *overlay)
{
    if (cpu_mode_launch == CPU_MODE_DEFAULT) return 0;

    uint8_t stub[BOOT_STUB_MAX];
    uint8_t len = build_boot_stub(stub, 0u);
    uint16_t ret_addr = (uint16_t)(0x400Au + len);
    stub[len - 2u] = (uint8_t)(ret_addr & 0xFFu);                            // jp -> the RET below
    stub[len - 1u] = (uint8_t)(ret_addr >> 8);

    memset(overlay, 0, 10u);
    overlay[0] = 'A'; overlay[1] = 'B'; overlay[2] = 0x0Au; overlay[3] = 0x40u;
    memcpy(overlay + 10u, stub, len);
    overlay[10u + len] = 0xC9u;                                              // ret
    return (uint8_t)(11u + len);
}

void __no_inline_not_in_flash_func(loadrom_megaram)(uint32_t offset, bool cache_enable)
{
    (void)offset;
    (void)cache_enable;

    msx_pio_bus_init();

    if (!psram_prepare_megaram_region())
    {
        while (true) { tight_loop_contents(); }
    }

    uint8_t megaram_bank_reg[4] = { 0, 1, 2, 3 };
    bool megaram_write_enabled = false;
    bool megaram_scc_audio = megaram_scc_audio_selected();
    uint8_t boot_overlay[BOOT_STUB_MAX + 12u];
    uint8_t boot_overlay_len = megaram_build_boot_overlay(boot_overlay);
    megaram_fill_ff();

    msx_pio_io_bus_init();
    if (megaram_scc_audio)
    {
        scc_audio_init_for_type(megaram_scc_type_selected());
        i2s_audio_init_scc();
        multicore_launch_core1(core1_scc_audio);
    }

    while (true)
    {
        megaram_drain_writes(megaram_bank_reg, megaram_write_enabled, megaram_scc_audio);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (port == 0x8Eu || port == 0x8Fu)
                megaram_write_enabled = false;
        }

        while (pio_try_get_io_read(&io_addr))
        {
            uint8_t port = io_addr & 0xFFu;
            if (port == 0x8Eu || port == 0x8Fu)
            {
                megaram_write_enabled = true;
                boot_overlay_len = 0;
            }
            io_read_respond(false, 0xFFu);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read; commit late bank/SCC writes first.
            megaram_drain_writes(megaram_bank_reg, megaram_write_enabled, megaram_scc_audio);
            bool in_window = addr >= 0x4000u && addr <= 0xBFFFu;
            uint8_t data = 0xFFu;
            if (in_window)
            {
                uint16_t rel = (uint16_t)(addr - 0x4000u);
                data = rel < boot_overlay_len
                       ? boot_overlay[rel]
                       : megaram_handle_read(addr, megaram_bank_reg, megaram_write_enabled, megaram_scc_audio);
            }
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_wifi_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx,
    bool mapper_enable)
{
    static const uint8_t bootstrap_rom[] = {
        0x41, 0x42, 0x0A, 0x40, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xF3, 0xDB, 0xF4, 0xF6, 0x80, 0xD3,
        0xF4, 0xC7
    };

    msx_pio_bus_init();

    bool restart_detected = false;
    bool init_called = false;

    while (!restart_detected)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata)) { }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            if (init_called && addr == 0x0000u)
            {
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
                restart_detected = true;
            }
            else
            {
                if (addr >= 0x400Au && addr <= 0x4011u) init_called = true;
                bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu);
                uint8_t data = 0xFFu;
                if (in_window)
                {
                    uint32_t rel = addr - 0x4000u;
                    if (rel < sizeof(bootstrap_rom)) data = bootstrap_rom[rel];
                }
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            }
        }
        else if (init_called && !gpio_get(PIN_RD) && ((gpio_get_all() & 0xFFFFu) == 0x0000u))
        {
            restart_detected = true;
        }
    }

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_sunrise_mapper_rom_source(offset, cache_enable, &rom_base, &available_length);
    const uint8_t *wifi_rom_base = rom_data + WIFI_BIOS_FLASH_OFFSET;

    if (mapper_enable)
    {
        if (!psram_prepare_mapper_region())
        {
            while (true) { tight_loop_contents(); }
        }
        mapper_fill_ff();
    }

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);
    multicore_launch_core1(core1_task);
    wifi_uart_init_once();

    uint8_t mapper_reg[4] = { 3, 2, 1, 0 };
    uint8_t subslot_reg = mapper_enable ? 0x20u : 0x00u;

    if (mapper_enable)
    {
        msx_pio_io_bus_init();
    }

    system_audio_init_for_sunrise(!mapper_enable);

    msx_pio_bus_init();

    while (true)
    {
        wifi_service();

        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
            if (waddr == 0xFFFFu)
            {
                subslot_reg = wdata;
                continue;
            }

            uint8_t page = (waddr >> 14) & 0x03u;
            uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;

            if (active_subslot == 0)
            {
                (void)wifi_handle_mem_write(waddr, wdata);
            }
            else if (active_subslot == 1)
            {
                if (waddr >= 0x4000u && waddr <= 0x7FFFu)
                    sunrise_ide_handle_write(&ide, waddr, wdata);
            }
            else if (mapper_enable && active_subslot == 2)
            {
                uint8_t mapper_page = mapper_page_from_reg(mapper_reg[page]);
                uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (waddr & 0x3FFFu);
                mapper_write_byte(mapper_offset, wdata);
            }
        }

        if (mapper_enable)
        {
            uint16_t io_addr;
            uint8_t io_data;
            while (pio_try_get_io_write(&io_addr, &io_data))
            {
                uint8_t port = io_addr & 0xFFu;
                if (system_audio_handle_io_write(port, io_data))
                    continue;
                if (port >= 0xFCu && port <= 0xFFu)
                    mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
            }

            while (pio_try_get_io_read(&io_addr))
            {
                uint8_t port = io_addr & 0xFFu;
                bool in_window = false;
                uint8_t data = 0xFFu;
                if (system_audio_handle_io_read(port, &data))
                {
                    in_window = true;
                }
                else if (port >= 0xFCu && port <= 0xFFu)
                {
                    in_window = true;
                    data = (uint8_t)(0xC0u | (mapper_reg[port - 0xFCu] & 0x3Fu));
                }
                io_read_respond(in_window, data);
            }
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);

            // Re-drain memory writes captured between the drain above (and the
            // IO handling that follows it) and dequeuing this read, so the read
            // response reflects the latest bank/subslot state. An ENASLT write
            // to 0xFFFF landing in that gap would otherwise be serviced after
            // this read, routing a WiFi port access to the wrong subslot or
            // returning a stale Nextor byte.
            while (pio_try_get_write(&waddr, &wdata))
            {
                if (waddr == 0xFFFFu)
                {
                    subslot_reg = wdata;
                    continue;
                }

                uint8_t wpage = (waddr >> 14) & 0x03u;
                uint8_t wsub = (subslot_reg >> (wpage * 2)) & 0x03u;

                if (wsub == 0)
                {
                    (void)wifi_handle_mem_write(waddr, wdata);
                }
                else if (wsub == 1)
                {
                    if (waddr >= 0x4000u && waddr <= 0x7FFFu)
                        sunrise_ide_handle_write(&ide, waddr, wdata);
                }
                else if (mapper_enable && wsub == 2)
                {
                    uint8_t mapper_page = mapper_page_from_reg(mapper_reg[wpage]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (waddr & 0x3FFFu);
                    mapper_write_byte(mapper_offset, wdata);
                }
            }

            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;

                if (active_subslot == 0)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        data = wifi_handle_mem_read(wifi_rom_base, WIFI_BIOS_ROM_SIZE, addr);
                    }
                }
                else if (active_subslot == 1)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        uint8_t ide_data;
                        if (sunrise_ide_handle_read(&ide, addr, &ide_data))
                        {
                            data = ide_data;
                        }
                        else
                        {
                            uint8_t seg = ide.segment;
                            uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                            if (available_length == 0u || rel < available_length)
                                data = read_rom_byte(rom_base, rel);
                        }
                    }
                }
                else if (mapper_enable && active_subslot == 2)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_wifi)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_wifi_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, false);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_wifi_sd)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_wifi_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, false);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_mapper_wifi)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_wifi_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, true);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_mapper_wifi_sd)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_wifi_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, true);
}

// -----------------------------------------------------------------------
// Bank cache infrastructure for mapper-aware LRU caching
// Used by ASCII16-X to handle ROMs larger than the 128KB rom_sram cache.
// -----------------------------------------------------------------------
#define BANK_CACHE_MAX_SLOTS 16
#define BANK_CACHE_MAX_PINS   6
#define BANK_EMPTY           0xFFFFu

typedef struct {
    uint16_t      slot_bank[BANK_CACHE_MAX_SLOTS];
    uint8_t       slot_lru[BANK_CACHE_MAX_SLOTS];
    int8_t        page_slot[BANK_CACHE_MAX_PINS];
    const uint8_t *flash_base;
    uint8_t      *slot_base;    // backing store for the slots
    uint32_t      rom_length;
    uint8_t       num_slots;
    uint8_t       num_pins;
    uint16_t      slot_size;
    uint8_t       slot_shift;
} bank_cache_t;

static inline void __not_in_flash_func(bcache_init)(
    bank_cache_t *c, uint16_t slot_size, uint8_t num_pins,
    const uint8_t *flash_base, uint32_t rom_length,
    uint8_t *slot_base, uint8_t max_slots)
{
    uint8_t num_slots = max_slots;
    if (num_slots > BANK_CACHE_MAX_SLOTS) num_slots = BANK_CACHE_MAX_SLOTS;
    c->num_slots  = num_slots;
    c->num_pins   = num_pins;
    c->slot_size  = slot_size;
    c->slot_shift = (slot_size == 8192u) ? 13 : 14;
    c->flash_base = flash_base;
    c->slot_base  = slot_base;
    c->rom_length = rom_length;
    for (int i = 0; i < BANK_CACHE_MAX_SLOTS; i++)
    {
        c->slot_bank[i] = BANK_EMPTY;
        c->slot_lru[i]  = (uint8_t)i;
    }
    for (int i = 0; i < BANK_CACHE_MAX_PINS; i++)
        c->page_slot[i] = -1;
}

static inline void __not_in_flash_func(bcache_touch)(bank_cache_t *c, int8_t slot)
{
    uint8_t prev = c->slot_lru[slot];
    if (prev == 0) return;
    uint8_t n = c->num_slots;
    for (uint8_t i = 0; i < n; i++)
        if (c->slot_lru[i] < prev) c->slot_lru[i]++;
    c->slot_lru[slot] = 0;
}

static inline int8_t __not_in_flash_func(bcache_find)(bank_cache_t *c, uint16_t bank)
{
    uint8_t n = c->num_slots;
    for (uint8_t i = 0; i < n; i++)
        if (c->slot_bank[i] == bank) return (int8_t)i;
    return -1;
}

// Normalize a bank number modulo the backing array size so out-of-range
// banks wrap around, matching real hardware mirror behaviour.
static inline uint16_t __not_in_flash_func(bcache_norm_bank)(bank_cache_t *c, uint16_t bank)
{
    if (c->rom_length > 0u)
    {
        uint16_t total_banks = (uint16_t)(c->rom_length >> c->slot_shift);
        if (total_banks > 0u)
            bank = bank % total_banks;
    }
    return bank;
}

static inline int8_t __not_in_flash_func(bcache_evict)(bank_cache_t *c)
{
    int8_t best = -1;
    uint8_t best_lru = 0;
    uint8_t n = c->num_slots;
    uint8_t np = c->num_pins;
    for (uint8_t i = 0; i < n; i++)
    {
        bool pinned = false;
        for (uint8_t p = 0; p < np; p++)
            if ((int8_t)i == c->page_slot[p]) { pinned = true; break; }
        if (pinned) continue;
        if (best < 0 || c->slot_lru[i] >= best_lru)
        {
            best = (int8_t)i;
            best_lru = c->slot_lru[i];
        }
    }
    return best;
}

static int8_t __attribute__((noinline)) __not_in_flash_func(bcache_ensure)(bank_cache_t *c, uint16_t bank)
{
    bank = bcache_norm_bank(c, bank);

    int8_t slot = bcache_find(c, bank);
    if (slot >= 0) { bcache_touch(c, slot); return slot; }

    slot = bcache_evict(c);
    uint32_t src_off = (uint32_t)(bank & 0x0FFFu) << c->slot_shift;
    uint8_t *dst = &c->slot_base[(uint32_t)slot * c->slot_size];
    uint16_t ss = c->slot_size;

    if (c->rom_length == 0u || src_off < c->rom_length)
    {
        uint32_t n = ss;
        if (c->rom_length > 0u && src_off + n > c->rom_length)
            n = c->rom_length - src_off;
        memcpy(dst, c->flash_base + src_off, n);
        if (n < ss) memset(dst + n, 0xFFu, ss - n);
    }
    else
    {
        memset(dst, 0xFFu, ss);
    }

    c->slot_bank[slot] = bank;
    bcache_touch(c, slot);
    return slot;
}

static inline void __not_in_flash_func(bcache_prefill)(bank_cache_t *c)
{
    uint16_t max_banks = c->num_slots;
    if (c->rom_length > 0u)
    {
        uint16_t rom_banks = (uint16_t)((c->rom_length + c->slot_size - 1u) / c->slot_size);
        if (rom_banks < max_banks) max_banks = rom_banks;
    }
    for (uint16_t b = 0; b < max_banks; b++)
        bcache_ensure(c, b);
}

// -----------------------------------------------------------------------
// ASCII16-X mapper - 16KB banks at 0x4000-0x7FFF / 0x8000-0xBFFF with
// extended addressing (12-bit bank number).
//
// Bank-switch writes use an ASCII16-like layout, but the high nibble of the
// register address supplies bits 8-11 of the bank number so the mapper can
// address far more than 256 banks.
//
// Two variants are provided:
//   mapper 12 (ASC16X)    - read-only cartridge, flash commands ignored
//   mapper 22 (ASC16X-FR) - adds the writable FlashROM device, persisted to
//                           a .FLA image on the microSD card
// -----------------------------------------------------------------------

// ASCII16-X bank cache backing store.
//
// Explorer's rom_sram is a PSRAM region, so serving mapper reads from it
// costs a QMI transaction per byte and stretches /WAIT on every cartridge
// access.  Borrow the OPLL tll_table (128KB of internal SRAM, meaningful
// only while an MSX-MUSIC instance exists) so ASCII16-X reads come from real
// internal SRAM, matching the standalone loadrom firmware.  When MSX-MUSIC
// is enabled the table is off limits and we fall back to the PSRAM path.
#define ASCII16X_SLOT_SIZE  16384u
#define ASCII16X_SRAM_SLOTS 8u

typedef struct {
    uint16_t     bank_regs[2];
    bank_cache_t cache;
} ascii16x_bank_ctx_t;

static inline void __not_in_flash_func(ascii16x_decode_bank_write)(
    uint16_t addr, uint8_t data, uint16_t *bank_out, uint8_t *page_out)
{
    switch (addr & 0xF000u)
    {
        case 0x2000u: case 0x6000u: case 0xA000u: case 0xE000u: *page_out = 0; break;
        case 0x3000u: case 0x7000u: case 0xB000u: case 0xF000u: *page_out = 1; break;
        default: *page_out = 0xFFu; return;
    }

    *bank_out = (uint16_t)(((uint16_t)((addr >> 8) & 0x0Fu) << 8) | data);
}

static inline void __not_in_flash_func(handle_ascii16x_bank_write)(uint16_t addr, uint8_t data, void *ctx)
{
    ascii16x_bank_ctx_t *st = (ascii16x_bank_ctx_t *)ctx;

    uint16_t bank = 0;
    uint8_t page = 0xFFu;
    ascii16x_decode_bank_write(addr, data, &bank, &page);
    if (page > 1u) return;

    st->bank_regs[page] = bank;
    st->cache.page_slot[page] = bcache_ensure(&st->cache, bank);
}

// Pick the bank cache backing store: internal SRAM borrowed from the unused
// OPLL table when possible, otherwise the PSRAM ROM cache region.
// Returns NULL when neither is available.
// Set while an FM chip profile (OPL4, MSX-AUDIO, Makoto) owns the table.
static bool fr_arena_busy;
// Bank-cache slots that fit in the arena beyond the chip's first 32 KB (0: none).
static uint8_t fr_arena_cache_slots;

static uint8_t *__no_inline_not_in_flash_func(ascii16x_borrow_sram_cache)(void)
{
    if (msx_music_instance != NULL || fr_arena_busy)
        return NULL;
    return (uint8_t *)OPLL_borrow_table_memory(ASCII16X_SRAM_SLOTS * ASCII16X_SLOT_SIZE);
}

// With an FM chip the cache takes the arena beyond the chip's own state, so
// cartridge reads stay in internal SRAM instead of going through the QMI and
// the XIP cache the audio core shares.
static uint8_t *__no_inline_not_in_flash_func(ascii16x_borrow_chip_arena_cache)(uint8_t *slots_out)
{
    if (!fr_arena_busy || fr_arena_cache_slots == 0u)
        return NULL;
    *slots_out = fr_arena_cache_slots;
    return (uint8_t *)OPLL_borrow_table_memory(0u) + FM_ARENA_CHIP_LIMIT;
}

static bool __no_inline_not_in_flash_func(ascii16x_select_cache_store)(
    uint8_t **store_out, uint8_t *slots_out)
{
    uint8_t *sram_cache = ascii16x_borrow_sram_cache();

    if (sram_cache != NULL)
    {
        *store_out = sram_cache;
        *slots_out = (uint8_t)ASCII16X_SRAM_SLOTS;
        return true;
    }

    if (!psram_prepare_rom_cache())
        return false;

    *store_out = rom_sram;
    *slots_out = (uint8_t)(CACHE_SIZE / ASCII16X_SLOT_SIZE);
    return true;
}

// -----------------------------------------------------------------------
// loadrom_ascii16x - read-only ASCII16-X (mapper 12)
// -----------------------------------------------------------------------
// Bank switching only. Flash command sequences are ignored, which is what
// the overwhelming majority of ASCII16-X ROMs expect.
void __no_inline_not_in_flash_func(loadrom_ascii16x)(uint32_t offset, bool cache_enable)
{
    (void)cache_enable;

    ascii16x_bank_ctx_t state;
    memset(&state, 0, sizeof(state));

    const uint8_t *rom_base;
    uint32_t available_length;

    uint8_t *cache_store = NULL;
    uint8_t cache_slots = 0;
    if (!ascii16x_select_cache_store(&cache_store, &cache_slots))
        return;

    // Don't preload via prepare_rom_source â€” bcache manages the slots directly.
    prepare_rom_source(offset, false, 0u, &rom_base, &available_length);

    bcache_init(&state.cache, ASCII16X_SLOT_SIZE, 2, rom_data + offset, active_rom_size,
                cache_store, cache_slots);

    bcache_prefill(&state.cache);

    // Initial bank 0 visible at both windows.
    state.cache.page_slot[0] = bcache_find(&state.cache, 0);
    state.cache.page_slot[1] = state.cache.page_slot[0];

    // bcache reads via slot index, bypassing read_rom_byte.
    rom_cached_size = 0;

    msx_pio_bus_init();

    while (true)
    {
        uint16_t addr = pio_get_read_draining_writes(handle_ascii16x_bank_write, &state);

        pio_drain_writes_only(handle_ascii16x_bank_write, &state);

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint8_t page_idx = ((addr >> 14) & 0x01u) ? 0u : 1u;
            int8_t slot = state.cache.page_slot[page_idx];
            if (slot >= 0)
                data = state.cache.slot_base[(uint32_t)slot * state.cache.slot_size + (addr & 0x3FFFu)];
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// -----------------------------------------------------------------------
// AMD-compatible FlashROM emulation for ASCII16-X (mapper 22)
// -----------------------------------------------------------------------
// ASCII16-X cartridges are built around an AMD/Spansion-compatible FlashROM
// (the ASCII-X XL 8MB uses an Infineon S29GL064S), and the mapper
// specification exposes it to the MSX: software can erase sectors and
// program bytes to keep save games, high scores or user created levels
// inside the cartridge.
//
// The emulation implements the command set the specification lists as the
// guaranteed minimum - autoselect, CFI query, chip erase, sector erase and
// byte program - plus the software reset.  Sector geometry follows the
// bottom-boot layout the specification documents: eight 8KB sectors
// followed by 64KB sectors.
//
// Addressing note: the S29GL064S is a x16 device wired in byte mode, which
// is what the MSX sees.  Commands are therefore decoded on *word* addresses
// (A-1 is ignored), so the unlock cycles land on byte addresses XAAAh/XAABh
// and X554h/X555h, and the CFI query on X0AAh/X0ABh.  The autoselect
// identifiers and the CFI records likewise sit at word offsets, so the MSX
// reads them at even byte addresses with the word's high byte in between.
// Array data itself is plain byte addressed.
//
// The flash array lives in external PSRAM with the bank cache in front of
// it, so MSX reads still come from the cache while programmed data survives
// bank switches.  The array is mirrored to a byte exact .FLA image on the
// microSD card, written back from Core 0 in small chunks during bus-idle
// gaps so persistence works with every audio profile.

#define FLASH_BOOT_SECTORS      8u        // Number of small boot sectors
#define FLASH_BOOT_SECTOR_SIZE  0x2000u   // 8 KB each
#define FLASH_MAIN_SECTOR_SIZE  0x10000u  // 64 KB for the rest of the device
#define FLASH_ERASE_CHUNK       64u       // Bytes cleared per bus iteration
#define FLASH_CFI_WORDS         0x52u     // CFI records span word 10h-51h

// Command cycle word addresses (byte address >> 1).
#define FLASH_CMD_WORD_AAA      0x555u    // Unlock cycle 1 and command cycle
#define FLASH_CMD_WORD_555      0x2AAu    // Unlock cycle 2
#define FLASH_CMD_WORD_CFI      0x55u     // CFI query (low 8 bits only)

// Largest device the firmware will emulate. With the PSRAM pool reclaimed
// for the array this covers the full 8MB the ASCII-X XL cartridges provide.
#define FLASH_MAX_ARRAY_SIZE    (8u * 1024u * 1024u)

// Persistence granularity and pacing.
#define FLASH_SD_BLOCK_SHIFT    12u
#define FLASH_SD_BLOCK_SIZE     (1u << FLASH_SD_BLOCK_SHIFT)
#define FLASH_SD_MAX_BLOCKS     (FLASH_MAX_ARRAY_SIZE / FLASH_SD_BLOCK_SIZE)
#define FLASH_SD_MAP_WORDS      (FLASH_SD_MAX_BLOCKS / 32u)
// The MSX must leave the flash alone this long before a write-back starts,
// so a burst of byte programs collapses into one pass over the card.
#define FLASH_SD_QUIET_US       250000u
// Minimum spacing between card writes. Core 0 stalls the MSX in /WAIT for
// the duration of each one, so they are paced to leave the bus usable.
#define FLASH_SD_WRITE_GAP_US   4000u
// Consecutive idle passes of the bus loop required before a card write may
// start. A card write blocks Core 0 for milliseconds, which a game running
// its code from the cartridge measures as an enormously stretched access -
// "too slow VDP access" and similar checks trip on exactly that. While the
// MSX is executing from ROM the loop never spins this long, so write-back
// waits for the RAM-resident save routine the specification mandates.
#define FLASH_SD_BUS_QUIET_SPINS 20000u

typedef enum {
    FLASH_IDLE = 0,       // Normal read mode
    FLASH_UNLOCK1,        // Received AAh at word 555h
    FLASH_UNLOCK2,        // Received 55h at word 2AAh
    FLASH_BYTE_PGM,       // Received A0h at word 555h â€“ next write programs
    FLASH_ERASE_SETUP,    // Received 80h at word 555h â€“ awaiting second unlock
    FLASH_ERASE_UNLOCK1,  // Received AAh at word 555h (second unlock cycle)
    FLASH_ERASE_UNLOCK2,  // Received 55h at word 2AAh (second unlock cycle)
    FLASH_AUTOSELECT,     // Received 90h â€“ reads return device identifiers
    FLASH_CFI,            // Received 98h â€“ reads return the CFI records
} flash_cmd_state_t;

typedef enum {
    FLASH_STORE_OFF = 0,  // No card backing; flash emulation is volatile
    FLASH_STORE_READY,    // Image file open, write-back active
} flash_store_state_t;

typedef struct {
    uint16_t          bank_regs[2];
    bank_cache_t      cache;
    flash_cmd_state_t flash_state;

    uint8_t          *array;       // Flash array in PSRAM (NULL = read-only)
    uint32_t          array_size;  // Emulated device size in bytes

    bool              erase_active; // Chunked erase in progress
    uint32_t          erase_pos;
    uint32_t          erase_end;
    uint8_t           status_toggle;

    // Hot-path gates. The bus loop is latency critical: anything it does per
    // iteration widens the /WAIT stretch on every cartridge access, which
    // timing-sensitive games measure and reject. These two flags let the
    // common case run exactly like the read-only mapper, with one load and
    // one branch, instead of testing each condition separately.
    uint8_t           read_special;  // Reads must return status/ID/CFI data
    uint8_t           idle_work;     // Erase or card write-back still pending

    uint16_t          cfi[FLASH_CFI_WORDS];

    // microSD write-back
    flash_store_state_t store;
    uint32_t          dirty_map[FLASH_SD_MAP_WORDS];
    bool              dirty_pending;
    uint32_t          dirty_stamp_us;
    uint32_t          last_write_us;
} ascii16x_flash_state_t;

// The one emulated FlashROM: the plain ASC16X-FR loop and the audio loops
// (external SCC, SFG, MSX-MUSIC and the FM chips) all serve this device.
static ascii16x_flash_state_t fr_state;
static const char *fr_rom_name;    // launched entry's name, keys the .FLA image
static uint32_t fr_idle_spins;     // idle bus passes since the last cartridge access
static FIL  flash_image_fil;
static char flash_image_path[SD_PATH_MAX];
static uint8_t flash_image_chunk[FLASH_SD_BLOCK_SIZE];

// Refresh the bus-loop gates. Called from every place that changes the
// command state, the erase state or the dirty queue.
static inline void __not_in_flash_func(flash_update_gates)(ascii16x_flash_state_t *st)
{
    st->read_special = (uint8_t)(st->erase_active ||
                                 st->flash_state == FLASH_AUTOSELECT ||
                                 st->flash_state == FLASH_CFI);
    st->idle_work    = (uint8_t)(st->erase_active || st->dirty_pending);
}

// Resolve the flash offset a bus address maps to through the mapper.
static inline uint32_t __not_in_flash_func(flash_bus_offset)(
    ascii16x_flash_state_t *st, uint16_t addr)
{
    uint8_t page_idx = ((addr >> 14) & 0x01u) ? 0u : 1u;
    uint32_t bank = bcache_norm_bank(&st->cache, st->bank_regs[page_idx]);
    return (bank << 14) | (uint32_t)(addr & 0x3FFFu);
}

static inline void __not_in_flash_func(flash_mark_dirty)(
    ascii16x_flash_state_t *st, uint32_t offset, uint32_t length)
{
    if (st->store == FLASH_STORE_OFF || length == 0u || offset >= st->array_size)
        return;

    if (offset + length > st->array_size)
        length = st->array_size - offset;

    uint32_t first = offset >> FLASH_SD_BLOCK_SHIFT;
    uint32_t last  = (offset + length - 1u) >> FLASH_SD_BLOCK_SHIFT;
    if (last >= FLASH_SD_MAX_BLOCKS)
        last = FLASH_SD_MAX_BLOCKS - 1u;

    for (uint32_t b = first; b <= last; b++)
        st->dirty_map[b >> 5] |= 1u << (b & 31u);

    st->dirty_stamp_us = time_us_32();
    st->dirty_pending = true;
}

// Sector containing a given flash offset, clipped to the array.
static inline void __not_in_flash_func(flash_sector_bounds)(
    ascii16x_flash_state_t *st, uint32_t off, uint32_t *base, uint32_t *end)
{
    uint32_t boot_span = FLASH_BOOT_SECTORS * FLASH_BOOT_SECTOR_SIZE;

    if (off < boot_span)
        *base = off & ~(FLASH_BOOT_SECTOR_SIZE - 1u);
    else
        *base = off & ~(FLASH_MAIN_SECTOR_SIZE - 1u);

    uint32_t size = (off < boot_span) ? FLASH_BOOT_SECTOR_SIZE : FLASH_MAIN_SECTOR_SIZE;
    uint32_t stop = *base + size;
    *end = (stop > st->array_size) ? st->array_size : stop;
}

// Program one byte. Flash can only clear bits, so the value is ANDed in.
// The backing array and any cached copy of the bank are both updated. The
// presented flash of plain ASC16X has no array: the cached copy alone takes the
// write, which is what ROMs that probe the chip by programming a byte and
// reading it back need; it is lost when the bank leaves the cache, never saved.
static inline void __not_in_flash_func(flash_program_byte)(
    ascii16x_flash_state_t *st, uint32_t off, uint8_t data)
{
    if (off >= st->array_size)
        return;

    if (st->array != NULL)
    {
        st->array[off] &= data;
        flash_mark_dirty(st, off, 1u);
    }

    int8_t slot = bcache_find(&st->cache, (uint16_t)(off >> 14));
    if (slot >= 0)
        st->cache.slot_base[(uint32_t)slot * st->cache.slot_size + (off & 0x3FFFu)] &= data;
}

// Advance a running erase by one chunk. Called between bus cycles so the
// MSX keeps being serviced while the "chip" is busy.
static inline void __not_in_flash_func(flash_service_erase)(ascii16x_flash_state_t *st)
{
    if (!st->erase_active)
        return;

    uint32_t pos = st->erase_pos;
    uint32_t in_bank = pos & 0x3FFFu;
    uint32_t n = 0x4000u - in_bank;          // never cross a 16KB bank
    if (n > FLASH_ERASE_CHUNK)
        n = FLASH_ERASE_CHUNK;
    if (pos + n > st->erase_end)
        n = st->erase_end - pos;

    if (st->array != NULL)
    {
        memset(st->array + pos, 0xFFu, n);
        flash_mark_dirty(st, pos, n);
    }

    // The presented flash of plain ASC16X has no array: the cached copy alone
    // is erased, so the polling that follows an erase sees FFh.
    int8_t slot = bcache_find(&st->cache, (uint16_t)(pos >> 14));
    if (slot >= 0)
        memset(&st->cache.slot_base[(uint32_t)slot * st->cache.slot_size + in_bank], 0xFFu, n);

    st->erase_pos = pos + n;
    if (st->erase_pos >= st->erase_end)
    {
        st->erase_active = false;
        flash_update_gates(st);
    }
}

static inline void __not_in_flash_func(flash_start_erase)(
    ascii16x_flash_state_t *st, uint32_t base, uint32_t end)
{
    if (end <= base)
        return;
    st->erase_pos = base;
    st->erase_end = end;
    st->erase_active = true;
}

// Autoselect data. Byte-mode identifiers of the S29GL064S the ASCII-X
// cartridges are built with; every sector reports as unprotected. The
// device is x16, so each identifier is a word the MSX reads as two
// consecutive byte addresses.
static inline uint8_t __not_in_flash_func(flash_autoselect_byte)(uint16_t addr)
{
    uint16_t word;

    switch ((addr >> 1) & 0x0Fu)
    {
        case 0x00u: word = 0x0001u; break;  // Manufacturer: AMD / Spansion / Infineon
        case 0x01u: word = 0x227Eu; break;  // Device ID cycle 1
        case 0x02u: word = 0x0000u; break;  // Sector protection: unprotected
        case 0x0Eu: word = 0x2210u; break;  // Device ID cycle 2: 64 Mbit density
        case 0x0Fu: word = 0x2201u; break;  // Device ID cycle 3: bottom boot
        default:    word = 0x0000u; break;
    }

    return (addr & 1u) ? (uint8_t)(word >> 8) : (uint8_t)word;
}

// Read one byte of the CFI records. The records are 8-bit values held in
// the low half of each word, so odd byte addresses read back as zero.
static inline uint8_t __not_in_flash_func(flash_cfi_byte)(
    ascii16x_flash_state_t *st, uint16_t addr)
{
    if (addr & 1u)
        return 0x00u;

    uint16_t index = (addr >> 1) & 0x00FFu;
    return (index < FLASH_CFI_WORDS) ? (uint8_t)st->cfi[index] : 0x00u;
}

// Build the CFI records for the emulated device size. Indices are word
// offsets, which is how the CFI specification numbers them.
static void __not_in_flash_func(flash_build_cfi)(ascii16x_flash_state_t *st)
{
    uint16_t *cfi = st->cfi;
    memset(cfi, 0, sizeof(st->cfi));

    cfi[0x10] = 'Q'; cfi[0x11] = 'R'; cfi[0x12] = 'Y';
    cfi[0x13] = 0x02;                      // Primary command set: AMD/Fujitsu
    cfi[0x15] = 0x40;                      // Primary extended table at 40h
    cfi[0x1B] = 0x27;                      // Vcc min 2.7 V
    cfi[0x1C] = 0x36;                      // Vcc max 3.6 V
    cfi[0x1F] = 0x06;                      // Typical byte program: 2^6 us
    cfi[0x20] = 0x00;                      // No buffered programming
    cfi[0x21] = 0x09;                      // Typical sector erase: 2^9 ms
    cfi[0x22] = 0x13;                      // Typical chip erase: 2^19 ms
    cfi[0x23] = 0x03;                      // Max byte program: 2^3 x typical
    cfi[0x24] = 0x00;                      // No buffered programming
    cfi[0x25] = 0x03;                      // Max sector erase: 2^3 x typical
    cfi[0x26] = 0x02;                      // Max chip erase: 2^2 x typical

    uint8_t size_log2 = 0;
    while ((1u << size_log2) < st->array_size)
        size_log2++;
    cfi[0x27] = size_log2;                 // Device size: 2^n bytes
    cfi[0x28] = 0x00; cfi[0x29] = 0x00;    // Interface: x8 only
    // Byte program is the only write command implemented, so no write
    // buffer is advertised and software cannot pick a buffered algorithm.
    cfi[0x2A] = 0x00;

    uint32_t boot_span = FLASH_BOOT_SECTORS * FLASH_BOOT_SECTOR_SIZE;
    if (st->array_size > boot_span)
    {
        uint32_t main_blocks = (st->array_size - boot_span) / FLASH_MAIN_SECTOR_SIZE;
        cfi[0x2C] = 0x02;                                    // Two erase regions
        cfi[0x2D] = FLASH_BOOT_SECTORS - 1u;                 // 8 x 8KB
        cfi[0x2F] = (uint16_t)(FLASH_BOOT_SECTOR_SIZE >> 8); // Size in 256-byte units
        cfi[0x31] = (uint16_t)((main_blocks - 1u) & 0xFFu);  // n x 64KB
        cfi[0x32] = (uint16_t)((main_blocks - 1u) >> 8);
        cfi[0x34] = (uint16_t)(FLASH_MAIN_SECTOR_SIZE >> 16);
    }
    else
    {
        uint32_t boot_blocks = st->array_size / FLASH_BOOT_SECTOR_SIZE;
        cfi[0x2C] = 0x01;
        cfi[0x2D] = (uint16_t)((boot_blocks - 1u) & 0xFFu);
        cfi[0x2E] = (uint16_t)((boot_blocks - 1u) >> 8);
        cfi[0x2F] = (uint16_t)(FLASH_BOOT_SECTOR_SIZE >> 8);
    }

    cfi[0x40] = 'P'; cfi[0x41] = 'R'; cfi[0x42] = 'I';
    cfi[0x43] = '1'; cfi[0x44] = '3';      // Extended table revision 1.3
    // Everything else in the primary extended table stays zero: no erase
    // suspend, no sector protection and no burst or page mode, none of
    // which this emulation implements.
    cfi[0x4F] = 0x02;                      // Bottom boot sector device
}

// Process a bus write through the AMD flash command state machine.
static inline void __not_in_flash_func(flash_process_write)(
    ascii16x_flash_state_t *st, uint16_t addr, uint8_t data)
{
    // A real device ignores commands while an embedded erase is running.
    // Accepting them here would let a program corrupt the sector being
    // erased, or let a second erase abandon the one in progress.
    if (st->erase_active)
        return;

    // Command cycles are decoded on the word address, so the lowest byte
    // address bit is a don't-care (byte mode A-1).
    uint16_t cmd_word = (uint16_t)((addr >> 1) & 0x07FFu);

    // F0h always returns the device to read mode, and a CFI query needs no
    // unlock sequence, so both are accepted from any read-mode state.
    if (data == 0xF0u &&
        (st->flash_state == FLASH_IDLE || st->flash_state == FLASH_AUTOSELECT ||
         st->flash_state == FLASH_CFI))
    {
        st->flash_state = FLASH_IDLE;
        return;
    }

    if (data == 0x98u && (cmd_word & 0x00FFu) == FLASH_CMD_WORD_CFI &&
        (st->flash_state == FLASH_IDLE || st->flash_state == FLASH_AUTOSELECT))
    {
        st->flash_state = FLASH_CFI;
        return;
    }

    switch (st->flash_state)
    {
        case FLASH_IDLE:
        case FLASH_AUTOSELECT:
        case FLASH_CFI:
            if (cmd_word == FLASH_CMD_WORD_AAA && data == 0xAAu)
                st->flash_state = FLASH_UNLOCK1;
            break;

        case FLASH_UNLOCK1:
            if (cmd_word == FLASH_CMD_WORD_555 && data == 0x55u)
                st->flash_state = FLASH_UNLOCK2;
            else
                st->flash_state = FLASH_IDLE;
            break;

        case FLASH_UNLOCK2:
            if (cmd_word == FLASH_CMD_WORD_AAA)
            {
                switch (data)
                {
                    case 0xA0u: st->flash_state = FLASH_BYTE_PGM;     break;
                    case 0x80u: st->flash_state = FLASH_ERASE_SETUP;  break;
                    case 0x90u: st->flash_state = FLASH_AUTOSELECT;   break;
                    default:    st->flash_state = FLASH_IDLE;         break;
                }
            }
            else
                st->flash_state = FLASH_IDLE;
            break;

        case FLASH_BYTE_PGM:
            flash_program_byte(st, flash_bus_offset(st, addr), data);
            st->flash_state = FLASH_IDLE;
            break;

        case FLASH_ERASE_SETUP:
            if (cmd_word == FLASH_CMD_WORD_AAA && data == 0xAAu)
                st->flash_state = FLASH_ERASE_UNLOCK1;
            else
                st->flash_state = FLASH_IDLE;
            break;

        case FLASH_ERASE_UNLOCK1:
            if (cmd_word == FLASH_CMD_WORD_555 && data == 0x55u)
                st->flash_state = FLASH_ERASE_UNLOCK2;
            else
                st->flash_state = FLASH_IDLE;
            break;

        case FLASH_ERASE_UNLOCK2:
            if (data == 0x30u)
            {
                uint32_t base, end;
                flash_sector_bounds(st, flash_bus_offset(st, addr), &base, &end);
                flash_start_erase(st, base, end);
            }
            else if (data == 0x10u && cmd_word == FLASH_CMD_WORD_AAA)
            {
                flash_start_erase(st, 0u, st->array_size);
            }
            st->flash_state = FLASH_IDLE;
            break;
    }
}

static inline void __not_in_flash_func(handle_ascii16x_flash_write)(uint16_t addr, uint8_t data, void *ctx)
{
    ascii16x_flash_state_t *st = (ascii16x_flash_state_t *)ctx;

    // Feed every write to the flash command state machine first, so a cycle
    // that also hits a bank register resolves against the bank that was
    // selected when the MSX issued it, as it would on real hardware.
    flash_process_write(st, addr, data);
    flash_update_gates(st);

    uint16_t bank = 0;
    uint8_t page = 0xFFu;
    ascii16x_decode_bank_write(addr, data, &bank, &page);
    if (page > 1u) return;

    st->bank_regs[page] = bank;
    st->cache.page_slot[page] = bcache_ensure(&st->cache, bank);
}

// -----------------------------------------------------------------------
// microSD image backing
// -----------------------------------------------------------------------
// The image is a byte exact copy of the emulated flash with no header, so
// it can be pulled off the card and inspected or used as a ROM image. It is
// matched to the running cartridge by name and size only.
static void flash_store_build_path(const char *rom_name)
{
    static const char reserved[] = "\\/:*?\"<>|";

    size_t out = 0;
    flash_image_path[out++] = '/';

    for (size_t i = 0; rom_name[i] != '\0' && i < ROM_NAME_MAX; i++)
    {
        if (out >= sizeof(flash_image_path) - 5u)
            break;

        char c = rom_name[i];
        if ((unsigned char)c < 0x20u || strchr(reserved, c) != NULL)
            c = '_';
        flash_image_path[out++] = c;
    }

    // Trailing dots and spaces are not valid in FAT names.
    while (out > 1u && (flash_image_path[out - 1u] == ' ' || flash_image_path[out - 1u] == '.'))
        out--;

    if (out == 1u)
        flash_image_path[out++] = 'F';

    memcpy(&flash_image_path[out], ".FLA", 5u);
}

// Restore a previously saved image, or arm lazy creation of a new one.
// Runs before the bus is live, so the blocking read here is safe.
static void __no_inline_not_in_flash_func(flash_store_open)(
    ascii16x_flash_state_t *st, const char *rom_name)
{
    st->store = FLASH_STORE_OFF;

    if (st->array == NULL || !sd_mount_card())
        return;

    flash_store_build_path(rom_name);

    // An existing image of the expected size is the saved cartridge flash.
    // Anything else (missing, truncated, grown) is discarded and the array
    // keeps the ROM the cartridge shipped with.
    if (f_open(&flash_image_fil, flash_image_path, FA_READ | FA_WRITE) == FR_OK)
    {
        if (f_size(&flash_image_fil) == (FSIZE_t)st->array_size)
        {
            // Read the file once to confirm it is entirely readable, and only
            // then copy it over the array. An SD-loaded ROM is staged in the
            // very region the array occupies, so a restore that failed half
            // way through would destroy the cartridge contents with no second
            // copy left to rebuild them from.
            bool ok = true;
            for (uint32_t off = 0; off < st->array_size; off += FLASH_SD_BLOCK_SIZE)
            {
                uint32_t n = st->array_size - off;
                if (n > FLASH_SD_BLOCK_SIZE) n = FLASH_SD_BLOCK_SIZE;

                UINT br = 0;
                sd_activity_note();
                if (f_read(&flash_image_fil, flash_image_chunk, (UINT)n, &br) != FR_OK || br != n)
                {
                    ok = false;
                    break;
                }
            }

            if (ok && f_lseek(&flash_image_fil, 0) == FR_OK)
            {
                for (uint32_t off = 0; off < st->array_size; off += FLASH_SD_BLOCK_SIZE)
                {
                    uint32_t n = st->array_size - off;
                    if (n > FLASH_SD_BLOCK_SIZE) n = FLASH_SD_BLOCK_SIZE;

                    UINT br = 0;
                    sd_activity_note();
                    if (f_read(&flash_image_fil, st->array + off, (UINT)n, &br) != FR_OK || br != n)
                    {
                        ok = false;
                        break;
                    }
                }

                if (ok)
                {
                    st->store = FLASH_STORE_READY;
                    return;
                }
            }
        }
        f_close(&flash_image_fil);
    }

    // No usable image yet. Create the whole thing now, while the MSX is still
    // held in /WAIT by the caller. Deferring this until the game programs the
    // flash does not work: the file has to be opened with FA_CREATE_ALWAYS,
    // which truncates it to zero immediately, and the remaining blocks can
    // only be written while the bus is idle - a running game never idles that
    // long, so the card was left holding an empty file that the next boot then
    // rejected for having the wrong size.
    if (f_open(&flash_image_fil, flash_image_path,
               FA_CREATE_ALWAYS | FA_READ | FA_WRITE) != FR_OK)
        return;

    for (uint32_t off = 0; off < st->array_size; off += FLASH_SD_BLOCK_SIZE)
    {
        uint32_t n = st->array_size - off;
        if (n > FLASH_SD_BLOCK_SIZE) n = FLASH_SD_BLOCK_SIZE;

        memcpy(flash_image_chunk, st->array + off, n);

        UINT written = 0;
        sd_activity_note();
        if (f_write(&flash_image_fil, flash_image_chunk, (UINT)n, &written) != FR_OK ||
            written != n)
        {
            f_close(&flash_image_fil);
            f_unlink(flash_image_path);
            return;
        }
    }

    if (f_sync(&flash_image_fil) != FR_OK)
    {
        f_close(&flash_image_fil);
        f_unlink(flash_image_path);
        return;
    }

    st->store = FLASH_STORE_READY;
}


// Write back one dirty block. Returns true if a block was written.
static bool __not_in_flash_func(flash_store_flush_step)(ascii16x_flash_state_t *st)
{
    for (uint32_t w = 0; w < FLASH_SD_MAP_WORDS; w++)
    {
        uint32_t bits = st->dirty_map[w];
        if (bits == 0u) continue;

        uint32_t bit = (uint32_t)__builtin_ctz(bits);
        uint32_t block = (w << 5) + bit;
        uint32_t off = block << FLASH_SD_BLOCK_SHIFT;

        // Clear before copying out: a program that lands while the block is
        // in flight sets the bit again and is written on the next pass.
        st->dirty_map[w] &= ~(1u << bit);

        if (off >= st->array_size)
            return false;

        uint32_t n = st->array_size - off;
        if (n > FLASH_SD_BLOCK_SIZE) n = FLASH_SD_BLOCK_SIZE;

        memcpy(flash_image_chunk, st->array + off, n);

        UINT written = 0;
        sd_activity_note();
        if (f_lseek(&flash_image_fil, (FSIZE_t)off) != FR_OK ||
            f_write(&flash_image_fil, flash_image_chunk, (UINT)n, &written) != FR_OK ||
            written != n)
        {
            // Put it back so a transient card error does not lose the save.
            st->dirty_map[w] |= 1u << bit;
            st->dirty_pending = true;
            st->dirty_stamp_us = time_us_32();
            return true;
        }

        return true;
    }

    // Nothing left: commit the directory entry and stop.
    f_sync(&flash_image_fil);
    st->dirty_pending = false;
    return false;
}

// Called from the bus loop whenever the MSX is not asking for anything.
// Performs at most one card operation per call and only after the flash has
// been quiet, so the /WAIT stretch each write causes stays spread out.
static inline void __not_in_flash_func(flash_store_service)(ascii16x_flash_state_t *st)
{
    if (!st->dirty_pending || st->erase_active)
        return;
    if (st->store == FLASH_STORE_OFF)
        return;

    uint32_t now = time_us_32();
    if ((now - st->dirty_stamp_us) < FLASH_SD_QUIET_US)
        return;
    if ((now - st->last_write_us) < FLASH_SD_WRITE_GAP_US)
        return;

    st->last_write_us = now;

    (void)flash_store_flush_step(st);

    flash_update_gates(st);
}

// Builds the device for the launched entry: the array in PSRAM, the bank
// cache, the CFI records and the .FLA image sync. Runs once, with the MSX
// still held in /WAIT. writable (ASC16X-FR) always gets a real array, and
// fails (returns false) when none fits. Plain ASC16X asks for none: the device
// is only presented: programs and erases reach the bank cache alone, so they read back but are never kept (fr_state.array is NULL).
// Also returns false when not even the bank cache fits; the caller then serves
// the ROM read-only.
//
// The FM chip profiles borrow the OPLL table arena and reserve the top of the
// PSRAM (fr_arena_busy, psram_mgr.reserved_top). The bank cache then takes the
// arena beyond the chip's own 32 KB (a few slots, still internal SRAM) and a
// writable array cannot grow into the reserved top: that lowers the largest
// ASC16X-FR from 8 MB to 4 MB. MSX-MUSIC owns the arena outright, so there the
// cache lives in PSRAM.
static bool __attribute__((noinline)) ascii16x_flash_setup(uint32_t offset, const char *rom_name, bool writable)
{
    ascii16x_flash_state_t *const st = &fr_state;
    memset(st, 0, sizeof(*st));

    const uint8_t *rom_base;
    uint32_t available_length;

    prepare_rom_source(offset, false, 0u, &rom_base, &available_length);

    // The bank cache normally lives in internal SRAM borrowed from the OPLL
    // table. Claim it before the array so we know whether PSRAM has to be
    // reserved for a cache as well.
    uint8_t *cache_store = ascii16x_borrow_sram_cache();
    uint8_t cache_slots = (uint8_t)ASCII16X_SRAM_SLOTS;
    if (cache_store == NULL)
        cache_store = ascii16x_borrow_chip_arena_cache(&cache_slots);
    uint32_t cache_reserve = (cache_store != NULL) ? 0u : CACHE_SIZE;

    // Size the emulated device like the real thing: a power of two at least
    // as large as the cartridge ROM, so banks past the end of the ROM read
    // as erased (FFh) and out-of-range bank numbers wrap at the device size.
    uint32_t cap = FLASH_MAX_ARRAY_SIZE - cache_reserve - psram_mgr.reserved_top;
    uint32_t array_size = FLASH_MAIN_SECTOR_SIZE;
    while (array_size < active_rom_size && (array_size << 1) <= cap)
        array_size <<= 1;

    // A writable device has to hold the whole ROM. When the PSRAM cannot take
    // an array that large (an 8MB ROM next to the OPL4's sample RAM, say) an
    // ASC16X-FR cannot run: it must always save, so it never degrades into a
    // device that drops writes.
    if (writable && array_size >= active_rom_size)
    {
        // An SD-loaded ROM is already staged in the writable 4MB PSRAM region,
        // so that copy becomes the flash array directly. A flash-resident ROM
        // has to be copied into a region of its own first, which reclaims the
        // PSRAM pool (see psram_prepare_flash_region).
        if (rom_data_in_ram && rom_data == sd_rom_region.ptr && array_size <= sd_rom_region.size)
        {
            st->array = sd_rom_region.ptr;
            if (active_rom_size < array_size)
                memset(st->array + active_rom_size, 0xFFu, array_size - active_rom_size);
        }
        else if (!rom_data_in_ram && psram_prepare_flash_region(array_size))
        {
            st->array = flash_region.ptr;
            uint32_t copied = (active_rom_size < array_size) ? active_rom_size : array_size;
            memcpy(st->array, rom_data + offset, copied);
            if (copied < array_size)
                memset(st->array + copied, 0xFFu, array_size - copied);
        }
    }

    if (writable && st->array == NULL)
        return false;

    const uint8_t *source;
    uint32_t source_length;
    if (st->array != NULL)
    {
        source = st->array;
        source_length = array_size;
    }
    else
    {
        // Plain ASC16X: the flash is only presented, the ROM itself is read
        // through the cache.
        array_size = FLASH_MAIN_SECTOR_SIZE;
        while (array_size < active_rom_size && array_size < FLASH_MAX_ARRAY_SIZE)
            array_size <<= 1;
        source = rom_data + offset;
        source_length = active_rom_size;
    }
    st->array_size = array_size;

    // The array may have reclaimed the pool, so a PSRAM-backed bank cache has
    // to be allocated after it.
    if (cache_store == NULL)
    {
        if (!psram_prepare_rom_cache())
            return false;
        cache_store = rom_sram;
        cache_slots = (uint8_t)(CACHE_SIZE / ASCII16X_SLOT_SIZE);
    }

    // Restore a saved image (or arm creation of one) while the MSX is still
    // held in /WAIT by the caller, so the bank cache below is never filled
    // from a half-restored array. Does nothing without an array.
    flash_store_open(st, rom_name);

    flash_build_cfi(st);

    bcache_init(&st->cache, ASCII16X_SLOT_SIZE, 2, source, source_length,
                cache_store, cache_slots);
    bcache_prefill(&st->cache);

    st->cache.page_slot[0] = bcache_find(&st->cache, 0);
    st->cache.page_slot[1] = st->cache.page_slot[0];

    rom_cached_size = 0;

    flash_update_gates(st);
    return true;
}

// Bus-side view of the device, shared by the plain loop below and the audio
// loops. Only 0x4000-0xBFFF answers; everything else is released.
static inline bool __not_in_flash_func(fr_read_byte)(ascii16x_flash_state_t *st, uint16_t addr, uint8_t *data)
{
    *data = 0xFFu;
    if (addr < 0x4000u || addr > 0xBFFFu)
        return false;

    if (st->read_special)
    {
        if (st->erase_active)
        {
            // Busy status: DQ7 low, DQ6 toggling, DQ3 set (erase timer
            // expired). Any read of the device reports it while erasing.
            st->status_toggle ^= 0x40u;
            *data = 0x08u | st->status_toggle;
        }
        else if (st->flash_state == FLASH_AUTOSELECT)
        {
            *data = flash_autoselect_byte(addr);
        }
        else
        {
            *data = flash_cfi_byte(st, addr);
        }
    }
    else
    {
        uint8_t page_idx = ((addr >> 14) & 0x01u) ? 0u : 1u;
        int8_t slot = st->cache.page_slot[page_idx];
        if (slot >= 0)
            *data = st->cache.slot_base[(uint32_t)slot * st->cache.slot_size + (addr & 0x3FFFu)];
    }
    return true;
}

// Out-of-line entry points for the audio loops (one copy in SRAM, not one per loop).
static bool __no_inline_not_in_flash_func(fr_game_read)(uint16_t addr, uint8_t *data)
{
    return fr_read_byte(&fr_state, addr, data);
}

static void __no_inline_not_in_flash_func(fr_game_write)(uint16_t addr, uint8_t data)
{
    fr_idle_spins = 0;
    handle_ascii16x_flash_write(addr, data, &fr_state);
}

// Erase steps and card write-back for the audio loops, which call it when
// fr_state.idle_work is set: with bus_busy after answering a read (only an
// erase keeps moving), otherwise on an idle pass (a card write also waits for
// the bus to stay quiet).
static void __no_inline_not_in_flash_func(fr_service)(bool bus_busy)
{
    ascii16x_flash_state_t *st = &fr_state;
    if (st->erase_active)
    {
        flash_service_erase(st);
        return;
    }
    if (bus_busy)
    {
        fr_idle_spins = 0;
        return;
    }
    if (++fr_idle_spins > FLASH_SD_BUS_QUIET_SPINS)
    {
        fr_idle_spins = 0;
        flash_store_service(st);
    }
}

// -----------------------------------------------------------------------
// loadrom_ascii16x_flash - ASCII16-X with the FlashROM device (mappers 12 and 22)
// -----------------------------------------------------------------------
// writable (mapper 22) keeps programs and erases and syncs the .FLA image;
// without it (plain mapper 12) the chip is only presented, for ROMs that probe
// for it before saving, and nothing is kept beyond the bank cache.
void __no_inline_not_in_flash_func(loadrom_ascii16x_flash)(uint32_t offset, bool cache_enable,
                                                           const char *rom_name, bool writable)
{
    if (!ascii16x_flash_setup(offset, rom_name, writable))
    {
        // No writable array (ASC16X-FR) or not even the bank cache (ASC16X):
        // fall back to the plain read-only mapper rather than leaving the
        // cartridge dead.
        loadrom_ascii16x(offset, cache_enable);
        return;
    }

    ascii16x_flash_state_t *const st = &fr_state;

    msx_pio_bus_init();

    const uint32_t read_empty  = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_read);
    const uint32_t write_empty = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_write);
    uint32_t idle_spins = 0;

    while (true)
    {
        uint16_t addr;

        // Wait for the next read. This is the latency-critical path: the MSX
        // sits in /WAIT from the moment a read is captured until the token is
        // pushed below, so the loop stays as thin as the read-only mapper's
        // unless the flash device actually needs attention.
        while (true)
        {
            uint32_t fstat = msx_bus.pio->fstat;

            if (!(fstat & read_empty))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                idle_spins = 0;
                break;
            }

            if (!(fstat & write_empty))
            {
                pio_drain_writes_only(handle_ascii16x_flash_write, st);
                idle_spins = 0;
            }
            else if (st->idle_work)
            {
                // An erase is cheap and must keep moving; a card write blocks
                // Core 0 for milliseconds, so it waits for a genuinely quiet
                // bus (the MSX running its save routine from RAM) instead of
                // stalling a game that is executing from the cartridge.
                if (st->erase_active)
                    flash_service_erase(st);
                else if (++idle_spins > FLASH_SD_BUS_QUIET_SPINS)
                {
                    idle_spins = 0;
                    flash_store_service(st);
                }
            }
        }

        pio_drain_writes_only(handle_ascii16x_flash_write, st);

        uint8_t data;
        bool in_window = fr_read_byte(st, addr, &data);

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));

        // Keep an erase moving even while the MSX polls without ever
        // leaving the bus idle.
        if (st->erase_active)
            flash_service_erase(st);
    }
}

// -----------------------------------------------------------------------
// loadrom_planar64 - 64KB Planar ROM (no mapper)
// Linear 64KB ROM mapped at 0x0000-0xFFFF (typical MSX2 boot games like
// Game Master 2). AB header is at 0x4000.
// -----------------------------------------------------------------------
void __no_inline_not_in_flash_func(loadrom_planar64)(uint32_t offset, bool cache_enable)
{
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 65536u, &rom_base, &available_length);

    msx_pio_bus_init();

    while (true)
    {
        wavegame_service_io();
        uint16_t addr = wavegame_get_read_addr();
        wavegame_service_io();

        bool in_window = true; // 64KB linear: drive all reads
        uint8_t data = 0xFFu;
        if (available_length == 0u || addr < available_length)
            data = read_rom_byte(rom_base, addr);

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// -----------------------------------------------------------------------
// Manbow2 mapper - Konami SCC banking + AMD AM29F040B flash emulation
// 8KB banks at 0x4000-0x5FFF / 0x6000-0x7FFF / 0x8000-0x9FFF / 0xA000-0xBFFF.
// Bank-switch writes land at 0x?000-0x?7FF for each page (Konami SCC layout).
// The last 64KB of the ROM (flash offset 0x70000-0x7FFFF) is treated as a
// writable sector emulating the AMD AM29F040B flash chip used by Manbow2 to
// persist save data via the standard JEDEC unlock+program/erase sequence.
// -----------------------------------------------------------------------
enum manbow2_flash_state {
    MBW2_READ = 0,
    MBW2_CMD1,
    MBW2_CMD2,
    MBW2_AUTOSELECT,
    MBW2_PROGRAM,
    MBW2_ERASE_CMD1,
    MBW2_ERASE_CMD2,
    MBW2_ERASE_CMD3
};

typedef struct {
    uint8_t bank_regs[4];
    enum manbow2_flash_state state;
    uint8_t *writable_sram;
    uint32_t writable_offset;
    uint32_t writable_size;
} manbow2_ctx_t;

static inline void __not_in_flash_func(handle_manbow2_write)(uint16_t addr, uint8_t data, void *ctx)
{
    manbow2_ctx_t *mb = (manbow2_ctx_t *)ctx;

    if (addr < 0x4000u || addr > 0xBFFFu)
        return;

    uint8_t page = (uint8_t)((addr - 0x4000u) >> 13);
    uint32_t flash_addr = (uint32_t)mb->bank_regs[page] * 0x2000u + (addr & 0x1FFFu);

    // Konami SCC-style bank latches at 0x?000-0x?7FF of each 8KB page.
    if ((addr & 0x1800u) == 0x1000u)
        mb->bank_regs[page] = data & 0x3Fu;

    // AMD reset
    if (data == 0xF0u)
    {
        mb->state = MBW2_READ;
        return;
    }

    switch (mb->state)
    {
        case MBW2_READ:
            if ((flash_addr & 0x7FFu) == 0x555u && data == 0xAAu)
                mb->state = MBW2_CMD1;
            break;
        case MBW2_CMD1:
            if ((flash_addr & 0x7FFu) == 0x2AAu && data == 0x55u)
                mb->state = MBW2_CMD2;
            else
                mb->state = MBW2_READ;
            break;
        case MBW2_CMD2:
            if      (data == 0xA0u) mb->state = MBW2_PROGRAM;
            else if (data == 0x90u) mb->state = MBW2_AUTOSELECT;
            else if (data == 0x80u) mb->state = MBW2_ERASE_CMD1;
            else                     mb->state = MBW2_READ;
            break;
        case MBW2_PROGRAM:
            if (flash_addr >= mb->writable_offset &&
                flash_addr <  mb->writable_offset + mb->writable_size)
            {
                uint32_t sram_off = flash_addr - mb->writable_offset;
                mb->writable_sram[sram_off] &= data;
            }
            mb->state = MBW2_READ;
            break;
        case MBW2_ERASE_CMD1:
            if ((flash_addr & 0x7FFu) == 0x555u && data == 0xAAu)
                mb->state = MBW2_ERASE_CMD2;
            else
                mb->state = MBW2_READ;
            break;
        case MBW2_ERASE_CMD2:
            if ((flash_addr & 0x7FFu) == 0x2AAu && data == 0x55u)
                mb->state = MBW2_ERASE_CMD3;
            else
                mb->state = MBW2_READ;
            break;
        case MBW2_ERASE_CMD3:
            if (data == 0x30u)
            {
                if (flash_addr >= mb->writable_offset &&
                    flash_addr <  mb->writable_offset + mb->writable_size)
                    memset(mb->writable_sram, 0xFF, mb->writable_size);
            }
            mb->state = MBW2_READ;
            break;
        case MBW2_AUTOSELECT:
            break;
    }
}

// Common Manbow2 setup: caches the first (CACHE_SIZE - writable_size) bytes of
// the ROM into rom_sram (mirrors multirom's strategy) and reserves the tail of
// rom_sram for the emulated 64KB writable AMD flash sector. Returns rom_base /
// writable_sram / available_length to the caller.
static inline void __not_in_flash_func(loadrom_manbow2_setup)(
    uint32_t offset,
    const uint8_t **rom_base_out,
    uint32_t *available_length_out,
    uint8_t **writable_sram_out,
    uint32_t writable_offset,
    uint32_t writable_size)
{
    uint32_t reduced_cache = CACHE_SIZE - writable_size;

    // Limit prepare_rom_source's caching to `reduced_cache` so the tail of
    // rom_sram is left untouched for the writable flash sector.
    rom_cache_capacity = reduced_cache;
    prepare_rom_source(offset, true, 0u, rom_base_out, available_length_out);
    rom_cache_capacity = CACHE_SIZE; // restore default for next ROM type

    uint8_t *writable_sram = &rom_sram[reduced_cache];

    // Seed the writable AMD flash sector mirror from the ROM payload.
    // rom_data points to flash for flash-resident ROMs and to PSRAM for
    // SD-resident ROMs, so a single source path works for both.
    {
        const uint8_t *src = rom_data + offset;

        if (*available_length_out >= writable_offset + writable_size)
        {
            memcpy(writable_sram, src + writable_offset, writable_size);
        }
        else if (*available_length_out > writable_offset)
        {
            uint32_t partial = *available_length_out - writable_offset;
            memcpy(writable_sram, src + writable_offset, partial);
            memset(writable_sram + partial, 0xFF, writable_size - partial);
        }
        else
        {
            memset(writable_sram, 0xFF, writable_size);
        }
    }

    *writable_sram_out = writable_sram;
}

static inline void __not_in_flash_func(handle_ascii16x_write_simple)(uint16_t addr, uint8_t data, uint16_t *bank_regs)
{
    if (addr >= 0x6000u && addr <= 0x67FFu)
        bank_regs[0] = data;
    else if (addr >= 0x7000u && addr <= 0x77FFu)
        bank_regs[1] = data;
}

static void __not_in_flash_func(fmpac_wait_for_expanded_bootstrap)(void)
{
    static const uint8_t bootstrap_rom[] = {
        0x41, 0x42, 0x0A, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xF3, 0xDB, 0xF4, 0xF6, 0x80, 0xD3, 0xF4, 0xC7
    };

    msx_pio_bus_init();

    bool restart_detected = false;
    bool init_called = false;

    while (!restart_detected)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            if (init_called && addr == 0x0000u)
            {
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
                restart_detected = true;
            }
            else
            {
                if (addr >= 0x400Au && addr <= 0x4011u) init_called = true;
                bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu);
                uint8_t data = 0xFFu;
                if (in_window)
                {
                    uint32_t rel = addr - 0x4000u;
                    if (rel < sizeof(bootstrap_rom)) data = bootstrap_rom[rel];
                }
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            }
        }
        else if (init_called && !gpio_get(PIN_RD) && ((gpio_get_all() & 0xFFFFu) == 0x0000u))
        {
            restart_detected = true;
        }
    }

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);
}

void __no_inline_not_in_flash_func(loadrom_fmpac)(uint32_t offset, bool cache_enable, uint8_t mapper)
{
    debug_trace("DBG fmpac enter");
    fmpac_wait_for_expanded_bootstrap();
    debug_trace("DBG fmpac bootstrap done");

    uint8_t bank8_regs[4] = {0, 1, 2, 3};
    uint8_t ascii16_regs[2] = {0, 1};
    uint16_t neo8_regs[6] = {0, 1, 2, 3, 4, 5};
    uint16_t neo16_regs[3] = {0, 1, 2};
    uint16_t ascii16x_regs[2] = {0, 0};

    // ASCII8 (RomAscii8kB) resets all switchable 8 KB windows to block 0.
    if (mapper == 5u)
    {
        bank8_regs[0] = 0; bank8_regs[1] = 0; bank8_regs[2] = 0; bank8_regs[3] = 0;
    }

    const uint8_t *rom_base = NULL;
    uint32_t available_length = 0;
    if ((mapper == 22u || mapper == 12u) && ascii16x_flash_setup(offset, fr_rom_name, mapper == 22u))
    {
        mapper = 22u; // the FlashROM device serves the cartridge
    }
    else
    {
        // No writable array (ASC16X-FR) or not even the bank cache: plain
        // read-only ASCII16-X.
        if (mapper == 22u)
            mapper = 12u;
        prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);
    }
    const uint8_t *fmpac_bios_base = flash_rom + FMPAC_BIOS_FLASH_OFFSET;

    uint8_t subslot_reg = 0x00u;
    memset(&system_fmpac, 0, sizeof(system_fmpac));
    system_fmpac.control = 0x10u;

    bank8_ctx_t bank8_ctx = { .bank_regs = bank8_regs };
    bank8_ctx_t ascii16_ctx = { .bank_regs = ascii16_regs };
    bank16_ctx_t neo8_ctx = { .bank_regs = neo8_regs };
    bank16_ctx_t neo16_ctx = { .bank_regs = neo16_regs };

    debug_trace("DBG fmpac bus init");
    msx_pio_bus_init();
    debug_trace("DBG fmpac start audio out");
    start_msx_music_audio_output();
    debug_trace("DBG fmpac loop start");

    bool read_pending = false;
    uint16_t pending_addr = 0;
    while (true)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
            if (waddr == 0xFFFFu)
            {
                subslot_reg = wdata;
                continue;
            }

            uint8_t page = (waddr >> 14) & 0x03u;
            uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;
            if (active_subslot == 0)
            {
                switch (mapper)
                {
                    case 3:  handle_konamiscc_write(waddr, wdata, &bank8_ctx); break;
                    case 5:  handle_ascii8_write(waddr, wdata, &bank8_ctx); break;
                    case 6:  handle_ascii16_write(waddr, wdata, &ascii16_ctx); break;
                    case 7:  handle_konami_write(waddr, wdata, &bank8_ctx); break;
                    case 8:  handle_neo8_write(waddr, wdata, &neo8_ctx); break;
                    case 9:  handle_neo16_write(waddr, wdata, &neo16_ctx); break;
                    case 12: handle_ascii16x_write_simple(waddr, wdata, ascii16x_regs); break;
                    case 22: fr_game_write(waddr, wdata); break;
                }
            }
            else if (active_subslot == 3)
            {
                fmpac_handle_write(&system_fmpac, waddr, wdata);
            }
        }

        // Core 0 services the MSX I/O bus here, matching the SYSTEM FM-PAC
        // loader. The captor FIFO is eight entries deep, so it has to be
        // emptied by the loop that polls continuously; leaving it to the audio
        // core cost whole bursts of FM register writes.
        {
            uint16_t io_addr;
            uint8_t io_data;
            while (pio_try_get_io_write(&io_addr, &io_data))
            {
                uint8_t port = io_addr & 0xFFu;
                if (main_psg_handle_io_write(port, io_data))
                    continue;
                if (port == MSX_MUSIC_PORT_REG || port == MSX_MUSIC_PORT_DATA)
                {
#if EXPLORER_USB_STDIO_DEBUG
                    fmpac_io_fm_writes++;
#endif
                    atrace_note_opll_write(port, port == MSX_MUSIC_PORT_DATA, io_data);
                    msx_music_write_io(port, io_data);
                }
            }

            while (pio_try_get_io_read(&io_addr))
            {
                pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read,
                                    pio_build_token(false, 0xFFu));
            }
        }

        if (!read_pending && !pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            pending_addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            read_pending = true;
            // /WAIT holds this read. Revisit the write drain before decoding
            // it, including any late-captured 0xFFFF subslot switch.
            continue;
        }
        if (read_pending)
        {
            uint16_t addr = pending_addr;
            uint8_t data = 0xFFu;
            bool in_window = true;

            if (addr == 0xFFFFu)
            {
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;
                if (active_subslot == 0)
                {
                    uint32_t rel = 0;
                    bool mapped = false;

                    switch (mapper)
                    {
                        case 1:
                        case 2:
                            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
                            rel = addr - 0x4000u;
                            break;
                        case 3:
                        case 5:
                        case 7:
                            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
                            if (mapped)
                            {
                                uint32_t block = bank8_regs[(addr - 0x4000u) >> 13];
                                if (available_length != 0u)
                                {
                                    uint32_t nrBlocks = (available_length + 0x1FFFu) >> 13;
                                    if (block >= nrBlocks)
                                        block &= (nrBlocks - 1u);
                                }
                                rel = (block << 13) | (addr & 0x1FFFu);
                            }
                            break;
                        case 4:
                            mapped = (addr <= 0xBFFFu);
                            rel = addr;
                            break;
                        case 6:
                            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
                            if (mapped)
                            {
                                uint32_t block = ascii16_regs[(addr >> 15) & 1u];
                                if (available_length != 0u)
                                {
                                    uint32_t nrBlocks = (available_length + 0x3FFFu) >> 14;
                                    if (block >= nrBlocks)
                                        block &= (nrBlocks - 1u);
                                }
                                rel = (block << 14) | (addr & 0x3FFFu);
                            }
                            break;
                        case 8:
                            mapped = (addr <= 0xBFFFu);
                            if (mapped && (addr >> 13) < 6u)
                                rel = ((uint32_t)(neo8_regs[addr >> 13] & 0x0FFFu) << 13) | (addr & 0x1FFFu);
                            break;
                        case 9:
                            mapped = (addr <= 0xBFFFu);
                            if (mapped && (addr >> 14) < 3u)
                                rel = ((uint32_t)(neo16_regs[addr >> 14] & 0x0FFFu) << 14) | (addr & 0x3FFFu);
                            break;
                        case 12:
                            mapped = true;
                            rel = ((uint32_t)ascii16x_regs[((addr >> 14) & 1u) ? 0u : 1u] << 14) | (addr & 0x3FFFu);
                            break;
                        case 13:
                            mapped = true;
                            rel = addr;
                            break;
                        case 22:
                            // The writable device answers by itself (data stays FFh
                            // outside 4000h-BFFFh, where the cartridge is driven all the same).
                            (void)fr_game_read(addr, &data);
                            break;
                    }

                    if (mapped && (available_length == 0u || rel < available_length))
                        data = read_rom_byte(rom_base, rel);
                }
                else if (active_subslot == 3 && addr >= 0x4000u && addr <= 0x7FFFu)
                {
                    data = fmpac_handle_read(&system_fmpac, fmpac_bios_base, addr);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            read_pending = false;
            if (fr_state.idle_work)
                fr_service(true);
        }
        else if (fr_state.idle_work)
            fr_service(false);

        tight_loop_contents();
    }
}

typedef struct {
    uint8_t mapper;
    const uint8_t *rom_base;
    uint32_t available_length;
    uint8_t bank8_regs[4];
    uint8_t ascii16_regs[2];
    uint16_t neo8_regs[6];
    uint16_t neo16_regs[3];
    uint16_t ascii16x_regs[2];
    uint8_t *manbow2_writable_sram;
    manbow2_ctx_t manbow2;
} external_scc_game_t;

static inline void __not_in_flash_func(external_scc_game_init)(external_scc_game_t *game, uint8_t mapper)
{
    memset(game, 0, sizeof(*game));
    game->mapper = mapper;
    // ASCII8 (RomAscii8kB) resets all switchable 8 KB windows to block 0;
    // the bank-switched mappers (Konami/SCC) keep the linear 0,1,2,3 layout.
    if (mapper == 5u)
    {
        game->bank8_regs[0] = 0;
        game->bank8_regs[1] = 0;
        game->bank8_regs[2] = 0;
        game->bank8_regs[3] = 0;
    }
    else
    {
        game->bank8_regs[0] = 0;
        game->bank8_regs[1] = 1;
        game->bank8_regs[2] = 2;
        game->bank8_regs[3] = 3;
    }
    game->ascii16_regs[0] = 0;
    game->ascii16_regs[1] = 1;
    game->neo8_regs[0] = 0;
    game->neo8_regs[1] = 1;
    game->neo8_regs[2] = 2;
    game->neo8_regs[3] = 3;
    game->neo8_regs[4] = 4;
    game->neo8_regs[5] = 5;
    game->neo16_regs[0] = 0;
    game->neo16_regs[1] = 1;
    game->neo16_regs[2] = 2;
}

static inline void __not_in_flash_func(external_scc_game_write)(external_scc_game_t *game, uint16_t addr, uint8_t data)
{
    bank8_ctx_t bank8_ctx = { .bank_regs = game->bank8_regs };
    bank8_ctx_t ascii16_ctx = { .bank_regs = game->ascii16_regs };
    bank16_ctx_t neo8_ctx = { .bank_regs = game->neo8_regs };
    bank16_ctx_t neo16_ctx = { .bank_regs = game->neo16_regs };

    switch (game->mapper)
    {
        case 3:  handle_konamiscc_write(addr, data, &bank8_ctx); break;
        case 5:  handle_ascii8_write(addr, data, &bank8_ctx); break;
        case 6:  handle_ascii16_write(addr, data, &ascii16_ctx); break;
        case 7:  handle_konami_write(addr, data, &bank8_ctx); break;
        case 8:  handle_neo8_write(addr, data, &neo8_ctx); break;
        case 9:  handle_neo16_write(addr, data, &neo16_ctx); break;
        case 12: handle_ascii16x_write_simple(addr, data, game->ascii16x_regs); break;
        case 14: handle_manbow2_write(addr, data, &game->manbow2); break;
        case 22: fr_game_write(addr, data); break;
    }
}

static inline bool __not_in_flash_func(external_scc_game_read)(external_scc_game_t *game, uint16_t addr, uint8_t *data)
{
    uint32_t rel = 0;
    bool mapped = false;

    switch (game->mapper)
    {
        case 22:
            return fr_game_read(addr, data);
        case 1:
        case 2:
            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
            rel = addr - 0x4000u;
            break;
        case 3:
        case 5:
        case 7:
            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
            if (mapped)
            {
                uint32_t block = game->bank8_regs[(addr - 0x4000u) >> 13];
                if (game->available_length != 0u)
                {
                    uint32_t nrBlocks = (game->available_length + 0x1FFFu) >> 13;
                    if (block >= nrBlocks)
                        block &= (nrBlocks - 1u);
                }
                rel = (block << 13) | (addr & 0x1FFFu);
            }
            break;
        case 4:
            mapped = (addr <= 0xBFFFu);
            rel = addr;
            break;
        case 6:
            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
            if (mapped)
            {
                uint32_t block = game->ascii16_regs[(addr >> 15) & 1u];
                if (game->available_length != 0u)
                {
                    uint32_t nrBlocks = (game->available_length + 0x3FFFu) >> 14;
                    if (block >= nrBlocks)
                        block &= (nrBlocks - 1u);
                }
                rel = (block << 14) | (addr & 0x3FFFu);
            }
            break;
        case 8:
            mapped = (addr <= 0xBFFFu);
            if (mapped && (addr >> 13) < 6u)
                rel = ((uint32_t)(game->neo8_regs[addr >> 13] & 0x0FFFu) << 13) | (addr & 0x1FFFu);
            break;
        case 9:
            mapped = (addr <= 0xBFFFu);
            if (mapped && (addr >> 14) < 3u)
                rel = ((uint32_t)(game->neo16_regs[addr >> 14] & 0x0FFFu) << 14) | (addr & 0x3FFFu);
            break;
        case 12:
            mapped = true;
            rel = ((uint32_t)game->ascii16x_regs[((addr >> 14) & 1u) ? 0u : 1u] << 14) | (addr & 0x3FFFu);
            break;
        case 13:
            mapped = true;
            rel = addr;
            break;
        case 14:
            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
            if (mapped)
            {
                uint8_t page = (uint8_t)((addr - 0x4000u) >> 13);
                rel = (uint32_t)game->manbow2.bank_regs[page] * 0x2000u + (addr & 0x1FFFu);
                if (game->manbow2.state == MBW2_AUTOSELECT)
                {
                    uint32_t id_addr = rel & 0x03u;
                    if      (id_addr == 0x00u) *data = 0x01u;
                    else if (id_addr == 0x01u) *data = 0xA4u;
                    else if (id_addr == 0x02u) *data = (rel >= game->manbow2.writable_offset && rel < game->manbow2.writable_offset + game->manbow2.writable_size) ? 0x00u : 0x01u;
                    else                       *data = 0x00u;
                    return true;
                }
                if (rel >= game->manbow2.writable_offset && rel < game->manbow2.writable_offset + game->manbow2.writable_size)
                {
                    *data = game->manbow2_writable_sram[rel - game->manbow2.writable_offset];
                    return true;
                }
            }
            break;
    }

    if (!mapped)
        return false;

    *data = 0xFFu;
    if (game->available_length == 0u || rel < game->available_length)
        *data = read_rom_byte(game->rom_base, rel);
    return true;
}

static inline bool __not_in_flash_func(external_scc_read)(uint16_t addr, uint8_t *data)
{
    uint32_t base = scc_instance.base_adr;
    if (addr == base ||
        (scc_instance.active && addr >= base + 0x800u && addr <= base + 0x8FFu) ||
        (scc_instance.type == SCC_ENHANCED && (addr & 0xFFFEu) == 0xBFFEu))
    {
        *data = (uint8_t)SCC_read(&scc_instance, addr);
        return true;
    }
    return false;
}

static inline bool __not_in_flash_func(megaram_scc_audio_selected)(void)
{
    return ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC ||
           ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC_PLUS;
}

static inline uint32_t __not_in_flash_func(megaram_scc_type_selected)(void)
{
    return ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC_PLUS ? SCC_ENHANCED : SCC_STANDARD;
}

// MegaRAM SCC lives in the MegaRAM slot, as on a Konami SCC cartridge: it
// overlays base+800h..base+8FFh only while the page holding `base` has the SCC
// bank selected. MegaRAM decodes a bank write anywhere in its 8KB page, so
// every bank write to that page re-evaluates the enable; otherwise switching
// page 2 away through 8000h (not 9000h) left RAM hidden behind the SCC.
static inline bool __not_in_flash_func(megaram_scc_write)(uint16_t addr, uint8_t data)
{
    if (scc_instance.type == SCC_ENHANCED && (addr & 0xFFFEu) == 0xBFFEu)
    {
        SCC_write(&scc_instance, addr, data);
        return false;
    }

    uint32_t base = scc_instance.base_adr;
    if (scc_instance.active && addr >= base + 0x800u && addr <= base + 0x8FFu)
    {
        SCC_write(&scc_instance, addr, data);
        return true;
    }
    if ((addr & 0xE000u) == (base & 0xE000u))
        SCC_write(&scc_instance, base, data);
    return false;
}

static inline bool __not_in_flash_func(megaram_scc_read)(uint16_t addr, uint8_t *data)
{
    uint32_t base = scc_instance.base_adr;
    if (scc_instance.active && addr >= base + 0x800u && addr <= base + 0x8FFu)
    {
        *data = (uint8_t)SCC_read(&scc_instance, addr);
        return true;
    }
    return false;
}

// One-shot setup, kept out of line (flash): inlined, it sits in the SRAM-resident
// game loaders, which have no room to spare.
static void __attribute__((noinline)) external_scc_game_prepare(external_scc_game_t *game, uint32_t offset, bool cache_enable, uint8_t mapper)
{
    external_scc_game_init(game, mapper);

    if (mapper == 22u || mapper == 12u)
    {
        // The FlashROM device serves both ASCII16-X variants: writable for 22,
        // presented but with saves ignored for 12.
        if (ascii16x_flash_setup(offset, fr_rom_name, mapper == 22u))
        {
            game->mapper = 22u;
            return;
        }
        // No writable array (ASC16X-FR) or not even the bank cache: plain
        // read-only ASCII16-X instead of a dead cartridge.
        game->mapper = 12u;
    }

    if (mapper == 14u)
    {
        static const uint32_t WRITABLE_SECTOR_SIZE   = 0x10000u;
        static const uint32_t WRITABLE_SECTOR_OFFSET = 0x70000u;
        loadrom_manbow2_setup(offset, &game->rom_base, &game->available_length, &game->manbow2_writable_sram,
                              WRITABLE_SECTOR_OFFSET, WRITABLE_SECTOR_SIZE);
        game->manbow2.bank_regs[0] = 0;
        game->manbow2.bank_regs[1] = 1;
        game->manbow2.bank_regs[2] = 2;
        game->manbow2.bank_regs[3] = 3;
        game->manbow2.state = MBW2_READ;
        game->manbow2.writable_sram = game->manbow2_writable_sram;
        game->manbow2.writable_offset = WRITABLE_SECTOR_OFFSET;
        game->manbow2.writable_size = WRITABLE_SECTOR_SIZE;
    }
    else
    {
        prepare_rom_source(offset, cache_enable, 0u, &game->rom_base, &game->available_length);
    }
}

void __no_inline_not_in_flash_func(loadrom_external_scc)(uint32_t offset, bool cache_enable, uint8_t mapper, uint32_t scc_type)
{
    fmpac_wait_for_expanded_bootstrap();
    external_scc_game_t game;
    external_scc_game_prepare(&game, offset, cache_enable, mapper);

    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    scc_audio_init_for_type(scc_type);

    i2s_audio_init_scc();
    multicore_launch_core1(core1_scc_audio);

    uint8_t subslot_reg = 0x00u;

    msx_pio_bus_init();

    while (true)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
            if (waddr == 0xFFFFu)
            {
                subslot_reg = wdata;
                continue;
            }

            uint8_t page = (waddr >> 14) & 0x03u;
            uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;
            if (active_subslot == 0)
                external_scc_game_write(&game, waddr, wdata);
            else if (active_subslot == 1)
                SCC_write(&scc_instance, waddr, wdata);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;
                if (active_subslot == 0)
                    in_window = external_scc_game_read(&game, addr, &data);
                else if (active_subslot == 1)
                    in_window = external_scc_read(addr, &data);
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            if (fr_state.idle_work)
                fr_service(true);
        }
        else if (fr_state.idle_work)
            fr_service(false);

        tight_loop_contents();
    }
}

static inline void __not_in_flash_func(sfg_write)(uint16_t addr, uint8_t data)
{
    switch (addr & 0x3FFFu)
    {
        case 0x3FF0u:
            ym2151_select_register(data);
            break;
        case 0x3FF1u:
            ym2151_write_register_data(data);
            break;
        case 0x3FF3u:
            ym2151_midi_irq_vector = data;
            break;
        case 0x3FF4u:
            ym2151_irq_vector = data;
            break;
        case 0x3FF5u:
            ym2151_midi_status |= 0x01u;
            break;
        case 0x3FF6u:
            ym2151_midi_status = 0x03u;
            break;
    }
}

static inline bool __not_in_flash_func(sfg_read)(const uint8_t *bios_base, uint16_t addr, uint8_t *data)
{
    switch (addr & 0x3FFFu)
    {
        case 0x3FF0u:
            *data = 0xFFu;
            return true;
        case 0x3FF1u:
            *data = ym2151_read_status();
            return true;
        case 0x3FF2u:
            *data = 0xFFu;
            return true;
        case 0x3FF5u:
            *data = 0xFFu;
            return true;
        case 0x3FF6u:
            *data = ym2151_midi_status;
            return true;
    }

    if ((addr & 0x3F80u) == 0x3F80u)
    {
        *data = 0xFFu;
        return true;
    }

    *data = bios_base[addr & (SFG_BIOS_VARIANT_SIZE - 1u)];
    return true;
}

// Drain every pending MSX write from the capture FIFO and apply it to the
// active subslot (game mapper in subslot 0, SFG surface in subslot 1). This is
// called both before AND after dequeuing a read address so the read response
// always reflects the most recent bank/subslot state: a bank-switch or ENASLT
// (0xFFFF) write can land between the top-of-loop drain and the read dequeue,
// and servicing the read with the stale state routes the access to the wrong
// bank/device, returning a single corrupt byte. banked8_loop (the plain ASCII8
// path) already re-drains after dequeuing the read; the combined SFG loop must
// do the same or odd-paced ASCII8 games freeze after some time.
static inline void __not_in_flash_func(external_sfg_drain_writes)(external_scc_game_t *game, uint8_t *subslot_reg)
{
    uint16_t waddr;
    uint8_t wdata;
    while (pio_try_get_write(&waddr, &wdata))
    {
        if (waddr == 0xFFFFu)
        {
            *subslot_reg = wdata;
            continue;
        }

        uint8_t page = (waddr >> 14) & 0x03u;
        uint8_t active_subslot = (*subslot_reg >> (page * 2)) & 0x03u;
        if (active_subslot == 0)
            external_scc_game_write(game, waddr, wdata);
        else if (active_subslot == 1)
            sfg_write(waddr, wdata);
    }
}

// -----------------------------------------------------------------------
// OPL4 / MoonSound (YMF278B) audio profile, rendered at 22.05 kHz.
//
// The cartridge keeps serving the selected game ROM through the normal mapper
// code (external_scc_game_*) and additionally answers the MoonSound I/O ports:
//   0xC4/0xC5 FM register select / data, 0xC6/0xC7 FM bank 2,
//   0x7E/0x7F wave register select / data.
// Besides game ROMs it runs next to the Sunrise Nextor SYSTEM entries and .DSK
// images, which start it through system_audio_init_for_sunrise() (the same
// hook as the Makoto). Carnivore2 and MegaRAM entries are not served: their
// mapper/C2/MegaRAM regions would leave no room for the 2 MB sample RAM.
//
// The YMF278B (ymfm) lives on Core 1, which is the only core that touches it.
// Where Core 0 owns the MSX I/O FIFOs (game ROMs and the mapper-style loops) it
// never takes a lock that could stall a ROM read:
//   - host writes are queued by Core 0 and applied by Core 1 before each sample;
//   - the host memory window (wave register 0x06) reads/writes the 2 MB wave ROM
//     and the 2 MB PSRAM sample RAM directly on Core 0;
//   - reads that need the chip (FM status, wave registers) are handed to Core 1
//     after it has applied every earlier write, while /WAIT holds the Z80.
// Where Core 1 owns the FIFOs (the plain Nextor loops, which share it with the
// storage backend) it applies writes and answers reads directly.
// The chip renders 22.05 kHz (OPL4_OUTPUT_STEP=2 in CMakeLists.txt, each sample
// covers two native periods); Core 1 linearly interpolates it to the 44.1 kHz
// I2S stream so the pool handed over by the menu can be reused unchanged.
//
// Memory: the ~17 KB chip state and the queue are built in the borrowed OPLL
// table arena (the profile never creates an OPLL), the 2 MB sample RAM is the top
// of the PSRAM and the 2 MB YRW801-M wave ROM is the hidden flash payload.
// -----------------------------------------------------------------------
#define OPL4_PORT_FM_REG     0xC4u
#define OPL4_PORT_FM_DATA    0xC5u
#define OPL4_PORT_FM2_REG    0xC6u
#define OPL4_PORT_FM2_DATA   0xC7u
#define OPL4_PORT_PCM_REG    0x7Eu
#define OPL4_PORT_PCM_DATA   0x7Fu
#define OPL4_SAMPLE_RAM_SIZE (2u * 1024u * 1024u)
#define OPL4_MEMORY_MASK     0x3FFFFFu
#define OPL4_QUEUE_SIZE      2048u
#define OPL4_QUEUE_MASK      (OPL4_QUEUE_SIZE - 1u)
#define OPL4_QUEUE_FULL_SPINS 4096u
#define OPL4_READ_TIMEOUT_US 20000u
#define OPL4_APPLY_PER_SAMPLE 32u
#define OPL4_ARENA_SIZE      (128u * 1024u)

typedef struct {
    volatile uint32_t head;          // written by Core 0
    volatile uint32_t tail;          // written by Core 1
    volatile uint32_t read_state;    // 0 idle, 1 requested by Core 0, 2 answered by Core 1
    volatile uint32_t read_offset;
    volatile uint32_t read_result;
    uint16_t queue[OPL4_QUEUE_SIZE]; // (port offset << 8) | data
    uint8_t fm_regs[2][256];         // FM data readback shadows (Core 0)
} opl4_shared_t;

static opl4_t opl4_instance;
static opl4_shared_t *opl4_sh;
static bool opl4_ready;
static bool opl4_core1_owns_io;  // Core 1 owns the I/O FIFOs and the chip: no queue, no hand-off
static const uint8_t *opl4_wave_rom;
static uint8_t *opl4_sample_ram;
static struct audio_buffer_pool *opl4_audio_pool;
static bool opl4_audio_started;
static int32_t opl4_prev_out[2];

// Host-visible state owned by Core 0.
static uint8_t opl4_wave_reg;
static uint8_t opl4_wave_reg02;
static uint8_t opl4_wave_addr_hi;
static uint8_t opl4_wave_addr_mid;
static uint8_t opl4_wave_addr_lo;
static uint32_t opl4_mem_addr;
static uint8_t opl4_fm_reg[2];

static uint8_t opl4_port_offset(uint8_t port)
{
    switch (port)
    {
    case OPL4_PORT_FM_REG:    return 0u;
    case OPL4_PORT_FM_DATA:   return 1u;
    case OPL4_PORT_FM2_REG:   return 2u;
    case OPL4_PORT_FM2_DATA:  return 3u;
    case OPL4_PORT_PCM_REG:   return 4u;
    case OPL4_PORT_PCM_DATA:  return 5u;
    default:                  return 0xFFu;
    }
}

// /INT is open-collector and shared with the other cartridges: assert = drive
// low, release = hi-Z. MoonSound replayers pace their tempo from the FM timer.
static void opl4_int_line_drive(bool asserted)
{
    if (asserted)
    {
        gpio_put(PIN_INT, 0);
        gpio_set_dir(PIN_INT, GPIO_OUT);
    }
    else
    {
        gpio_set_dir(PIN_INT, GPIO_IN);
    }
}

static void opl4_queue_write(uint8_t offset, uint8_t data)
{
    if (opl4_core1_owns_io)
    {
        OPL4_Write(&opl4_instance, offset, data);
        return;
    }

    uint32_t head = opl4_sh->head;
    uint32_t next = (head + 1u) & OPL4_QUEUE_MASK;
    uint32_t spins = 0;
    while (next == opl4_sh->tail)
    {
        if (++spins > OPL4_QUEUE_FULL_SPINS)
            return; // Core 1 is not draining: drop rather than stall the bus
        tight_loop_contents();
    }
    opl4_sh->queue[head] = (uint16_t)(((uint16_t)offset << 8) | data);
    __dmb();
    opl4_sh->head = next;
}

static uint8_t opl4_chip_read(uint8_t offset)
{
    if (opl4_core1_owns_io)
        return OPL4_Read(&opl4_instance, offset);

    opl4_sh->read_offset = offset;
    __dmb();
    opl4_sh->read_state = 1u;
    uint32_t start = time_us_32();
    while (opl4_sh->read_state != 2u)
    {
        if ((uint32_t)(time_us_32() - start) > OPL4_READ_TIMEOUT_US)
        {
            opl4_sh->read_state = 0u;
            return 0xFFu;
        }
    }
    uint8_t result = (uint8_t)opl4_sh->read_result;
    opl4_sh->read_state = 0u;
    return result;
}

// Host memory window: 22-bit pointer over the 4 MB map (0-2 MB wave ROM,
// 2-4 MB sample RAM) with auto-increment.
static bool opl4_mem_access_active(void)
{
    return (opl4_wave_reg02 & 0x01u) != 0u;
}

static uint8_t opl4_mem_read(void)
{
    uint32_t addr = opl4_mem_addr & OPL4_MEMORY_MASK;
    uint8_t data = 0xFFu;
    if (addr < YRW801_ROM_SIZE)
        data = opl4_wave_rom[addr];
    else if (addr - YRW801_ROM_SIZE < OPL4_SAMPLE_RAM_SIZE)
        data = ((volatile uint8_t *)opl4_sample_ram)[addr - YRW801_ROM_SIZE];
    opl4_mem_addr = (addr + 1u) & OPL4_MEMORY_MASK;
    return data;
}

static void opl4_mem_write(uint8_t data)
{
    uint32_t addr = opl4_mem_addr & OPL4_MEMORY_MASK;
    if (addr >= YRW801_ROM_SIZE && addr - YRW801_ROM_SIZE < OPL4_SAMPLE_RAM_SIZE)
        ((volatile uint8_t *)opl4_sample_ram)[addr - YRW801_ROM_SIZE] = data;
    opl4_mem_addr = (addr + 1u) & OPL4_MEMORY_MASK;
}

static void opl4_bus_write(uint8_t offset, uint8_t data)
{
    switch (offset)
    {
    case 0u:
    case 2u:
        opl4_fm_reg[offset >> 1] = data;
        opl4_queue_write(offset, data);
        break;
    case 1u:
    case 3u:
        opl4_sh->fm_regs[offset >> 1][opl4_fm_reg[offset >> 1]] = data;
        opl4_queue_write(offset, data);
        break;
    case 4u:
        opl4_wave_reg = data;
        opl4_queue_write(4u, data);
        break;
    case 5u:
        switch (opl4_wave_reg)
        {
        case 0x02u:
            opl4_wave_reg02 = data & 0x1Fu;
            opl4_queue_write(5u, data);
            break;
        case 0x03u:
            opl4_wave_addr_hi = data & 0x3Fu;
            break;
        case 0x04u:
            opl4_wave_addr_mid = data;
            break;
        case 0x05u:
            opl4_wave_addr_lo = data;
            opl4_mem_addr = (((uint32_t)opl4_wave_addr_hi << 16) | ((uint32_t)opl4_wave_addr_mid << 8) |
                             (uint32_t)opl4_wave_addr_lo) & OPL4_MEMORY_MASK;
            break;
        case 0x06u:
            if (opl4_mem_access_active())
                opl4_mem_write(data);
            else
                opl4_queue_write(5u, data);
            break;
        default:
            opl4_queue_write(5u, data);
            break;
        }
        break;
    default:
        break;
    }
}

static uint8_t opl4_bus_read(uint8_t offset)
{
    switch (offset)
    {
    case 0u:
        return opl4_chip_read(0u);               // status: timer flags and the one-shot chip ID
    case 1u:
        return opl4_sh->fm_regs[0][opl4_fm_reg[0]];
    case 3u:
        return opl4_sh->fm_regs[1][opl4_fm_reg[1]];
    case 5u:
        switch (opl4_wave_reg)
        {
        case 0x03u: return opl4_wave_addr_hi;
        case 0x04u: return opl4_wave_addr_mid;
        case 0x05u: return opl4_wave_addr_lo;
        case 0x06u: return opl4_mem_access_active() ? opl4_mem_read() : 0xFFu;
        default:    return opl4_chip_read(5u);   // device ID and the other wave registers
        }
    default:
        return 0xFFu;
    }
}

static bool opl4_handle_io_write(uint8_t port, uint8_t data)
{
    uint8_t offset = opl4_port_offset(port);
    if (!opl4_ready || offset == 0xFFu)
        return false;
    opl4_bus_write(offset, data);
    return true;
}

static bool opl4_handle_io_read(uint8_t port, uint8_t *data)
{
    uint8_t offset = opl4_port_offset(port);
    if (!opl4_ready || offset == 0xFFu)
        return false;
    *data = opl4_bus_read(offset);
    return true;
}

// Apply the I/O writes captured so far and answer the reads waiting on /WAIT.
// Every other port is released untouched. Kept in flash (the game loop only
// calls it when a capture FIFO has data) to spare the scarce internal SRAM.
static void __attribute__((noinline)) opl4_service_io(void)
{
    uint16_t write_addr;
    uint16_t read_addr;
    uint8_t io_data;

    while (pio_try_get_io_write(&write_addr, &io_data))
        (void)opl4_handle_io_write((uint8_t)write_addr, io_data);

    while (pio_try_get_io_read(&read_addr))
    {
        // The Z80 is sequential, so every write issued before this read has
        // already been captured: apply it first so OUT-then-IN stays coherent.
        // The drain has its own address variable, the read address must survive it.
        while (pio_try_get_io_write(&write_addr, &io_data))
            (void)opl4_handle_io_write((uint8_t)write_addr, io_data);

        uint8_t data = 0xFFu;
        bool respond = opl4_handle_io_read((uint8_t)read_addr, &data);
        io_read_respond(respond, data);
    }
}

static void __attribute__((noinline)) opl4_core1_apply_writes(uint32_t budget)
{
    uint32_t tail = opl4_sh->tail;
    while (budget-- != 0u && tail != opl4_sh->head)
    {
        uint16_t entry = opl4_sh->queue[tail];
        OPL4_Write(&opl4_instance, entry >> 8, (uint8_t)entry);
        tail = (tail + 1u) & OPL4_QUEUE_MASK;
        opl4_sh->tail = tail;
    }
}

// What Core 1 does between two samples: apply queued writes and answer a read
// request from Core 0, or, where Core 1 owns the I/O FIFOs, serve the bus.
static void __attribute__((noinline)) opl4_core1_service(void)
{
    if (opl4_core1_owns_io)
    {
        opl4_service_io();
        return;
    }

    opl4_core1_apply_writes(OPL4_APPLY_PER_SAMPLE);
    if (opl4_sh->read_state == 1u)
    {
        opl4_core1_apply_writes(OPL4_QUEUE_SIZE);
        opl4_sh->read_result = OPL4_Read(&opl4_instance, opl4_sh->read_offset);
        __dmb();
        opl4_sh->read_state = 2u;
    }
}

// Renders at most one 44.1 kHz output buffer (two output frames per chip
// sample). Called in a loop by the dedicated Core 1 and from the shared
// storage/audio Core 1 of the SYSTEM loops. I/O is serviced first, and between
// samples, even when no buffer is free: /WAIT is held on every I/O read until
// it is answered.
static void opl4_audio_service_buffer(void)
{
    if (!opl4_ready)
        return;

    opl4_core1_service();

    if (!opl4_audio_started || !opl4_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(opl4_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (uint32_t frame = 0; frame < SCC_AUDIO_BUFFER_SAMPLES; frame += 2u)
    {
        opl4_core1_service();

        int32_t out[2];
        OPL4_Clock(&opl4_instance, out);
        samples[frame * 2]     = apply_audio_volume((opl4_prev_out[0] + out[0]) >> 1);
        samples[frame * 2 + 1] = apply_audio_volume((opl4_prev_out[1] + out[1]) >> 1);
        samples[frame * 2 + 2] = apply_audio_volume(out[0]);
        samples[frame * 2 + 3] = apply_audio_volume(out[1]);
        opl4_prev_out[0] = out[0];
        opl4_prev_out[1] = out[1];
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(opl4_audio_pool, buffer);
}

// Like the OPM core, the synthesis runs from flash (XIP) on Core 1.
static void __attribute__((noinline)) core1_opl4_audio(void)
{
    while (true)
    {
        opl4_audio_service_buffer();
        tight_loop_contents();
    }
}

static void opl4_audio_init(void)
{
    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        opl4_audio_pool = handoff_pool;
        opl4_audio_started = true;
        return;
    }

    static audio_format_t opl4_audio_format = {
        .sample_freq = 44100,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };
    static struct audio_buffer_format opl4_producer_format = {
        .format = &opl4_audio_format,
        .sample_stride = 4,
    };

    opl4_audio_pool = audio_new_producer_pool(&opl4_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        opl4_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config opl4_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    opl4_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&opl4_audio_format, &opl4_i2s_config);
    audio_i2s_connect(opl4_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    opl4_audio_started = true;
}

// Builds the chip, wave ROM and sample RAM. Returns false when memory for any
// of them is missing, in which case the game runs without OPL4 audio.
static bool opl4_prepare(void)
{
    if (!psram_bring_up_once())
        return false;
    const uint32_t sample_ram_offset = PSRAM_TOTAL_SIZE - OPL4_SAMPLE_RAM_SIZE;
    if (psram_mgr.next_free > sample_ram_offset)
        return false;
    psram_mgr.reserved_top = OPL4_SAMPLE_RAM_SIZE; // nothing allocated later may overlap it
    opl4_sample_ram = (uint8_t *)(PSRAM_BASE_ADDR + sample_ram_offset);
    opl4_wave_rom = flash_rom + YRW801_FLASH_OFFSET;

    uint8_t *arena = OPLL_borrow_table_memory(OPL4_ARENA_SIZE);
    if (!arena)
        return false;
    uintptr_t chip_at = ((uintptr_t)arena + 15u) & ~(uintptr_t)15u;
    uintptr_t shared_at = (chip_at + OPL4_StateSize() + 15u) & ~(uintptr_t)15u;
    if (shared_at + sizeof(opl4_shared_t) > (uintptr_t)arena + FM_ARENA_CHIP_LIMIT)
        return false;
    if (!OPL4_Attach((void *)chip_at, OPL4_StateSize()))
        return false;
    opl4_sh = (opl4_shared_t *)shared_at;
    memset(opl4_sh, 0, sizeof(*opl4_sh));

    gpio_init(PIN_INT);
    gpio_put(PIN_INT, 0);
    gpio_set_dir(PIN_INT, GPIO_IN);
    opl4_set_irq_line_callback(opl4_int_line_drive);

    OPL4_Reset(&opl4_instance, opl4_wave_rom, YRW801_ROM_SIZE, opl4_sample_ram, OPL4_SAMPLE_RAM_SIZE);
    opl4_prev_out[0] = 0;
    opl4_prev_out[1] = 0;
    opl4_wave_reg = opl4_wave_reg02 = 0;
    opl4_wave_addr_hi = opl4_wave_addr_mid = opl4_wave_addr_lo = 0;
    opl4_mem_addr = 0;
    opl4_fm_reg[0] = opl4_fm_reg[1] = 0;
    return true;
}

// Prepares the chip, brings up the wait-reads I/O responder and the audio
// output, and marks the profile ready. Returns false (profile off, bus
// untouched) when memory for the chip or the sample RAM is missing.
static bool opl4_start(bool core1_owns_io)
{
    opl4_ready = false;
    if (!opl4_prepare())
        return false;

    opl4_core1_owns_io = core1_owns_io;
    opl4_audio_init();
    // The wait-reads responder holds /WAIT on every I/O read until the Pico
    // answers it, so it is only installed once the chip is ready to answer.
    msx_pio_io_bus_init();
    __dmb();
    opl4_ready = true;
    return true;
}

// -----------------------------------------------------------------------
// MSX-AUDIO (Yamaha Y8950) audio profile, at the chip's native 49716 Hz.
//
// A Philips Music Module with the MSXPro expansion: a Y8950 on ports
// 0xC0 (register select / status) and 0xC1 (data), with 256 KB of ADPCM-B
// sample RAM. Every entry that carries the profile also serves the
// NMS-1205 BIOS (hidden 48 KB flash payload) with its two 4 KB work RAM blocks in
// a subslot of their own, so CALL AUDIO and software that looks for the card's
// header find it; the cartridge is an expanded slot for that, laid out like the
// SFG's: the game or the Nextor kernel first, the BIOS in the next free subslot
// (1 for game ROMs, 2 for Nextor, 3 with Nextor WiFi or for Carnivore2).
//
// It is built like the OPL4 profile, with the same ownership rules: the chip
// (ymfm) is touched only by Core 1. Where Core 0 owns the MSX I/O FIFOs (game
// ROMs and the mapper-style loops) it queues host writes and hands the reads
// that need the chip (status flags, ADPCM data) to Core 1 after it has applied
// every earlier write, while /WAIT holds the Z80; where Core 1 owns the FIFOs
// (the plain Nextor loops) it serves the bus itself. Unlike the OPL4 there is no
// half-rate rendering: the Y8950 costs about half of the YM2151 core Explorer
// already runs, so each generated sample is one native sample and the I2S stream
// is retuned to 49716 Hz, as the MSX-MUSIC profile does. The Y8950 is mono: the
// sample goes to both channels.
//
// Memory: the chip state, the queue and (at its end) the 8 KB of BIOS work RAM are
// built in the borrowed OPLL table
// arena (shared with the other chip profiles, never used together); the 256 KB
// ADPCM RAM is the top of the PSRAM when it is free (otherwise ADPCM-B reads
// 0xFF and the profile still runs).
// -----------------------------------------------------------------------
#define MSXAUDIO_PORT_ADDR      0xC0u
#define MSXAUDIO_PORT_DATA      0xC1u
#define MSXAUDIO_SAMPLE_RATE    49716u   // Y8950 clock 3.579545 MHz / 72
#define MSXAUDIO_RAM_SIZE       (256u * 1024u)
#define MSXAUDIO_ARENA_SIZE     (128u * 1024u)
#define MSXAUDIO_BIOS_RAM_SIZE  (8u * 1024u)
#define MSXAUDIO_QUEUE_SIZE     2048u
#define MSXAUDIO_QUEUE_MASK     (MSXAUDIO_QUEUE_SIZE - 1u)
#define MSXAUDIO_QUEUE_FULL_SPINS 4096u
#define MSXAUDIO_READ_TIMEOUT_US 20000u
#define MSXAUDIO_APPLY_PER_SAMPLE 32u

typedef struct {
    volatile uint32_t head;          // written by Core 0
    volatile uint32_t tail;          // written by Core 1
    volatile uint32_t read_state;    // 0 idle, 1 requested by Core 0, 2 answered by Core 1
    volatile uint32_t read_offset;
    volatile uint32_t read_result;
    uint16_t queue[MSXAUDIO_QUEUE_SIZE]; // (port offset << 8) | data
} msxaudio_shared_t;

static msxaudio_shared_t *msxaudio_sh;
static struct audio_buffer_pool *msxaudio_audio_pool;
static bool msxaudio_audio_started;
static bool msxaudio_ready;
static bool msxaudio_core1_owns_io;  // Core 1 owns the I/O FIFOs and the chip: no queue, no hand-off
static uint8_t *msxaudio_bios_ram;   // two 4 KB work RAM blocks (0x3000/0x7000 and 0xB000/0xF000), in the arena
static const uint8_t *msxaudio_bios_rom; // hidden 48 KB BIOS in flash; image offset == Z80 address
static uint8_t msxaudio_subslot_reg;     // game-ROM loop only: the sunrise/C2 loops keep their own

static void __attribute__((noinline)) msxaudio_queue_write(uint8_t offset, uint8_t data)
{
    if (msxaudio_core1_owns_io)
    {
        Y8950_Write(offset, data);
        return;
    }

    uint32_t head = msxaudio_sh->head;
    uint32_t next = (head + 1u) & MSXAUDIO_QUEUE_MASK;
    uint32_t spins = 0;
    while (next == msxaudio_sh->tail)
    {
        if (++spins > MSXAUDIO_QUEUE_FULL_SPINS)
            return; // Core 1 is not draining: drop rather than stall the bus
        tight_loop_contents();
    }
    msxaudio_sh->queue[head] = (uint16_t)(((uint16_t)offset << 8) | data);
    __dmb();
    msxaudio_sh->head = next;
}

static uint8_t __attribute__((noinline)) msxaudio_chip_read(uint8_t offset)
{
    if (msxaudio_core1_owns_io)
        return Y8950_Read(offset);

    msxaudio_sh->read_offset = offset;
    __dmb();
    msxaudio_sh->read_state = 1u;
    uint32_t start = time_us_32();
    while (msxaudio_sh->read_state != 2u)
    {
        if ((uint32_t)(time_us_32() - start) > MSXAUDIO_READ_TIMEOUT_US)
        {
            msxaudio_sh->read_state = 0u;
            return 0xFFu;
        }
    }
    uint8_t result = (uint8_t)msxaudio_sh->read_result;
    msxaudio_sh->read_state = 0u;
    return result;
}

static bool msxaudio_handle_io_write(uint8_t port, uint8_t data)
{
    if (!msxaudio_ready || (port != MSXAUDIO_PORT_ADDR && port != MSXAUDIO_PORT_DATA))
        return false;
    msxaudio_queue_write((uint8_t)(port & 1u), data);
    return true;
}

static bool msxaudio_handle_io_read(uint8_t port, uint8_t *data)
{
    if (!msxaudio_ready || (port != MSXAUDIO_PORT_ADDR && port != MSXAUDIO_PORT_DATA))
        return false;
    *data = msxaudio_chip_read((uint8_t)(port & 1u));
    return true;
}

// Apply the I/O writes captured so far and answer the reads waiting on /WAIT.
// The write drain has its own address variable: the read address must survive it.
static void __attribute__((noinline)) msxaudio_service_io(void)
{
    uint16_t write_addr;
    uint16_t read_addr;
    uint8_t io_data;

    while (pio_try_get_io_write(&write_addr, &io_data))
        (void)msxaudio_handle_io_write((uint8_t)write_addr, io_data);

    while (pio_try_get_io_read(&read_addr))
    {
        // Every write issued before this read is already captured: apply it
        // first so OUT-then-IN stays coherent.
        while (pio_try_get_io_write(&write_addr, &io_data))
            (void)msxaudio_handle_io_write((uint8_t)write_addr, io_data);

        uint8_t data = 0xFFu;
        bool respond = msxaudio_handle_io_read((uint8_t)read_addr, &data);
        io_read_respond(respond, data);
    }
}

static void __attribute__((noinline)) msxaudio_core1_apply_writes(uint32_t budget)
{
    uint32_t tail = msxaudio_sh->tail;
    while (budget-- != 0u && tail != msxaudio_sh->head)
    {
        uint16_t entry = msxaudio_sh->queue[tail];
        Y8950_Write(entry >> 8, (uint8_t)entry);
        tail = (tail + 1u) & MSXAUDIO_QUEUE_MASK;
        msxaudio_sh->tail = tail;
    }
}

// What Core 1 does between two samples: apply queued writes and answer a read
// request from Core 0, or, where Core 1 owns the I/O FIFOs, serve the bus.
static void __attribute__((noinline)) msxaudio_core1_service(void)
{
    if (msxaudio_core1_owns_io)
    {
        msxaudio_service_io();
        return;
    }

    msxaudio_core1_apply_writes(MSXAUDIO_APPLY_PER_SAMPLE);
    if (msxaudio_sh->read_state == 1u)
    {
        msxaudio_core1_apply_writes(MSXAUDIO_QUEUE_SIZE);
        msxaudio_sh->read_result = Y8950_Read(msxaudio_sh->read_offset);
        __dmb();
        msxaudio_sh->read_state = 2u;
    }
}

// Renders one 49716 Hz output buffer. Called in a loop by the dedicated Core 1
// and from the shared storage/audio Core 1 of the SYSTEM loops. I/O is serviced
// first, and between samples, even when no buffer is free: /WAIT is held on
// every I/O read until it is answered.
static void msxaudio_audio_service_buffer(void)
{
    if (!msxaudio_ready)
        return;

    msxaudio_core1_service();

    if (!msxaudio_audio_started || !msxaudio_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(msxaudio_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (uint32_t frame = 0; frame < SCC_AUDIO_BUFFER_SAMPLES; frame++)
    {
        msxaudio_core1_service();

        int16_t sample = apply_audio_volume(Y8950_Clock());
        samples[frame * 2] = sample;
        samples[frame * 2 + 1] = sample;
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(msxaudio_audio_pool, buffer);
}

// Like the OPM core, the synthesis runs from flash (XIP) on Core 1.
static void __attribute__((noinline)) core1_msxaudio_audio(void)
{
    while (true)
    {
        msxaudio_audio_service_buffer();
        tight_loop_contents();
    }
}

static void msxaudio_audio_init(void)
{
    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        // pico_audio_i2s retunes the PIO from the pool's format on the next
        // take/give, so writing the rate in place is enough (see
        // msx_music_audio_init(), which does the same with 49716 Hz).
        ((audio_format_t *)handoff_pool->format)->sample_freq = MSXAUDIO_SAMPLE_RATE;
        msxaudio_audio_pool = handoff_pool;
        msxaudio_audio_started = true;
        return;
    }

    static audio_format_t msxaudio_audio_format = {
        .sample_freq = MSXAUDIO_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };
    static struct audio_buffer_format msxaudio_producer_format = {
        .format = &msxaudio_audio_format,
        .sample_stride = 4,
    };

    msxaudio_audio_pool = audio_new_producer_pool(&msxaudio_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        msxaudio_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config msxaudio_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    msxaudio_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&msxaudio_audio_format, &msxaudio_i2s_config);
    audio_i2s_connect(msxaudio_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    msxaudio_audio_started = true;
}

// The Philips NMS-1205 BIOS subslot ("Normal0000" mapping): the 48 KB BIOS sits at
// its own address in the 64 KB slot, with work RAM in the 0x3000 and 0xB000
// blocks (mirrored 0x4000 higher) and 0xC000-0xEFFF unmapped.
static bool __no_inline_not_in_flash_func(msxaudio_bios_read)(uint16_t addr, uint8_t *data)
{
    if (!msxaudio_bios_ram) // the chip could not be built: the subslot stays empty
        return false;
    switch (addr >> 12)
    {
    case 0x3:
    case 0x7:
        *data = msxaudio_bios_ram[addr & 0x0FFFu];
        return true;
    case 0xB:
    case 0xF:
        *data = msxaudio_bios_ram[0x1000u + (addr & 0x0FFFu)];
        return true;
    case 0xC:
    case 0xD:
    case 0xE:
        return false;
    default:
        *data = msxaudio_bios_rom[addr];
        return true;
    }
}

static void __no_inline_not_in_flash_func(msxaudio_bios_write)(uint16_t addr, uint8_t data)
{
    if (!msxaudio_bios_ram)
        return;
    switch (addr >> 12)
    {
    case 0x3:
    case 0x7:
        msxaudio_bios_ram[addr & 0x0FFFu] = data;
        break;
    case 0xB:
    case 0xF:
        msxaudio_bios_ram[0x1000u + (addr & 0x0FFFu)] = data;
        break;
    }
}

static void __no_inline_not_in_flash_func(bios_slot_write)(uint16_t addr, uint8_t data)
{
    if (msxaudio_bios_slot)
        msxaudio_bios_write(addr, data);
    else
        sfg_write(addr, data);
}

static bool __no_inline_not_in_flash_func(bios_slot_read)(const uint8_t *sfg_bios_base, uint16_t addr, uint8_t *data)
{
    if (msxaudio_bios_slot)
        return msxaudio_bios_read(addr, data);
    return sfg_read(sfg_bios_base, addr, data);
}

// Builds the chip and attaches the ADPCM RAM. Returns false when the arena is
// too small, in which case the entry runs without MSX-AUDIO.
static bool msxaudio_prepare(void)
{
    uint8_t *ram = NULL;
    if (psram_bring_up_once())
    {
        const uint32_t ram_offset = PSRAM_TOTAL_SIZE - MSXAUDIO_RAM_SIZE;
        if (psram_mgr.next_free <= ram_offset)
        {
            psram_mgr.reserved_top = MSXAUDIO_RAM_SIZE; // nothing allocated later may overlap it
            ram = (uint8_t *)(PSRAM_BASE_ADDR + ram_offset);
        }
    }

    uint8_t *arena = OPLL_borrow_table_memory(MSXAUDIO_ARENA_SIZE);
    if (!arena)
        return false;
    uintptr_t chip_at = ((uintptr_t)arena + 15u) & ~(uintptr_t)15u;
    uintptr_t shared_at = (chip_at + Y8950_StateSize() + 15u) & ~(uintptr_t)15u;
    // The BIOS work RAM takes the end of the arena.
    uintptr_t bios_ram_at = (uintptr_t)arena + MSXAUDIO_ARENA_SIZE - MSXAUDIO_BIOS_RAM_SIZE;
    if (shared_at + sizeof(msxaudio_shared_t) > (uintptr_t)arena + FM_ARENA_CHIP_LIMIT)
        return false;
    if (!Y8950_Attach((void *)chip_at, Y8950_StateSize()))
        return false;
    msxaudio_sh = (msxaudio_shared_t *)shared_at;
    memset(msxaudio_sh, 0, sizeof(*msxaudio_sh));
    msxaudio_bios_ram = (uint8_t *)bios_ram_at;
    memset(msxaudio_bios_ram, 0, MSXAUDIO_BIOS_RAM_SIZE);
    msxaudio_bios_rom = flash_rom + MSXAUDIO_BIOS_FLASH_OFFSET;

    gpio_init(PIN_INT);
    gpio_put(PIN_INT, 0);
    gpio_set_dir(PIN_INT, GPIO_IN);
    Y8950_SetIrqCallback(opl4_int_line_drive);

    Y8950_Reset(ram, ram ? MSXAUDIO_RAM_SIZE : 0u);
    return true;
}

// Prepares the chip, brings up the wait-reads I/O responder and the audio
// output, and marks the profile ready. Returns false (profile off, bus
// untouched) when the chip cannot be built.
static bool msxaudio_start(bool core1_owns_io)
{
    msxaudio_ready = false;
    if (!msxaudio_prepare())
        return false;

    msxaudio_core1_owns_io = core1_owns_io;
    msxaudio_audio_init();
    // The wait-reads responder holds /WAIT on every I/O read until the Pico
    // answers it, so it is only installed once the chip is ready to answer.
    msx_pio_io_bus_init();
    __dmb();
    msxaudio_ready = true;
    return true;
}

static void core1_makoto_audio(void)
{
    while (true)
    {
        makoto_audio_service_buffer();
        tight_loop_contents();
    }
}

// Apply the I/O captured so far and answer the reads waiting on /WAIT. Core 0
// owns the FIFOs here; the chip itself is fed through the Makoto queue.
static void __attribute__((noinline)) makoto_core0_service_io(void)
{
    uint16_t io_addr;
    uint16_t wr_addr;
    uint8_t io_data;

    while (pio_try_get_io_write(&wr_addr, &io_data))
        makoto_handle_io_write((uint8_t)wr_addr, io_data);

    while (pio_try_get_io_read(&io_addr))
    {
        // The Z80 is sequential, so every write issued before this read has
        // already been captured: apply it first so OUT-then-IN stays coherent.
        while (pio_try_get_io_write(&wr_addr, &io_data))
            makoto_handle_io_write((uint8_t)wr_addr, io_data);

        uint8_t data = 0xFFu;
        bool respond = makoto_handle_io_read((uint8_t)io_addr, &data);
        io_read_respond(respond, data);
    }
}

// The service hook is volatile and never null: with a plain pointer and a
// "chip is on" flag, GCC -O3 unswitches the loop and devirtualises the call into
// several copies of it, doubling a function that lives in scarce SRAM.
static void __attribute__((noinline)) fm_service_idle(void)
{
}

// One out-of-line copy of the mapper write dispatch for the loop below, which
// drains writes at two points: inlining it twice costs about 1 KB of SRAM.
// With the MSX-AUDIO profile the cartridge is an expanded slot: the game sits in
// subslot 0 and the BIOS in subslot 1, like the SFG's.
static void __no_inline_not_in_flash_func(fm_game_write)(external_scc_game_t *game, uint16_t addr, uint8_t data)
{
    if (msxaudio_bios_slot)
    {
        if (addr == 0xFFFFu)
        {
            msxaudio_subslot_reg = data;
            return;
        }
        uint8_t sub = (msxaudio_subslot_reg >> ((addr >> 14) * 2)) & 0x03u;
        if (sub == 1u)
        {
            msxaudio_bios_write(addr, data);
            return;
        }
        if (sub != 0u)
            return;
    }
    external_scc_game_write(game, addr, data);
}

static bool __no_inline_not_in_flash_func(fm_game_read)(external_scc_game_t *game, uint16_t addr, uint8_t *data)
{
    if (msxaudio_bios_slot)
    {
        if (addr == 0xFFFFu)
        {
            *data = (uint8_t)~msxaudio_subslot_reg;
            return true;
        }
        uint8_t sub = (msxaudio_subslot_reg >> ((addr >> 14) * 2)) & 0x03u;
        if (sub == 1u)
            return msxaudio_bios_read(addr, data);
        if (sub != 0u)
            return false;
    }
    return external_scc_game_read(game, addr, data);
}

// Game ROMs: the selected ROM is served through the normal mapper code while
// the FM profile (OPL4, MSX-AUDIO or Makoto) answers its I/O ports. One loop
// serves all three: it runs from SRAM, which is too scarce for a copy each.
// Core 0 owns the I/O FIFOs here; the chip itself lives on Core 1.
void __no_inline_not_in_flash_func(loadrom_external_fm)(uint32_t offset, bool cache_enable, uint8_t mapper, audio_mode_t mode)
{
    // The MSX-AUDIO BIOS needs an expanded slot, which the MSX only recognises
    // after the bootstrap restart (same sequence as the SFG).
    msxaudio_bios_slot = (mode == AUDIO_MODE_MSX_AUDIO);
    msxaudio_subslot_reg = 0u;
    if (msxaudio_bios_slot)
        fmpac_wait_for_expanded_bootstrap();

    external_scc_game_t game;
    if (mapper == 22u || mapper == 12u)
    {
        // ASC16X/ASC16X-FR next to a chip: the chip owns the OPLL table arena and the
        // top of the PSRAM, so the device is sized and cached around them. The
        // chip prepares its own memory afterwards, finding the same reservation.
        fr_arena_busy = true;
        // The chip's state stays in the first 32 KB; the cache takes what is
        // left, less the MSX-AUDIO BIOS work RAM at the end of the arena.
        fr_arena_cache_slots = (uint8_t)(((OPL4_ARENA_SIZE - FM_ARENA_CHIP_LIMIT -
                                           (mode == AUDIO_MODE_MSX_AUDIO ? MSXAUDIO_BIOS_RAM_SIZE : 0u)) /
                                          ASCII16X_SLOT_SIZE));
        psram_mgr.reserved_top = (mode == AUDIO_MODE_OPL4_22K) ? OPL4_SAMPLE_RAM_SIZE
                                                               : MAKOTO_ADPCM_RAM_SIZE;
    }
    external_scc_game_prepare(&game, offset, cache_enable, mapper);

    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    void (*service_io)(void) = opl4_service_io;
    void (*core1_task)(void) = core1_opl4_audio;
    bool fm_on;
    if (mode == AUDIO_MODE_MSX_AUDIO)
    {
        service_io = msxaudio_service_io;
        core1_task = core1_msxaudio_audio;
        fm_on = msxaudio_start(false);
    }
    else if (mode == AUDIO_MODE_MAKOTO_OPNA)
    {
        service_io = makoto_core0_service_io;
        core1_task = core1_makoto_audio;
        makoto_init(false);
        fm_on = makoto_ready;
        if (fm_on)
        {
            ym2151_audio_init();
            fm_on = ym2151_audio_pool != NULL;
        }
    }
    else
    {
        fm_on = opl4_start(false);
    }
    if (fm_on)
        multicore_launch_core1(core1_task);
    else
        service_io = fm_service_idle;
    void (*volatile service_hook)(void) = service_io;
    msx_pio_bus_init();

    while (true)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
            fm_game_write(&game, waddr, wdata);

        if (!pio_sm_is_rx_fifo_empty(msx_io_bus.pio_write, msx_io_bus.sm_io_write) ||
            !pio_sm_is_rx_fifo_empty(msx_io_bus.pio_read, msx_io_bus.sm_io_read))
        {
            service_hook();
            fr_idle_spins = 0; // chip I/O counts as bus activity for the FlashROM write-back
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);

            // A bank switch can land between the drain above and this read.
            while (pio_try_get_write(&waddr, &wdata))
                fm_game_write(&game, waddr, wdata);

            uint8_t data = 0xFFu;
            bool in_window = fm_game_read(&game, addr, &data);
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            if (fr_state.idle_work)
                fr_service(true);
        }
        else if (fr_state.idle_work)
            fr_service(false);

        tight_loop_contents();
    }
}

void __no_inline_not_in_flash_func(loadrom_external_sfg)(uint32_t offset, bool cache_enable, uint8_t mapper, ym2151_sfg_variant_t variant)
{
    fmpac_wait_for_expanded_bootstrap();

    external_scc_game_t game;
    external_scc_game_prepare(&game, offset, cache_enable, mapper);

    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    ym2151_init(variant);
    start_ym2151_audio_output();

    const uint32_t sfg_variant_offset = (variant == YM2151_SFG01) ? SFG_BIOS_VARIANT_SIZE : 0u;
    const uint8_t *sfg_bios_base = flash_rom + SFG_BIOS_FLASH_OFFSET + sfg_variant_offset;

    uint8_t subslot_reg = 0x00u;

    msx_pio_bus_init();

    while (true)
    {
        external_sfg_drain_writes(&game, &subslot_reg);

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);

            // Re-drain: apply any write captured between the drain above and
            // dequeuing this read so the response uses up-to-date bank/subslot.
            external_sfg_drain_writes(&game, &subslot_reg);

            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;
                if (active_subslot == 0)
                {
                    in_window = external_scc_game_read(&game, addr, &data);
                }
                else if (active_subslot == 1)
                    in_window = sfg_read(sfg_bios_base, addr, &data);
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            if (fr_state.idle_work)
                fr_service(true);
        }
        else if (fr_state.idle_work)
            fr_service(false);

        tight_loop_contents();
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx,
    bool wifi_enable,
    bool mapper_enable,
    ym2151_sfg_variant_t variant)
{
    static const uint8_t bootstrap_rom[] = {
        0x41, 0x42, 0x0A, 0x40, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xF3, 0xDB, 0xF4, 0xF6, 0x80, 0xD3,
        0xF4, 0xC7
    };

    msx_pio_bus_init();

    bool restart_detected = false;
    bool init_called = false;

    while (!restart_detected)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata)) { }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            if (init_called && addr == 0x0000u)
            {
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
                restart_detected = true;
            }
            else
            {
                if (addr >= 0x400Au && addr <= 0x4011u) init_called = true;
                bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu);
                uint8_t data = 0xFFu;
                if (in_window)
                {
                    uint32_t rel = addr - 0x4000u;
                    if (rel < sizeof(bootstrap_rom)) data = bootstrap_rom[rel];
                }
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            }
        }
        else if (init_called && !gpio_get(PIN_RD) && ((gpio_get_all() & 0xFFFFu) == 0x0000u))
        {
            restart_detected = true;
        }
    }

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_sunrise_mapper_rom_source(offset, cache_enable, &rom_base, &available_length);
    const uint8_t *wifi_rom_base = rom_data + WIFI_BIOS_FLASH_OFFSET;

    if (mapper_enable)
    {
        if (!psram_prepare_mapper_region())
        {
            while (true) { tight_loop_contents(); }
        }
        mapper_fill_ff();
    }

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);
    multicore_launch_core1(core1_task);
    if (wifi_enable)
        wifi_uart_init_once();

    uint8_t mapper_reg[4] = { 3, 2, 1, 0 };
    uint8_t subslot_reg = wifi_enable ? 0x20u : 0x10u;
    const uint8_t nextor_subslot = wifi_enable ? 1u : 0u;
    const uint8_t mapper_subslot = wifi_enable ? 2u : 1u;
    const uint8_t sfg_subslot = wifi_enable ? 3u : 2u;
    const uint32_t sfg_variant_offset = (variant == YM2151_SFG01) ? SFG_BIOS_VARIANT_SIZE : 0u;
    const uint8_t *sfg_bios_base = flash_rom + SFG_BIOS_FLASH_OFFSET + sfg_variant_offset;

    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    msx_pio_bus_init();

    while (true)
    {
        if (wifi_enable)
            wifi_service();

        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
            if (waddr == 0xFFFFu)
            {
                subslot_reg = wdata;
                continue;
            }

            uint8_t page = (waddr >> 14) & 0x03u;
            uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;

            if (wifi_enable && active_subslot == 0u)
            {
                (void)wifi_handle_mem_write(waddr, wdata);
            }
            else if (active_subslot == nextor_subslot)
            {
                if (waddr >= 0x4000u && waddr <= 0x7FFFu)
                    sunrise_ide_handle_write(&ide, waddr, wdata);
            }
            else if (mapper_enable && active_subslot == mapper_subslot)
            {
                uint8_t mapper_page = mapper_page_from_reg(mapper_reg[page]);
                uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (waddr & 0x3FFFu);
                mapper_write_byte(mapper_offset, wdata);
            }
            else if (active_subslot == sfg_subslot)
            {
                bios_slot_write(waddr, wdata);
            }
        }

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
                mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
        }

        while (pio_try_get_io_read(&io_addr))
        {
            uint8_t port = io_addr & 0xFFu;
            bool in_window = false;
            uint8_t data = 0xFFu;
            if (system_audio_handle_io_read(port, &data))
            {
                in_window = true;
            }
            else if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
            {
                in_window = true;
                data = (uint8_t)(0xC0u | (mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);

            // Re-drain memory writes captured between the drain above (and the
            // IO handling that follows it) and dequeuing this read, so the read
            // response reflects the latest bank/subslot state. A bank-switch or
            // ENASLT (0xFFFF) write landing in that gap would otherwise be
            // serviced after this read, returning a stale/corrupt byte and
            // freezing odd-paced ASCII8 games after some time.
            while (pio_try_get_write(&waddr, &wdata))
            {
                if (waddr == 0xFFFFu)
                {
                    subslot_reg = wdata;
                    continue;
                }

                uint8_t wpage = (waddr >> 14) & 0x03u;
                uint8_t wsub = (subslot_reg >> (wpage * 2)) & 0x03u;

                if (wifi_enable && wsub == 0u)
                {
                    (void)wifi_handle_mem_write(waddr, wdata);
                }
                else if (wsub == nextor_subslot)
                {
                    if (waddr >= 0x4000u && waddr <= 0x7FFFu)
                        sunrise_ide_handle_write(&ide, waddr, wdata);
                }
                else if (mapper_enable && wsub == mapper_subslot)
                {
                    uint8_t mapper_page = mapper_page_from_reg(mapper_reg[wpage]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (waddr & 0x3FFFu);
                    mapper_write_byte(mapper_offset, wdata);
                }
                else if (wsub == sfg_subslot)
                {
                    bios_slot_write(waddr, wdata);
                }
            }

            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;

                if (wifi_enable && active_subslot == 0u)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        data = wifi_handle_mem_read(wifi_rom_base, WIFI_BIOS_ROM_SIZE, addr);
                    }
                }
                else if (active_subslot == nextor_subslot)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        uint8_t ide_data;
                        if (sunrise_ide_handle_read(&ide, addr, &ide_data))
                        {
                            data = ide_data;
                        }
                        else
                        {
                            uint8_t seg = ide.segment;
                            uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                            if (available_length == 0u || rel < available_length)
                                data = read_rom_byte(rom_base, rel);
                        }
                    }
                }
                else if (mapper_enable && active_subslot == mapper_subslot)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
                else if (active_subslot == sfg_subslot)
                {
                    in_window = bios_slot_read(sfg_bios_base, addr, &data);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

typedef struct {
    sunrise_ide_t *ide;
    uint8_t mapper_reg[4];
    uint8_t megaram_bank_reg[4];
    uint8_t subslot_reg;
    uint8_t nextor_subslot;
    uint8_t mapper_subslot;
    uint8_t fmpac_subslot;
    bool wifi_enable;
    bool mapper_enable;
    bool megaram_enable;
    bool megaram_write_enabled;
} sunrise_fmpac_bus_t;

static inline void __not_in_flash_func(sunrise_fmpac_drain_writes)(sunrise_fmpac_bus_t *bus)
{
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_write(&addr, &data))
    {
        if (addr == 0xFFFFu)
        {
            bus->subslot_reg = data;
            continue;
        }
        uint8_t page = addr >> 14;
        uint8_t subslot = (bus->subslot_reg >> (page * 2)) & 0x03u;
        if (bus->wifi_enable && subslot == 0u)
            (void)wifi_handle_mem_write(addr, data);
        else if (subslot == bus->nextor_subslot)
        {
            if (addr >= 0x4000u && addr <= 0x7FFFu)
                sunrise_ide_handle_write(bus->ide, addr, data);
        }
        else if (bus->mapper_enable && subslot == bus->mapper_subslot)
        {
            uint32_t offset = ((uint32_t)mapper_page_from_reg(bus->mapper_reg[page]) << 14) |
                              (addr & 0x3FFFu);
            mapper_write_byte(offset, data);
        }
        else if (subslot == bus->fmpac_subslot)
            fmpac_handle_write(&system_fmpac, addr, data);
        else if (bus->megaram_enable && subslot == 3u && addr >= 0x4000u && addr <= 0xBFFFu)
        {
            if (bus->megaram_write_enabled)
                megaram_write_byte(addr, data, bus->megaram_bank_reg);
            else
                megaram_bank_switch_write(addr, data, bus->megaram_bank_reg);
        }
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx,
    bool wifi_enable,
    bool mapper_enable,
    bool megaram_enable)
{
    static const uint8_t bootstrap_rom[] = {
        0x41, 0x42, 0x0A, 0x40, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xF3, 0xDB, 0xF4, 0xF6, 0x80, 0xD3,
        0xF4, 0xC7
    };

    msx_pio_bus_init();

    bool restart_detected = false;
    bool init_called = false;

    while (!restart_detected)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata)) { }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            if (init_called && addr == 0x0000u)
            {
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
                restart_detected = true;
            }
            else
            {
                if (addr >= 0x400Au && addr <= 0x4011u) init_called = true;
                bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu);
                uint8_t data = 0xFFu;
                if (in_window)
                {
                    uint32_t rel = addr - 0x4000u;
                    if (rel < sizeof(bootstrap_rom)) data = bootstrap_rom[rel];
                }
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            }
        }
        else if (init_called && !gpio_get(PIN_RD) && ((gpio_get_all() & 0xFFFFu) == 0x0000u))
        {
            restart_detected = true;
        }
    }

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_sunrise_mapper_rom_source(offset, cache_enable, &rom_base, &available_length);
    const uint8_t *wifi_rom_base = rom_data + WIFI_BIOS_FLASH_OFFSET;
    const uint8_t *fmpac_bios_base = flash_rom + FMPAC_BIOS_FLASH_OFFSET;

    if (mapper_enable)
    {
        if (!psram_prepare_mapper_region())
        {
            while (true) { tight_loop_contents(); }
        }
        mapper_fill_ff();
    }

    if (megaram_enable)
    {
        if (!psram_prepare_megaram_region())
        {
            panic("FMPAC: cannot allocate MegaRAM");
        }
        megaram_fill_ff();
    }

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);
    if (wifi_enable)
        wifi_uart_init_once();

    const uint8_t nextor_subslot = wifi_enable ? 1u : 0u;
    const uint8_t mapper_subslot = wifi_enable ? 2u : 1u;
    const uint8_t fmpac_subslot = wifi_enable ? 3u : 2u;
    sunrise_fmpac_bus_t bus = {
        .ide = &ide,
        .mapper_reg = { 3, 2, 1, 0 },
        .megaram_bank_reg = { 0, 1, 2, 3 },
        .subslot_reg = wifi_enable ? 0x20u : 0x10u,
        .nextor_subslot = nextor_subslot,
        .mapper_subslot = mapper_subslot,
        .fmpac_subslot = fmpac_subslot,
        .wifi_enable = wifi_enable,
        .mapper_enable = mapper_enable,
        .megaram_enable = megaram_enable,
    };
    memset(&system_fmpac, 0, sizeof(system_fmpac));
    system_fmpac.control = 0x10u;

    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    multicore_launch_core1(core1_task);
    msx_pio_bus_init();

    while (true)
    {
        if (wifi_enable)
            wifi_service();

        sunrise_fmpac_drain_writes(&bus);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
                bus.mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
            else if (megaram_enable && (port == 0x8Eu || port == 0x8Fu))
                bus.megaram_write_enabled = false;
        }

        while (pio_try_get_io_read(&io_addr))
        {
            uint8_t port = io_addr & 0xFFu;
            bool in_window = false;
            uint8_t data = 0xFFu;
            if (system_audio_handle_io_read(port, &data))
            {
                in_window = true;
            }
            else if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
            {
                in_window = true;
                data = (uint8_t)(0xC0u | (bus.mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            else if (megaram_enable && (port == 0x8Eu || port == 0x8Fu))
                bus.megaram_write_enabled = true;
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read; commit writes captured during I/O service
            // before decoding its subslot, ROM bank or mapper page.
            sunrise_fmpac_drain_writes(&bus);
            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~bus.subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (bus.subslot_reg >> (page * 2)) & 0x03u;

                if (wifi_enable && active_subslot == 0u)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        data = wifi_handle_mem_read(wifi_rom_base, WIFI_BIOS_ROM_SIZE, addr);
                    }
                }
                else if (active_subslot == nextor_subslot)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        uint8_t ide_data;
                        if (sunrise_ide_handle_read(&ide, addr, &ide_data))
                        {
                            data = ide_data;
                        }
                        else
                        {
                            uint8_t seg = ide.segment;
                            uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                            if (available_length == 0u || rel < available_length)
                                data = read_rom_byte(rom_base, rel);
                        }
                    }
                }
                else if (mapper_enable && active_subslot == mapper_subslot)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(bus.mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
                else if (active_subslot == fmpac_subslot && addr >= 0x4000u && addr <= 0x7FFFu)
                {
                    in_window = true;
                    data = fmpac_handle_read(&system_fmpac, fmpac_bios_base, addr);
                }
                else if (megaram_enable && active_subslot == 3u && addr >= 0x4000u && addr <= 0xBFFFu)
                {
                    in_window = true;
                    data = megaram_read_byte(addr, bus.megaram_bank_reg);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_fmpac_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, false, mapper_enable, false);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac_sd)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_fmpac_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, false, mapper_enable, false);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac_wifi)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_fmpac_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, true, mapper_enable, false);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac_wifi_sd)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_fmpac_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, true, mapper_enable, false);
}

typedef struct {
    sunrise_ide_t *ide;
    uint8_t mapper_reg[4];
    uint8_t subslot_reg;
    uint8_t nextor_subslot;
    uint8_t mapper_subslot;
    uint8_t scc_subslot;
    bool wifi_enable;
    bool mapper_enable;
} sunrise_scc_bus_t;

static inline void __not_in_flash_func(sunrise_scc_drain_writes)(sunrise_scc_bus_t *bus)
{
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_write(&addr, &data))
    {
        if (addr == 0xFFFFu)
        {
            bus->subslot_reg = data;
            continue;
        }
        uint8_t page = addr >> 14;
        uint8_t subslot = (bus->subslot_reg >> (page * 2)) & 0x03u;
        if (bus->wifi_enable && subslot == 0u)
            (void)wifi_handle_mem_write(addr, data);
        else if (subslot == bus->nextor_subslot)
        {
            if (addr >= 0x4000u && addr <= 0x7FFFu)
                sunrise_ide_handle_write(bus->ide, addr, data);
        }
        else if (bus->mapper_enable && subslot == bus->mapper_subslot)
        {
            uint32_t offset = ((uint32_t)mapper_page_from_reg(bus->mapper_reg[page]) << 14) |
                              (addr & 0x3FFFu);
            mapper_write_byte(offset, data);
        }
        else if (subslot == bus->scc_subslot)
            SCC_write(&scc_instance, addr, data);
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx,
    bool wifi_enable,
    bool mapper_enable)
{
    fmpac_wait_for_expanded_bootstrap();

    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_sunrise_mapper_rom_source(offset, cache_enable, &rom_base, &available_length);
    const uint8_t *wifi_rom_base = rom_data + WIFI_BIOS_FLASH_OFFSET;

    if (mapper_enable)
    {
        if (!psram_prepare_mapper_region())
        {
            while (true) { tight_loop_contents(); }
        }
        mapper_fill_ff();
    }

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);
    if (wifi_enable)
        wifi_uart_init_once();

    sunrise_scc_bus_t bus = {
        .ide = &ide,
        .mapper_reg = { 3, 2, 1, 0 },
        .subslot_reg = wifi_enable ? 0x20u : 0x10u,
        .nextor_subslot = wifi_enable ? 1u : 0u,
        .mapper_subslot = wifi_enable ? 2u : 1u,
        .scc_subslot = wifi_enable ? 3u : 2u,
        .wifi_enable = wifi_enable,
        .mapper_enable = mapper_enable,
    };
    const uint8_t nextor_subslot = bus.nextor_subslot;
    const uint8_t mapper_subslot = bus.mapper_subslot;
    const uint8_t scc_subslot = bus.scc_subslot;

    // SCC state and the I2S DMA channel must be set up before the shared
    // storage/audio Core 1 task starts, as in the FM-PAC loader.
    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    multicore_launch_core1(core1_task);
    msx_pio_bus_init();

    while (true)
    {
        if (wifi_enable)
            wifi_service();

        sunrise_scc_drain_writes(&bus);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
                bus.mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
        }

        while (pio_try_get_io_read(&io_addr))
        {
            uint8_t port = io_addr & 0xFFu;
            bool in_window = false;
            uint8_t data = 0xFFu;
            if (system_audio_handle_io_read(port, &data))
            {
                in_window = true;
            }
            else if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
            {
                in_window = true;
                data = (uint8_t)(0xC0u | (bus.mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read; commit writes captured since the top-of-loop
            // drain (ENASLT, RAM, SCC) so it is not decoded with stale state.
            sunrise_scc_drain_writes(&bus);
            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~bus.subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (bus.subslot_reg >> (page * 2)) & 0x03u;

                if (wifi_enable && active_subslot == 0u)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        data = wifi_handle_mem_read(wifi_rom_base, WIFI_BIOS_ROM_SIZE, addr);
                    }
                }
                else if (active_subslot == nextor_subslot)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        uint8_t ide_data;
                        if (sunrise_ide_handle_read(&ide, addr, &ide_data))
                        {
                            data = ide_data;
                        }
                        else
                        {
                            uint8_t seg = ide.segment;
                            uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                            if (available_length == 0u || rel < available_length)
                                data = read_rom_byte(rom_base, rel);
                        }
                    }
                }
                else if (mapper_enable && active_subslot == mapper_subslot)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(bus.mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
                else if (active_subslot == scc_subslot)
                {
                    in_window = external_scc_read(addr, &data);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_scc_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, false, mapper_enable);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc_sd)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_scc_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, false, mapper_enable);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc_wifi)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_scc_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, true, mapper_enable);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc_wifi_sd)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_scc_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, true, mapper_enable);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg)(uint32_t offset, bool cache_enable, bool mapper_enable, ym2151_sfg_variant_t variant)
{
    loadrom_sunrise_sfg_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, false, mapper_enable, variant);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg_sd)(uint32_t offset, bool cache_enable, bool mapper_enable, ym2151_sfg_variant_t variant)
{
    loadrom_sunrise_sfg_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, false, mapper_enable, variant);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg_wifi)(uint32_t offset, bool cache_enable, bool mapper_enable, ym2151_sfg_variant_t variant)
{
    loadrom_sunrise_sfg_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, true, mapper_enable, variant);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg_wifi_sd)(uint32_t offset, bool cache_enable, bool mapper_enable, ym2151_sfg_variant_t variant)
{
    loadrom_sunrise_sfg_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, true, mapper_enable, variant);
}

// loadrom_manbow2 - Manbow2 (Konami SCC-banked + AMD flash) without SCC audio
void __no_inline_not_in_flash_func(loadrom_manbow2)(uint32_t offset, bool cache_enable)
{
    (void)cache_enable;

    static const uint32_t WRITABLE_SECTOR_SIZE   = 0x10000u;  // 64KB
    static const uint32_t WRITABLE_SECTOR_OFFSET = 0x70000u;  // 448KB

    const uint8_t *rom_base;
    uint32_t available_length;
    uint8_t *writable_sram;
    loadrom_manbow2_setup(offset, &rom_base, &available_length, &writable_sram,
                           WRITABLE_SECTOR_OFFSET, WRITABLE_SECTOR_SIZE);

    manbow2_ctx_t mb = {
        .bank_regs       = {0, 1, 2, 3},
        .state           = MBW2_READ,
        .writable_sram   = writable_sram,
        .writable_offset = WRITABLE_SECTOR_OFFSET,
        .writable_size   = WRITABLE_SECTOR_SIZE,
    };

    msx_pio_bus_init();

    while (true)
    {
        // Busy-poll write FIFO + read FIFO together. Manbow2's AMD flash
        // command sequences burst multiple writes (0x555=0xAA, 0x2AA=0x55,
        // 0xA0/0x80, then data) without intervening reads â€” using a blocking
        // read here would let the write FIFO overflow and stall the bus.
        uint16_t addr;
        while (true)
        {
            uint16_t waddr; uint8_t wdata;
            while (pio_try_get_write(&waddr, &wdata))
                handle_manbow2_write(waddr, wdata, &mb);
            if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                break;
            }
        }

        { uint16_t waddr; uint8_t wdata;
          while (pio_try_get_write(&waddr, &wdata))
              handle_manbow2_write(waddr, wdata, &mb); }

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint8_t page = (uint8_t)((addr - 0x4000u) >> 13);
            uint32_t rel = (uint32_t)mb.bank_regs[page] * 0x2000u + (addr & 0x1FFFu);

            if (mb.state == MBW2_AUTOSELECT)
            {
                // AM29F040B device IDs (manufacturer 0x01 AMD, device 0xA4)
                uint32_t id_addr = rel & 0x03u;
                if      (id_addr == 0x00u) data = 0x01u;
                else if (id_addr == 0x01u) data = 0xA4u;
                else if (id_addr == 0x02u)
                    data = (rel >= mb.writable_offset && rel < mb.writable_offset + mb.writable_size) ? 0x00u : 0x01u;
                else                       data = 0x00u;
            }
            else
            {
                if (rel >= mb.writable_offset && rel < mb.writable_offset + mb.writable_size)
                    data = writable_sram[rel - mb.writable_offset];
                else if (available_length == 0u || rel < available_length)
                    data = read_rom_byte(rom_base, rel); // SRAM cache up to rom_cached_size, then flash
            }
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// loadrom_manbow2_scc - Manbow2 mapper with SCC/SCC+ audio emulation
void __no_inline_not_in_flash_func(loadrom_manbow2_scc)(uint32_t offset, bool cache_enable, uint32_t scc_type)
{
    (void)cache_enable;

    static const uint32_t WRITABLE_SECTOR_SIZE   = 0x10000u;
    static const uint32_t WRITABLE_SECTOR_OFFSET = 0x70000u;

    const uint8_t *rom_base;
    uint32_t available_length;
    uint8_t *writable_sram;
    loadrom_manbow2_setup(offset, &rom_base, &available_length, &writable_sram,
                           WRITABLE_SECTOR_OFFSET, WRITABLE_SECTOR_SIZE);

    manbow2_ctx_t mb = {
        .bank_regs       = {0, 1, 2, 3},
        .state           = MBW2_READ,
        .writable_sram   = writable_sram,
        .writable_offset = WRITABLE_SECTOR_OFFSET,
        .writable_size   = WRITABLE_SECTOR_SIZE,
    };

    // Hold WAIT to freeze Z80 during audio subsystem init.
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    memset(&scc_instance, 0, sizeof(SCC));
    scc_instance.clk  = SCC_CLOCK;
    scc_instance.rate = SCC_SAMPLE_RATE;
    SCC_set_quality(&scc_instance, 1);
    scc_instance.type = scc_type;
    SCC_reset(&scc_instance);

    i2s_audio_init_scc();
    multicore_launch_core1(core1_scc_audio);

    msx_pio_bus_init();

    while (true)
    {
        // Busy-poll write FIFO + read FIFO together (see loadrom_manbow2 for
        // rationale â€” AMD flash command sequences burst writes without reads).
        uint16_t addr;
        while (true)
        {
            uint16_t waddr; uint8_t wdata;
            while (pio_try_get_write(&waddr, &wdata))
            {
                handle_manbow2_write(waddr, wdata, &mb);
                SCC_write(&scc_instance, waddr, wdata);
            }
            if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                break;
            }
        }

        { uint16_t waddr; uint8_t wdata;
          while (pio_try_get_write(&waddr, &wdata))
          {
              handle_manbow2_write(waddr, wdata, &mb);
              SCC_write(&scc_instance, waddr, wdata);
          } }

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            // SCC register read window
            bool is_scc_read = false;
            if (scc_instance.active)
            {
                uint32_t scc_reg_start = scc_instance.base_adr + 0x800u;
                if (addr >= scc_reg_start && addr <= (scc_reg_start + 0xFFu))
                    is_scc_read = true;
            }
            if (scc_type == SCC_ENHANCED && (addr & 0xFFFEu) == 0xBFFEu)
                is_scc_read = true;

            if (is_scc_read)
            {
                data = (uint8_t)SCC_read(&scc_instance, addr);
            }
            else
            {
                uint8_t page = (uint8_t)((addr - 0x4000u) >> 13);
                uint32_t rel = (uint32_t)mb.bank_regs[page] * 0x2000u + (addr & 0x1FFFu);

                if (mb.state == MBW2_AUTOSELECT)
                {
                    uint32_t id_addr = rel & 0x03u;
                    if      (id_addr == 0x00u) data = 0x01u;
                    else if (id_addr == 0x01u) data = 0xA4u;
                    else if (id_addr == 0x02u)
                        data = (rel >= mb.writable_offset && rel < mb.writable_offset + mb.writable_size) ? 0x00u : 0x01u;
                    else                       data = 0x00u;
                }
                else
                {
                    if (rel >= mb.writable_offset && rel < mb.writable_offset + mb.writable_size)
                        data = writable_sram[rel - mb.writable_offset];
                    else if (available_length == 0u || rel < available_length)
                        data = read_rom_byte(rom_base, rel);
                }
            }
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

void __no_inline_not_in_flash_func(loadrom_wifi_config_setup)(uint32_t offset)
{
    const uint8_t *wifi_rom_base = flash_rom + offset;
    bool return_requested = false;

    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    wifi_uart_init_once();
    wifi_f2_state = WIFI_F2_FORCE_SETUP;
    msx_pio_bus_init();

    while (true)
    {
        wifi_service();

        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
            (void)wifi_handle_mem_write(waddr, wdata);
        }

        if (wifi_f2_state == WIFI_CONFIG_RETURN_MENU)
            return_requested = true;

        if (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            if (return_requested &&
                !gpio_get(PIN_RD) &&
                ((gpio_get_all() & 0xFFFFu) == 0x0000u))
            {
                return;
            }
            tight_loop_contents();
            continue;
        }

        uint16_t addr = (uint16_t)pio_sm_get_blocking(msx_bus.pio, msx_bus.sm_read);

        while (pio_try_get_write(&waddr, &wdata))
        {
            (void)wifi_handle_mem_write(waddr, wdata);
        }

        if (wifi_f2_state == WIFI_CONFIG_RETURN_MENU)
            return_requested = true;

        if (return_requested && addr == 0x0000u)
        {
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
            return;
        }

        bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu) ||
                         (addr >= WIFI_MEM_F2_ADDR && addr <= WIFI_MEM_DATA_ADDR);
        uint8_t data = wifi_handle_mem_read(wifi_rom_base, WIFI_CONFIG_ROM_SIZE, addr);

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}


static void loadrom_picoamp(uint32_t offset, bool wifi)
{
    msx_pio_bus_init();
    picoamp_bootstrap(msx_bus.pio, msx_bus.sm_read, msx_bus.sm_write);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    hold_msx_wait();

    if (!psram_bring_up_once())
        panic("PicoAmp: PSRAM unavailable");
    if (wifi_uart_ready)
    {
        uart_set_irq_enables(WIFI_UART_INSTANCE, false, false);
        irq_set_enabled(UART1_IRQ, false);
        irq_remove_handler(UART1_IRQ, wifi_uart_rx_irq);
    }
    if (!picoamp_prepare(flash_rom + offset, active_rom_size,
                         records, sizeof(records), sd_rom_region.ptr, sd_rom_region.size,
                         rom_audio_handoff_pool, wifi, ctrl_audio_volume))
        panic("PicoAmp: engine setup failed");
    rom_audio_handoff_pool = NULL;
    // The ROM copy lives in the PicoAmp workspace; patch its INIT like any other
    // cached cartridge image. The frequency option is never offered here.
    vdp_freq_launch = VDP_FREQ_DEFAULT;
    cpu_mode_launch = ctrl_cpu_mode;
    apply_boot_patches(sd_rom_region.ptr, PICOAMP_ROM_SIZE);
    msx_pio_bus_init();
    picoamp_run(msx_bus.pio, msx_bus.sm_read, msx_bus.sm_write,
                &boot_patch_trigger_rel, boot_patch_restore);
}

// Main function running on core 0
int __no_inline_not_in_flash_func(main)()
{
    flash_rom = (const uint8_t *)(((uintptr_t)__flash_binary_end + FLASH_PAYLOAD_ALIGN - 1u) &
                                  ~(uintptr_t)(FLASH_PAYLOAD_ALIGN - 1u));
    rom_data = flash_rom;
    qmi_hw->m[0].timing = EXPLORER_QMI_M0_TIMING; // flash XIP timing for the new system clock
    set_sys_clock_khz(EXPLORER_SYS_CLOCK_KHZ, true);

    stdio_init_all();     // Initialize stdio
    init_pico_chip_id();
#if EXPLORER_AUDIO_TRACE
    atrace_init();
    atrace_set_state_cb(audio_trace_dump_state);
    atrace_set_opll_state_cb(audio_trace_dump_opll_state);
#endif
    setup_gpio();     // Initialize GPIO

    while (true) {
    int rom_index = loadrom_msx_menu(0x0000); //load the first 32KB ROM into the MSX (The MSX PICOVERSE MENU)

    if ((uint16_t)rom_index == ROM_SELECT_WIFI_CONFIG) {
        active_rom_size = WIFI_CONFIG_ROM_SIZE;
        rom_data = flash_rom;
        rom_data_in_ram = false;
        loadrom_wifi_config_setup(WIFI_CONFIG_FLASH_OFFSET);
        continue;
    }

    ROMRecord const *selected = &records[rom_index];
    active_rom_size = selected->Size;

    uint8_t mapper = mapper_code_from_record_byte(selected->Mapper);
    if (mapper == MAPPER_PICOAMP) {
        uint32_t offset = selected->Offset;
        shutdown_mp3_core1_before_rom_launch();
        cancel_refresh_work();
        sd_unmount_card();
        loadrom_picoamp(offset, ctrl_wifi_support != 0u);
    }
    audio_mode_t audio_mode = resolve_audio_mode(mapper, ctrl_audio_selection);
    fr_rom_name = selected->Name;
    fr_arena_busy = false;
    fr_arena_cache_slots = 0;
    if (sn_audio_selected() && audio_mode == AUDIO_MODE_NONE) {
        printf("SN76489: unsupported mapper %u\n", mapper);
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    if (ctrl_audio_selection == AUDIO_PROFILE_MAKOTO_OPNA && audio_mode == AUDIO_MODE_NONE) {
        printf("Makoto: unsupported mapper %u\n", mapper);
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    if (ctrl_audio_selection == AUDIO_PROFILE_OPL4_22K && audio_mode == AUDIO_MODE_NONE) {
        printf("OPL4: unsupported mapper %u\n", mapper);
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    if (ctrl_audio_selection == AUDIO_PROFILE_MSX_AUDIO && audio_mode == AUDIO_MODE_NONE) {
        printf("MSX-AUDIO: unsupported mapper %u\n", mapper);
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    // Standalone MegaRAM (no Nextor) has no PSG Mirror path. Every Nextor
    // variant, mapper ones included, forwards mirrored PSG writes to Core 1
    // through the lock-free ring, so mapper writes are never stalled.
    if (mapper == MAPPER_MEGARAM) {
        ctrl_psg_emulation = 0;
    }
    // Audio emulation and WiFi cannot share this cartridge reliably, so WiFi
    // wins whenever both are selected on a SYSTEM ROM. Three independent
    // mechanisms make the ESP-01 UART lose bytes once an audio profile is live,
    // and the failures are machine-dependent, which is why only some testers
    // see them:
    //   1. pico_audio_i2s enables its DMA IRQ on Core 0, the same core that
    //      owns the UART1 RX IRQ, and at the same default NVIC priority. A
    //      same-priority handler cannot be preempted, so every audio buffer
    //      interrupt masks RX service; the 32-byte hardware FIFO only covers
    //      ~370 us at 859372 baud. (The RX IRQ priority is now raised, which
    //      helps, but does not remove the contention.)
    //   2. The audio emulators (emu2413, emu2212, ymfm) run from flash XIP on
    //      Core 1 while Core 0 drives PSRAM through the same QMI. That is the
    //      dual-chip-select hazard fh_quiesce_audio_for_qmi() already halts the
    //      audio core for on the File Hunter path - which is exactly why File
    //      Hunter downloads are reliable and Nextor WiFi was not.
    //   3. The audio profiles bring up the I/O bus state machines, so Core 0
    //      services MSX I/O traffic between draining memory writes and
    //      answering reads, widening the window in which the 8-entry PIO write
    //      FIFO can drop a bank or subslot register write.
    if (ctrl_wifi_support != 0u && is_system_mapper(mapper)) {
        audio_mode = AUDIO_MODE_NONE;
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
        ctrl_psg_emulation = 0;
    }
    // A .DSK boots through a Nextor Sunrise loader and takes the same cartridge
    // audio profiles as a Sunrise SYSTEM entry (see dsk_audio_mode_supported);
    // the WiFi BIOS is not offered. For DSK entries CTRL_WIFI_SUPPORT carries
    // the "1MB Mapper" memory choice instead, and CTRL_MEGARAM the "Megaram" one.
    bool is_dsk = is_dsk_record(selected);
    bool dsk_mapper = is_dsk && ctrl_wifi_support != 0u;
    bool dsk_megaram = is_dsk && ctrl_megaram != 0u;
    if (is_dsk) {
        if (!dsk_audio_mode_supported(audio_mode, dsk_megaram)) {
            audio_mode = AUDIO_MODE_NONE;
            ctrl_audio_selection = AUDIO_PROFILE_NONE;
        }
        ctrl_wifi_support = 0;
    }
    debug_trace("DBG launch rom=%d mapper=%u audio=%u mp3_started=%u", rom_index, mapper, (unsigned)audio_mode, mp3_core1_started ? 1u : 0u);
    if (audio_mode == AUDIO_MODE_MSX_MUSIC) {
        force_mp3_core1_handoff_before_rom_launch();
    } else {
        shutdown_mp3_core1_before_rom_launch();
    }
    debug_trace("DBG launch hold wait");
    hold_msx_wait();

    uint32_t rom_offset = selected->Offset;
    rom_data = flash_rom;
    rom_data_in_ram = false;

    bool is_sd_rom = (selected->Mapper & SOURCE_SD_FLAG) != 0;
    if (is_sd_rom) {
        debug_trace("DBG launch load sd");
        if (!load_rom_from_sd((uint16_t)rom_index, (uint32_t)selected->Size, is_dsk ? DSK_HEADER_BYTES : 0u)) {
            printf("Debug: Failed to load ROM from SD card\n");
            while (true) { tight_loop_contents(); }
        }
        rom_data = sd_rom_region.ptr;
        rom_data_in_ram = true;
        rom_offset = 0;
        debug_trace("DBG launch sd loaded hold wait");
        hold_msx_wait();
    }

    if (is_dsk) {
        // The image stays staged in PSRAM as the IDE disk; the ROM actually
        // served to the MSX is the hidden Nextor kernel in flash. A file made
        // of several joined disks gets the generated emulation header in the
        // two sectors reserved in front of it, so the PSRAM region is laid out
        // exactly as the device Nextor sees.
        static sunrise_dsk_extent_t dsk_extents[SUNRISE_DSK_MAX_EXTENTS];
        uint16_t disk_sectors[SUNRISE_DSK_MAX_DISKS];
        uint32_t file_sectors = (uint32_t)selected->Size / SUNRISE_DSK_SECTOR_SIZE;
        uint8_t *file = sd_rom_region.ptr + DSK_HEADER_BYTES;
        uint8_t disk_count = sunrise_dsk_split_disks(file, file_sectors, disk_sectors, SUNRISE_DSK_MAX_DISKS);
        uint8_t extent_count = dsk_build_write_map((uint16_t)rom_index, (uint32_t)selected->Size, dsk_extents);
        if (disk_count >= 2u) {
            sunrise_dsk_build_emulation_header(sd_rom_region.ptr, disk_sectors, disk_count);
            sunrise_dsk_attach_image(sd_rom_region.ptr, SUNRISE_DSK_HEADER_SECTORS + file_sectors,
                                     SUNRISE_DSK_HEADER_SECTORS, dsk_extents, extent_count);
        } else {
            sunrise_dsk_attach_image(file, file_sectors, 0u, dsk_extents, extent_count);
        }
        printf("DSK: %lu sectors, %u disk(s), %s (%u extents)\n",
               (unsigned long)file_sectors, (unsigned)disk_count,
               extent_count ? "write-through" : "read-only", (unsigned)extent_count);
        rom_data = flash_rom;
        rom_data_in_ram = false;
        rom_offset = NEXTOR_DSK_FLASH_OFFSET;
        active_rom_size = NEXTOR_DSK_ROM_SIZE;
        hold_msx_wait();
    }

    // Cache the leading window into rom_sram for both flash- and PSRAM-resident
    // ROMs (SD ROMs are staged to PSRAM, so caching them into SRAM mirrors the
    // flash path and keeps the mapper hot loop fast).
    bool cache_enable = true;
    bool scc_audio = (audio_mode == AUDIO_MODE_SCC || audio_mode == AUDIO_MODE_SCC_PLUS ||
                      audio_mode == AUDIO_MODE_SCC_EXTERNAL || audio_mode == AUDIO_MODE_SCC_PLUS_EXTERNAL ||
                      audio_mode == AUDIO_MODE_MEGARAM_SCC || audio_mode == AUDIO_MODE_MEGARAM_SCC_PLUS);
    bool external_scc_audio = (audio_mode == AUDIO_MODE_SCC_EXTERNAL || audio_mode == AUDIO_MODE_SCC_PLUS_EXTERNAL);
    bool sfg_audio = (audio_mode == AUDIO_MODE_YM2151_SFG05 || audio_mode == AUDIO_MODE_YM2151_SFG01);
    bool opl4_audio = (audio_mode == AUDIO_MODE_OPL4_22K);
    bool makoto_audio = (audio_mode == AUDIO_MODE_MAKOTO_OPNA);
    bool msxaudio_audio = (audio_mode == AUDIO_MODE_MSX_AUDIO);
    // The OPL4, Makoto and MSX-AUDIO profiles spend Core 1 on their chip alone:
    // no PSG mirror (the OPNA has its own SSG).
    if (opl4_audio || makoto_audio || msxaudio_audio)
        ctrl_psg_emulation = 0;
    // Make sure the PSRAM is up before any loader starts Core 1: the Makoto's
    // and MSX-AUDIO's ADPCM-B RAM and the OPL4 sample RAM live there.
    if (makoto_audio || opl4_audio || msxaudio_audio)
        (void)psram_bring_up_once();
    bool cartridge_audio = scc_audio || sfg_audio || opl4_audio || makoto_audio || msxaudio_audio ||
                           audio_mode == AUDIO_MODE_DUAL_PSG ||
                           audio_mode == AUDIO_MODE_MSX_MUSIC || sn_audio_selected();
    bool psg_emulation = (ctrl_psg_emulation != 0u);
    bool system_mapper = is_system_mapper(mapper) || is_dsk;
    // The SFG and MSX-AUDIO profiles both put their BIOS in an expanded subslot
    // next to the Nextor kernel (the C2 path picks it from the audio profile).
    bool sfg_slot = sfg_audio || msxaudio_audio;
    msxaudio_bios_slot = msxaudio_audio;
    // DSKs apply frequency through the hidden Nextor kernel's INIT; other
    // system entries keep their frequency untouched. CPU speed is injected into
    // every cached cartridge image, system entries included.
    vdp_freq_launch = (!system_mapper || is_dsk) ? ctrl_vdp_frequency : VDP_FREQ_DEFAULT;
    cpu_mode_launch = ctrl_cpu_mode;
    bool wavegame_detected = wavegame_assets_detected_for_record((uint16_t)rom_index);
    wavegame_prepare_for_rom((uint16_t)rom_index,
        is_sd_rom && wavegame_detected && !system_mapper && audio_mode == AUDIO_MODE_NONE);
    if (!wavegame_active && (cartridge_audio || psg_emulation))
        prepare_rom_audio_handoff_pool();
    if (wavegame_active) {
        // The I/O read responder is needed for the WaveGame V2 handshake and
        // status reads on port 0x92 (it also brings up the write captor).
        msx_pio_io_bus_init();
    }
    if (psg_emulation && !system_mapper) {
        if (wavegame_active && audio_mode == AUDIO_MODE_NONE) {
            main_psg_init_with_io(PSG_QUALITY_HIGH, false);
            main_psg_core1_services_io = false;
            wavegame_psg_mirror_active = true;
            mp3_wavegame_set_psg_callbacks(wavegame_psg_calc_sample, wavegame_psg_set_sample_rate);
            printf("WAVEGAME: PSG mirror active\n");
        } else {
            // Every profile now mirrors the PSG at full quality. MSX-MUSIC used
            // to be the sole exception, on the fast renderer, which is where the
            // aliasing noise reported against the FMPAC profile came from.
            main_psg_init(PSG_QUALITY_HIGH);
            if (audio_mode == AUDIO_MODE_MSX_MUSIC) {
                // MSX-MUSIC mixes at the YM2413's native rate, so the mirrored
                // PSG must render at that rate or every PSG note is transposed.
                PSG_setRate(&main_psg_instance, MSX_MUSIC_SAMPLE_RATE);
            }
        }
    }
    if ((audio_mode == AUDIO_MODE_DUAL_PSG || audio_mode == AUDIO_MODE_SN76489_FRANKY) && !system_mapper) {
        start_dual_psg_audio();
    } else if (audio_mode == AUDIO_MODE_MSX_MUSIC) {
        start_msx_music_audio();
    } else if (psg_emulation && !cartridge_audio && !system_mapper && !wavegame_active) {
        start_main_psg_audio(true);
    }

    // Pre-start the WAVEGAME audio Core 1 here, during launch setup while
    // /WAIT is held, instead of lazily from inside the ROM bus-serving loop.
    // The intro's first OUT (0x92) write would otherwise trigger the blocking
    // multicore_launch_core1() + PSRAM buffer prep on Core 0 in the middle of a
    // bus cycle, starving MSX bus servicing long enough to hang the Z80. The
    // stall window depends on where the Z80 is when Core 0 blocks, which is why
    // the hang is intermittent and why warming the MP3 core up earlier (e.g. by
    // playing an MP3/WAV first) made it appear to work. Pre-warming here makes
    // the in-loop 0x92 handler a cheap, non-blocking command enqueue, matching
    // how every other audio profile launches Core 1 before its serving loop.
    if (wavegame_active) {
        // If a menu MP3/WAV played before this launch, shutdown_mp3_core1_*
        // handed its live I2S pool to rom_audio_handoff_pool. Reuse that pool
        // (and re-enable the DMA IRQ via the set_enabled toggle) so the
        // relaunched WAVEGAME audio core keeps the pico_audio_i2s pipeline
        // alive instead of re-initialising the singleton (which would leave the
        // WAVEGAME WAVs silent). On a cold launch the pool is NULL and the core
        // initialises I2S fresh as usual.
        struct audio_buffer_pool *wavegame_pool = claim_rom_audio_handoff_pool();
        if (wavegame_pool) {
            mp3_adopt_i2s_audio_pool(wavegame_pool);
        }
        ensure_mp3_core1_started();
    }

    bool wifi_support = (ctrl_wifi_support != 0u) && is_system_mapper(mapper);

    if (audio_mode == AUDIO_MODE_MSX_MUSIC && !system_mapper) {
        debug_trace("DBG launch load fmpac");
        loadrom_fmpac(rom_offset, cache_enable, mapper);
        continue;
    }

    if ((audio_mode == AUDIO_MODE_SCC_EXTERNAL || audio_mode == AUDIO_MODE_SCC_PLUS_EXTERNAL) && !system_mapper) {
        debug_trace("DBG launch load external scc");
        loadrom_external_scc(rom_offset, cache_enable, mapper, audio_mode == AUDIO_MODE_SCC_PLUS_EXTERNAL ? SCC_ENHANCED : SCC_STANDARD);
        continue;
    }

    if (sfg_audio && !system_mapper) {
        debug_trace("DBG launch load external sfg");
        loadrom_external_sfg(rom_offset, cache_enable, mapper,
                            audio_mode == AUDIO_MODE_YM2151_SFG01 ? YM2151_SFG01 : YM2151_SFG05);
        continue;
    }

    ym2151_sfg_variant_t sfg_variant = audio_mode == AUDIO_MODE_YM2151_SFG01 ? YM2151_SFG01 : YM2151_SFG05;

    if (opl4_audio && !system_mapper) {
        debug_trace("DBG launch load opl4");
        loadrom_external_fm(rom_offset, cache_enable, mapper, AUDIO_MODE_OPL4_22K);
        continue;
    }

    if (msxaudio_audio && !system_mapper) {
        debug_trace("DBG launch load msx-audio");
        loadrom_external_fm(rom_offset, cache_enable, mapper, AUDIO_MODE_MSX_AUDIO);
        continue;
    }

    if (makoto_audio && !system_mapper) {
        debug_trace("DBG launch load makoto");
        loadrom_external_fm(rom_offset, cache_enable, mapper, AUDIO_MODE_MAKOTO_OPNA);
        continue;
    }

    if (is_sunrise_sd_mapper(mapper)) {
        sunrise_sd_select_partition(ctrl_sd_partition);
    }

    // Load the selected ROM into the MSX according to the mapper
    switch (mapper) {
       
        case 1:
        case 2:
            loadrom_plain32(rom_offset, cache_enable);
            break;
        case 3:
            if (scc_audio)
                loadrom_konamiscc_scc(rom_offset, cache_enable, audio_mode == AUDIO_MODE_SCC_PLUS ? SCC_ENHANCED : SCC_STANDARD);
            else
                loadrom_konamiscc(rom_offset, cache_enable);
            break;
        case 4:
            loadrom_linear48(rom_offset, cache_enable);
            break;
        case 5:
            loadrom_ascii8(rom_offset, cache_enable); 
            break;
        case 6:
            loadrom_ascii16(rom_offset, cache_enable); 
            break;
        case 7:
            loadrom_konami(rom_offset, cache_enable); 
            break;
        case 8:
            loadrom_neo8(rom_offset); 
            break;
        case 9:
            loadrom_neo16(rom_offset); 
            break;
        case MAPPER_SUNRISE_USB:
            if (external_scc_audio && wifi_support)
                loadrom_sunrise_scc_wifi(rom_offset, cache_enable, false);
            else if (external_scc_audio)
                loadrom_sunrise_scc(rom_offset, cache_enable, false);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC && wifi_support)
                loadrom_sunrise_fmpac_wifi(rom_offset, cache_enable, false);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac(rom_offset, cache_enable, false);
            else if (sfg_slot && wifi_support)
                loadrom_sunrise_sfg_wifi(rom_offset, cache_enable, false, sfg_variant);
            else if (sfg_slot)
                loadrom_sunrise_sfg(rom_offset, cache_enable, false, sfg_variant);
            else if (wifi_support)
                loadrom_sunrise_wifi(rom_offset, cache_enable);
            else
                loadrom_sunrise(rom_offset, cache_enable);
            break;
        case MAPPER_SUNRISE_MAPPER_USB:
            if (external_scc_audio && wifi_support)
                loadrom_sunrise_scc_wifi(rom_offset, cache_enable, true);
            else if (external_scc_audio)
                loadrom_sunrise_scc(rom_offset, cache_enable, true);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC && wifi_support)
                loadrom_sunrise_fmpac_wifi(rom_offset, cache_enable, true);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac(rom_offset, cache_enable, true);
            else if (sfg_slot && wifi_support)
                loadrom_sunrise_sfg_wifi(rom_offset, cache_enable, true, sfg_variant);
            else if (sfg_slot)
                loadrom_sunrise_sfg(rom_offset, cache_enable, true, sfg_variant);
            else if (wifi_support)
                loadrom_sunrise_mapper_wifi(rom_offset, cache_enable);
            else
                loadrom_sunrise_mapper(rom_offset, cache_enable);
            break;
        case MAPPER_SUNRISE_SD:
            if (external_scc_audio && wifi_support)
                loadrom_sunrise_scc_wifi_sd(rom_offset, cache_enable, false);
            else if (external_scc_audio)
                loadrom_sunrise_scc_sd(rom_offset, cache_enable, false);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC && wifi_support)
                loadrom_sunrise_fmpac_wifi_sd(rom_offset, cache_enable, false);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_sd(rom_offset, cache_enable, false);
            else if (sfg_slot && wifi_support)
                loadrom_sunrise_sfg_wifi_sd(rom_offset, cache_enable, false, sfg_variant);
            else if (sfg_slot)
                loadrom_sunrise_sfg_sd(rom_offset, cache_enable, false, sfg_variant);
            else if (wifi_support)
                loadrom_sunrise_wifi_sd(rom_offset, cache_enable);
            else
                loadrom_sunrise_sd(rom_offset, cache_enable);
            break;
        case MAPPER_SUNRISE_MAPPER_SD:
            if (external_scc_audio && wifi_support)
                loadrom_sunrise_scc_wifi_sd(rom_offset, cache_enable, true);
            else if (external_scc_audio)
                loadrom_sunrise_scc_sd(rom_offset, cache_enable, true);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC && wifi_support)
                loadrom_sunrise_fmpac_wifi_sd(rom_offset, cache_enable, true);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_sd(rom_offset, cache_enable, true);
            else if (sfg_slot && wifi_support)
                loadrom_sunrise_sfg_wifi_sd(rom_offset, cache_enable, true, sfg_variant);
            else if (sfg_slot)
                loadrom_sunrise_sfg_sd(rom_offset, cache_enable, true, sfg_variant);
            else if (wifi_support)
                loadrom_sunrise_mapper_wifi_sd(rom_offset, cache_enable);
            else
                loadrom_sunrise_mapper_sd(rom_offset, cache_enable);
            break;
        case MAPPER_C2_SD:
            loadrom_c2_sd(rom_offset, cache_enable);
            break;
        case MAPPER_C2_USB:
            loadrom_c2_usb(rom_offset, cache_enable);
            break;
        case MAPPER_MEGARAM_SD:
            if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_common(rom_offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, false, true, true);
            else
                loadrom_sunrise_megaram_sd(rom_offset, cache_enable);
            break;
        case MAPPER_MEGARAM_USB:
            if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_common(rom_offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, false, true, true);
            else
                loadrom_sunrise_megaram_usb(rom_offset, cache_enable);
            break;
        case MAPPER_MEGARAM:
            loadrom_megaram(rom_offset, cache_enable);
            break;
        case MAPPER_DSK:
            // Dual PSG needs no branch of its own: the plain and mapper DSK
            // loops start it through system_audio_init_for_sunrise().
            if (dsk_megaram) {
                // The Nextor MegaRAM loaders keep the entry's 1MB mapper choice;
                // the MegaRAM SCC profiles are served by the plain MegaRAM loop.
                if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                    loadrom_sunrise_fmpac_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper, true);
                else
                    loadrom_sunrise_megaram_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, dsk_mapper);
            }
            else if (external_scc_audio)
                loadrom_sunrise_scc_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper, false);
            else if (sfg_slot)
                loadrom_sunrise_sfg_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper, sfg_variant);
            else if (dsk_mapper)
                loadrom_sunrise_mapper_dsk(rom_offset, cache_enable);
            else
                loadrom_sunrise_dsk(rom_offset, cache_enable);
            break;
        case 12:
            loadrom_ascii16x_flash(rom_offset, cache_enable, selected->Name, false);
            break;
        case MAPPER_ASCII16X_FR:
            loadrom_ascii16x_flash(rom_offset, cache_enable, selected->Name, true);
            break;
        case 13:
            loadrom_planar64(rom_offset, cache_enable);
            break;
        case 14:
            if (scc_audio)
                loadrom_manbow2_scc(rom_offset, cache_enable, audio_mode == AUDIO_MODE_SCC_PLUS ? SCC_ENHANCED : SCC_STANDARD);
            else
                loadrom_manbow2(rom_offset, cache_enable);
            break;
        default:
                printf("Debug: Unsupported ROM mapper: %d\n", mapper);
            break;
    }
    }
    
}
