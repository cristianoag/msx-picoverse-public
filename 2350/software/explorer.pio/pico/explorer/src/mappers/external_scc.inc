// External SCC / MegaRAM SCC loader
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

typedef struct {
    uint8_t mapper;
    const uint8_t *rom_base;
    uint32_t available_length;
    uint8_t bank8_regs[4];
    uint8_t ascii16_regs[2];
    uint16_t neo8_regs[6];
    uint16_t neo16_regs[3];
    uint16_t ascii16x_regs[2];
    uint8_t *manbow2_writable_sram;
    manbow2_ctx_t manbow2;
} external_scc_game_t;

static inline void __not_in_flash_func(external_scc_game_init)(external_scc_game_t *game, uint8_t mapper)
{
    memset(game, 0, sizeof(*game));
    game->mapper = mapper;
    // ASCII8 (RomAscii8kB) resets all switchable 8 KB windows to block 0;
    // the bank-switched mappers (Konami/SCC) keep the linear 0,1,2,3 layout.
    if (mapper == 5u)
    {
        game->bank8_regs[0] = 0;
        game->bank8_regs[1] = 0;
        game->bank8_regs[2] = 0;
        game->bank8_regs[3] = 0;
    }
    else
    {
        game->bank8_regs[0] = 0;
        game->bank8_regs[1] = 1;
        game->bank8_regs[2] = 2;
        game->bank8_regs[3] = 3;
    }
    game->ascii16_regs[0] = 0;
    game->ascii16_regs[1] = 1;
    game->neo8_regs[0] = 0;
    game->neo8_regs[1] = 1;
    game->neo8_regs[2] = 2;
    game->neo8_regs[3] = 3;
    game->neo8_regs[4] = 4;
    game->neo8_regs[5] = 5;
    game->neo16_regs[0] = 0;
    game->neo16_regs[1] = 1;
    game->neo16_regs[2] = 2;
}

static inline void __not_in_flash_func(external_scc_game_write)(external_scc_game_t *game, uint16_t addr, uint8_t data)
{
    bank8_ctx_t bank8_ctx = { .bank_regs = game->bank8_regs };
    bank8_ctx_t ascii16_ctx = { .bank_regs = game->ascii16_regs };
    bank16_ctx_t neo8_ctx = { .bank_regs = game->neo8_regs };
    bank16_ctx_t neo16_ctx = { .bank_regs = game->neo16_regs };

    switch (game->mapper)
    {
        case 3:  handle_konamiscc_write(addr, data, &bank8_ctx); break;
        case 5:  handle_ascii8_write(addr, data, &bank8_ctx); break;
        case 6:  handle_ascii16_write(addr, data, &ascii16_ctx); break;
        case 7:  handle_konami_write(addr, data, &bank8_ctx); break;
        case 8:  handle_neo8_write(addr, data, &neo8_ctx); break;
        case 9:  handle_neo16_write(addr, data, &neo16_ctx); break;
        case 12: handle_ascii16x_write_simple(addr, data, game->ascii16x_regs); break;
        case 14: handle_manbow2_write(addr, data, &game->manbow2); break;
        case 22: fr_game_write(addr, data); break;
    }
}

