// MP3 menu playback control
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void ensure_mp3_core1_started(void);

// Find an audio filtered index for auto-advance and manual skip.
// mode: MP3_PLAY_MODE_ALL = sequential wrap, MP3_PLAY_MODE_RANDOM = random pick.
static uint16_t find_mp3_filtered_index(uint16_t current, uint8_t mode, int direction) {
    if (total_record_count == 0) return 0xFFFF;

    if (mode == MP3_PLAY_MODE_RANDOM) {
        uint16_t mp3_count = 0;
        for (uint16_t i = 0; i < total_record_count; i++) {
            uint16_t ri = filtered_indices[i];
            if (ri < full_record_count && (records[ri].Mapper & MP3_FLAG))
                mp3_count++;
        }
        if (mp3_count == 0) return 0xFFFF;

        // Use microsecond timer as entropy for random pick
        uint16_t target = (uint16_t)(time_us_32() % mp3_count);
        uint16_t ord = 0;
        for (uint16_t i = 0; i < total_record_count; i++) {
            uint16_t ri = filtered_indices[i];
            if (ri < full_record_count && (records[ri].Mapper & MP3_FLAG)) {
                if (ord == target) return i;
                ord++;
            }
        }
        return 0xFFFF;
    }

    if (direction < 0) {
        uint16_t start = (current != 0xFFFF && current > 0) ? (uint16_t)(current - 1u) : (uint16_t)(total_record_count - 1u);
        for (uint16_t count = 0; count < total_record_count; count++) {
            uint16_t i = (uint16_t)((start + total_record_count - count) % total_record_count);
            uint16_t ri = filtered_indices[i];
            if (ri < full_record_count && (records[ri].Mapper & MP3_FLAG)) {
                return i;
            }
        }
        return 0xFFFF;
    }

    uint16_t start = (current != 0xFFFF && current + 1 < total_record_count) ? (uint16_t)(current + 1u) : 0;
    for (uint16_t count = 0; count < total_record_count; count++) {
        uint16_t i = (start + count) % total_record_count;
        uint16_t ri = filtered_indices[i];
        if (ri < full_record_count && (records[ri].Mapper & MP3_FLAG)) {
            return i;
        }
    }
    return 0xFFFF;
}

static bool mp3_play_filtered_index(uint16_t filtered_index) {
    if (filtered_index >= total_record_count) {
        return false;
    }
    uint16_t record_index = filtered_indices[filtered_index];
    if (record_index >= full_record_count || !(records[record_index].Mapper & MP3_FLAG) || sd_path_offsets[record_index] == 0xFFFF) {
        return false;
    }
    const char *path = sd_path_buffer + sd_path_offsets[record_index];
    printf("MP3: play filtered=%u path=%s\n", (unsigned)filtered_index, path);
    ensure_mp3_core1_started();
    mp3_select_file(path, (uint32_t)records[record_index].Size);
    mp3_send_cmd(MP3_CMD_PLAY);
    mp3_playing_filtered_index = filtered_index;
    mp3_selected_index = filtered_index;
    return true;
}

// Lazy non-blocking launch of Core 1 + MP3 stack. Called from
// core1_bg_work() the first time the MSX dispatches an MP3 command.
// We deliberately do NOT spin Core 0 waiting for Core 1 to finish
// mp3_init() â€” Core 0 is servicing the MSX PIO bus and any block
// here freezes the cartridge. The cross-core command queue is a
// small ring buffer so SELECT and PLAY (issued ~10 ms apart) both
// fit while Core 1 is still initialising.
static bool mp3_core1_started = false;

static void hold_msx_wait(void) {
    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);
}

static void ensure_mp3_core1_started(void) {
#if EXPLORER_MP3_DISABLED
    // MP3 player disabled: never launch Core 1 from the menu, so the
    // SD card stays single-owner on Core 0 with no risk of cross-core
    // FatFS / I2S / DMA contention.
    return;
#else
    if (mp3_core1_started) return;
    // Keep MP3 stream buffering out of SRAM so MSX-MUSIC can allocate its OPLL state later.
    psram_prepare_mp3_buffer();
    // If a prior File Hunter operation (or ROM launch) quiesced the audio core
    // and handed off the live I2S pool, re-adopt it so the relaunched core
    // reuses the pico_audio_i2s pipeline instead of re-running audio_i2s_setup()
    // (which leaks PIO/IRQ-handler slots on the vendored singleton and is
    // unreliable as a re-setup). claim_rom_audio_handoff_pool() also re-arms the
    // I2S DMA. ROM-launch paths consume the pool themselves before calling here,
    // so this is a no-op for them.
    {
        struct audio_buffer_pool *handoff = claim_rom_audio_handoff_pool();
        if (handoff)
            mp3_adopt_i2s_audio_pool(handoff);
    }
    mp3_core1_started = true;
    multicore_launch_core1(mp3_core1_loop);
#endif
}
