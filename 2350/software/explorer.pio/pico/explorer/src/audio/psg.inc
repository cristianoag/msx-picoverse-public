// Main and Dual PSG audio
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void __attribute__((noinline)) dual_psg_init(void)
{
    if (dual_psg_ready)
        return;

    if (!dual_psg_lock)
        dual_psg_lock = spin_lock_init(spin_lock_claim_unused(true));

    memset(&secondary_psg, 0, sizeof(secondary_psg));
    if (sn_audio_selected())
    {
        sn76489_reset(&sn_chip);
    }
    else
    {
        psg_instance.rate = PSG_SAMPLE_RATE;
        PSG_setVolumeMode(&psg_instance, 2);
        PSG_setClock(&psg_instance, PSG_CLOCK);
        PSG_setQuality(&psg_instance, 1);
        PSG_reset(&psg_instance);
    }
    msx_pio_io_bus_init();
    dual_psg_ready = true;
}

static inline void __not_in_flash_func(dual_psg_write_ring_push)(uint8_t port, uint8_t data)
{
    uint32_t head = dual_psg_write_ring_head;
    uint32_t next = (head + 1u) & DUAL_PSG_WRITE_RING_MASK;
    if (next == dual_psg_write_ring_tail)
    {
        if (sn_audio_selected())
            ++sn_bus.dropped;
        return; // ring full: drop write (audio only; mapper state unaffected)
    }
    dual_psg_write_ring[head] = (uint16_t)(((uint16_t)port << 8) | data);
    __dmb();
    dual_psg_write_ring_head = next;
}

static inline void __not_in_flash_func(dual_psg_drain_write_ring)(void)
{
    if (!dual_psg_ready)
        return;
    uint32_t tail = dual_psg_write_ring_tail;
    while (tail != dual_psg_write_ring_head)
    {
        __dmb();
        uint16_t entry = dual_psg_write_ring[tail];
        uint8_t port = (uint8_t)(entry >> 8);
        uint8_t data = (uint8_t)(entry & 0xFFu);
        uint32_t save = spin_lock_blocking(dual_psg_lock);
        if (sn_audio_selected())
            sn76489_write(&sn_chip, data);
        else
            PSG_writeIO(&psg_instance, port, data);
        spin_unlock(dual_psg_lock, save);
        tail = (tail + 1u) & DUAL_PSG_WRITE_RING_MASK;
    }
    dual_psg_write_ring_tail = tail;
}

static bool __attribute__((noinline)) sn_handle_io_write(uint8_t port, uint8_t data)
{
    if (port == 0x89u)
    {
        sn76489_franky_write(&sn_bus, port);
        return true;
    }
    if (port != 0x48u && port != 0x49u)
        return false;
    if (!dual_psg_core1_services_io)
        dual_psg_write_ring_push(port, data);
    else
    {
        uint32_t save = spin_lock_blocking(dual_psg_lock);
        sn76489_write(&sn_chip, data);
        spin_unlock(dual_psg_lock, save);
    }
    return true;
}

// Spare scratch SRAM keeps the secondary-audio hot path below the Core 1 stack
// without reducing the heap reserved for menu playback and audio handoff.
static bool __attribute__((noinline)) __scratch_x("secondary_audio") dual_psg_handle_io_write(uint8_t port, uint8_t data)
{
    if (!dual_psg_ready)
        return false;
    if (sn_audio_selected())
        return sn_handle_io_write(port, data);
    bool sound_port = port == PSG_PORT_REG || port == PSG_PORT_DATA;
    if (sound_port)
    {
        if (!dual_psg_core1_services_io)
        {
            // core0 owns the MSX I/O write FIFO (mapper mode): defer to core1
            // through the lock-free ring instead of taking dual_psg_lock.
            dual_psg_write_ring_push(port, data);
            return true;
        }
        uint32_t save = spin_lock_blocking(dual_psg_lock);
        PSG_writeIO(&psg_instance, port, data);
        spin_unlock(dual_psg_lock, save);
        return true;
    }
    return false;
}

static bool __attribute__((noinline)) sn_handle_io_read(uint8_t port, uint8_t *data)
{
    return ctrl_audio_selection == AUDIO_PROFILE_SN76489_FRANKY &&
           sn76489_franky_read(&sn_bus, port, time_us_64(), data);
}

