// MSX PICOVERSE PROJECT
// (c) 2026 Cristiano Goncalves
// The Retro Hacker
//
// screen_rom.c - MSX Explorer ROM detail screen (options, mapper, launch)
//
// This work is licensed  under a "Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International
// License". https://creativecommons.org/licenses/by-nc-sa/4.0/

#include <string.h>
#include "menu.h"
#include "menu_state.h"
#include "menu_ui.h"
#include "menu_input.h"
#include "screen_rom.h"

static void send_detect_mapper(unsigned int index);
static unsigned char send_set_mapper(unsigned int index, unsigned char mapper);
static unsigned char send_load_options(unsigned int index, unsigned char *audio_profile, unsigned char *psg_enabled, unsigned char *mapper, unsigned char *sd_partition, unsigned char *audio_volume, unsigned char *vdp_freq);
static void send_save_options(unsigned int index, unsigned char audio_profile, unsigned char psg_enabled, unsigned char mapper, unsigned char sd_partition, unsigned char audio_volume, unsigned char vdp_freq);
static unsigned char read_mapper_value(void);
static void build_cpu_mode_list(void);
static void select_cpu_mode(unsigned char cpu_mode);
static void step_cpu_mode(int dir);
static void compute_option_selections(unsigned char allow_wifi_support);
static void render_rom_screen(const ROMRecord *record);
static void render_rom_prefixed_line(unsigned char row, const char *prefix, const char *text, int selected);
static void render_rom_mapper_line(const char *mapper_text, int selected);
static void render_rom_audio_line(const char *audio_text, int selected);
static void render_rom_volume_line(unsigned char audio_volume, int selected);
static void render_rom_psg_line(unsigned char psg_enabled, int selected);
static void render_rom_freq_line(unsigned char row, unsigned char vdp_freq, int selected);
static void render_rom_cpu_line(unsigned char row, unsigned char cpu_mode, int selected);
static void render_rom_partition_line(unsigned char row, int selected);
static void render_rom_wifi_line(unsigned char row, unsigned char wifi_enabled, int selected);
static void render_rom_action_line(unsigned char row, int selected);
static void render_rom_options_block(void);
static void render_rom_footer_line(void);
static void show_mp3_screen(unsigned int index);
static void render_mp3_screen(const ROMRecord *record);
static void render_mp3_counter_line(void);
static void render_mp3_footer_line(void);
static void send_mp3_select(unsigned int index);
static unsigned int read_mp3_elapsed(void);
static unsigned int read_mp3_selected_index(void);
static ROMRecord *load_mp3_detail_record(unsigned int index);
static void build_mapper_text(const ROMRecord *record, int waiting_mapper, char *out);
static void build_audio_text(const ROMRecord *record, unsigned char audio_profile, char *out, size_t out_size);
static unsigned char sanitize_audio_profile(const ROMRecord *record, unsigned char audio_profile);
static unsigned char next_audio_profile(const ROMRecord *record, unsigned char audio_profile, int dir);
static void apply_detected_mapper(ROMRecord *record);
static unsigned char current_wavegame_rom = 0;

#define MP3_COUNTER_POLL_JIFFIES 5
#define MP3_COUNTER_FORCE_JIFFIES 50

static unsigned char sd_partition_count = 0;
static unsigned char sd_partition_mask = 0;
static unsigned char rom_audio_volume = AUDIO_VOLUME_DEFAULT;
static unsigned char rom_vdp_freq = VDP_FREQ_DEFAULT;
static unsigned char rom_allow_sd_partition = 0;
static unsigned char rom_allow_freq = 0;
/* Per-ROM CPU speed option. cpu_modes[] lists the values this machine can
   actually deliver (always CPU_MODE_DEFAULT, plus CPU_MODE_TURBO when the
   Panasonic switched-I/O turbo device answers and CPU_MODE_R800 on a turbo R),
   so the option row is hidden entirely on machines that support neither. */
static unsigned char rom_cpu_mode = CPU_MODE_DEFAULT;
static unsigned char rom_allow_cpu = 0;
static unsigned char cpu_modes[3];
static unsigned char cpu_mode_count = 1;
static unsigned char cpu_mode_index = 0;
/* Row/selection indices for the option block, computed once per screen so the
   renderer and the key handler cannot drift apart. */
static int sel_freq, sel_cpu, sel_part, sel_wifi, sel_megaram, sel_action;
/* Live state of the ROM detail screen. Held here rather than passed on every
   render call because render_rom_options_block() is invoked from a dozen key
   handlers and the argument marshalling alone cost hundreds of ROM bytes. */
static ROMRecord *cur_record;
static unsigned char cur_waiting_mapper;
/* Set once the mapper shown is a user choice rather than the detected one,
   so the "(detected)" suffix is dropped. Covers a mapper cycled with
   Left/Right and one restored from a saved .PVC file. */
static unsigned char cur_mapper_overridden;
/* CTRL_MAPPER_SRC read when the options were loaded: picks the suffix. */
static unsigned char cur_mapper_source;
/* The firmware updates its in-memory record as soon as a mapper is forced,
   so on re-entry a saved override is indistinguishable from a detection.
   Remember the entry the user last changed to keep the label right. */
static unsigned int forced_mapper_index;
static unsigned char forced_mapper_valid;
static unsigned char cur_audio_profile;
static unsigned char cur_psg_enabled;
static unsigned char cur_wifi_enabled;
/* .DSK only: add a 1MB MegaRAM next to Nextor (and the optional 1MB mapper). */
static unsigned char cur_megaram_enabled;
static unsigned char rom_allow_wifi;
/* .DSK entries reuse the WiFi on/off row for their "1MB Mapper" memory choice
   (no DSK entry offers WiFi); cur_wifi_enabled then means "use the mapper". */
static unsigned char cur_is_dsk;
static int cur_selection;

static void write_index_query(unsigned int index) {
    POKE_U16(CTRL_QUERY_BASE, index);
}

static void clear_query_tail(unsigned char start) {
    for (unsigned char i = start; i < CTRL_QUERY_SIZE; i++) {
        Poke(CTRL_QUERY_BASE + i, 0);
    }
}

static unsigned char record_is_system_rom(const ROMRecord *record) {
    unsigned char mapper_code = record_mapper_code(record->Mapper);
    return (mapper_code >= 10 && mapper_code <= 11) || (mapper_code >= 15 && mapper_code <= 21) || (mapper_code >= 23 && mapper_code <= MAPPER_PICOAMP);
}

static unsigned char record_is_wifi_capable_system_rom(const ROMRecord *record) {
    unsigned char mapper_code = record_mapper_code(record->Mapper);
    return (mapper_code >= 10 && mapper_code <= 11) || (mapper_code >= 15 && mapper_code <= 16) || mapper_code == MAPPER_PICOAMP;
}

static unsigned char record_is_sunrise_system_rom(const ROMRecord *record) {
    unsigned char mapper_code = record_mapper_code(record->Mapper);
    return (mapper_code >= 10 && mapper_code <= 11) || (mapper_code >= 15 && mapper_code <= 18);
}

