// Directory navigation and partition status text
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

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
