// MSX-MUSIC (YM2413) audio
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void __not_in_flash_func(msx_music_init)(void)
{
    debug_trace("DBG music_init enter ready=%u opll=%p lock=%p", msx_music_ready ? 1u : 0u,
                (void *)msx_music_instance, (void *)msx_music_lock);
    if (msx_music_ready)
        return;

    if (!msx_music_instance) {
        debug_trace("DBG music_init alloc");
        msx_music_instance = OPLL_new(MSX_MUSIC_CLOCK, MSX_MUSIC_SAMPLE_RATE);
    }
    debug_trace("DBG music_init allocated=%p", (void *)msx_music_instance);
    if (!msx_music_instance)
        panic("MSX-MUSIC: cannot allocate OPLL state");

    if (!msx_music_lock) {
        debug_trace("DBG music_init lock claim");
        msx_music_lock = spin_lock_instance(spin_lock_claim_unused(true));
    }
    debug_trace("DBG music_init lock=%p", (void *)msx_music_lock);

    debug_trace("DBG music_init reset");
    OPLL_reset(msx_music_instance);
    OPLL_setChipType(msx_music_instance, OPLL_2413_TONE);
    OPLL_resetPatch(msx_music_instance, OPLL_2413_TONE);
    msx_music_reset_filters();
    debug_trace("DBG music_init pio");
    msx_pio_io_bus_init();
    msx_music_ready = true;
    debug_trace("DBG music_init done");
}

/* Output conditioning to narrow the quality gap with openMSX, whose final mix
 * passes through a DC blocker plus output filtering. We do the same on the raw
 * OPLL sample (before gain/limiting): a ~35 Hz DC blocker removes any constant
 * offset that would otherwise add a steady hiss/thump through the DAC, and a
 * gentle 1-pole low-pass (~16 kHz) softens the YM2413 exponential-DAC
 * quantization noise without dulling the music. */
static float msx_music_dc_x1 = 0.0f;   /* DC blocker previous input  */
static float msx_music_dc_y1 = 0.0f;   /* DC blocker previous output */
static float msx_music_lp_y1 = 0.0f;   /* low-pass previous output   */
static float msx_music_psg_dc_x1 = 0.0f; /* mirrored-PSG DC blocker previous input  */
static float msx_music_psg_dc_y1 = 0.0f; /* mirrored-PSG DC blocker previous output */
#define MSX_MUSIC_DC_R   0.995f         /* DC blocker pole (~35 Hz cutoff) */
#define MSX_MUSIC_LP_A   0.70f          /* 1-pole LPF coeff (~16 kHz cutoff) */

static inline void msx_music_reset_filters(void)
{
    msx_music_dc_x1 = 0.0f;
    msx_music_dc_y1 = 0.0f;
    msx_music_lp_y1 = 0.0f;
    msx_music_psg_dc_x1 = 0.0f;
    msx_music_psg_dc_y1 = 0.0f;
}

static inline int32_t __not_in_flash_func(msx_music_filter_sample)(int16_t in)
{
    float x = (float)in;
    /* DC blocker: y = x - x1 + R*y1 */
    float dc = x - msx_music_dc_x1 + MSX_MUSIC_DC_R * msx_music_dc_y1;
    msx_music_dc_x1 = x;
    msx_music_dc_y1 = dc;
    /* 1-pole low-pass: y += A*(x - y) */
    msx_music_lp_y1 += MSX_MUSIC_LP_A * (dc - msx_music_lp_y1);
    return (int32_t)msx_music_lp_y1;
}

static inline int16_t __not_in_flash_func(msx_music_soft_limit)(int32_t g)
{
    int32_t mag = (g < 0) ? -g : g;
    if (mag <= MSX_MUSIC_LIMIT_KNEE)
        return (int16_t)g;

    const int32_t range = MSX_MUSIC_LIMIT_CEIL - MSX_MUSIC_LIMIT_KNEE;
    int32_t excess = mag - MSX_MUSIC_LIMIT_KNEE;
    int32_t compressed = (int32_t)(((int64_t)range * excess) / (range + excess));
    int32_t out = MSX_MUSIC_LIMIT_KNEE + compressed;
    if (out > MSX_MUSIC_LIMIT_CEIL)
        out = MSX_MUSIC_LIMIT_CEIL;
    return (int16_t)((g < 0) ? -out : out);
}

