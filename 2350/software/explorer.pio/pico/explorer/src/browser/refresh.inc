// Directory scan and record refresh
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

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
    mapper_src_cache_reset();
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
                bool is_rom = has_rom_extension(fno.fname) || has_sms_extension(fno.fname);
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

                uint8_t mapper = has_sms_extension(fno.fname) ? SMS_SEGA : mapper_number_from_filename(fno.fname);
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
        mapper_src_cache_reset();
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
            bool is_rom = has_rom_extension(fno.fname) || has_sms_extension(fno.fname);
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

            uint8_t mapper = has_sms_extension(fno.fname) ? SMS_SEGA : mapper_number_from_filename(fno.fname);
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
    uint8_t source = MAPPER_SRC_FILENAME;
    if (mapper == 0) {
        mapper = detect_rom_type_from_file(path, (uint32_t)rec->Size, &source);
    }

    ctrl_mapper_value = mapper;
    if (mapper != 0) {
        rec->Mapper = (uint8_t)(flags | mapper);
        mapper_src_cache_store(sd_path_offsets[record_index], source);
    } else {
        rec->Mapper = flags;
    }

    ctrl_cmd_state = 0;
}
