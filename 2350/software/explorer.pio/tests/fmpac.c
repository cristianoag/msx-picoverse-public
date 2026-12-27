#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>

#define FMPAC_BIOS_SIZE 65536u
#define MSX_MUSIC_PORT_REG 0x7Cu
#define MSX_MUSIC_PORT_DATA 0x7Du
#define atrace_note_opll_write(...) ((void)0)
#define atrace_note_fmpac_ctl(...) ((void)0)

typedef struct { uint8_t segment; } sunrise_ide_t;
typedef struct { uint8_t Mapper; unsigned long Size; } ROMRecord;
#define SD_ROM_MAX_SIZE_KB 4096
static uint8_t cur_wifi_enabled, current_wavegame_rom, cur_is_dsk, cur_megaram_enabled;
static uint16_t fm_writes[16];
static unsigned fm_count, mapper_count, megaram_count, bank_count, ide_count;
static uint32_t mapper_offset;
static uint8_t mapper_data;
static struct { uint16_t addr; uint8_t data; } writes[16];
static unsigned write_head, write_tail;

static uint8_t record_mapper_code(uint8_t mapper) { return mapper & 0x1Fu; }
static int record_is_folder(const ROMRecord *record) { return (record->Mapper & 0x40u) != 0; }
static void msx_music_write_io(uint8_t port, uint8_t data) {
    assert(fm_count < 16);
    fm_writes[fm_count++] = ((uint16_t)port << 8) | data;
}
static bool pio_try_get_write(uint16_t *addr, uint8_t *data) {
    if (write_tail == write_head) return false;
    *addr = writes[write_tail].addr;
    *data = writes[write_tail++].data;
    return true;
}

// MSX I/O bus captor. The standalone FM-PAC loop drains this on Core 0: the
// hardware FIFO is only eight entries deep, so it has to be emptied by the loop
// that polls continuously rather than by the audio core.
static struct { uint16_t addr; uint8_t data; } io_writes[16];
static unsigned io_write_head, io_write_tail;
static unsigned io_reads_pending, io_read_responses;
static unsigned io_psg_count;
static struct { int pio_read; int sm_io_read; } msx_io_bus = { .pio_read = 0x5A5A, .sm_io_read = 0x5A };

static bool pio_try_get_io_write(uint16_t *addr, uint8_t *data) {
    if (io_write_tail == io_write_head) return false;
    *addr = io_writes[io_write_tail].addr;
    *data = io_writes[io_write_tail++].data;
    return true;
}
static bool pio_try_get_io_read(uint16_t *addr) {
    if (io_reads_pending == 0u) return false;
    io_reads_pending--;
    *addr = 0x00a2u;
    return true;
}
static void enqueue_io(uint16_t addr, uint8_t data) {
    assert(io_write_head < 16);
    io_writes[io_write_head].addr = addr;
    io_writes[io_write_head++].data = data;
}
static bool main_psg_handle_io_write(uint8_t port, uint8_t data) {
    (void)data;
    if (port == 0xA0u || port == 0xA1u) { io_psg_count++; return true; }
    return false;
}
static void enqueue(uint16_t addr, uint8_t data) {
    assert(write_head < 16);
    writes[write_head].addr = addr;
    writes[write_head++].data = data;
}
static void wifi_handle_mem_write(uint16_t addr, uint8_t data) { (void)addr; (void)data; }
static void sunrise_ide_handle_write(sunrise_ide_t *ide, uint16_t addr, uint8_t data) {
    assert(addr >= 0x4000u && addr <= 0x7FFFu);
    ide->segment = data;
    ide_count++;
}
static void mapper_write_byte(uint32_t offset, uint8_t data) {
    mapper_offset = offset;
    mapper_data = data;
    mapper_count++;
}
static void megaram_write_byte(uint16_t addr, uint8_t data, uint8_t *banks) {
    (void)data; (void)banks;
    assert(addr >= 0x4000u && addr <= 0xBFFFu);
    megaram_count++;
}
static void megaram_bank_switch_write(uint16_t addr, uint8_t data, uint8_t *banks) {
    (void)data; (void)banks;
    assert(addr >= 0x4000u && addr <= 0xBFFFu);
    bank_count++;
}

typedef struct { uint8_t *ram_ptr; uint32_t ram_size, max_written; } c2_state_t;
#define SYSTEM_AUDIO_PROFILE_MSX_MUSIC 1
static int system_audio_profile = SYSTEM_AUDIO_PROFILE_MSX_MUSIC, scc_instance;
static unsigned c2_count, scc_count, sfg_count;
static bool c2_addr_is_regwin(c2_state_t *c2, uint16_t addr) { (void)c2; return addr == 0x4F80; }
static void c2_reg_write(c2_state_t *c2, uint16_t addr, uint8_t data) {
    (void)c2; (void)addr; (void)data; c2_count++;
}
static void SCC_write(int *scc, uint16_t addr, uint8_t data) {
    (void)scc; (void)addr; (void)data; scc_count++;
}
static void bios_slot_write(uint16_t addr, uint8_t data) { (void)addr; (void)data; sfg_count++; }
static void c2_bank_switch_write(c2_state_t *c2, uint16_t addr, uint8_t data) {
    (void)c2; (void)addr; (void)data;
}
static bool c2_decode_addr(c2_state_t *c2, uint16_t addr, uint8_t *bank, uint32_t *linear) {
    (void)c2; (void)addr; (void)bank; (void)linear; return false;
}
static bool c2_bank_is_ram(c2_state_t *c2, uint8_t bank) { (void)c2; (void)bank; return false; }
static bool c2_bank_is_we(c2_state_t *c2, uint8_t bank) { (void)c2; (void)bank; return false; }
static void c2_flash_cmd_write(c2_state_t *c2, uint16_t addr, uint8_t data) {
    (void)c2; (void)addr; (void)data;
}

