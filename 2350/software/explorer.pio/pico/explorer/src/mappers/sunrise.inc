// Sunrise IDE (microSD / DSK) loaders
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

void __no_inline_not_in_flash_func(loadrom_sunrise)(uint32_t offset, bool cache_enable)
{
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    sunrise_usb_set_ide_ctx(&ide);
    multicore_launch_core1(sunrise_usb_task);

    system_audio_init_for_sunrise(true);

    msx_pio_bus_init();

    sunrise_ctx_t ctx = { .ide = &ide };

    while (true)
    {
        uint16_t addr;
        while (true)
        {
            pio_drain_writes(handle_sunrise_write, &ctx);
            if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                break;
            }
        }

        pio_drain_writes(handle_sunrise_write, &ctx);

        bool in_window = (addr >= 0x4000u) && (addr <= 0x7FFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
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

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

// Plain Nextor Sunrise IDE loader shared by the microSD partition and .DSK
// image backends; only the Core 1 storage task differs.
static void __no_inline_not_in_flash_func(loadrom_sunrise_storage)(uint32_t offset, bool cache_enable,
                                                                  void (*core1_task)(void),
                                                                  void (*attach_ctx)(sunrise_ide_t *ide))
{
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 0u, &rom_base, &available_length);

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);
    multicore_launch_core1(core1_task);

    system_audio_init_for_sunrise(true);

    msx_pio_bus_init();

    sunrise_ctx_t ctx = { .ide = &ide };

    while (true)
    {
        uint16_t addr;
        while (true)
        {
            pio_drain_writes(handle_sunrise_write, &ctx);
            if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                break;
            }
        }

        pio_drain_writes(handle_sunrise_write, &ctx);

        bool in_window = (addr >= 0x4000u) && (addr <= 0x7FFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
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

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

void loadrom_sunrise_sd(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_storage(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx);
}

// Boots a .DSK image: the hidden Nextor Sunrise IDE kernel is served from
// flash (offset) while Core 1 exposes the PSRAM-staged image as the IDE disk.
void loadrom_sunrise_dsk(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_storage(offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx);
}

// Nextor Sunrise + 1MB PSRAM mapper loader shared by the microSD partition and
// .DSK image backends; only the Core 1 storage task differs.
typedef struct {
    sunrise_ide_t *ide;
    uint8_t mapper_reg[4];
    uint8_t subslot_reg;
} sunrise_mapper_bus_t;

// Nextor in subslot 0, 1MB mapper in subslot 1. Out of line: it runs twice
// per loop iteration and SRAM has little headroom.
static void __no_inline_not_in_flash_func(sunrise_mapper_drain_writes)(sunrise_mapper_bus_t *bus)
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
        else if (subslot == 1u)
        {
            uint32_t offset = ((uint32_t)mapper_page_from_reg(bus->mapper_reg[page]) << 14) |
                              (addr & 0x3FFFu);
            mapper_write_byte(offset, data);
        }
    }
}

// Nextor Sunrise + 1MB mapper loader shared by the USB, microSD partition and
// .DSK backends; only the Core 1 storage task differs.
static void __no_inline_not_in_flash_func(loadrom_sunrise_mapper_storage)(uint32_t offset, bool cache_enable,
                                                                         void (*core1_task)(void),
                                                                         void (*attach_ctx)(sunrise_ide_t *ide))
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

    // Bring up PSRAM and pre-fill the 1MB mapper region BEFORE launching
    // Core 1. psram_init() runs an interrupts-disabled QMI direct-mode
    // sequence and the subsequent 1MB fill saturates QMI/XIP traffic; if
    // Core 1's SD initialisation runs concurrently from XIP, SPI timing
    // is disrupted and `disk_initialize` fails ("Master device: not
    // found").
    if (!psram_prepare_mapper_region())
    {
        while (true) { tight_loop_contents(); }
    }

    mapper_fill_ff();

    static sunrise_ide_t ide;
    sunrise_ide_init(&ide);

    attach_ctx(&ide);

    sunrise_mapper_bus_t bus = {
        .ide = &ide,
        .mapper_reg = { 3, 2, 1, 0 },
        .subslot_reg = 0x10u,
    };

    // Audio (PSG Mirror) is set up before the shared storage/audio Core 1
    // task starts, as in the C2, MegaRAM, FM-PAC and SCC loaders.
    msx_pio_io_bus_init();
    system_audio_init_for_sunrise(false);
    multicore_launch_core1(core1_task);
    msx_pio_bus_init();

    while (true)
    {
        sunrise_mapper_drain_writes(&bus);

        uint16_t io_addr;
        uint8_t io_data;
        while (pio_try_get_io_write(&io_addr, &io_data))
        {
            uint8_t port = io_addr & 0xFFu;
            if (system_audio_handle_io_write(port, io_data))
                continue;
            if (port >= 0xFCu && port <= 0xFFu)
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
            else if (port >= 0xFCu && port <= 0xFFu)
            {
                in_window = true;
                data = (uint8_t)(0xC0u | (bus.mapper_reg[port - 0xFCu] & 0x3Fu));
            }
            io_read_respond(in_window, data);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            // /WAIT holds this read. Writes captured since the top-of-loop
            // drain (ENASLT at FFFFh, Nextor segment, mapper RAM) must be
            // applied first, or the read is answered from a stale subslot or
            // stale RAM and the MSX eventually runs garbage and freezes.
            sunrise_mapper_drain_writes(&bus);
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
                else if (active_subslot == 1)
                {
                    in_window = true;
                    uint8_t mapper_page = mapper_page_from_reg(bus.mapper_reg[page]);
                    uint32_t mapper_offset = ((uint32_t)mapper_page << 14) | (addr & 0x3FFFu);
                    data = mapper_read_byte(mapper_offset);
                }
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
        }
    }
}

void __no_inline_not_in_flash_func(loadrom_sunrise_mapper)(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_mapper_storage(offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx);
}

void loadrom_sunrise_mapper_sd(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_mapper_storage(offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx);
}

// Boots a .DSK image with Nextor plus the 1MB PSRAM mapper, for machines
// (such as 64KB MSX2+) where plain Nextor leaves the game too little RAM.
void loadrom_sunrise_mapper_dsk(uint32_t offset, bool cache_enable)
{
    loadrom_sunrise_mapper_storage(offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx);
}