static void __attribute__((noinline)) main_psg_init_with_io(uint8_t quality, bool init_io_bus)
{
    if (main_psg_ready)
    {
        PSG_setQuality(&main_psg_instance, quality);
        return;
    }

    if (!main_psg_lock)
        main_psg_lock = spin_lock_init(spin_lock_claim_unused(true));

    memset(&main_psg_instance, 0, sizeof(main_psg_instance));
    main_psg_instance.rate = PSG_SAMPLE_RATE;
    PSG_setVolumeMode(&main_psg_instance, 2);
    PSG_setClock(&main_psg_instance, PSG_CLOCK);
    PSG_setQuality(&main_psg_instance, quality);
    PSG_reset(&main_psg_instance);
    if (init_io_bus)
        msx_pio_io_bus_init();
    main_psg_ready = true;
}

static void __not_in_flash_func(main_psg_init)(uint8_t quality)
{
    main_psg_init_with_io(quality, true);
}

static void __no_inline_not_in_flash_func(main_psg_write_ring_push)(uint8_t port, uint8_t data)
{
    uint32_t head = main_psg_write_ring_head;
    uint32_t next = (head + 1u) & MAIN_PSG_WRITE_RING_MASK;
    if (next == main_psg_write_ring_tail)
    {
        atrace_note_psg_drop();
        return; // ring full: drop PSG write (audio only; mapper state unaffected)
    }
    uint32_t now = time_us_32();
    if (port == MAIN_PSG_PORT_REG)
    {
        main_psg_reg_latch = data & 0x1Fu;
    }
    else if (main_psg_reg_latch >= 8u && main_psg_reg_latch <= 10u)
    {
        if ((uint32_t)(now - main_psg_pcm_last_us) < MAIN_PSG_PCM_GAP_US)
        {
            if (main_psg_pcm_score < 255u && ++main_psg_pcm_score >= MAIN_PSG_PCM_DETECT_WRITES)
                main_psg_pcm_detected = true;
        }
        else
        {
            main_psg_pcm_score = 0;
        }
        main_psg_pcm_last_us = now;
    }
    main_psg_write_ring[head] = (uint16_t)(((uint16_t)port << 8) | data);
    main_psg_write_stamp[head] = (uint16_t)now;
    __dmb();
    main_psg_write_ring_head = next;
}

// Recomputes which channels are plain DC levels (tone and noise off, no
// envelope). They are masked out of the emulator and integrated by dwell time in
// main_psg_pcm_finish_locked(); the caller holds main_psg_lock.
static void __attribute__((noinline)) main_psg_pcm_refresh_dc_locked(void)
{
    const uint8_t mixer = main_psg_instance.reg[7];
    uint32_t mask = 0;
    int32_t sum = 0;
    for (uint8_t ch = 0; ch < 3u; ch++)
    {
        const uint8_t volume = main_psg_instance.volume[ch];
        if ((mixer & (1u << ch)) && (mixer & (8u << ch)) && !(volume & 32u))
        {
            mask |= PSG_MASK_CH(ch);
            sum += (int32_t)(main_psg_instance.voltbl[volume & 31u] << 4);
        }
    }
    main_psg_instance.mask = mask;
    main_psg_pcm_dc_sum = sum;
}

