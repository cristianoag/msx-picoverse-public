// Shared runtime state: browser, options, WaveGame, File Hunter
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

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
static bool last_selection_unsaved = false; // Set by File Hunter: the path above is not on the card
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
static volatile uint8_t ctrl_mapper_source = MAPPER_SRC_UNKNOWN; // MAPPER_SRC_* of the entry whose options were last loaded
// Source of the last few on-demand detections, keyed by the entry's offset in
// sd_path_buffer (the record's mapper byte has no room for it). A slot is free
// while its source is 0. Cleared whenever the path buffer is rebuilt.
#define MAPPER_SRC_CACHE_SIZE 8u
static uint16_t mapper_src_cache_offset[MAPPER_SRC_CACHE_SIZE];
static uint8_t mapper_src_cache_source[MAPPER_SRC_CACHE_SIZE];
static uint8_t mapper_src_cache_next = 0;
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