static inline int32_t __not_in_flash_func(msx_music_calc_sample)(void)
{
    if (!msx_music_ready)
        return 0;

    int16_t sample;
    if (msx_music_shared_audio && !msx_music_core1_services_io)
    {
        // SYSTEM producers only queue writes; Core 1 exclusively owns OPLL.
        // Avoid disabling interrupts and taking a spinlock at every native tick.
        ATRACE_TIME_FM(sample = OPLL_calc(msx_music_instance));
    }
    else
    {
        uint32_t save = spin_lock_blocking(msx_music_lock);
        ATRACE_TIME_FM(sample = OPLL_calc(msx_music_instance));
        spin_unlock(msx_music_lock, save);
    }
    int32_t filtered = msx_music_filter_sample(sample);
    return (filtered * MSX_MUSIC_GAIN_NUM) >> MSX_MUSIC_GAIN_SHIFT;
}

static inline void __not_in_flash_func(msx_music_write_ring_push)(uint8_t port, uint8_t data)
{
    uint32_t head = msx_music_write_ring_head;
    uint32_t next = (head + 1u) & MSX_MUSIC_WRITE_RING_MASK;
    if (next == msx_music_write_ring_tail)
    {
        atrace_note_opll_drop();
        return; // ring full: drop write (audio only; mapper state unaffected)
    }
    msx_music_write_ring[head] = (uint16_t)(((uint16_t)port << 8) | data);
    __dmb();
    msx_music_write_ring_head = next;
}

static inline void __not_in_flash_func(msx_music_drain_write_ring)(void)
{
    if (!msx_music_ready)
        return;
    uint32_t tail = msx_music_write_ring_tail;
    const uint32_t head = msx_music_write_ring_head;
    __dmb();
    if (tail == head)
        return;

    uint32_t remaining = msx_music_shared_audio ? MSX_MUSIC_SHARED_IO_BUDGET : UINT32_MAX;
    uint32_t save = spin_lock_blocking(msx_music_lock);
    while (tail != head && remaining-- != 0u)
    {
        uint16_t entry = msx_music_write_ring[tail];
        uint8_t port = (uint8_t)(entry >> 8);
        uint8_t data = (uint8_t)(entry & 0xFFu);
        OPLL_writeIO(msx_music_instance, port, data);
        tail = (tail + 1u) & MSX_MUSIC_WRITE_RING_MASK;
        __dmb();
        msx_music_write_ring_tail = tail;
    }
    spin_unlock(msx_music_lock, save);
}

static inline void __not_in_flash_func(msx_music_drain_psg_write_ring)(void)
{
    if (!main_psg_ready)
        return;
    uint32_t tail = main_psg_write_ring_tail;
    const uint32_t head = main_psg_write_ring_head;
    __dmb();
    if (tail == head)
        return;

    uint32_t remaining = msx_music_shared_audio ? MSX_MUSIC_SHARED_IO_BUDGET : UINT32_MAX;
    uint32_t save = spin_lock_blocking(main_psg_lock);
    main_psg_apply_ring_locked(remaining);
    spin_unlock(main_psg_lock, save);
}