static unsigned char record_is_sunrise_sd_system_rom(const ROMRecord *record) {
    unsigned char mapper_code = record_mapper_code(record->Mapper);
    return mapper_code >= 15 && mapper_code <= 19 && mapper_code != 18;
}

/* These standalone modes own core 1 and cannot mirror the PSG. */
static unsigned char record_disables_psg(const ROMRecord *record) {
    unsigned char mapper = record_mapper_code(record->Mapper);
    return mapper == 21 || mapper == MAPPER_PICOAMP;
}

static unsigned char record_supports_scc_audio(const ROMRecord *record) {
    unsigned char mapper_code = record_mapper_code(record->Mapper);
    return mapper_code == 3 || mapper_code == 14;
}

/* Entries that can take the cartridge-side audio profiles (External SCC/SCC+,
   Dual PSG, MSX-MUSIC, YM2151/SFG): game ROMs, the Sunrise Nextor SYSTEM ROMs
   and .DSK images (code 23), which boot through those same Nextor loaders. */
static unsigned char record_supports_external_scc_audio(const ROMRecord *record) {
    return !record_is_folder(record) &&
           (!record_is_system_rom(record) || record_is_sunrise_system_rom(record) ||
            record_mapper_code(record->Mapper) == 23);
}

static unsigned char record_supports_dual_psg(const ROMRecord *record) {
    return record_supports_external_scc_audio(record) && !record_supports_scc_audio(record);
}

static unsigned char record_supports_msx_music(const ROMRecord *record) {
    return record_supports_external_scc_audio(record);
}

/* OPL4 / MoonSound (22.05 kHz) is offered for the game ROMs the firmware serves
   through its external game loop (mappers 1-8, ASCII16-X and its FlashROM
   variant ASC16X-FR, 13, Manbow 2), the
   Nextor Sunrise SYSTEM ROMs (with or without the 1MB mapper) and .DSK images
   (code 23). Carnivore2 and MegaRAM entries leave no PSRAM for its 2 MB sample
   RAM, and PicoAmp has no loader. */
static unsigned char record_supports_opl4_game(const ROMRecord *record) {
    unsigned char mapper_code = record_mapper_code(record->Mapper);
    return !record_is_folder(record) && !record_is_system_rom(record) &&
           ((mapper_code >= 1 && mapper_code <= 9) || mapper_code == 12 || mapper_code == 13 || mapper_code == 14 ||
            mapper_code == 22);
}

static unsigned char record_supports_opl4(const ROMRecord *record) {
    unsigned char mapper_code = record_mapper_code(record->Mapper);
    return record_supports_opl4_game(record) ||
           (!record_is_folder(record) &&
            (mapper_code == 10 || mapper_code == 11 || mapper_code == 15 || mapper_code == 16 || mapper_code == 23));
}

/* Makoto YM2608 (OPNA) answers plain I/O ports, so it is offered for the same
   game ROMs as the OPL4, the Sunrise/Carnivore2 SYSTEM ROMs and .DSK images
   (code 23): VGMPlay runs from Nextor. MegaRAM and PicoAmp have no loader. */
static unsigned char record_supports_makoto(const ROMRecord *record) {
    return !record_is_folder(record) &&
           (record_supports_opl4_game(record) || record_is_sunrise_system_rom(record) ||
            record_mapper_code(record->Mapper) == 23);
}

/* MSX-AUDIO (Y8950) needs only plain I/O ports and 256 KB of ADPCM RAM, so it
   is offered wherever the Makoto is: game ROMs, Sunrise/Carnivore2 SYSTEM ROMs
   and .DSK images. */
static unsigned char record_supports_msxaudio(const ROMRecord *record) {
    return record_supports_makoto(record);
}

static void send_detect_mapper(unsigned int index) {
    write_index_query(index);
    clear_query_tail(2);
    Poke(CTRL_CMD, CMD_DETECT_MAPPER);
}

static unsigned char send_set_mapper(unsigned int index, unsigned char mapper) {
    write_index_query(index);
    Poke(CTRL_QUERY_BASE + 2, mapper);
    clear_query_tail(3);
    return run_ctrl_cmd(CMD_SET_MAPPER);
}

static unsigned char send_load_options(unsigned int index, unsigned char *audio_profile, unsigned char *psg_enabled, unsigned char *mapper, unsigned char *sd_partition, unsigned char *audio_volume, unsigned char *vdp_freq) {
    write_index_query(index);
    clear_query_tail(2);
    sd_partition_count = 0;
    sd_partition_mask = 0;
    unsigned char options_ack = run_ctrl_cmd(CMD_LOAD_OPTIONS);
    cur_mapper_source = Peek(CTRL_MAPPER_SRC) & 3;
    current_wavegame_rom = Peek(CTRL_WAVEGAME_ROM) ? 1 : 0;
    if (!options_ack) {
        return 0;
    }
    *audio_profile = Peek(CTRL_AUDIO);
    *psg_enabled = Peek(CTRL_PSG_EMULATION) ? 1 : 0;
    *mapper = Peek(CTRL_MAPPER);
    *sd_partition = Peek(CTRL_SD_PARTITION);
    *audio_volume = Peek(CTRL_AUDIO_VOLUME);
    *vdp_freq = Peek(CTRL_VDP_FREQ);
    if (*vdp_freq > VDP_FREQ_50HZ) {
        *vdp_freq = VDP_FREQ_DEFAULT;
    }
    cur_wifi_enabled = Peek(CTRL_WIFI_SUPPORT) ? 1 : 0;
    cur_megaram_enabled = Peek(CTRL_MEGARAM) ? 1 : 0;
    rom_cpu_mode = Peek(CTRL_CPU_MODE);
    select_cpu_mode(rom_cpu_mode);
    sd_partition_count = Peek(CTRL_SD_PARTITION_INFO_BASE);
    sd_partition_mask = Peek(CTRL_SD_PARTITION_INFO_BASE + 1);
    return 1;
}

static void send_save_options(unsigned int index, unsigned char audio_profile, unsigned char psg_enabled, unsigned char mapper, unsigned char sd_partition, unsigned char audio_volume, unsigned char vdp_freq) {
    write_index_query(index);
    Poke(CTRL_QUERY_BASE + 2, audio_profile);
    Poke(CTRL_QUERY_BASE + 3, psg_enabled ? 1 : 0);
    Poke(CTRL_QUERY_BASE + 4, mapper);
    Poke(CTRL_QUERY_BASE + 5, sd_partition);
    Poke(CTRL_QUERY_BASE + 6, audio_volume);
    Poke(CTRL_QUERY_BASE + 7, vdp_freq);
    Poke(CTRL_QUERY_BASE + 8, rom_allow_cpu ? rom_cpu_mode : CPU_MODE_DEFAULT);
    Poke(CTRL_QUERY_BASE + 9, cur_wifi_enabled);
    Poke(CTRL_QUERY_BASE + 10, cur_is_dsk ? cur_megaram_enabled : 0);
    clear_query_tail(11);
    Poke(CTRL_CMD, CMD_SAVE_OPTIONS);
    wait_ctrl_cmd();
}

