// Mapper bus handlers and banked loops
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static inline uint8_t __not_in_flash_func(mapper_page_from_reg)(uint8_t reg)
{
    return (uint8_t)(reg % MAPPER_PAGES);
}

static inline void __not_in_flash_func(pio_drain_writes)(void (*handler)(uint16_t addr, uint8_t data, void *ctx), void *ctx)
{
    uint16_t addr;
    uint8_t data;
    wavegame_service_io();
    while (pio_try_get_write(&addr, &data))
    {
        handler(addr, data, ctx);
    }
    wavegame_service_io();
}

// Drain the write captor FIFO without touching the WaveGame I/O path.
// Used by the mappers that can never run a WaveGame (ASCII16-X, Neo-8,
// Neo-16, Konami SCC with SCC audio) so their bus loop stays as short as
// possible.
static inline void __not_in_flash_func(pio_drain_writes_only)(void (*handler)(uint16_t addr, uint8_t data, void *ctx), void *ctx)
{
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_write(&addr, &data))
    {
        handler(addr, data, ctx);
    }
}

// Wait for the next memory read address, draining the write captor FIFO
// while idle.  Mandatory for every banked mapper: game code running from
// MSX RAM can issue long bursts of bank-switch writes without a single
// cartridge read in between, and the write captor RX FIFO is only 8
// entries deep.  Once it fills, the PIO stalls on "push block" and every
// further bank switch is silently lost, leaving the mapper registers on a
// stale segment.  Blocking on the read FIFO alone therefore drops writes.
//
// The idle loop reads FSTAT exactly once per iteration and tests both FIFO
// flags from that single sample, and does nothing else.  A PIO register
// access dominates the loop cost, so any extra work here (a second FIFO
// poll, or a WaveGame I/O service call) directly stretches /WAIT on every
// cartridge read and slows down VDP transfer loops.  WaveGame I/O is left
// to the pio_drain_writes() call that the WaveGame-capable mapper loops
// perform after taking the read address, which keeps it at its original
// rate.
static inline uint16_t __not_in_flash_func(pio_get_read_draining_writes)(
    void (*handler)(uint16_t addr, uint8_t data, void *ctx), void *ctx)
{
    PIO pio = msx_bus.pio;
    const uint32_t read_empty  = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_read);
    const uint32_t write_empty = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_write);

    while (true)
    {
        uint32_t fstat = pio->fstat;

        if (!(fstat & read_empty))
            return (uint16_t)pio_sm_get(pio, msx_bus.sm_read);

        if (!(fstat & write_empty))
            pio_drain_writes_only(handler, ctx);
    }
}

// Variant of pio_get_read_draining_writes() for a WaveGame ROM: the idle loop
// also services the WaveGame I/O traffic, so a port 0x92 read from code that
// is not executing from the cartridge is still answered in time.
static inline uint16_t __not_in_flash_func(pio_get_read_serving_wavegame)(
    void (*handler)(uint16_t addr, uint8_t data, void *ctx), void *ctx)
{
    PIO pio = msx_bus.pio;
    const uint32_t read_empty  = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_read);
    const uint32_t write_empty = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_write);

    while (true)
    {
        uint32_t fstat = pio->fstat;

        if (!(fstat & read_empty))
            return (uint16_t)pio_sm_get(pio, msx_bus.sm_read);

        if (!(fstat & write_empty))
            pio_drain_writes_only(handler, ctx);

        wavegame_service_io_run();
    }
}

static void __not_in_flash_func(mapper_fill_ff)(void)
{
    uint32_t *words = (uint32_t *)mapper_region.ptr;
    for (uint32_t index = 0; index < (mapper_region.size / sizeof(uint32_t)); ++index)
    {
        words[index] = 0xFFFFFFFFu;
    }
}

static inline void __not_in_flash_func(mapper_write_byte)(uint32_t offset, uint8_t data)
{
    mapper_region.ptr[offset] = data;
}

static inline uint8_t __not_in_flash_func(mapper_read_byte)(uint32_t offset)
{
    return mapper_region.ptr[offset];
}