#define debug_trace(...) ((void)0)
static uint8_t game_rom[512 * 1024], flash_rom[256 * 1024];
static struct { int pio; unsigned sm_read; } msx_bus;
static jmp_buf game_read_done;
static unsigned late_write_case, read_captures;
static uint32_t game_read_token;
static void fmpac_wait_for_expanded_bootstrap(void) {}
// ASC16X-FR device seen by the game loops: it records what reaches it.
typedef struct { uint8_t idle_work; } fr_state_t;
static fr_state_t fr_state;
static const char *fr_rom_name = "fr";
static unsigned fr_writes, fr_reads, fr_services, fr_setups;
static bool fr_setup_ok = true, fr_last_writable;
static bool ascii16x_flash_setup(uint32_t offset, const char *name, bool writable) {
    (void)offset; (void)name; fr_setups++; fr_last_writable = writable; return fr_setup_ok;
}
static void fr_game_write(uint16_t addr, uint8_t data) { (void)addr; (void)data; fr_writes++; }
static bool fr_game_read(uint16_t addr, uint8_t *data) { (void)addr; fr_reads++; *data = 0x6E; return true; }
static void fr_service(bool bus_busy) { (void)bus_busy; fr_services++; }
static void msx_pio_bus_init(void) {}
static void start_msx_music_audio_output(void) {}
static void tight_loop_contents(void) {}
static void prepare_rom_source(uint32_t offset, bool cache, uint32_t limit,
                               const uint8_t **base, uint32_t *length) {
    (void)offset; (void)cache; (void)limit;
    *base = game_rom;
    *length = sizeof(game_rom);
}
static bool pio_sm_is_rx_fifo_empty(int pio, unsigned sm) { (void)pio; (void)sm; return false; }
static uint32_t pio_sm_get(int pio, unsigned sm) {
    (void)pio; (void)sm;
    assert(++read_captures == 1);
    // Model a write captor publishing the preceding bus write after the
    // first empty-FIFO check but before the read address is consumed.
    if (late_write_case == 0) {
        enqueue(0xFFFF, 3 << 2);
        return 0x4018;
    }
    if (late_write_case == 1) {
        enqueue(0x6000, 3);
        return 0x4000;
    }
    if (late_write_case == 3) return 0x4000; // boot read, no bank write first
    enqueue(0xFFFF, 0x55);
    return 0xFFFF;
}
static uint32_t pio_build_token(bool mapped, uint8_t data) { return (mapped ? 0x100u : 0) | data; }
static void pio_sm_put_blocking(int pio, unsigned sm, uint32_t token) {
    (void)sm;
    // I/O read responses are counted; only a memory read response ends the
    // game loop under test.
    if (pio == msx_io_bus.pio_read) { io_read_responses++; return; }
    game_read_token = token;
    longjmp(game_read_done, 1);
}
static uint8_t read_rom_byte(const uint8_t *base, uint32_t offset) {
    assert(offset < sizeof(game_rom));
    return base[offset];
}

#include "fmpac-production.h"

static void test_game_read_ordering(void) {
    for (unsigned bank = 0; bank < 64; bank++)
        memset(game_rom + bank * 8192, bank, 8192);
    memcpy(flash_rom + FMPAC_BIOS_FLASH_OFFSET + 0x18, "PAC2OPLL", 8);
    const uint32_t expected[] = {0x150, 0x103, 0x1AA};
    for (late_write_case = 0; late_write_case < 3; late_write_case++) {
        write_head = write_tail = read_captures = 0;
        if (setjmp(game_read_done) == 0)
            loadrom_fmpac(0, true, 5);
        assert(game_read_token == expected[late_write_case]);
        assert(write_head == write_tail);
    }
    puts("PASS: production game loop commits late subslot/bank writes before BIOS, ROM and FFFF reads");
}

// The standalone FM-PAC loop must drain the MSX I/O captor on Core 0. That FIFO
// is eight entries deep and a Z80 OUT burst fills it in roughly 35 us, so
// leaving it to the audio core - which could only drain it once per rendered
// sample, and not at all while swapping buffers - silently lost bursts of FM
// register writes. It is why the same game sounded correct under a Nextor
// SYSTEM ROM, whose bus loop always serviced I/O on Core 0, and wrong when
// launched directly from Explorer.
static void test_game_services_io_bus(void) {
    write_head = write_tail = read_captures = 0;
    io_write_head = io_write_tail = 0;
    io_reads_pending = io_read_responses = 0;
    fm_count = 0;
    io_psg_count = 0;
    late_write_case = 0;

    // A YM2413 register write (address + data) and a PSG write arriving on the
    // I/O bus, plus an I/O read the cartridge has to answer.
    enqueue_io(0x007C, 0x30);
    enqueue_io(0x007D, 0x1F);
    enqueue_io(0x00A0, 0x07);
    io_reads_pending = 1;

    if (setjmp(game_read_done) == 0)
        loadrom_fmpac(0, true, 5);

    assert(io_write_head == io_write_tail);
    assert(fm_count == 2 && fm_writes[0] == 0x7C30 && fm_writes[1] == 0x7D1F);
    assert(io_psg_count == 1);
    assert(io_read_responses == 1);
    puts("PASS: standalone game loop services the MSX I/O captor on Core 0 (FM, PSG and reads)");
}