static unsigned char read_mapper_value(void) {
    return *((unsigned char *)CTRL_MAPPER);
}

/* Builds the list of CPU speeds offered on this machine, entirely in assembly
   to keep the menu ROM small. Turbo is always listed: the launch stub applies
   it to whichever turbo hardware answers (Panasonic switched-I/O device 8, CIEL
   Expert3 port #B6) and does nothing elsewhere. MSXVER (main ROM #002D) is 3 on
   a turbo R, which is the only family with CHGCPU/R800, so R800 is listed only
   there. */
static void build_cpu_mode_list(void) {
    __asm
        ld   hl,#_cpu_modes
        ld   (hl),#0
        inc  hl
        ld   (hl),#1
        inc  hl
        ld   c,#2
        ld   a,(#0x002D)
        cp   #3
        jr   nz,cpu_no_r800
        ld   (hl),#2
        inc  c
    cpu_no_r800:
        ld   a,c
        ld   (_cpu_mode_count),a
    __endasm;
}

static void select_cpu_mode(unsigned char cpu_mode) {
    unsigned char i;
    cpu_mode_index = 0;
    for (i = 0; i < cpu_mode_count; i++) {
        if (cpu_modes[i] == cpu_mode) {
            cpu_mode_index = i;
            break;
        }
    }
    rom_cpu_mode = cpu_modes[cpu_mode_index];
}

static void step_cpu_mode(int dir) {
    if (dir > 0) {
        cpu_mode_index++;
        if (cpu_mode_index >= cpu_mode_count) {
            cpu_mode_index = 0;
        }
    } else {
        if (cpu_mode_index == 0) {
            cpu_mode_index = cpu_mode_count;
        }
        cpu_mode_index--;
    }
    rom_cpu_mode = cpu_modes[cpu_mode_index];
}

static unsigned char next_sd_partition(unsigned char partition, signed char dir) {
    unsigned char next = partition;
    for (unsigned char i = 0; i < SD_PART_WHOLE_DISK; i++) {
        if (dir > 0) {
            next = next >= SD_PART_WHOLE_DISK ? 1 : (unsigned char)(next + 1);
        } else {
            next = next <= 1 ? SD_PART_WHOLE_DISK : (unsigned char)(next - 1);
        }
        if (sd_partition_mask & (1 << (next - 1))) {
            return next;
        }
    }
    return partition;
}

static void compute_option_selections(unsigned char allow_wifi_support) {
    int n = 4;
    sel_freq = rom_allow_freq ? n++ : -1;
    sel_cpu = rom_allow_cpu ? n++ : -1;
    sel_part = rom_allow_sd_partition ? n++ : -1;
    sel_wifi = allow_wifi_support ? n++ : -1;
    sel_megaram = cur_is_dsk ? n++ : -1;
    sel_action = n;
}

static void apply_detected_mapper(ROMRecord *record) {
    unsigned char mapper = read_mapper_value();
    if (mapper != 0) {
        record->Mapper = (record->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG)) | mapper;
    } else {
        record->Mapper = (record->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG));
    }
}

void quick_run_rom(unsigned int index) {
    loadGame((int)index, 1);
}

/* First detail line, shared by the ROM/DSK and MP3/WAV screens. The frame is
   drawn first; the name is trimmed to the row width. */
static void render_detail_name_line(const ROMRecord *record) {
    char name[MAX_FILE_NAME_LENGTH + 1];

    menu_ui_render_detail_frame();
    trim_name_to_buffer(record->Name, name, use_80_columns ? 71 : 29);
    Locate(0, 3);
    printf(use_80_columns ? "   Name: %-71.71s" : "   Name: %-29.29s", name);
}

static void render_rom_screen(const ROMRecord *record) {
    char name[MAX_FILE_NAME_LENGTH + 1];

    // The ROM/DSK options below use a wider label column, so the details are
    // shifted 4 characters right to keep the colons aligned.
    menu_ui_render_detail_frame();
    trim_name_to_buffer(record->Name, name, use_80_columns ? 67 : 25);
    Locate(0, 3);
    printf(use_80_columns ? "       Name: %-67.67s" : "       Name: %-25.25s", name);

    {
        const char *source = (record->Mapper & SOURCE_SD_FLAG) ? "SD" : "FL";
        unsigned long size_kb = record->Size / 1024u;

        Locate(0, 4);
        printf("       Size: %lu KB", size_kb);
        Locate(0, 5);
        printf("     Source: %s", source);
        Locate(0, 6);
        printf(" ");
    }
}