static inline void __not_in_flash_func(msx_music_write_io)(uint8_t port, uint8_t data)
{
    if (!msx_music_ready)
        return;

    // The YM2413 has a single address latch: a register write is an address
    // write followed by a data write, and the two must be applied by the same
    // core. Core 1 owns the emulator, so anything originating on Core 0 - the
    // memory-mapped FM-PAC aperture (0x7FF4/0x7FF5) dispatched from the bus
    // loop - is queued for Core 1 rather than applied here.
    //
    // Applying it directly, which is what the FM-PAC loaders used to do
    // whenever Core 1 owned the I/O FIFO, let the two cores interleave halves
    // of different register writes: Core 1 latches 0x30, Core 0 overwrites the
    // latch with 0x21, and Core 1's data byte then lands in 0x21. The intended
    // write is lost and a stray value is poked into a key/block register, which
    // is heard as missing or wrong instruments and notes that never stop.
    if (get_core_num() != 1u)
    {
        msx_music_write_ring_push(port, data);
        return;
    }

    uint32_t save = spin_lock_blocking(msx_music_lock);
    OPLL_writeIO(msx_music_instance, port, data);
    spin_unlock(msx_music_lock, save);
}

static inline void __not_in_flash_func(msx_music_service_io)(void)
{
    if (!msx_music_ready)
        return;

    // Core 0 queues its memory-mapped FM-PAC register writes in both ownership
    // modes, so the hand-off rings are drained here regardless of which core
    // owns the I/O FIFO.
    msx_music_drain_psg_write_ring();
    msx_music_drain_write_ring();

    if (!msx_music_core1_services_io)
        return;

    uint16_t io_addr;
    uint8_t io_data;
    uint32_t remaining = msx_music_shared_audio ? MSX_MUSIC_SHARED_IO_BUDGET : UINT32_MAX;
    while (remaining-- != 0u && pio_try_get_io_write(&io_addr, &io_data))
    {
        uint8_t port = io_addr & 0xFFu;
        if (main_psg_handle_io_write(port, io_data))
            continue;
        if (port == MSX_MUSIC_PORT_REG || port == MSX_MUSIC_PORT_DATA)
        {
#if EXPLORER_USB_STDIO_DEBUG
            fmpac_io_fm_writes++;
#endif
            atrace_note_opll_write(port, port == MSX_MUSIC_PORT_DATA, io_data);
            msx_music_write_io(port, io_data);
        }
    }

    remaining = msx_music_shared_audio ? MSX_MUSIC_SHARED_IO_BUDGET : UINT32_MAX;
    while (remaining-- != 0u && pio_try_get_io_read(&io_addr))
    {
        pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read,
                            pio_build_token(false, 0xFFu));
    }
}

static inline int32_t __not_in_flash_func(msx_music_calc_psg_sample)(bool *audible_out)
{
    /* Mix the mirrored PSG unconditionally. It was previously forced to 0
     * whenever no channel looked audible; that gate is provably redundant,
     * because a silent PSG channel already renders as 0, so removing it is a
     * simplification rather than an audible change. */
    int16_t psg_sample = main_psg_calc_sample_reporting(MSX_MUSIC_PSG_VOLUME_SHIFT, audible_out);

    /* emu2149 output is unipolar (three 0..4080 channel levels summed), so the
     * mirrored PSG carries a DC pedestal roughly half its own amplitude. Summing
     * that straight into the FM mix would offset the whole signal and step every
     * time a channel starts or stops, so strip it with the same ~35 Hz blocker
     * used on the FM side. */
    float x = (float)psg_sample;
    float dc = x - msx_music_psg_dc_x1 + MSX_MUSIC_DC_R * msx_music_psg_dc_y1;
    msx_music_psg_dc_x1 = x;
    msx_music_psg_dc_y1 = dc;
    return (int32_t)dc;
}

static inline void __not_in_flash_func(msx_music_write_stereo_sample)(int16_t *samples, int index)
{
    int32_t music = msx_music_calc_sample();
    msx_music_service_io();
    bool psg_audible = false;
    int32_t psg = msx_music_calc_psg_sample(&psg_audible);

    /* Sum both sources into both channels, the way a real FM-PAC and the
     * machine's own PSG both reach the MSX audio bus. The previous code routed
     * FM to the left channel and the PSG to the right *only while the PSG had
     * audible channels*, and sent FM to both channels otherwise, so every time a
     * sound effect started or stopped the FM level moved by 6 dB in a mono sum
     * and the right channel cut between two unrelated signals. */
    int16_t mixed = apply_audio_volume(msx_music_soft_limit(music + psg));
    samples[index * 2] = mixed;
    samples[index * 2 + 1] = mixed;

    int32_t sum = music + psg;
    int32_t mag = sum < 0 ? -sum : sum;
    atrace_note_fm_sample(music, psg, mixed, mag > MSX_MUSIC_LIMIT_KNEE, psg_audible);
}

