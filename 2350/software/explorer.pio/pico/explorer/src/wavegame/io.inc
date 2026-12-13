// WaveGame sound card I/O
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

#define WAVEGAME_PORT 0x92u

static bool __no_inline_not_in_flash_func(main_psg_handle_io_write)(uint8_t port, uint8_t data);

static void wavegame_clear(void)
{
    wavegame_active = false;
    wavegame_psg_mirror_active = false;
    wavegame_dir[0] = '\0';
    wavegame_effect_next = false;
    wavegame_defer_stream = -1;
    wavegame_deferred_valid[0] = wavegame_deferred_valid[1] = false;
    wavegame_deferred_data[0] = wavegame_deferred_data[1] = 0;
    wavegame_detect_step = 0;
    mp3_wavegame_set_psg_callbacks(NULL, NULL);
}

static void wavegame_prepare_for_rom(uint16_t record_index, bool enabled)
{
    wavegame_clear();
    if (!enabled || record_index >= MAX_ROM_RECORDS || sd_path_offsets[record_index] == 0xFFFF)
        return;

    const char *rom_path = sd_path_buffer + sd_path_offsets[record_index];
    size_t len = strlen(rom_path);
    if (len == 0 || len >= sizeof(wavegame_dir))
        return;

    memcpy(wavegame_dir, rom_path, len + 1);
    char *slash = strrchr(wavegame_dir, '/');
    if (!slash)
        return;
    if (slash == wavegame_dir)
        slash[1] = '\0';
    else
        slash[0] = '\0';
    wavegame_active = true;
    printf("WAVEGAME: active dir=%s\n", wavegame_dir);
}

static bool wavegame_stream_busy(uint8_t stream)
{
    return mp3_core1_started && mp3_wavegame_stream_busy(stream);
}

static void wavegame_execute_command(uint8_t stream, uint8_t data, bool allow_defer)
{
    uint8_t kind = (uint8_t)(data & 0xC0u);
    uint8_t number = (uint8_t)(data & 0x3Fu);

    if (kind == 0x40u || kind == 0x80u)
    {
        ensure_mp3_core1_started();
        if (stream)
            mp3_wavegame_fx_play_index(wavegame_dir, number, kind == 0x80u);
        else
            mp3_wavegame_play_index(wavegame_dir, number, kind == 0x80u);
        return;
    }
    if (kind == 0x00u)
    {
        // 00tttttt: fade out over tttttt seconds, 0 meaning one second.
        // WaveGame V1 firmware only decoded the low four bits.
        ensure_mp3_core1_started();
        if (stream)
            mp3_wavegame_fx_fade_out(number);
        else
            mp3_wavegame_fade_out(number);
        return;
    }

    switch (data)
    {
        case 0xC0u:
            ensure_mp3_core1_started();
            if (stream)
                mp3_wavegame_fx_toggle_pause();
            else
                mp3_wavegame_toggle_pause();
            break;
        case 0xD0u:
            if (allow_defer)
                wavegame_defer_stream = (int8_t)stream;
            break;
        case 0xE0u:
            ensure_mp3_core1_started();
            if (stream)
                mp3_wavegame_fx_resume_previous(wavegame_dir);
            else
                mp3_wavegame_resume_previous();
            break;
        case 0xF0u:
            // pause.wav is a music-stream feature.
            if (!stream)
            {
                ensure_mp3_core1_started();
                mp3_wavegame_play_pause(wavegame_dir);
            }
            break;
        default:
            break;
    }
}

