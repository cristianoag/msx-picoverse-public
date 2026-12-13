// SCC audio on Core 1
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// Core 1 audio entry: generates SCC samples and pushes to I2S
// -----------------------------------------------------------------------
#if EXPLORER_AUDIO_TRACE
// Printed alongside a trigger dump so the register state that is actually
// producing sound can be compared against the write sequence that led to it.
static void audio_trace_dump_state(void)
{
    printf("[atrace] PSG mirror: ready=%u core1_io=%u selected_reg=%u\r\n",
           (unsigned)main_psg_ready, (unsigned)main_psg_core1_services_io,
           (unsigned)atrace_psg_sel);
    printf("[atrace] PSG regs:");
    for (uint8_t r = 0; r < 16u; r++)
        printf(" %02X", main_psg_instance.reg[r]);
    printf("\r\n[atrace] PSG mixer=%02X volA=%02X volB=%02X volC=%02X noise=%02X envShape=%02X\r\n",
           main_psg_instance.reg[7], main_psg_instance.reg[8], main_psg_instance.reg[9],
           main_psg_instance.reg[10], main_psg_instance.reg[6], main_psg_instance.reg[13]);
    printf("[atrace] SCC: active=%lu mode=%lu type=%lu base=%04lX chEnable=%02X\r\n",
           (unsigned long)scc_instance.active, (unsigned long)scc_instance.mode,
           (unsigned long)scc_instance.type, (unsigned long)scc_instance.base_adr,
           (unsigned)scc_instance.ch_enable);
    printf("[atrace] SCC freq/vol:");
    for (int ch = 0; ch < 5; ch++)
        printf(" ch%d=%03lX/%lu", ch, (unsigned long)scc_instance.freq[ch],
               (unsigned long)scc_instance.volume[ch]);
    printf("\r\n");
    fflush(stdout);
}
#endif

static void __no_inline_not_in_flash_func(core1_scc_audio)(void)
{
    while (true)
    {
        struct audio_buffer *buffer = NULL;
        while (!buffer)
        {
            main_psg_service_io();
            buffer = take_audio_buffer(scc_audio_pool, false);
            if (!buffer)
                tight_loop_contents();
        }
        int16_t *samples = (int16_t *)buffer->buffer->bytes;
        for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
        {
            main_psg_service_io();
            int32_t scc_out = scc_apply_gain(SCC_calc(&scc_instance));
            int16_t s = apply_audio_volume(soft_limit_i16(scc_out + main_psg_calc_sample()));
            samples[i * 2]     = s;  // left
            samples[i * 2 + 1] = s;  // right
        }
        buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
        give_audio_buffer(scc_audio_pool, buffer);
        audio_trace_service();
    }
}

// -----------------------------------------------------------------------
// I2S audio initialisation for SCC emulation
// -----------------------------------------------------------------------
static void i2s_audio_init_scc(void)
{
    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        scc_audio_pool = handoff_pool;
        scc_audio_started = true;
        return;
    }

    static audio_format_t scc_audio_format = {
        .sample_freq = SCC_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    static struct audio_buffer_format scc_producer_format = {
        .format = &scc_audio_format,
        .sample_stride = 4,
    };

    scc_audio_pool = audio_new_producer_pool(&scc_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    // Find a free DMA channel (SD SPI driver claims channels at init)
    int scc_dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            scc_dma_channel = ch;
            break;
        }
    }
    if (scc_dma_channel < 0) {
        scc_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config scc_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        // Audio I2S lives on PIO1 SM2 so it never collides with the MSX
        // memory bus PIO programs (pio0 SM0/SM1) or the I/O bus
        // responder (pio2 SM0/SM1).
        .pio_sm = 2,
    };
    scc_i2s_config.dma_channel = (uint)scc_dma_channel;

    audio_i2s_setup(&scc_audio_format, &scc_i2s_config);
    audio_i2s_connect(scc_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    scc_audio_started = true;
}

static void scc_audio_init_for_type(uint32_t scc_type)
{
    scc_audio_started = false;
    scc_audio_pool = NULL;
    memset(&scc_instance, 0, sizeof(SCC));
    scc_instance.clk  = SCC_CLOCK;
    scc_instance.rate = SCC_SAMPLE_RATE;
    SCC_set_quality(&scc_instance, 1);
    scc_instance.type = scc_type;
    SCC_reset(&scc_instance);
}

static inline void __not_in_flash_func(scc_audio_service_buffer)(void)
{
    if (!scc_audio_started || !scc_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(scc_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        main_psg_service_io();
        int32_t scc_out = scc_apply_gain(SCC_calc(&scc_instance));
        int16_t sample = apply_audio_volume(soft_limit_i16(scc_out + main_psg_calc_sample()));
        samples[i * 2] = sample;
        samples[i * 2 + 1] = sample;
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(scc_audio_pool, buffer);
    audio_trace_service();
}
