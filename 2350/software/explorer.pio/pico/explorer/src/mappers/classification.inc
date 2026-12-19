// Mapper capabilities and audio mode resolution
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

typedef enum {
    AUDIO_MODE_NONE = 0,
    AUDIO_MODE_SCC,
    AUDIO_MODE_SCC_PLUS,
    AUDIO_MODE_SCC_EXTERNAL,
    AUDIO_MODE_SCC_PLUS_EXTERNAL,
    AUDIO_MODE_MEGARAM_SCC,
    AUDIO_MODE_MEGARAM_SCC_PLUS,
    AUDIO_MODE_DUAL_PSG,
    AUDIO_MODE_MSX_MUSIC,
    AUDIO_MODE_YM2151_SFG05,
    AUDIO_MODE_YM2151_SFG01,
    AUDIO_MODE_SN76489_FRANKY,
    AUDIO_MODE_OPL4_22K,
    AUDIO_MODE_MAKOTO_OPNA,
    AUDIO_MODE_MSX_AUDIO,
    AUDIO_MODE_MSX_STEREO,
    AUDIO_MODE_AUTO,
} audio_mode_t;

static const char *EXCLUDED_SD_FOLDERS[] = {
    "System Volume Information"
};
static const size_t EXCLUDED_SD_FOLDER_COUNT = sizeof(EXCLUDED_SD_FOLDERS) / sizeof(EXCLUDED_SD_FOLDERS[0]);

static void write_u32_le(uint8_t *ptr, uint32_t value);
static void write_u16_le(uint8_t *ptr, uint16_t value);
static void build_page_buffer(uint8_t page_index);
static void refresh_records_for_current_path(void);
static bool sd_prepare_card(void);
static bool sd_mount_card(void);
static void sd_unmount_card(void);
static void cancel_refresh_work(void);
static void process_cycle_sd_partition_request(void);
static void process_delete_sd_file_request(void);
static void process_detect_mapper_request(uint16_t filtered_index);
static void quiesce_mp3_core1_before_sd_work(void);

static bool is_system_mapper(uint8_t mapper) {
    return mapper == MAPPER_SUNRISE_USB ||
           mapper == MAPPER_SUNRISE_MAPPER_USB ||
           mapper == MAPPER_SUNRISE_SD ||
           mapper == MAPPER_SUNRISE_MAPPER_SD ||
           mapper == MAPPER_C2_SD ||
           mapper == MAPPER_C2_USB ||
           mapper == MAPPER_MEGARAM_SD ||
           mapper == MAPPER_MEGARAM_USB ||
           mapper == MAPPER_MEGARAM ||
           mapper == MAPPER_PICOAMP;
}

static bool is_sunrise_sd_mapper(uint8_t mapper) {
    return mapper == MAPPER_SUNRISE_SD || mapper == MAPPER_SUNRISE_MAPPER_SD ||
           mapper == MAPPER_C2_SD || mapper == MAPPER_MEGARAM_SD;
}

static bool is_megaram_mapper(uint8_t mapper) {
    return mapper == MAPPER_MEGARAM_SD || mapper == MAPPER_MEGARAM_USB || mapper == MAPPER_MEGARAM;
}

static bool mapper_supports_scc_audio(uint8_t mapper) {
    return mapper == 3u || mapper == 14u;
}

// .DSK entries boot through the Nextor Sunrise loaders, which provide the same
// cartridge audio profiles as the Sunrise SYSTEM entries: External SCC/SCC+
// (Sunrise SCC loader), MSX-MUSIC (Sunrise FM-PAC loader), YM2151/SFG (Sunrise
// SFG loader) and Dual PSG (the plain/mapper Nextor loops' system audio). The
// native SCC/SCC+ (game mapper) profiles do not apply. With the DSK MegaRAM
// option the Nextor MegaRAM loaders apply instead: MSX-MUSIC (Sunrise FM-PAC
// loader with MegaRAM) and MegaRAM SCC/SCC+ (Sunrise MegaRAM loader); the
// others have no MegaRAM variant.
static bool dsk_audio_mode_supported(audio_mode_t mode, bool megaram) {
    if (megaram)
        return mode == AUDIO_MODE_MSX_MUSIC || mode == AUDIO_MODE_MEGARAM_SCC ||
               mode == AUDIO_MODE_MEGARAM_SCC_PLUS;
    return mode == AUDIO_MODE_SCC_EXTERNAL || mode == AUDIO_MODE_SCC_PLUS_EXTERNAL ||
           mode == AUDIO_MODE_MSX_MUSIC || mode == AUDIO_MODE_DUAL_PSG ||
           mode == AUDIO_MODE_YM2151_SFG05 || mode == AUDIO_MODE_YM2151_SFG01 ||
           mode == AUDIO_MODE_SN76489_FRANKY || mode == AUDIO_MODE_MAKOTO_OPNA ||
           mode == AUDIO_MODE_OPL4_22K || mode == AUDIO_MODE_MSX_AUDIO || mode == AUDIO_MODE_MSX_STEREO ||
           mode == AUDIO_MODE_AUTO;
}