// One byte written to port 0x92 (other than the 0xD2 identification request,
// which wavegame_service_io_run() handles itself to answer the reads that
// follow it immediately). 0xD1 selects the effects stream for the next command.
static void wavegame_handle_command(uint8_t data)
{
#if EXPLORER_USB_STDIO_DEBUG
    printf("WAVEGAME: port=92 data=%02x\n", (unsigned)data);
#endif
    if (data == 0xD1u)
    {
        wavegame_effect_next = true;
        return;
    }

    uint8_t stream = 0;
    if (wavegame_effect_next)
    {
        stream = 1;
        wavegame_effect_next = false;
    }
    else if (wavegame_defer_stream >= 0)
    {
        stream = (uint8_t)wavegame_defer_stream;
    }

    if (wavegame_defer_stream >= 0)
    {
        // The byte after 0xD0 is held back until the stream's current audio ends.
        wavegame_defer_stream = -1;
        wavegame_deferred_data[stream] = data;
        wavegame_deferred_valid[stream] = true;
        if (!wavegame_stream_busy(stream))
        {
            wavegame_deferred_valid[stream] = false;
            wavegame_execute_command(stream, data, false);
        }
        return;
    }

    wavegame_execute_command(stream, data, true);
}

static void wavegame_run_deferred(void)
{
    for (uint8_t stream = 0; stream < 2u; ++stream)
    {
        if (wavegame_deferred_valid[stream] && !wavegame_stream_busy(stream))
        {
            wavegame_deferred_valid[stream] = false;
#if EXPLORER_USB_STDIO_DEBUG
            printf("WAVEGAME: deferred stream=%u data=%02x\n", (unsigned)stream, (unsigned)wavegame_deferred_data[stream]);
#endif
            wavegame_execute_command(stream, wavegame_deferred_data[stream], false);
        }
    }
}

#define WAVEGAME_V2_SIGNATURE 0xAFu
#define WAVEGAME_V2_VERSION   0x02u

// Services the WaveGame I/O traffic: port 0x92 writes (commands), port 0x92
// reads (V2 handshake and status) and any other captured I/O read, which is
// released so the MSX's own device answers it. Kept out of line so the many
// mapper loops that call wavegame_service_io() share one RAM-resident copy.
static void __no_inline_not_in_flash_func(wavegame_service_io_run)(void)
{
    uint16_t io_addr;
    uint8_t io_data;
    while (pio_try_get_io_write(&io_addr, &io_data))
    {
        uint8_t port = (uint8_t)(io_addr & 0xFFu);
        if (port == WAVEGAME_PORT)
        {
            if (io_data == 0xD2u)
            {
                wavegame_effect_next = false;
                wavegame_detect_step = 1;
            }
            else
            {
                wavegame_handle_command(io_data);
            }
        }
        else if (wavegame_psg_mirror_active)
        {
            (void)main_psg_handle_io_write(port, io_data);
        }
    }

    while (pio_try_get_io_read(&io_addr))
    {
        bool drive = false;
        uint8_t data = 0xFFu;
        // Until a game has identified itself with 0xD2, port 0x92 stays silent
        // exactly like a WaveGame V1 cartridge.
        if ((uint8_t)io_addr == WAVEGAME_PORT && wavegame_detect_step != 0u)
        {
            drive = true;
            if (wavegame_detect_step == 1u)
            {
                data = WAVEGAME_V2_SIGNATURE;
                wavegame_detect_step = 2u;
            }
            else if (wavegame_detect_step == 2u)
            {
                data = WAVEGAME_V2_VERSION;
                wavegame_detect_step = 3u;
            }
            else
            {
                data = mp3_wavegame_status;
            }
        }
        io_read_respond(drive, data);
    }

    if (wavegame_deferred_valid[0] || wavegame_deferred_valid[1])
        wavegame_run_deferred();
}

static inline void __not_in_flash_func(wavegame_service_io)(void)
{
    if (wavegame_active)
        wavegame_service_io_run();
}

// Next memory read address for the mapper loops that do not use
// pio_get_read_draining_writes(). A WaveGame ROM polls instead of blocking so a
// port 0x92 read (which the CPU issues while no cartridge read is pending) is
// answered within the I/O cycle.
static inline uint16_t __not_in_flash_func(wavegame_get_read_addr)(void)
{
    if (!wavegame_active)
        return (uint16_t)pio_sm_get_blocking(msx_bus.pio, msx_bus.sm_read);

    while (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        wavegame_service_io_run();
    return (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
}
