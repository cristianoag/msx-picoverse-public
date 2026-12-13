// Sunrise SCC and SFG loaders
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

typedef struct {
    sunrise_ide_t *ide;
    uint8_t mapper_reg[4];
    uint8_t subslot_reg;
    uint8_t nextor_subslot;
    uint8_t mapper_subslot;
    uint8_t scc_subslot;
    bool wifi_enable;
    bool mapper_enable;
} sunrise_scc_bus_t;

static inline void __not_in_flash_func(sunrise_scc_drain_writes)(sunrise_scc_bus_t *bus)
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
        else if (subslot == bus->scc_subslot)
            SCC_write(&scc_instance, addr, data);
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc_common)(
    uint32_t offset,
    bool cache_enable,
    sunrise_backend_task_fn_t core1_task,
    sunrise_backend_attach_fn_t attach_ctx,
    bool wifi_enable,
    bool mapper_enable)
{
    fmpac_wait_for_expanded_bootstrap();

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
    if (wifi_enable)
        wifi_uart_init_once();

    sunrise_scc_bus_t bus = {
        .ide = &ide,
        .mapper_reg = { 3, 2, 1, 0 },
        .subslot_reg = wifi_enable ? 0x20u : 0x10u,
        .nextor_subslot = wifi_enable ? 1u : 0u,
        .mapper_subslot = wifi_enable ? 2u : 1u,
        .scc_subslot = wifi_enable ? 3u : 2u,
        .wifi_enable = wifi_enable,
        .mapper_enable = mapper_enable,
    };
    const uint8_t nextor_subslot = bus.nextor_subslot;
    const uint8_t mapper_subslot = bus.mapper_subslot;
    const uint8_t scc_subslot = bus.scc_subslot;

    // SCC state and the I2S DMA channel must be set up before the shared
    // storage/audio Core 1 task starts, as in the FM-PAC loader.
    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    multicore_launch_core1(core1_task);
    msx_pio_bus_init();

    while (true)
    {
        if (wifi_enable)
            wifi_service();

        sunrise_scc_drain_writes(&bus);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (mapper_enable && port >= 0xFCu && port <= 0xFFu)
                bus.mapper_reg[port - 0xFCu] = io_data & 0x3Fu;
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
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read; commit writes captured since the top-of-loop
            // drain (ENASLT, RAM, SCC) so it is not decoded with stale state.
            sunrise_scc_drain_writes(&bus);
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
                else if (active_subslot == scc_subslot)
                {
                    in_window = external_scc_read(addr, &data);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_scc_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, false, mapper_enable);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc_sd)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_scc_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, false, mapper_enable);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc_wifi)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_scc_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, true, mapper_enable);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_scc_wifi_sd)(uint32_t offset, bool cache_enable, bool mapper_enable)
{
    loadrom_sunrise_scc_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, true, mapper_enable);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg)(uint32_t offset, bool cache_enable, bool mapper_enable, ym2151_sfg_variant_t variant)
{
    loadrom_sunrise_sfg_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, false, mapper_enable, variant);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg_sd)(uint32_t offset, bool cache_enable, bool mapper_enable, ym2151_sfg_variant_t variant)
{
    loadrom_sunrise_sfg_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, false, mapper_enable, variant);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg_wifi)(uint32_t offset, bool cache_enable, bool mapper_enable, ym2151_sfg_variant_t variant)
{
    loadrom_sunrise_sfg_common(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, true, mapper_enable, variant);
}

static void __no_inline_not_in_flash_func(loadrom_sunrise_sfg_wifi_sd)(uint32_t offset, bool cache_enable, bool mapper_enable, ym2151_sfg_variant_t variant)
{
    loadrom_sunrise_sfg_common(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, true, mapper_enable, variant);
}