// Applies queued writes to the mirrored PSG; the caller holds main_psg_lock.
// While a volume-register sample stream is being replayed a write waits until
// the virtual clock reaches its capture time, and only the renderer applies them
// so that each one can be placed inside its sample; otherwise everything is applied.
static void __attribute__((noinline)) main_psg_apply_ring_locked(uint32_t budget)
{
    if (main_psg_pcm_paced && !main_psg_pcm_window)
        return;
    uint32_t tail = main_psg_write_ring_tail;
    const uint32_t head = main_psg_write_ring_head;
    __dmb();
    const bool paced = main_psg_pcm_paced &&
                       ((head - tail) & MAIN_PSG_WRITE_RING_MASK) < MAIN_PSG_WRITE_RING_SIZE - 16u;
    while (tail != head && budget-- != 0u)
    {
        if (paced)
        {
            const uint16_t stamp = main_psg_write_stamp[tail];
            if ((uint16_t)(main_psg_pcm_v - stamp) >= 0x8000u)
                break; // captured after the virtual clock: not due yet
            // Time of the write inside the sample, Q8 microseconds.
            int32_t at = ((int32_t)(int16_t)(stamp - (uint16_t)main_psg_pcm_start_v) << 8) -
                         (int32_t)(main_psg_pcm_start_frac >> 8);
            if (at < main_psg_pcm_pos)
                at = main_psg_pcm_pos;
            else if (at > main_psg_pcm_len)
                at = main_psg_pcm_len;
            main_psg_pcm_acc += main_psg_pcm_dc_sum * (at - main_psg_pcm_pos);
            main_psg_pcm_pos = at;
        }
        uint16_t entry = main_psg_write_ring[tail];
        PSG_writeIO(&main_psg_instance, (uint8_t)(entry >> 8), (uint8_t)entry);
        if (main_psg_pcm_paced && (entry & 0x100u) != 0u &&
            (uint8_t)(main_psg_instance.adr - 7u) <= 3u)
            main_psg_pcm_refresh_dc_locked();
        tail = (tail + 1u) & MAIN_PSG_WRITE_RING_MASK;
    }
    main_psg_write_ring_tail = tail;
}

static inline void main_psg_pcm_leave_locked(void)
{
    if (main_psg_pcm_paced)
    {
        main_psg_instance.mask = 0;
        main_psg_pcm_dc_sum = 0;
    }
    main_psg_pcm_paced = false;
}

// Advances the virtual clock by one rendered sample; the caller holds main_psg_lock.
static void __attribute__((noinline)) main_psg_pcm_tick_locked(void)
{
    main_psg_pcm_window = false;
    if (!main_psg_pcm_detected)
    {
        main_psg_pcm_leave_locked();
        return;
    }

    const uint32_t now = time_us_32();
    if ((uint32_t)(now - main_psg_pcm_last_us) > MAIN_PSG_PCM_IDLE_US)
    {
        main_psg_pcm_detected = false;
        main_psg_pcm_score = 0;
        main_psg_pcm_leave_locked();
        return;
    }

    if (!main_psg_pcm_paced)
    {
        main_psg_pcm_paced = true;
        main_psg_pcm_v = now - MAIN_PSG_PCM_LAG_US;
        main_psg_pcm_frac = 0;
        main_psg_pcm_refresh_dc_locked();
        // Start the filters at rest on the current level so entering does not click.
        main_psg_pcm_dc_x1 = main_psg_pcm_dc_sum;
        main_psg_pcm_dc_y1 = 0;
        main_psg_pcm_lp_x1 = main_psg_pcm_lp_x2 = main_psg_pcm_lp_y1 = main_psg_pcm_lp_y2 = 0;
        main_psg_pcm_env_lp = main_psg_pcm_env_raw = 0;
        return;
    }

    uint32_t rate = main_psg_instance.rate;
    if (rate != main_psg_pcm_step_rate)
    {
        main_psg_pcm_step_rate = rate;
        main_psg_pcm_step = (uint32_t)(((uint64_t)1000000u << 16) / rate);
    }
    main_psg_pcm_start_v = main_psg_pcm_v;
    main_psg_pcm_start_frac = main_psg_pcm_frac;
    main_psg_pcm_frac += main_psg_pcm_step;
    main_psg_pcm_v += main_psg_pcm_frac >> 16;
    main_psg_pcm_frac &= 0xFFFFu;

    int32_t lag = (int32_t)(now - main_psg_pcm_v);
    if (lag < MAIN_PSG_PCM_MIN_LAG_US || lag > MAIN_PSG_PCM_MAX_LAG_US)
    {
        // The renderer stalled or ran far ahead: flush what is queued and restart the clock.
        main_psg_pcm_paced = false;
        main_psg_apply_ring_locked(UINT32_MAX);
        main_psg_pcm_paced = true;
        main_psg_pcm_v = now - MAIN_PSG_PCM_LAG_US;
        main_psg_pcm_frac = 0;
        main_psg_pcm_refresh_dc_locked();
        return;
    }

    main_psg_pcm_len = (int32_t)(main_psg_pcm_step >> 8);
    main_psg_pcm_pos = 0;
    main_psg_pcm_acc = 0;
    main_psg_pcm_window = true;
}