static void test_profiles(void) {
    const uint8_t variants[] = {10, 11, 15, 16, 17, 18, 19, 20};
    for (unsigned i = 0; i < sizeof(variants); i++) {
        ROMRecord record = {variants[i], 0};
        assert(resolve_audio_mode(record.Mapper, AUDIO_PROFILE_MSX_MUSIC) == AUDIO_MODE_MSX_MUSIC);
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
        record.Mapper |= 0x80u;
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
        cur_wifi_enabled = 1;
        assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
        cur_wifi_enabled = 0;
        assert(resolve_audio_mode(variants[i], AUDIO_PROFILE_NONE) == AUDIO_MODE_NONE);
    }
    ROMRecord record = {21, 0};
    assert(record_disables_psg(&record));
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
    assert(resolve_audio_mode(21, AUDIO_PROFILE_MSX_MUSIC) == AUDIO_MODE_NONE);
    assert(resolve_audio_mode(19, AUDIO_PROFILE_MEGARAM_SCC) == AUDIO_MODE_MEGARAM_SCC);
    assert(resolve_audio_mode(20, AUDIO_PROFILE_MEGARAM_SCC_PLUS) == AUDIO_MODE_MEGARAM_SCC_PLUS);
    assert(resolve_audio_mode(11, AUDIO_PROFILE_SCC_EXTERNAL) == AUDIO_MODE_SCC_EXTERNAL);
    assert(resolve_audio_mode(17, AUDIO_PROFILE_YM2151_SFG05) == AUDIO_MODE_YM2151_SFG05);
    record.Mapper = MAPPER_PICOAMP;
    assert(record_is_system_rom(&record) && record_disables_psg(&record));
    for (uint8_t profile = 0; profile <= AUDIO_PROFILE_AUTO; profile++) {
        assert(audio_profile_is_supported(&record, profile) == (profile == AUDIO_PROFILE_NONE));
        assert(resolve_audio_mode(MAPPER_PICOAMP, profile) == AUDIO_MODE_NONE);
    }
    record.Mapper = 1;
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
    assert(resolve_audio_mode(1, AUDIO_PROFILE_MSX_MUSIC) == AUDIO_MODE_MSX_MUSIC);
    // Neo-16 is a plain game mapper: it takes every cartridge-side profile.
    record.Mapper = 9;
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_DUAL_PSG));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_SCC_EXTERNAL));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_YM2151_SFG05));
    assert(resolve_audio_mode(9, AUDIO_PROFILE_MSX_MUSIC) == AUDIO_MODE_MSX_MUSIC);
    assert(resolve_audio_mode(9, AUDIO_PROFILE_DUAL_PSG) == AUDIO_MODE_DUAL_PSG);
    assert(!record_is_system_rom(&record));    for (uint8_t mapper = 1; mapper <= MAPPER_DSK; ++mapper) {
        record.Mapper = mapper;
        bool franky = mapper <= 18 || mapper == 22 || mapper == 23;
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_SN76489_FRANKY) == franky);
        assert((resolve_audio_mode(mapper, AUDIO_PROFILE_SN76489_FRANKY) == AUDIO_MODE_SN76489_FRANKY) == franky);
        assert(!audio_profile_is_supported(&record, 14));
        assert(resolve_audio_mode(mapper, 14) == AUDIO_MODE_NONE);
        assert(sanitize_audio_profile(&record, 14) == default_audio_profile(&record));
        // OPL4 / MoonSound (22 kHz): the game ROMs of the external game loop
        // (ASCII16-X FR included), the Nextor Sunrise SYSTEM ROMs and DSKs. Not
        // Carnivore2 or MegaRAM (no PSRAM left for the 2 MB sample RAM) or PicoAmp.
        bool opl4_game = (mapper >= 1 && mapper <= 9) || mapper == 12 || mapper == 13 || mapper == 14 || mapper == 22;
        bool opl4 = opl4_game || mapper == 10 || mapper == 11 || mapper == 15 || mapper == 16 || mapper == MAPPER_DSK;
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_OPL4_22K) == opl4);
        assert((resolve_audio_mode(mapper, AUDIO_PROFILE_OPL4_22K) == AUDIO_MODE_OPL4_22K) == opl4);
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_OPL4_STD) == opl4);
        assert((resolve_audio_mode(mapper, AUDIO_PROFILE_OPL4_STD) == AUDIO_MODE_OPL4_22K) == opl4);
        // The Makoto YM2608 answers plain I/O ports: the OPL4 game ROMs plus
        // Sunrise/Carnivore2 SYSTEM ROMs and DSKs; never MegaRAM.
        bool makoto = opl4_game || mapper == 10 || mapper == 11 || (mapper >= 15 && mapper <= 18) || mapper == MAPPER_DSK;
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MAKOTO_OPNA) == makoto);
        assert((resolve_audio_mode(mapper, AUDIO_PROFILE_MAKOTO_OPNA) == AUDIO_MODE_MAKOTO_OPNA) == makoto);
        // MSX-AUDIO (Y8950) needs only I/O ports and 256 KB of ADPCM RAM: game
        // ROMs, Sunrise/Carnivore2 SYSTEM ROMs and DSKs, like the Makoto.
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_AUDIO) == makoto);
        assert((resolve_audio_mode(mapper, AUDIO_PROFILE_MSX_AUDIO) == AUDIO_MODE_MSX_AUDIO) == makoto);
        // MSX-STEREO needs the same two things and no BIOS subslot, so none of
        // the MSX-AUDIO rules came from the BIOS: the same entries, nothing more.
        assert(AUDIO_PROFILE_AUTO == 20u);
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_AUTO) == opl4);
        assert((resolve_audio_mode(mapper, AUDIO_PROFILE_AUTO) == AUDIO_MODE_AUTO) == opl4);
        assert(AUDIO_PROFILE_MSX_STEREO == 19u);
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_STEREO) == makoto);
        assert((resolve_audio_mode(mapper, AUDIO_PROFILE_MSX_STEREO) == AUDIO_MODE_MSX_STEREO) == makoto);
        assert(msxaudio_mapper_supported((uint8_t)mapper) == makoto);
    }
    // ASC16X-FR must always save: above 4 MB it is not offered with MSX-MUSIC or
    // the FM chips (no PSRAM for the array next to their cache/sample RAM); the
    // SRAM-cached profiles and plain ASC16X, which only presents the flash, keep
    // every profile.
    record.Mapper = MAPPER_ASCII16X_FR;
    record.Size = 4194304UL;
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_OPL4_22K));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_AUDIO));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_STEREO));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
    record.Size = 8388608UL;
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_OPL4_22K));
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_OPL4_STD));
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_MAKOTO_OPNA));
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_AUDIO));
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_STEREO));
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_SCC_EXTERNAL));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_YM2151_SFG05));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_SN76489_FRANKY));
    record.Mapper = 12;
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_OPL4_22K));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_STEREO));
    assert(audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
    record.Size = 0;
    record.Mapper = 1;
    unsigned seen = 0;
    uint8_t profile = AUDIO_PROFILE_NONE;
    do {
        profile = next_audio_profile(&record, profile, 1);
        if (profile == AUDIO_PROFILE_SN76489_FRANKY) seen |= 1;
        if (profile == AUDIO_PROFILE_OPL4_22K) seen |= 2;
        if (profile == AUDIO_PROFILE_MAKOTO_OPNA) seen |= 4;
        if (profile == AUDIO_PROFILE_MSX_AUDIO) seen |= 8;
        if (profile == AUDIO_PROFILE_OPL4_STD) seen |= 16;
        if (profile == AUDIO_PROFILE_MSX_STEREO) seen |= 32;
        assert(profile != 14);
    } while (profile != AUDIO_PROFILE_NONE);
    assert(seen == 63);
    // MSX-STEREO is cycled right after MSX-AUDIO and before the list wraps.
    assert(next_audio_profile(&record, AUDIO_PROFILE_MSX_AUDIO, 1) == AUDIO_PROFILE_MSX_STEREO);
    assert(next_audio_profile(&record, AUDIO_PROFILE_MSX_STEREO, 1) == AUDIO_PROFILE_NONE);
    assert(next_audio_profile(&record, AUDIO_PROFILE_MSX_STEREO, -1) == AUDIO_PROFILE_MSX_AUDIO);
    assert(next_audio_profile(&record, AUDIO_PROFILE_NONE, -1) == AUDIO_PROFILE_MSX_STEREO);
    char label[32];
    assert(next_audio_profile(&record, AUDIO_PROFILE_NONE, 1) == AUDIO_PROFILE_AUTO);
    build_audio_text(&record, AUDIO_PROFILE_AUTO, label, sizeof(label));
    assert(strcmp(label, "AUTO (BETA)") == 0);
    build_audio_text(&record, AUDIO_PROFILE_MSX_AUDIO, label, sizeof(label));
    assert(strcmp(label, "MSX-AUDIO") == 0);
    build_audio_text(&record, AUDIO_PROFILE_MSX_STEREO, label, sizeof(label));
    assert(strcmp(label, "MSX-STEREO (BETA)") == 0);
    build_audio_text(&record, AUDIO_PROFILE_OPL4_22K, label, sizeof(label));
    assert(strcmp(label, "YMF278B OPL4 (OVERCLOCK)") == 0);
    build_audio_text(&record, AUDIO_PROFILE_OPL4_STD, label, sizeof(label));
    assert(strcmp(label, "YMF278B OPL4") == 0);
    build_audio_text(&record, AUDIO_PROFILE_MAKOTO_OPNA, label, sizeof(label));
    assert(strstr(label, "Makoto"));
    build_audio_text(&record, AUDIO_PROFILE_SN76489_FRANKY, label, sizeof(label));
    assert(strstr(label, "SN76489 Franky"));
    build_audio_text(&record, 14, label, sizeof(label));
    assert(strstr(label, "None"));
    cur_wifi_enabled = 1;
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_SN76489_FRANKY));
    cur_wifi_enabled = 0;

    // .DSK (mapper 23, SD): every cartridge-side profile a Sunrise SYSTEM entry
    // offers (External SCC/SCC+, MSX-MUSIC, YM2151/SFG at both clocks, Dual
    // PSG), in the menu and at launch; not the native SCC/SCC+ (game mapper)
    // or MegaRAM SCC profiles. The menu's "1MB Mapper" row reuses
    // cur_wifi_enabled and must not block them.
    const uint8_t dsk_profiles[] = {
        AUDIO_PROFILE_SCC, AUDIO_PROFILE_SCC_PLUS, AUDIO_PROFILE_SCC_EXTERNAL, AUDIO_PROFILE_SCC_PLUS_EXTERNAL,
        AUDIO_PROFILE_MEGARAM_SCC, AUDIO_PROFILE_MEGARAM_SCC_PLUS, AUDIO_PROFILE_YM2151_SFG05, AUDIO_PROFILE_YM2151_SFG01,
        AUDIO_PROFILE_YM2151_SFG05_4MHZ, AUDIO_PROFILE_YM2151_SFG01_4MHZ, AUDIO_PROFILE_DUAL_PSG, AUDIO_PROFILE_MSX_MUSIC,
        AUDIO_PROFILE_SN76489_FRANKY, AUDIO_PROFILE_OPL4_22K, AUDIO_PROFILE_OPL4_STD, AUDIO_PROFILE_MSX_AUDIO,
        AUDIO_PROFILE_MSX_STEREO
    };
    record.Mapper = (uint8_t)(MAPPER_DSK | 0x80u);
    cur_is_dsk = 1;
    for (unsigned mapper_on = 0; mapper_on < 2; mapper_on++) {
        cur_wifi_enabled = (uint8_t)mapper_on;
        for (unsigned i = 0; i < sizeof(dsk_profiles); i++) {
            uint8_t profile = dsk_profiles[i];
            bool dsk_audio = profile != AUDIO_PROFILE_SCC && profile != AUDIO_PROFILE_SCC_PLUS &&
                             profile != AUDIO_PROFILE_MEGARAM_SCC && profile != AUDIO_PROFILE_MEGARAM_SCC_PLUS;
            assert(audio_profile_is_supported(&record, profile) == dsk_audio);
            assert(dsk_audio_mode_supported(resolve_audio_mode(MAPPER_DSK, profile), false) == dsk_audio);
        }
        assert(audio_profile_is_supported(&record, AUDIO_PROFILE_NONE));
    }
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_SCC_EXTERNAL) == AUDIO_MODE_SCC_EXTERNAL);
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_SCC_PLUS_EXTERNAL) == AUDIO_MODE_SCC_PLUS_EXTERNAL);
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_MSX_MUSIC) == AUDIO_MODE_MSX_MUSIC);
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_DUAL_PSG) == AUDIO_MODE_DUAL_PSG);
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_YM2151_SFG05) == AUDIO_MODE_YM2151_SFG05);
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_YM2151_SFG05_4MHZ) == AUDIO_MODE_YM2151_SFG05);
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_YM2151_SFG01) == AUDIO_MODE_YM2151_SFG01);
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_YM2151_SFG01_4MHZ) == AUDIO_MODE_YM2151_SFG01);
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_SN76489_FRANKY) == AUDIO_MODE_SN76489_FRANKY);
    assert(!dsk_audio_mode_supported(AUDIO_MODE_NONE, false));
    // With Megaram on, only the profiles the Nextor MegaRAM loaders serve are
    // offered (MSX-MUSIC, MegaRAM SCC/SCC+), in the menu and at launch, with
    // the 1MB Mapper row off or on.
    cur_megaram_enabled = 1;
    for (unsigned mapper_on = 0; mapper_on < 2; mapper_on++) {
        cur_wifi_enabled = (uint8_t)mapper_on;
        for (unsigned i = 0; i < sizeof(dsk_profiles); i++) {
            uint8_t profile = dsk_profiles[i];
            bool mega_audio = profile == AUDIO_PROFILE_MSX_MUSIC || profile == AUDIO_PROFILE_MEGARAM_SCC ||
                              profile == AUDIO_PROFILE_MEGARAM_SCC_PLUS;
            assert(audio_profile_is_supported(&record, profile) == mega_audio);
            assert(dsk_audio_mode_supported(resolve_audio_mode(MAPPER_DSK, profile), true) == mega_audio);
        }
    }
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_MEGARAM_SCC) == AUDIO_MODE_MEGARAM_SCC);
    assert(resolve_audio_mode(MAPPER_DSK, AUDIO_PROFILE_MEGARAM_SCC_PLUS) == AUDIO_MODE_MEGARAM_SCC_PLUS);
    assert(sanitize_audio_profile(&record, AUDIO_PROFILE_DUAL_PSG) == AUDIO_PROFILE_NONE);
    assert(!dsk_audio_mode_supported(AUDIO_MODE_NONE, true));
    cur_megaram_enabled = 0;
    // The DSK rule must not leak to other system entries: Nextor + MegaRAM
    // (19) still has no Dual PSG/SFG, standalone MegaRAM (21) no MSX-MUSIC.
    cur_is_dsk = 0;
    cur_wifi_enabled = 0;
    record.Mapper = 19;
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_DUAL_PSG));
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_YM2151_SFG05));
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_SCC_EXTERNAL));
    record.Mapper = 21;
    assert(!audio_profile_is_supported(&record, AUDIO_PROFILE_MSX_MUSIC));
    puts("PASS: .DSK offers External SCC/SCC+, MSX-MUSIC, SFG05/SFG01 (both clocks) and Dual PSG, with or without the 1MB Mapper option");
}

