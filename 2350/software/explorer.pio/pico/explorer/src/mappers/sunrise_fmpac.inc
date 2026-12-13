// Sunrise FM-PAC loaders
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

typedef struct {
    sunrise_ide_t *ide;
    uint8_t mapper_reg[4];
    uint8_t megaram_bank_reg[4];
    uint8_t subslot_reg;
    uint8_t nextor_subslot;
    uint8_t mapper_subslot;
    uint8_t fmpac_subslot;
    bool wifi_enable;
    bool mapper_enable;
    bool megaram_enable;
    bool megaram_write_enabled;
} sunrise_fmpac_bus_t;

static inline void __not_in_flash_func(sunrise_fmpac_drain_writes)(sunrise_fmpac_bus_t *bus)
{
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_write(&addr, &data))
    {
        if (addr == 0xFFFFu)
        {
            bus->subslot_reg = data;
            continue;
        }
        uint8_t page = addr >> 14;
        uint8_t subslot = (bus->subslot_reg >> (page * 2)) & 0x03u;
        if (bus->wifi_enable && subslot == 0u)
            (void)wifi_handle_mem_write(addr, data);
        else if (subslot == bus->nextor_subslot)
        {
            if (addr >= 0x4000u && addr <= 0x7FFFu)
                sunrise_ide_handle_write(bus->ide, addr, data);
        }
        else if (bus->mapper_enable && subslot == bus->mapper_subslot)
        {
            uint32_t offset = ((uint32_t)mapper_page_from_reg(bus->mapper_reg[page]) << 14) |
                              (addr & 0x3FFFu);
            mapper_write_byte(offset, data);
        }
        else if (subslot == bus->fmpac_subslot)
            fmpac_handle_write(&system_fmpac, addr, data);
        else if (bus->megaram_enable && subslot == 3u && addr >= 0x4000u && addr <= 0xBFFFu)
        {
            if (bus->megaram_write_enabled)
                megaram_write_byte(addr, data, bus->megaram_bank_reg);
            else
                megaram_bank_switch_write(addr, data, bus->megaram_bank_reg);
        }
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx,
    bool wifi_enable,
    bool mapper_enable,
    bool megaram_enable)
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
    const uint8_t *fmpac_bios_base = flash_rom + FMPAC_BIOS_FLASH_OFFSET;

    if (mapper_enable)
    {
        if (!psram_prepare_mapper_region())
        {
            while (true) { tight_loop_contents(); }
        }
        mapper_fill_ff();
    }

    if (megaram_enable)
    {
        if (!psram_prepare_megaram_region())
        {
            panic("FMPAC: cannot allocate MegaRAM");
        }
        megaram_fill_ff();
    }

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);
    if (wifi_enable)
        wifi_uart_init_once();

    const uint8_t nextor_subslot = wifi_enable ? 1u : 0u;
    const uint8_t mapper_subslot = wifi_enable ? 2u : 1u;
    const uint8_t fmpac_subslot = wifi_enable ? 3u : 2u;
    sunrise_fmpac_bus_t bus = {
        .ide = &ide,
        .mapper_reg = { 3, 2, 1, 0 },
        .megaram_bank_reg = { 0, 1, 2, 3 },
        .subslot_reg = wifi_enable ? 0x20u : 0x10u,
        .nextor_subslot = nextor_subslot,
        .mapper_subslot = mapper_subslot,
        .fmpac_subslot = fmpac_subslot,
        .wifi_enable = wifi_enable,
        .mapper_enable = mapper_enable,
        .megaram_enable = megaram_enable,
    };
    memset(&system_fmpac, 0, sizeof(system_fmpac));
    system_fmpac.control = 0x10u;

    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    multicore_launch_core1(core1_task);
    msx_pio_bus_init();

    while (true)
    {
        if (wifi_enable)
            wifi_service();

        sunrise_fmpac_drain_writes(&bus);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
                bus.mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
            else if (megaram_enable && (port == 0x8Eu || port == 0x8Fu))
                bus.megaram_write_enabled = false;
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
                data = (uint8_t)(0xC0u | (bus.mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            else if (megaram_enable && (port == 0x8Eu || port == 0x8Fu))
                bus.megaram_write_enabled = true;
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read; commit writes captured during I/O service
            // before decoding its subslot, ROM bank or mapper page.
            sunrise_fmpac_drain_writes(&bus);
            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~bus.subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (bus.subslot_reg >> (page * 2)) & 0x03u;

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
                    uint8_t mapper_page = mapper_page_from_reg(bus.mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
                else if (active_subslot == fmpac_subslot && addr >= 0x4000u && addr <= 0x7FFFu)
                {
                    in_window = true;
                    data = fmpac_handle_read(&system_fmpac, fmpac_bios_base, addr);
                }
                else if (megaram_enable && active_subslot == 3u && addr >= 0x4000u && addr <= 0xBFFFu)
                {
                    in_window = true;
                    data = megaram_read_byte(addr, bus.megaram_bank_reg);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_fmpac_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, false, mapper_enable, false);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac_sd)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_fmpac_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, false, mapper_enable, false);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac_wifi)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_fmpac_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, true, mapper_enable, false);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_fmpac_wifi_sd)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_fmpac_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, true, mapper_enable, false);
}