static void __not_in_flash_func(megaram_fill_ff)(void)
{
    uint32_t *words = (uint32_t *)megaram_region.ptr;
    for (uint32_t index = 0; index < (megaram_region.size / sizeof(uint32_t)); ++index)
    {
        words[index] = 0xFFFFFFFFu;
    }
}

static inline uint8_t __not_in_flash_func(megaram_page_from_addr)(uint16_t addr)
{
    return (uint8_t)((addr >> 13) & 0x03u);
}

static inline void __not_in_flash_func(megaram_bank_switch_write)(uint16_t addr, uint8_t data, uint8_t bank_reg[4])
{
    bank_reg[megaram_page_from_addr(addr)] = data & 0x7Fu;
}

static inline void __not_in_flash_func(megaram_write_byte)(uint16_t addr, uint8_t data, const uint8_t bank_reg[4])
{
    uint8_t page = megaram_page_from_addr(addr);
    uint32_t offset = ((uint32_t)(bank_reg[page] & 0x7Fu) << 13) | (addr & 0x1FFFu);
    megaram_region.ptr[offset] = data;
}

static inline uint8_t __not_in_flash_func(megaram_read_byte)(uint16_t addr, const uint8_t bank_reg[4])
{
    uint8_t page = megaram_page_from_addr(addr);
    uint32_t offset = ((uint32_t)(bank_reg[page] & 0x7Fu) << 13) | (addr & 0x1FFFu);
    return megaram_region.ptr[offset];
}

// MegaRAM slot access with the optional MegaRAM SCC. In write mode (after an
// IN from 8Eh) the slot is plain RAM: no bank switching and no SCC overlay.
static inline void __not_in_flash_func(megaram_handle_write)(uint16_t addr, uint8_t data, uint8_t bank_reg[4],
                                                            bool write_enabled, bool scc_audio)
{
    if (write_enabled)
        megaram_write_byte(addr, data, bank_reg);
    else if (!scc_audio || !megaram_scc_write(addr, data))
        megaram_bank_switch_write(addr, data, bank_reg);
}

static inline uint8_t __not_in_flash_func(megaram_handle_read)(uint16_t addr, const uint8_t bank_reg[4],
                                                              bool write_enabled, bool scc_audio)
{
    uint8_t data;
    if (scc_audio && !write_enabled && megaram_scc_read(addr, &data))
        return data;
    return megaram_read_byte(addr, bank_reg);
}

// Standalone MegaRAM: every captured write targets the MegaRAM slot.
static void __no_inline_not_in_flash_func(megaram_drain_writes)(uint8_t bank_reg[4], bool write_enabled, bool scc_audio)
{
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_write(&addr, &data))
    {
        if (addr >= 0x4000u && addr <= 0xBFFFu)
            megaram_handle_write(addr, data, bank_reg, write_enabled, scc_audio);
    }
}

typedef struct {
    sunrise_ide_t *ide;
} sunrise_ctx_t;

static inline void __not_in_flash_func(handle_sunrise_write)(uint16_t addr, uint8_t data, void *ctx)
{
    sunrise_ctx_t *sctx = (sunrise_ctx_t *)ctx;
    if (addr >= 0x4000u && addr <= 0x7FFFu)
    {
        sunrise_ide_handle_write(sctx->ide, addr, data);
    }
}

static inline bool __not_in_flash_func(fmpac_sram_enabled)(const fmpac_state_t *fmpac)
{
    return fmpac->sram_key_5ffe == 0x4Du && fmpac->sram_key_5fff == 0x69u;
}

static inline void __not_in_flash_func(fmpac_handle_write)(fmpac_state_t *fmpac, uint16_t addr, uint8_t data)
{
#if EXPLORER_USB_STDIO_DEBUG
    if (addr == 0x7FF4u || addr == 0x7FF5u)
        fmpac_memory_fm_writes++;
#endif
    if (addr == 0x7FF4u)
    {
        atrace_note_opll_write(addr, false, data);
        msx_music_write_io(MSX_MUSIC_PORT_REG, data);
    }
    else if (addr == 0x7FF5u)
    {
        atrace_note_opll_write(addr, true, data);
        msx_music_write_io(MSX_MUSIC_PORT_DATA, data);
    }
    else if (addr == 0x7FF6u)
    {
        atrace_note_fmpac_ctl(addr, data);
        fmpac->control = data;
    }
    else if (addr == 0x7FF7u)
    {
        atrace_note_fmpac_ctl(addr, data);
        fmpac->page = data & 0x03u;
    }
    else if (addr == 0x5FFEu)
    {
        atrace_note_fmpac_ctl(addr, data);
        fmpac->sram_key_5ffe = data;
    }
    else if (addr == 0x5FFFu)
    {
        atrace_note_fmpac_ctl(addr, data);
        fmpac->sram_key_5fff = data;
    }
    else if (fmpac_sram_enabled(fmpac) && addr >= 0x4000u && addr <= 0x5FFFu)
    {
        fmpac->sram[addr - 0x4000u] = data;
    }
}