void show_rom_screen(unsigned int index) {
    ROMRecord *record = &records[index % FILES_PER_PAGE];
    if (record_needs_flash(record)) {
        loadGame((int)index, 1);
        return;
    }
    unsigned char saved_mapper = 0;
    unsigned char sd_partition = 0;
    unsigned char options_loaded = 0;
    unsigned char allow_mapper_override = !record_is_system_rom(record);
    unsigned char allow_sd_partition = record_is_sunrise_sd_system_rom(record);
    unsigned char allow_psg = !record_disables_psg(record);
    /* VDP R9 (50/60Hz) exists only on the V9938/V9958 (MSX2+). The MSX version
       byte at main-ROM 0x002D is 0 on MSX1, so the frequency option is offered
       only when it is non-zero. */
     unsigned char allow_freq = (!record_is_system_rom(record) || record_mapper_code(record->Mapper) == 23) && (Peek(0x002D) != 0);
    int volume_selection = 2;
    int psg_selection = 3;

    cur_record = record;
    cur_waiting_mapper = 0;
    cur_mapper_overridden = (forced_mapper_valid && forced_mapper_index == index) ? 1 : 0;
    cur_mapper_source = 0;
    cur_audio_profile = AUDIO_PROFILE_NONE;
    cur_psg_enabled = 1;
    cur_wifi_enabled = 0;
    cur_megaram_enabled = 0;
    cur_is_dsk = record_mapper_code(record->Mapper) == 23;
    rom_allow_wifi = record_is_wifi_capable_system_rom(record) || cur_is_dsk;

    build_cpu_mode_list();
    rom_allow_sd_partition = allow_sd_partition;
    rom_allow_freq = allow_freq;
    /* The CPU speed patch is injected into the launched entry's cartridge INIT,
       so it applies to every ROM, DSK and SYSTEM entry, on every machine. */
    rom_allow_cpu = 1;
    compute_option_selections(rom_allow_wifi);
    cur_selection = sel_action;

    rom_audio_volume = AUDIO_VOLUME_DEFAULT;
    rom_vdp_freq = VDP_FREQ_DEFAULT;
    rom_cpu_mode = CPU_MODE_DEFAULT;
    cpu_mode_index = 0;

    if (record_is_mp3(record)) {
        show_mp3_screen(index);
        return;
    }

    render_rom_screen(record);

    if ((record->Mapper & SOURCE_SD_FLAG) && !record_is_folder(record)) {
        unsigned char mapper_code = record_mapper_code(record->Mapper);
        if (mapper_code == 0) {
            wait_ctrl_cmd();
            send_detect_mapper(index);
            cur_waiting_mapper = 1;
        } else if (record_supports_scc_audio(record)) {
            cur_audio_profile = AUDIO_PROFILE_SCC;
        }
    } else {
        if (record_supports_scc_audio(record)) {
            cur_audio_profile = AUDIO_PROFILE_SCC;
        }
    }

    if (!cur_waiting_mapper) {
        options_loaded = send_load_options(index, &cur_audio_profile, &cur_psg_enabled, &saved_mapper, &sd_partition, &rom_audio_volume, &rom_vdp_freq);
        if (options_loaded && saved_mapper != 0 && allow_mapper_override) {
                /* CTRL_MAPPER echoes back whatever mapper the firmware
                   resolved, which equals the detected one when no override was
                   ever saved. Only a value that differs from what the record
                   already carries is a real user choice. */
                if (saved_mapper != record_mapper_code(record->Mapper)) {
                    cur_mapper_overridden = 1;
                }
                record->Mapper = (record->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG)) | saved_mapper;
        }
    }
    cur_audio_profile = sanitize_audio_profile(record, cur_audio_profile);
    if (!allow_psg) {
        cur_psg_enabled = 0;
    }

    render_rom_options_block();

    while (1) {
        if (bios_chsns()) {
            char key = (char)bios_chget();
            if (key == MENU_KEY_F5_HELP) {
                helpMenu(HELP_PAGE_ROM);
                if (menu_pending_key) {
                    break;
                }
                render_rom_screen(record);
                render_rom_options_block();
            }
            if (key == 27) {
                break;
            }
            if (key == 13 || key == 32) {
                if (!cur_waiting_mapper && cur_selection == sel_action) {
                    cur_audio_profile = sanitize_audio_profile(record, cur_audio_profile);
                    Poke(CTRL_AUDIO, cur_audio_profile);
                    Poke(CTRL_PSG_EMULATION, cur_psg_enabled);
                    Poke(CTRL_WIFI_SUPPORT, rom_allow_wifi ? cur_wifi_enabled : 0);
                    Poke(CTRL_MEGARAM, cur_is_dsk ? cur_megaram_enabled : 0);
                    Poke(CTRL_SD_PARTITION, allow_sd_partition ? sd_partition : 0);
                    Poke(CTRL_AUDIO_VOLUME, rom_audio_volume);
                    send_save_options(index, cur_audio_profile, cur_psg_enabled, record_mapper_code(record->Mapper), allow_sd_partition ? sd_partition : 0, rom_audio_volume, allow_freq ? rom_vdp_freq : VDP_FREQ_DEFAULT);
                    loadGame((int)index, 0);
                }
            }
            if (key == 30 || key == 31) {
                int delta = (key == 30) ? -1 : 1;
                int next = cur_selection + delta;
                if (next < 0) {
                    next = 0;
                } else if (next > sel_action) {
                    next = sel_action;
                }
                if (cur_selection != next) {
                    cur_selection = next;
                    render_rom_options_block();
                }
            }
            if ((key == 28 || key == 29) && cur_selection == 0 && !cur_waiting_mapper && allow_mapper_override) {
                static const unsigned char mapper_cycle[] = {1,2,3,4,5,6,7,8,9,12,13,14,22};
                const unsigned int mapper_count = (unsigned int)(sizeof(mapper_cycle) / sizeof(mapper_cycle[0]));
                unsigned char mapper_code = record_mapper_code(record->Mapper);
                int dir = (key == 28) ? 1 : -1;
                int found = -1;
                for (unsigned int i = 0; i < mapper_count; i++) {
                    if (mapper_cycle[i] == mapper_code) {
                        found = (int)i;
                        break;
                    }
                }
                int next_index = 0;
                if (found < 0) {
                    next_index = (dir > 0) ? 0 : (int)(mapper_count - 1);
                } else {
                    next_index = found + dir;
                    if (next_index < 0) {
                        next_index = (int)(mapper_count - 1);
                    } else if ((unsigned int)next_index >= mapper_count) {
                        next_index = 0;
                    }
                }
                unsigned char next_mapper = mapper_cycle[next_index];
                if (send_set_mapper(index, next_mapper)) {
                    record->Mapper = (record->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG)) | next_mapper;
                    cur_mapper_overridden = 1;
                    forced_mapper_index = index;
                    forced_mapper_valid = 1;
                    cur_audio_profile = sanitize_audio_profile(record, cur_audio_profile);
                    render_rom_options_block();
                }
            }
            if ((key == 28 || key == 29) && cur_selection == 1) {
                int dir = (key == 28) ? 1 : -1;
                cur_audio_profile = next_audio_profile(record, cur_audio_profile, dir);
                render_rom_options_block();
            }
            if ((key == 28 || key == 29) && cur_selection == volume_selection) {
                if (key == 28) {
                    if (rom_audio_volume < AUDIO_VOLUME_MAX) rom_audio_volume += AUDIO_VOLUME_STEP;
                } else {
                    if (rom_audio_volume >= AUDIO_VOLUME_STEP) rom_audio_volume -= AUDIO_VOLUME_STEP;
                }
                render_rom_options_block();
            }
            if ((key == 28 || key == 29) && cur_selection == psg_selection && allow_psg && !(cur_wifi_enabled && !cur_is_dsk)) {
                cur_psg_enabled = cur_psg_enabled ? 0 : 1;
                render_rom_options_block();
            }
            if ((key == 28 || key == 29) && rom_allow_freq && cur_selection == sel_freq) {
                if (key == 28) {
                    rom_vdp_freq = (rom_vdp_freq >= VDP_FREQ_50HZ) ? VDP_FREQ_DEFAULT : (unsigned char)(rom_vdp_freq + 1);
                } else {
                    rom_vdp_freq = (rom_vdp_freq == VDP_FREQ_DEFAULT) ? VDP_FREQ_50HZ : (unsigned char)(rom_vdp_freq - 1);
                }
                render_rom_options_block();
            }
            if ((key == 28 || key == 29) && rom_allow_cpu && cur_selection == sel_cpu) {
                step_cpu_mode((key == 28) ? 1 : -1);
                render_rom_options_block();
            }
            if ((key == 28 || key == 29) && rom_allow_sd_partition && cur_selection == sel_part && sd_partition_count) {
                sd_partition = next_sd_partition(sd_partition, (key == 28) ? 1 : -1);
                Poke(CTRL_SD_PARTITION, sd_partition);
                render_rom_options_block();
            }
            if ((key == 28 || key == 29) && rom_allow_wifi && cur_selection == sel_wifi) {
                cur_wifi_enabled = cur_wifi_enabled ? 0 : 1;
                if (cur_wifi_enabled && !cur_is_dsk) {
                    /* WiFi takes the cartridge exclusively (see
                       audio_profile_is_supported): drop the audio options so
                       the screen shows what will actually be launched. */
                    cur_audio_profile = AUDIO_PROFILE_NONE;
                    cur_psg_enabled = 0;
                }
                render_rom_options_block();
            }
            if ((key == 28 || key == 29) && cur_is_dsk && cur_selection == sel_megaram) {
                cur_megaram_enabled = cur_megaram_enabled ? 0 : 1;
                /* MegaRAM changes which audio profiles the loader can serve. */
                cur_audio_profile = sanitize_audio_profile(record, cur_audio_profile);
                render_rom_options_block();
            }
            if (key == 'C' || key == 'c') {
                if (menu_ui_try_toggle_columns()) {
                    render_rom_screen(record);
                    render_rom_options_block();
                }
            }
        }

        if (cur_waiting_mapper && Peek(CTRL_CMD) == 0) {
            apply_detected_mapper(record);
            if (cur_audio_profile == AUDIO_PROFILE_NONE && record_supports_scc_audio(record)) {
                cur_audio_profile = AUDIO_PROFILE_SCC;
            } else {
                cur_audio_profile = sanitize_audio_profile(record, cur_audio_profile);
            }
            if (!options_loaded) {
                options_loaded = send_load_options(index, &cur_audio_profile, &cur_psg_enabled, &saved_mapper, &sd_partition, &rom_audio_volume, &rom_vdp_freq);
                if (options_loaded && saved_mapper != 0 && allow_mapper_override) {
                    /* Same as above: only a saved mapper that differs from the
                       one just detected counts as a user override. */
                    if (saved_mapper != record_mapper_code(record->Mapper)) {
                        cur_mapper_overridden = 1;
                    }
                    record->Mapper = (record->Mapper & (SOURCE_SD_FLAG | FOLDER_FLAG)) | saved_mapper;
                }
            }
            cur_audio_profile = sanitize_audio_profile(record, cur_audio_profile);
            cur_waiting_mapper = 0;
            render_rom_options_block();
        }

        delay_ms(10);
    }

    frame_rendered = 0;
    displayMenu();
}

