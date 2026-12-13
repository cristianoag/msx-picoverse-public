// microSD card and partition mounting
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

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
static uint8_t detect_rom_type_from_file(const char *path, uint32_t size, uint8_t *source) {
    *source = 0;
    if (size > MAX_ROM_SIZE || size < MIN_ROM_SIZE) {
        return 0;
    }

    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ);
    if (fr != FR_OK) {
        return 0;
    }

    fatfs_reader_ctx_t ctx = { .fil = &fil, .cur_offset = 0, .failed = false };
    uint8_t mapper = mapper_detect_stream_ex(size, fatfs_reader_cb, &ctx, source);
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