static void test_fmpac(void) {
    static uint8_t bios[FMPAC_BIOS_SIZE];
    for (unsigned bank = 0; bank < 4; bank++) memset(bios + bank * 16384, bank + 1, 16384);
    fmpac_state_t pac = {.control = 0x10};
    for (unsigned bank = 0; bank < 4; bank++) {
        fmpac_handle_write(&pac, 0x7FF7, bank | 0xFC);
        assert(fmpac_handle_read(&pac, bios, 0x7FF7) == bank);
        assert(fmpac_handle_read(&pac, bios, 0x4000) == bank + 1);
        assert(fmpac_handle_read(&pac, bios, 0x7FFF) == bank + 1);
    }
    fmpac_handle_write(&pac, 0x4000, 0xA5);
    assert(fmpac_handle_read(&pac, bios, 0x4000) == 4);
    fmpac_handle_write(&pac, 0x5FFE, 0x4D);
    fmpac_handle_write(&pac, 0x5FFF, 0x69);
    fmpac_handle_write(&pac, 0x4000, 0xA5);
    fmpac_handle_write(&pac, 0x5FFD, 0x5A);
    assert(fmpac_handle_read(&pac, bios, 0x4000) == 0xA5);
    assert(fmpac_handle_read(&pac, bios, 0x5FFD) == 0x5A);
    assert(fmpac_handle_read(&pac, bios, 0x6000) == 4);
    fmpac_handle_write(&pac, 0x5FFF, 0);
    assert(fmpac_handle_read(&pac, bios, 0x4000) == 4);
    fmpac_handle_write(&pac, 0x7FF6, 0x11);
    assert(fmpac_handle_read(&pac, bios, 0x7FF6) == 0x11);
    assert(fmpac_handle_read(&pac, bios, 0x3FFF) == 0xFF);
    assert(fmpac_handle_read(&pac, bios, 0x8000) == 0xFF);
    fmpac_handle_write(&pac, 0x7FF4, 0x20);
    fmpac_handle_write(&pac, 0x7FF5, 0x15);
    assert(fm_count == 2 && fm_writes[0] == 0x7C20 && fm_writes[1] == 0x7D15);
}

