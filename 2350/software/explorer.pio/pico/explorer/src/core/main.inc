// Firmware entry point
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// Main function running on core 0
int __no_inline_not_in_flash_func(main)()
{
    flash_rom = (const uint8_t *)(((uintptr_t)__flash_binary_end + FLASH_PAYLOAD_ALIGN - 1u) &
                                  ~(uintptr_t)(FLASH_PAYLOAD_ALIGN - 1u));
    rom_data = flash_rom;
    qmi_hw->m[0].timing = EXPLORER_QMI_M0_BASE_TIMING; // Set the QMI timing for the MSX bus
    set_sys_clock_khz(EXPLORER_CLOCK_BASE_KHZ, true);  // 210 MHz; the OPL4 profile raises it at launch

    stdio_init_all();     // Initialize stdio
    init_pico_chip_id();
#if EXPLORER_AUDIO_TRACE
    atrace_init();
    atrace_set_state_cb(audio_trace_dump_state);
    atrace_set_opll_state_cb(audio_trace_dump_opll_state);
#endif
    setup_gpio();     // Initialize GPIO

    while (true) {
    int rom_index = loadrom_msx_menu(0x0000); //load the first 32KB ROM into the MSX (The MSX PICOVERSE MENU)

    if ((uint16_t)rom_index == ROM_SELECT_WIFI_CONFIG) {
        active_rom_size = WIFI_CONFIG_ROM_SIZE;
        rom_data = flash_rom;
        rom_data_in_ram = false;
        loadrom_wifi_config_setup(WIFI_CONFIG_FLASH_OFFSET);
        continue;
    }

    ROMRecord const *selected = &records[rom_index];
    active_rom_size = selected->Size;

    uint8_t mapper = mapper_code_from_record_byte(selected->Mapper);
    if (mapper == MAPPER_PICOAMP) {
        uint32_t offset = selected->Offset;
        shutdown_mp3_core1_before_rom_launch();
        cancel_refresh_work();
        sd_unmount_card();
        loadrom_picoamp(offset, ctrl_wifi_support != 0u);
    }
    audio_mode_t audio_mode = resolve_audio_mode(mapper, ctrl_audio_selection);
    fr_rom_name = selected->Name;
    fr_arena_busy = false;
    fr_arena_cache_slots = 0;
    if (ctrl_audio_selection == AUDIO_PROFILE_AUTO && audio_mode == AUDIO_MODE_NONE)
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    if (sn_audio_selected() && audio_mode == AUDIO_MODE_NONE) {
        printf("SN76489: unsupported mapper %u\n", mapper);
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    if (ctrl_audio_selection == AUDIO_PROFILE_MAKOTO_OPNA && audio_mode == AUDIO_MODE_NONE) {
        printf("Makoto: unsupported mapper %u\n", mapper);
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    if (AUDIO_PROFILE_IS_OPL4(ctrl_audio_selection) && audio_mode == AUDIO_MODE_NONE) {
        printf("OPL4: unsupported mapper %u\n", mapper);
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    if (ctrl_audio_selection == AUDIO_PROFILE_MSX_AUDIO && audio_mode == AUDIO_MODE_NONE) {
        printf("MSX-AUDIO: unsupported mapper %u\n", mapper);
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    if (ctrl_audio_selection == AUDIO_PROFILE_MSX_STEREO && audio_mode == AUDIO_MODE_NONE) {
        printf("MSX-STEREO: unsupported mapper %u\n", mapper);
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
    }
    // Standalone MegaRAM (no Nextor) has no PSG Mirror path. Every Nextor
    // variant, mapper ones included, forwards mirrored PSG writes to Core 1
    // through the lock-free ring, so mapper writes are never stalled.
    if (mapper == MAPPER_MEGARAM) {
        ctrl_psg_emulation = 0;
    }
    // Audio emulation and WiFi cannot share this cartridge reliably, so WiFi
    // wins whenever both are selected on a SYSTEM ROM. Three independent
    // mechanisms make the ESP-01 UART lose bytes once an audio profile is live,
    // and the failures are machine-dependent, which is why only some testers
    // see them:
    //   1. pico_audio_i2s enables its DMA IRQ on Core 0, the same core that
    //      owns the UART1 RX IRQ, and at the same default NVIC priority. A
    //      same-priority handler cannot be preempted, so every audio buffer
    //      interrupt masks RX service; the 32-byte hardware FIFO only covers
    //      ~370 us at 859372 baud. (The RX IRQ priority is now raised, which
    //      helps, but does not remove the contention.)
    //   2. The audio emulators (emu2413, emu2212, ymfm) run from flash XIP on
    //      Core 1 while Core 0 drives PSRAM through the same QMI. That is the
    //      dual-chip-select hazard fh_quiesce_audio_for_qmi() already halts the
    //      audio core for on the File Hunter path - which is exactly why File
    //      Hunter downloads are reliable and Nextor WiFi was not.
    //   3. The audio profiles bring up the I/O bus state machines, so Core 0
    //      services MSX I/O traffic between draining memory writes and
    //      answering reads, widening the window in which the 8-entry PIO write
    //      FIFO can drop a bank or subslot register write.
    if (ctrl_wifi_support != 0u && is_system_mapper(mapper)) {
        audio_mode = AUDIO_MODE_NONE;
        ctrl_audio_selection = AUDIO_PROFILE_NONE;
        ctrl_psg_emulation = 0;
    }
    // A .DSK boots through a Nextor Sunrise loader and takes the same cartridge
    // audio profiles as a Sunrise SYSTEM entry (see dsk_audio_mode_supported);
    // the WiFi BIOS is not offered. For DSK entries CTRL_WIFI_SUPPORT carries
    // the "1MB Mapper" memory choice instead, and CTRL_MEGARAM the "Megaram" one.
    bool is_dsk = is_dsk_record(selected);
    bool dsk_mapper = is_dsk && ctrl_wifi_support != 0u;
    bool dsk_megaram = is_dsk && ctrl_megaram != 0u;
    if (is_dsk) {
        if (!dsk_audio_mode_supported(audio_mode, dsk_megaram)) {
            audio_mode = AUDIO_MODE_NONE;
            ctrl_audio_selection = AUDIO_PROFILE_NONE;
        }
        ctrl_wifi_support = 0;
    }
    debug_trace("DBG launch rom=%d mapper=%u audio=%u mp3_started=%u", rom_index, mapper, (unsigned)audio_mode, mp3_core1_started ? 1u : 0u);
    if (audio_mode == AUDIO_MODE_MSX_MUSIC) {
        force_mp3_core1_handoff_before_rom_launch();
    } else {
        shutdown_mp3_core1_before_rom_launch();
    }
    debug_trace("DBG launch hold wait");
    hold_msx_wait();

    uint32_t rom_offset = selected->Offset;
    rom_data = flash_rom;
    rom_data_in_ram = false;

    bool is_sd_rom = (selected->Mapper & SOURCE_SD_FLAG) != 0;
    if (is_sd_rom) {
        debug_trace("DBG launch load sd");
        if (!load_rom_from_sd((uint16_t)rom_index, (uint32_t)selected->Size, is_dsk ? DSK_HEADER_BYTES : 0u)) {
            printf("Debug: Failed to load ROM from SD card\n");
            while (true) { tight_loop_contents(); }
        }
        rom_data = sd_rom_region.ptr;
        rom_data_in_ram = true;
        rom_offset = 0;
        debug_trace("DBG launch sd loaded hold wait");
        hold_msx_wait();
    }

    if (is_dsk) {
        // The image stays staged in PSRAM as the IDE disk; the ROM actually
        // served to the MSX is the hidden Nextor kernel in flash. A file made
        // of several joined disks gets the generated emulation header in the
        // two sectors reserved in front of it, so the PSRAM region is laid out
        // exactly as the device Nextor sees.
        static sunrise_dsk_extent_t dsk_extents[SUNRISE_DSK_MAX_EXTENTS];
        uint16_t disk_sectors[SUNRISE_DSK_MAX_DISKS];
        uint32_t file_sectors = (uint32_t)selected->Size / SUNRISE_DSK_SECTOR_SIZE;
        uint8_t *file = sd_rom_region.ptr + DSK_HEADER_BYTES;
        uint8_t disk_count = sunrise_dsk_split_disks(file, file_sectors, disk_sectors, SUNRISE_DSK_MAX_DISKS);
        uint8_t extent_count = dsk_build_write_map((uint16_t)rom_index, (uint32_t)selected->Size, dsk_extents);
        if (disk_count >= 2u) {
            sunrise_dsk_build_emulation_header(sd_rom_region.ptr, disk_sectors, disk_count);
            sunrise_dsk_attach_image(sd_rom_region.ptr, SUNRISE_DSK_HEADER_SECTORS + file_sectors,
                                     SUNRISE_DSK_HEADER_SECTORS, dsk_extents, extent_count);
        } else {
            sunrise_dsk_attach_image(file, file_sectors, 0u, dsk_extents, extent_count);
        }
        printf("DSK: %lu sectors, %u disk(s), %s (%u extents)\n",
               (unsigned long)file_sectors, (unsigned)disk_count,
               extent_count ? "write-through" : "read-only", (unsigned)extent_count);
        rom_data = flash_rom;
        rom_data_in_ram = false;
        rom_offset = NEXTOR_DSK_FLASH_OFFSET;
        active_rom_size = NEXTOR_DSK_ROM_SIZE;
        hold_msx_wait();
    }

    // Cache the leading window into rom_sram for both flash- and PSRAM-resident
    // ROMs (SD ROMs are staged to PSRAM, so caching them into SRAM mirrors the
    // flash path and keeps the mapper hot loop fast).
    bool cache_enable = true;
    bool scc_audio = (audio_mode == AUDIO_MODE_SCC || audio_mode == AUDIO_MODE_SCC_PLUS ||
                      audio_mode == AUDIO_MODE_SCC_EXTERNAL || audio_mode == AUDIO_MODE_SCC_PLUS_EXTERNAL ||
                      audio_mode == AUDIO_MODE_MEGARAM_SCC || audio_mode == AUDIO_MODE_MEGARAM_SCC_PLUS);
    bool external_scc_audio = (audio_mode == AUDIO_MODE_SCC_EXTERNAL || audio_mode == AUDIO_MODE_SCC_PLUS_EXTERNAL);
    bool sfg_audio = (audio_mode == AUDIO_MODE_YM2151_SFG05 || audio_mode == AUDIO_MODE_YM2151_SFG01);
    bool opl4_audio = (audio_mode == AUDIO_MODE_OPL4_22K);
    bool makoto_audio = (audio_mode == AUDIO_MODE_MAKOTO_OPNA);
    bool msxaudio_audio = (audio_mode == AUDIO_MODE_MSX_AUDIO);
    bool auto_audio = (audio_mode == AUDIO_MODE_AUTO);
    bool msxstereo_audio = (audio_mode == AUDIO_MODE_MSX_STEREO);
    // The OPL4, Makoto, MSX-AUDIO and MSX-STEREO profiles spend Core 1 on their
    // chips alone: no PSG mirror (the OPNA has its own SSG).
    if (opl4_audio || makoto_audio || msxaudio_audio || msxstereo_audio || auto_audio)
        ctrl_psg_emulation = 0;
    // Only the OVERCLOCK OPL4 profile needs the 300 MHz clock (the plain YMF278B
    // OPL4 runs at 210 MHz). It is raised here, with the MSX held in /WAIT and
    // Core 1 stopped, before the PSRAM is brought up (or re-timed when a microSD
    // ROM already did).
    if (opl4_audio && ctrl_audio_selection == AUDIO_PROFILE_OPL4_22K)
        explorer_set_clock(true);
    // Make sure the PSRAM is up before any loader starts Core 1: the Makoto's,
    // MSX-AUDIO's and MSX-STEREO's ADPCM-B RAM and the OPL4 sample RAM live there.
    if (makoto_audio || opl4_audio || msxaudio_audio || msxstereo_audio || auto_audio)
        (void)psram_bring_up_once();
    bool cartridge_audio = scc_audio || sfg_audio || opl4_audio || makoto_audio || msxaudio_audio ||
                           msxstereo_audio || auto_audio ||
                           audio_mode == AUDIO_MODE_DUAL_PSG ||
                           audio_mode == AUDIO_MODE_MSX_MUSIC || sn_audio_selected();
    bool psg_emulation = (ctrl_psg_emulation != 0u);
    bool system_mapper = is_system_mapper(mapper) || is_dsk;
    // The SFG and MSX-AUDIO profiles both put their BIOS in an expanded subslot
    // next to the Nextor kernel (the C2 path picks it from the audio profile).
    // AUTO uses the same expanded slot for registers only.
    bool sfg_slot = sfg_audio || msxaudio_audio || auto_audio;
    msxaudio_bios_slot = msxaudio_audio;
    // DSKs apply frequency through the hidden Nextor kernel's INIT; other
    // system entries keep their frequency untouched. CPU speed is injected into
    // every cached cartridge image, system entries included.
    vdp_freq_launch = (!system_mapper || is_dsk) ? ctrl_vdp_frequency : VDP_FREQ_DEFAULT;
    cpu_mode_launch = ctrl_cpu_mode;
    bool wavegame_detected = wavegame_assets_detected_for_record((uint16_t)rom_index);
    wavegame_prepare_for_rom((uint16_t)rom_index,
        is_sd_rom && wavegame_detected && !system_mapper && audio_mode == AUDIO_MODE_NONE);
    if (!wavegame_active && (cartridge_audio || psg_emulation))
        prepare_rom_audio_handoff_pool();
    if (wavegame_active) {
        if (mapper == MAPPER_DETECT_ASCII8)
            patch_outrun_wavegame(sd_rom_region.ptr, active_rom_size);
        // The I/O read responder is needed for the WaveGame V2 handshake and
        // status reads on port 0x92 (it also brings up the write captor).
        msx_pio_io_bus_init();
    }
    if (psg_emulation && !system_mapper) {
        if (wavegame_active && audio_mode == AUDIO_MODE_NONE) {
            main_psg_init_with_io(PSG_QUALITY_HIGH, false);
            main_psg_core1_services_io = false;
            wavegame_psg_mirror_active = true;
            mp3_wavegame_set_psg_callbacks(wavegame_psg_calc_sample, wavegame_psg_set_sample_rate);
            printf("WAVEGAME: PSG mirror active\n");
        } else {
            // Every profile now mirrors the PSG at full quality. MSX-MUSIC used
            // to be the sole exception, on the fast renderer, which is where the
            // aliasing noise reported against the FMPAC profile came from.
            main_psg_init(PSG_QUALITY_HIGH);
            if (audio_mode == AUDIO_MODE_MSX_MUSIC) {
                // MSX-MUSIC mixes at the YM2413's native rate, so the mirrored
                // PSG must render at that rate or every PSG note is transposed.
                PSG_setRate(&main_psg_instance, MSX_MUSIC_SAMPLE_RATE);
            }
        }
    }
    if ((audio_mode == AUDIO_MODE_DUAL_PSG || audio_mode == AUDIO_MODE_SN76489_FRANKY) && !system_mapper) {
        start_dual_psg_audio();
    } else if (audio_mode == AUDIO_MODE_MSX_MUSIC) {
        start_msx_music_audio();
    } else if (psg_emulation && !cartridge_audio && !system_mapper && !wavegame_active) {
        start_main_psg_audio(true);
    }

    // Pre-start the WAVEGAME audio Core 1 here, during launch setup while
    // /WAIT is held, instead of lazily from inside the ROM bus-serving loop.
    // The intro's first OUT (0x92) write would otherwise trigger the blocking
    // multicore_launch_core1() + PSRAM buffer prep on Core 0 in the middle of a
    // bus cycle, starving MSX bus servicing long enough to hang the Z80. The
    // stall window depends on where the Z80 is when Core 0 blocks, which is why
    // the hang is intermittent and why warming the MP3 core up earlier (e.g. by
    // playing an MP3/WAV first) made it appear to work. Pre-warming here makes
    // the in-loop 0x92 handler a cheap, non-blocking command enqueue, matching
    // how every other audio profile launches Core 1 before its serving loop.
    if (wavegame_active) {
        // If a menu MP3/WAV played before this launch, shutdown_mp3_core1_*
        // handed its live I2S pool to rom_audio_handoff_pool. Reuse that pool
        // (and re-enable the DMA IRQ via the set_enabled toggle) so the
        // relaunched WAVEGAME audio core keeps the pico_audio_i2s pipeline
        // alive instead of re-initialising the singleton (which would leave the
        // WAVEGAME WAVs silent). On a cold launch the pool is NULL and the core
        // initialises I2S fresh as usual.
        struct audio_buffer_pool *wavegame_pool = claim_rom_audio_handoff_pool();
        if (wavegame_pool) {
            mp3_adopt_i2s_audio_pool(wavegame_pool);
        }
        ensure_mp3_core1_started();
    }

    bool wifi_support = (ctrl_wifi_support != 0u) && is_system_mapper(mapper);

    if (audio_mode == AUDIO_MODE_MSX_MUSIC && !system_mapper) {
        debug_trace("DBG launch load fmpac");
        loadrom_fmpac(rom_offset, cache_enable, mapper);
        continue;
    }

    if ((audio_mode == AUDIO_MODE_SCC_EXTERNAL || audio_mode == AUDIO_MODE_SCC_PLUS_EXTERNAL) && !system_mapper) {
        debug_trace("DBG launch load external scc");
        loadrom_external_scc(rom_offset, cache_enable, mapper, audio_mode == AUDIO_MODE_SCC_PLUS_EXTERNAL ? SCC_ENHANCED : SCC_STANDARD);
        continue;
    }

    if (sfg_audio && !system_mapper) {
        debug_trace("DBG launch load external sfg");
        loadrom_external_sfg(rom_offset, cache_enable, mapper,
                            audio_mode == AUDIO_MODE_YM2151_SFG01 ? YM2151_SFG01 : YM2151_SFG05);
        continue;
    }

    ym2151_sfg_variant_t sfg_variant = audio_mode == AUDIO_MODE_YM2151_SFG01 ? YM2151_SFG01 : YM2151_SFG05;

    if (auto_audio && !system_mapper) {
        loadrom_external_fm(rom_offset, cache_enable, mapper, AUDIO_MODE_AUTO);
        continue;
    }

    if (opl4_audio && !system_mapper) {
        debug_trace("DBG launch load opl4");
        loadrom_external_fm(rom_offset, cache_enable, mapper, AUDIO_MODE_OPL4_22K);
        continue;
    }

    if (msxaudio_audio && !system_mapper) {
        debug_trace("DBG launch load msx-audio");
        loadrom_external_fm(rom_offset, cache_enable, mapper, AUDIO_MODE_MSX_AUDIO);
        continue;
    }

    if (msxstereo_audio && !system_mapper) {
        debug_trace("DBG launch load msx-stereo");
        loadrom_external_fm(rom_offset, cache_enable, mapper, AUDIO_MODE_MSX_STEREO);
        continue;
    }

    if (makoto_audio && !system_mapper) {
        debug_trace("DBG launch load makoto");
        loadrom_external_fm(rom_offset, cache_enable, mapper, AUDIO_MODE_MAKOTO_OPNA);
        continue;
    }

    if (is_sunrise_sd_mapper(mapper)) {
        sunrise_sd_select_partition(ctrl_sd_partition);
    }

    // Load the selected ROM into the MSX according to the mapper
    switch (mapper) {
       
        case 1:
        case 2:
            loadrom_plain32(rom_offset, cache_enable);
            break;
        case 3:
            if (scc_audio)
                loadrom_konamiscc_scc(rom_offset, cache_enable, audio_mode == AUDIO_MODE_SCC_PLUS ? SCC_ENHANCED : SCC_STANDARD);
            else
                loadrom_konamiscc(rom_offset, cache_enable);
            break;
        case 4:
            loadrom_linear48(rom_offset, cache_enable);
            break;
        case 5:
            loadrom_ascii8(rom_offset, cache_enable); 
            break;
        case 6:
            loadrom_ascii16(rom_offset, cache_enable); 
            break;
        case 7:
            loadrom_konami(rom_offset, cache_enable); 
            break;
        case 8:
            loadrom_neo8(rom_offset); 
            break;
        case 9:
            loadrom_neo16(rom_offset); 
            break;
        case MAPPER_SUNRISE_USB:
            if (external_scc_audio && wifi_support)
                loadrom_sunrise_scc_wifi(rom_offset, cache_enable, false);
            else if (external_scc_audio)
                loadrom_sunrise_scc(rom_offset, cache_enable, false);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC && wifi_support)
                loadrom_sunrise_fmpac_wifi(rom_offset, cache_enable, false);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac(rom_offset, cache_enable, false);
            else if (sfg_slot && wifi_support)
                loadrom_sunrise_sfg_wifi(rom_offset, cache_enable, false, sfg_variant);
            else if (sfg_slot)
                loadrom_sunrise_sfg(rom_offset, cache_enable, false, sfg_variant);
            else if (wifi_support)
                loadrom_sunrise_wifi(rom_offset, cache_enable);
            else
                loadrom_sunrise(rom_offset, cache_enable);
            break;
        case MAPPER_SUNRISE_MAPPER_USB:
            if (external_scc_audio && wifi_support)
                loadrom_sunrise_scc_wifi(rom_offset, cache_enable, true);
            else if (external_scc_audio)
                loadrom_sunrise_scc(rom_offset, cache_enable, true);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC && wifi_support)
                loadrom_sunrise_fmpac_wifi(rom_offset, cache_enable, true);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac(rom_offset, cache_enable, true);
            else if (sfg_slot && wifi_support)
                loadrom_sunrise_sfg_wifi(rom_offset, cache_enable, true, sfg_variant);
            else if (sfg_slot)
                loadrom_sunrise_sfg(rom_offset, cache_enable, true, sfg_variant);
            else if (wifi_support)
                loadrom_sunrise_mapper_wifi(rom_offset, cache_enable);
            else
                loadrom_sunrise_mapper(rom_offset, cache_enable);
            break;
        case MAPPER_SUNRISE_SD:
            if (external_scc_audio && wifi_support)
                loadrom_sunrise_scc_wifi_sd(rom_offset, cache_enable, false);
            else if (external_scc_audio)
                loadrom_sunrise_scc_sd(rom_offset, cache_enable, false);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC && wifi_support)
                loadrom_sunrise_fmpac_wifi_sd(rom_offset, cache_enable, false);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_sd(rom_offset, cache_enable, false);
            else if (sfg_slot && wifi_support)
                loadrom_sunrise_sfg_wifi_sd(rom_offset, cache_enable, false, sfg_variant);
            else if (sfg_slot)
                loadrom_sunrise_sfg_sd(rom_offset, cache_enable, false, sfg_variant);
            else if (wifi_support)
                loadrom_sunrise_wifi_sd(rom_offset, cache_enable);
            else
                loadrom_sunrise_sd(rom_offset, cache_enable);
            break;
        case MAPPER_SUNRISE_MAPPER_SD:
            if (external_scc_audio && wifi_support)
                loadrom_sunrise_scc_wifi_sd(rom_offset, cache_enable, true);
            else if (external_scc_audio)
                loadrom_sunrise_scc_sd(rom_offset, cache_enable, true);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC && wifi_support)
                loadrom_sunrise_fmpac_wifi_sd(rom_offset, cache_enable, true);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_sd(rom_offset, cache_enable, true);
            else if (sfg_slot && wifi_support)
                loadrom_sunrise_sfg_wifi_sd(rom_offset, cache_enable, true, sfg_variant);
            else if (sfg_slot)
                loadrom_sunrise_sfg_sd(rom_offset, cache_enable, true, sfg_variant);
            else if (wifi_support)
                loadrom_sunrise_mapper_wifi_sd(rom_offset, cache_enable);
            else
                loadrom_sunrise_mapper_sd(rom_offset, cache_enable);
            break;
        case MAPPER_C2_SD:
            loadrom_c2_sd(rom_offset, cache_enable);
            break;
        case MAPPER_C2_USB:
            loadrom_c2_usb(rom_offset, cache_enable);
            break;
        case MAPPER_MEGARAM_SD:
            if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_common(rom_offset, cache_enable, sunrise_sd_task, sunrise_sd_set_ide_ctx, false, true, true);
            else
                loadrom_sunrise_megaram_sd(rom_offset, cache_enable);
            break;
        case MAPPER_MEGARAM_USB:
            if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_common(rom_offset, cache_enable, sunrise_usb_task, sunrise_usb_set_ide_ctx, false, true, true);
            else
                loadrom_sunrise_megaram_usb(rom_offset, cache_enable);
            break;
        case MAPPER_MEGARAM:
            loadrom_megaram(rom_offset, cache_enable);
            break;
        case MAPPER_DSK:
            // Dual PSG needs no branch of its own: the plain and mapper DSK
            // loops start it through system_audio_init_for_sunrise().
            if (dsk_megaram) {
                // The Nextor MegaRAM loaders keep the entry's 1MB mapper choice;
                // the MegaRAM SCC profiles are served by the plain MegaRAM loop.
                if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                    loadrom_sunrise_fmpac_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper, true);
                else
                    loadrom_sunrise_megaram_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, dsk_mapper);
            }
            else if (external_scc_audio)
                loadrom_sunrise_scc_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper);
            else if (audio_mode == AUDIO_MODE_MSX_MUSIC)
                loadrom_sunrise_fmpac_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper, false);
            else if (sfg_slot)
                loadrom_sunrise_sfg_common(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper, sfg_variant);
            else if (dsk_mapper)
                loadrom_sunrise_mapper_dsk(rom_offset, cache_enable);
            else
                loadrom_sunrise_dsk(rom_offset, cache_enable);
            break;
        case 12:
            loadrom_ascii16x_flash(rom_offset, cache_enable, selected->Name, false);
            break;
        case MAPPER_ASCII16X_FR:
            loadrom_ascii16x_flash(rom_offset, cache_enable, selected->Name, true);
            break;
        case 13:
            loadrom_planar64(rom_offset, cache_enable);
            break;
        case 14:
            if (scc_audio)
                loadrom_manbow2_scc(rom_offset, cache_enable, audio_mode == AUDIO_MODE_SCC_PLUS ? SCC_ENHANCED : SCC_STANDARD);
            else
                loadrom_manbow2(rom_offset, cache_enable);
            break;
        default:
                printf("Debug: Unsupported ROM mapper: %d\n", mapper);
            break;
    }
    }
    
}