static inline uint8_t __not_in_flash_func(fmpac_handle_read)(const fmpac_state_t *fmpac, const uint8_t *bios_base, uint16_t addr)
{
#if EXPLORER_USB_STDIO_DEBUG
    if (addr >= 0x4018u && addr <= 0x401Fu)
        fmpac_signature_reads++;
#endif
    if (addr == 0x7FF6u)
        return fmpac->control;
    if (addr == 0x7FF7u)
        return fmpac->page;
    if (fmpac_sram_enabled(fmpac) && addr >= 0x4000u && addr <= 0x5FFFu)
        return fmpac->sram[addr - 0x4000u];

    if (addr >= 0x4000u && addr <= 0x7FFFu)
    {
        uint32_t rel = ((uint32_t)(fmpac->page & 0x03u) << 14) | (addr & 0x3FFFu);
        if (rel < FMPAC_BIOS_SIZE)
            return bios_base[rel];
    }
    return 0xFFu;
}

static inline void __not_in_flash_func(handle_menu_write)(uint16_t addr, uint8_t data, void *ctx)
{
    menu_select_ctx_t *menu_ctx = (menu_select_ctx_t *)ctx;
    
    // Original explorer menu handling logic needs to be adapted here
    // However, the original menu loop was complex handling many registers.
    // The handle_menu_write in multirom only checks MONITOR_ADDR.
    // Explorer needs to handle CTRL registers and MP3 registers too.

    // For now, I'll only put the basic MONITOR_ADDR check here 
    // AND I will have to implement a more complex handler or just use the main loop 
    // inside loadrom_msx_menu which will be refactored anyway.
    
    if (addr == MONITOR_ADDR)
    {
        if (data == ROM_SELECT_MENU) {
            menu_ctx->rom_selected = false;
            return;
        }
        menu_ctx->rom_index = data;
        menu_ctx->rom_selected = true;
    }
}

static inline void __not_in_flash_func(handle_konamiscc_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint8_t *regs = ((bank8_ctx_t *)ctx)->bank_regs;
    if      (addr >= 0x5000u && addr <= 0x57FFu) regs[0] = data;
    else if (addr >= 0x7000u && addr <= 0x77FFu) regs[1] = data;
    else if (addr >= 0x9000u && addr <= 0x97FFu) regs[2] = data;
    else if (addr >= 0xB000u && addr <= 0xB7FFu) regs[3] = data;
}

static inline void __not_in_flash_func(handle_konami_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint8_t *regs = ((bank8_ctx_t *)ctx)->bank_regs;
    // Non-SCC Konami decodes the entire 8 KB window. Castlevania WaveGame
    // selects its appended bank at 0x7000, then uses 0x6000 in the game.
    if (addr >= 0x6000u && addr < 0xC000u)
        regs[(addr - 0x4000u) >> 13] = data;
}

static inline void __not_in_flash_func(handle_ascii8_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint8_t *regs = ((bank8_ctx_t *)ctx)->bank_regs;
    if      (addr >= 0x6000u && addr <= 0x67FFu) regs[0] = data;
    else if (addr >= 0x6800u && addr <= 0x6FFFu) regs[1] = data;
    else if (addr >= 0x7000u && addr <= 0x77FFu) regs[2] = data;
    else if (addr >= 0x7800u && addr <= 0x7FFFu) regs[3] = data;
}