#if EXPLORER_AUDIO_TRACE || EXPLORER_USB_STDIO_DEBUG
// The full tracer calls this periodically; CDC-only builds request it with
// 'f' so register inspection does not continuously interrupt audio service.
static void audio_trace_dump_opll_state(void)
{
    // Read sticky flags before printing: the snapshot output can itself stall
    // servicing, so flags from subsequent snapshots may include this overhead.
    uint32_t mem_debug = msx_bus.pio ? msx_bus.pio->fdebug : 0;
    uint32_t io_debug = msx_io_bus.pio_write ? msx_io_bus.pio_write->fdebug : 0;
#if EXPLORER_USB_STDIO_DEBUG
    const uint8_t *bios = flash_rom + FMPAC_BIOS_FLASH_OFFSET;
    printf("[fm.bios] header=%02X%02X signature=%.8s bank=%u control=%02X keys=%02X/%02X reads=%lu io_wr=%lu mem_wr=%lu\n",
           bios[0], bios[1], (const char *)(bios + 0x18),
           (unsigned)system_fmpac.page, (unsigned)system_fmpac.control,
           (unsigned)system_fmpac.sram_key_5ffe, (unsigned)system_fmpac.sram_key_5fff,
           (unsigned long)fmpac_signature_reads, (unsigned long)fmpac_io_fm_writes,
           (unsigned long)fmpac_memory_fm_writes);
#endif
    printf("[fm.bus] mem_fdebug=%08lX io_fdebug=%08lX io_core1=%u shared=%u\n",
           (unsigned long)mem_debug, (unsigned long)io_debug,
           (unsigned)msx_music_core1_services_io, (unsigned)msx_music_shared_audio);
    printf("[fm.rate] output=%lu opll_clk=%lu opll_rate=%lu resampler=%u mask=%08lX\n",
           (unsigned long)(msx_music_audio_pool ? msx_music_audio_pool->format->sample_freq : 0),
           (unsigned long)(msx_music_instance ? msx_music_instance->clk : 0),
           (unsigned long)(msx_music_instance ? msx_music_instance->rate : 0),
           (unsigned)(msx_music_instance && msx_music_instance->conv),
           (unsigned long)(msx_music_instance ? msx_music_instance->mask : 0));
    printf("[fm.cfg] ready=%u audio=%u gain=%u/%u knee=%d vol=%u%% | FMring depth=%lu/%lu | "
           "PSGmirror=%s ready=%u PSGring depth=%lu/%lu\r\n",
           (unsigned)msx_music_ready, (unsigned)msx_music_audio_started,
           MSX_MUSIC_GAIN_NUM, 1u << MSX_MUSIC_GAIN_SHIFT,
           MSX_MUSIC_LIMIT_KNEE, (unsigned)ctrl_audio_volume,
           (unsigned long)((msx_music_write_ring_head - msx_music_write_ring_tail) &
                           MSX_MUSIC_WRITE_RING_MASK),
           (unsigned long)MSX_MUSIC_WRITE_RING_SIZE,
           ctrl_psg_emulation ? "ON" : "off", (unsigned)main_psg_ready,
           (unsigned long)((main_psg_write_ring_head - main_psg_write_ring_tail) &
                           MAIN_PSG_WRITE_RING_MASK),
           (unsigned long)MAIN_PSG_WRITE_RING_SIZE);

    if (msx_music_instance)
    {
        uint8_t reg[0x40];
        uint32_t save = spin_lock_blocking(msx_music_lock);
        memcpy(reg, msx_music_instance->reg, sizeof(reg));
        uint8_t rhythm = msx_music_instance->rhythm_mode;
        spin_unlock(msx_music_lock, save);

        printf("[fm.reg00-0f]");
        for (uint8_t i = 0; i < 16; i++)
            printf(" %02X", reg[i]);
        printf("\n");

        // One line for all nine channels: F-number, block, key and volume are
        // what tell us whether the FM is being driven sensibly.
        printf("[fm.ch] rhythm=%u", (unsigned)rhythm);
        for (uint8_t ch = 0; ch < 9u; ch++)
        {
            uint8_t hi = reg[0x20u + ch];
            uint8_t iv = reg[0x30u + ch];
            printf(" %u:f=%03X/%u%s i=%u v=%u", ch,
                   (unsigned)(((hi & 1u) << 8) | reg[0x10u + ch]),
                   (unsigned)((hi >> 1) & 7u), ((hi >> 4) & 1u) ? "*" : "",
                   (unsigned)((iv >> 4) & 15u), (unsigned)(iv & 15u));
        }
        printf("\r\n");
    }

    if (main_psg_ready)
    {
        printf("[fm.psg_rate] clock=%lu rate=%lu quality=%u mask=%08lX\n",
               (unsigned long)main_psg_instance.clk, (unsigned long)main_psg_instance.rate,
               (unsigned)main_psg_instance.quality, (unsigned long)main_psg_instance.mask);
        uint32_t psave = spin_lock_blocking(main_psg_lock);
        uint8_t preg[16];
        memcpy(preg, main_psg_instance.reg, sizeof(preg));
        bool audible = main_psg_has_audible_channels_unlocked();
        spin_unlock(main_psg_lock, psave);
        printf("[fm.psg00-0f]");
        for (uint8_t i = 0; i < 16; i++)
            printf(" %02X", preg[i]);
        printf("\n");
        printf("[fm.psg] mixer=%02X volA=%02X volB=%02X volC=%02X env=%02X/%02X%02X gate=%s\r\n",
               preg[7], preg[8], preg[9], preg[10], preg[13], preg[12], preg[11],
               audible ? "OPEN" : "closed");
    }
    fflush(stdout);
}
#endif

