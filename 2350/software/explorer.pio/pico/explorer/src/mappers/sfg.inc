// SFG loaders
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

void __no_inline_not_in_flash_func(loadrom_external_sfg)(uint32_t offset, bool cache_enable, uint8_t mapper, ym2151_sfg_variant_t variant)
{
    fmpac_wait_for_expanded_bootstrap();

    external_scc_game_t game;
    external_scc_game_prepare(&game, offset, cache_enable, mapper);

    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    ym2151_init(variant);
    start_ym2151_audio_output();

    const uint32_t sfg_variant_offset = (variant == YM2151_SFG01) ? SFG_BIOS_VARIANT_SIZE : 0u;
    const uint8_t *sfg_bios_base = flash_rom + SFG_BIOS_FLASH_OFFSET + sfg_variant_offset;

    uint8_t subslot_reg = 0x00u;

    msx_pio_bus_init();

    while (true)
    {
        external_sfg_drain_writes(&game, &subslot_reg);

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);

            // Re-drain: apply any write captured between the drain above and
            // dequeuing this read so the response uses up-to-date bank/subslot.
            external_sfg_drain_writes(&game, &subslot_reg);

            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;
                if (active_subslot == 0)
                {
                    in_window = external_scc_game_read(&game, addr, &data);
                }
                else if (active_subslot == 1)
                    in_window = sfg_read(sfg_bios_base, addr, &data);
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            if (fr_state.idle_work)
                fr_service(true);
        }
        else if (fr_state.idle_work)
            fr_service(false);

        tight_loop_contents();
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx,
    bool wifi_enable,
    bool mapper_enable,
    ym2151_sfg_variant_t variant)
{
    static const uint8_t bootstrap_rom[] = {
        0x41, 0x42, 0x0A, 0x40, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xF3, 0xDB, 0xF4, 0xF6, 0x80, 0xD3,
        0xF4, 0xC7
    };

    msx_pio_bus_init();

    bool restart_detected = false;
    bool init_called = false;

    while (!restart_detected)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata)) { }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            if (init_called && addr == 0x0000u)
            {
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
                restart_detected = true;
            }
            else
            {
                if (addr >= 0x400Au && addr <= 0x4011u) init_called = true;
                bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu);
                uint8_t data = 0xFFu;
                if (in_window)
                {
                    uint32_t rel = addr - 0x4000u;
                    if (rel < sizeof(bootstrap_rom)) data = bootstrap_rom[rel];
                }
                pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            }
        }
        else if (init_called && !gpio_get(PIN_RD) && ((gpio_get_all() & 0xFFFFu) == 0x0000u))
        {
            restart_detected = true;
        }
    }

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_sunrise_mapper_rom_source(offset, cache_enable, &rom_base, &available_length);
    const uint8_t *wifi_rom_base = rom_data + WIFI_BIOS_FLASH_OFFSET;

    if (mapper_enable)
    {
        if (!psram_prepare_mapper_region())
        {
            while (true) { tight_loop_contents(); }
        }
        mapper_fill_ff();
    }

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);
    multicore_launch_core1(core1_task);
    if (wifi_enable)
        wifi_uart_init_once();

    uint8_t mapper_reg[4] = { 3, 2, 1, 0 };
    uint8_t subslot_reg = wifi_enable ? 0x20u : 0x10u;
    const uint8_t nextor_subslot = wifi_enable ? 1u : 0u;
    const uint8_t mapper_subslot = wifi_enable ? 2u : 1u;
    const uint8_t sfg_subslot = wifi_enable ? 3u : 2u;
    const uint32_t sfg_variant_offset = (variant == YM2151_SFG01) ? SFG_BIOS_VARIANT_SIZE : 0u;
    const uint8_t *sfg_bios_base = flash_rom + SFG_BIOS_FLASH_OFFSET + sfg_variant_offset;

    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    msx_pio_bus_init();

    while (true)
    {
        if (wifi_enable)
            wifi_service();

        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
            if (waddr == 0xFFFFu)
            {
                subslot_reg = wdata;
                continue;
            }

            uint8_t page = (waddr >> 14) & 0x03u;
            uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;

            if (wifi_enable && active_subslot == 0u)
            {
                (void)wifi_handle_mem_write(waddr, wdata);
            }
            else if (active_subslot == nextor_subslot)
            {
                if (waddr >= 0x4000u && waddr <= 0x7FFFu)
                    sunrise_ide_handle_write(&ide, waddr, wdata);
            }
            else if (mapper_enable && active_subslot == mapper_subslot)
            {
                uint8_t mapper_page = mapper_page_from_reg(mapper_reg[page]);
                uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (waddr & 0x3FFFu);
                mapper_write_byte(mapper_offset, wdata);
            }
            else if (active_subslot == sfg_subslot)
            {
                bios_slot_write(waddr, wdata);
            }
        }

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
                mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
        }

        while (pio_try_get_io_read(&io_addr))
        {
            uint8_t port = io_addr & 0xFFu;
            bool in_window = false;
            uint8_t data = 0xFFu;
            if (system_audio_handle_io_read(port, &data))
            {
                in_window = true;
            }
            else if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
            {
                in_window = true;
                data = (uint8_t)(0xC0u | (mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);

            // Re-drain memory writes captured between the drain above (and the
            // IO handling that follows it) and dequeuing this read, so the read
            // response reflects the latest bank/subslot state. A bank-switch or
            // ENASLT (0xFFFF) write landing in that gap would otherwise be
            // serviced after this read, returning a stale/corrupt byte and
            // freezing odd-paced ASCII8 games after some time.
            while (pio_try_get_write(&waddr, &wdata))
            {
                if (waddr == 0xFFFFu)
                {
                    subslot_reg = wdata;
                    continue;
                }

                uint8_t wpage = (waddr >> 14) & 0x03u;
                uint8_t wsub = (subslot_reg >> (wpage * 2)) & 0x03u;

                if (wifi_enable && wsub == 0u)
                {
                    (void)wifi_handle_mem_write(waddr, wdata);
                }
                else if (wsub == nextor_subslot)
                {
                    if (waddr >= 0x4000u && waddr <= 0x7FFFu)
                        sunrise_ide_handle_write(&ide, waddr, wdata);
                }
                else if (mapper_enable && wsub == mapper_subslot)
                {
                    uint8_t mapper_page = mapper_page_from_reg(mapper_reg[wpage]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (waddr & 0x3FFFu);
                    mapper_write_byte(mapper_offset, wdata);
                }
                else if (wsub == sfg_subslot)
                {
                    bios_slot_write(waddr, wdata);
                }
            }

            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;

                if (wifi_enable && active_subslot == 0u)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        data = wifi_handle_mem_read(wifi_rom_base, WIFI_BIOS_ROM_SIZE, addr);
                    }
                }
                else if (active_subslot == nextor_subslot)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        uint8_t ide_data;
                        if (sunrise_ide_handle_read(&ide, addr, &ide_data))
                        {
                            data = ide_data;
                        }
                        else
                        {
                            uint8_t seg = ide.segment;
                            uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                            if (available_length == 0u || rel < available_length)
                                data = read_rom_byte(rom_base, rel);
                        }
                    }
                }
                else if (mapper_enable && active_subslot == mapper_subslot)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
                else if (active_subslot == sfg_subslot)
                {
                    in_window = bios_slot_read(sfg_bios_base, addr, &data);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}
