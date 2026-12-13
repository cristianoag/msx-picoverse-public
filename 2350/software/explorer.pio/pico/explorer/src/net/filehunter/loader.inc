// File Hunter launcher
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static inline void __not_in_flash_func(handle_fh_write)(uint16_t addr, uint8_t data, void *ctx)
{
    bool *exit_requested = (bool *)ctx;

    if (addr == MONITOR_ADDR && data == ROM_SELECT_MENU)
    {
        *exit_requested = true;
        fh_result = 1;
        fh_status = FH_STATUS_READY;
        return;
    }

    if (addr >= FH_QUERY_BASE && addr < (FH_QUERY_BASE + FH_QUERY_SIZE))
    {
        fh_query[addr - FH_QUERY_BASE] = data;
        return;
    }

    if (addr == FH_PAGE)
    {
        fh_page_index = data;
        return;
    }
    if (addr == FH_SELECT_L)
    {
        fh_selected_index = (uint16_t)((fh_selected_index & 0xFF00u) | data);
        return;
    }
    if (addr == FH_SELECT_H)
    {
        fh_selected_index = (uint16_t)((fh_selected_index & 0x00FFu) | ((uint16_t)data << 8));
        return;
    }
    if (addr == FH_CMD)
    {
        fh_status = FH_STATUS_BUSY;
        if (data == FH_CMD_LIST_PAGE || data == FH_CMD_SEARCH)
        {
            if (data == FH_CMD_SEARCH || !fh_catalog_loaded)
            {
                fh_copy_query_from_buffer(fh_active_query, sizeof(fh_active_query));
                if (!fh_fetch_catalog(fh_active_query))
                    fh_set_catalog_message("Offline or File Hunter unavailable");
                else
                {
                    printf("[nexus] File Hunter catalog loaded, invoking tracker\n");
                    fflush(stdout);
                    nexus_tracker_checkin_once();
                    printf("[nexus] tracker call returned\n");
                    fflush(stdout);
                    if (fh_catalog_count == 0u)
                        fh_set_empty_catalog_message();
                }
            }
            fh_build_page_buffer();
            fh_result = fh_catalog_count ? 1u : 0u;
        }
        else if (data == FH_CMD_DOWNLOAD)
        {
            fh_progress_percent = 0;
            fh_result = 0;
            if (!fh_download_selected())
                fh_result = 0u;
        }
        else if (data == FH_CMD_EXIT)
        {
            *exit_requested = true;
            fh_result = 1;
        }
        else if (data == FH_CMD_WIFI_STATUS)
        {
            fh_update_wifi_status_text();
            fh_result = 1;
        }
        fh_status = FH_STATUS_READY;
        return;
    }
}

static int __no_inline_not_in_flash_func(loadrom_filehunter)(void)
{
    msx_pio_bus_init();

    bool exit_requested = false;
    fh_page_index = 0;
    fh_result = 0;
    fh_status = FH_STATUS_READY;
    memset(fh_query, 0, sizeof(fh_query));
    memset(fh_active_query, 0, sizeof(fh_active_query));
    fh_active_type = FH_TYPE_ROM;
    fh_catalog_count = 0;
    fh_catalog_loaded = false;
    fh_set_catalog_message("Retrieving File Hunter ROMs...");
    fh_set_offline_status();
    wifi_uart_init_once();

    while (true)
    {
        wifi_service_rx();

        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
            handle_fh_write(waddr, wdata, &exit_requested);
        }

        if (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            if (exit_requested &&
                !gpio_get(PIN_RD) &&
                ((gpio_get_all() & 0xFFFFu) == 0x0000u))
            {
                return ROM_SELECT_MENU;
            }
            tight_loop_contents();
            continue;
        }

        uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
        bool in_window = false;
        uint8_t data = 0xFFu;

        if (exit_requested && addr == 0x0000u)
        {
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
            return ROM_SELECT_MENU;
        }

        data = fh_read_window_byte(addr, &in_window);

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }

    return ROM_SELECT_MENU;
}