static void test_bus(void) {
    sunrise_ide_t ide = {0};
    sunrise_fmpac_bus_t bus = {
        .ide = &ide, .mapper_reg = {3, 2, 1, 0},
        .nextor_subslot = 0, .mapper_subslot = 1, .fmpac_subslot = 2,
        .mapper_enable = true, .megaram_enable = true
    };
    enqueue(0xFFFF, 0);
    enqueue(0x7FFF, 7);
    enqueue(0xFFFF, 2 << 2);
    enqueue(0x7FF7, 3);
    sunrise_fmpac_drain_writes(&bus);
    assert(ide_count == 1 && ide.segment == 7 && system_fmpac.page == 3);
    assert(bus.subslot_reg == (2 << 2));

    write_head = write_tail = 0;
    enqueue(0xFFFF, 1 << 2);
    enqueue(0x4123, 0xA5);
    enqueue(0xFFFF, 3 << 2);
    enqueue(0x6000, 4);
    sunrise_fmpac_drain_writes(&bus);
    assert(mapper_count == 1 && mapper_offset == 2 * 16384 + 0x123 && mapper_data == 0xA5);
    assert(bank_count == 1 && megaram_count == 0);
    bus.megaram_write_enabled = true;
    write_head = write_tail = 0;
    enqueue(0x6000, 0x55);
    sunrise_fmpac_drain_writes(&bus);
    assert(megaram_count == 1);
    bus.mapper_enable = bus.megaram_enable = false;
    write_head = write_tail = 0;
    enqueue(0x6000, 0x56);
    enqueue(0xFFFF, 1 << 2);
    enqueue(0x4123, 0x56);
    sunrise_fmpac_drain_writes(&bus);
    assert(megaram_count == 1 && mapper_count == 1);
}