static inline void __not_in_flash_func(handle_ascii16_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint8_t *regs = ((bank8_ctx_t *)ctx)->bank_regs;
    if      (addr >= 0x6000u && addr <= 0x67FFu) regs[0] = data;
    else if (addr >= 0x7000u && addr <= 0x77FFu) regs[1] = data;
}

static inline void __not_in_flash_func(handle_neo8_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint16_t *regs = ((bank16_ctx_t *)ctx)->bank_regs;
    uint16_t base_addr = addr & 0xF800u;
    uint8_t bank_index = 6;

    switch (base_addr)
    {
        case 0x5000: case 0x1000: case 0x9000: case 0xD000: bank_index = 0; break;
        case 0x5800: case 0x1800: case 0x9800: case 0xD800: bank_index = 1; break;
        case 0x6000: case 0x2000: case 0xA000: case 0xE000: bank_index = 2; break;
        case 0x6800: case 0x2800: case 0xA800: case 0xE800: bank_index = 3; break;
        case 0x7000: case 0x3000: case 0xB000: case 0xF000: bank_index = 4; break;
        case 0x7800: case 0x3800: case 0xB800: case 0xF800: bank_index = 5; break;
    }

    if (bank_index < 6u)
    {
        if (addr & 0x01u)
            regs[bank_index] = (regs[bank_index] & 0x00FFu) | ((uint16_t)data << 8);
        else
            regs[bank_index] = (regs[bank_index] & 0xFF00u) | data;
        regs[bank_index] &= 0x0FFFu;
    }
}

static inline void __not_in_flash_func(handle_neo16_write)(uint16_t addr, uint8_t data, void *ctx)
{
    uint16_t *regs = ((bank16_ctx_t *)ctx)->bank_regs;
    uint16_t base_addr = addr & 0xF800u;
    uint8_t bank_index = 3;

    switch (base_addr)
    {
        case 0x5000: case 0x1000: case 0x9000: case 0xD000: bank_index = 0; break;
        case 0x6000: case 0x2000: case 0xA000: case 0xE000: bank_index = 1; break;
        case 0x7000: case 0x3000: case 0xB000: case 0xF000: bank_index = 2; break;
    }

    if (bank_index < 3u)
    {
        if (addr & 0x01u)
            regs[bank_index] = (regs[bank_index] & 0x00FFu) | ((uint16_t)data << 8);
        else
            regs[bank_index] = (regs[bank_index] & 0xFF00u) | data;
        regs[bank_index] &= 0x0FFFu;
    }
}

static void __no_inline_not_in_flash_func(banked8_loop)(
    const uint8_t *rom_base,
    uint32_t available_length,
    uint8_t *bank_regs,
    void (*write_handler)(uint16_t, uint8_t, void *))
{
    bank8_ctx_t ctx = { .bank_regs = bank_regs };

    // openMSX-style block handling for non power-of-two ROMs (RomBlocks):
    // the image is treated as nrBlocks 8 KB blocks. A selected block that is
    // out of range wraps through blockMask (nrBlocks - 1) instead of reading
    // 0xFF, which lets odd-sized ASCII8 images (e.g. 264 KB / 33 blocks) run.
    uint32_t nrBlocks  = (available_length != 0u) ? ((available_length + 0x1FFFu) >> 13) : 0u;
    uint32_t blockMask = (nrBlocks != 0u) ? (nrBlocks - 1u) : 0u;

    while (true)
    {
        uint16_t addr = wavegame_active
            ? pio_get_read_serving_wavegame(write_handler, &ctx)
            : pio_get_read_draining_writes(write_handler, &ctx);

        pio_drain_writes(write_handler, &ctx);

        bool in_window = (addr >= 0x4000u) && (addr <= 0xBFFFu);
        uint8_t data = 0xFFu;

        if (in_window)
        {
            uint32_t block = bank_regs[(addr - 0x4000u) >> 13];
            if (nrBlocks != 0u && block >= nrBlocks)
                block &= blockMask;
            uint32_t rel = (block << 13) | (addr & 0x1FFFu);
            if (available_length == 0u || rel < available_length)
                data = read_rom_byte(rom_base, rel);
        }

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

typedef struct {
    bool rom_selected;
    uint16_t rom_index;
} explorer_menu_ctx_t;
