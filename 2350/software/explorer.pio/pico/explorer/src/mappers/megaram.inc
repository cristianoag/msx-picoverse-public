// MegaRAM loaders
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

typedef struct {
    sunrise_ide_t *ide;
    uint8_t mapper_reg[4];
    uint8_t megaram_bank_reg[4];
    uint8_t subslot_reg;
    bool megaram_write_enabled;
    bool megaram_scc_audio;
    bool mapper_enable;
} sunrise_megaram_bus_t;

// Out of line: called twice per loop iteration, and SRAM has little headroom.
static void __no_inline_not_in_flash_func(sunrise_megaram_drain_writes)(sunrise_megaram_bus_t *bus)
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
        if (subslot == 0u)
        {
            if (addr >= 0x4000u && addr <= 0x7FFFu)
                sunrise_ide_handle_write(bus->ide, addr, data);
        }
        else if (subslot == 1u && bus->mapper_enable)
        {
            uint32_t offset = ((uint32_t)mapper_page_from_reg(bus->mapper_reg[page]) << 14) |
                              (addr & 0x3FFFu);
            mapper_write_byte(offset, data);
        }
        else if (subslot == 3u && addr >= 0x4000u && addr <= 0xBFFFu)
        {
            megaram_handle_write(addr, data, bus->megaram_bank_reg,
                                 bus->megaram_write_enabled, bus->megaram_scc_audio);
        }
    }
}

static void __not_in_flash_func(loadrom_sunrise_megaram_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx,
    bool mapper_enable)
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

    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_sunrise_mapper_rom_source(offset, cache_enable, &rom_base, &available_length);

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);

    // PSRAM fills and SCC/I2S setup finish before the shared storage/audio
    // Core 1 task starts, matching the FM-PAC MegaRAM loader.
    if ((mapper_enable && !psram_prepare_mapper_region()) || !psram_prepare_megaram_region())
    {
        while (true) { tight_loop_contents(); }
    }

    if (mapper_enable)
        mapper_fill_ff();
    megaram_fill_ff();

    sunrise_megaram_bus_t bus = {
        .ide = &ide,
        .mapper_reg = { 3, 2, 1, 0 },
        .megaram_bank_reg = { 0, 1, 2, 3 },
        .subslot_reg = 0x10u,
        .megaram_write_enabled = false,
        .megaram_scc_audio = megaram_scc_audio_selected(),
        .mapper_enable = mapper_enable,
    };

    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    multicore_launch_core1(core1_task);
    msx_pio_bus_init();

    while (true)
    {
        sunrise_megaram_drain_writes(&bus);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (port >= 0xFCu && port <= 0xFFu && mapper_enable)
                bus.mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
            else if (port == 0x8Eu || port == 0x8Fu)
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
            else if (port >= 0xFCu && port <= 0xFFu && mapper_enable)
            {
                in_window = true;
                data = (uint8_t)(0xC0u | (bus.mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            else if (port == 0x8Eu || port == 0x8Fu)
            {
                bus.megaram_write_enabled = true;
            }
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read; commit late subslot/bank/SCC writes first.
            sunrise_megaram_drain_writes(&bus);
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

                if (active_subslot == 0)
                {
                    if (addr >= 0x4000u && addr <= 0x7FFFu)
                    {
                        in_window = true;
                        uint8_t ide_data;
                        if (sunrise_ide_handle_read(&ide, addr, &ide_data))
                            data = ide_data;
                        else
                        {
                            uint8_t seg = ide.segment;
                            uint32_t rel = ((uint32_t)seg << 14) + (addr & 0x3FFFu);
                            if (available_length == 0u || rel < available_length)
                                data = read_rom_byte(rom_base, rel);
                        }
                    }
                }
                else if (active_subslot == 1 && mapper_enable)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(bus.mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
                else if (active_subslot == 3 && addr >= 0x4000u && addr <= 0xBFFFu)
                {
                    in_window = true;
                    data = megaram_handle_read(addr, bus.megaram_bank_reg,
                                               bus.megaram_write_enabled, bus.megaram_scc_audio);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

void __no_inline_not_in_flash_func(loadrom_sunrise_megaram_sd)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_megaram_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, true);
}

void __no_inline_not_in_flash_func(loadrom_sunrise_megaram_usb)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_megaram_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, true);
}

// A standalone MegaRAM has no cartridge ROM whose INIT could be patched, so the
// CPU speed stub is served as a tiny transient ROM header at 0x4000 instead:
// "AB", INIT = 0x400A, then the stub and a RET. It disappears the moment software
// starts writing to the RAM (the first MegaRAM write-enable port access).
static uint8_t __noinline megaram_build_boot_overlay(uint8_t *overlay)
{
    if (cpu_mode_launch == CPU_MODE_DEFAULT) return 0;

    uint8_t stub[BOOT_STUB_MAX];
    uint8_t len = build_boot_stub(stub, 0u);
    uint16_t ret_addr = (uint16_t)(0x400Au + len);
    stub[len - 2u] = (uint8_t)(ret_addr & 0xFFu);                            // jp -> the RET below
    stub[len - 1u] = (uint8_t)(ret_addr >> 8);

    memset(overlay, 0, 10u);
    overlay[0] = 'A'; overlay[1] = 'B'; overlay[2] = 0x0Au; overlay[3] = 0x40u;
    memcpy(overlay + 10u, stub, len);
    overlay[10u + len] = 0xC9u;                                              // ret
    return (uint8_t)(11u + len);
}

void __no_inline_not_in_flash_func(loadrom_megaram)(uint32_t offset, bool cache_enable)
{
    (void)offset;
    (void)cache_enable;

    msx_pio_bus_init();

    if (!psram_prepare_megaram_region())
    {
        while (true) { tight_loop_contents(); }
    }

    uint8_t megaram_bank_reg[4] = { 0, 1, 2, 3 };
    bool megaram_write_enabled = false;
    bool megaram_scc_audio = megaram_scc_audio_selected();
    uint8_t boot_overlay[BOOT_STUB_MAX + 12u];
    uint8_t boot_overlay_len = megaram_build_boot_overlay(boot_overlay);
    megaram_fill_ff();

    msx_pio_io_bus_init();
    if (megaram_scc_audio)
    {
        scc_audio_init_for_type(megaram_scc_type_selected());
        i2s_audio_init_scc();
        multicore_launch_core1(core1_scc_audio);
    }

    while (true)
    {
        megaram_drain_writes(megaram_bank_reg, megaram_write_enabled, megaram_scc_audio);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (port == 0x8Eu || port == 0x8Fu)
                megaram_write_enabled = false;
        }

        while (pio_try_get_io_read(&io_addr))
        {
            uint8_t port = io_addr & 0xFFu;
            if (port == 0x8Eu || port == 0x8Fu)
            {
                megaram_write_enabled = true;
                boot_overlay_len = 0;
            }
            io_read_respond(false, 0xFFu);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read; commit late bank/SCC writes first.
            megaram_drain_writes(megaram_bank_reg, megaram_write_enabled, megaram_scc_audio);
            bool in_window = addr >= 0x4000u && addr <= 0xBFFFu;
            uint8_t data = 0xFFu;
            if (in_window)
            {
                uint16_t rel = (uint16_t)(addr - 0x4000u);
                data = rel < boot_overlay_len
                       ? boot_overlay[rel]
                       : megaram_handle_read(addr, megaram_bank_reg, megaram_write_enabled, megaram_scc_audio);
            }
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}
