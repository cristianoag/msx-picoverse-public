// Manbow2 mapper and flash emulation
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// Manbow2 mapper - Konami SCC banking + AMD AM29F040B flash emulation
// 8KB banks at 0x4000-0x5FFF / 0x6000-0x7FFF / 0x8000-0x9FFF / 0xA000-0xBFFF.
// Bank-switch writes land at 0x?000-0x?7FF for each page (Konami SCC layout).
// The last 64KB of the ROM (flash offset 0x70000-0x7FFFF) is treated as a
// writable sector emulating the AMD AM29F040B flash chip used by Manbow2 to
// persist save data via the standard JEDEC unlock+program/erase sequence.
// -----------------------------------------------------------------------
enum manbow2_flash_state {
    MBW2_READ = 0,
    MBW2_CMD1,
    MBW2_CMD2,
    MBW2_AUTOSELECT,
    MBW2_PROGRAM,
    MBW2_ERASE_CMD1,
    MBW2_ERASE_CMD2,
    MBW2_ERASE_CMD3
};

typedef struct {
    uint8_t bank_regs[4];
    enum manbow2_flash_state state;
    uint8_t *writable_sram;
    uint32_t writable_offset;
    uint32_t writable_size;
} manbow2_ctx_t;

static inline void __not_in_flash_func(handle_manbow2_write)(uint16_t addr, uint8_t data, void *ctx)
{
    manbow2_ctx_t *mb = (manbow2_ctx_t *)ctx;

    if (addr < 0x4000u || addr > 0xBFFFu)
        return;

    uint8_t page = (uint8_t)((addr - 0x4000u) >> 13);
    uint32_t flash_addr = (uint32_t)mb->bank_regs[page] * 0x2000u + (addr & 0x1FFFu);

    // Konami SCC-style bank latches at 0x?000-0x?7FF of each 8KB page.
    if ((addr & 0x1800u) == 0x1000u)
        mb->bank_regs[page] = data & 0x3Fu;

    // AMD reset
    if (data == 0xF0u)
    {
        mb->state = MBW2_READ;
        return;
    }

    switch (mb->state)
    {
        case MBW2_READ:
            if ((flash_addr & 0x7FFu) == 0x555u && data == 0xAAu)
                mb->state = MBW2_CMD1;
            break;
        case MBW2_CMD1:
            if ((flash_addr & 0x7FFu) == 0x2AAu && data == 0x55u)
                mb->state = MBW2_CMD2;
            else
                mb->state = MBW2_READ;
            break;
        case MBW2_CMD2:
            if      (data == 0xA0u) mb->state = MBW2_PROGRAM;
            else if (data == 0x90u) mb->state = MBW2_AUTOSELECT;
            else if (data == 0x80u) mb->state = MBW2_ERASE_CMD1;
            else                     mb->state = MBW2_READ;
            break;
        case MBW2_PROGRAM:
            if (flash_addr >= mb->writable_offset &&
                flash_addr <  mb->writable_offset + mb->writable_size)
            {
                uint32_t sram_off = flash_addr - mb->writable_offset;
                mb->writable_sram[sram_off] &= data;
            }
            mb->state = MBW2_READ;
            break;
        case MBW2_ERASE_CMD1:
            if ((flash_addr & 0x7FFu) == 0x555u && data == 0xAAu)
                mb->state = MBW2_ERASE_CMD2;
            else
                mb->state = MBW2_READ;
            break;
        case MBW2_ERASE_CMD2:
            if ((flash_addr & 0x7FFu) == 0x2AAu && data == 0x55u)
                mb->state = MBW2_ERASE_CMD3;
            else
                mb->state = MBW2_READ;
            break;
        case MBW2_ERASE_CMD3:
            if (data == 0x30u)
            {
                if (flash_addr >= mb->writable_offset &&
                    flash_addr <  mb->writable_offset + mb->writable_size)
                    memset(mb->writable_sram, 0xFF, mb->writable_size);
            }
            mb->state = MBW2_READ;
            break;
        case MBW2_AUTOSELECT:
            break;
    }
}

// Common Manbow2 setup: caches the first (CACHE_SIZE - writable_size) bytes of
// the ROM into rom_sram (mirrors multirom's strategy) and reserves the tail of
// rom_sram for the emulated 64KB writable AMD flash sector. Returns rom_base /
// writable_sram / available_length to the caller.
static inline void __not_in_flash_func(loadrom_manbow2_setup)(
    uint32_t offset,
    const uint8_t **rom_base_out,
    uint32_t *available_length_out,
    uint8_t **writable_sram_out,
    uint32_t writable_offset,
    uint32_t writable_size)
{
    uint32_t reduced_cache = CACHE_SIZE - writable_size;

    // Limit prepare_rom_source's caching to `reduced_cache` so the tail of
    // rom_sram is left untouched for the writable flash sector.
    rom_cache_capacity = reduced_cache;
    prepare_rom_source(offset, true, 0u, rom_base_out, available_length_out);
    rom_cache_capacity = CACHE_SIZE; // restore default for next ROM type

    uint8_t *writable_sram = &rom_sram[reduced_cache];

    // Seed the writable AMD flash sector mirror from the ROM payload.
    // rom_data points to flash for flash-resident ROMs and to PSRAM for
    // SD-resident ROMs, so a single source path works for both.
    {
        const uint8_t *src = rom_data + offset;

        if (*available_length_out >= writable_offset + writable_size)
        {
            memcpy(writable_sram, src + writable_offset, writable_size);
        }
        else if (*available_length_out > writable_offset)
        {
            uint32_t partial = *available_length_out - writable_offset;
            memcpy(writable_sram, src + writable_offset, partial);
            memset(writable_sram + partial, 0xFF, writable_size - partial);
        }
        else
        {
            memset(writable_sram, 0xFF, writable_size);
        }
    }

    *writable_sram_out = writable_sram;
}

static inline void __not_in_flash_func(handle_ascii16x_write_simple)(uint16_t addr, uint8_t data, uint16_t *bank_regs)
{
    if (addr >= 0x6000u && addr <= 0x67FFu)
        bank_regs[0] = data;
    else if (addr >= 0x7000u && addr <= 0x77FFu)
        bank_regs[1] = data;
}
