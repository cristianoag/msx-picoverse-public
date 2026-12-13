// Flash ROM store: background copy job
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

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
