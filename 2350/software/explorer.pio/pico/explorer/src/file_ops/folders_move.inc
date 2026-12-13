// Create folder, move and download directory
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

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
