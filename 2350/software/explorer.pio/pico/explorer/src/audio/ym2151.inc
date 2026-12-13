// YM2151 (SFG) audio
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void ym2151_init(ym2151_sfg_variant_t variant)
{
    if (!ym2151_lock)
        ym2151_lock = spin_lock_init(spin_lock_claim_unused(true));

    // The SFG cartridges feed the OPM/OPP the 3.579545 MHz MSX clock, but the
    // arcade boards most YM2151 music was written for run the chip at 4 MHz.
    // The whole chip (pitch, envelopes, LFO and timers) is derived from that
    // clock, so the 4 MHz profiles only need to raise the rate at which native
    // chip frames are generated from the fixed 44.1 kHz output stream.
    bool clock_4mhz = (ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG05_4MHZ ||
                       ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG01_4MHZ);

    uint32_t save = spin_lock_blocking(ym2151_lock);
    OPM_Reset(&ym2151_instance, variant == YM2151_SFG05 ? opm_flags_ym2164 : opm_flags_none);
    ym2151_clock_hz = clock_4mhz ? YM2151_CLOCK_4MHZ : YM2151_CLOCK;
    ym2151_clock_accum = 0;
    ym2151_last_output[0] = 0;
    ym2151_last_output[1] = 0;
    ym2151_status_latch = 0;
    ym2151_address_latch = 0;
    ym2151_write_queue_head = 0;
    ym2151_write_queue_tail = 0;
    ym2151_write_queue_overflow = false;
    ym2151_irq_vector = 0xFFu;
    ym2151_midi_irq_vector = 0xFFu;
    ym2151_midi_status = 0x03u;
    ym2151_ready = true;
    spin_unlock(ym2151_lock, save);
}

static inline void __not_in_flash_func(ym2151_clock_cycles_locked)(uint32_t cycles)
{
    for (uint32_t i = 0; i < cycles; ++i)
    {
        OPM_Clock(&ym2151_instance, ym2151_last_output, NULL, NULL, NULL);
    }
}

static inline void __not_in_flash_func(ym2151_clock_frame_locked)(void)
{
    ym2151_clock_cycles_locked(YM2151_CYCLES_PER_FRAME);
}

static inline void __not_in_flash_func(ym2151_queue_register_write_locked)(uint8_t reg, uint8_t data)
{
    uint16_t next_head = (uint16_t)((ym2151_write_queue_head + 1u) & YM2151_WRITE_QUEUE_MASK);
    if (next_head == ym2151_write_queue_tail)
    {
        ym2151_write_queue_tail = (uint16_t)((ym2151_write_queue_tail + 1u) & YM2151_WRITE_QUEUE_MASK);
        ym2151_write_queue_overflow = true;
    }

    ym2151_write_queue_reg[ym2151_write_queue_head] = reg;
    ym2151_write_queue_data[ym2151_write_queue_head] = data;
    ym2151_write_queue_head = next_head;
}

static inline void __not_in_flash_func(ym2151_service_writes_locked)(uint32_t budget)
{
    while (budget--)
    {
        uint8_t reg;
        uint8_t data;

        uint32_t save = spin_lock_blocking(ym2151_lock);
        if (ym2151_write_queue_tail == ym2151_write_queue_head)
        {
            spin_unlock(ym2151_lock, save);
            break;
        }

        reg = ym2151_write_queue_reg[ym2151_write_queue_tail];
        data = ym2151_write_queue_data[ym2151_write_queue_tail];
        ym2151_write_queue_tail = (uint16_t)((ym2151_write_queue_tail + 1u) & YM2151_WRITE_QUEUE_MASK);
        spin_unlock(ym2151_lock, save);

        OPM_Write(&ym2151_instance, 0u, reg);
        ym2151_clock_cycles_locked(YM2151_WRITE_APPLY_CYCLES);
        OPM_Write(&ym2151_instance, 1u, data);
        ym2151_clock_cycles_locked(YM2151_WRITE_APPLY_CYCLES);
        ym2151_status_latch = (uint8_t)(OPM_Read(&ym2151_instance, 1u) & 0x7Fu);
    }
}

