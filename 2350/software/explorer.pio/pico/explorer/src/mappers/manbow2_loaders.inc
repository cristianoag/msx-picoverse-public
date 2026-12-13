// Manbow2 loaders
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// loadrom_manbow2 - Manbow2 (Konami SCC-banked + AMD flash) without SCC audio
void __no_inline_not_in_flash_func(loadrom_manbow2)(uint32_t offset, bool cache_enable)
{
    (void)cache_enable;

    static const uint32_t WRITABLE_SECTOR_SIZE   = 0x10000u;  // 64KB
    static const uint32_t WRITABLE_SECTOR_OFFSET = 0x70000u;  // 448KB

    const uint8_t *rom_base;
    uint32_t available_length;
    uint8_t *writable_sram;
    loadrom_manbow2_setup(offset, &rom_base, &available_length, &writable_sram,
                           WRITABLE_SECTOR_OFFSET, WRITABLE_SECTOR_SIZE);

    manbow2_ctx_t mb = {
        .bank_regs       = {0, 1, 2, 3},
        .state           = MBW2_READ,
        .writable_sram   = writable_sram,
        .writable_offset = WRITABLE_SECTOR_OFFSET,
        .writable_size   = WRITABLE_SECTOR_SIZE,
    };

    msx_pio_bus_init();

    while (true)
    {
        // Busy-poll write FIFO + read FIFO together. Manbow2's AMD flash
        // command sequences burst multiple writes (0x555=0xAA, 0x2AA=0x55,
        // 0xA0/0x80, then data) without intervening reads â€” using a blocking
        // read here would let the write FIFO overflow and stall the bus.
        uint16_t addr;
        while (true)
        {
            uint16_t waddr; uint8_t wdata;
            while (pio_try_get_write(&waddr, &wdata))
                handle_manbow2_write(waddr, wdata, &mb);
            if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                break;
            }
        }

        { uint16_t waddr; uint8_t wdata;
          while (pio_try_get_write(&waddr, &wdata))
              handle_manbow2_write(waddr, wdata, &mb); }

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint8_t page = (uint8_t)((addr - 0x4000u) >> 13);
            uint32_t rel = (uint32_t)mb.bank_regs[page] * 0x2000u + (addr & 0x1FFFu);

            if (mb.state == MBW2_AUTOSELECT)
            {
                // AM29F040B device IDs (manufacturer 0x01 AMD, device 0xA4)
                uint32_t id_addr = rel & 0x03u;
                if      (id_addr == 0x00u) data = 0x01u;
                else if (id_addr == 0x01u) data = 0xA4u;
                else if (id_addr == 0x02u)
                    data = (rel >= mb.writable_offset && rel < mb.writable_offset + mb.writable_size) ? 0x00u : 0x01u;
                else                       data = 0x00u;
            }
            else
            {
                if (rel >= mb.writable_offset && rel < mb.writable_offset + mb.writable_size)
                    data = writable_sram[rel - mb.writable_offset];
                else if (available_length == 0u || rel < available_length)
                    data = read_rom_byte(rom_base, rel); // SRAM cache up to rom_cached_size, then flash
            }
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// loadrom_manbow2_scc - Manbow2 mapper with SCC/SCC+ audio emulation
void __no_inline_not_in_flash_func(loadrom_manbow2_scc)(uint32_t offset, bool cache_enable, uint32_t scc_type)
{
    (void)cache_enable;

    static const uint32_t WRITABLE_SECTOR_SIZE   = 0x10000u;
    static const uint32_t WRITABLE_SECTOR_OFFSET = 0x70000u;

    const uint8_t *rom_base;
    uint32_t available_length;
    uint8_t *writable_sram;
    loadrom_manbow2_setup(offset, &rom_base, &available_length, &writable_sram,
                           WRITABLE_SECTOR_OFFSET, WRITABLE_SECTOR_SIZE);

    manbow2_ctx_t mb = {
        .bank_regs       = {0, 1, 2, 3},
        .state           = MBW2_READ,
        .writable_sram   = writable_sram,
        .writable_offset = WRITABLE_SECTOR_OFFSET,
        .writable_size   = WRITABLE_SECTOR_SIZE,
    };

    // Hold WAIT to freeze Z80 during audio subsystem init.
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    memset(&scc_instance, 0, sizeof(SCC));
    scc_instance.clk  = SCC_CLOCK;
    scc_instance.rate = SCC_SAMPLE_RATE;
    SCC_set_quality(&scc_instance, 1);
    scc_instance.type = scc_type;
    SCC_reset(&scc_instance);

    i2s_audio_init_scc();
    multicore_launch_core1(core1_scc_audio);

    msx_pio_bus_init();

    while (true)
    {
        // Busy-poll write FIFO + read FIFO together (see loadrom_manbow2 for
        // rationale â€” AMD flash command sequences burst writes without reads).
        uint16_t addr;
        while (true)
        {
            uint16_t waddr; uint8_t wdata;
            while (pio_try_get_write(&waddr, &wdata))
            {
                handle_manbow2_write(waddr, wdata, &mb);
                SCC_write(&scc_instance, waddr, wdata);
            }
            if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                break;
            }
        }

        { uint16_t waddr; uint8_t wdata;
          while (pio_try_get_write(&waddr, &wdata))
          {
              handle_manbow2_write(waddr, wdata, &mb);
              SCC_write(&scc_instance, waddr, wdata);
          } }

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            // SCC register read window
            bool is_scc_read = false;
            if (scc_instance.active)
            {
                uint32_t scc_reg_start = scc_instance.base_adr + 0x800u;
                if (addr >= scc_reg_start && addr <= (scc_reg_start + 0xFFu))
                    is_scc_read = true;
            }
            if (scc_type == SCC_ENHANCED && (addr & 0xFFFEu) == 0xBFFEu)
                is_scc_read = true;

            if (is_scc_read)
            {
                data = (uint8_t)SCC_read(&scc_instance, addr);
            }
            else
            {
                uint8_t page = (uint8_t)((addr - 0x4000u) >> 13);
                uint32_t rel = (uint32_t)mb.bank_regs[page] * 0x2000u + (addr & 0x1FFFu);

                if (mb.state == MBW2_AUTOSELECT)
                {
                    uint32_t id_addr = rel & 0x03u;
                    if      (id_addr == 0x00u) data = 0x01u;
                    else if (id_addr == 0x01u) data = 0xA4u;
                    else if (id_addr == 0x02u)
                        data = (rel >= mb.writable_offset && rel < mb.writable_offset + mb.writable_size) ? 0x00u : 0x01u;
                    else                       data = 0x00u;
                }
                else
                {
                    if (rel >= mb.writable_offset && rel < mb.writable_offset + mb.writable_size)
                        data = writable_sram[rel - mb.writable_offset];
                    else if (available_length == 0u || rel < available_length)
                        data = read_rom_byte(rom_base, rel);
                }
            }
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}