// Ends the sample opened by main_psg_pcm_tick_locked() and returns the DC
// channels' average level over it, in emulator output units. A pulse-width stream
// carries its sound as a small variation of that average under a large carrier,
// so it plays far quieter than ordinary PSG tones. The signal is split at 5 kHz:
// the audio band is lifted to a steady level by a slow automatic gain (capped at
// 8x, never attenuating) and the part above it is kept in proportion to how much
// of the signal lives there, so a carrier-dominated stream loses its carrier
// while a wideband 1-bit stream (Snake It's speech) is left as it was.
static int32_t __attribute__((noinline)) main_psg_pcm_finish_locked(void)
{
    if (!main_psg_pcm_paced)
        return 0;
    int32_t level = main_psg_pcm_dc_sum;
    if (main_psg_pcm_window && main_psg_pcm_len > 0)
    {
        main_psg_pcm_acc += main_psg_pcm_dc_sum * (main_psg_pcm_len - main_psg_pcm_pos);
        level = main_psg_pcm_acc / main_psg_pcm_len;
    }
    main_psg_pcm_window = false;

    // DC blocker, about 55 Hz.
    int32_t d = level - main_psg_pcm_dc_x1 + main_psg_pcm_dc_y1 - (main_psg_pcm_dc_y1 >> 7);
    main_psg_pcm_dc_x1 = level;
    main_psg_pcm_dc_y1 = d;

    // 5 kHz second-order Butterworth low-pass at 44.1 kHz, Q14 coefficients.
    int32_t lp = (1362 * d + 2725 * main_psg_pcm_lp_x1 + 1362 * main_psg_pcm_lp_x2 +
                  16960 * main_psg_pcm_lp_y1 - 6026 * main_psg_pcm_lp_y2) >> 14;
    main_psg_pcm_lp_x2 = main_psg_pcm_lp_x1;
    main_psg_pcm_lp_x1 = d;
    main_psg_pcm_lp_y2 = main_psg_pcm_lp_y1;
    main_psg_pcm_lp_y1 = lp;

    // Peak followers (Q4) with a ~45 ms release.
    int32_t peak_lp = (lp < 0 ? -lp : lp) << 4;
    int32_t peak_raw = (d < 0 ? -d : d) << 4;
    if (peak_lp > main_psg_pcm_env_lp)
        main_psg_pcm_env_lp = peak_lp;
    else
        main_psg_pcm_env_lp -= main_psg_pcm_env_lp >> 11;
    if (peak_raw > main_psg_pcm_env_raw)
        main_psg_pcm_env_raw = peak_raw;
    else
        main_psg_pcm_env_raw -= main_psg_pcm_env_raw >> 11;

    int32_t gain = main_psg_pcm_env_lp > 0 ? (MAIN_PSG_PCM_TARGET << 12) / main_psg_pcm_env_lp : 2048;
    if (gain < 256)
        gain = 256;
    else if (gain > 2048)
        gain = 2048;
    // Share of the signal above 5 kHz that is kept: none when the audio band is
    // under 10% of the peak, all of it above 40%.
    int32_t keep = 256;
    if (main_psg_pcm_env_raw > 0)
    {
        int32_t ratio = (main_psg_pcm_env_lp << 8) / main_psg_pcm_env_raw;
        keep = ((ratio - 26) << 8) / 76;
        if (keep < 0)
            keep = 0;
        else if (keep > 256)
            keep = 256;
    }
    return ((lp * gain) >> 8) + (((d - lp) * keep) >> 8);
}

static void __no_inline_not_in_flash_func(main_psg_drain_write_ring)(void)
{
    uint32_t save = spin_lock_blocking(main_psg_lock);
    main_psg_apply_ring_locked(UINT32_MAX);
    spin_unlock(main_psg_lock, save);
}