static void __no_inline_not_in_flash_func(core1_msx_music_audio)(void)
{
    msx_music_reset_filters();
    while (true)
    {
        while (true)
        {
            msx_music_service_io();
            struct audio_buffer *buffer = take_audio_buffer(msx_music_audio_pool, false);
            if (buffer)
            {
                uint32_t busy_t0 = timer_hw->timerawl;
                int16_t *samples = (int16_t *)buffer->buffer->bytes;
                for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
                {
                    ATRACE_TIME_IO(msx_music_service_io());
                    msx_music_write_stereo_sample(samples, i);
                }
                buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
                give_audio_buffer(msx_music_audio_pool, buffer);
                // Measured before the reporting call below, so the tracer's own
                // printf cost is excluded from the utilisation figure.
                atrace_note_fm_busy(timer_hw->timerawl - busy_t0);
                atrace_fm_buffer_done();
                // Reporting is far too slow for the sample loop, so it runs
                // here, between buffers, exactly like the SCC tracer does.
                audio_trace_service();
                break;
            }
            // No free buffer means core1 is running ahead of the DAC, which is
            // the healthy steady state - not something to count. Real underruns
            // are detected in atrace_fm_buffer_done() from the interval between
            // completed buffers.
            tight_loop_contents();
        }
    }
}

