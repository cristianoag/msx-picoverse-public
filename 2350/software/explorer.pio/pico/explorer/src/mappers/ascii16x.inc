// ASCII16-X mapper
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// ASCII16-X mapper - 16KB banks at 0x4000-0x7FFF / 0x8000-0xBFFF with
// extended addressing (12-bit bank number).
//
// Bank-switch writes use an ASCII16-like layout, but the high nibble of the
// register address supplies bits 8-11 of the bank number so the mapper can
// address far more than 256 banks.
//
// Two variants are provided:
//   mapper 12 (ASC16X)    - read-only cartridge, flash commands ignored
//   mapper 22 (ASC16X-FR) - adds the writable FlashROM device, persisted to
//                           a .FLA image on the microSD card
// -----------------------------------------------------------------------

// ASCII16-X bank cache backing store.
//
// Explorer's rom_sram is a PSRAM region, so serving mapper reads from it
// costs a QMI transaction per byte and stretches /WAIT on every cartridge
// access.  Borrow the OPLL tll_table (128KB of internal SRAM, meaningful
// only while an MSX-MUSIC instance exists) so ASCII16-X reads come from real
// internal SRAM, matching the standalone loadrom firmware.  When MSX-MUSIC
// is enabled the table is off limits and we fall back to the PSRAM path.
#define ASCII16X_SLOT_SIZE  16384u
#define ASCII16X_SRAM_SLOTS 8u

typedef struct {
    uint16_t     bank_regs[2];
    bank_cache_t cache;
} ascii16x_bank_ctx_t;

static inline void __not_in_flash_func(ascii16x_decode_bank_write)(
    uint16_t addr, uint8_t data, uint16_t *bank_out, uint8_t *page_out)
{
    switch (addr & 0xF000u)
    {
        case 0x2000u: case 0x6000u: case 0xA000u: case 0xE000u: *page_out = 0; break;
        case 0x3000u: case 0x7000u: case 0xB000u: case 0xF000u: *page_out = 1; break;
        default: *page_out = 0xFFu; return;
    }

    *bank_out = (uint16_t)(((uint16_t)((addr >> 8) & 0x0Fu) << 8) | data);
}

static inline void __not_in_flash_func(handle_ascii16x_bank_write)(uint16_t addr, uint8_t data, void *ctx)
{
    ascii16x_bank_ctx_t *st = (ascii16x_bank_ctx_t *)ctx;

    uint16_t bank = 0;
    uint8_t page = 0xFFu;
    ascii16x_decode_bank_write(addr, data, &bank, &page);
    if (page > 1u) return;

    st->bank_regs[page] = bank;
    st->cache.page_slot[page] = bcache_ensure(&st->cache, bank);
}

// Pick the bank cache backing store: internal SRAM borrowed from the unused
// OPLL table when possible, otherwise the PSRAM ROM cache region.
// Returns NULL when neither is available.
// Set while an FM chip profile (OPL4, MSX-AUDIO, Makoto) owns the table.
static bool fr_arena_busy;
// Bank-cache slots that fit in the arena beyond the chip's first 32 KB (0: none).
static uint8_t fr_arena_cache_slots;

static uint8_t *__no_inline_not_in_flash_func(ascii16x_borrow_sram_cache)(void)
{
    if (msx_music_instance != NULL || fr_arena_busy)
        return NULL;
    return (uint8_t *)OPLL_borrow_table_memory(ASCII16X_SRAM_SLOTS * ASCII16X_SLOT_SIZE);
}

// With an FM chip the cache takes the arena beyond the chip's own state, so
// cartridge reads stay in internal SRAM instead of going through the QMI and
// the XIP cache the audio core shares.
static uint8_t *__no_inline_not_in_flash_func(ascii16x_borrow_chip_arena_cache)(uint8_t *slots_out)
{
    if (!fr_arena_busy || fr_arena_cache_slots == 0u)
        return NULL;
    *slots_out = fr_arena_cache_slots;
    return (uint8_t *)OPLL_borrow_table_memory(0u) + FM_ARENA_CHIP_LIMIT;
}

static bool __no_inline_not_in_flash_func(ascii16x_select_cache_store)(
    uint8_t **store_out, uint8_t *slots_out)
{
    uint8_t *sram_cache = ascii16x_borrow_sram_cache();

    if (sram_cache != NULL)
    {
        *store_out = sram_cache;
        *slots_out = (uint8_t)ASCII16X_SRAM_SLOTS;
        return true;
    }

    if (!psram_prepare_rom_cache())
        return false;

    *store_out = rom_sram;
    *slots_out = (uint8_t)(CACHE_SIZE / ASCII16X_SLOT_SIZE);
    return true;
}

// -----------------------------------------------------------------------
// loadrom_ascii16x - read-only ASCII16-X (mapper 12)
// -----------------------------------------------------------------------
// Bank switching only. Flash command sequences are ignored, which is what
// the overwhelming majority of ASCII16-X ROMs expect.
void __no_inline_not_in_flash_func(loadrom_ascii16x)(uint32_t offset, bool cache_enable)
{
    (void)cache_enable;

    ascii16x_bank_ctx_t state;
    memset(&state, 0, sizeof(state));

    const uint8_t *rom_base;
    uint32_t available_length;

    uint8_t *cache_store = NULL;
    uint8_t cache_slots = 0;
    if (!ascii16x_select_cache_store(&cache_store, &cache_slots))
        return;

    // Don't preload via prepare_rom_source â€” bcache manages the slots directly.
    prepare_rom_source(offset, false, 0u, &rom_base, &available_length);

    bcache_init(&state.cache, ASCII16X_SLOT_SIZE, 2, rom_data + offset, active_rom_size,
                cache_store, cache_slots);

    bcache_prefill(&state.cache);

    // Initial bank 0 visible at both windows.
    state.cache.page_slot[0] = bcache_find(&state.cache, 0);
    state.cache.page_slot[1] = state.cache.page_slot[0];

    // bcache reads via slot index, bypassing read_rom_byte.
    rom_cached_size = 0;

    msx_pio_bus_init();

    while (true)
    {
        uint16_t addr = pio_get_read_draining_writes(handle_ascii16x_bank_write, &state);

        pio_drain_writes_only(handle_ascii16x_bank_write, &state);

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint8_t page_idx = ((addr >> 14) & 0x01u) ? 0u : 1u;
            int8_t slot = state.cache.page_slot[page_idx];
            if (slot >= 0)
                data = state.cache.slot_base[(uint32_t)slot * state.cache.slot_size + (addr & 0x3FFFu)];
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}