static inline uint8_t __not_in_flash_func(ym2151_read_status)(void)
{
    if (!ym2151_ready)
        return 0xFFu;

    ym2151_write_queue_overflow = false;
    return ym2151_status_latch;
}

static inline void __not_in_flash_func(ym2151_select_register)(uint8_t reg)
{
    ym2151_address_latch = reg;
}

static inline void __not_in_flash_func(ym2151_write_register_data)(uint8_t data)
{
    if (!ym2151_ready)
        return;

    uint32_t save = spin_lock_blocking(ym2151_lock);
    ym2151_queue_register_write_locked(ym2151_address_latch, data);
    spin_unlock(ym2151_lock, save);
}

static inline void __not_in_flash_func(ym2151_calc_stereo_sample)(int16_t *samples, int index)
{
    int32_t opm_out[2] = {0, 0};

    if (ym2151_ready)
    {
        ym2151_service_writes_locked(YM2151_WRITE_SERVICE_BUDGET);
        ym2151_clock_accum += ym2151_clock_hz;
        while (ym2151_clock_accum >= (YM2151_SAMPLE_RATE * YM2151_FRAME_DIVIDER))
        {
            ym2151_clock_frame_locked();
            ym2151_clock_accum -= (YM2151_SAMPLE_RATE * YM2151_FRAME_DIVIDER);
        }
        ym2151_status_latch = (uint8_t)(OPM_Read(&ym2151_instance, 1u) & 0x7Fu);
        opm_out[0] = scale_sample_percent_i32(ym2151_last_output[0], YM2151_BASE_VOLUME_PERCENT);
        opm_out[1] = scale_sample_percent_i32(ym2151_last_output[1], YM2151_BASE_VOLUME_PERCENT);
    }

    // The mirrored PSG is summed unconditionally here too, matching the
    // MSX-MUSIC path; the old audible test gated a signal that is already 0
    // when silent.
    bool psg_audible = false;
    int16_t psg = main_psg_calc_sample_reporting(YM2151_PSG_VOLUME_SHIFT, &psg_audible);
    samples[index * 2] = apply_audio_volume(opm_out[0] + psg);
    samples[index * 2 + 1] = apply_audio_volume(opm_out[1] + psg);
}

static inline void __not_in_flash_func(ym2151_audio_service_buffer)(bool service_psg_io)
{
    if (!ym2151_audio_started || !ym2151_audio_pool)
        return;

    if (service_psg_io)
        main_psg_service_io();

    struct audio_buffer *buffer = take_audio_buffer(ym2151_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        if (service_psg_io)
            main_psg_service_io();
        ym2151_calc_stereo_sample(samples, i);
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(ym2151_audio_pool, buffer);
}

static void __no_inline_not_in_flash_func(core1_ym2151_audio)(void)
{
    while (true)
    {
        ym2151_audio_service_buffer(true);
        tight_loop_contents();
    }
}

static void ym2151_audio_init(void)
{
    if (ym2151_audio_started)
        return;

    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        ym2151_audio_pool = handoff_pool;
        ym2151_audio_started = true;
        return;
    }

    static audio_format_t ym2151_audio_format = {
        .sample_freq = YM2151_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    static struct audio_buffer_format ym2151_producer_format = {
        .format = &ym2151_audio_format,
        .sample_stride = 4,
    };

    ym2151_audio_pool = audio_new_producer_pool(&ym2151_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        ym2151_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config ym2151_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    ym2151_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&ym2151_audio_format, &ym2151_i2s_config);
    audio_i2s_connect(ym2151_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    ym2151_audio_started = true;
}

static void start_ym2151_audio_output(void)
{
    ym2151_audio_init();
    if (ym2151_audio_pool)
        multicore_launch_core1(core1_ym2151_audio);
}