static void msx_music_audio_init(void)
{
    debug_trace("DBG music_audio_init started=%u", msx_music_audio_started ? 1u : 0u);
    if (msx_music_audio_started)
        return;

    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    static audio_format_t msx_music_audio_format = {
        .sample_freq = MSX_MUSIC_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        // pico_audio_i2s retunes the PIO from producer_pool->format->sample_freq
        // on the next take/give (see wrap_consumer_take), so writing the rate in
        // place is all that is needed - no disable/reconnect dance.
        //
        // Write the frequency into the existing struct rather than repointing
        // the pool at ours: the struct belongs to whoever handed the pool over
        // (mp3.c), and leaving the pool pointing into this file's statics would
        // mistune MP3 playback for the rest of the session. mp3.c rewrites this
        // field from the file header every time it starts a track, so borrowing
        // it here is self-correcting.
        debug_trace("DBG music_audio_init handoff pool, retuning i2s");
        ((audio_format_t *)handoff_pool->format)->sample_freq = MSX_MUSIC_SAMPLE_RATE;
        msx_music_audio_pool = handoff_pool;
        gpio_put(I2S_MUTE_PIN, 0);
        msx_music_audio_started = true;
        return;
    }

    static struct audio_buffer_format msx_music_producer_format = {
        .format = &msx_music_audio_format,
        .sample_stride = 4,
    };

    msx_music_audio_pool = audio_new_producer_pool(&msx_music_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        debug_trace("DBG music_audio_init no dma");
        msx_music_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config msx_music_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    msx_music_i2s_config.dma_channel = (uint)dma_channel;

    debug_trace("DBG music_audio_init setup dma=%d", dma_channel);
    audio_i2s_setup(&msx_music_audio_format, &msx_music_i2s_config);
    audio_i2s_connect(msx_music_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    msx_music_audio_started = true;
}

static void start_msx_music_audio(void)
{
    debug_trace("DBG start_music init");
    msx_music_init();
    debug_trace("DBG start_music ready=%u", msx_music_ready ? 1u : 0u);
}

static void start_msx_music_audio_output(void)
{
    debug_trace("DBG start_music_output init");
    // Standalone FM-PAC renders whole buffers, so there is no storage backend
    // to yield to: clear the shared-audio flag, which is set when a SYSTEM ROM
    // shares Core 1 with a backend and was never cleared, so a later game
    // launch in the same power cycle inherited the bounded drain budgets that
    // only the shared scheduler needs.
    msx_music_shared_audio = false;

    // Core 0 owns the MSX I/O write FIFO, exactly as the SYSTEM FM-PAC loader
    // does. The FIFO is only eight entries deep and a Z80 OUT burst fills it in
    // roughly 35 us, but Core 1 could only drain it once per rendered sample
    // (~20 us) and not at all while it was swapping audio buffers, so bursts of
    // FM register writes were silently lost - heard as missing or wrong
    // instruments and notes that never stop. Core 0's bus loop polls
    // continuously, which is why the same game is correct under a Nextor
    // SYSTEM ROM and wrong launched directly. Core 1 now only drains the
    // hand-off rings and renders.
    msx_music_core1_services_io = false;
    main_psg_core1_services_io = false;

    msx_music_audio_init();
    debug_trace("DBG start_music_output pool=%p", (void *)msx_music_audio_pool);
    if (msx_music_audio_pool) {
#if EXPLORER_USB_STDIO_DEBUG && !EXPLORER_AUDIO_TRACE
        debug_trace("DBG FM diagnostic: send lowercase f for one register/rate/FIFO snapshot");
#endif
        debug_trace("DBG start_music_output launch core1");
        multicore_launch_core1(core1_msx_music_audio);
    }
}

static inline void __not_in_flash_func(msx_music_audio_service_buffer)(void)
{
    static struct audio_buffer *buffer = NULL;
    static uint32_t rendered = 0;

    if (!msx_music_audio_started || !msx_music_audio_pool)
        return;

    msx_music_service_io();
    if (!buffer)
    {
        buffer = take_audio_buffer(msx_music_audio_pool, false);
        rendered = 0;
    }
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    uint32_t end = rendered + MSX_MUSIC_SHARED_SLICE_SAMPLES;
    if (end > SCC_AUDIO_BUFFER_SAMPLES)
        end = SCC_AUDIO_BUFFER_SAMPLES;
    for (; rendered < end; rendered++)
    {
        msx_music_write_stereo_sample(samples, rendered);
    }
    if (rendered == SCC_AUDIO_BUFFER_SAMPLES)
    {
        buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
        give_audio_buffer(msx_music_audio_pool, buffer);
        buffer = NULL;
    }
}