static void test_c2_bus(void) {
    c2_state_t c2 = {0};
    sunrise_ide_t ide = {0};
    uint8_t mapper[4] = {3, 2, 1, 0}, subslot = 0;
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0x4F80, 1);
    assert(c2_count == 1);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0xFFFF, 1 << 2);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0x7FFF, 5);
    assert(ide.segment == 5);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0xFFFF, 2 << 2);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0x4567, 0x42);
    assert(mapper_offset == 2 * 16384 + 0x567 && mapper_data == 0x42);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0xFFFF, 3 << 2);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0x7FF7, 1);
    assert(system_fmpac.page == 1);
    unsigned before = fm_count;
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0x7FF4, 0x30);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0x7FF5, 0x25);
    assert(fm_count == before + 2 && fm_writes[before] == 0x7C30 && fm_writes[before + 1] == 0x7D25);
    system_audio_profile = 0;
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, false, 0x7FF5, 0x26);
    assert(fm_count == before + 2);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, true, false, 0x7FF5, 0x26);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, false, true, 0x7FF5, 0x26);
    assert(scc_count == 1 && sfg_count == 1 && fm_count == before + 2);
    // External SCC lives only in subslot 3: C2 RAM/flash (subslot 0) must not alias it.
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, true, false, 0xFFFF, 0);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, true, false, 0x9000, 0x3F);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, true, false, 0x9800, 0x11);
    c2_handle_memory_write(&c2, &ide, mapper, &subslot, true, false, 0xBFFE, 0x20);
    assert(scc_count == 1);
}

static void test_sunrise_mapper_bus(void) {
    sunrise_ide_t ide = {0};
    sunrise_mapper_bus_t bus = { .ide = &ide, .mapper_reg = {3, 2, 1, 0}, .subslot_reg = 0x10u };
    unsigned map0 = mapper_count, ide0 = ide_count;
    write_head = write_tail = 0;
    // Page 1 on Nextor (subslot 0), page 2 on the mapper (subslot 1).
    enqueue(0x7FFF, 3);
    enqueue(0x8123, 0x44);
    sunrise_mapper_drain_writes(&bus);
    assert(ide_count == ide0 + 1 && ide.segment == 3);
    assert(mapper_count == map0 + 1 && mapper_offset == 1u * 16384u + 0x0123u && mapper_data == 0x44);
    // A late ENASLT must be applied before the writes that follow it: with page 1
    // on the mapper, 6000h is mapper RAM, not the Nextor segment register.
    enqueue(0xFFFF, 0x04);
    enqueue(0x4010, 0x55);
    enqueue(0x6000, 7);
    sunrise_mapper_drain_writes(&bus);
    assert(bus.subslot_reg == 0x04 && write_tail == write_head);
    assert(mapper_count == map0 + 3 && mapper_offset == 2u * 16384u + 0x2000u && mapper_data == 7);
    assert(ide_count == ide0 + 1 && ide.segment == 3);
    // Page 0 and page 3 writes go to mapper RAM only when subslot 1 is selected there.
    bus.subslot_reg = 0x40u;
    bus.mapper_reg[3] = 9;
    enqueue(0xC100, 0x66);
    enqueue(0x0100, 0x77);
    sunrise_mapper_drain_writes(&bus);
    assert(mapper_count == map0 + 4 && mapper_offset == 9u * 16384u + 0x0100u && mapper_data == 0x66);
}

static void test_sunrise_scc_bus(void) {
    sunrise_ide_t ide = {0};
    for (int wifi = 0; wifi <= 1; wifi++) {
        uint8_t base = wifi ? 1u : 0u;
        sunrise_scc_bus_t bus = {
            .ide = &ide, .mapper_reg = {3, 2, 1, 0},
            .subslot_reg = (uint8_t)((base + 1u) << 4),
            .nextor_subslot = base, .mapper_subslot = (uint8_t)(base + 1u),
            .scc_subslot = (uint8_t)(base + 2u),
            .wifi_enable = wifi != 0, .mapper_enable = true,
        };
        unsigned scc0 = scc_count, map0 = mapper_count, ide0 = ide_count;
        write_head = write_tail = 0;
        // RAM subslot: SCC-looking writes are plain mapper RAM writes.
        enqueue(0x9000, 0x3F);
        enqueue(0x9800, 0x12);
        sunrise_scc_drain_writes(&bus);
        assert(scc_count == scc0 && mapper_count == map0 + 2);
        assert(mapper_offset == 1 * 16384 + 0x1800 && mapper_data == 0x12);
        // ENASLT to the SCC subslot, then SCC writes reach only the SCC.
        enqueue(0xFFFF, (uint8_t)(bus.scc_subslot << 4));
        enqueue(0x9000, 0x3F);
        enqueue(0x9800, 0x34);
        sunrise_scc_drain_writes(&bus);
        assert(scc_count == scc0 + 2 && mapper_count == map0 + 2);
        // Nextor in page 1 still receives its segment writes.
        enqueue(0xFFFF, (uint8_t)(bus.nextor_subslot << 2));
        enqueue(0x7FFF, 6);
        sunrise_scc_drain_writes(&bus);
        assert(ide_count == ide0 + 1 && ide.segment == 6 && scc_count == scc0 + 2);
        bus.mapper_enable = false;
        enqueue(0xFFFF, (uint8_t)(bus.mapper_subslot << 4));
        enqueue(0x8000, 1);
        sunrise_scc_drain_writes(&bus);
        assert(mapper_count == map0 + 2 && scc_count == scc0 + 2);
    }
}

static uint32_t read_le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static void read_rom_file(const char *path, uint8_t *data, size_t size) {
    FILE *file = fopen(path, "rb");
    assert(file);
    assert(fread(data, 1, size, file) == size);
    assert(fgetc(file) == EOF && !ferror(file));
    assert(fclose(file) == 0);
}

