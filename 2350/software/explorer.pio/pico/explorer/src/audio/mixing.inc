// Audio mixing helpers
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// Called once per audio buffer (never per sample): samples the PIO stall flags
// that prove whether MSX bus writes were lost, then handles reporting.  Both
// are far too slow for the per-sample path.
static inline void audio_trace_service(void)
{
#if EXPLORER_AUDIO_TRACE
    atrace_check_stalls(msx_bus.pio, msx_bus.sm_write,
                        msx_io_bus.pio_write, msx_io_bus.sm_io_write,
                        msx_io_bus.pio_read, msx_io_bus.sm_io_read);
    atrace_poll();
#elif EXPLORER_USB_STDIO_DEBUG
    // On-demand only: continuous CDC printing can itself cause lost writes.
    if (msx_music_audio_started && getchar_timeout_us(0) == 'f')
        audio_trace_dump_opll_state();
#endif
}

static inline int16_t __not_in_flash_func(clamp_i16)(int32_t sample)
{
    if (sample > 32767) return 32767;
    if (sample < -32768) return -32768;
    return (int16_t)sample;
}

static inline int32_t __not_in_flash_func(scale_sample_percent_i32)(int32_t sample, uint8_t percent)
{
    // 100% is the default and by far the common case, so short-circuit it.
    if (percent == 100u)
        return sample;
    // Every caller passes a mixer output bounded well inside +/-2^23 and
    // percent is capped at 200, so the product cannot overflow 32 bits. Staying
    // in 32-bit matters: a 64-bit divide is a library call on Cortex-M33, while
    // a 32-bit divide by the constant 100 compiles to a multiply and shift.
    return (sample * (int32_t)percent) / 100;
}

static inline int16_t __not_in_flash_func(apply_audio_volume)(int32_t sample)
{
    return clamp_i16(scale_sample_percent_i32(sample, ctrl_audio_volume));
}

static inline int32_t __not_in_flash_func(scc_apply_gain)(int16_t raw)
{
    return ((int32_t)raw * SCC_GAIN_NUM) >> SCC_GAIN_SHIFT;
}

// Soft limiter for the SCC + PSG sum.  Both sources are scaled to fill the
// output range on their own, so summing them can exceed full scale.  Hard
// clamping that sum squares off sustained chords and is what the SCC "noise"
// reports come down to.  Below the threshold the signal is passed through
// untouched; above it the excess is compressed along an asymptote that
// approaches, but never reaches, full scale, so no clamp is needed.
#define AUDIO_LIMIT_THRESHOLD 26000
#define AUDIO_LIMIT_KNEE      12000

static inline int16_t __not_in_flash_func(soft_limit_i16)(int32_t sample)
{
    int32_t mag = (sample < 0) ? -sample : sample;
    if (mag <= AUDIO_LIMIT_THRESHOLD)
        return (int16_t)sample;

    int32_t over = mag - AUDIO_LIMIT_THRESHOLD;
    int32_t headroom = 32767 - AUDIO_LIMIT_THRESHOLD;
    int32_t limited = AUDIO_LIMIT_THRESHOLD + (headroom * over) / (over + AUDIO_LIMIT_KNEE);
    return (int16_t)((sample < 0) ? -limited : limited);
}
