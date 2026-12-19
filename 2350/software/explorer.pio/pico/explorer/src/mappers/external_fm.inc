// External FM profiles: game access and loaders (OPL4, Makoto, MSX-AUDIO, MSX-STEREO)
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void core1_makoto_audio(void)
{
    while (true)
    {
        makoto_audio_service_buffer();
        tight_loop_contents();
    }
}

// Apply the I/O captured so far and answer the reads waiting on /WAIT. Core 0
// owns the FIFOs here; the chip itself is fed through the Makoto queue.
static void __attribute__((noinline)) makoto_core0_service_io(void)
{
    uint16_t io_addr;
    uint16_t wr_addr;
    uint8_t io_data;

    while (pio_try_get_io_write(&wr_addr, &io_data))
        makoto_handle_io_write((uint8_t)wr_addr, io_data);

    while (pio_try_get_io_read(&io_addr))
    {
        // The Z80 is sequential, so every write issued before this read has
        // already been captured: apply it first so OUT-then-IN stays coherent.
        while (pio_try_get_io_write(&wr_addr, &io_data))
            makoto_handle_io_write((uint8_t)wr_addr, io_data);

        uint8_t data = 0xFFu;
        bool respond = makoto_handle_io_read((uint8_t)io_addr, &data);
        io_read_respond(respond, data);
    }
}

// The service hook is volatile and never null: with a plain pointer and a
// "chip is on" flag, GCC -O3 unswitches the loop and devirtualises the call into
// several copies of it, doubling a function that lives in scarce SRAM.
static void __attribute__((noinline)) fm_service_idle(void)
{
}

// One out-of-line copy of the mapper write dispatch for the loop below, which
// drains writes at two points: inlining it twice costs about 1 KB of SRAM.
// With the MSX-AUDIO profile the cartridge is an expanded slot: the game sits in
// subslot 0 and the BIOS in subslot 1, like the SFG's.
static void __no_inline_not_in_flash_func(fm_game_write)(external_scc_game_t *game, uint16_t addr, uint8_t data)
{
    if (msxaudio_bios_slot || ctrl_audio_selection == AUDIO_PROFILE_AUTO)
    {
        if (addr == 0xFFFFu)
        {
            msxaudio_subslot_reg = data;
            return;
        }
        uint8_t sub = (msxaudio_subslot_reg >> ((addr >> 14) * 2)) & 0x03u;
        if (sub == 1u)
        {
            bios_slot_write(addr, data);
            return;
        }
        if (sub != 0u)
            return;
    }
    if (ctrl_audio_selection == AUDIO_PROFILE_AUTO && mapper_supports_scc_audio(game->mapper))
        auto_scc_write(addr, data);
    external_scc_game_write(game, addr, data);
}

static bool __no_inline_not_in_flash_func(fm_game_read)(external_scc_game_t *game, uint16_t addr, uint8_t *data)
{
    if (msxaudio_bios_slot || ctrl_audio_selection == AUDIO_PROFILE_AUTO)
    {
        if (addr == 0xFFFFu)
        {
            *data = (uint8_t)~msxaudio_subslot_reg;
            return true;
        }
        uint8_t sub = (msxaudio_subslot_reg >> ((addr >> 14) * 2)) & 0x03u;
        if (sub == 1u)
            return bios_slot_read(NULL, addr, data);
        if (sub != 0u)
            return false;
    }
    if (ctrl_audio_selection == AUDIO_PROFILE_AUTO && mapper_supports_scc_audio(game->mapper) &&
        (megaram_scc_read(addr, data) ||
         ((addr & 0xfffeu) == 0xbffeu && external_scc_read(addr, data))))
        return true;
    return external_scc_game_read(game, addr, data);
}