static const struct {
    uint8_t mapper;
    const char *name;
    unsigned kernel;
} nextor_variants[] = {
    {15, "Nextor Sunrise 2.1.4 (SD)", 0},
    {16, "Nextor Sunrise 2.1.4 + 1MB Mapper (SD)", 0},
    {17, "Nextor Sunrise 2.1.4 + 1MB Mapper + C2 RAM (SD)", 0},
    {19, "Nextor Sunrise 2.1.4 + 1MB Mapper + 1MB MegaRAM (SD)", 0},
    {10, "Nextor Sunrise 2.1.4 (USB)", 0},
    {11, "Nextor Sunrise 2.1.4 + 1MB Mapper (USB)", 0},
    {18, "Nextor Sunrise 2.1.4 + 1MB Mapper + C2 RAM (USB)", 0},
    {20, "Nextor Sunrise 2.1.4 + 1MB Mapper + 1MB MegaRAM (USB)", 0},
    {15, "Nextor Sunrise 3.0.1 (SD)", 1},
    {16, "Nextor Sunrise 3.0.1 + 1MB Mapper (SD)", 1},
};

#define NEXTOR_VARIANT_COUNT (sizeof(nextor_variants) / sizeof(nextor_variants[0]))

static void test_bios_image(const char *bios_path, const char *uf2_path, uint32_t firmware_size,
                            const char *nextor_path, const char *nextor3_path,
                            const unsigned *selected, unsigned selected_count) {
    uint8_t bios[FMPAC_BIOS_ROM_SIZE], kernels[2][NEXTOR_DSK_ROM_SIZE], block[512];
    uint8_t records[(NEXTOR_VARIANT_COUNT + 1) * ROM_RECORD_SIZE];
    read_rom_file(bios_path, bios, sizeof(bios));
    read_rom_file(nextor_path, kernels[0], sizeof(kernels[0]));
    read_rom_file(nextor3_path, kernels[1], sizeof(kernels[1]));

    fmpac_state_t pac = {.control = 0x10};
    for (unsigned bank = 0; bank < 4; bank++) {
        fmpac_handle_write(&pac, 0x7FF7, bank);
        assert(fmpac_handle_read(&pac, bios, 0x4000) == 'A');
        assert(fmpac_handle_read(&pac, bios, 0x4001) == 'B');
        for (unsigned i = 0; i < 8; i++)
            assert(fmpac_handle_read(&pac, bios, 0x4018 + i) == (uint8_t)"PAC2OPLL"[i]);
        for (unsigned addr = 0x4000; addr < 0x8000; addr++) {
            if (addr != 0x7FF6 && addr != 0x7FF7)
                assert(fmpac_handle_read(&pac, bios, addr) == bios[bank * 16384 + addr - 0x4000]);
        }
    }

    FILE *file = fopen(uf2_path, "rb");
    assert(file);
    const uint32_t bios_start = firmware_size + FMPAC_BIOS_FLASH_OFFSET;
    const uint32_t records_start = firmware_size + MENU_ROM_SIZE;
    const uint32_t records_size = (selected_count + 1) * ROM_RECORD_SIZE;
    const uint32_t hidden_nextor_start = firmware_size + NEXTOR_DSK_FLASH_OFFSET;
    const uint32_t nextor_start = hidden_nextor_start + NEXTOR_DSK_ROM_SIZE + YRW801_ROM_SIZE + MSXAUDIO_BIOS_ROM_SIZE;
    const uint32_t msxaudio_start = firmware_size + MSXAUDIO_BIOS_FLASH_OFFSET;
    static uint8_t msxaudio_bios[MSXAUDIO_BIOS_ROM_SIZE];
    const char *msxaudio_path = getenv("MSXAUDIO_BIOS_PATH");
    assert(msxaudio_path);
    FILE *msxaudio_file = fopen(msxaudio_path, "rb");
    assert(msxaudio_file && fread(msxaudio_bios, 1, sizeof(msxaudio_bios), msxaudio_file) == sizeof(msxaudio_bios));
    assert(fgetc(msxaudio_file) == EOF && fclose(msxaudio_file) == 0);
    uint32_t msxaudio_bytes = 0;
    const uint32_t nextor_size = selected_count * NEXTOR_DSK_ROM_SIZE;
    uint32_t bios_bytes = 0, record_bytes = 0, blocks = 0, total_blocks = 0;
    uint32_t hidden_nextor_bytes = 0, nextor_bytes = 0;
    size_t count;
    while ((count = fread(block, 1, sizeof(block), file)) != 0) {
        assert(count == sizeof(block));
        assert(read_le32(block) == 0x0A324655 && read_le32(block + 4) == 0x9E5D5157);
        assert(read_le32(block + 508) == 0x0AB16F30);
        assert(read_le32(block + 16) == 256 && read_le32(block + 20) == blocks);
        assert(read_le32(block + 12) == 0x10000000u + blocks * 256);
        total_blocks = read_le32(block + 24);
        for (unsigned i = 0; i < 256; i++) {
            uint32_t offset = blocks * 256 + i;
            if (offset >= bios_start && offset < bios_start + sizeof(bios)) {
                assert(block[32 + i] == bios[offset - bios_start]);
                bios_bytes++;
            }
            if (offset >= records_start && offset < records_start + records_size) {
                records[offset - records_start] = block[32 + i];
                record_bytes++;
            }
            if (offset >= hidden_nextor_start && offset < hidden_nextor_start + NEXTOR_DSK_ROM_SIZE) {
                assert(block[32 + i] == kernels[0][offset - hidden_nextor_start]);
                hidden_nextor_bytes++;
            }
            if (offset >= msxaudio_start && offset < msxaudio_start + sizeof(msxaudio_bios)) {
                assert(block[32 + i] == msxaudio_bios[offset - msxaudio_start]);
                msxaudio_bytes++;
            }
            if (offset >= nextor_start && offset < nextor_start + nextor_size) {
                uint32_t rom_offset = offset - nextor_start;
                unsigned entry = rom_offset / NEXTOR_DSK_ROM_SIZE;
                unsigned kernel = nextor_variants[selected[entry]].kernel;
                assert(block[32 + i] == kernels[kernel][rom_offset % NEXTOR_DSK_ROM_SIZE]);
                nextor_bytes++;
            }
        }
        blocks++;
    }
    assert(!ferror(file) && fclose(file) == 0);
    assert(blocks == total_blocks && bios_bytes == sizeof(bios) && record_bytes == records_size);
    assert(hidden_nextor_bytes == NEXTOR_DSK_ROM_SIZE && nextor_bytes == nextor_size);
    assert(msxaudio_bytes == sizeof(msxaudio_bios));
    assert(total_blocks == (nextor_start + nextor_size + 255) / 256);

    uint32_t nextor_offset = MSXAUDIO_BIOS_FLASH_OFFSET + MSXAUDIO_BIOS_ROM_SIZE;
    for (unsigned i = 0; i < selected_count; i++) {
        const uint8_t *record = records + i * ROM_RECORD_SIZE;
        assert(memchr(record, '\0', ROM_NAME_MAX));
        assert(strcmp((const char *)record, nextor_variants[selected[i]].name) == 0);
        assert(record[ROM_NAME_MAX] == nextor_variants[selected[i]].mapper);
        assert(read_le32(record + ROM_NAME_MAX + 1) == NEXTOR_DSK_ROM_SIZE);
        assert(read_le32(record + ROM_NAME_MAX + 5) == nextor_offset);
        nextor_offset += NEXTOR_DSK_ROM_SIZE;
    }
    for (unsigned i = selected_count * ROM_RECORD_SIZE; i < records_size; i++)
        assert(records[i] == 0xFF);
    printf("PASS: real BIOS AB/PAC2OPLL discovery and all bank bytes; UF2 BIOS payload and %u Nextor records/names/kernel bytes; hidden Nextor 2.1.4 unchanged\n",
           selected_count);
}

