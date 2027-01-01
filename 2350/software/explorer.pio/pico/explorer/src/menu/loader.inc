// MSX menu launcher
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static uint8_t __no_inline_not_in_flash_func(menu_read_byte)(uint16_t addr, bool *in_window)
{
    uint8_t data = 0xFFu;
    *in_window = addr >= 0x4000u && addr <= 0xBFFFu;
    if (!*in_window) return data;

    if (sms_open && (unsigned)(addr - SMS_WINDOW) < sizeof(sms_client))
        return sms_client[addr - SMS_WINDOW];

    if (addr >= CTRL_BASE_ADDR && addr <= CTRL_BASE_ADDR + 0x0Fu)
    {
        if (fh_menu_window_active)
        {
            switch (addr)
            {
                case CTRL_COUNT_L: data = (uint8_t)(fh_catalog_count & 0xFFu); break;
                case CTRL_COUNT_H: data = (uint8_t)(fh_catalog_count >> 8); break;
                case CTRL_PAGE: data = fh_page_index; break;
                case CTRL_STATUS: data = fh_status; break;
                case CTRL_CMD: data = ctrl_cmd_state; break;
                case CTRL_MATCH_L: data = (uint8_t)(fh_selected_index & 0xFFu); break;
                case CTRL_MATCH_H: data = (uint8_t)(fh_selected_index >> 8); break;
                case CTRL_MAPPER: data = (uint8_t)(fh_progress_percent & 0xFFu); break;
                case CTRL_ACK: data = (uint8_t)(fh_progress_percent >> 8); break;
                case CTRL_AUDIO: data = fh_result; break;
                case CTRL_WIFI_SUPPORT:
                case CTRL_PSG_EMULATION:
                case CTRL_WAVEGAME_ROM:
                case CTRL_SD_PARTITION:
                case CTRL_SD_BROWSE_PARTITION:
                case CTRL_AUDIO_VOLUME: data = 0; break;
            }
        }
        else
        {
            switch (addr)
            {
                case CTRL_COUNT_L: data = (uint8_t)(total_record_count & 0xFFu); break;
                case CTRL_COUNT_H: data = (uint8_t)(total_record_count >> 8); break;
                case CTRL_PAGE: data = current_page; break;
                case CTRL_STATUS: data = ctrl_status_value; break;
                case CTRL_CMD: data = ctrl_cmd_state; break;
                case CTRL_MATCH_L: data = (uint8_t)(match_index & 0xFFu); break;
                case CTRL_MATCH_H: data = (uint8_t)(match_index >> 8); break;
                case CTRL_MAPPER: data = ctrl_mapper_value; break;
                case CTRL_ACK: data = ctrl_ack_value; break;
                case CTRL_AUDIO: data = ctrl_audio_selection; break;
                case CTRL_WIFI_SUPPORT: data = ctrl_wifi_support; break;
                case CTRL_PSG_EMULATION: data = ctrl_psg_emulation; break;
                case CTRL_WAVEGAME_ROM: data = ctrl_wavegame_rom; break;
                case CTRL_SD_PARTITION: data = ctrl_sd_partition; break;
                case CTRL_SD_BROWSE_PARTITION: data = sd_browse_partition; break;
                case CTRL_AUDIO_VOLUME: data = ctrl_audio_volume; break;
            }
        }
    }
    else if (addr >= MP3_CTRL_BASE && addr <= MP3_CTRL_BASE + 0x0Fu)
    {
        uint16_t elapsed = mp3_get_elapsed_seconds();
        uint16_t total = mp3_get_total_seconds();
        switch (addr)
        {
            case MP3_CTRL_STATUS: data = mp3_get_status(); break;
            case MP3_CTRL_ELAPSED_L: data = (uint8_t)elapsed; break;
            case MP3_CTRL_ELAPSED_H: data = (uint8_t)(elapsed >> 8); break;
            case MP3_CTRL_TOTAL_L: data = (uint8_t)total; break;
            case MP3_CTRL_TOTAL_H: data = (uint8_t)(total >> 8); break;
            case MP3_CTRL_INDEX_L: data = (uint8_t)mp3_selected_index; break;
            case MP3_CTRL_INDEX_H: data = (uint8_t)(mp3_selected_index >> 8); break;
            case MP3_CTRL_MODE: data = mp3_play_mode; break;
        }
    }
    else if (!fh_menu_window_active && addr >= CTRL_SD_PARTITION_INFO_BASE &&
             addr < CTRL_SD_PARTITION_INFO_BASE + CTRL_SD_PARTITION_INFO_SIZE)
        data = ctrl_sd_partition_info[addr - CTRL_SD_PARTITION_INFO_BASE];
    else if (addr >= CTRL_CHIP_ID_BASE && addr < CTRL_CHIP_ID_BASE + CTRL_CHIP_ID_SIZE)
        data = (uint8_t)pico_chip_id[addr - CTRL_CHIP_ID_BASE];
    else if (!fh_menu_window_active && addr == CTRL_VDP_FREQ)
        data = ctrl_vdp_frequency;
    else if (!fh_menu_window_active && addr == CTRL_CPU_MODE)
        data = ctrl_cpu_mode;
    else if (!fh_menu_window_active && addr == CTRL_MEGARAM)
        data = ctrl_megaram;
    else if (!fh_menu_window_active && addr == CTRL_MAPPER_SRC)
        data = ctrl_mapper_source;
    else if (addr == CTRL_NET_STATUS)
        data = esp_net_status;
    else if (addr == CTRL_DISK_ACT)
        data = sd_activity_counter;
    else if (!fh_menu_window_active && addr >= CTRL_FLASH_FREE_KB && addr < CTRL_FLASH_FREE_KB + 2u)
        data = (uint8_t)(flash_free_kb >> ((addr - CTRL_FLASH_FREE_KB) * 8u));
    else if (!fh_menu_window_active && addr >= CTRL_FLASH_LARGEST_KB && addr < CTRL_FLASH_LARGEST_KB + 2u)
        data = (uint8_t)(flash_largest_kb >> ((addr - CTRL_FLASH_LARGEST_KB) * 8u));
    else if (fh_menu_window_active && addr >= FH_STATUS_TEXT_BASE && addr < FH_STATUS_TEXT_BASE + FH_STATUS_TEXT_SIZE)
        data = (uint8_t)fh_wifi_status_text[addr - FH_STATUS_TEXT_BASE];
    else if (addr >= DATA_BASE_ADDR && addr < DATA_BASE_ADDR + DATA_BUFFER_SIZE)
        data = page_buffer[addr - DATA_BASE_ADDR];
    else if ((uint32_t)(addr - 0x4000u) < MENU_ROM_SIZE)
        data = rom_sram[addr - 0x4000u];
    return data;
}

