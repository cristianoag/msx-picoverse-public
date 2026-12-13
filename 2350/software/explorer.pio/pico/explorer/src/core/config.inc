// Build constants, protocol definitions and shared types
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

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
#define CTRL_MAPPER_SRC 0xBFA9 // Control: how the selected entry's mapper was found (MAPPER_SRC_*); load read-back
#define MAPPER_SRC_UNKNOWN   0u // Not tracked (flash entry, DSK, or no detection this session)
#define MAPPER_SRC_ROMDB     MAPPER_DETECT_SRC_ROMDB     // SHA1 matched the ROM database
#define MAPPER_SRC_HEURISTIC MAPPER_DETECT_SRC_HEURISTIC // Header rules or opcode scoring
#define MAPPER_SRC_FILENAME  3u // Mapper tag in the file name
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