static bool __no_inline_not_in_flash_func(main_psg_handle_io_write)(uint8_t port, uint8_t data)
{
    if (!main_psg_ready)
        return false;
    if (port == MAIN_PSG_PORT_REG || port == MAIN_PSG_PORT_DATA)
    {
        // Core 0 (mapper mode) or core 1 queues the write, stamped with its capture
        // time, without taking main_psg_lock, so core 0 never stalls and drops
        // mapper writes. The audio renderer applies it in main_psg_calc_sample*().
        main_psg_write_ring_push(port, data);
        return true;
    }
    return false;
}

static void __no_inline_not_in_flash_func(main_psg_service_io)(void)
{
    if (!main_psg_ready)
        return;

    if (!main_psg_core1_services_io)
    {
        // core0 owns the MSX I/O write FIFO (mapper mode); apply the PSG writes
        // it queued for us here on core1, next to audio generation.
        main_psg_drain_write_ring();
        return;
    }

    uint16_t io_addr;
    uint8_t io_data;
    while (pio_try_get_io_write(&io_addr, &io_data))
        main_psg_handle_io_write((uint8_t)(io_addr & 0xFFu), io_data);

    while (pio_try_get_io_read(&io_addr))
    {
        pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read,
                            pio_build_token(false, 0xFFu));
    }
}

static void __no_inline_not_in_flash_func(dual_psg_service_io)(void)
{
    if (!dual_psg_ready)
        return;

    if (!dual_psg_core1_services_io)
    {
        // core0 owns the MSX I/O write FIFO (mapper mode); apply the writes it
        // queued for the mirrored PSG and the secondary PSG here on core1.
        main_psg_drain_write_ring();
        dual_psg_drain_write_ring();
        return;
    }

    uint16_t io_addr;
    uint8_t io_data;
    while (pio_try_get_io_write(&io_addr, &io_data))
    {
        uint8_t port = io_addr & 0xFFu;
        if (main_psg_handle_io_write(port, io_data))
            continue;
        (void)dual_psg_handle_io_write(port, io_data);
    }

    while (pio_try_get_io_read(&io_addr))
    {
        uint8_t data = 0xFFu;
        bool respond = sn_handle_io_read((uint8_t)io_addr, &data);
        io_read_respond(respond, data);
    }
}

static inline int16_t __not_in_flash_func(dual_psg_calc_sample)(void)
{
    if (!dual_psg_ready)
        return 0;

    uint32_t save = spin_lock_blocking(dual_psg_lock);
    int16_t sample = sn_audio_selected() ? sn76489_sample(&sn_chip)
                                       : clamp_i16((int32_t)PSG_calc(&psg_instance) << PSG_VOLUME_SHIFT);
    spin_unlock(dual_psg_lock, save);
    return sample;
}

static int16_t __no_inline_not_in_flash_func(main_psg_calc_sample_shifted)(uint8_t volume_shift)
{
    if (!main_psg_ready)
        return 0;

    uint32_t save = spin_lock_blocking(main_psg_lock);
    main_psg_pcm_tick_locked();
    main_psg_apply_ring_locked(UINT32_MAX);
    const int32_t dc = main_psg_pcm_finish_locked();
    int16_t sample = clamp_i16(((int32_t)PSG_calc(&main_psg_instance) + dc) << volume_shift);
    spin_unlock(main_psg_lock, save);
    return sample;
}

static inline int16_t __not_in_flash_func(main_psg_calc_sample)(void)
{
    return main_psg_calc_sample_shifted(PSG_VOLUME_SHIFT);
}

static int16_t __not_in_flash_func(wavegame_psg_calc_sample)(void)
{
    if (!wavegame_psg_mirror_active)
        return 0;
    main_psg_drain_write_ring();
    return apply_audio_volume(main_psg_calc_sample());
}

static void __not_in_flash_func(wavegame_psg_set_sample_rate)(uint32_t sample_rate)
{
    if (!wavegame_psg_mirror_active || !main_psg_ready || sample_rate == 0)
        return;
    uint32_t save = spin_lock_blocking(main_psg_lock);
    PSG_setRate(&main_psg_instance, sample_rate);
    spin_unlock(main_psg_lock, save);
}

