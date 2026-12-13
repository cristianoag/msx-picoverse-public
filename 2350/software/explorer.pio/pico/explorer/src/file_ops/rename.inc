// Rename microSD and flash entries
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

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
