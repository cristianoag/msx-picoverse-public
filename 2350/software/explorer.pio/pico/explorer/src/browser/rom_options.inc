// Per-ROM options and last selection
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void mapper_src_cache_reset(void) {
    memset(mapper_src_cache_source, 0, sizeof(mapper_src_cache_source));
    mapper_src_cache_next = 0;
}

static void mapper_src_cache_store(uint16_t path_offset, uint8_t source) {
    uint8_t slot = mapper_src_cache_next;
    for (uint8_t i = 0; i < MAPPER_SRC_CACHE_SIZE; i++) {
        if (mapper_src_cache_source[i] && mapper_src_cache_offset[i] == path_offset) {
            slot = i;
            break;
        }
    }
    if (slot == mapper_src_cache_next) {
        mapper_src_cache_next = (uint8_t)((slot + 1u) % MAPPER_SRC_CACHE_SIZE);
    }
    mapper_src_cache_offset[slot] = path_offset;
    mapper_src_cache_source[slot] = source;
}

// How the mapper of a microSD ROM was found: a tag in its name, or the source
// of the last detection that ran on it.
static uint8_t mapper_src_for_record(uint16_t record_index) {
    if ((records[record_index].Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG | MP3_FLAG)) != SOURCE_SD_FLAG) {
        return MAPPER_SRC_UNKNOWN;
    }
    uint16_t offset = sd_path_offsets[record_index];
    if (offset == 0xFFFF) {
        return MAPPER_SRC_UNKNOWN;
    }
    if (mapper_number_from_filename(basename_from_path(sd_path_buffer + offset)) != 0) {
        return MAPPER_SRC_FILENAME;
    }
    for (uint8_t i = 0; i < MAPPER_SRC_CACHE_SIZE; i++) {
        if (mapper_src_cache_source[i] && mapper_src_cache_offset[i] == offset) {
            return mapper_src_cache_source[i];
        }
    }
    return MAPPER_SRC_UNKNOWN;
}

static void process_load_options_request(void) {
    ctrl_ack_value = 0;
    ctrl_mapper_value = 0;
    ctrl_mapper_source = MAPPER_SRC_UNKNOWN;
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
    ctrl_mapper_source = mapper_src_for_record(record_index);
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
    if (br >= PVC_OPTIONS_MAPPER_SIZE && data[6] != 0 && !is_system_mapper(data[6]) && (sms_board(mapper_code_from_record_byte(rec->Mapper)) ? sms_board(data[6]) :
         data[6] <= MAPPER_DESCRIPTION_COUNT) && !is_dsk_record(rec) &&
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

    if (!last_selection_unsaved && source == last_selection_source && strcmp(path, last_selection_path) == 0) {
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
    last_selection_unsaved = false;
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
    last_selection_unsaved = false;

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