static inline bool __not_in_flash_func(main_psg_has_audible_channels_unlocked)(void)
{
    uint8_t mixer = main_psg_instance.reg[7];
    for (uint8_t channel = 0; channel < 3; channel++)
    {
        uint8_t volume = main_psg_instance.reg[8 + channel] & 0x1Fu;
        if ((volume & 0x10u) != 0u)
        {
            if (main_psg_instance.env_freq == 0u)
                continue;
        }
        else if ((volume & 0x0Fu) == 0u)
        {
            continue;
        }

        bool tone_enabled = (mixer & (1u << channel)) == 0u;
        bool noise_enabled = (mixer & (1u << (channel + 3u))) == 0u;
        if (tone_enabled || noise_enabled)
            return true;
    }
    return false;
}

// Renders the mirrored PSG unconditionally and reports, separately, whether any
// channel is nominally audible.
//
// The audible flag must NOT be used to gate the audio. emu2149's volume table
// starts at 0 (`voltbl[x][0] == 0x00`), so a channel at volume 0 already
// renders as exactly 0 - verified on the host, where a silent channel produced
// 0 non-zero samples in a full second. Gating therefore removes nothing, while
// forcing the output to 0 whenever the flag drops hard-switches the signal
// feeding the DC blocker in the MSX-MUSIC mixer. Mixing unconditionally also
// matches the SCC and dual-PSG paths, which have never gated.
static int16_t __no_inline_not_in_flash_func(main_psg_calc_sample_reporting)(uint8_t volume_shift,
                                                                          bool *audible_out)
{
    if (!main_psg_ready)
    {
        *audible_out = false;
        return 0;
    }

    uint32_t save = spin_lock_blocking(main_psg_lock);
    main_psg_pcm_tick_locked();
    main_psg_apply_ring_locked(UINT32_MAX);
    const int32_t dc = main_psg_pcm_finish_locked();
    bool audible = main_psg_has_audible_channels_unlocked();
    // Clock the emulator on every sample regardless: skipping PSG_calc() would
    // freeze the tone, noise and envelope phase and resume mid-cycle later.
    int16_t raw;
    ATRACE_TIME_PSG(raw = PSG_calc(&main_psg_instance));
    int16_t sample = clamp_i16(((int32_t)raw + dc) << volume_shift);
    spin_unlock(main_psg_lock, save);
    *audible_out = audible;
    return sample;
}

static void __attribute__((noinline)) sn_write_stereo_sample(int16_t *samples, int index)
{
    int16_t secondary = dual_psg_calc_sample();
    int16_t sample = apply_audio_volume(soft_limit_i16((int32_t)secondary + main_psg_calc_sample()));
    samples[index * 2] = sample;
    samples[index * 2 + 1] = sample;
}

static void __attribute__((noinline)) __scratch_x("secondary_audio") dual_psg_write_stereo_sample(int16_t *samples, int index)
{
    if (sn_audio_selected())
    {
        sn_write_stereo_sample(samples, index);
        return;
    }
    int16_t secondary = dual_psg_calc_sample();
    if (ctrl_psg_emulation != 0u && main_psg_ready)
    {
        samples[index * 2] = apply_audio_volume(main_psg_calc_sample());
        samples[index * 2 + 1] = apply_audio_volume(secondary);
        return;
    }

    int16_t sample = clamp_i16((int32_t)secondary + main_psg_calc_sample());
    sample = apply_audio_volume(sample);
    samples[index * 2] = sample;
    samples[index * 2 + 1] = sample;
}

static void __attribute__((noinline)) sn_report_drops(void)
{
    if (sn_audio_selected() && sn_bus.dropped != sn_bus.reported)
    {
        sn_bus.reported = sn_bus.dropped;
        printf("SN76489: write queue overflow (%lu writes lost)\n", (unsigned long)sn_bus.reported);
    }
}

static void __no_inline_not_in_flash_func(core1_dual_psg_audio)(void)
{
    while (true)
    {
        while (true)
        {
            dual_psg_service_io();
            struct audio_buffer *buffer = take_audio_buffer(dual_psg_audio_pool, false);
            if (buffer)
            {
                int16_t *samples = (int16_t *)buffer->buffer->bytes;
                for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
                {
                    dual_psg_service_io();
                    dual_psg_write_stereo_sample(samples, i);
                }
                buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
                give_audio_buffer(dual_psg_audio_pool, buffer);
                sn_report_drops();
                break;
            }
            tight_loop_contents();
        }
    }
}