// Game ROMs: the selected ROM is served through the normal mapper code while
// the FM profile (OPL4, MSX-AUDIO, MSX-STEREO or Makoto) answers its I/O ports.
// One loop serves all of them: it runs from SRAM, which is too scarce for a copy each.
// Core 0 owns the I/O FIFOs here; the chip itself lives on Core 1.
void __no_inline_not_in_flash_func(loadrom_external_fm)(uint32_t offset, bool cache_enable, uint8_t mapper, audio_mode_t mode)
{
    // The MSX-AUDIO BIOS needs an expanded slot, which the MSX only recognises
    // after the bootstrap restart (same sequence as the SFG).
    msxaudio_bios_slot = (mode == AUDIO_MODE_MSX_AUDIO);
    msxaudio_subslot_reg = 0u;
    if (msxaudio_bios_slot || ctrl_audio_selection == AUDIO_PROFILE_AUTO)
        fmpac_wait_for_expanded_bootstrap();

    external_scc_game_t game;
    if (mapper == 22u || mapper == 12u)
    {
        // ASC16X/ASC16X-FR next to a chip: the chip owns the OPLL table arena and the
        // top of the PSRAM, so the device is sized and cached around them. The
        // chip prepares its own memory afterwards, finding the same reservation.
        fr_arena_busy = true;
        // The chip's state stays in the first 32 KB; the cache takes what is
        // left, less the MSX-AUDIO BIOS work RAM at the end of the arena (the
        // MSX-STEREO has no BIOS and so no work RAM).
        fr_arena_cache_slots = (uint8_t)(((OPL4_ARENA_SIZE - FM_ARENA_CHIP_LIMIT -
                                           (mode == AUDIO_MODE_MSX_AUDIO ? MSXAUDIO_BIOS_RAM_SIZE : 0u)) /
                                          ASCII16X_SLOT_SIZE));
        psram_mgr.reserved_top = (mode == AUDIO_MODE_OPL4_22K) ? OPL4_SAMPLE_RAM_SIZE
                                                               : MAKOTO_ADPCM_RAM_SIZE;
        if (mode == AUDIO_MODE_AUTO)
        {
            // Multiple chips occupy the arena. Use the PSRAM cache.
            fr_arena_cache_slots = 0;
            psram_mgr.reserved_top = AUTO_SAMPLE_RAM_SIZE;
        }
    }
    external_scc_game_prepare(&game, offset, cache_enable, mapper);

    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    void (*service_io)(void) = opl4_service_io;
    void (*core1_task)(void) = core1_opl4_audio;
    bool fm_on;
    if (mode == AUDIO_MODE_AUTO)
    {
        service_io = auto_service_io;
        core1_task = core1_auto_audio;
        auto_audio_init();
        fm_on = true;
    }
    else if (mode == AUDIO_MODE_MSX_AUDIO)
    {
        service_io = msxaudio_service_io;
        core1_task = core1_msxaudio_audio;
        fm_on = msxaudio_start(false);
    }
    else if (mode == AUDIO_MODE_MSX_STEREO)
    {
        // Both chips behind plain I/O ports: no BIOS slot, so none of the
        // expanded-slot handling above applies.
        service_io = msxstereo_service_io;
        core1_task = core1_msxstereo_audio;
        fm_on = msxstereo_start(false);
    }
    else if (mode == AUDIO_MODE_MAKOTO_OPNA)
    {
        service_io = makoto_core0_service_io;
        core1_task = core1_makoto_audio;
        makoto_init(false);
        fm_on = makoto_ready;
        if (fm_on)
        {
            ym2151_audio_init();
            fm_on = ym2151_audio_pool != NULL;
        }
    }
    else
    {
        fm_on = opl4_start(false);
    }
    if (fm_on)
        multicore_launch_core1(core1_task);
    else
        service_io = fm_service_idle;
    void (*volatile service_hook)(void) = service_io;
    msx_pio_bus_init();

    while (true)
    {
        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
            fm_game_write(&game, waddr, wdata);

        if (!pio_sm_is_rx_fifo_empty(msx_io_bus.pio_write, msx_io_bus.sm_io_write) ||
            !pio_sm_is_rx_fifo_empty(msx_io_bus.pio_read, msx_io_bus.sm_io_read))
        {
            service_hook();
            fr_idle_spins = 0; // chip I/O counts as bus activity for the FlashROM write-back
        }

        if (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);

            // A bank switch can land between the drain above and this read.
            while (pio_try_get_write(&waddr, &wdata))
                fm_game_write(&game, waddr, wdata);

            uint8_t data = 0xFFu;
            bool in_window = fm_game_read(&game, addr, &data);
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
            if (fr_state.idle_work)
                fr_service(true);
        }
        else if (fr_state.idle_work)
            fr_service(false);

        tight_loop_contents();
    }
}