static void render_rom_prefixed_line(unsigned char row, const char *prefix, const char *text, int selected) {
    char line[80];
    size_t prefix_len = strlen(prefix);
    size_t out_len = 0;
    if (prefix_len >= sizeof(line)) {
        prefix_len = sizeof(line) - 1;
    }
    memcpy(line, prefix, prefix_len);
    out_len = prefix_len;
    line[out_len] = '\0';

    if (text && out_len < (sizeof(line) - 1)) {
        size_t remaining = sizeof(line) - 1 - out_len;
        size_t text_len = strlen(text);
        if (text_len > remaining) {
            text_len = remaining;
        }
        memcpy(line + out_len, text, text_len);
        out_len += text_len;
        line[out_len] = '\0';
    }

    menu_ui_render_selectable_line(row, line, selected);
}

static void render_rom_mapper_line(const char *mapper_text, int selected) {
    render_rom_prefixed_line(7, "    Mapper: ", mapper_text, selected);
}

static void render_rom_audio_line(const char *audio_text, int selected) {
    render_rom_prefixed_line(8, "     Audio: ", audio_text, selected);
}

static void render_rom_volume_line(unsigned char audio_volume, int selected) {
    char line[80];
    sprintf(line, "    Volume: %u%%", audio_volume);
    menu_ui_render_selectable_line(9, line, selected);
}

static void render_rom_psg_line(unsigned char psg_enabled, int selected) {
    render_rom_prefixed_line(10, "PSG Mirror: ", psg_enabled ? "Yes" : "No", selected);
}

static void render_rom_freq_line(unsigned char row, unsigned char vdp_freq, int selected) {
    const char *text = "Default";
    if (vdp_freq == VDP_FREQ_60HZ) {
        text = "60Hz";
    } else if (vdp_freq == VDP_FREQ_50HZ) {
        text = "50Hz";
    }
    render_rom_prefixed_line(row, " Frequency: ", text, selected);
}

static void render_rom_cpu_line(unsigned char row, unsigned char cpu_mode, int selected) {
    const char *text = "Default";
    if (cpu_mode == CPU_MODE_TURBO) {
        text = "Turbo";
    } else if (cpu_mode == CPU_MODE_R800) {
        text = "R800";
    }
    render_rom_prefixed_line(row, "       CPU: ", text, selected);
}

// The Pico publishes the label for the selected partition in the text window.
static void render_rom_partition_line(unsigned char row, int selected) {
    char label[31];
    unsigned char i;
    for (i = 0; i < sizeof(label) - 1; i++) {
        label[i] = (char)Peek(CTRL_SD_PARTITION_INFO_BASE + 2 + i);
        if (!label[i]) {
            break;
        }
    }
    label[sizeof(label) - 1] = '\0';
    render_rom_prefixed_line(row, "   SD Part: ", label, selected);
}

static void render_rom_wifi_line(unsigned char row, unsigned char wifi_enabled, int selected) {
    render_rom_prefixed_line(row, cur_is_dsk ? "1MB Mapper: " : "      Wifi: ", wifi_enabled ? "Yes" : "No", selected);
}

static void render_rom_action_line(unsigned char row, int selected) {
    menu_ui_render_selectable_line(row, "    Action: Run", selected);
}

static void render_rom_options_block(void) {
    char mapper_text[48];
    char audio_text[32];
    int volume_selection = 2;
    int psg_selection = 3;
    unsigned char row = 11;

    build_mapper_text(cur_record, cur_waiting_mapper, mapper_text);
    build_audio_text(cur_record, cur_audio_profile, audio_text, sizeof(audio_text));
    render_rom_mapper_line(mapper_text, cur_selection == 0);
    render_rom_audio_line(audio_text, cur_selection == 1);
    render_rom_volume_line(rom_audio_volume, cur_selection == volume_selection);
    render_rom_psg_line(cur_psg_enabled, cur_selection == psg_selection);
    if (rom_allow_freq) {
        render_rom_freq_line(row++, rom_vdp_freq, cur_selection == sel_freq);
    }
    if (rom_allow_cpu) {
        render_rom_cpu_line(row++, rom_cpu_mode, cur_selection == sel_cpu);
    }
    if (rom_allow_sd_partition) {
        render_rom_partition_line(row++, cur_selection == sel_part);
    }
    if (rom_allow_wifi) {
        render_rom_wifi_line(row++, cur_wifi_enabled, cur_selection == sel_wifi);
    }
    if (cur_is_dsk) {
        render_rom_prefixed_line(row++, "   Megaram: ", cur_megaram_enabled ? "Yes" : "No", cur_selection == sel_megaram);
    }
    render_rom_action_line(row, cur_selection == sel_action);
    render_rom_footer_line();
}