// ASC16X-FR next to MSX-MUSIC: the writable device answers the cartridge and
// receives the bank/command writes, including one captured late; without room
// for its array the game runs as read-only ASCII16-X.
static void test_fr_game(void) {
    for (unsigned bank = 0; bank < 64; bank++)
        memset(game_rom + bank * 8192, bank, 8192);
    late_write_case = 1;
    write_head = write_tail = read_captures = 0;
    fr_writes = fr_reads = fr_setups = 0;
    fr_setup_ok = true;
    if (setjmp(game_read_done) == 0)
        loadrom_fmpac(0, true, 22);
    assert(fr_setups == 1 && fr_writes == 1 && fr_reads == 1 && game_read_token == 0x16E && fr_last_writable);

    // Plain ASCII16-X gets the same device, presented but not writable.
    late_write_case = 1;
    write_head = write_tail = read_captures = 0;
    fr_writes = fr_reads = fr_setups = 0;
    if (setjmp(game_read_done) == 0)
        loadrom_fmpac(0, true, 12);
    assert(fr_setups == 1 && !fr_last_writable && fr_writes == 1 && fr_reads == 1 && game_read_token == 0x16E);

    late_write_case = 1;
    write_head = write_tail = read_captures = 0;
    fr_writes = fr_reads = fr_setups = 0;
    fr_setup_ok = false;
    if (setjmp(game_read_done) == 0)
        loadrom_fmpac(0, true, 22);
    assert(fr_setups == 1 && fr_writes == 0 && fr_reads == 0);
    assert(game_read_token == 0x106u); // the late bank write (3) selects ROM image bytes 0xC000..., block 6
    fr_setup_ok = true;
    puts("PASS: ASC16X-FR device serves the MSX-MUSIC game loop and falls back read-only");
}

// NEO mappers power up with every segment register at 0, so the BIOS finds the
// "AB" header at 4000h in segment 0, both next to MSX-MUSIC and in the game
// access shared by the other audio profiles.
static void test_neo_boot_segment(void) {
    for (unsigned bank = 0; bank < 64; bank++)
        memset(game_rom + bank * 8192, bank, 8192);
    for (uint8_t mapper = 8; mapper <= 9; mapper++) {
        late_write_case = 3;
        write_head = write_tail = read_captures = 0;
        if (setjmp(game_read_done) == 0)
            loadrom_fmpac(0, true, mapper);
        assert(game_read_token == 0x100u);

        external_scc_game_t game;
        external_scc_game_init(&game, mapper);
        game.rom_base = game_rom;
        game.available_length = sizeof(game_rom);
        uint8_t data = 0xFFu;
        assert(external_scc_game_read(&game, 0x4000, &data) && data == 0);
    }
    puts("PASS: NEO8/NEO16 game loops boot from segment 0 with audio profiles");
}

int main(int argc, char **argv) {
    assert(argc >= 7 && argc <= 6 + (int)NEXTOR_VARIANT_COUNT);
    char *end;
    unsigned long firmware_size = strtoul(argv[3], &end, 10);
    assert(*end == '\0' && firmware_size > 0 && firmware_size < 16 * 1024 * 1024);
    unsigned selected[NEXTOR_VARIANT_COUNT], selected_count = (unsigned)(argc - 6);
    for (unsigned i = 0; i < selected_count; i++) {
        unsigned long variant = strtoul(argv[6 + i], &end, 10);
        assert(end != argv[6 + i] && *end == '\0' && variant < NEXTOR_VARIANT_COUNT);
        selected[i] = (unsigned)variant;
    }
    // The tool starts the menu ROM on the first 4 KB boundary after the firmware.
    firmware_size = (firmware_size + 4095ul) & ~4095ul;
    test_profiles();
    test_fmpac();
    test_bus();
    test_c2_bus();
    test_sunrise_scc_bus();
    test_sunrise_mapper_bus();
    test_game_read_ordering();
    test_game_services_io_bus();
    test_fr_game();
    test_neo_boot_segment();
    test_bios_image(argv[1], argv[2], (uint32_t)firmware_size, argv[4], argv[5], selected, selected_count);
    puts("PASS: 8 Nextor profiles, WiFi exclusion, FM-PAC banks/SRAM/FM writes, Sunrise/C2 bus dispatch");
    return 0;
}