static inline bool __not_in_flash_func(external_scc_game_read)(external_scc_game_t *game, uint16_t addr, uint8_t *data)
{
    uint32_t rel = 0;
    bool mapped = false;

    switch (game->mapper)
    {
        case 22:
            return fr_game_read(addr, data);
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
                uint32_t block = game->bank8_regs[(addr - 0x4000u) >> 13];
                if (game->available_length != 0u)
                {
                    uint32_t nrBlocks = (game->available_length + 0x1FFFu) >> 13;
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
                uint32_t block = game->ascii16_regs[(addr >> 15) & 1u];
                if (game->available_length != 0u)
                {
                    uint32_t nrBlocks = (game->available_length + 0x3FFFu) >> 14;
                    if (block >= nrBlocks)
                        block &= (nrBlocks - 1u);
                }
                rel = (block << 14) | (addr & 0x3FFFu);
            }
            break;
        case 8:
            mapped = (addr <= 0xBFFFu);
            if (mapped && (addr >> 13) < 6u)
                rel = ((uint32_t)(game->neo8_regs[addr >> 13] & 0x0FFFu) << 13) | (addr & 0x1FFFu);
            break;
        case 9:
            mapped = (addr <= 0xBFFFu);
            if (mapped && (addr >> 14) < 3u)
                rel = ((uint32_t)(game->neo16_regs[addr >> 14] & 0x0FFFu) << 14) | (addr & 0x3FFFu);
            break;
        case 12:
            mapped = true;
            rel = ((uint32_t)game->ascii16x_regs[((addr >> 14) & 1u) ? 0u : 1u] << 14) | (addr & 0x3FFFu);
            break;
        case 13:
            mapped = true;
            rel = addr;
            break;
        case 14:
            mapped = (addr >= 0x4000u && addr <= 0xBFFFu);
            if (mapped)
            {
                uint8_t page = (uint8_t)((addr - 0x4000u) >> 13);
                rel = (uint32_t)game->manbow2.bank_regs[page] * 0x2000u + (addr & 0x1FFFu);
                if (game->manbow2.state == MBW2_AUTOSELECT)
                {
                    uint32_t id_addr = rel & 0x03u;
                    if      (id_addr == 0x00u) *data = 0x01u;
                    else if (id_addr == 0x01u) *data = 0xA4u;
                    else if (id_addr == 0x02u) *data = (rel >= game->manbow2.writable_offset && rel < game->manbow2.writable_offset + game->manbow2.writable_size) ? 0x00u : 0x01u;
                    else                       *data = 0x00u;
                    return true;
                }
                if (rel >= game->manbow2.writable_offset && rel < game->manbow2.writable_offset + game->manbow2.writable_size)
                {
                    *data = game->manbow2_writable_sram[rel - game->manbow2.writable_offset];
                    return true;
                }
            }
            break;
    }

    if (!mapped)
        return false;

    *data = 0xFFu;
    if (game->available_length == 0u || rel < game->available_length)
        *data = read_rom_byte(game->rom_base, rel);
    return true;
}

static inline bool __not_in_flash_func(external_scc_read)(uint16_t addr, uint8_t *data)
{
    uint32_t base = scc_instance.base_adr;
    if (addr == base ||
        (scc_instance.active && addr >= base + 0x800u && addr <= base + 0x8FFu) ||
        (scc_instance.type == SCC_ENHANCED && (addr & 0xFFFEu) == 0xBFFEu))
    {
        *data = (uint8_t)SCC_read(&scc_instance, addr);
        return true;
    }
    return false;
}

static inline bool __not_in_flash_func(megaram_scc_audio_selected)(void)
{
    return ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC ||
           ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC_PLUS;
}

static inline uint32_t __not_in_flash_func(megaram_scc_type_selected)(void)
{
    return ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC_PLUS ? SCC_ENHANCED : SCC_STANDARD;
}

// MegaRAM SCC lives in the MegaRAM slot, as on a Konami SCC cartridge: it
// overlays base+800h..base+8FFh only while the page holding `base` has the SCC
// bank selected. MegaRAM decodes a bank write anywhere in its 8KB page, so
// every bank write to that page re-evaluates the enable; otherwise switching
// page 2 away through 8000h (not 9000h) left RAM hidden behind the SCC.
static inline bool __not_in_flash_func(megaram_scc_write)(uint16_t addr, uint8_t data)
{
    if (scc_instance.type == SCC_ENHANCED && (addr & 0xFFFEu) == 0xBFFEu)
    {
        SCC_write(&scc_instance, addr, data);
        return false;
    }

    uint32_t base = scc_instance.base_adr;
    if (scc_instance.active && addr >= base + 0x800u && addr <= base + 0x8FFu)
    {
        SCC_write(&scc_instance, addr, data);
        return true;
    }
    if ((addr & 0xE000u) == (base & 0xE000u))
        SCC_write(&scc_instance, base, data);
    return false;
}