static void render_rom_footer_line(void) {
    static const char options[] = "ESC Back\0L/R Chg\0U/D Opt\0F5 Help";
    static const char options_80[] = "ESC Back\0L/R Change value\0U/D Select option\0ENTER Run\0F5 Help";
    menu_ui_render_footer(use_80_columns ? options_80 : options, use_80_columns ? 5 : 4, MENU_SHORTCUT_NONE);
    menu_ui_clear_last_line();
}
static void send_mp3_select(unsigned int index) {
    Poke(MP3_CTRL_INDEX_L, (unsigned char)(index & 0xFFu));
    Poke(MP3_CTRL_INDEX_H, (unsigned char)((index >> 8) & 0xFFu));
    Poke(MP3_CTRL_CMD, MP3_CMD_SELECT);
}

static unsigned int read_mp3_elapsed(void) {
    return (unsigned int)Peek(MP3_CTRL_ELAPSED_L) |
           ((unsigned int)Peek(MP3_CTRL_ELAPSED_H) << 8);
}

static unsigned int read_mp3_selected_index(void) {
    return (unsigned int)Peek(MP3_CTRL_INDEX_L) |
           ((unsigned int)Peek(MP3_CTRL_INDEX_H) << 8);
}

static ROMRecord *load_mp3_detail_record(unsigned int index) {
    currentIndex = (int)index;
    currentPage = (int)(index / FILES_PER_PAGE) + 1;
    if (paging_enabled) {
        load_page_records((unsigned int)(currentPage - 1));
    }
    return &records[index % FILES_PER_PAGE];
}

static void render_mp3_screen(const ROMRecord *record) {
    unsigned long size_kb = record->Size / 1024u;
    const char *type = ((record->Mapper & AUDIO_TYPE_MASK) == AUDIO_TYPE_WAV) ? "WAV" : "MP3";

    render_detail_name_line(record);

    Locate(0, 4);
    printf("   Type: %s", type);

    Locate(0, 5);
    printf("   Size: %lu KB", size_kb);
    Locate(0, 6);
    printf(" Source: SD");
}

static void render_mp3_counter_line(void) {
    unsigned int elapsed = read_mp3_elapsed();
    unsigned char status = Peek(MP3_CTRL_STATUS);
    const char *state = "Ready";

    if (status & MP3_STATUS_ERROR) {
        state = "Error";
    } else if (status & MP3_STATUS_PLAYING) {
        state = "Playing";
    } else if (status & MP3_STATUS_PAUSED) {
        state = "Paused";
    } else if (status & MP3_STATUS_EOF) {
        state = "Done";
    }

    menu_ui_clear_rows(8, 9);
    Locate(0, 8);
    printf("   Play: %02u:%02u   %-8.8s", elapsed / 60, elapsed % 60, state);

}

static unsigned char mp3_play_stop_command(unsigned char status) {
    return (status & (MP3_STATUS_PLAYING | MP3_STATUS_PAUSED)) ? MP3_CMD_STOP : MP3_CMD_PLAY;
}

static unsigned char mp3_pause_resume_command(unsigned char status) {
    return (status & MP3_STATUS_PAUSED) ? MP3_CMD_RESUME : MP3_CMD_PAUSE;
}

static void render_mp3_actions(int selection, unsigned char status) {
    unsigned char mode = Peek(MP3_CTRL_MODE);
    menu_ui_clear_rows(10, 14);
    menu_ui_render_selectable_line(10,
        (mp3_play_stop_command(status) == MP3_CMD_STOP) ? "Action: Stop" : "Action: Play",
        selection == 0);
    menu_ui_render_selectable_line(11,
        (mp3_pause_resume_command(status) == MP3_CMD_RESUME) ? "Action: Resume" : "Action: Pause",
        selection == 1);
    if (mode == MP3_PLAY_MODE_ALL) {
        menu_ui_render_selectable_line(12, "  Mode: All", selection == 2);
    } else if (mode == MP3_PLAY_MODE_RANDOM) {
        menu_ui_render_selectable_line(12, "  Mode: Random", selection == 2);
    } else {
        menu_ui_render_selectable_line(12, "  Mode: Single", selection == 2);
    }
}

static void render_mp3_footer_line(void) {
    unsigned char mode = Peek(MP3_CTRL_MODE);
    unsigned char multi_song = mode != MP3_PLAY_MODE_SINGLE;
    static const char single_options[] = "ESC Back\0ENTER Action\0F5 Help";
    static const char multi_options[] = "ESC Back\0ENTER\0N Next\0P Prev\0F5 Help";
    static const char single_options_80[] = "ESC Back\0U/D Select option\0ENTER Action\0F5 Help";
    static const char multi_options_80[] = "ESC Back\0U/D Options\0ENTER Action\0N Next\0P Previous\0F5 Help";
    const char *options = multi_song ? multi_options : single_options;
    unsigned char count = multi_song ? 5 : 3;
    if (use_80_columns) {
        options = multi_song ? multi_options_80 : single_options_80;
        count = multi_song ? 6 : 4;
    }
    menu_ui_render_footer(options, count, MENU_SHORTCUT_NONE);
}

