// MSX menu command handling
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void fh_copy_query_from_buffer(char *out, size_t out_size);
static bool fh_fetch_catalog(const char *query);
static void fh_set_catalog_message(const char *message);
static void fh_set_empty_catalog_message(void);
static void fh_build_page_buffer(void);
static bool fh_download_selected(void);
static bool fh_select_downloaded(void);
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
    else if (data == CMD_FH_OPEN_DOWNLOADED)
    {
        fh_selected_index = (uint16_t)((uint8_t)fh_query[0]) |
                            (uint16_t)(((uint8_t)fh_query[1]) << 8);
        fh_result = fh_select_downloaded() ? 1u : 0u;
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
        if (data == SMS_OPEN || data == SMS_STAGE || data == SMS_CLOSE)
        {
            sms_command(data);
        }
        else if (data == CMD_APPLY_FILTER)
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
                    if ((flags & (FOLDER_FLAG | MP3_FLAG)) == 0 && !is_dsk_record(rec) && !sms_board(mapper_code_from_record_byte(rec->Mapper))) {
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
                 data == CMD_FH_DOWNLOAD || data == CMD_FH_OPEN_DOWNLOADED || data == CMD_FH_WIFI_STATUS ||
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