static void dual_psg_audio_init(void)
{
    if (dual_psg_audio_started)
        return;

    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        dual_psg_audio_pool = handoff_pool;
        dual_psg_audio_started = true;
        return;
    }

    static audio_format_t dual_psg_audio_format = {
        .sample_freq = PSG_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    static struct audio_buffer_format dual_psg_producer_format = {
        .format = &dual_psg_audio_format,
        .sample_stride = 4,
    };

    dual_psg_audio_pool = audio_new_producer_pool(&dual_psg_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        dual_psg_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config dual_psg_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    dual_psg_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&dual_psg_audio_format, &dual_psg_i2s_config);
    audio_i2s_connect(dual_psg_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    dual_psg_audio_started = true;
}

static void start_dual_psg_audio(void)
{
    dual_psg_init();
    dual_psg_core1_services_io = true;
    dual_psg_audio_init();
    if (sn_audio_selected() && !dual_psg_audio_pool)
        panic("SN76489: cannot allocate audio");
    if (dual_psg_audio_pool)
        multicore_launch_core1(core1_dual_psg_audio);
}

static void dual_psg_audio_init_for_system(bool service_io_on_core1)
{
    dual_psg_init();
    dual_psg_core1_services_io = service_io_on_core1;
    if (ctrl_psg_emulation != 0u)
    {
        main_psg_init(PSG_QUALITY_HIGH);
        main_psg_core1_services_io = service_io_on_core1;
    }
    dual_psg_audio_init();
}

static void __attribute__((noinline)) dual_psg_audio_service_buffer(void)
{
    if (!dual_psg_audio_started || !dual_psg_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(dual_psg_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        dual_psg_service_io();
        dual_psg_write_stereo_sample(samples, i);
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(dual_psg_audio_pool, buffer);
    sn_report_drops();
}

static void __no_inline_not_in_flash_func(core1_main_psg_audio)(void)
{
    while (true)
    {
        while (true)
        {
            main_psg_service_io();
            struct audio_buffer *buffer = take_audio_buffer(main_psg_audio_pool, false);
            if (buffer)
            {
                int16_t *samples = (int16_t *)buffer->buffer->bytes;
                for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
                {
                    main_psg_service_io();
                    int16_t sample = apply_audio_volume(main_psg_calc_sample());
                    samples[i * 2] = sample;
                    samples[i * 2 + 1] = sample;
                }
                buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
                give_audio_buffer(main_psg_audio_pool, buffer);
                break;
            }
            tight_loop_contents();
        }
    }
}

static void main_psg_audio_init(void)
{
    if (main_psg_audio_started)
        return;

    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        main_psg_audio_pool = handoff_pool;
        main_psg_audio_started = true;
        return;
    }

    static audio_format_t main_psg_audio_format = {
        .sample_freq = PSG_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };

    static struct audio_buffer_format main_psg_producer_format = {
        .format = &main_psg_audio_format,
        .sample_stride = 4,
    };

    main_psg_audio_pool = audio_new_producer_pool(&main_psg_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        main_psg_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config main_psg_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    main_psg_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&main_psg_audio_format, &main_psg_i2s_config);
    audio_i2s_connect(main_psg_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    main_psg_audio_started = true;
}

static void main_psg_audio_init_for_system(bool service_io_on_core1)
{
    main_psg_init(PSG_QUALITY_HIGH);
    main_psg_core1_services_io = service_io_on_core1;
    main_psg_audio_init();
}

static inline void __not_in_flash_func(main_psg_audio_service_buffer)(void)
{
    if (!main_psg_audio_started || !main_psg_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(main_psg_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        main_psg_service_io();
        int16_t sample = apply_audio_volume(main_psg_calc_sample());
        samples[i * 2] = sample;
        samples[i * 2 + 1] = sample;
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(main_psg_audio_pool, buffer);
}

static void start_main_psg_audio(bool service_io_on_core1)
{
    main_psg_audio_init_for_system(service_io_on_core1);
    if (main_psg_audio_pool)
        multicore_launch_core1(core1_main_psg_audio);
}
