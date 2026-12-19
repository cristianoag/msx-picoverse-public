// SYSTEM audio profile dispatch
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static system_audio_profile_t system_audio_resolve_profile(void)
{
    if (ctrl_audio_selection == AUDIO_PROFILE_AUTO)
        return SYSTEM_AUDIO_PROFILE_AUTO;
    if (sn_audio_selected())
        return SYSTEM_AUDIO_PROFILE_DUAL_PSG;
    if (ctrl_audio_selection == AUDIO_PROFILE_MAKOTO_OPNA)
        return SYSTEM_AUDIO_PROFILE_MAKOTO;
    if (AUDIO_PROFILE_IS_OPL4(ctrl_audio_selection))
        return SYSTEM_AUDIO_PROFILE_OPL4;
    if (ctrl_audio_selection == AUDIO_PROFILE_MSX_AUDIO)
        return SYSTEM_AUDIO_PROFILE_MSX_AUDIO;
    if (ctrl_audio_selection == AUDIO_PROFILE_MSX_STEREO)
        return SYSTEM_AUDIO_PROFILE_MSX_STEREO;
    if (ctrl_audio_selection == AUDIO_PROFILE_MSX_MUSIC)
        return SYSTEM_AUDIO_PROFILE_MSX_MUSIC;
    if (ctrl_audio_selection == AUDIO_PROFILE_DUAL_PSG)
        return SYSTEM_AUDIO_PROFILE_DUAL_PSG;
    if (ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG05 || ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG05_4MHZ)
        return SYSTEM_AUDIO_PROFILE_YM2151_SFG05;
    if (ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG01 || ctrl_audio_selection == AUDIO_PROFILE_YM2151_SFG01_4MHZ)
        return SYSTEM_AUDIO_PROFILE_YM2151_SFG01;
    if (ctrl_audio_selection == AUDIO_PROFILE_SCC_EXTERNAL)
        return SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL;
    if (ctrl_audio_selection == AUDIO_PROFILE_SCC_PLUS_EXTERNAL)
        return SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL;
    if (ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC)
        return SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL;
    if (ctrl_audio_selection == AUDIO_PROFILE_MEGARAM_SCC_PLUS)
        return SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL;
    if (ctrl_psg_emulation != 0u)
        return SYSTEM_AUDIO_PROFILE_MAIN_PSG;
    return SYSTEM_AUDIO_PROFILE_NONE;
}

// Shared Core 1 yields to the storage backend between these render slices.
#define MSX_MUSIC_SHARED_SLICE_SAMPLES 16u
#define MSX_MUSIC_SHARED_IO_BUDGET 16u
static bool msx_music_shared_audio = false;

// One-shot setup of the audio profile: kept out of line, since it is called from
// every Nextor loader (all in SRAM) and each inlined copy carries the whole switch.
static void __attribute__((noinline)) system_audio_init_for_sunrise(bool service_io_on_core1)
{
    system_audio_profile_t profile = system_audio_resolve_profile();
    switch (profile)
    {
    case SYSTEM_AUDIO_PROFILE_AUTO:
        auto_audio_init();
        break;
    case SYSTEM_AUDIO_PROFILE_MSX_MUSIC:
        msx_music_shared_audio = true;
        msx_music_core1_services_io = service_io_on_core1;
        msx_music_init();
        if (ctrl_psg_emulation != 0u)
        {
            // Use the same high-quality PSG renderer as every other profile.
            // The fast renderer point-samples the ~1.79 MHz PSG once per output
            // sample and disables emu2149's Nyquist guard (`freq_limit = 0`),
            // which aliases badly - measured at 3.4% non-harmonic energy at
            // 1.7 kHz rising to 18.9% at 14 kHz, against 1.2% and 7.2% here.
            // Noise-based effects, which is what the reported ROM plays, are
            // the worst case and cannot be helped by the Nyquist guard at all.
            main_psg_init(PSG_QUALITY_HIGH);
            // The mixer runs at the YM2413's native rate, so the mirrored PSG
            // has to render at that rate too or every PSG note is transposed.
            PSG_setRate(&main_psg_instance, MSX_MUSIC_SAMPLE_RATE);
            main_psg_core1_services_io = service_io_on_core1;
        }
        msx_music_audio_init();
        break;
    case SYSTEM_AUDIO_PROFILE_DUAL_PSG:
        dual_psg_audio_init_for_system(service_io_on_core1);
        if (sn_audio_selected() && !dual_psg_audio_pool)
            panic("SN76489: cannot allocate audio");
        break;
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG05:
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG01:
        ym2151_init(profile == SYSTEM_AUDIO_PROFILE_YM2151_SFG01 ? YM2151_SFG01 : YM2151_SFG05);
        if (ctrl_psg_emulation != 0u)
        {
            main_psg_init(PSG_QUALITY_HIGH);
            main_psg_core1_services_io = service_io_on_core1;
        }
        ym2151_audio_init();
        break;
    case SYSTEM_AUDIO_PROFILE_MAKOTO:
        // Only the OPNA is served: its SSG replaces the PSG mirror.
        makoto_init(service_io_on_core1);
        ym2151_audio_init();
        break;
    case SYSTEM_AUDIO_PROFILE_OPL4:
        // No PSG mirror (forced off at launch). If the chip cannot be built the
        // profile stays inactive and the I/O bus untouched: the entry runs silent.
        if (!opl4_start(service_io_on_core1))
            profile = SYSTEM_AUDIO_PROFILE_NONE;
        break;
    case SYSTEM_AUDIO_PROFILE_MSX_AUDIO:
        // Same rule: no PSG mirror, and a failed start leaves the bus untouched.
        if (!msxaudio_start(service_io_on_core1))
            profile = SYSTEM_AUDIO_PROFILE_NONE;
        break;
    case SYSTEM_AUDIO_PROFILE_MSX_STEREO:
        // Same rule: no PSG mirror, and a failed start leaves the bus untouched.
        if (!msxstereo_start(service_io_on_core1))
            profile = SYSTEM_AUDIO_PROFILE_NONE;
        break;
    case SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL:
    case SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL:
        scc_audio_init_for_type(profile == SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL ? SCC_ENHANCED : SCC_STANDARD);
        if (ctrl_psg_emulation != 0u)
        {
            main_psg_init(PSG_QUALITY_HIGH);
            main_psg_core1_services_io = service_io_on_core1;
        }
        i2s_audio_init_scc();
        break;
    case SYSTEM_AUDIO_PROFILE_MAIN_PSG:
        main_psg_audio_init_for_system(service_io_on_core1);
        break;
    default:
        break;
    }
    __dmb();
    system_audio_profile = profile;
}