//load the MSX Menu ROM into the MSX
int __no_inline_not_in_flash_func(loadrom_msx_menu)(uint32_t offset)
{
    if (!psram_prepare_rom_cache())
    {
        return 0xFFFF;
    }

    //setup the rom_sram buffer for the 32KB ROM
    gpio_init(PIN_WAIT); // Init wait signal pin
    gpio_set_dir(PIN_WAIT, GPIO_OUT); // Set the WAIT signal as output
    gpio_put(PIN_WAIT, 0); // Wait until we are ready to read the ROM
    memset(rom_sram, 0, MENU_ROM_SIZE); // Clear the SRAM buffer
    memcpy(rom_sram, flash_rom + offset, MENU_ROM_SIZE); // Load full 32KB menu ROM
    gpio_set_dir(PIN_WAIT, GPIO_IN); // Lets go!

    flash_store_load_records(); // Read the flash ROM entries from the configuration area
    set_root_path();
    refresh_records_for_current_path();

    // Core 1 is intentionally NOT launched here. Folder navigation,
    // mapper detection, and SD enumeration all run on Core 0 from the
    // menu loop's idle branch, so the SD card has a single owner and
    // Core 1 cannot contend on shared buses. Core 1 is lazy-started
    // by ensure_mp3_core1_started() the first time an MP3 command is
    // dispatched. The cross-core command queue is a small FIFO so
    // SELECT+PLAY (issued ~10 ms apart by the menu) both fit while
    // mp3_init() is still running on Core 1.

    uint16_t rom_index = 0;
    gpio_set_dir_in_masked(0xFF << 16); // Set data bus to input mode
    bool rom_selected = false; // ROM selected flag
    rom_cached_size = MENU_ROM_SIZE;
    msx_pio_bus_init();

    explorer_menu_ctx_t menu_ctx = {0};

    while (true)
    {
        pio_drain_writes(handle_menu_write_explorer, &menu_ctx);

        if (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read)) {
            // PIO idle (SLTSL high).  On MSX1 the BIOS never selects
            // the cartridge at addr 0x0000 after rst 0x00, so detect
            // the reboot on the raw bus via GPIO.
            if (menu_ctx.rom_selected &&
                !gpio_get(PIN_RD) &&
                ((gpio_get_all() & 0xFFFFu) == 0x0000u))
            {
                return menu_ctx.rom_index;
            }
            // Background work runs on Core 0 during MSX bus idle: chunked
            // SD directory refresh, mapper detection, and bridging MP3
            // commands to Core 1 (lazy-launched on first MP3 command).
            core1_bg_work();
            tight_loop_contents();
            continue;
        }

        uint16_t addr = (uint16_t)pio_sm_get_blocking(msx_bus.pio, msx_bus.sm_read);

        pio_drain_writes(handle_menu_write_explorer, &menu_ctx);

        // The pending opcode read holds /WAIT through staging, outside the write handler.
        if (sms_pending) sms_stage();
        if (sms_staged && addr == SMS_WINDOW + sizeof(sms_client) - 1)
            sms_armed = true;
        if (sms_armed && addr == 0) sms_run();

        bool in_window = false;

        if (menu_ctx.rom_selected && addr == 0x0000u)
        {
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
            return menu_ctx.rom_index;
        }

        uint8_t data = menu_read_byte(addr, &in_window);
        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
    // Old implementation disabled
    /*
    while (true)
    {
        // Check control signals
        bool sltsl = !(gpio_get(PIN_SLTSL)); // Slot selected (active low)
        bool rd = !(gpio_get(PIN_RD));       // Read cycle (active low)

        uint16_t addr = gpio_get_all() & 0x00FFFF; // Read the address bus
        //uint16_t addr = sio_hw->gpio_in & 0x00FFFF;
        if (sltsl) 
        {
            bool wr = !(gpio_get(PIN_WR));       // Write cycle (active low, not used)

            if (wr && addr >= CTRL_QUERY_BASE && addr < (CTRL_QUERY_BASE + CTRL_QUERY_SIZE))
            {
                    uint8_t value = (gpio_get_all() >> 16) & 0xFF;
                    filter_query[addr - CTRL_QUERY_BASE] = (char)value;
                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == CTRL_CMD)
            {
                    uint8_t cmd = (gpio_get_all() >> 16) & 0xFF;
                    ctrl_cmd_state = cmd;
                    if (cmd == CMD_APPLY_FILTER)
                    {
                        filter_query[CTRL_QUERY_SIZE - 1] = '\0';
                        apply_filter();
                        current_page = 0;
                        build_page_buffer(current_page);
                    }
                    else if (cmd == CMD_FIND_FIRST)
                    {
                        filter_query[CTRL_QUERY_SIZE - 1] = '\0';
                        find_first_match();
                    }
                    else if (cmd == CMD_ENTER_DIR)
                    {
                        process_enter_dir_request();
                        ctrl_cmd_state = CMD_ENTER_DIR;
                    }
                    else if (cmd == CMD_DETECT_MAPPER)
                    {
                        uint16_t index = (uint16_t)((uint8_t)filter_query[0]) |
                                         (uint16_t)(((uint8_t)filter_query[1]) << 8);
                        detect_mapper_index = index;
                        detect_mapper_pending = true;
                        ctrl_mapper_value = 0;
                        ctrl_cmd_state = CMD_DETECT_MAPPER;
                    }
                    else if (cmd == CMD_SET_MAPPER)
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
                                if ((flags & (FOLDER_FLAG | MP3_FLAG)) == 0 && !is_dsk_record(rec)) {
                                    rec->Mapper = (uint8_t)(flags | mapper);
                                    ctrl_ack_value = 1;
                                }
                            }
                        }
                        ctrl_cmd_state = 0;
                    }
                    else if (cmd == CMD_SET_SOURCE)
                    {
                        uint8_t mode = (uint8_t)filter_query[0];
                        if (mode > SOURCE_MODE_SD) {
                            mode = SOURCE_MODE_ALL;
                        }
                        cancel_refresh_work();
                        browse_source_mode = mode;
                        sd_current_path[0] = '/';
                        sd_current_path[1] = '\0';
                        memset(filter_query, 0, sizeof(filter_query));
                        refresh_requested = true;
                        ctrl_cmd_state = 0;
                    }
                    else if (cmd == CMD_PREPARE_QUICK_RUN)
                    {
                        process_prepare_quick_run_request();
                        ctrl_cmd_state = 0;
                    }
                    else if (cmd == CMD_DELETE_SD_FILE)
                    {
                        process_delete_sd_file_request();
                    }
                    if (cmd != CMD_ENTER_DIR && cmd != CMD_DETECT_MAPPER && cmd != CMD_DELETE_SD_FILE) {
                        ctrl_cmd_state = 0;
                    }
                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == MP3_CTRL_INDEX_L)
            {
                    uint8_t value = (gpio_get_all() >> 16) & 0xFF;
                    mp3_selected_index = (uint16_t)((mp3_selected_index & 0xFF00u) | value);
                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == MP3_CTRL_INDEX_H)
            {
                    uint8_t value = (gpio_get_all() >> 16) & 0xFF;
                    mp3_selected_index = (uint16_t)((mp3_selected_index & 0x00FFu) | ((uint16_t)value << 8));
                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == MP3_CTRL_CMD)
            {
                    uint8_t cmd = (gpio_get_all() >> 16) & 0xFF;

                    if (cmd == MP3_CMD_SELECT)
                    {
                        if (mp3_selected_index < total_record_count)
                        {
                            mp3_pending_index = mp3_selected_index;
                            mp3_pending_select = true;
                        }
                    }
                    else if (cmd == MP3_CMD_PLAY || cmd == MP3_CMD_STOP ||
                             cmd == MP3_CMD_PAUSE || cmd == MP3_CMD_RESUME ||
                             cmd == MP3_CMD_TOGGLE_MUTE || cmd == MP3_CMD_NEXT ||
                             cmd == MP3_CMD_PREVIOUS)
                    {
                        mp3_pending_cmd = cmd;
                    }

                    while (!(gpio_get(PIN_WR))) {
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16);
            }

            if (wr && addr == CTRL_PAGE)
            {
                    uint8_t page = (gpio_get_all() >> 16) & 0xFF;
                    if (page != current_page)
                    {
                        current_page = page;
                        build_page_buffer(current_page);
                    }
                    while (!(gpio_get(PIN_WR))) { // Wait until the write cycle completes (WR goes high)
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16); // Set data bus to input mode
            }

            if (wr && addr == MONITOR_ADDR) // Monitor ROM address to select the ROM
            {   
                    uint8_t selected_index = (gpio_get_all() >> 16) & 0xFF;
                    if (selected_index < total_record_count) {
                        rom_index = filtered_indices[selected_index];
                    } else {
                        rom_index = 0;
                    }
                    while (!(gpio_get(PIN_WR))) { // Wait until the write cycle completes (WR goes high){
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16); // Set data bus to input mode
                    rom_selected = true;    // ROM selected
            }

            if (addr >= 0x4000 && addr <= 0xBFFF) // Check if the address is within the ROM range
            {   
                if (rd)
                {
                    if (addr >= CTRL_BASE_ADDR && addr <= (CTRL_BASE_ADDR + 0x0F))
                    {
                        uint8_t ctrl_value = 0xFF;
                        switch (addr)
                        {
                            case CTRL_COUNT_L:
                                ctrl_value = (uint8_t)(total_record_count & 0xFFu);
                                break;
                            case CTRL_COUNT_H:
                                ctrl_value = (uint8_t)((total_record_count >> 8) & 0xFFu);
                                break;
                            case CTRL_PAGE:
                                ctrl_value = current_page;
                                break;
                            case CTRL_STATUS:
                                ctrl_value = ctrl_status_value;
                                break;
                            case CTRL_CMD:
                                ctrl_value = ctrl_cmd_state;
                                break;
                            case CTRL_MATCH_L:
                                ctrl_value = (uint8_t)(match_index & 0xFFu);
                                break;
                            case CTRL_MATCH_H:
                                ctrl_value = (uint8_t)((match_index >> 8) & 0xFFu);
                                break;
                            case CTRL_MAPPER:
                                ctrl_value = ctrl_mapper_value;
                                break;
                            case CTRL_ACK:
                                ctrl_value = ctrl_ack_value;
                                break;
                        }
                        gpio_set_dir_out_masked(0xFF << 16); // Set data bus to output mode
                        gpio_put_masked(0xFF0000, (uint32_t)ctrl_value << 16);
                        while (!(gpio_get(PIN_RD))) {
                            tight_loop_contents();
                        }
                        gpio_set_dir_in_masked(0xFF << 16);
                        continue;
                    }

                    if (addr >= MP3_CTRL_BASE && addr <= (MP3_CTRL_BASE + 0x0F))
                    {
                        uint8_t ctrl_value = 0xFF;
                        uint16_t elapsed = mp3_get_elapsed_seconds();
                        uint16_t total = mp3_get_total_seconds();

                        switch (addr)
                        {
                            case MP3_CTRL_STATUS:
                                ctrl_value = mp3_get_status();
                                break;
                            case MP3_CTRL_ELAPSED_L:
                                ctrl_value = (uint8_t)(elapsed & 0xFFu);
                                break;
                            case MP3_CTRL_ELAPSED_H:
                                ctrl_value = (uint8_t)((elapsed >> 8) & 0xFFu);
                                break;
                            case MP3_CTRL_TOTAL_L:
                                ctrl_value = (uint8_t)(total & 0xFFu);
                                break;
                            case MP3_CTRL_TOTAL_H:
                                ctrl_value = (uint8_t)((total >> 8) & 0xFFu);
                                break;
                            case MP3_CTRL_INDEX_L:
                                ctrl_value = (uint8_t)(mp3_selected_index & 0xFFu);
                                break;
                            case MP3_CTRL_INDEX_H:
                                ctrl_value = (uint8_t)((mp3_selected_index >> 8) & 0xFFu);
                                break;
                        }
                        gpio_set_dir_out_masked(0xFF << 16);
                        gpio_put_masked(0xFF0000, (uint32_t)ctrl_value << 16);
                        while (!(gpio_get(PIN_RD))) {
                            tight_loop_contents();
                        }
                        gpio_set_dir_in_masked(0xFF << 16);
                        continue;
                    }

                    gpio_set_dir_out_masked(0xFF << 16); // Set data bus to output mode
                    uint8_t data;
                    if (addr >= DATA_BASE_ADDR && addr < (DATA_BASE_ADDR + DATA_BUFFER_SIZE)) {
                        data = page_buffer[addr - DATA_BASE_ADDR];
                    } else {
                        uint32_t rom_addr = (uint32_t)(addr - 0x4000); // Offset within 32KB menu ROM
                        data = rom_sram[rom_addr];
                    }
                    gpio_put_masked(0xFF0000, (uint32_t)data << 16); // Write the data to the data bus
                    while (!(gpio_get(PIN_RD))) { // Wait until the read cycle completes (RD goes high)
                        tight_loop_contents();
                    }
                    gpio_set_dir_in_masked(0xFF << 16); // Set data bus to input mode
                }
            } 
        }

        if (rd && addr == 0x0000 && rom_selected)   // lets return the rom_index and load the selected ROM
        {
            return rom_index;
        }
    }
    */
}