static void show_mp3_screen(unsigned int index) {
    unsigned int detail_index = index;
    unsigned int last_detail_index = index;
    ROMRecord *record = &records[detail_index % FILES_PER_PAGE];
    volatile unsigned int *jiffyPtr = (volatile unsigned int *)JIFFY;
    unsigned int last_counter_tick = *jiffyPtr;
    unsigned int last_force_tick = last_counter_tick;
    unsigned int last_elapsed = 0xFFFFu;
    unsigned char last_status = 0xFFu;
    int selection = 0;

    send_mp3_select(detail_index);
    render_mp3_screen(record);
    render_mp3_counter_line();
    last_elapsed = read_mp3_elapsed();
    last_status = Peek(MP3_CTRL_STATUS);
    render_mp3_actions(selection, last_status);
    render_mp3_footer_line();

    while (1) {
        if (bios_chsns()) {
            char key = (char)bios_chget();
            if (key == MENU_KEY_F5_HELP) {
                helpMenu(HELP_PAGE_MP3);
                if (menu_pending_key) {
                    Poke(MP3_CTRL_CMD, MP3_CMD_STOP);
                    break;
                }
                record = &records[detail_index % FILES_PER_PAGE];
                render_mp3_screen(record);
                render_mp3_counter_line();
                render_mp3_actions(selection, last_status);
                render_mp3_footer_line();
            }
            if (key == 27) {
                Poke(MP3_CTRL_CMD, MP3_CMD_STOP);
                break;
            }
            if (key == 13 || key == 32) {
                unsigned char status = Peek(MP3_CTRL_STATUS);
                unsigned char cmd = 0;
                if (selection == 0) {
                    cmd = mp3_play_stop_command(status);
                    if (cmd == MP3_CMD_PLAY) {
                        save_last_selection(detail_index);
                        send_mp3_select(detail_index);
                    }
                } else if (selection == 1) {
                    cmd = mp3_pause_resume_command(status);
                } else if (selection == 2) {
                    unsigned char mode = Peek(MP3_CTRL_MODE);
                    mode = (mode >= MP3_PLAY_MODE_RANDOM) ? MP3_PLAY_MODE_SINGLE : (unsigned char)(mode + 1u);
                    Poke(MP3_CTRL_MODE, mode);
                    render_mp3_actions(selection, status);
                    render_mp3_footer_line();
                }
                if (cmd) {
                    Poke(MP3_CTRL_CMD, cmd);
                    status = Peek(MP3_CTRL_STATUS);
                    last_elapsed = read_mp3_elapsed();
                    render_mp3_counter_line();
                    render_mp3_actions(selection, status);
                    last_status = status;
                    last_force_tick = *jiffyPtr;
                }
            }
            if (key == 30 || key == 31) {
                int next = selection + ((key == 30) ? -1 : 1);
                if (next < 0) {
                    next = 0;
                } else if (next > 2) {
                    next = 2;
                }
                if (selection != next) {
                    selection = next;
                    render_mp3_actions(selection, last_status);
                }
            }
            if (key == 28 || key == 29) {
                unsigned char mode = Peek(MP3_CTRL_MODE);
                if (selection == 2) {
                    if (key == 28) {
                        mode = (mode >= MP3_PLAY_MODE_RANDOM) ? MP3_PLAY_MODE_SINGLE : (unsigned char)(mode + 1u);
                    } else {
                        mode = (mode == MP3_PLAY_MODE_SINGLE) ? MP3_PLAY_MODE_RANDOM : (unsigned char)(mode - 1u);
                    }
                    Poke(MP3_CTRL_MODE, mode);
                    render_mp3_actions(selection, last_status);
                    render_mp3_footer_line();
                }
            }
            if (key == 'n' || key == 'N' || key == 'p' || key == 'P') {
                unsigned char mode = Peek(MP3_CTRL_MODE);
                unsigned char status = Peek(MP3_CTRL_STATUS);
                if ((status & MP3_STATUS_PLAYING) && (mode == MP3_PLAY_MODE_ALL || mode == MP3_PLAY_MODE_RANDOM)) {
                    Poke(MP3_CTRL_CMD, (key == 'p' || key == 'P') ? MP3_CMD_PREVIOUS : MP3_CMD_NEXT);
                }
            }
            if (key == 'C' || key == 'c') {
                if (menu_ui_try_toggle_columns()) {
                    record = &records[detail_index % FILES_PER_PAGE];
                    render_mp3_screen(record);
                    render_mp3_counter_line();
                    render_mp3_actions(selection, last_status);
                    render_mp3_footer_line();
                }
            }
        }

        {
            unsigned int now = *jiffyPtr;
            if ((unsigned int)(now - last_counter_tick) >= MP3_COUNTER_POLL_JIFFIES) {
                unsigned int elapsed = read_mp3_elapsed();
                unsigned char status = Peek(MP3_CTRL_STATUS);
                unsigned int selected_index = read_mp3_selected_index();
                last_counter_tick = now;
                if (selected_index != last_detail_index && selected_index < totalFiles) {
                    detail_index = selected_index;
                    last_detail_index = selected_index;
                    record = load_mp3_detail_record(detail_index);
                    render_mp3_screen(record);
                    render_mp3_counter_line();
                    render_mp3_actions(selection, status);
                    render_mp3_footer_line();
                }
                if (elapsed != last_elapsed || status != last_status ||
                    (unsigned int)(now - last_force_tick) >= MP3_COUNTER_FORCE_JIFFIES) {
                    render_mp3_counter_line();
                    if (status != last_status) {
                        render_mp3_actions(selection, status);
                    }
                    last_elapsed = elapsed;
                    last_status = status;
                    last_force_tick = now;
                }
            }
        }
        delay_ms(10);
    }

    frame_rendered = 0;
    displayMenu();
}

static void build_mapper_text(const ROMRecord *record, int waiting_mapper, char *out) {
    /* Callers pass a 48-byte buffer and the longest result is
       "ASC16X-FR (heuristic)" at 21 characters, so no truncation is needed. */
    if (!out) {
        return;
    }

    if (waiting_mapper) {
        strcpy(out, "Detecting...");
        return;
    }

    if (record_mapper_code(record->Mapper) == 0) {
        strcpy(out, "Unknown mapper");
        return;
    }

    strcpy(out, mapper_description(record->Mapper));
    if (!cur_mapper_overridden) {
        static const char *const source_text[] = {" (detected)", " (romdb)", " (heuristic)", " (filename)"};
        strcat(out, source_text[cur_mapper_source]);
    }
}

static unsigned char audio_profile_is_supported(const ROMRecord *record, unsigned char audio_profile) {
    /* Audio emulation and WiFi cannot share the cartridge reliably: the audio
       core and its I2S DMA interrupt steal Core 0 service time and QMI
       bandwidth from the ESP-01 UART, which drops bytes. The firmware enforces
       this at launch too; this keeps the menu honest about it. On a .DSK entry
       the same row is "1MB Mapper", which does not restrict audio. */
    if (cur_wifi_enabled && !cur_is_dsk) {
        return audio_profile == AUDIO_PROFILE_NONE;
    }
    if (current_wavegame_rom) {
        return audio_profile == AUDIO_PROFILE_NONE;
    }
    if (audio_profile == AUDIO_PROFILE_NONE) {
        return 1;
    }
    /* Nextor + MegaRAM (DSK) serves only MSX-MUSIC and the MegaRAM SCC pair. */
    if (cur_is_dsk && cur_megaram_enabled) {
        return audio_profile == AUDIO_PROFILE_MSX_MUSIC ||
               audio_profile == AUDIO_PROFILE_MEGARAM_SCC ||
               audio_profile == AUDIO_PROFILE_MEGARAM_SCC_PLUS;
    }
    /* An ASC16X-FR ROM above 4 MB needs the whole PSRAM for its writable 8 MB
       array, which MSX-MUSIC (PSRAM bank cache) and the FM chips (also their
       sample RAM at the top) leave no room for. FR always saves, so those
       profiles are not offered for it; plain ASC16X has no such limit. */
    if (record_mapper_code(record->Mapper) == MAPPER_ASCII16X_FR &&
        record->Size > SD_ROM_MAX_SIZE_KB * 1024UL &&
        (audio_profile == AUDIO_PROFILE_MSX_MUSIC || audio_profile >= AUDIO_PROFILE_OPL4_22K)) {
        return 0;
    }
    if (audio_profile == AUDIO_PROFILE_SN76489_FRANKY) {
        unsigned char mapper_code = record_mapper_code(record->Mapper);
        return !record_is_folder(record) && (mapper_code <= 18 || mapper_code == 22 || mapper_code == 23);
    }
    if (audio_profile >= AUDIO_PROFILE_SCC && audio_profile <= AUDIO_PROFILE_SCC_PLUS) {
        return record_supports_scc_audio(record);
    }
    if (audio_profile >= AUDIO_PROFILE_SCC_EXTERNAL && audio_profile <= AUDIO_PROFILE_SCC_PLUS_EXTERNAL) {
        return record_supports_external_scc_audio(record);
    }
    if (audio_profile >= AUDIO_PROFILE_MEGARAM_SCC && audio_profile <= AUDIO_PROFILE_MEGARAM_SCC_PLUS) {
        unsigned char mapper_code = record_mapper_code(record->Mapper);
        return mapper_code >= 19 && mapper_code <= 21;
    }
    if ((audio_profile >= AUDIO_PROFILE_YM2151_SFG05 && audio_profile <= AUDIO_PROFILE_YM2151_SFG01) ||
        (audio_profile >= AUDIO_PROFILE_YM2151_SFG05_4MHZ && audio_profile <= AUDIO_PROFILE_YM2151_SFG01_4MHZ)) {
        return record_supports_msx_music(record);
    }
    if (audio_profile == AUDIO_PROFILE_DUAL_PSG) {
        return record_supports_dual_psg(record);
    }
    if (audio_profile == AUDIO_PROFILE_OPL4_22K || audio_profile == AUDIO_PROFILE_OPL4_STD ||
        audio_profile == AUDIO_PROFILE_AUTO) {
        return record_supports_opl4(record);
    }
    if (audio_profile == AUDIO_PROFILE_MAKOTO_OPNA) {
        return record_supports_makoto(record);
    }
    if (audio_profile == AUDIO_PROFILE_MSX_AUDIO || audio_profile == AUDIO_PROFILE_MSX_STEREO) {
        return record_supports_msxaudio(record);
    }
    if (audio_profile == AUDIO_PROFILE_MSX_MUSIC) {
        unsigned char mapper_code = record_mapper_code(record->Mapper);
        return record_supports_msx_music(record) || mapper_code == 19 || mapper_code == 20;
    }
    return 0;
}