static inline bool __not_in_flash_func(system_audio_handle_io_write)(uint8_t port, uint8_t data)
{
    switch (system_audio_profile)
    {
    case SYSTEM_AUDIO_PROFILE_MSX_MUSIC:
        if (main_psg_handle_io_write(port, data))
            return true;
        if (port == MSX_MUSIC_PORT_REG || port == MSX_MUSIC_PORT_DATA)
        {
            atrace_note_opll_write(port, port == MSX_MUSIC_PORT_DATA, data);
            msx_music_write_io(port, data);
            return true;
        }
        return false;
    case SYSTEM_AUDIO_PROFILE_DUAL_PSG:
        if (main_psg_handle_io_write(port, data))
            return true;
        return dual_psg_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_MAIN_PSG:
        return main_psg_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_MAKOTO:
        return makoto_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_OPL4:
        return opl4_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_MSX_AUDIO:
        return msxaudio_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_MSX_STEREO:
        return msxstereo_handle_io_write(port, data);
    case SYSTEM_AUDIO_PROFILE_AUTO:
        return auto_audio_write(port, data);
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG05:
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG01:
    case SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL:
    case SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL:
        return main_psg_handle_io_write(port, data);
    default:
        return false;
    }
}

static bool __no_inline_not_in_flash_func(system_audio_handle_io_read)(uint8_t port, uint8_t *data)
{
    if (system_audio_profile == SYSTEM_AUDIO_PROFILE_MAKOTO)
        return makoto_handle_io_read(port, data);
    if (system_audio_profile == SYSTEM_AUDIO_PROFILE_OPL4)
        return opl4_handle_io_read(port, data);
    if (system_audio_profile == SYSTEM_AUDIO_PROFILE_MSX_AUDIO)
        return msxaudio_handle_io_read(port, data);
    if (system_audio_profile == SYSTEM_AUDIO_PROFILE_MSX_STEREO)
        return msxstereo_handle_io_read(port, data);
    if (system_audio_profile == SYSTEM_AUDIO_PROFILE_AUTO)
        return auto_audio_read(port, data);
    return sn_handle_io_read(port, data);
}

static inline void __not_in_flash_func(system_audio_service_core1)(void)
{
    switch (system_audio_profile)
    {
    case SYSTEM_AUDIO_PROFILE_MSX_MUSIC:
        msx_music_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_DUAL_PSG:
        dual_psg_service_io();
        dual_psg_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_MAIN_PSG:
        main_psg_service_io();
        main_psg_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG05:
    case SYSTEM_AUDIO_PROFILE_YM2151_SFG01:
        // service_psg_io drains the primary-PSG ring core0 queued in mapper mode
        // (no-op when PSG Mirror is off), keeping mirrored PSG audio alive.
        ym2151_audio_service_buffer(true);
        break;
    case SYSTEM_AUDIO_PROFILE_MAKOTO:
        makoto_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_OPL4:
        opl4_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_MSX_AUDIO:
        msxaudio_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_MSX_STEREO:
        msxstereo_audio_service_buffer();
        break;
    case SYSTEM_AUDIO_PROFILE_AUTO:
        __dmb(); // Pair with publication after the chip queues are prepared.
        auto_audio_service();
        break;
    case SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL:
    case SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL:
        main_psg_service_io();
        scc_audio_service_buffer();
        break;
    default:
        break;
    }
}
