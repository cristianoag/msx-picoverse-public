// FM-PAC loader
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void __not_in_flash_func(fmpac_wait_for_expanded_bootstrap)(void)
{
    static const uint8_t bootstrap_rom[] = {
        0x41, 0x42, 0x0A, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xF3, 0xDB, 0xF4, 0xF6, 0x80, 0xD3, 0xF4, 0xC7
    };

    msx_pio_bus_init();

    bool restart_detected = false;
    bool init_called = false;

    while (!restart_detected)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
        }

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
}

void __no_inline_not_in_flash_func(loadrom_fmpac)(uint32_t offset, bool cache_enable, uint8_t mapper)
{
    debug_trace("DBG fmpac enter");
    fmpac_wait_for_expanded_bootstrap();
    debug_trace("DBG fmpac bootstrap done");

    uint8_t bank8_regs[4] = {0, 1, 2, 3};
    uint8_t ascii16_regs[2] = {0, 1};
    uint16_t neo8_regs[6] = {0, 1, 2, 3, 4, 5};
    uint16_t neo16_regs[3] = {0, 1, 2};
    uint16_t ascii16x_regs[2] = {0, 0};

    // ASCII8 (RomAscii8kB) resets all switchable 8 KB windows to block 0.
    if (mapper == 5u)
    {
        bank8_regs[0] = 0; bank8_regs[1] = 0; bank8_regs[2] = 0; bank8_regs[3] = 0;
    }

    const uint8_t *rom_base = NULL;
    uint32_t available_length = 0;
    if ((mapper == 22u || mapper == 12u) && ascii16x_flash_setup(offset, fr_rom_name, mapper == 22u))
    {
        mapper = 22u; // the FlashROM device serves the cartridge
    }
    else
    {
        // No writable array (ASC16X-FR) or not even the bank cache: plain
        // read-only ASCII16-X.
        if (mapper == 22u)
            mapper = 12u;
        prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);
    }
    const uint8_t *fmpac_bios_base = flash_rom + FMPAC_BIOS_FLASH_OFFSET;

    uint8_t subslot_reg = 0x00u;
    memset(&system_fmpac, 0, sizeof(system_fmpac));
    system_fmpac.control = 0x10u;

    bank8_ctx_t bank8_ctx = { .bank_regs = bank8_regs };
    bank8_ctx_t ascii16_ctx = { .bank_regs = ascii16_regs };
    bank16_ctx_t neo8_ctx = { .bank_regs = neo8_regs };
    bank16_ctx_t neo16_ctx = { .bank_regs = neo16_regs };

    debug_trace("DBG fmpac bus init");
    msx_pio_bus_init();
    debug_trace("DBG fmpac start audio out");
    start_msx_music_audio_output();
    debug_trace("DBG fmpac loop start");

    bool read_pending = false;
    uint16_t pending_addr = 0;
    while (true)
    {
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
            if (active_subslot == 0)
            {
                switch (mapper)
                {
                    case 3:  handle_konamiscc_write(waddr, wdata, &bank8_ctx); break;
                    case 5:  handle_ascii8_write(waddr, wdata, &bank8_ctx); break;
                    case 6:  handle_ascii16_write(waddr, wdata, &ascii16_ctx); break;
                    case 7:  handle_konami_write(waddr, wdata, &bank8_ctx); break;
                    case 8:  handle_neo8_write(waddr, wdata, &neo8_ctx); break;
                    case 9:  handle_neo16_write(waddr, wdata, &neo16_ctx); break;
                    case 12: handle_ascii16x_write_simple(waddr, wdata, ascii16x_regs); break;
                    case 22: fr_game_write(waddr, wdata); break;
                }
            }
            else if (active_subslot == 3)
            {
                fmpac_handle_write(&system_fmpac, waddr, wdata);
            }
        }

        // Core 0 services the MSX I/O bus here, matching the SYSTEM FM-PAC
        // loader. The captor FIFO is eight entries deep, so it has to be
        // emptied by the loop that polls continuously; leaving it to the audio
        // core cost whole bursts of FM register writes.
        {
            uint16_t io_addr;
            uint8_t io_data;
            while (pio_try_get_io_write(&io_addr, &io_data))
            {
                uint8_t port = io_addr & 0xFFu;
                if (main_psg_handle_io_write(port, io_data))
                    continue;
                if (port == MSX_MUSIC_PORT_REG || port == MSX_MUSIC_PORT_DATA)
                {
#if EXPLORER_USB_STDIO_DEBUG
                    fmpac_io_fm_writes++;
#endif
                    atrace_note_opll_write(port, port == MSX_MUSIC_PORT_DATA, io_data);
                    msx_music_write_io(port, io_data);
                }
            }

            while (pio_try_get_io_read(&io_addr))
            {
                pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read,
                                    pio_build_token(false, 0xFFu));
            }
        }

        if (!read_pending && !pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            pending_addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            read_pending = true;
            // /WAIT holds this read. Revisit the write drain before decoding
            // it, including any late-captured 0xFFFF subslot switch.
            continue;
        }
        if (read_pending)
        {
            uint16_t addr = pending_addr;
            uint8_t data = 0xFFu;
            bool in_window = true;

            if (addr == 0xFFFFu)
            {
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;
                if (active_subslot == 0)
                {
                    uint32_t rel = 0;
                    bool mapped = false;

                    switch (mapper)
                    {
                        case 1:
                        case 2:
                            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
                            rel = addr - 0x4000u;
                            break;
                        case 3:
                        case 5:
                        case 7:
                            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
                            if (mapped)
                            {
                                uint32_t block = bank8_regs[(addr - 0x4000u) >> 13];
                                if (available_length != 0u)
                                {
                                    uint32_t nrBlocks = (available_length + 0x1FFFu) >> 13;
                                    if (block >= nrBlocks)
                                        block &= (nrBlocks - 1u);
                                }
                                rel = (block << 13) | (addr & 0x1FFFu);
                            }
                            break;
                        case 4:
                            mapped = (addr <= 0xBFFFu);
                            rel = addr;
                            break;
                        case 6:
                            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
                            if (mapped)
                            {
                                uint32_t block = ascii16_regs[(addr >> 15) & 1u];
                                if (available_length != 0u)
                                {
                                    uint32_t nrBlocks = (available_length + 0x3FFFu) >> 14;
                                    if (block >= nrBlocks)
                                        block &= (nrBlocks - 1u);
                                }
                                rel = (block << 14) | (addr & 0x3FFFu);
                            }
                            break;
                        case 8:
                            mapped = (addr <= 0xBFFFu);
                            if (mapped && (addr >> 13) < 6u)
                                rel = ((uint32_t)(neo8_regs[addr >> 13] & 0x0FFFu) << 13) | (addr & 0x1FFFu);
                            break;
                        case 9:
                            mapped = (addr <= 0xBFFFu);
                            if (mapped && (addr >> 14) < 3u)
                                rel = ((uint32_t)(neo16_regs[addr >> 14] & 0x0FFFu) << 14) | (addr & 0x3FFFu);
                            break;
                        case 12:
                            mapped = true;
                            rel = ((uint32_t)ascii16x_regs[((addr >> 14) & 1u) ? 0u : 1u] << 14) | (addr & 0x3FFFu);
                            break;
                        case 13:
                            mapped = true;
                            rel = addr;
                            break;
                        case 22:
                            // The writable device answers by itself (data stays FFh
                            // outside 4000h-BFFFh, where the cartridge is driven all the same).
                            (void)fr_game_read(addr, &data);
                            break;
                    }

                    if (mapped && (available_length == 0u || rel < available_length))
                        data = read_rom_byte(rom_base, rel);
                }
                else if (active_subslot == 3 && addr >= 0x4000u && addr <= 0x7FFFu)
                {
                    data = fmpac_handle_read(&system_fmpac, fmpac_bios_base, addr);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            read_pending = false;
            if (fr_state.idle_work)
                fr_service(true);
        }
        else if (fr_state.idle_work)
            fr_service(false);

        tight_loop_contents();
    }
}