static unsigned char default_audio_profile(const ROMRecord *record) {
    if (current_wavegame_rom) {
        return AUDIO_PROFILE_NONE;
    }
    return record_supports_scc_audio(record) ? AUDIO_PROFILE_SCC : AUDIO_PROFILE_NONE;
}

static unsigned char sanitize_audio_profile(const ROMRecord *record, unsigned char audio_profile) {
    if (audio_profile_is_supported(record, audio_profile)) {
        return audio_profile;
    }
    return default_audio_profile(record);
}

static unsigned char next_audio_profile(const ROMRecord *record, unsigned char audio_profile, int dir) {
    static const unsigned char audio_profiles[] = {
        AUDIO_PROFILE_NONE,
        AUDIO_PROFILE_AUTO,
        AUDIO_PROFILE_SCC,
        AUDIO_PROFILE_SCC_PLUS,
        AUDIO_PROFILE_SCC_EXTERNAL,
        AUDIO_PROFILE_SCC_PLUS_EXTERNAL,
        AUDIO_PROFILE_MEGARAM_SCC,
        AUDIO_PROFILE_MEGARAM_SCC_PLUS,
        AUDIO_PROFILE_YM2151_SFG05,
        AUDIO_PROFILE_YM2151_SFG01,
        AUDIO_PROFILE_YM2151_SFG05_4MHZ,
        AUDIO_PROFILE_YM2151_SFG01_4MHZ,
        AUDIO_PROFILE_DUAL_PSG,
        AUDIO_PROFILE_MSX_MUSIC,
        AUDIO_PROFILE_SN76489_FRANKY,
        AUDIO_PROFILE_OPL4_STD,
        AUDIO_PROFILE_OPL4_22K,
        AUDIO_PROFILE_MAKOTO_OPNA,
        AUDIO_PROFILE_MSX_AUDIO,
        AUDIO_PROFILE_MSX_STEREO
    };
    const unsigned int audio_count = (unsigned int)(sizeof(audio_profiles) / sizeof(audio_profiles[0]));
    int current = -1;

    for (unsigned int i = 0; i < audio_count; i++) {
        if (audio_profiles[i] == audio_profile) {
            current = (int)i;
            break;
        }
    }
    if (current < 0) {
        current = 0;
    }

    for (unsigned int step = 0; step < audio_count; step++) {
        current += dir;
        if (current < 0) {
            current = (int)(audio_count - 1);
        } else if ((unsigned int)current >= audio_count) {
            current = 0;
        }
        if (audio_profile_is_supported(record, audio_profiles[current])) {
            return audio_profiles[current];
        }
    }

    return AUDIO_PROFILE_NONE;
}

static void build_audio_text(const ROMRecord *record, unsigned char audio_profile, char *out, size_t out_size) {
    const char *audio_label = "None";
    if (!out || out_size == 0) {
        return;
    }
    audio_profile = sanitize_audio_profile(record, audio_profile);
    if (audio_profile == AUDIO_PROFILE_SN76489_FRANKY) {
        audio_label = "SN76489 Franky";
    } else if (audio_profile == AUDIO_PROFILE_SCC) {
        audio_label = "SCC";
    } else if (audio_profile == AUDIO_PROFILE_SCC_PLUS) {
        audio_label = "SCC+";
    } else if (audio_profile == AUDIO_PROFILE_SCC_EXTERNAL) {
        audio_label = "External SCC";
    } else if (audio_profile == AUDIO_PROFILE_SCC_PLUS_EXTERNAL) {
        audio_label = "External SCC+";
    } else if (audio_profile == AUDIO_PROFILE_MEGARAM_SCC) {
        audio_label = "MegaRAM SCC";
    } else if (audio_profile == AUDIO_PROFILE_MEGARAM_SCC_PLUS) {
        audio_label = "MegaRAM SCC+";
    } else if (audio_profile == AUDIO_PROFILE_YM2151_SFG05) {
        audio_label = "YM2164 SFG05";
    } else if (audio_profile == AUDIO_PROFILE_YM2151_SFG01) {
        audio_label = "YM2151 SFG01";
    } else if (audio_profile == AUDIO_PROFILE_YM2151_SFG05_4MHZ) {
        audio_label = "YM2164 SFG05 4MHZ";
    } else if (audio_profile == AUDIO_PROFILE_YM2151_SFG01_4MHZ) {
        audio_label = "YM2151 SFG01 4MHZ";
    } else if (audio_profile == AUDIO_PROFILE_DUAL_PSG) {
        audio_label = "Dual PSG";
    } else if (audio_profile == AUDIO_PROFILE_MSX_MUSIC) {
        audio_label = "FMPAC/MSX-MUSIC";
    } else if (audio_profile == AUDIO_PROFILE_AUTO) {
        audio_label = "AUTO (BETA)";
    } else if (audio_profile == AUDIO_PROFILE_OPL4_STD) {
        audio_label = "YMF278B OPL4";
    } else if (audio_profile == AUDIO_PROFILE_OPL4_22K) {
        audio_label = "YMF278B OPL4 (OVERCLOCK)";
    } else if (audio_profile == AUDIO_PROFILE_MAKOTO_OPNA) {
        audio_label = "Makoto YM2608";
    } else if (audio_profile == AUDIO_PROFILE_MSX_AUDIO) {
        audio_label = "MSX-AUDIO";
    } else if (audio_profile == AUDIO_PROFILE_MSX_STEREO) {
        audio_label = "MSX-STEREO (BETA)";
    }
    strncpy(out, audio_label, out_size - 1);
    out[out_size - 1] = '\0';
}
