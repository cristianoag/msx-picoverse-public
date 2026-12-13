// Core 1 handoff and background work
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void shutdown_mp3_core1_before_rom_launch(void) {
#if EXPLORER_MP3_DISABLED
    return;
#else
    debug_trace("DBG shutdown_mp3 enter started=%u", mp3_core1_started ? 1u : 0u);
    if (!mp3_core1_started) {
        return;
    }

    debug_trace("DBG shutdown_mp3 request");
    mp3_request_shutdown();
    uint32_t deadline = time_us_32() + 2000000u;
    while (!mp3_core1_has_stopped() && (int32_t)(deadline - time_us_32()) > 0) {
        sleep_us(200);
    }

    debug_trace("DBG shutdown_mp3 stopped=%u", mp3_core1_has_stopped() ? 1u : 0u);
    if (!mp3_core1_has_stopped()) {
        debug_trace("DBG shutdown_mp3 reset/deinit");
        multicore_reset_core1();
        mp3_deinit();
    } else {
        debug_trace("DBG shutdown_mp3 take pool");
        rom_audio_handoff_pool = mp3_take_i2s_audio_pool();
        multicore_reset_core1();
    }
    mp3_core1_started = false;
    debug_trace("DBG shutdown_mp3 done pool=%p", (void *)rom_audio_handoff_pool);
#endif
}

static void force_mp3_core1_handoff_before_rom_launch(void) {
#if EXPLORER_MP3_DISABLED
    return;
#else
    debug_trace("DBG force_mp3 enter started=%u", mp3_core1_started ? 1u : 0u);
    if (!mp3_core1_started) {
        return;
    }

    debug_trace("DBG force_mp3 reset core1");
    multicore_reset_core1();
    debug_trace("DBG force_mp3 take pool");
    rom_audio_handoff_pool = mp3_force_i2s_handoff_from_core0();
    mp3_core1_started = false;
    debug_trace("DBG force_mp3 done pool=%p", (void *)rom_audio_handoff_pool);
#endif
}

static void quiesce_mp3_core1_before_sd_work(void) {
#if EXPLORER_MP3_DISABLED
    return;
#else
    if (!mp3_core1_started) {
        return;
    }

    mp3_pending_cmd = 0;
    mp3_pending_select = false;
    shutdown_mp3_core1_before_rom_launch();
#endif
}

// Background work pump. Runs on Core 0 from the menu loop idle branch
// (no PIO traffic from the MSX). Single-core ownership of the SD card
// avoids FatFS reentrancy issues and removes the freeze observed when
// folder navigation raced with MP3 work on Core 1.
static void core1_bg_work(void) {
    if (flash_job_state != FLASH_JOB_IDLE) {
        flash_job_background_work();
        return;
    }

    // Bridge MP3 commands queued by handle_menu_write_explorer() to the
    // mp3.c command queue. Lazy-launch Core 1 the first time an MP3
    // command actually arrives.
    if (mp3_pending_select) {
        uint16_t pending_index = mp3_pending_index;
        mp3_pending_select = false;
        if (pending_index < total_record_count) {
            uint16_t record_index = filtered_indices[pending_index];
            if (record_index < full_record_count) {
                ROMRecord const *rec = &records[record_index];
                if ((rec->Mapper & MP3_FLAG) && (sd_path_offsets[record_index] != 0xFFFF)) {
                    const char *path = sd_path_buffer + sd_path_offsets[record_index];
                    printf("MP3: select path=%s size=%lu\n", path, (unsigned long)rec->Size);
                    ensure_mp3_core1_started();
                    mp3_select_file(path, (uint32_t)rec->Size);
                    mp3_playing_filtered_index = pending_index;
                } else {
                    printf("MP3: select ignored (not audio or no path)\n");
                }
            } else {
                printf("MP3: select index out of range\n");
            }
        } else {
            printf("MP3: select index invalid (total=%u)\n", (unsigned int)total_record_count);
        }
    }
    if (mp3_pending_cmd != 0) {
        uint8_t cmd = mp3_pending_cmd;
        mp3_pending_cmd = 0;
        if (cmd == MP3_CMD_NEXT || cmd == MP3_CMD_PREVIOUS) {
            uint16_t next = find_mp3_filtered_index(mp3_playing_filtered_index, mp3_play_mode,
                                                    (cmd == MP3_CMD_PREVIOUS) ? -1 : 1);
            if (next != 0xFFFF) {
                (void)mp3_play_filtered_index(next);
            }
        } else if (mp3_core1_started || cmd == MP3_CMD_PLAY) {
            ensure_mp3_core1_started();
            mp3_send_cmd(cmd);
        }
    }

    // Auto-advance: when current track ends and mode is ALL or RANDOM,
    // automatically select and play the next track.
    if (mp3_play_mode != MP3_PLAY_MODE_SINGLE) {
        uint8_t st = mp3_get_status();
        if ((st & MP3_STATUS_EOF) && !(st & MP3_STATUS_PLAYING)) {
            uint16_t next = find_mp3_filtered_index(mp3_playing_filtered_index, mp3_play_mode, 1);
            if (next != 0xFFFF) {
                uint16_t ri = filtered_indices[next];
                const char *path = sd_path_buffer + sd_path_offsets[ri];
                printf("MP3: auto-advance to index %u path=%s\n", (unsigned)next, path);
                mp3_auto_play(path, (uint32_t)records[ri].Size);
                mp3_playing_filtered_index = next;
                mp3_selected_index = next;
            }
        }
    }

    // Defer SD-heavy work while MP3 is actively playing to avoid
    // SPI bus contention between directory reads and MP3 file reads.
    if (mp3_get_status() & MP3_STATUS_PLAYING) {
        return;
    }

    // Chunked directory refresh â€” process one chunk then yield
    if (refresh_state != REFRESH_IDLE) {
        bool done = refresh_records_chunked();
        if (done) {
            refresh_in_progress = false;
            ctrl_cmd_state = 0;
        }
        return;
    }

    if (refresh_requested) {
        refresh_requested = false;
        refresh_in_progress = true;
        refresh_state = REFRESH_INIT;
        return;
    }

    if (detect_mapper_pending && !refresh_in_progress) {
        uint16_t pending_index = detect_mapper_index;
        detect_mapper_pending = false;
        process_detect_mapper_request(pending_index);
    }
}