static inline bool __not_in_flash_func(megaram_scc_read)(uint16_t addr, uint8_t *data)
{
    uint32_t base = scc_instance.base_adr;
    if (scc_instance.active && addr >= base + 0x800u && addr <= base + 0x8FFu)
    {
        *data = (uint8_t)SCC_read(&scc_instance, addr);
        return true;
    }
    return false;
}

// One-shot setup, kept out of line (flash): inlined, it sits in the SRAM-resident
// game loaders, which have no room to spare.
static void __attribute__((noinline)) external_scc_game_prepare(external_scc_game_t *game, uint32_t offset, bool cache_enable, uint8_t mapper)
{
    external_scc_game_init(game, mapper);

    if (mapper == 22u || mapper == 12u)
    {
        // The FlashROM device serves both ASCII16-X variants: writable for 22,
        // presented but with saves ignored for 12.
        if (ascii16x_flash_setup(offset, fr_rom_name, mapper == 22u))
        {
            game->mapper = 22u;
            return;
        }
        // No writable array (ASC16X-FR) or not even the bank cache: plain
        // read-only ASCII16-X instead of a dead cartridge.
        game->mapper = 12u;
    }

    if (mapper == 14u)
    {
        static const uint32_t WRITABLE_SECTOR_SIZE   = 0x10000u;
        static const uint32_t WRITABLE_SECTOR_OFFSET = 0x70000u;
        loadrom_manbow2_setup(offset, &game->rom_base, &game->available_length, &game->manbow2_writable_sram,
                              WRITABLE_SECTOR_OFFSET, WRITABLE_SECTOR_SIZE);
        game->manbow2.bank_regs[0] = 0;
        game->manbow2.bank_regs[1] = 1;
        game->manbow2.bank_regs[2] = 2;
        game->manbow2.bank_regs[3] = 3;
        game->manbow2.state = MBW2_READ;
        game->manbow2.writable_sram = game->manbow2_writable_sram;
        game->manbow2.writable_offset = WRITABLE_SECTOR_OFFSET;
        game->manbow2.writable_size = WRITABLE_SECTOR_SIZE;
    }
    else
    {
        prepare_rom_source(offset, cache_enable, 0u, &game->rom_base, &game->available_length);
    }
}

void __no_inline_not_in_flash_func(loadrom_external_scc)(uint32_t offset, bool cache_enable, uint8_t mapper, uint32_t scc_type)
{
    fmpac_wait_for_expanded_bootstrap();
    external_scc_game_t game;
    external_scc_game_prepare(&game, offset, cache_enable, mapper);

    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    scc_audio_init_for_type(scc_type);

    i2s_audio_init_scc();
    multicore_launch_core1(core1_scc_audio);

    uint8_t subslot_reg = 0x00u;

    msx_pio_bus_init();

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
                external_scc_game_write(&game, waddr, wdata);
            else if (active_subslot == 1)
                SCC_write(&scc_instance, waddr, wdata);
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
            uint8_t data = 0xFFu;
            bool in_window = false;

            if (addr == 0xFFFFu)
            {
                in_window = true;
                data = (uint8_t)~subslot_reg;
            }
            else
            {
                uint8_t page = (addr >> 14) & 0x03u;
                uint8_t active_subslot = (subslot_reg >> (page * 2)) & 0x03u;
                if (active_subslot == 0)
                    in_window = external_scc_game_read(&game, addr, &data);
                else if (active_subslot == 1)
                    in_window = external_scc_read(addr, &data);
            }

            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            if (fr_state.idle_work)
                fr_service(true);
        }
        else if (fr_state.idle_work)
            fr_service(false);

        tight_loop_contents();
    }
}