static bool opl4_game_mapper_supported(uint8_t mapper) {
    // Game ROMs served by external_scc_game_* (mapper 22, ASCII16-X FR, through
    // the shared FlashROM device).
    return (mapper >= 1u && mapper <= 9u) || mapper == 12u || mapper == 13u || mapper == 14u ||
           mapper == MAPPER_ASCII16X_FR;
}

// The OPL4 also runs next to the Nextor Sunrise loaders (with or without the
// 1 MB mapper) and the plain .DSK ones, which start it through
// system_audio_init_for_sunrise(). Carnivore2 and MegaRAM entries allocate
// mapper/C2/MegaRAM regions that leave no room for the 2 MB sample RAM at the
// top of the PSRAM, and PicoAmp has no path.
static bool opl4_mapper_supported(uint8_t mapper) {
    return opl4_game_mapper_supported(mapper) || mapper == MAPPER_DSK ||
           mapper == MAPPER_SUNRISE_USB || mapper == MAPPER_SUNRISE_MAPPER_USB ||
           mapper == MAPPER_SUNRISE_SD || mapper == MAPPER_SUNRISE_MAPPER_SD;
}

// The Makoto answers plain I/O ports, so besides the game ROMs it runs next to
// the Nextor/Sunrise and Carnivore2 loaders and the DSK ones, which start it
// through system_audio_init_for_sunrise(). MegaRAM and PicoAmp have no path.
static bool makoto_mapper_supported(uint8_t mapper) {
    return opl4_game_mapper_supported(mapper) || mapper == MAPPER_DSK ||
           mapper == MAPPER_SUNRISE_USB || mapper == MAPPER_SUNRISE_MAPPER_USB ||
           mapper == MAPPER_SUNRISE_SD || mapper == MAPPER_SUNRISE_MAPPER_SD ||
           mapper == MAPPER_C2_SD || mapper == MAPPER_C2_USB;
}

// The MSX-AUDIO needs only plain I/O ports and 256 KB of ADPCM RAM, so it runs
// wherever the Makoto does: the game ROMs, the Sunrise and Carnivore2 Nextor
// loaders and the DSK ones. MegaRAM and PicoAmp have no path. MSX-STEREO needs
// the same two things (its ports and the 256 KB) and no BIOS subslot, so the
// rule is the same: none of these restrictions came from the BIOS.
static bool msxaudio_mapper_supported(uint8_t mapper) {
    return makoto_mapper_supported(mapper);
}

