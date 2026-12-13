// Planar 64KB loader
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// loadrom_planar64 - 64KB Planar ROM (no mapper)
// Linear 64KB ROM mapped at 0x0000-0xFFFF (typical MSX2 boot games like
// Game Master 2). AB header is at 0x4000.
// -----------------------------------------------------------------------
void __no_inline_not_in_flash_func(loadrom_planar64)(uint32_t offset, bool cache_enable)
{
    const uint8_t *rom_base;
    uint32_t available_length;
    prepare_rom_source(offset, cache_enable, 65536u, &rom_base, &available_length);

    msx_pio_bus_init();

    while (true)
    {
        wavegame_service_io();
        uint16_t addr = wavegame_get_read_addr();
        wavegame_service_io();

        bool in_window = true; // 64KB linear: drive all reads
        uint8_t data = 0xFFu;
        if (available_length == 0u || addr < available_length)
            data = read_rom_byte(rom_base, addr);

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}