static audio_mode_t resolve_audio_mode(uint8_t mapper, uint8_t requested_profile) {
    if (mapper == MAPPER_PICOAMP)
        return AUDIO_MODE_NONE;
    if (requested_profile == AUDIO_PROFILE_MSX_AUDIO)
        return msxaudio_mapper_supported(mapper) ? AUDIO_MODE_MSX_AUDIO : AUDIO_MODE_NONE;
    if (requested_profile == AUDIO_PROFILE_MSX_STEREO)
        return msxaudio_mapper_supported(mapper) ? AUDIO_MODE_MSX_STEREO : AUDIO_MODE_NONE;
    if (requested_profile == AUDIO_PROFILE_AUTO)
        return opl4_mapper_supported(mapper) ? AUDIO_MODE_AUTO : AUDIO_MODE_NONE;
    if (AUDIO_PROFILE_IS_OPL4(requested_profile))
        return opl4_mapper_supported(mapper) ? AUDIO_MODE_OPL4_22K : AUDIO_MODE_NONE;
    if (requested_profile == AUDIO_PROFILE_MAKOTO_OPNA)
        return makoto_mapper_supported(mapper) ? AUDIO_MODE_MAKOTO_OPNA : AUDIO_MODE_NONE;
    if (requested_profile == AUDIO_PROFILE_SN76489_FRANKY &&
        ((mapper > 0u && mapper <= MAPPER_C2_USB) || mapper == MAPPER_ASCII16X_FR || mapper == MAPPER_DSK))
        return AUDIO_MODE_SN76489_FRANKY;
    if (mapper == MAPPER_DSK) {
        if (requested_profile == AUDIO_PROFILE_MEGARAM_SCC_PLUS)
            return AUDIO_MODE_MEGARAM_SCC_PLUS;
        if (requested_profile == AUDIO_PROFILE_MEGARAM_SCC)
            return AUDIO_MODE_MEGARAM_SCC;
    }
    if (is_system_mapper(mapper)) {
        if (requested_profile == AUDIO_PROFILE_MSX_MUSIC && mapper != MAPPER_MEGARAM)
            return AUDIO_MODE_MSX_MUSIC;
        if (is_megaram_mapper(mapper)) {
            if (requested_profile == AUDIO_PROFILE_MEGARAM_SCC_PLUS)
                return AUDIO_MODE_MEGARAM_SCC_PLUS;
            if (requested_profile == AUDIO_PROFILE_MEGARAM_SCC)
                return AUDIO_MODE_MEGARAM_SCC;
            return AUDIO_MODE_NONE;
        }
        if (requested_profile == AUDIO_PROFILE_SCC_PLUS_EXTERNAL)
            return AUDIO_MODE_SCC_PLUS_EXTERNAL;
        if (requested_profile == AUDIO_PROFILE_SCC_EXTERNAL)
            return AUDIO_MODE_SCC_EXTERNAL;
        if (requested_profile == AUDIO_PROFILE_DUAL_PSG)
            return AUDIO_MODE_DUAL_PSG;
        if (requested_profile == AUDIO_PROFILE_YM2151_SFG05 || requested_profile == AUDIO_PROFILE_YM2151_SFG05_4MHZ)
            return AUDIO_MODE_YM2151_SFG05;
        if (requested_profile == AUDIO_PROFILE_YM2151_SFG01 || requested_profile == AUDIO_PROFILE_YM2151_SFG01_4MHZ)
            return AUDIO_MODE_YM2151_SFG01;
        return AUDIO_MODE_NONE;
    }
    if (requested_profile == AUDIO_PROFILE_SCC_PLUS_EXTERNAL) {
        return AUDIO_MODE_SCC_PLUS_EXTERNAL;
    }
    if (requested_profile == AUDIO_PROFILE_SCC_EXTERNAL) {
        return AUDIO_MODE_SCC_EXTERNAL;
    }
    if (requested_profile == AUDIO_PROFILE_YM2151_SFG05 || requested_profile == AUDIO_PROFILE_YM2151_SFG05_4MHZ) {
        return AUDIO_MODE_YM2151_SFG05;
    }
    if (requested_profile == AUDIO_PROFILE_YM2151_SFG01 || requested_profile == AUDIO_PROFILE_YM2151_SFG01_4MHZ) {
        return AUDIO_MODE_YM2151_SFG01;
    }
    if (requested_profile == AUDIO_PROFILE_MSX_MUSIC) {
        return AUDIO_MODE_MSX_MUSIC;
    }
    if (mapper_supports_scc_audio(mapper)) {
        if (requested_profile == AUDIO_PROFILE_SCC_PLUS) {
            return AUDIO_MODE_SCC_PLUS;
        }
        if (requested_profile == AUDIO_PROFILE_SCC) {
            return AUDIO_MODE_SCC;
        }
        return AUDIO_MODE_NONE;
    }
    if (requested_profile == AUDIO_PROFILE_DUAL_PSG) {
        return AUDIO_MODE_DUAL_PSG;
    }
    return AUDIO_MODE_NONE;
}
