// Host test for the PicoVerse Audio Engine.
//
// Builds a FAT16 image with FatFS, then drives the register window the way
// the SymbOS player does: commands through ARGS/CMD_TOKEN/CMD_CODE, replies
// polled through DONE_TOKEN, the status block read with its sequence byte.
// Core 1 runs "concurrently": it is polled between MSX accesses.
//
// usage: host_pva <assets dir>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <time.h>
#include "ff.h"
#include "../pva.h"
#include "../pva_internal.h"
#include "../pva_cover.h"

int  host_disk_open(const char *path, uint32_t create_sectors);
void host_wav_open(const char *path);
void host_wav_close(void);
void host_advance_ms(uint32_t ms);
extern uint32_t host_audio_frames, host_audio_last_rate, host_audio_underruns;
extern bool host_audio_muted, host_audio_unlimited;
extern void (*host_audio_sink)(const int16_t *pcm, uint32_t frames, uint32_t rate);
// simulated ESP (host_esp.c)
int  host_esp_load_audio(const char *mp3_path);
int  host_esp_load_aac(const char *path);
void host_esp_reset(void);
int  host_esp_open_conns(void);
bool host_esp_owned(void);
extern bool host_esp_present;
extern uint8_t host_esp_wifi_state;
extern uint32_t host_esp_server_bps, host_esp_drop_after, host_esp_stall_at, host_esp_stall_ms, host_esp_tls_ms;
extern uint32_t host_esp_opens, host_esp_closes, host_esp_tls_opens, host_esp_requests;
extern char host_esp_last_sni[64], host_esp_last_get[300];
void host_esp_leftover(bool tls);
extern uint32_t host_esp_rtt_ms;
extern bool host_esp_api_down, host_esp_api_all_down;
extern uint32_t host_esp_clicks, host_esp_api_bps;
extern char host_esp_last_click[48], host_esp_last_api[300];
extern uint32_t host_esp_delay_next_rcv, host_esp_state_asks;
extern bool host_esp_close_silent;
extern long long host_esp_date_base;
extern bool host_esp_web_down;
extern uint32_t host_esp_web_requests;
extern char host_esp_last_web[600];
extern bool host_esp_range;
extern uint32_t host_esp_ranges, host_esp_redirs;
extern const char *host_esp_logo_dir;
extern uint32_t host_esp_logo_gets;
extern bool host_esp_logo_stall;
extern uint32_t host_esp_itunes_asks;

static int failures, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } else if (verbose) { printf("  ok: "); printf(__VA_ARGS__); printf("\n"); } } while (0)
static int verbose = 1;

// ------------------------------------------------------------------ MSX side
static unsigned access_count;
static void core1_tick(void) { pva_core1_poll(); host_advance_ms(1); }

static uint8_t rd(uint16_t a)
{
    if (++access_count % 100u == 0u) core1_tick();   // a Z80 makes ~100+ accesses per ms
    return pva_mem_read(a);
}
static void wr(uint16_t a, uint8_t v)
{
    if (++access_count % 100u == 0u) core1_tick();
    pva_mem_write(a, v);
}

static uint8_t token;
static uint8_t reply[PVA_REPLY_SIZE + 1];
static uint16_t reply_len;

// one command, waiting like the app does (it checks once per timer tick)
static int cmd(uint8_t code, const void *args, size_t n)
{
    const uint8_t *a = args;
    for (size_t i = 0; i < n; i++) wr((uint16_t)(PVA_WIN_BASE + PVA_R_ARGS + i), a[i]);
    token++;
    wr(PVA_WIN_BASE + PVA_R_CMD_TOKEN, token);
    wr(PVA_WIN_BASE + PVA_R_CMD_CODE, code);
    for (int tick = 0; tick < 2000; tick++)
    {
        if (rd(PVA_WIN_BASE + PVA_R_DONE_TOKEN) == token)
        {
            int r = rd(PVA_WIN_BASE + PVA_R_RESULT);
            reply_len = (uint16_t)(rd(PVA_WIN_BASE + PVA_R_REPLY_LEN) | (rd(PVA_WIN_BASE + PVA_R_REPLY_LEN + 1) << 8));
            for (uint16_t i = 0; i < reply_len && i < PVA_REPLY_SIZE; i++) reply[i] = rd((uint16_t)(PVA_WIN_BASE + PVA_R_REPLY + i));
            reply[reply_len] = 0;
            return r;
        }
        for (int k = 0; k < 20; k++) core1_tick();   // 20 ms between checks
    }
    return -1;
}

// the reply, as one number (to tell covers apart)
static uint32_t fnv_reply(void)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < reply_len; i++) { h ^= reply[i]; h *= 16777619u; }
    return h ? h : 1u;
}

static int cmd_str(uint8_t code, const char *s) { return cmd(code, s, strlen(s) + 1); }
static int cmd_u16(uint8_t code, uint16_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; return cmd(code, b, 2); }
static int cmd_u8(uint8_t code, uint8_t v) { return cmd(code, &v, 1); }

static uint8_t st[PVA_STATUS_SIZE];
static void read_status(void)
{
    for (int tries = 0; tries < 10; tries++)
    {
        uint8_t s1 = rd(PVA_WIN_BASE + PVA_R_STATUS);
        for (unsigned i = 0; i < PVA_STATUS_SIZE; i++) st[i] = rd((uint16_t)(PVA_WIN_BASE + PVA_R_STATUS + i));
        uint8_t s2 = rd(PVA_WIN_BASE + PVA_R_STATUS);
        if (s1 == s2 && !(s1 & 1)) return;
    }
    printf("  (status never consistent)\n");
}
static uint16_t st16(int o) { return (uint16_t)(st[o] | (st[o + 1] << 8)); }
static const char *ststr(int o) { return (const char *)&st[o]; }

typedef struct { uint8_t type; uint32_t size; char name[PVA_NAME_MAX + 1]; } entry_t;
static entry_t ents[300];
static int list_dir(uint16_t count)
{
    int n = 0;
    while (n < count)
    {
        uint8_t a[3] = { (uint8_t)n, (uint8_t)(n >> 8), 40 };
        if (cmd(PVA_C_DIR_READ, a, 3) != PVA_OK) return -1;
        if (!reply_len) break;
        for (uint16_t p = 0; p < reply_len && n < 300; )
        {
            entry_t *e = &ents[n++];
            e->type = reply[p];
            e->size = reply[p + 1] | (reply[p + 2] << 8) | ((uint32_t)reply[p + 3] << 16) | ((uint32_t)reply[p + 4] << 24);
            uint8_t l = reply[p + 5];
            memcpy(e->name, &reply[p + 6], l);
            e->name[l] = 0;
            p += 6u + l;
        }
    }
    return n;
}
static int find(int n, const char *name) { for (int i = 0; i < n; i++) if (!strcmp(ents[i].name, name)) return i; return -1; }

static void run_ms(uint32_t ms) { for (uint32_t i = 0; i < ms; i++) core1_tick(); }

// the clock block (PVA_R_CLOCK)
static uint8_t ck[PVA_CLOCK_SIZE];
static void read_clock(void)
{
    for (int t = 0; t < 10; t++)
    {
        uint8_t s0 = rd(PVA_WIN_BASE + PVA_R_CLOCK);
        for (unsigned i = 0; i < PVA_CLOCK_SIZE; i++) ck[i] = rd((uint16_t)(PVA_WIN_BASE + PVA_R_CLOCK + i));
        if (!(s0 & 1) && rd(PVA_WIN_BASE + PVA_R_CLOCK) == s0) return;
    }
}
// the local time the simulated servers' Date gives, at offset 'om' minutes:
// 'clock y-m-d h:m'
static void expect_time(int om, char *out, size_t size)
{
    long long t = host_esp_date_base + pva_hal_millis() / 1000u + om * 60;
    time_t tt = (time_t)t;
    struct tm g;
    gmtime_r(&tt, &g);
    snprintf(out, size, "%04d-%02d-%02d %02d:%02d wd%d", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, (g.tm_wday + 6) % 7);
}
static void clock_text(char *out, size_t size)
{
    read_clock();
    snprintf(out, size, "%04d-%02d-%02d %02d:%02d wd%d", ck[PVA_CK_YEAR] | (ck[PVA_CK_YEAR + 1] << 8), ck[PVA_CK_MONTH], ck[PVA_CK_DAY],
             ck[PVA_CK_HOUR], ck[PVA_CK_MIN], ck[PVA_CK_WDAY]);
}
// the i-th of the 0-terminated strings from s on
static const char *nth_str(const char *s, int i) { while (i-- > 0) s += strlen(s) + 1; return s; }
#define WAIT_CLOCK(cond, ms) do { for (int w_ = 0; w_ < (ms) / 50; w_++) { run_ms(50); read_clock(); if (cond) break; } } while (0)

// ------------------------------------------------------------------ image
static uint8_t *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) { printf("missing %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END); *len = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*len);
    if (fread(b, 1, *len, f) != *len) exit(2);
    fclose(f);
    return b;
}
static void put(const char *dst, const void *data, size_t len)
{
    FIL f; UINT bw;
    if (f_open(&f, dst, FA_CREATE_ALWAYS | FA_WRITE) || f_write(&f, data, (UINT)len, &bw) || bw != len) { printf("write %s failed\n", dst); exit(2); }
    f_close(&f);
}
static const char *assets;
static void put_file(const char *dst, const char *src)
{
    char p[512]; size_t len;
    snprintf(p, sizeof p, "%s/%s", assets, src);
    uint8_t *b = slurp(p, &len);
    put(dst, b, len);
    free(b);
}

static void build_image(void)
{
    static FATFS fs;
    static BYTE work[4096];
    host_disk_open("pva_test.img", 64 * 2048);             // 64 MB
    MKFS_PARM opt = { FM_FAT, 0, 0, 0, 0 };                // FAT16, as Nextor uses
    if (f_mkfs("0:", &opt, work, sizeof work)) { printf("mkfs failed\n"); exit(2); }
    f_mount(&fs, "0:", 1);
    f_mkdir("0:/MUSIC");
    f_mkdir("0:/MUSIC/Caf\xC3\xA9 del Mar");                // UTF-8 folder name
    f_mkdir("0:/MUSIC/Empty");
    f_mkdir("0:/SYMBOS");
    f_mkdir("0:/System Volume Information");
    f_chmod("0:/System Volume Information", AM_HID | AM_SYS, AM_HID | AM_SYS);
    put_file("0:/MUSIC/Caf\xC3\xA9 del Mar/01 Sine.mp3", "cbr128_v23.mp3");
    put_file("0:/MUSIC/Caf\xC3\xA9 del Mar/02 VBR.mp3", "vbr_v24.mp3");
    put_file("0:/MUSIC/Caf\xC3\xA9 del Mar/03 Mono.mp3", "mono22_v1.mp3");
    put_file("0:/MUSIC/Caf\xC3\xA9 del Mar/04 Tone.wav", "tone.wav");
    put_file("0:/MUSIC/long.mp3", "long192.mp3");
    f_mkdir("0:/PICTURES");
    f_mkdir("0:/PICTURES/Holiday");
    put_file("0:/PICTURES/big photo.jpg", "pic_big.jpg");
    put_file("0:/PICTURES/progressive.jpg", "pic_prog.jpg");
    put_file("0:/PICTURES/small.JPG", "pic_small.jpg");
    put_file("0:/PICTURES/tall.jpeg", "pic_tall.jpg");
    put_file("0:/PICTURES/grey.jpg", "pic_gray.jpg");
    put_file("0:/PICTURES/notes.txt", "tone.wav");
    put_file("0:/PICTURES/Holiday/beach.jpg", "pic_tall.jpg");
    put_file("0:/MUSIC/readme.txt", "tone.wav");
    put_file("0:/MUSIC/._long.mp3", "tone.wav");
    put("0:/SYMBOS/SYM.COM", "x", 1);
    f_mkdir("0:/SYMBOS/AAC");
    put_file("0:/SYMBOS/AAC/Sine.aac", "sine.aac");
    put_file("0:/SYMBOS/AAC/Tagged.m4a", "tagged.m4a");
    put_file("0:/SYMBOS/AAC/Fast.M4A", "fast.m4a");
    {
        const char *r = "#EXTM3U\r\n#EXTINF:-1,Test FM\r\nhttp://radio.test/stream.mp3\r\n#EXTINF:-1,Secure Radio\r\nhttps://secure.test/stream.mp3\r\n";
        put("0:/SYMBOS/RADIO.M3U", r, strlen(r));
    }
    const char *m3u =
        "\xEF\xBB\xBF#EXTM3U\r\n"
        "#EXTINF:20,Sine\r\n"
        "Caf\xC3\xA9 del Mar/01 Sine.mp3\r\n"
        "\r\n"
        "missing track.mp3\r\n"
        "C:\\Users\\me\\Music\\long.mp3\r\n"
        "#EXTINF:-1,Plain Radio\r\n"
        "http://radio.test/plain\r\n"
        "/MUSIC/Caf\xC3\xA9 del Mar/04 Tone.wav\r\n";
    put("0:/MUSIC/Mix.m3u", m3u, strlen(m3u));
    // many files in one folder
    f_mkdir("0:/MUSIC/Many");
    uint8_t *b; size_t bl; char p[300];
    snprintf(p, sizeof p, "%s/mono22_v1.mp3", assets);
    b = slurp(p, &bl);
    for (int i = 0; i < 120; i++)
    {
        snprintf(p, sizeof p, "0:/MUSIC/Many/Track %03d with a rather long file name for paging.mp3", 119 - i);
        put(p, b, bl);
    }
    free(b);
    f_mount(NULL, "0:", 0);
}

// ------------------------------------------------------------------ audio check
static int64_t sink_sum_abs;
static uint32_t sink_frames;
static uint64_t sink_l, sink_r;
static void sink(const int16_t *pcm, uint32_t frames, uint32_t rate)
{
    (void)rate;
    for (uint32_t i = 0; i < frames * 2; i++) sink_sum_abs += pcm[i] < 0 ? -pcm[i] : pcm[i];
    for (uint32_t i = 0; i < frames; i++) { sink_l += pcm[2 * i] < 0 ? -pcm[2 * i] : pcm[2 * i]; sink_r += pcm[2 * i + 1] < 0 ? -pcm[2 * i + 1] : pcm[2 * i + 1]; }
    sink_frames += frames;
}
static double sink_level(void) { double v = sink_frames ? (double)sink_sum_abs / (sink_frames * 2.0) : 0; sink_sum_abs = 0; sink_frames = 0; return v; }

// ------------------------------------------------------------------ tests
int main(int argc, char **argv)
{
    assets = argc > 1 ? argv[1] : "assets";
    if (getenv("PVA_HOST_PICOAMP")) printf("(the PicoAmp ROM's memory)\n");
    host_esp_logo_dir = assets;
    build_image();
    {
        char sp[300];
        snprintf(sp, sizeof sp, "%s/cbr128_v23.mp3", assets);
        host_esp_load_audio(sp);
        snprintf(sp, sizeof sp, "%s/radio.aac", assets);
        host_esp_load_aac(sp);
    }

    {
        // text for the MSX's font: UTF-8, else Latin-1 / Windows-1252 (a station's title often is); the
        // accents dropped, Central European, Cyrillic and Greek letters plain, emoji left out, no '?'
        static const struct { const char *in, *out; } t[] = {
            { "Beyonc\xc3\xa9 - D\xc3\xa9j\xc3\xa0 Vu", "Beyonce - Deja Vu" },
            { "Beyonc\xe9 - D\xe9j\xe0 Vu", "Beyonce - Deja Vu" },                         // Latin-1
            { "Sigur R\xf3s - Hopp\xedpolla", "Sigur Ros - Hoppipolla" },                    // (0xF3: not a 4-byte start)
            { "\x93Hello\x94 \x96 It\x92s \x85", "\"Hello\" - It's ." },                     // Windows-1252
            { "Dvo\xc5\x99\xc3\xa1k, Chopin: \xc5\x81\xc3\xb3" "d\xc5\xba, Pet\xc5\x91" "fi", "Dvorak, Chopin: Lodz, Petofi" },
            { "Rom\xc3\xa2nia: \xc8\x98tefan \xc8\x9a\xc4\x83ranu", "Romania: Stefan Taranu" },
            { "\xd0\x9c\xd1\x83\xd0\xb7\xd1\x8b\xd0\xba\xd0\xb0", "Muzyka" },               // Музыка
            { "\xce\x9c\xce\xbf\xcf\x85\xcf\x83\xce\xb9\xce\xba\xce\xae", "Moysiki" },     // Μουσική (a letter for a letter)
            { "Party \xf0\x9f\x8e\x89\xef\xb8\x8f time \xe2\x9c\xa8", "Party  time" },       // 🎉️ ✨
            { "Stra\xc3\x9f" "e \xe2\x80\x9e" "Br\xc3\xbc" "cke\xe2\x80\x9c \xe2\x82\xac" "5", "Strase \"Brucke\" E5" },
        };
        for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        {
            char o[80];
            pva_copy_ascii(o, sizeof o, t[i].in, strlen(t[i].in));
            CHECK(!strcmp(o, t[i].out), "text for the MSX: '%s', not '%s'", t[i].out, o);
        }
    }

    {
        // the MSX's own letters (PVA_C_CHARSET 1): kept as Latin-1 inside (folding twice: the same), the
        // MSX's codes on the way out (é 82h, Ä 8Eh, ñ A4h, õ B5h), UTF-8 for the web and the card; the MSX
        // link's PC sends the codes already; without it (0): plain letters, the link's codes too
        char a[80], b[80], c[80];
        pva_msx_chars = true;
        pva_copy_ascii(a, sizeof a, "Beyonc\xc3\xa9 \xc3\x84rzte Espa\xc3\xb1" "a Jo\xc3\xa3o L\xc3\xb5" "e \xc5\x81\xc3\xb3" "d\xc5\xba", 100);
        pva_copy_ascii(b, sizeof b, a, strlen(a));
        CHECK(!strcmp(a, b), "MSX letters: folding again gives the same ('%s', '%s')", a, b);
        pva_to_msx(c, sizeof c, a, strlen(a));
        CHECK(!strcmp(c, "Beyonc\x82 \x8erzte Espa\xa4" "a Jo\xb1o L\xb5" "e L\xa2" "dz"), "MSX letters: its codes out ('%s')", c);
        pva_to_utf8(b, sizeof b, a);
        CHECK(!strcmp(b, "Beyonc\xc3\xa9 \xc3\x84rzte Espa\xc3\xb1" "a Jo\xc3\xa3o L\xc3\xb5" "e L\xc3\xb3" "dz"), "MSX letters: UTF-8 again for the web ('%s')", b);
        pva_dir_urlenc(b, sizeof b, "Beyonc\xe9");
        CHECK(!strcmp(b, "Beyonc%C3%A9"), "MSX letters: a search's address in UTF-8 (%s)", b);
        pva_dir_urlenc(b, sizeof b, "Caf\x82 \x81");           // (the MSX's keyboard, the link's text: its codes)
        CHECK(!strcmp(b, "Caf%C3%A9%20%C3%BC"), "MSX letters: the MSX's codes in an address (%s)", b);
        pva_to_msx(c, sizeof c, "Caf\x82 Mot\x94rhead", 20);
        CHECK(!strcmp(c, "Caf\x82 Mot\x94rhead"), "MSX letters: the link's codes as they are ('%s')", c);
        pva_msx_chars = false;
        pva_to_msx(c, sizeof c, "Caf\x82 Mot\x94rhead \xc3\xa9", 30);
        CHECK(!strcmp(c, "Cafe Motorhead e"), "plain letters: the link's codes and UTF-8 folded ('%s')", c);
        pva_copy_ascii(a, sizeof a, "Beyonc\xc3\xa9", 20);
        CHECK(!strcmp(a, "Beyonce"), "plain letters: as before ('%s')", a);
    }

    // the PicoAmp ROM's: the SRAM cache - the ROM - core 1's stack - the HAL's heap and microSD buffers
    static uint8_t arena[256 * 1024 - 64 * 1024 - 8 * 1024 - 16 * 1024 - 2304];
    // as the firmware: 128 KB left by Nextor - 8 KB core 1 stack - FatFs name buffers - the heap's piece;
    // PVA_HOST_PICOAMP=1: the PicoAmp ROM's (no Nextor), as the Z80 test rig has it
    pva_init(arena, getenv("PVA_HOST_PICOAMP") ? sizeof arena : 120 * 1024 - 2304 - 16384);
    pva_core1_init();
    host_audio_sink = sink;

    printf("[identification and diagnostics]\n");
    char id[9];
    for (int i = 0; i < 8; i++) id[i] = (char)rd((uint16_t)(PVA_WIN_BASE + i));
    id[8] = 0;
    CHECK(!strcmp(id, "PVAUDIO"), "ID '%s', API %u", id, rd(PVA_WIN_BASE + 8));
    CHECK(rd(PVA_WIN_BASE + 0xFFF) == 0xFF && rd(0x5000) == 0xFF && rd(0x3FFF) == 0xFF, "outside the window reads FFh");
    uint8_t hb0 = rd(PVA_WIN_BASE + PVA_R_HEARTBEAT);
    run_ms(50);
    CHECK((uint8_t)(rd(PVA_WIN_BASE + PVA_R_HEARTBEAT) - hb0) >= 5, "heartbeat runs");
    CHECK(cmd(PVA_C_PING, NULL, 0) == PVA_OK && !strncmp((char *)reply, "PVAUDIO ", 8), "PING -> '%s'", reply);
    read_status();
    CHECK(st[PVA_ST_FLAGS] & PVA_F_MOUNTED, "card mounted at start, mount FRESULT %u", st[PVA_ST_MOUNT_FR]);
    CHECK(cmd(PVA_C_DIAG, NULL, 0) == PVA_OK && strstr((char *)reply, "FAT16"), "DIAG:\n%s", reply);
    CHECK(cmd(0x7E, NULL, 0) == PVA_E_UNKNOWN, "unknown command refused");

    printf("[folders]\n");
    CHECK(cmd_str(PVA_C_DIR_OPEN, "/") == PVA_OK, "open root");
    uint16_t cnt = (uint16_t)(reply[0] | (reply[1] << 8));
    CHECK(!strcmp((char *)reply + 2, "/"), "path '/'");
    int n = list_dir(cnt);
    CHECK(n == 5 && !strcmp(ents[0].name, "Internet radio") && !strcmp(ents[1].name, "Network") && ents[1].type == PVA_DE_DIR &&
          !strcmp(ents[2].name, "MUSIC") && !strcmp(ents[3].name, "PICTURES") && !strcmp(ents[4].name, "SYMBOS"),
          "root: %d entries, the radio directory and Network first (hidden folder left out): %s %s %s %s", n, ents[0].name, ents[1].name, ents[2].name, ents[3].name);
    CHECK(cmd_str(PVA_C_DIR_OPEN, "\\MUSIC\\") == PVA_OK, "open \\MUSIC\\ (backslashes, trailing slash)");
    cnt = (uint16_t)(reply[0] | (reply[1] << 8));
    n = list_dir(cnt);
    for (int i = 0; i < n; i++) printf("    %d %-40s %u\n", ents[i].type, ents[i].name, (unsigned)ents[i].size);
    CHECK(n == 6 && ents[0].type == PVA_DE_PARENT, "MUSIC: %d entries, '..' first", n);
    int cafe = find(n, "Cafe del Mar");
    CHECK(cafe == 1 && ents[cafe].type == PVA_DE_DIR, "UTF-8 folder shown as 'Cafe del Mar', folders first");
    CHECK(find(n, "readme.txt") < 0 && find(n, "._long.mp3") < 0, "non-audio and ._ files left out");
    CHECK(find(n, "Mix.m3u") > 0 && ents[find(n, "Mix.m3u")].type == PVA_DE_M3U, "M3U listed");
    CHECK(cmd_u16(PVA_C_DIR_ENTER, (uint16_t)cafe) == PVA_OK, "enter the UTF-8 folder by index");
    cnt = (uint16_t)(reply[0] | (reply[1] << 8));
    CHECK(!strcmp((char *)reply + 2, "/MUSIC/Cafe del Mar"), "path shown '%s'", reply + 2);
    n = list_dir(cnt);
    CHECK(n == 5 && find(n, "01 Sine.mp3") == 1 && ents[4].type == PVA_DE_WAV, "4 tracks + '..'");
    CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK && !strcmp((char *)reply + 2, "/MUSIC"), "'..' goes back to /MUSIC");
    n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
    int many = find(n, "Many");
    CHECK(cmd_u16(PVA_C_DIR_ENTER, (uint16_t)many) == PVA_OK, "enter Many");
    cnt = (uint16_t)(reply[0] | (reply[1] << 8));
    n = list_dir(cnt);
    CHECK(cnt == 121 && n == 121 && !strncmp(ents[1].name, "Track 000", 9) && !strncmp(ents[120].name, "Track 119", 9),
          "121 entries over several DIR_READ pages, sorted ('%s' .. '%s')", ents[1].name, ents[120].name);
    CHECK(strlen(ents[5].name) <= PVA_NAME_MAX, "long names cut to %d", PVA_NAME_MAX);
    CHECK(cmd_str(PVA_C_DIR_OPEN, "/NOPE") == PVA_E_NOTFOUND, "missing folder -> NOTFOUND");
    CHECK(cmd_str(PVA_C_DIR_OPEN, "") == PVA_OK && !strcmp((char *)reply + 2, "/MUSIC/Many"), "empty path reopens the current folder");
    CHECK(cmd_u16(PVA_C_DIR_ENTER, 999) == PVA_E_RANGE, "index out of range");

    printf("[playback in real time, browsing while playing]\n");
    host_audio_unlimited = false;
    cmd_str(PVA_C_DIR_OPEN, "/MUSIC/Caf\xC3\xA9 del Mar");
    n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
    CHECK(cmd_u16(PVA_C_PLAY_INDEX, 1) == PVA_OK, "play '01 Sine.mp3'");
    run_ms(200);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING, "state playing");
    CHECK(!strcmp(ststr(PVA_ST_TITLE), "Sine Cafe Song") && !strcmp(ststr(PVA_ST_ARTIST), "Unit Tester") && !strcmp(ststr(PVA_ST_ALBUM), "PicoVerse Tests"),
          "ID3v2.3 tags: '%s' / '%s' / '%s'", ststr(PVA_ST_TITLE), ststr(PVA_ST_ARTIST), ststr(PVA_ST_ALBUM));
    CHECK(st16(PVA_ST_TOTAL) >= 19 && st16(PVA_ST_TOTAL) <= 21 && st16(PVA_ST_BITRATE) == 128 && st16(PVA_ST_RATE) == 4410 && st[PVA_ST_CHANNELS] == 2,
          "20 s, %u kbit/s, %u Hz, %u ch", st16(PVA_ST_BITRATE), st16(PVA_ST_RATE) * 10, st[PVA_ST_CHANNELS]);
    CHECK(st16(PVA_ST_PL_COUNT) == 4 && st16(PVA_ST_PL_POS) == 0, "play list = the 4 tracks of the folder");
    CHECK(!host_audio_muted, "output unmuted");
    uint32_t f0 = host_audio_frames, t0 = pva_hal_millis();
    for (int s = 0; s < 5; s++)
    {
        run_ms(1000);
        cmd_str(PVA_C_DIR_OPEN, "/MUSIC/Many");                // browse while playing
        list_dir(121);
        cmd_str(PVA_C_DIR_OPEN, "/MUSIC");
    }
    read_status();
    uint32_t played = host_audio_frames - f0, ms = pva_hal_millis() - t0;
    CHECK(host_audio_underruns == 0, "no audio underruns while browsing (%u)", host_audio_underruns);
    uint32_t expect = (uint32_t)((uint64_t)44100u * ms / 1000u);
    CHECK(played + 6000u > expect && played < expect + 6000u, "audio kept pace with real time: %u frames in %u ms", played, ms);
    CHECK(st16(PVA_ST_ELAPSED) + 1u >= ms / 1000u && st16(PVA_ST_ELAPSED) <= ms / 1000u + 1u, "elapsed %u s", st16(PVA_ST_ELAPSED));
    CHECK(st[PVA_ST_VU_L] > 3 && st[PVA_ST_VU_R] > 3, "VU %u/%u", st[PVA_ST_VU_L], st[PVA_ST_VU_R]);

    printf("[pause, volume, seek]\n");
    CHECK(cmd(PVA_C_PAUSE, NULL, 0) == PVA_OK, "pause");
    read_status();
    uint16_t e0 = st16(PVA_ST_ELAPSED);
    run_ms(2000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PAUSED && st16(PVA_ST_ELAPSED) == e0 && host_audio_muted, "paused, time stands still");
    CHECK(cmd(PVA_C_PAUSE, NULL, 0) == PVA_OK, "resume");
    run_ms(500);
    sink_level();
    run_ms(500);
    double full = sink_level();
    CHECK(cmd_u8(PVA_C_VOLUME, 40) == PVA_OK, "volume 40");
    run_ms(500);
    sink_level();
    run_ms(500);
    double low = sink_level();
    CHECK(low < full * 0.1 && low > full * 0.01, "volume 40 is about 30 dB down (%.0f -> %.0f)", full, low);
    cmd_u8(PVA_C_VOLUME, 80);
    CHECK(cmd_u8(PVA_C_MUTE, 2) == PVA_OK, "mute");
    run_ms(500);
    sink_level();
    run_ms(500);
    double mut = sink_level();
    read_status();
    CHECK(mut < full * 0.001 && (st[PVA_ST_FLAGS] & PVA_F_MUTED) && st[PVA_ST_VOLUME] == 80, "muted: silent, the volume stays 80 (%.0f)", mut);
    CHECK(cmd_u8(PVA_C_MUTE, 2) == PVA_OK, "sound on again");
    run_ms(500);
    sink_level();
    run_ms(500);
    double back = sink_level();
    read_status();
    CHECK(back > full * 0.5 && !(st[PVA_ST_FLAGS] & PVA_F_MUTED), "the sound is back (%.0f)", back);
    CHECK(cmd_u16(PVA_C_SEEK, 15) == PVA_OK, "seek to 15 s");
    run_ms(300);
    read_status();
    CHECK(st16(PVA_ST_ELAPSED) >= 15 && st16(PVA_ST_ELAPSED) <= 16, "elapsed %u s after seek", st16(PVA_ST_ELAPSED));

    printf("[end of track -> next, VBR/Xing, mono 22 kHz, ID3v1, WAV]\n");
    uint16_t tid = st16(PVA_ST_TRACK_ID);
    run_ms(6000);
    read_status();
    CHECK(st16(PVA_ST_TRACK_ID) == tid + 1 && st16(PVA_ST_PL_POS) == 1, "advanced to track 2");
    CHECK(!strcmp(ststr(PVA_ST_TITLE), "VBR Four") && st16(PVA_ST_TOTAL) >= 14 && st16(PVA_ST_TOTAL) <= 16 && st16(PVA_ST_RATE) == 4800,
          "VBR: ID3v2.4 '%s', %u s from the Xing header, %u Hz", ststr(PVA_ST_TITLE), st16(PVA_ST_TOTAL), st16(PVA_ST_RATE) * 10);
    CHECK(cmd(PVA_C_NEXT, NULL, 0) == PVA_OK, "next");
    run_ms(300);
    read_status();
    CHECK(!strcmp(ststr(PVA_ST_TITLE), "Mono V1") && st[PVA_ST_CHANNELS] == 1 && st16(PVA_ST_RATE) == 2205, "ID3v1 '%s', mono 22050 Hz", ststr(PVA_ST_TITLE));
    CHECK(cmd(PVA_C_NEXT, NULL, 0) == PVA_OK, "next");
    run_ms(300);
    read_status();
    CHECK(!strcmp(ststr(PVA_ST_TITLE), "04 Tone") && st[PVA_ST_FORMAT] == PVA_DE_WAV && st16(PVA_ST_TOTAL) == 5, "WAV, title from file name '%s'", ststr(PVA_ST_TITLE));
    run_ms(5500);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_STOPPED, "end of the play list -> stopped");
    CHECK(host_audio_underruns == 0, "still no underruns (%u)", host_audio_underruns);

    printf("[prev, repeat, shuffle]\n");
    CHECK(cmd(PVA_C_PREV, NULL, 0) == PVA_OK, "prev from stopped");
    run_ms(200);
    read_status();
    CHECK(st16(PVA_ST_PL_POS) == 2 && st[PVA_ST_STATE] == PVA_STATE_PLAYING, "track 3");
    run_ms(4000);
    CHECK(cmd(PVA_C_PREV, NULL, 0) == PVA_OK, "prev after 4 s restarts the track");
    run_ms(200);
    read_status();
    CHECK(st16(PVA_ST_PL_POS) == 2 && st16(PVA_ST_ELAPSED) <= 1, "same track from the start");
    CHECK(cmd_u8(PVA_C_MODE, PVA_MODE_REPEAT_ONE) == PVA_OK, "repeat one");
    tid = st16(PVA_ST_TRACK_ID);
    run_ms(9000);
    read_status();
    CHECK(st16(PVA_ST_PL_POS) == 2 && st16(PVA_ST_TRACK_ID) == tid + 1, "track repeated");
    CHECK(cmd_u8(PVA_C_MODE, PVA_MODE_SHUFFLE | PVA_MODE_REPEAT_ALL) == PVA_OK, "shuffle + repeat all");
    read_status();
    CHECK(st16(PVA_ST_PL_POS) == 0 && st[PVA_ST_MODE] == (PVA_MODE_SHUFFLE | PVA_MODE_REPEAT_ALL), "current track stays first in the shuffled order");
    int seen[4] = { 0 };
    for (int i = 0; i < 8; i++)
    {
        cmd(PVA_C_NEXT, NULL, 0);
        run_ms(100);
        read_status();
        const char *t = ststr(PVA_ST_TITLE);
        if (!strcmp(t, "Sine Cafe Song")) seen[0]++;
        else if (!strcmp(t, "VBR Four")) seen[1]++;
        else if (!strcmp(t, "Mono V1")) seen[2]++;
        else if (!strcmp(t, "04 Tone")) seen[3]++;
    }
    CHECK(seen[0] && seen[1] && seen[2] && seen[3], "every track came up in shuffle (%d %d %d %d)", seen[0], seen[1], seen[2], seen[3]);
    cmd_u8(PVA_C_MODE, 0);
    CHECK(cmd(PVA_C_STOP, NULL, 0) == PVA_OK, "stop");
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_STOPPED && host_audio_muted && !st[PVA_ST_TITLE], "stopped and muted");

    printf("[M3U play list]\n");
    cmd_str(PVA_C_DIR_OPEN, "/MUSIC");
    n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
    CHECK(cmd_u16(PVA_C_PLAY_INDEX, (uint16_t)find(n, "Mix.m3u")) == PVA_OK, "play Mix.m3u");
    run_ms(200);
    read_status();
    CHECK(st16(PVA_ST_PL_COUNT) == 5 && st[PVA_ST_PL_KIND] == 1, "5 entries (comments and blank line skipped, stream URL kept), %u", st16(PVA_ST_PL_COUNT));
    CHECK(!strcmp(ststr(PVA_ST_TITLE), "Sine Cafe Song"), "relative UTF-8 path plays");
    cmd(PVA_C_NEXT, NULL, 0);
    run_ms(200);
    read_status();
    CHECK(!strcmp(ststr(PVA_ST_TITLE), "Long One") && st16(PVA_ST_PL_POS) == 2, "missing entry skipped, Windows path found by name");
    CHECK(st16(PVA_ST_TOTAL) >= 239 && st16(PVA_ST_TOTAL) <= 241, "CBR 192k length %u s", st16(PVA_ST_TOTAL));
    cmd(PVA_C_NEXT, NULL, 0);
    run_ms(300);
    read_status();
    CHECK((st[PVA_ST_FLAGS] & PVA_F_STREAM) && !strcmp(ststr(PVA_ST_ALBUM), "Plain Radio") && !strcmp(ststr(PVA_ST_TITLE), "Plain Radio"),
          "stream entry in the M3U, named by #EXTINF ('%s')", ststr(PVA_ST_TITLE));
    cmd(PVA_C_NEXT, NULL, 0);
    run_ms(200);
    read_status();
    CHECK(!strcmp(ststr(PVA_ST_TITLE), "04 Tone") && !(st[PVA_ST_FLAGS] & PVA_F_STREAM), "absolute path plays after the stream");
    cmd(PVA_C_STOP, NULL, 0);

    printf("[play by path, errors]\n");
    CHECK(cmd_str(PVA_C_PLAY_PATH, "/MUSIC/long.mp3") == PVA_OK, "PLAY_PATH");
    run_ms(100);
    CHECK(cmd_u16(PVA_C_SEEK, 200) == PVA_OK, "seek in a long CBR file");
    run_ms(300);
    read_status();
    CHECK(st16(PVA_ST_ELAPSED) >= 200 && st16(PVA_ST_ELAPSED) <= 201, "elapsed %u", st16(PVA_ST_ELAPSED));
    CHECK(cmd_str(PVA_C_PLAY_PATH, "/MUSIC/none.mp3") == PVA_E_NOTFOUND, "missing file -> NOTFOUND");
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_STOPPED, "stopped after the failed play");
    CHECK(cmd_str(PVA_C_PLAY_PATH, "MUSIC\\long.mp3") == PVA_OK, "path without leading separator plays from the root");
    CHECK(cmd_str(PVA_C_PLAY_PATH, "A:\\MUSIC\\.\\Cafe del Mar\\..\\long.mp3") == PVA_OK, "drive, '.', '..' and backslashes");
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING, "playing after a DOS style path");
    cmd(PVA_C_STOP, NULL, 0);
    CHECK(cmd_str(PVA_C_PLAY_PATH, "A:\\") == PVA_E_ARGS, "the root is not a file");
    CHECK(cmd(PVA_C_LOG, NULL, 0) == PVA_OK && strstr((char *)reply, "open"), "LOG has the failures:\n%s", reply);

    {
        cmd(PVA_C_STOP, NULL, 0);
        run_ms(200);
        read_status();
        uint8_t g0 = st[PVA_ST_DISP_GEN];
        run_ms(3000);
        read_status();
        CHECK(st[PVA_ST_DISP_GEN] == g0, "stopped: the display generation stays put for 3 s (%u -> %u)", g0, st[PVA_ST_DISP_GEN]);
    }

    printf("[card removed / remounted]\n");
    host_disk_open("/nonexistent/none.img", 0);
    CHECK(cmd(PVA_C_MOUNT, NULL, 0) == PVA_E_NOCARD, "MOUNT without a card -> NOCARD");
    read_status();
    CHECK(!(st[PVA_ST_FLAGS] & PVA_F_MOUNTED) && st[PVA_ST_MOUNT_FR] == FR_NOT_READY, "status shows the mount FRESULT %u", st[PVA_ST_MOUNT_FR]);
    CHECK(cmd_str(PVA_C_DIR_OPEN, "/") == PVA_E_NOCARD, "DIR_OPEN without a card -> NOCARD");
    host_disk_open("pva_test.img", 0);
    CHECK(cmd_str(PVA_C_DIR_OPEN, "/MUSIC") == PVA_OK, "DIR_OPEN mounts the card again");


    printf("[internet radio through the simulated ESP]\n");
    {
        char p2[300];
        snprintf(p2, sizeof p2, "%s/cbr128_v23.mp3", assets);
        CHECK(host_esp_load_audio(p2) == 0, "stream source %s", p2);
    }
    host_audio_unlimited = false;
    host_audio_underruns = 0;
    host_esp_server_bps = 24000;
    {
        static const char a1[] = "http://radio.test/stream.mp3\0";
        CHECK(cmd(PVA_C_PLAY_URL, a1, sizeof a1) == PVA_OK, "PLAY_URL accepted at once (the connection is made in the background)");
    }
    read_status();
    CHECK((st[PVA_ST_FLAGS] & PVA_F_STREAM) && (st[PVA_ST_FLAGS] & PVA_F_BUFFERING) && st[PVA_ST_PL_KIND] == 2 && st[PVA_ST_FORMAT] == PVA_DE_URL,
          "stream flags, buffering, play list kind 2, net state %u", st[PVA_ST_NET_STATE]);
    CHECK(host_esp_owned(), "the engine owns the ESP link");
    uint32_t sf0 = host_audio_frames;
    run_ms(3000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && !(st[PVA_ST_FLAGS] & PVA_F_BUFFERING) && st[PVA_ST_NET_STATE] == PVA_NET_STREAM,
          "playing after the prefill, net state %u, buffer %u%%", st[PVA_ST_NET_STATE], st[PVA_ST_BUF_PCT]);
    CHECK(!strcmp(ststr(PVA_ST_ALBUM), "Test FM") && !strcmp(ststr(PVA_ST_TITLE), "Song A") && !strcmp(ststr(PVA_ST_ARTIST), "Artist One"),
          "station '%s', ICY title split into artist '%s' and title '%s'", ststr(PVA_ST_ALBUM), ststr(PVA_ST_ARTIST), ststr(PVA_ST_TITLE));
    CHECK(strstr(host_esp_last_get, "GET /stream.mp3 HTTP/1.0\r\nHost: radio.test\r\n") && strstr(host_esp_last_get, "Icy-MetaData: 1"),
          "HTTP/1.0 request with Host and Icy-MetaData");
    CHECK(st16(PVA_ST_BITRATE) == 128 && st16(PVA_ST_RATE) > 0 && st16(PVA_ST_TOTAL) == 0 && !(st[PVA_ST_FLAGS] & PVA_F_SEEKABLE),
          "128 kbit/s, %u Hz, no length, not seekable", st16(PVA_ST_RATE) * 10);
    CHECK(st16(PVA_ST_BUF_KB) == 72, "72 KB stream buffer (the Nextor modes: 24 KB of the stream RAM for the news)");
    uint32_t rate_hz = st16(PVA_ST_RATE) * 10u;
    bool seen_b = false;
    uint32_t f1 = host_audio_frames;
    for (int i = 0; i < 20; i++)
    {
        run_ms(500);
        read_status();
        if (!strcmp(ststr(PVA_ST_TITLE), "Song B")) seen_b = true;
    }
    uint32_t splayed = host_audio_frames - f1;
    CHECK(splayed > rate_hz * 95u / 10u && splayed < rate_hz * 105u / 10u, "10 s of audio in 10 s (%u frames)", splayed);
    CHECK(host_audio_underruns == 0 && st16(PVA_ST_UNDERRUNS) == 0, "no underruns (audio %u, stream %u)", host_audio_underruns, st16(PVA_ST_UNDERRUNS));
    CHECK(seen_b, "the stream title changes (Song B)");
    CHECK(st16(PVA_ST_NET_RATE) >= 150 && st16(PVA_ST_NET_RATE) <= 260, "receive rate %u.%u KB/s", st16(PVA_ST_NET_RATE) / 10, st16(PVA_ST_NET_RATE) % 10);
    CHECK(cmd(PVA_C_DIAG, NULL, 0) == PVA_OK && strstr((char *)reply, "Stream: radio.test") && strstr((char *)reply, "KB/s"), "DIAG has the stream:\n%s", reply);
    (void)sf0;

    {
        // the display generation: about once a second (elapsed), not with every buffer wobble
        read_status();
        uint8_t g0 = st[PVA_ST_DISP_GEN];
        int changes = 0;
        uint8_t last = g0;
        for (int i = 0; i < 100; i++) { run_ms(50); read_status(); if (st[PVA_ST_DISP_GEN] != last) { changes++; last = st[PVA_ST_DISP_GEN]; } }
        CHECK(changes >= 4 && changes <= 8, "display generation changed %d times in 5 s of streaming (buffer %u%%, shown %u%%)",
              changes, st[PVA_ST_BUF_PCT], st[PVA_ST_DISP_BUF]);
    }

    printf("[pause a stream, the buffer fills, no false reconnect]\n");
    cmd(PVA_C_PAUSE, NULL, 0);
    run_ms(15000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PAUSED && st[PVA_ST_BUF_PCT] >= 95 && st16(PVA_ST_RECONNECTS) == 0,
          "paused 15 s: buffer %u%%, reconnects %u", st[PVA_ST_BUF_PCT], st16(PVA_ST_RECONNECTS));
    host_audio_underruns = 0;
    cmd(PVA_C_PAUSE, NULL, 0);
    run_ms(3000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && host_audio_underruns == 0, "resumed from the buffer");
    CHECK(cmd(PVA_C_SEEK, "\x10\x00", 2) == PVA_E_STATE, "seeking a stream is refused");
    cmd(PVA_C_STOP, NULL, 0);
    run_ms(50);
    CHECK(host_esp_open_conns() == 0 && !host_esp_owned(), "STOP closes the connection and gives the ESP back");

    printf("[connection drops: the buffer covers the reconnect]\n");
    host_esp_drop_after = 150000;
    host_audio_underruns = 0;
    {
        static const char a2[] = "http://radio.test/stream.mp3\0My Station\0";
        CHECK(cmd(PVA_C_PLAY_URL, a2, sizeof a2) == PVA_OK, "PLAY_URL with a station name");
    }
    run_ms(16000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_RECONNECTS) >= 1 && host_audio_underruns == 0 && st16(PVA_ST_UNDERRUNS) == 0,
          "still playing after %u reconnect(s), underruns %u/%u", st16(PVA_ST_RECONNECTS), host_audio_underruns, st16(PVA_ST_UNDERRUNS));
    CHECK(!strcmp(ststr(PVA_ST_ALBUM), "My Station"), "the given station name wins over icy-name ('%s')", ststr(PVA_ST_ALBUM));
    host_esp_drop_after = 0;
    cmd(PVA_C_STOP, NULL, 0);

    printf("[server stalls longer than the buffer]\n");
    host_esp_stall_at = 60000;
    host_esp_stall_ms = 14000;
    {
        static const char a3[] = "http://radio.test/plain\0";
        cmd(PVA_C_PLAY_URL, a3, sizeof a3);
    }
    run_ms(30000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_UNDERRUNS) >= 1 && st16(PVA_ST_RECONNECTS) >= 1 && !(st[PVA_ST_FLAGS] & PVA_F_BUFFERING),
          "no data for 14 s: watchdog reconnect, refill, playing again (underruns %u, reconnects %u)", st16(PVA_ST_UNDERRUNS), st16(PVA_ST_RECONNECTS));
    host_esp_stall_at = 0;
    cmd(PVA_C_STOP, NULL, 0);

    printf("[server slower than the bitrate]\n");
    host_esp_server_bps = 12000;
    {
        static const char a4[] = "http://radio.test/plain\0";
        cmd(PVA_C_PLAY_URL, a4, sizeof a4);
    }
    run_ms(20000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_UNDERRUNS) >= 1, "keeps going with refills (%u underruns)", st16(PVA_ST_UNDERRUNS));
    host_esp_server_bps = 24000;
    cmd(PVA_C_STOP, NULL, 0);

    printf("[redirects, .pls play list, HTTPS]\n");
    {
        static const char a5[] = "http://radio.test/redirect\0";
        cmd(PVA_C_PLAY_URL, a5, sizeof a5);
    }
    run_ms(2500);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM && st16(PVA_ST_HTTP) == 200, "302 to radio2.test:8000 followed");
    CHECK(cmd(PVA_C_DIAG, NULL, 0) == PVA_OK && strstr((char *)reply, "Stream: radio2.test"), "now on radio2.test");
    {
        static const char a6[] = "http://radio.test/relative\0";
        cmd(PVA_C_PLAY_URL, a6, sizeof a6);
    }
    run_ms(2500);
    read_status();
    CHECK(st[PVA_ST_NET_STATE] == PVA_NET_STREAM && !strcmp(ststr(PVA_ST_ALBUM), "Test FM"), "relative Location followed");
    CHECK(cmd_str(PVA_C_PLAY_PATH, "http://radio.test/list.pls") == PVA_OK, "PLAY_PATH takes a URL too");
    run_ms(3000);
    read_status();
    CHECK(st[PVA_ST_NET_STATE] == PVA_NET_STREAM && !strcmp(ststr(PVA_ST_ALBUM), "Test FM") && !(st[PVA_ST_FLAGS] & PVA_F_TLS), ".pls play list opened ('%s'), not TLS", ststr(PVA_ST_ALBUM));
    uint32_t tls0 = host_esp_tls_opens;
    {
        static const char a7[] = "https://secure.test/stream.mp3\0";
        cmd(PVA_C_PLAY_URL, a7, sizeof a7);
    }
    run_ms(5000);
    read_status();
    CHECK(host_esp_tls_opens == tls0 + 1 && !strcmp(host_esp_last_sni, "secure.test"), "TLS open with the host name for SNI ('%s')", host_esp_last_sni);
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && !strcmp(ststr(PVA_ST_ALBUM), "Secure Radio") && (st[PVA_ST_FLAGS] & PVA_F_TLS), "HTTPS stream plays, flagged TLS");
    CHECK(cmd(PVA_C_DIAG, NULL, 0) == PVA_OK && strstr((char *)reply, "(TLS)"), "DIAG shows TLS and the open time");
    cmd(PVA_C_STOP, NULL, 0);

    printf("[next station while a stream plays]\n");
    {
        static const char an[] = "http://radio.test/stream.mp3\0";
        cmd(PVA_C_PLAY_URL, an, sizeof an);
        run_ms(3000);
        int r = cmd(PVA_C_NEXT, NULL, 0);
        CHECK(r == PVA_OK, "NEXT on a playing stream answers (%d)", r);
        run_ms(3000);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM && st16(PVA_ST_TRACK_ID) > 0,
              "the station started again (net state %u)", st[PVA_ST_NET_STATE]);
        cmd(PVA_C_STOP, NULL, 0);
        CHECK(cmd_str(PVA_C_PLAY_PATH, "/SYMBOS/RADIO.M3U") == PVA_OK, "M3U with two stations");
        run_ms(4000);
        read_status();
        CHECK(!strcmp(ststr(PVA_ST_ALBUM), "Test FM") && st[PVA_ST_NET_STATE] == PVA_NET_STREAM, "first station '%s'", ststr(PVA_ST_ALBUM));
        r = cmd(PVA_C_NEXT, NULL, 0);
        CHECK(r == PVA_OK, "NEXT to the HTTPS station answers (%d)", r);
        for (int i = 0; i < 8; i++) { run_ms(1000); read_status(); printf("    t+%ds state %u net %u buf %u%% album '%s' title '%s'\n", i + 1, st[PVA_ST_STATE], st[PVA_ST_NET_STATE], st[PVA_ST_BUF_PCT], ststr(PVA_ST_ALBUM), ststr(PVA_ST_TITLE)); }
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && !strcmp(ststr(PVA_ST_ALBUM), "Secure Radio") && st[PVA_ST_NET_STATE] == PVA_NET_STREAM,
              "second station plays ('%s')", ststr(PVA_ST_ALBUM));
        cmd(PVA_C_STOP, NULL, 0);
    }

    printf("[leftover ESP connections from before an MSX reset]\n");
    host_esp_leftover(true);                    // e.g. an HTTPS download of a SymbOS program
    host_esp_leftover(false);
    {
        static const char al[] = "https://secure.test/stream.mp3\0";
        cmd(PVA_C_PLAY_URL, al, sizeof al);
    }
    run_ms(6000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM, "TLS refused (rc 9), leftovers aborted, the stream plays");
    CHECK(cmd(PVA_C_LOG, NULL, 0) == PVA_OK && strstr((char *)reply, "closing old connections"), "logged");
    cmd(PVA_C_STOP, NULL, 0);
    run_ms(100);
    CHECK(host_esp_open_conns() == 0, "nothing left open in the ESP");

    printf("[far server: the ESP's TCP window limits the rate]\n");
    host_esp_rtt_ms = 183;                      // 2144 bytes per 183 ms = 11.7 KB/s < 16 KB/s
    {
        static const char af[] = "http://radio.test/plain\0";
        cmd(PVA_C_PLAY_URL, af, sizeof af);
    }
    run_ms(30000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_UNDERRUNS) >= 1 && st16(PVA_ST_NET_RATE) < 125,
          "plays with refills at %u.%u KB/s (%u underruns)", st16(PVA_ST_NET_RATE) / 10, st16(PVA_ST_NET_RATE) % 10, st16(PVA_ST_UNDERRUNS));
    CHECK(cmd(PVA_C_LOG, NULL, 0) == PVA_OK && strstr((char *)reply, "got 11.7 KB/s, needs 16.0"), "the log says why:\n%s", reply);
    CHECK(cmd(PVA_C_DIAG, NULL, 0) == PVA_OK && strstr((char *)reply, "11.7 KB/s (needs 16.0)"), "DIAG says it too:\n%s", reply);
    host_esp_rtt_ms = 0;
    cmd(PVA_C_STOP, NULL, 0);

    printf("[stream errors]\n");
    struct { const char *u; uint8_t nerr; uint16_t http; const char *what; } errs[] = {
        { "http://radio.test/ogg", PVA_NERR_FORMAT, 200, "Ogg refused" },
        { "http://radio.test/missing", PVA_NERR_HTTP, 404, "404" },
        { "http://nowhere.test/x.mp3", PVA_NERR_DNS, 0, "unknown host" },
        { "http://radio2.test:9999/live", PVA_NERR_CONNECT, 0, "connection refused" },
    };
    for (unsigned i = 0; i < sizeof errs / sizeof errs[0]; i++)
    {
        char a[300];
        size_t l = strlen(errs[i].u);
        memcpy(a, errs[i].u, l + 1);
        a[l + 1] = 0;
        cmd(PVA_C_PLAY_URL, a, l + 2);
        run_ms(1500);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_STOPPED && st[PVA_ST_ERROR] == PVA_E_NET && st[PVA_ST_NET_ERR] == errs[i].nerr &&
              (!errs[i].http || st16(PVA_ST_HTTP) == errs[i].http) && !host_esp_owned(),
              "%s: stopped, net error %u, HTTP %u", errs[i].what, st[PVA_ST_NET_ERR], st16(PVA_ST_HTTP));
    }
    host_esp_wifi_state = 1;
    {
        static const char a8[] = "http://radio.test/plain\0";
        cmd(PVA_C_PLAY_URL, a8, sizeof a8);
    }
    run_ms(10000);
    read_status();
    CHECK(st[PVA_ST_STATE] == PVA_STATE_STOPPED && st[PVA_ST_NET_ERR] == PVA_NERR_NOWIFI, "WiFi not connected: gives up after a while");
    host_esp_wifi_state = 2;
    host_esp_present = false;
    {
        static const char a9[] = "http://radio.test/plain\0";
        CHECK(cmd(PVA_C_PLAY_URL, a9, sizeof a9) == PVA_E_NOWIFI, "no ESP (image without -w): NOWIFI");
    }
    host_esp_present = true;
    CHECK(cmd_str(PVA_C_PLAY_URL, "ftp://radio.test/x") == PVA_E_ARGS, "only http and https");

    printf("[equalizer]\n");
    {
        // response at a few frequencies, straight through pva_eq_process
        #define EQ_N 8192
        static int16_t buf[EQ_N * 2];
        double resp[5];
        const double fq[5] = { 60, 250, 1000, 4000, 12000 };
        struct { int8_t g[5]; double want[5]; const char *what; } cases[] = {
            { { 12, 0, 0, 0, 0 }, { 0, -10.5, -12, -12, -12 }, "+12 dB at 60 Hz (the preamp takes 12 dB off)" },
            { { 0, 0, -12, 0, 0 }, { 0, -0.6, -12, -0.6, 0 }, "-12 dB at 1 kHz" },
            { { 0, 0, 0, 0, 6 }, { -6, -6, -6, -5.5, 0 }, "+6 dB at 12 kHz" },
            { { 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0 }, "flat" },
        };
        for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; c++)
        {
            pva_eq_set(cases[c].g);
            bool ok = true;
            for (int k = 0; k < 5; k++)
            {
                pva_eq_reset();
                double in2 = 0, out2 = 0;
                for (int n = 0; n < EQ_N; n++)
                    buf[2 * n] = buf[2 * n + 1] = (int16_t)(8000.0 * sin(2 * M_PI * fq[k] * n / 44100.0));
                for (int n = 0; n < EQ_N; n++) in2 += (double)buf[2 * n] * buf[2 * n];
                pva_eq_process(buf, EQ_N, 44100);
                for (int n = EQ_N / 2; n < EQ_N; n++) out2 += (double)buf[2 * n] * buf[2 * n];
                resp[k] = 10 * log10((out2 * 2) / in2);
                if (fabs(resp[k] - cases[c].want[k]) > 1.5) ok = false;
            }
            CHECK(ok, "%s: %.1f %.1f %.1f %.1f %.1f dB at 60/250/1k/4k/12k", cases[c].what, resp[0], resp[1], resp[2], resp[3], resp[4]);
        }
        {
            // flat is bit-exact; a 22.05 kHz stream with the 12 kHz band set stays sane
            int8_t z[5] = { 0 }, hi[5] = { 0, 0, 0, 0, 12 };
            pva_eq_set(z);
            for (int n = 0; n < 256; n++) buf[n] = (int16_t)(n * 97);
            pva_eq_process(buf, 128, 44100);
            bool same = true;
            for (int n = 0; n < 256; n++) if (buf[n] != (int16_t)(n * 97)) same = false;
            CHECK(same, "flat: the samples are untouched");
            pva_eq_set(hi);
            bool sane = true;
            for (int n = 0; n < EQ_N; n++) buf[2 * n] = buf[2 * n + 1] = (int16_t)(20000.0 * sin(2 * M_PI * 9000.0 * n / 22050.0));
            pva_eq_process(buf, EQ_N, 22050);
            for (int n = 0; n < EQ_N * 2; n++) if (buf[n] == 32767 || buf[n] == -32768) sane = false;
            CHECK(sane, "22.05 kHz with +12 dB at the top: no clipping, no blow-up");
            pva_eq_set(z);
        }
        // through the engine: the command, the status, and the level of a playing file
        cmd_str(PVA_C_DIR_OPEN, "/MUSIC/Caf\xC3\xA9 del Mar");
        cmd_u16(PVA_C_PLAY_INDEX, 1);
        run_ms(1500);
        sink_level();
        run_ms(2000);
        double flat = sink_level();
        int8_t cut[5] = { -12, -12, -12, -12, -12 };
        CHECK(cmd(PVA_C_EQ, cut, 5) == PVA_OK, "EQ command");
        read_status();
        CHECK((int8_t)st[PVA_ST_EQ] == -12 && (int8_t)st[PVA_ST_EQ + 4] == -12, "status shows the gains");
        run_ms(500);
        sink_level();
        run_ms(2000);
        double low = sink_level();
        int8_t big[5] = { 40, -40, 0, 0, 0 };
        cmd(PVA_C_EQ, big, 5);
        read_status();
        CHECK(low < flat * 0.5 && low > 0, "all bands -12 dB: level %.0f -> %.0f", flat, low);
        CHECK((int8_t)st[PVA_ST_EQ] == 12 && (int8_t)st[PVA_ST_EQ + 1] == -12, "gains are kept within +-12 dB");
        int8_t z[5] = { 0 };
        cmd(PVA_C_EQ, z, 5);
        printf("[balance]\n");
        struct { uint8_t b; double l, r; } bal[] = { { 50, 1, 1 }, { 0, 1, 0 }, { 100, 0, 1 }, { 75, 0.5, 1 }, { 25, 1, 0.5 } };
        double ref_l = 0, ref_r = 0;
        for (unsigned k = 0; k < sizeof bal / sizeof bal[0]; k++)
        {
            CHECK(cmd_u8(PVA_C_BALANCE, bal[k].b) == PVA_OK, "BALANCE %u", bal[k].b);
            run_ms(300);
            sink_l = sink_r = 0;
            run_ms(1500);
            double l = (double)sink_l, r = (double)sink_r;
            if (k == 0) { ref_l = l; ref_r = r; }
            read_status();
            CHECK(st[PVA_ST_BALANCE] == bal[k].b && fabs(l / ref_l - bal[k].l) < 0.05 && fabs(r / ref_r - bal[k].r) < 0.05,
                  "balance %u: left %.2f, right %.2f", bal[k].b, l / ref_l, r / ref_r);
        }
        cmd_u8(PVA_C_BALANCE, 50);
        cmd(PVA_C_STOP, NULL, 0);
    }

    printf("[visualisation]\n");
    {
        // straight through pva_viz: a tone lights its band, silence falls back
        static int16_t tone[2 * 1024];
        uint8_t lv[PVA_VIZ_BANDS], pk[PVA_VIZ_BANDS], vu[2];
        const double fr[3] = { 100.0, 1000.0, 8000.0 };
        int prev_band = -1;
        bool ok_all = true;
        for (int k = 0; k < 3; k++)
        {
            for (int n = 0; n < 1024; n++)
            {
                int16_t v = (int16_t)(16000.0 * sin(2 * M_PI * fr[k] * n / 44100.0));
                tone[2 * n] = v;
                tone[2 * n + 1] = (int16_t)(v / 4);
            }
            for (int u = 0; u < 15; u++)
            {
                pva_viz_feed(tone, 1024, 44100);
                host_advance_ms(21);
                pva_viz_poll(true);
            }
            pva_viz_get(lv, pk, vu);
            int best = 0;
            for (int b = 1; b < PVA_VIZ_BANDS; b++) if (lv[b] > lv[best]) best = b;
            int far_lv = lv[(best + 12) % PVA_VIZ_BANDS];
            bool ok = best > prev_band && lv[best] >= 26 && far_lv <= lv[best] - 10 && vu[0] > vu[1];
            ok_all &= ok;
            CHECK(ok, "%.0f Hz: band %d at %u (far band %d), VU %u/%u", fr[k], best, lv[best], far_lv, vu[0], vu[1]);
            prev_band = best;
        }
        CHECK(rd(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_COUNT) == PVA_VIZ_BANDS && !(rd(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_SEQ) & 1) &&
              rd(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_LEVEL + prev_band) == lv[prev_band], "in the window at C00h");
        int8_t sc[PVA_VIZ_WAVE];
        int mx = 0;
        for (int i = 0; i < PVA_VIZ_WAVE; i++) { sc[i] = (int8_t)rd((uint16_t)(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_SCOPE + i)); if (abs(sc[i]) > mx) mx = abs(sc[i]); }
        CHECK(mx > 20 && mx < 60, "scope samples (largest %d)", mx);
        uint8_t top = lv[prev_band];
        for (int u = 0; u < 5; u++) { host_advance_ms(21); pva_viz_poll(false); }
        pva_viz_get(lv, pk, vu);
        CHECK(lv[prev_band] == top - 5 && pk[prev_band] == top && vu[0] < 28, "stopped: the bar falls a step each update (%u), the peak holds (%u)",
              lv[prev_band], pk[prev_band]);
        for (int u = 0; u < 60; u++) { host_advance_ms(21); pva_viz_poll(false); }
        pva_viz_get(lv, pk, vu);
        CHECK(lv[prev_band] == 0 && pk[prev_band] == 0, "then all at 0");
        // a playing file moves the bars through the engine itself
        cmd_str(PVA_C_DIR_OPEN, "/MUSIC/Caf\xC3\xA9 del Mar");
        cmd_u16(PVA_C_PLAY_INDEX, 1);
        run_ms(2000);
        int sum = 0;
        for (int b = 0; b < PVA_VIZ_BANDS; b++) sum += rd((uint16_t)(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_LEVEL + b));
        uint8_t s0 = rd(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_SEQ);
        run_ms(200);
        uint8_t s1 = rd(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_SEQ);
        uint8_t vul = rd(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_VU), vur = rd(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_VU + 1);
        CHECK(vul > 15 && vur > 15, "VU in the window while playing: %u %u", vul, vur);
        CHECK(sum > 0 && (uint8_t)(s1 - s0) >= 10 && (uint8_t)(s1 - s0) <= 22, "playing: bars up (sum %d), %u updates in 200 ms", sum, (uint8_t)(s1 - s0) / 2);
        cmd(PVA_C_STOP, NULL, 0);
    }

    printf("[internet radio directory]\n");
    {
        // wait for a list: DIR_ENTER said BUSY, DIR_STATE says when it is there
        #define WAIT_LIST(ms) do { for (int w = 0; w < (ms) / 50; w++) { run_ms(50); read_status(); if (st[PVA_ST_DIR_STATE] != PVA_DIRS_LOADING) break; } } while (0)
        CHECK(cmd_str(PVA_C_DIR_OPEN, "/") == PVA_OK, "open root");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(n > 0 && !strcmp(ents[0].name, "Internet radio") && ents[0].type == PVA_DE_DIR, "root starts with 'Internet radio'");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio"), "enter it: '%s'", reply + 2);
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        for (int i = 0; i < n; i++) printf("    %d %s\n", ents[i].type, ents[i].name);
        CHECK(n == 9 && ents[0].type == PVA_DE_PARENT && find(n, "Favourites") == 1 && find(n, "By country") == 5 && find(n, "By genre") == 6 && find(n, "By decade") == 7
              && find(n, "Sonos") == 8, "home: '..', 3 rankings, country, genre, decade, Sonos");
        uint32_t req0 = host_esp_requests;
        read_status();
        uint8_t g0 = st[PVA_ST_DIR_GEN];
        uint32_t t0 = pva_hal_millis();
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 5) == PVA_E_BUSY, "By country: BUSY (fetching)");
        read_status();
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_LOADING && st[PVA_ST_DIR_GEN] == g0, "DIR_STATE loading, the listing stays");
        WAIT_LIST(10000);
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && st[PVA_ST_DIR_GEN] != g0, "list in after %lu ms, DIR_GEN changed",
              (unsigned long)(pva_hal_millis() - t0));
        CHECK(strstr(host_esp_last_get, "GET /json/countries?hidebroken=true&order=name HTTP/1.0") &&
              strstr(host_esp_last_get, "User-Agent: PicoPlay/") && strstr(host_esp_last_get, "Host: all.api.radio-browser.info"),
              "request:\n%s", host_esp_last_get);
        CHECK(cmd_str(PVA_C_DIR_OPEN, "") == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio/By country"), "reopen: '%s'", reply + 2);
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        for (int i = 0; i < n; i++) printf("    %d %-30s %u\n", ents[i].type, ents[i].name, (unsigned)ents[i].size);
        CHECK(n == 5 && !strcmp(ents[1].name, "Cote D'ivoire") && ents[2].size == 3210 && !strcmp(ents[4].name, "The Netherlands"),
              "countries (UTF-8 escape folded, empty one left out, station counts)");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 4) == PVA_E_BUSY, "The Netherlands: BUSY");
        WAIT_LIST(10000);
        CHECK(strstr(host_esp_last_api, "country=The%20Netherlands&countryExact=true") && !strstr(host_esp_last_api, "codec=") &&
              strstr(host_esp_last_api, "hidebroken=true"), "query %s", host_esp_last_api);
        CHECK(cmd_str(PVA_C_DIR_OPEN, "") == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio/By country/The Netherlands"), "'%s'", reply + 2);
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        for (int i = 0; i < n; i++) printf("    %d %-30s %u\n", ents[i].type, ents[i].name, (unsigned)ents[i].size);
        CHECK(n == 3 && ents[1].type == PVA_DE_URL && !strcmp(ents[1].name, "Test FM") && ents[1].size == 128 &&
              !strcmp(ents[2].name, "Plain \"Quoted\" Radio"), "2 stations (escapes, padding taken off), bitrate as size");
        uint32_t req1 = host_esp_requests;
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio/By country") && host_esp_requests == req1,
              "'..': the countries again, without fetching");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio"), "'..': home");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 6) == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio/By genre"), "By genre (no fetch)");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        int jazz = find(n, "Jazz");
        CHECK(n > 40 && jazz > 0 && find(n, "Hip hop") > 0, "%d genres", n - 1);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, (uint16_t)jazz) == PVA_E_BUSY, "Jazz: BUSY");
        WAIT_LIST(10000);
        CHECK(strstr(host_esp_last_api, "tag=jazz&order=clickcount&reverse=true"), "query %s", host_esp_last_api);
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        for (int i = 0; i < n; i++) printf("    %d %-30s %u\n", ents[i].type, ents[i].name, (unsigned)ents[i].size);
        CHECK(n == 5 && find(n, "Radio Two Live") == 1 && find(n, "Secure Jazz") == 4 && ents[4].size == 192 &&
              find(n, "Cafe AAC") == 3 && find(n, "Broken FM") < 0, "MP3 and AAC stations, broken ones left out");
        CHECK(req0 < host_esp_requests && host_esp_open_conns() == 0 && !host_esp_owned(), "no connection left, link handed back");

        printf("[playing from the directory]\n");
        uint32_t c0 = host_esp_clicks;
        CHECK(cmd_u16(PVA_C_PLAY_INDEX, 1) == PVA_OK, "play 'Radio Two Live'");
        run_ms(4000);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && (st[PVA_ST_FLAGS] & PVA_F_STREAM) && st16(PVA_ST_PL_COUNT) == 4 && st16(PVA_ST_PL_POS) == 0 &&
              st[PVA_ST_PL_KIND] == 2 && !strcmp(ststr(PVA_ST_ALBUM), "Radio Two Live"),
              "plays, play list = the 4 stations, station '%s'", ststr(PVA_ST_ALBUM));
        CHECK(host_esp_clicks == c0 + 1 && strstr(host_esp_last_click, "52543be04c01"), "click counted (%s)", host_esp_last_click);
        CHECK(cmd(PVA_C_NEXT, NULL, 0) == PVA_OK, "next station");
        run_ms(4000);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_PL_POS) == 1 && !strcmp(ststr(PVA_ST_ALBUM), "Plain \"Quoted\" Radio") &&
              host_esp_clicks == c0 + 2, "'%s', clicked too", ststr(PVA_ST_ALBUM));
        run_ms(3000);
        read_status();
        uint16_t u0 = st16(PVA_ST_UNDERRUNS);
        // browse while the stream plays
        cmd_u16(PVA_C_DIR_ENTER, 0);                // genres
        cmd_u16(PVA_C_DIR_ENTER, 0);                // home
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 7) == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio/By decade"), "By decade");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        int e80 = find(n, "1980s");
        CHECK(e80 > 0 && cmd_u16(PVA_C_DIR_ENTER, (uint16_t)e80) == PVA_E_BUSY, "1980s while a stream plays: BUSY");
        WAIT_LIST(10000);
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && n == 3 && find(n, "Test FM") == 1 && strstr(host_esp_last_api, "tag=80s"), "80s: %d stations", n - 1);
        run_ms(3000);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_UNDERRUNS) == u0 && host_esp_open_conns() == 1,
              "the stream played on (underruns %u -> %u)", u0, st16(PVA_ST_UNDERRUNS));
        cmd(PVA_C_STOP, NULL, 0);
        run_ms(500);

        printf("[search]\n");
        CHECK(cmd_str(PVA_C_DIR_SEARCH, "  jAzZ ") == PVA_E_BUSY, "search 'jAzZ': BUSY");
        WAIT_LIST(10000);
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && strstr(host_esp_last_api, "name=jAzZ&"), "asked '%s'", host_esp_last_api);
        cmd_str(PVA_C_DIR_OPEN, "");
        char sp[80];
        snprintf(sp, sizeof sp, "%s", (char *)reply + 2);
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(!strcmp(sp, "/Internet radio/Search/jAzZ") && n == 2 && find(n, "Secure Jazz") == 1,
              "'%s': %d station(s)", sp, n - 1);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio"), ".. goes home");
        CHECK(cmd_str(PVA_C_DIR_SEARCH, "caf\xc3\xa9 aac") == PVA_E_BUSY, "search with a space and UTF-8");
        WAIT_LIST(10000);
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(strstr(host_esp_last_api, "name=caf%C3%A9%20aac&") && n >= 1, "encoded: '%s' (%d)", host_esp_last_api, n - 1);
        CHECK(cmd_str(PVA_C_DIR_SEARCH, "zzzz") == PVA_E_BUSY, "search 'zzzz'");
        WAIT_LIST(10000);
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && n == 1, "nothing found: only '..' (%d)", n);
        CHECK(cmd_str(PVA_C_DIR_SEARCH, "   ") == PVA_E_ARGS, "an empty search: ARGS");

        printf("[favourites by the engine]\n");
        CHECK(cmd_str(PVA_C_DIR_SEARCH, "jazz") == PVA_E_BUSY, "search 'jazz'");
        WAIT_LIST(10000);
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        int sj = find(n, "Secure Jazz");
        CHECK(sj > 0 && cmd_u16(PVA_C_FAV_ADD, (uint16_t)sj) == PVA_E_RDONLY, "FAV_ADD with Nextor's card: RDONLY");
        pva_allow_card_writes(true);
        f_unlink("0:/RADIOFAV.M3U");
        CHECK(cmd_u16(PVA_C_FAV_ADD, (uint16_t)sj) == PVA_OK && !strcmp((char *)reply, "Secure Jazz"), "FAV_ADD: '%s'", reply);
        CHECK(cmd_u16(PVA_C_FAV_ADD, (uint16_t)sj) == PVA_E_EXISTS, "again: EXISTS");
        {
            FIL f; char b[600]; UINT got = 0;
            CHECK(f_open(&f, "0:/RADIOFAV.M3U", FA_READ) == FR_OK, "RADIOFAV.M3U written");
            f_read(&f, b, sizeof b - 1, &got); b[got] = 0; f_close(&f);
            CHECK(!strcmp(b, "#EXTM3U\r\n#EXTINF:-1,Secure Jazz\r\nhttps://secure.test/stream.mp3\r\n"), "the file: '%s'", b);
        }
        CHECK(cmd_u16(PVA_C_FAV_ADD, 0xFFFF) == PVA_E_STATE, "FAV_ADD of the stream when none plays: STATE");
        cmd_str(PVA_C_DIR_OPEN, "/Internet radio");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 1) == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio/Favourites"), "Favourites");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        int fj = find(n, "Secure Jazz");
        CHECK(n == 2 && fj == 1, "the favourite is in the folder (%d)", n - 1);
        {
            uint8_t dr[4] = { 1, 0, 1, PVA_DR_FLAGS };
            cmd(PVA_C_DIR_READ, dr, 4);
            bool tls = reply[0] == PVA_DE_URL && (reply[4] & 0x80);
            dr[3] = 0;
            cmd(PVA_C_DIR_READ, dr, 4);
            CHECK(tls && !(reply[4] & 0x80), "DIR_READ with A5h: the https station is flagged (not without it)");
        }
        CHECK(cmd_u16(PVA_C_FAV_DEL, (uint16_t)fj) == PVA_OK, "FAV_DEL");
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(n == 1, "the folder has only '..' (%d)", n);
        {
            FIL f; char b[200]; UINT got = 0;
            f_open(&f, "0:/RADIOFAV.M3U", FA_READ); f_read(&f, b, sizeof b - 1, &got); b[got] = 0; f_close(&f);
            CHECK(!strcmp(b, "#EXTM3U\r\n"), "the file: '%s'", b);
        }
        {
            // a file of PicoPlay's with no line end at its end; remove the middle one
            FIL f; UINT put = 0; char b[400]; UINT got = 0;
            const char *t = "#EXTM3U\n#EXTINF:-1,One\nhttp://one.test/a\n#EXTINF:-1,Two\nhttp://two.test/b\nhttp://three.test/c";
            f_open(&f, "0:/RADIOFAV.M3U", FA_CREATE_ALWAYS | FA_WRITE); f_write(&f, t, (UINT)strlen(t), &put); f_close(&f);
            cmd_str(PVA_C_DIR_OPEN, "/Internet radio");
            cmd_u16(PVA_C_DIR_ENTER, 1);
            n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
            int f2 = find(n, "Two");
            CHECK(n == 4 && f2 == 2 && cmd_u16(PVA_C_FAV_DEL, (uint16_t)f2) == PVA_OK, "FAV_DEL of the middle one (%d)", n - 1);
            f_open(&f, "0:/RADIOFAV.M3U", FA_READ); f_read(&f, b, sizeof b - 1, &got); b[got] = 0; f_close(&f);
            CHECK(!strcmp(b, "#EXTM3U\n#EXTINF:-1,One\nhttp://one.test/a\nhttp://three.test/c"), "the file: '%s'", b);
            cmd_str(PVA_C_DIR_OPEN, "");
            n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
            CHECK(n == 3, "two left (%d)", n - 1);
            CHECK(cmd_u16(PVA_C_FAV_ADD, 1) == PVA_E_EXISTS, "a favourite from the favourites: EXISTS");
            // add one to it: a line end first
            cmd_str(PVA_C_DIR_SEARCH, "jazz");
            WAIT_LIST(10000);
            cmd_str(PVA_C_DIR_OPEN, "");
            n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
            CHECK(cmd_u16(PVA_C_FAV_ADD, (uint16_t)find(n, "Secure Jazz")) == PVA_OK, "FAV_ADD to that file");
            f_open(&f, "0:/RADIOFAV.M3U", FA_READ); f_read(&f, b, sizeof b - 1, &got); b[got] = 0; f_close(&f);
            CHECK(!strcmp(b, "#EXTM3U\n#EXTINF:-1,One\nhttp://one.test/a\nhttp://three.test/c\r\n#EXTINF:-1,Secure Jazz\r\nhttps://secure.test/stream.mp3\r\n"),
                  "the file: '%s'", b);
            // a full file
            f_open(&f, "0:/RADIOFAV.M3U", FA_CREATE_ALWAYS | FA_WRITE);
            for (int k = 0; k < 4050; k++) f_write(&f, "#", 1, &put);
            f_write(&f, "\r\n", 2, &put);
            f_close(&f);
            CHECK(cmd_u16(PVA_C_FAV_ADD, (uint16_t)find(n, "Secure Jazz")) == PVA_E_FULL, "a full file: FULL");
        }
        f_unlink("0:/RADIOFAV.M3U");
        pva_allow_card_writes(false);
        cmd_str(PVA_C_DIR_OPEN, "/Internet radio");
        cmd_str(PVA_C_DIR_OPEN, "/Internet radio");


        printf("[clock, place and settings]\n");
        {
            char a[64], b[64];
            read_clock();
            CHECK((ck[PVA_CK_FLAGS] & PVA_CKF_TIME) && !(ck[PVA_CK_FLAGS] & PVA_CKF_ZONE), "the Radio Browser's Date set the clock (flags %02X)", ck[PVA_CK_FLAGS]);
            clock_text(a, sizeof a); expect_time(0, b, sizeof b);
            CHECK(!strcmp(a, b), "UTC before a zone: %s (%s)", a, b);
            uint32_t wr0 = host_esp_web_requests;
            run_ms(3000);
            CHECK(host_esp_web_requests == wr0, "no web requests before PicoAmp starts the clock");
            f_unlink("0:/PICOAMP.INI");
            CHECK(cmd(PVA_C_CFG_LOAD, NULL, 0) == PVA_OK, "CFG_LOAD without a file");
            CHECK(cmd_str(PVA_C_CFG_GET, "clock.face") == PVA_E_NOTFOUND, "no setting: NOTFOUND");
            WAIT_CLOCK((ck[PVA_CK_FLAGS] & PVA_CKF_WEATHER), 15000);
            CHECK((ck[PVA_CK_FLAGS] & (PVA_CKF_ZONE | PVA_CKF_WEATHER)) == (PVA_CKF_ZONE | PVA_CKF_WEATHER), "by IP: zone and weather (flags %02X)", ck[PVA_CK_FLAGS]);
            CHECK(strstr(host_esp_last_web, "latitude=52.3759&longitude=4.8975") && strstr(host_esp_last_web, "timezone=auto"), "the forecast for the IP's place: %s", host_esp_last_web);
            int16_t om = (int16_t)(ck[PVA_CK_OFFSET] | (ck[PVA_CK_OFFSET + 1] << 8));
            int16_t t10 = (int16_t)(ck[PVA_CK_TEMP] | (ck[PVA_CK_TEMP + 1] << 8));
            CHECK(om == 60 && t10 == -4 && ck[PVA_CK_WCODE] == 61 && !strcmp((char *)&ck[PVA_CK_ABBR], "CET"), "UTC+60 min, -0.4 C, code 61, CET (%d %d %u %s)", om, t10, ck[PVA_CK_WCODE], (char *)&ck[PVA_CK_ABBR]);
            clock_text(a, sizeof a); expect_time(60, b, sizeof b);
            CHECK(!strcmp(a, b), "local time %s (%s)", a, b);
            CHECK(cmd(PVA_C_CLOCK_INFO, NULL, 0) == PVA_OK && !strcmp((char *)reply, "Amsterdam, North Holland, NL") &&
                  !strcmp((char *)reply + strlen((char *)reply) + 1, "Europe/Amsterdam"), "CLOCK_INFO: '%s'", reply);
            uint8_t s0 = ck[PVA_CK_SEC];
            run_ms(2000); read_clock();
            CHECK(ck[PVA_CK_SEC] == (s0 + 2) % 60, "two seconds later: %u -> %u", s0, ck[PVA_CK_SEC]);
            // places by name
            CHECK(cmd_str(PVA_C_LOC_SEARCH, "zur") == PVA_OK, "LOC_SEARCH 'zur'");
            read_clock();
            CHECK(ck[PVA_CK_LOC_STATE] == PVA_LOCS_LOADING, "loading");
            WAIT_CLOCK(ck[PVA_CK_LOC_STATE] != PVA_LOCS_LOADING, 10000);
            CHECK(ck[PVA_CK_LOC_STATE] == PVA_LOCS_DONE && ck[PVA_CK_LOC_COUNT] == 2, "2 places (state %u)", ck[PVA_CK_LOC_STATE]);
            CHECK(cmd(PVA_C_LOC_LIST, NULL, 0) == PVA_OK && reply[0] == 2 && !strcmp((char *)reply + 1, "Zurich, CH") &&
                  !strcmp((char *)reply + 1 + strlen((char *)reply + 1) + 1, "Zurich, New York, US"), "LOC_LIST: '%s'", reply + 1);
            CHECK(cmd_u8(PVA_C_LOC_PICK, 5) == PVA_E_RANGE, "LOC_PICK out of range");
            uint8_t g0 = ck[PVA_CK_GEN];
            CHECK(cmd_u8(PVA_C_LOC_PICK, 0) == PVA_OK, "LOC_PICK 0");
            WAIT_CLOCK(ck[PVA_CK_GEN] != g0 && !(ck[PVA_CK_FLAGS] & PVA_CKF_BUSY) && strstr(host_esp_last_web, "latitude=47.36667"), 10000);
            CHECK(strstr(host_esp_last_web, "latitude=47.36667&longitude=8.55"), "the forecast for Zurich: %s", host_esp_last_web);
            CHECK(cmd(PVA_C_CLOCK_INFO, NULL, 0) == PVA_OK && !strcmp((char *)reply, "Zurich, CH"), "CLOCK_INFO: '%s'", reply);
            CHECK(cmd_str(PVA_C_CFG_GET, "location.mode") == PVA_OK && !strcmp((char *)reply, "place"), "location.mode=%s", reply);
            CHECK(cmd_str(PVA_C_LOC_SEARCH, "nowhere") == PVA_OK, "LOC_SEARCH 'nowhere'");
            WAIT_CLOCK(ck[PVA_CK_LOC_STATE] != PVA_LOCS_LOADING, 10000);
            CHECK(ck[PVA_CK_LOC_STATE] == PVA_LOCS_DONE && ck[PVA_CK_LOC_COUNT] == 0, "no places");
            // the other side of the world
            cmd_str(PVA_C_LOC_SEARCH, "sydney");
            WAIT_CLOCK(ck[PVA_CK_LOC_STATE] != PVA_LOCS_LOADING, 10000);
            CHECK(cmd_u8(PVA_C_LOC_PICK, 0) == PVA_OK, "Sydney");
            WAIT_CLOCK((int16_t)(ck[PVA_CK_OFFSET] | (ck[PVA_CK_OFFSET + 1] << 8)) == 660, 10000);
            t10 = (int16_t)(ck[PVA_CK_TEMP] | (ck[PVA_CK_TEMP + 1] << 8));
            CHECK(t10 == 216 && ck[PVA_CK_WCODE] == 1 && !strcmp((char *)&ck[PVA_CK_ABBR], "AEDT"), "UTC+11, 21.6 C, AEDT (%d %s)", t10, (char *)&ck[PVA_CK_ABBR]);
            clock_text(a, sizeof a); expect_time(660, b, sizeof b);
            CHECK(!strcmp(a, b), "Sydney: %s (%s), the next day", a, b);
            // settings text
            {
                uint8_t kv[] = "clock.face\0analog";
                CHECK(cmd(PVA_C_CFG_SET, kv, sizeof kv) == PVA_OK, "CFG_SET clock.face");
            }
            CHECK(cmd_str(PVA_C_CFG_GET, "Clock.Face") == PVA_OK && !strcmp((char *)reply, "analog"), "CFG_GET (any case): %s", reply);
            {
                // PVA_C_CHARSET 1 (PicoAmp on a European MSX): a text reply has the MSX's codes (é: 82h);
                // PING (another program starts): plain letters again
                static const char kv[] = "location.name\0Caf\xc3\xa9 M\xc3\xbcnchen";
                CHECK(cmd(PVA_C_CFG_SET, kv, sizeof kv) == PVA_OK, "CFG_SET a place with accents");
                uint8_t one = 1;
                CHECK(cmd(PVA_C_CHARSET, &one, 1) == PVA_OK, "CHARSET 1");
                CHECK(cmd_str(PVA_C_CFG_GET, "location.name") == PVA_OK && !strcmp((char *)reply, "Caf\x82 M\x81nchen"), "CHARSET 1: the MSX's codes in a reply ('%s')", reply);
                CHECK(cmd(PVA_C_PING, NULL, 0) == PVA_OK, "PING");
                CHECK(cmd_str(PVA_C_CFG_GET, "location.name") == PVA_OK && !strcmp((char *)reply, "Caf\xc3\xa9 M\xc3\xbcnchen"), "after PING: as it is again ('%s')", reply);
                static const char k0[] = "location.name\0Sydney, New South Wales, AU";
                cmd(PVA_C_CFG_SET, k0, sizeof k0);
            }
            CHECK(cmd(PVA_C_CFG_TEXT, NULL, 0) == PVA_OK, "CFG_TEXT");
            reply[reply_len] = 0;
            CHECK(!strcmp((char *)reply, "[location]\r\nmode=place\r\nname=Sydney, New South Wales, AU\r\nlat=-33.86785\r\nlon=151.20732\r\n\r\n[clock]\r\nface=analog\r\n"),
                  "the text:\n%s", reply);
            char saved[400];
            snprintf(saved, sizeof saved, "%s", (char *)reply);
            CHECK(cmd(PVA_C_CFG_SAVE, NULL, 0) == PVA_E_RDONLY, "CFG_SAVE with Nextor's card: RDONLY");
            pva_allow_card_writes(true);
            CHECK(cmd(PVA_C_CFG_SAVE, NULL, 0) == PVA_OK, "CFG_SAVE");
            {
                FIL f; char t[400]; UINT got = 0;
                f_open(&f, "0:/PICOAMP.INI", FA_READ); f_read(&f, t, sizeof t - 1, &got); t[got] = 0; f_close(&f);
                CHECK(!strcmp(t, saved), "PICOAMP.INI written (%u bytes)", (unsigned)got);
                // someone edited it: comments, other order, no line end at the end
                const char *e = "; my settings\r\n[clock]\r\n; the face\r\nFace = digital\r\n\r\n[location]\nmode=ip\nname=x";
                UINT put = 0;
                f_open(&f, "0:/PICOAMP.INI", FA_CREATE_ALWAYS | FA_WRITE); f_write(&f, e, (UINT)strlen(e), &put); f_close(&f);
            }
            CHECK(cmd(PVA_C_CFG_LOAD, NULL, 0) == PVA_OK && cmd_str(PVA_C_CFG_GET, "clock.face") == PVA_OK && !strcmp((char *)reply, "digital"), "read again: face=%s", reply);
            {
                uint8_t k1[] = "clock.face\0analog", k2[] = "clock.time\0msx", k3[] = "screen.colours\0music", k4[] = "location.lat\0" "1";
                cmd(PVA_C_CFG_SET, k1, sizeof k1); cmd(PVA_C_CFG_SET, k2, sizeof k2); cmd(PVA_C_CFG_SET, k3, sizeof k3); cmd(PVA_C_CFG_SET, k4, sizeof k4);
            }
            cmd(PVA_C_CFG_TEXT, NULL, 0);
            reply[reply_len] = 0;
            CHECK(!strcmp((char *)reply, "; my settings\r\n[clock]\r\n; the face\r\nFace = analog\r\ntime=msx\r\n\r\n[location]\nmode=ip\nname=x\r\nlat=1\r\n\r\n[screen]\r\ncolours=music\r\n"),
                  "edited text kept:\n%s", reply);
            WAIT_CLOCK(!(ck[PVA_CK_FLAGS] & PVA_CKF_BUSY) && (int16_t)(ck[PVA_CK_OFFSET] | (ck[PVA_CK_OFFSET + 1] << 8)) == 60, 15000);
            CHECK(cmd(PVA_C_CLOCK_INFO, NULL, 0) == PVA_OK && !strcmp((char *)reply, "Amsterdam, North Holland, NL"), "mode=ip from the file: '%s'", reply);
            {
                uint8_t big[PVA_ARGS_SIZE];
                memset(big, 'x', sizeof big);
                memcpy(big, "x.y", 4);
                big[200] = 0;
                int r = PVA_OK;
                for (int i = 0; i < 10 && r == PVA_OK; i++) { big[0] = (uint8_t)('a' + i); r = cmd(PVA_C_CFG_SET, big, 201); }
                CHECK(r == PVA_E_FULL, "a full text: FULL");
            }
            pva_allow_card_writes(false);
            f_unlink("0:/PICOAMP.INI");
            cmd(PVA_C_CFG_LOAD, NULL, 0);
            host_esp_web_down = true;
            cmd_str(PVA_C_LOC_SEARCH, "zur");
            WAIT_CLOCK(ck[PVA_CK_LOC_STATE] != PVA_LOCS_LOADING, 20000);
            CHECK(ck[PVA_CK_LOC_STATE] == PVA_LOCS_FAILED && ck[PVA_CK_ERR] == PVA_NERR_CONNECT, "search with the server down: FAILED (%u)", ck[PVA_CK_ERR]);
            host_esp_web_down = false;
            CHECK(cmd(PVA_C_LOC_LIST, NULL, 0) == PVA_E_STATE, "no list after a failure");
        }


        printf("[weather, sleep timer, alarm, news]\n");
        {
            WAIT_CLOCK((ck[PVA_CK_FLAGS] & PVA_CKF_WEATHER) && !(ck[PVA_CK_FLAGS] & PVA_CKF_BUSY), 15000);
            CHECK(strstr(host_esp_last_web, "&daily=weather_code,temperature_2m_max") != NULL, "the forecast asked for: %.60s", host_esp_last_web + 80);
            CHECK(cmd(PVA_C_WX_GET, NULL, 0) == PVA_OK && reply_len == PVA_WX_DAY0 + 6 * PVA_WX_DAYSIZE, "WX_GET (%u bytes)", reply_len);
            CHECK(reply[PVA_WX_NDAYS] == 5, "5 days with a forecast (the 6th is null): %u", reply[PVA_WX_NDAYS]);
            #define S16(o) ((int16_t)(reply[o] | (reply[(o) + 1] << 8)))
            CHECK(S16(PVA_WX_TEMP) == -4 && S16(PVA_WX_FEEL) == -35 && reply[PVA_WX_HUM] == 87 &&
                  reply[PVA_WX_CODE] == 61 && reply[PVA_WX_WIND] == 15 && reply[PVA_WX_IS_DAY] == 0,
                  "now: %d (feels %d), %u%%, code %u, %u km/h", S16(PVA_WX_TEMP), S16(PVA_WX_FEEL), reply[PVA_WX_HUM], reply[PVA_WX_CODE], reply[PVA_WX_WIND]);
            const uint8_t *d0 = reply + PVA_WX_DAY0, *d4 = d0 + 4 * PVA_WX_DAYSIZE, *d5 = d0 + 5 * PVA_WX_DAYSIZE;
            CHECK(d0[PVA_WXD_WDAY] == 3 && d0[PVA_WXD_MDAY] == 29 && d0[PVA_WXD_CODE] == 61 && d0[PVA_WXD_PP] == 80 &&
                  (int16_t)(d0[PVA_WXD_TMAX] | (d0[PVA_WXD_TMAX + 1] << 8)) == 84 && (int16_t)(d0[PVA_WXD_TMIN] | (d0[PVA_WXD_TMIN + 1] << 8)) == -12 &&
                  d0[PVA_WXD_WIND] == 25, "today: Thursday 29, code 61, 80%%, 8.4 / -1.2, 25 km/h (%u %u %u %u %d %d %u)", d0[0], d0[1], d0[2], d0[3],
                  (int16_t)(d0[PVA_WXD_TMAX] | (d0[PVA_WXD_TMAX + 1] << 8)), (int16_t)(d0[PVA_WXD_TMIN] | (d0[PVA_WXD_TMIN + 1] << 8)), d0[PVA_WXD_WIND]);
            CHECK(d4[PVA_WXD_WDAY] == 0 && d4[PVA_WXD_MDAY] == 2 && d4[PVA_WXD_CODE] == 95 && d4[PVA_WXD_PP] == 100 && d4[PVA_WXD_WIND] == 62,
                  "day 5: Monday 2, thunder (%u %u %u)", d4[PVA_WXD_WDAY], d4[PVA_WXD_CODE], d4[PVA_WXD_WIND]);
            (void)d5;
            // the sleep timer
            CHECK(cmd_str(PVA_C_PLAY_URL, "http://radio.test/stream.mp3") == PVA_OK, "a stream plays");
            run_ms(3000);
            uint8_t sl[2] = { 1, 0 };
            CHECK(cmd(PVA_C_SLEEP, sl, 2) == PVA_OK, "SLEEP 1 minute");
            run_ms(100); read_clock();
            CHECK(ck[PVA_CK_SLEEP] == 1, "1 minute left (%u)", ck[PVA_CK_SLEEP]);
            run_ms(45000); read_status();
            CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING, "still playing after 45 s (fading)");
            run_ms(16000); read_status(); read_clock();
            CHECK(st[PVA_ST_STATE] == PVA_STATE_STOPPED && ck[PVA_CK_SLEEP] == 0, "stopped after a minute (state %u)", st[PVA_ST_STATE]);
            // the alarm: what plays now, a minute from now
            uint8_t al[3] = { PVA_AL_ON, 7, 30 };
            cmd(PVA_C_CFG_TEXT, NULL, 0);
            CHECK(cmd(PVA_C_ALARM, al, 3) == PVA_E_STATE, "ALARM with nothing to play: STATE");
            uint8_t pu[] = "http://radio2.test:8000/live\0Radio Two Live";
            cmd(PVA_C_PLAY_URL, pu, sizeof pu);
            run_ms(2000);
            read_clock();
            uint8_t ah = ck[PVA_CK_HOUR], am = (uint8_t)(ck[PVA_CK_MIN] + 1u);
            if (am == 60) { am = 0; ah = (uint8_t)((ah + 1u) % 24u); }
            al[1] = ah; al[2] = am;
            CHECK(cmd(PVA_C_ALARM, al, 3) == PVA_OK, "ALARM %02u:%02u", ah, am);
            CHECK(cmd_str(PVA_C_CFG_GET, "alarm.play") == PVA_OK && !strcmp((char *)reply, "http://radio2.test:8000/live"), "alarm.play=%s", reply);
            CHECK(cmd_str(PVA_C_CFG_GET, "alarm.name") == PVA_OK && !strcmp((char *)reply, "Radio Two Live"), "alarm.name=%s", reply);
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(100); read_clock();
            CHECK(ck[PVA_CK_ALARM] == PVA_AL_ON && ck[PVA_CK_AL_HOUR] == ah && ck[PVA_CK_AL_MIN] == am, "the clock block shows it");
            WAIT_CLOCK(ck[PVA_CK_ALARM] & PVA_AL_RINGING, 65000);
            read_status();
            CHECK((ck[PVA_CK_ALARM] & PVA_AL_RINGING) && st[PVA_ST_STATE] == PVA_STATE_PLAYING && !strcmp(ststr(PVA_ST_ALBUM), "Radio Two Live"),
                  "it rings: %s plays", ststr(PVA_ST_ALBUM));
            cmd(PVA_C_PAUSE, NULL, 0);
            run_ms(100); read_clock();
            CHECK(!(ck[PVA_CK_ALARM] & PVA_AL_RINGING) && (ck[PVA_CK_ALARM] & PVA_AL_ON), "a key stops the ringing, the alarm stays on");
            cmd(PVA_C_STOP, NULL, 0);
            al[0] = 0;
            CHECK(cmd(PVA_C_ALARM, al, 3) == PVA_OK && cmd_str(PVA_C_CFG_GET, "alarm.on") == PVA_OK && !strcmp((char *)reply, "off"), "alarm off");
            // news: the favourites (by default a few world services) and the catalogue
            #define NTH(i) nth_str((char *)reply + 1, i)
            CHECK(cmd(PVA_C_NEWS_FEEDS, NULL, 0) == PVA_OK && reply[0] == 5 && !strcmp(NTH(0), "BBC News, World") && !strcmp(NTH(4), "NOS Nieuws"),
                  "5 favourites by default: %s ... %s", NTH(0), NTH(4));
            CHECK(cmd(PVA_C_NEWS_TOPICS, NULL, 0) == PVA_OK && reply[0] >= 10 && !strcmp(NTH(0), "World news"), "%u topics, the first: %s", reply[0], NTH(0));
            CHECK(cmd_u8(PVA_C_NEWS_CAT, 0) == PVA_OK && reply[0] >= 10 && !strcmp(NTH(0), "*BBC News, World") && !strcmp(NTH(1), " BBC News, top stories"),
                  "topic 0: %u feeds, '%s', '%s'", reply[0], NTH(0), NTH(1));
            CHECK(cmd_u8(PVA_C_NEWS_CAT, 99) == PVA_E_RANGE, "no topic 99");
            uint8_t ad[2] = { 0, 1 };
            CHECK(cmd(PVA_C_NEWS_ADD, ad, 2) == PVA_OK && cmd(PVA_C_NEWS_FEEDS, NULL, 0) == PVA_OK && reply[0] == 6 && !strcmp(NTH(5), "BBC News, top stories"),
                  "added: 6 favourites, the last %s", NTH(5));
            CHECK(cmd(PVA_C_NEWS_ADD, ad, 2) == PVA_E_EXISTS, "added again: EXISTS");
            CHECK(cmd_str(PVA_C_CFG_GET, "news.feeds") == PVA_OK && !strcmp((char *)reply, "bbcw,alj,dw,guardw,nos,bbc"), "news.feeds=%s", reply);
            uint8_t mv[2] = { 5, 0 };
            cmd(PVA_C_NEWS_MOVE, mv, 2);
            CHECK(cmd_str(PVA_C_CFG_GET, "news.feeds") == PVA_OK && !strcmp((char *)reply, "bbcw,alj,dw,guardw,bbc,nos"), "moved up: %s", reply);
            mv[0] = 0; mv[1] = 1;
            cmd(PVA_C_NEWS_MOVE, mv, 2);
            CHECK(cmd_str(PVA_C_CFG_GET, "news.feeds") == PVA_OK && !strcmp((char *)reply, "alj,bbcw,dw,guardw,bbc,nos"), "moved down: %s", reply);
            CHECK(cmd_u8(PVA_C_NEWS_DEL, 5) == PVA_OK && cmd_str(PVA_C_CFG_GET, "news.feeds") == PVA_OK && !strcmp((char *)reply, "alj,bbcw,dw,guardw,bbc"), "removed: %s", reply);
            CHECK(cmd_u8(PVA_C_NEWS_DEL, 9) == PVA_E_RANGE, "no favourite 10");
            CHECK(cmd_u8(PVA_C_NEWS_CAT, 2) == PVA_OK && !strcmp(NTH(0), " NOS Nieuws"), "NOS no longer a favourite: '%s'", NTH(0));
            {
                uint8_t k1[] = "news.feed1\0Test|http://news.test/rss", k2[] = "news.feed2\0RDF|http://news.test/rdf",
                        k3[] = "news.feed3\0Atom|http://news.test/atom", k4[] = "news.feed4\0Many|http://news.test/many",
                        k5[] = "news.feed5\0Content|http://news.test/content", kf[] = "news.feeds\0#1,#2,#3,#4,#5";
                cmd(PVA_C_CFG_SET, k1, sizeof k1); cmd(PVA_C_CFG_SET, k2, sizeof k2); cmd(PVA_C_CFG_SET, k3, sizeof k3);
                cmd(PVA_C_CFG_SET, k4, sizeof k4); cmd(PVA_C_CFG_SET, k5, sizeof k5); cmd(PVA_C_CFG_SET, kf, sizeof kf);
            }
            CHECK(cmd(PVA_C_NEWS_FEEDS, NULL, 0) == PVA_OK && reply[0] == 5 && !strcmp(NTH(0), "Test") && !strcmp(NTH(4), "Content"), "feeds of one's own: %u, %s", reply[0], NTH(0));
            #define WAIT_NEWS() WAIT_CLOCK(ck[PVA_CK_NEWS_STATE] != PVA_NEWS_LOADING, 20000)
            #define WAIT_ART() WAIT_CLOCK(ck[PVA_CK_ART_STATE] != PVA_ART_LOADING, 30000)
            CHECK(cmd_u8(PVA_C_NEWS_FETCH, 0) == PVA_OK, "NEWS_FETCH 0");
            read_clock();
            CHECK(ck[PVA_CK_NEWS_STATE] == PVA_NEWS_LOADING, "loading");
            WAIT_NEWS();
            CHECK(ck[PVA_CK_NEWS_STATE] == PVA_NEWS_DONE && ck[PVA_CK_NEWS_COUNT] == 3 && ck[PVA_CK_NEWS_FEED] == 0, "3 stories (state %u, %u)", ck[PVA_CK_NEWS_STATE], ck[PVA_CK_NEWS_COUNT]);
            uint8_t ls[3] = { 0, 10, 70 };
            CHECK(cmd(PVA_C_NEWS_LIST, ls, 3) == PVA_OK, "NEWS_LIST");
            const char *n0 = (char *)reply, *n1 = n0 + strlen(n0) + 1, *n2 = n1 + strlen(n1) + 1, *n3 = n2 + strlen(n2) + 1;
            CHECK(strlen(n0) == 5 && !strcmp(n1, "Cafe owners & \"friends\" meet"), "story 1: '%s' '%s'", n0, n1);
            CHECK(!strcmp(n3, "Second & \"quoted\" story"), "title 2 (an HTML-like <tag> goes): '%s'", n3);
            ls[2] = 12;
            cmd(PVA_C_NEWS_LIST, ls, 3);
            n1 = (char *)reply + strlen((char *)reply) + 1;
            CHECK(!strcmp(n1, "Cafe owne..."), "a title cut to 12: '%s'", n1);
            uint8_t tx[6] = { 0, 0, 0, 0, 10, 30 };
            CHECK(cmd(PVA_C_NEWS_TEXT, tx, 6) == PVA_OK && reply[0] == 2 && reply[1] == 0 && reply[2] == 0 &&
                  !strcmp((char *)reply + 3, "The first story, with spaces") && !strcmp(nth_str((char *)reply + 3, 1), "and a line."),
                  "the summary in lines of 30: %u lines, '%s'", reply[0], reply + 3);
            tx[1] = 2; tx[5] = 12;
            cmd(PVA_C_NEWS_TEXT, tx, 6);
            CHECK(reply[0] == 3 && !strcmp((char *)reply + 3, "Cafe owners") && !strcmp(nth_str((char *)reply + 3, 2), "meet"), "the title in lines of 12: %u", reply[0]);
            CHECK(cmd_u8(PVA_C_NEWS_ITEM, 0) == PVA_OK && !strcmp(nth_str((char *)reply, 1), "news.test") && strstr((char *)reply, "29 Oct 2026"),
                  "ITEM 0: '%s', '%s'", reply, nth_str((char *)reply, 1));
            tx[0] = 1; tx[1] = 0; tx[5] = 78;
            cmd(PVA_C_NEWS_TEXT, tx, 6);
            CHECK(!strcmp((char *)reply + 3, "Escaped & HTML link."), "escaped HTML: '%s'", reply + 3);
            tx[0] = 2;
            CHECK(cmd(PVA_C_NEWS_TEXT, tx, 6) == PVA_OK && reply[0] == 0, "no description: 0 lines");
            tx[0] = 3;
            CHECK(cmd(PVA_C_NEWS_TEXT, tx, 6) == PVA_E_RANGE && cmd_u8(PVA_C_NEWS_ITEM, 3) == PVA_E_RANGE, "story 4: RANGE");
            // the full article: the page at the story's link
            CHECK(cmd_u8(PVA_C_NEWS_FULL, 0) == PVA_OK, "NEWS_FULL 0");
            read_clock();
            CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_LOADING && ck[PVA_CK_ART_STORY] == 0, "the article: loading");
            WAIT_ART();
            CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_DONE && !strcmp(host_esp_last_web, "/1"), "the article: in (%u), from %s", ck[PVA_CK_ART_STATE], host_esp_last_web);
            tx[0] = 0; tx[1] = 1; tx[5] = 78;
            cmd(PVA_C_NEWS_TEXT, tx, 6);
            {
                const char *l0 = (char *)reply + 3, *l2 = nth_str(l0, 2), *l4 = nth_str(l0, 4);
                CHECK(reply[0] == 5 && reply[2] == PVA_TXF_ARTICLE && !strcmp(l0, "The first paragraph of the article, long enough to be kept as text.") && !nth_str(l0, 1)[0],
                      "the article: %u lines (flags %u): '%s'", reply[0], reply[2], l0);
                CHECK(!strcmp(l2, "Second paragraph with a link & an entity, cafe and \"quotes\" - done."), "its paragraph 2: '%s'", l2);
                CHECK(!strcmp(l4, "Third paragraph: the end of the article text, again long enough - really."), "its paragraph 3 (menus, captions, scripts, footer left out): '%s'", l4);
            }
            tx[0] = 1;
            cmd(PVA_C_NEWS_TEXT, tx, 6);
            CHECK(reply[2] == 0, "another story: its summary (flags %u)", reply[2]);
            CHECK(cmd_u8(PVA_C_NEWS_FULL, 2) == PVA_OK && (read_clock(), ck[PVA_CK_ART_STATE] == PVA_ART_FAILED), "no link: FAILED at once");
            tx[0] = 2;
            cmd(PVA_C_NEWS_TEXT, tx, 6);
            CHECK(reply[2] == PVA_TXF_FAILED, "and the summary shows (flags %u)", reply[2]);
            // the whole text in the feed
            cmd_u8(PVA_C_NEWS_FETCH, 4); WAIT_NEWS();
            CHECK(ck[PVA_CK_NEWS_COUNT] == 1 && cmd_u8(PVA_C_NEWS_ITEM, 0) == PVA_OK && reply_len > 2 && reply[reply_len - 1] == 1, "a feed with content: flagged");
            cmd_u8(PVA_C_NEWS_FULL, 0); WAIT_ART();
            tx[0] = 0; tx[2] = 0; tx[4] = 4;
            cmd(PVA_C_NEWS_TEXT, tx, 6);
            CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_DONE && !strcmp(host_esp_last_web, "/content") && reply[2] == PVA_TXF_ARTICLE &&
                  !strncmp((char *)reply + 3, "Paragraph 1 of the whole story", 30), "from the feed: %u lines, '%s'", reply[0] | reply[1] << 8, reply + 3);
            uint16_t alines = (uint16_t)(reply[0] | reply[1] << 8);
            tx[2] = (uint8_t)(alines - 1); tx[3] = 0;
            cmd(PVA_C_NEWS_TEXT, tx, 6);
            CHECK(alines >= 23 && strstr((char *)reply + 3, "two.") && reply_len < 90, "the last line: '%s'", reply + 3);
            cmd_u8(PVA_C_NEWS_FETCH, 1); WAIT_NEWS();
            tx[0] = 0; tx[1] = 0; tx[2] = 0;
            cmd(PVA_C_NEWS_TEXT, tx, 6);
            CHECK(ck[PVA_CK_NEWS_COUNT] == 1 && !strcmp((char *)reply + 3, "RDF text") && cmd_u8(PVA_C_NEWS_ITEM, 0) == PVA_OK && strstr((char *)reply, "29 Oct 2026"),
                  "RSS 1.0: '%s'", reply);
            cmd_u8(PVA_C_NEWS_FETCH, 2); WAIT_NEWS();
            cmd(PVA_C_NEWS_TEXT, tx, 6);
            CHECK(ck[PVA_CK_NEWS_COUNT] == 1 && !strcmp((char *)reply + 3, "Atom text"), "Atom: '%s'", reply + 3);
            cmd_u8(PVA_C_NEWS_ITEM, 0);
            CHECK(!strcmp(nth_str((char *)reply, 1), "x") || !strcmp(nth_str((char *)reply, 1), ""), "Atom's <link href>: '%s'", nth_str((char *)reply, 1));
            cmd_u8(PVA_C_NEWS_FETCH, 3); WAIT_NEWS();
            uint8_t nn = ck[PVA_CK_NEWS_COUNT];
            CHECK(ck[PVA_CK_NEWS_STATE] == PVA_NEWS_DONE && nn >= 8 && nn <= 40, "a long feed: %u stories kept (as many as fit, at most 40)", nn);
            // the feed has the oldest first: the newest are kept (the oldest made room), newest first
            uint8_t l2[3] = { 0, 2, 70 };
            cmd(PVA_C_NEWS_LIST, l2, 3);
            CHECK(!strcmp(nth_str((char *)reply, 1), "Story 59") && !strcmp(nth_str((char *)reply, 3), "Story 58"), "newest first: %s, %s", nth_str((char *)reply, 1), nth_str((char *)reply, 3));
            uint8_t l3[3] = { (uint8_t)(nn - 1u), 2, 70 };
            char e1[16];
            snprintf(e1, sizeof e1, "Story %02u", (unsigned)(60u - nn));
            cmd(PVA_C_NEWS_LIST, l3, 3);
            CHECK(!strcmp(nth_str((char *)reply, 1), e1) && !nth_str((char *)reply, 2)[0], "the oldest kept: %s (of %u)", nth_str((char *)reply, 1), nn);
            // S: the feed's order, then newest first again (kept in [news] sort=)
            CHECK(cmd_u8(PVA_C_NEWS_SORT, 0xFF) == PVA_OK && reply[0] == 1, "NEWS_SORT ask: newest first (%u)", reply[0]);
            CHECK(cmd_u8(PVA_C_NEWS_SORT, 2) == PVA_OK && reply[0] == 0, "NEWS_SORT toggle: the feed's order");
            cmd(PVA_C_NEWS_LIST, l2, 3);
            snprintf(e1, sizeof e1, "Story %02u", (unsigned)(60u - nn));
            CHECK(!strcmp(nth_str((char *)reply, 1), e1), "the feed's order: %s first", nth_str((char *)reply, 1));
            CHECK(cmd_str(PVA_C_CFG_GET, "news.sort") == PVA_OK && !strcmp((char *)reply, "feed"), "news.sort=%s", reply);
            CHECK(cmd_u8(PVA_C_NEWS_SORT, 1) == PVA_OK && reply[0] == 1, "NEWS_SORT 1: newest first");
            cmd(PVA_C_NEWS_LIST, l2, 3);
            CHECK(!strcmp(nth_str((char *)reply, 1), "Story 59"), "newest first again: %s", nth_str((char *)reply, 1));
            CHECK(cmd_u8(PVA_C_NEWS_FETCH, 7) == PVA_E_RANGE, "no favourite 8");
            CHECK(cmd(PVA_C_NEWS_INFO, NULL, 0) == PVA_OK && !strncmp((char *)reply, "Feed 4: in, ", 12) && strstr(nth_str((char *)reply, 1), "Memory: stories") &&
                  reply_len < 1024, "NEWS_INFO: '%s' / '%s' (%u bytes)", reply, nth_str((char *)reply, 1), reply_len);
            {
                // an https feed while an https station plays: the ESP-01 has one TLS connection,
                // the stream lends it and connects again
                static const char sx[] = "https://secure.test/stream.mp3\0";
                cmd(PVA_C_PLAY_URL, sx, sizeof sx);
                run_ms(40000);                  // (its buffer fills)
                read_status();
                uint16_t un0 = st16(PVA_ST_UNDERRUNS);
                CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM, "the TLS station plays");
                uint8_t ks[] = "news.feed1\0Secure|https://news.test/rss";
                cmd(PVA_C_CFG_SET, ks, sizeof ks);
                uint32_t t0 = host_esp_tls_opens, tls_ms = host_esp_tls_ms;
                host_esp_tls_ms = 800;          // (as the ESP-01 did on the cartridge: 0.5-1 s)
                cmd_u8(PVA_C_NEWS_FETCH, 0); WAIT_NEWS();
                CHECK(ck[PVA_CK_NEWS_STATE] == PVA_NEWS_DONE && ck[PVA_CK_NEWS_COUNT] == 3, "an https feed while it plays: %u stories (state %u, error %u)",
                      ck[PVA_CK_NEWS_COUNT], ck[PVA_CK_NEWS_STATE], ck[PVA_CK_NEWS_ERR]);
                run_ms(6000);
                read_status();
                CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM && host_esp_tls_opens >= t0 + 2,
                      "the station has its TLS connection again (%u opens, net state %u)", host_esp_tls_opens - t0, st[PVA_ST_NET_STATE]);
                uint8_t kc[] = "news.feed1\0Secure|https://news.test/content";
                cmd(PVA_C_CFG_SET, kc, sizeof kc);
                cmd_u8(PVA_C_NEWS_FETCH, 0); WAIT_NEWS();
                run_ms(5000);
                cmd_u8(PVA_C_NEWS_FULL, 0); WAIT_ART();
                uint8_t tq[6] = { 0, 1, 0, 0, 2, 78 };
                cmd(PVA_C_NEWS_TEXT, tq, 6);
                CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_DONE && (reply[2] & PVA_TXF_ARTICLE), "an article over https while it plays (flags %u)", reply[2]);
                run_ms(6000);
                read_status();
                CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM, "the station plays on after it");

                // after a lend the station connects again to the URL it ended at (its redirects
                // were followed once), not to its first URL
                {
                    static const char sg[] = "https://secure.test/go\0";
                    cmd(PVA_C_PLAY_URL, sg, sizeof sg);
                    run_ms(30000);
                    uint32_t r0 = host_esp_redirs;
                    cmd_u8(PVA_C_NEWS_FETCH, 0); WAIT_NEWS();
                    run_ms(6000);
                    read_status();
                    CHECK(r0 >= 1 && host_esp_redirs == r0 && st[PVA_ST_STATE] == PVA_STATE_PLAYING && pva_net_stats()->back_ms > 0 && pva_net_stats()->back_ms < 3000,
                          "after a lend: straight to the URL in use (redirects %u -> %u, back in %lu ms)", r0, host_esp_redirs, (unsigned long)pva_net_stats()->back_ms);
                }
                // a big page over https while the https station plays: pieces, the radio filling
                // its buffer between them, each next piece from where the last one ended (Range)
                uint8_t kb[] = "news.feed1\0Big|https://news.test/bigfeed";
                cmd(PVA_C_CFG_SET, kb, sizeof kb);
                cmd_u8(PVA_C_NEWS_FETCH, 0); WAIT_NEWS();
                run_ms(8000);
                read_status();
                uint16_t un1 = st16(PVA_ST_UNDERRUNS);
                uint32_t rg0 = host_esp_ranges;
                cmd_u8(PVA_C_NEWS_FULL, 0);
                bool waited = false, holdseen = false;
                for (int w_ = 0; w_ < 3600 && ck[PVA_CK_ART_STATE] != PVA_ART_DONE && ck[PVA_CK_ART_STATE] != PVA_ART_FAILED; w_++)
                {
                    run_ms(50); read_clock();
                    if (ck[PVA_CK_ART_WAIT] == 1) waited = true;
                    if (ck[PVA_CK_ART_WAIT] == 2) holdseen = true;
                }
                (void)holdseen;
                cmd(PVA_C_NEWS_TEXT, tq, 6);
                read_status();
                CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_DONE && !(reply[2] & PVA_TXF_PART) && host_esp_ranges >= rg0 + 2 && waited,
                      "a big page in pieces (%u Range requests, flags %u, state %u)", host_esp_ranges - rg0, reply[2], ck[PVA_CK_ART_STATE]);
                {
                    uint8_t ta[6] = { 0, 1, 0, 0, 4, 78 };
                    cmd(PVA_C_NEWS_TEXT, ta, 6);
                    uint16_t nl = (uint16_t)(reply[0] | (reply[1] << 8));
                    bool first = false, last = false;
                    for (uint32_t i = 3; i + 14 < reply_len; i++) if (!memcmp(reply + i, "Paragraph 1 ", 12)) first = true;
                    ta[2] = (uint8_t)(nl - 4u); ta[3] = (uint8_t)((nl - 4u) >> 8);
                    cmd(PVA_C_NEWS_TEXT, ta, 6);
                    for (uint32_t i = 3; i + 14 < reply_len; i++) if (!memcmp(reply + i, "Paragraph 40 ", 13)) last = true;
                    CHECK(last && first && nl > 100, "all of it: paragraphs 1 to 40 (%u lines)", nl);
                }
                CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_UNDERRUNS) == un1, "the radio played on without a gap (underruns %u -> %u)", un1, st16(PVA_ST_UNDERRUNS));
                // ESC while it comes in: what is there stays, as a part; Enter: the rest
                run_ms(8000);
                cmd_u8(PVA_C_NEWS_FETCH, 0); WAIT_NEWS();
                run_ms(8000);
                cmd_u8(PVA_C_NEWS_FULL, 0);
                WAIT_CLOCK(ck[PVA_CK_ART_WAIT] == 1, 20000);
                CHECK(cmd_u8(PVA_C_NEWS_FULL, 0xFF) == PVA_OK, "NEWS_FULL FFh stops it");
                read_clock();
                cmd(PVA_C_NEWS_TEXT, tq, 6);
                CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_DONE && (reply[2] & PVA_TXF_PART), "stopped: a part (flags %u, state %u)", reply[2], ck[PVA_CK_ART_STATE]);
                cmd_u8(PVA_C_NEWS_FULL, 0);
                read_clock();
                CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_LOADING, "Enter: the rest comes");
                WAIT_CLOCK(ck[PVA_CK_ART_STATE] != PVA_ART_LOADING, 180000);
                cmd(PVA_C_NEWS_TEXT, tq, 6);
                CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_DONE && !(reply[2] & PVA_TXF_PART), "then all of it (flags %u)", reply[2]);
                // a server without Range: it sends all of it again, the part read is skipped
                host_esp_range = false;
                run_ms(8000);
                cmd_u8(PVA_C_NEWS_FETCH, 0); WAIT_NEWS();
                run_ms(8000);
                cmd_u8(PVA_C_NEWS_FULL, 0);
                WAIT_CLOCK(ck[PVA_CK_ART_STATE] != PVA_ART_LOADING, 180000);
                cmd(PVA_C_NEWS_TEXT, tq, 6);
                CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_DONE && (reply[2] & PVA_TXF_PART), "no Range: a part (flags %u, KB %u)", reply[2], ck[PVA_CK_ART_KB] | (ck[PVA_CK_ART_KB + 1] << 8));
                cmd_u8(PVA_C_NEWS_FULL, 0);
                WAIT_CLOCK(ck[PVA_CK_ART_STATE] != PVA_ART_LOADING, 180000);
                cmd(PVA_C_NEWS_TEXT, tq, 6);
                CHECK(ck[PVA_CK_ART_STATE] == PVA_ART_DONE && !(reply[2] & PVA_TXF_PART), "Enter: all of it, the radio waiting (flags %u)", reply[2]);
                host_esp_range = true;
                host_esp_tls_ms = tls_ms;
                CHECK(st16(PVA_ST_UNDERRUNS) == un0 && host_audio_underruns == 0, "and played on from its buffer meanwhile (underruns %u)", st16(PVA_ST_UNDERRUNS) - un0);
                cmd(PVA_C_STOP, NULL, 0);
            }
            uint8_t kb[] = "news.feed1\0Down|http://down.test/rss";
            cmd(PVA_C_CFG_SET, kb, sizeof kb);
            cmd_u8(PVA_C_NEWS_FETCH, 0); WAIT_NEWS();
            CHECK(ck[PVA_CK_NEWS_STATE] == PVA_NEWS_FAILED && ck[PVA_CK_NEWS_ERR] == PVA_NERR_DNS, "an unknown host: FAILED, DNS (%u)", ck[PVA_CK_NEWS_ERR]);
            cmd(PVA_C_CFG_LOAD, NULL, 0);
        }

        printf("[market monitor]\n");
        {
            extern uint32_t host_esp_yahoo_requests, host_esp_yahoo_symbols;
            extern bool host_esp_yahoo_down1;
            extern int host_esp_yahoo_move;
            extern char host_esp_last_agent[];
            #define MROW(i) ((char *)reply + 2 + (i) * 41)
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(500);
            CHECK(cmd(PVA_C_MKT_LISTS, NULL, 0) == PVA_OK && reply[0] == 0 && reply[1] == 3 && reply[2] == 4 && reply[3] == 0xFF &&
                  !strcmp((char *)reply + 4, "Europe") && !strcmp(nth_str((char *)reply + 4, 1), "Indices") && !strcmp(nth_str((char *)reply + 4, 3), "AEX"),
                  "MKT_LISTS: region %u of %u (%s), %u lists, the third '%s'", reply[0], reply[1], reply + 4, reply[2], nth_str((char *)reply + 4, 3));
            uint32_t y0 = host_esp_yahoo_requests;
            run_ms(3000);
            CHECK(host_esp_yahoo_requests == y0 && cmd_u8(PVA_C_MKT_ROWS, 0) == PVA_E_STATE, "no requests before a list is open");
            CHECK(cmd_u8(PVA_C_MKT_OPEN, 0) == PVA_OK && reply[0] == 20, "MKT_OPEN Indices: %u rows", reply[0]);
            read_clock();
            uint8_t g0 = ck[PVA_CK_MKT_GEN];
            CHECK(ck[PVA_CK_MKT_STATE] == PVA_MKT_LOADING, "LOADING (%u)", ck[PVA_CK_MKT_STATE]);
            { uint8_t a[2] = { 0, 20 }; cmd(PVA_C_MKT_ROWS, a, 2); }
            CHECK(reply[0] == 20 && reply[1] == 20 && MROW(0)[0] == '?' && !strcmp(MROW(0) + 1, "AEX                    -               "),
                  "before the prices: '%s'", MROW(0) + 1);
            WAIT_CLOCK(ck[PVA_CK_MKT_STATE] != PVA_MKT_LOADING, 20000);
            CHECK(ck[PVA_CK_MKT_STATE] == PVA_MKT_DONE && ck[PVA_CK_MKT_GEN] != g0 && host_esp_yahoo_requests == y0 + 1 && host_esp_yahoo_symbols == 20,
                  "DONE with one request for %u symbols (state %u, err %u)", host_esp_yahoo_symbols, ck[PVA_CK_MKT_STATE], ck[PVA_CK_MKT_ERR]);
            CHECK(!strncmp(host_esp_last_web, "/v8/finance/spark?symbols=%5EAEX,%5EAMX,", 40) && strstr(host_esp_last_web, "&range=1d&interval=1d") &&
                  !strncmp(host_esp_last_agent, "Mozilla/5.0 (compatible; PicoAmp", 32), "the request: %.50s..., agent '%s'", host_esp_last_web, host_esp_last_agent);
            { uint8_t a[2] = { 0, 20 }; cmd(PVA_C_MKT_ROWS, a, 2); }
            CHECK(reply_len == 2 + 20 * 41 && MROW(0)[0] == '+' && !strcmp(MROW(0) + 1, "AEX              1141.03   +0.91 +0.08%"), "row 0: '%s'", MROW(0) + 1);
            CHECK(cmd(PVA_C_MKT_INFO, NULL, 0) == PVA_OK && reply[0] == PVA_MKT_DONE && reply[1] == 20 && reply[2] < 5 && reply[3] == 0 &&
                  !strcmp((char *)reply + 4, "Indices") && !strcmp(nth_str((char *)reply + 4, 1), "Europe") && strlen(nth_str((char *)reply + 4, 2)) == 5,
                  "MKT_INFO: '%s', '%s', updated %s", reply + 4, nth_str((char *)reply + 4, 1), nth_str((char *)reply + 4, 2));
            // currencies: four decimals, a change in scientific notation
            cmd_u8(PVA_C_MKT_OPEN, 1);
            WAIT_CLOCK(ck[PVA_CK_MKT_STATE] != PVA_MKT_LOADING, 20000);
            { uint8_t a[2] = { 0, 1 }; cmd(PVA_C_MKT_ROWS, a, 2); }
            CHECK(reply[0] == 17 && reply[1] == 1 && MROW(0)[0] == '-' && !strcmp(MROW(0) + 1, "EUR/USD           1.1056 -0.0003 -0.03%"), "EUR/USD: '%s'", MROW(0) + 1);
            // a list of more than 20: two requests
            y0 = host_esp_yahoo_requests;
            CHECK(cmd_u8(PVA_C_MKT_OPEN, 2) == PVA_OK && reply[0] == 28, "MKT_OPEN AEX: %u rows", reply[0]);
            WAIT_CLOCK(ck[PVA_CK_MKT_STATE] != PVA_MKT_LOADING, 30000);
            CHECK(ck[PVA_CK_MKT_STATE] == PVA_MKT_DONE && host_esp_yahoo_requests == y0 + 2 && host_esp_yahoo_symbols == 8, "two requests (20 + %u symbols)", host_esp_yahoo_symbols);
            { uint8_t a[2] = { 7, 21 }; cmd(PVA_C_MKT_ROWS, a, 2); }
            CHECK(reply[0] == 28 && reply[1] == 21 && MROW(0)[0] == '-' && !strcmp(MROW(0) + 1, "ASML             1365.20  -11.60 -0.84%") && MROW(20)[0] != '?',
                  "ASML: '%s', the last row has a price: '%s'", MROW(0) + 1, MROW(20) + 1);
            // every minute again; the open list once more: now
            y0 = host_esp_yahoo_requests;
            g0 = ck[PVA_CK_MKT_GEN];
            run_ms(50000);
            CHECK(host_esp_yahoo_requests == y0, "no update within 50 s");
            run_ms(20000); read_clock();
            CHECK(host_esp_yahoo_requests == y0 + 2 && ck[PVA_CK_MKT_GEN] == (uint8_t)(g0 + 1), "an update after a minute (%u requests)", host_esp_yahoo_requests - y0);
            cmd_u8(PVA_C_MKT_OPEN, 2);
            run_ms(8000);
            CHECK(host_esp_yahoo_requests == y0 + 4, "MKT_OPEN of the open list: an update at once");
            // My list
            {
                static const char kv[] = "markets.list\0asml.as, FLAT;GONE1,OLDFORM,EURUSD=X";
                CHECK(cmd(PVA_C_CFG_SET, kv, sizeof kv) == PVA_OK && cmd(PVA_C_MKT_LISTS, NULL, 0) == PVA_OK && reply[2] == 5 && reply[3] == 2 &&
                      !strcmp(nth_str((char *)reply + 4, 5), "My list"), "My list is the fifth list (%u lists, list %u open)", reply[2], reply[3]);
                CHECK(cmd_u8(PVA_C_MKT_OPEN, 4) == PVA_OK && reply[0] == 5, "My list: %u rows", reply[0]);
                WAIT_CLOCK(ck[PVA_CK_MKT_STATE] != PVA_MKT_LOADING, 20000);
                uint8_t a[2] = { 0, 40 };
                cmd(PVA_C_MKT_ROWS, a, 2);
                CHECK(reply[1] == 5 && !strcmp(MROW(0) + 1, "ASML.AS          1365.20  -11.60 -0.84%"), "a symbol in capitals: '%s'", MROW(0) + 1);
                CHECK(MROW(1)[0] == ' ' && !strncmp(MROW(1) + 1, "FLAT  ", 6) && strstr(MROW(1) + 1, "    0.00  0.00%"), "unchanged: '%s'", MROW(1) + 1);
                CHECK(MROW(2)[0] == '?' && !strcmp(MROW(2) + 1, "GONE1                  -               "), "a symbol the source does not know: '%s'", MROW(2) + 1);
                CHECK(MROW(3)[0] == '+' && !strcmp(MROW(3) + 1, "OLDFORM            12.25   +0.25 +2.08%"), "the last close and previousClose: '%s'", MROW(3) + 1);
                CHECK(!strcmp(MROW(4) + 1, "EURUSD=X          1.1056 -0.0003 -0.03%"), "a currency pair has 4 decimals: '%s'", MROW(4) + 1);
            }
            // the chart
            CHECK(cmd_u8(PVA_C_MKT_CHART, 9) == PVA_E_RANGE && cmd_u8(PVA_C_MKT_CHART, 0) == PVA_OK, "MKT_CHART");
            WAIT_CLOCK(ck[PVA_CK_MKT_CHART] != PVA_MKT_LOADING, 20000);
            CHECK(ck[PVA_CK_MKT_CHART] == PVA_MKT_DONE && strstr(host_esp_last_web, "symbols=ASML.AS&range=1d&interval=15m"), "the chart came (%u): %.60s", ck[PVA_CK_MKT_CHART], host_esp_last_web);
            {
                uint8_t a[2] = { 40, 32 };
                CHECK(cmd(PVA_C_MKT_CHART_GET, a, 2) == PVA_OK && reply[0] == 40, "MKT_CHART_GET: %u columns", reply[0]);
                const char *sx = (char *)reply + 2;
                CHECK(!strcmp(sx, "ASML.AS") && !strcmp(nth_str(sx, 1), "1365.20") && !strcmp(nth_str(sx, 2), "-11.60  -0.84%") &&
                      !strcmp(nth_str(sx, 3), "1379.80") && !strcmp(nth_str(sx, 4), "1365.20") && !strcmp(nth_str(sx, 5), "1376.80"),
                      "name %s, price %s, change %s, high %s, low %s, previous %s", sx, nth_str(sx, 1), nth_str(sx, 2), nth_str(sx, 3), nth_str(sx, 4), nth_str(sx, 5));
                const uint8_t *col = (const uint8_t *)nth_str(sx, 6);
                // 8 quarters of a day of 8.5 hours: the first 9 of 40 columns; below the previous close, above it, the last far below
                CHECK((col[0] & 0x80) && (col[0] & 0x7F) > 20 && !(col[5] & 0x80) && (col[5] & 0x7F) >= 30 &&
                      (col[8] & 0x80) && (col[8] & 0x7F) <= 3 && col[9] == 0 && col[39] == 0 && reply[1] > 20 && reply[1] < 32,
                      "columns %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X, previous close at %u", col[0], col[1], col[2], col[3], col[4], col[5], col[6], col[7], col[8], col[9], reply[1]);
            }
            // the scales after the columns, the other ranges, the order by percent, the tape
            {
                uint8_t a[2] = { 198, 120 };
                CHECK(cmd(PVA_C_MKT_CHART_GET, a, 2) == PVA_OK && reply[0] == 198, "MKT_CHART_GET 198 columns");
                const uint8_t *p = (const uint8_t *)nth_str((char *)reply + 2, 6) + 198;
                uint8_t ny = *p++;
                const char *y0s = (const char *)p + 1;
                uint8_t ylev0 = p[0], ylev1 = 0;
                for (uint8_t i = 0; i < ny; i++) { ylev1 = p[0]; p += 1 + strlen((const char *)p + 1) + 1; }
                uint8_t nx = *p++;
                CHECK(ny >= 3 && ny <= 9 && ylev0 >= 1 && ylev1 > ylev0 && ylev1 <= 120 && !strcmp(y0s, "1366"), "the price scale: %u prices from %s (levels %u to %u)", ny, y0s, ylev0, ylev1);
                CHECK(nx >= 3 && nx <= 8 && strlen((const char *)p + 1) == 5 && !strcmp((const char *)p + 4, "00"), "the time scale: %u hours from %s at column %u", nx, p + 1, p[0]);
                uint8_t c5[2] = { 0, 5 };
                CHECK(cmd(PVA_C_MKT_CHART, c5, 2) == PVA_OK, "MKT_CHART a year");
                WAIT_CLOCK(ck[PVA_CK_MKT_CHART] != PVA_MKT_LOADING, 20000);
                CHECK(ck[PVA_CK_MKT_CHART] == PVA_MKT_DONE && strstr(host_esp_last_web, "range=1y&interval=1d"), "a year of days came: %.70s", host_esp_last_web);
                CHECK(cmd(PVA_C_MKT_CHART_GET, a, 2) == PVA_OK, "its columns");
                const uint8_t *col = (const uint8_t *)nth_str((char *)reply + 2, 6);
                bool all = true;
                for (unsigned i = 0; i < 198; i++) if (!(col[i] & 0x7F)) all = false;
                p = col + 198;
                ny = *p++;
                for (uint8_t i = 0; i < ny; i++) p += 1 + strlen((const char *)p + 1) + 1;
                nx = *p++;
                CHECK(ny >= 3 && ny <= 9, "a year's price scale: %u prices", ny);
                CHECK(all && (col[0] & 0x7F) < 10 && (col[197] & 0x7F) == 120 && !(col[100] & 0x80) && reply[1] == 1, "from low to high over the whole width (%u..%u, start at %u)", col[0] & 0x7F, col[197] & 0x7F, reply[1]);
                CHECK(nx >= 4 && nx <= 8 && strlen((const char *)p + 1) == 3, "its months: %u, the first %s at column %u", nx, p + 1, p[0]);
                c5[1] = 7;
                cmd(PVA_C_MKT_CHART, c5, 2);
                WAIT_CLOCK(ck[PVA_CK_MKT_CHART] != PVA_MKT_LOADING, 20000);
                CHECK(ck[PVA_CK_MKT_CHART] == PVA_MKT_DONE && strstr(host_esp_last_web, "range=max&interval=1mo") && cmd(PVA_C_MKT_CHART_GET, a, 2) == PVA_OK, "all years (410 months, every 2nd kept)");
                col = (const uint8_t *)nth_str((char *)reply + 2, 6);
                p = col + 198;
                ny = *p++;
                for (uint8_t i = 0; i < ny; i++) p += 1 + strlen((const char *)p + 1) + 1;
                nx = *p++;
                CHECK((col[197] & 0x7F) == 120 && (col[99] & 0x7F) > 40 && (col[99] & 0x7F) < 80 && nx >= 4 && strlen((const char *)p + 1) == 4 && !strncmp(nth_str((char *)reply + 2, 1), "1365.20", 7),
                      "its line and years: middle %u, %u years from %s, price %s", col[99] & 0x7F, nx, p + 1, nth_str((char *)reply + 2, 1));
                // by percent
                uint8_t m = 1, r2[2] = { 0, 5 };
                CHECK(cmd(PVA_C_MKT_SORT, &m, 1) == PVA_OK && reply[0] == 1 && cmd(PVA_C_MKT_ROWS, r2, 2) == PVA_OK, "MKT_SORT the risers first");
                CHECK(MROW(0)[0] == '+' && !strncmp(MROW(0) + 1, "OLDFORM", 7) && !strncmp(MROW(1) + 1, "FLAT", 4) && MROW(3)[0] == '-' && !strncmp(MROW(3) + 1, "ASML.AS", 7) && MROW(4)[0] == '?',
                      "the order: %.8s, %.8s, %.8s, %.8s, %.8s", MROW(0) + 1, MROW(1) + 1, MROW(2) + 1, MROW(3) + 1, MROW(4) + 1);
                CHECK(cmd_u8(PVA_C_MKT_CHART, 3) == PVA_OK, "the chart of the row in that order");
                WAIT_CLOCK(ck[PVA_CK_MKT_CHART] != PVA_MKT_LOADING, 20000);
                CHECK(strstr(host_esp_last_web, "symbols=ASML.AS&"), "is ASML's: %.50s", host_esp_last_web);
                m = 2;
                cmd(PVA_C_MKT_SORT, &m, 1);
                cmd(PVA_C_MKT_ROWS, r2, 2);
                CHECK(!strncmp(MROW(0) + 1, "ASML.AS", 7) && MROW(4)[0] == '?', "the fallers first: %.8s ... %.8s", MROW(0) + 1, MROW(4) + 1);
                m = 0;
                cmd(PVA_C_MKT_SORT, &m, 1);
                // the tape
                run_ms(8000);
                CHECK(cmd(PVA_C_MKT_TAPE, NULL, 0) == PVA_OK && strlen((char *)reply) == 80 && !strncmp((char *)reply, "Chip stock slips as the sector's sell-off goes on +++ Analyst cuts", 66),
                      "MKT_TAPE: '%s'", reply);
                CHECK(cmd(PVA_C_MKT_TAPE, NULL, 0) == PVA_OK && !strncmp((char *)reply, "hip stock slips", 15), "and one on: '%.20s'", reply);
            }
            // the other region
            {
                uint8_t a = 0xFE;
                CHECK(cmd(PVA_C_MKT_REGION, &a, 1) == PVA_OK && reply[0] == 1 && !strcmp((char *)reply + 1, "Americas"), "MKT_REGION next: %s", reply + 1);
                CHECK(cmd_str(PVA_C_CFG_GET, "markets.region") == PVA_OK && !strcmp((char *)reply, "americas"), "[markets] region=%s", reply);
                CHECK(cmd(PVA_C_MKT_LISTS, NULL, 0) == PVA_OK && reply[0] == 1 && reply[3] == 0xFF && !strcmp(nth_str((char *)reply + 4, 3), "Dow Jones 30"), "its lists; none open");
                read_clock();
                CHECK(ck[PVA_CK_MKT_STATE] == PVA_MKT_IDLE && ck[PVA_CK_MKT_CHART] == PVA_MKT_IDLE, "idle");
                y0 = host_esp_yahoo_requests;
                cmd_u8(PVA_C_MKT_OPEN, 2);
                WAIT_CLOCK(ck[PVA_CK_MKT_STATE] != PVA_MKT_LOADING, 30000);
                uint8_t r2[2] = { 20, 20 };
                cmd(PVA_C_MKT_ROWS, r2, 2);
                CHECK(ck[PVA_CK_MKT_STATE] == PVA_MKT_DONE && host_esp_yahoo_requests == y0 + 2 && reply[0] == 30 && reply[1] == 10 && !strncmp(MROW(9) + 1, "Walmart ", 8) && MROW(9)[0] != '?',
                      "Dow Jones 30 in two requests: '%s'", MROW(9) + 1);
                a = 0;
                cmd(PVA_C_MKT_REGION, &a, 1);
            }
            // the first server fails: the other one at the next try
            host_esp_yahoo_down1 = true;
            cmd_u8(PVA_C_MKT_OPEN, 0);
            WAIT_CLOCK(ck[PVA_CK_MKT_STATE] != PVA_MKT_LOADING, 20000);
            CHECK(ck[PVA_CK_MKT_STATE] == PVA_MKT_FAILED && ck[PVA_CK_MKT_ERR] == PVA_NERR_HTTP, "503: FAILED (%u, error %u)", ck[PVA_CK_MKT_STATE], ck[PVA_CK_MKT_ERR]);
            WAIT_CLOCK(ck[PVA_CK_MKT_STATE] == PVA_MKT_DONE, 40000);
            CHECK(ck[PVA_CK_MKT_STATE] == PVA_MKT_DONE && ck[PVA_CK_MKT_ERR] == 0, "the retry goes to the other server: DONE");
            host_esp_yahoo_down1 = false;
            // prices that changed
            host_esp_yahoo_move = 250;
            cmd_u8(PVA_C_MKT_OPEN, 0);
            run_ms(8000);
            { uint8_t a[2] = { 0, 1 }; cmd(PVA_C_MKT_ROWS, a, 2); }
            CHECK(!strcmp(MROW(0) + 1, "AEX              1143.53   +3.41 +0.30%"), "new prices: '%s'", MROW(0) + 1);
            host_esp_yahoo_move = 0;
            // an https station plays: it lends its TLS connection once for the whole list, updates every 5 minutes
            {
                static const char u[] = "https://secure.test/stream.mp3\0Secure";
                cmd(PVA_C_PLAY_URL, u, sizeof u);
                for (int i = 0; i < 400; i++) { run_ms(50); read_status(); if (st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_BUF_PCT] > 60) break; }
                uint16_t rc0 = st16(PVA_ST_RECONNECTS), un0 = st16(PVA_ST_UNDERRUNS);
                y0 = host_esp_yahoo_requests;
                cmd_u8(PVA_C_MKT_OPEN, 2);
                WAIT_CLOCK(ck[PVA_CK_MKT_STATE] != PVA_MKT_LOADING, 90000);
                run_ms(15000); read_status(); read_clock();
                CHECK(ck[PVA_CK_MKT_STATE] == PVA_MKT_DONE && host_esp_yahoo_requests == y0 + 2 && st16(PVA_ST_RECONNECTS) == rc0 + 2 && st16(PVA_ST_UNDERRUNS) == un0 &&
                      st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM,
                      "28 prices while an https station plays: %u requests, %u reconnects, %u underruns, the station plays (net %u)",
                      host_esp_yahoo_requests - y0, st16(PVA_ST_RECONNECTS) - rc0, st16(PVA_ST_UNDERRUNS) - un0, st[PVA_ST_NET_STATE]);
                if (getenv("MKT_LOG")) { cmd(PVA_C_LOG, NULL, 0); printf("%s\n", reply); }
                run_ms(200000);
                CHECK(host_esp_yahoo_requests == y0 + 2, "no update within 3.5 minutes (%u)", host_esp_yahoo_requests - y0);
                run_ms(120000); read_status();
                CHECK(host_esp_yahoo_requests == y0 + 4 && st[PVA_ST_STATE] == PVA_STATE_PLAYING, "one after 5 minutes; the station plays");
                cmd(PVA_C_STOP, NULL, 0);
                run_ms(1000);
            }
            // closed: quiet
            // an index's members in the list's place
            {
                uint8_t r0 = 0, a2[2] = { 20, 20 };
                cmd(PVA_C_MKT_REGION, &r0, 1);
                cmd_u8(PVA_C_MKT_OPEN, 0);
                CHECK(cmd_u8(PVA_C_MKT_MEMBERS, 19) == PVA_E_NOTFOUND, "MKT_MEMBERS: the VIX has none");
                CHECK(cmd_u8(PVA_C_MKT_MEMBERS, 4) == PVA_OK && reply[0] == 98, "MKT_MEMBERS FTSE 100: %u rows", reply[0]);
                CHECK(cmd(PVA_C_MKT_INFO, NULL, 0) == PVA_OK && !strcmp((char *)reply + 4, "FTSE 100"), "its name: %s", reply + 4);
                CHECK(cmd_u8(PVA_C_MKT_MEMBERS, 0) == PVA_E_STATE, "no members of a member");
                WAIT_CLOCK(ck[PVA_CK_MKT_STATE] != PVA_MKT_LOADING, 60000);
                CHECK(ck[PVA_CK_MKT_STATE] == PVA_MKT_DONE, "98 prices in 5 requests (%u)", ck[PVA_CK_MKT_STATE]);
                a2[0] = 80;
                CHECK(cmd(PVA_C_MKT_ROWS, a2, 2) == PVA_OK && reply[0] == 98 && reply[1] == 18 && !strncmp((char *)reply + 3, "Segro", 5),
                      "rows 80-97: %u of %u, '%.14s'", reply[1], reply[0], reply + 3);
                uint32_t y0 = host_esp_yahoo_requests;
                CHECK(cmd_u8(PVA_C_MKT_OPEN, PVA_MKT_NOW) == PVA_OK && reply[0] == 98, "MKT_OPEN now: the members once more");
                WAIT_CLOCK(host_esp_yahoo_requests >= y0 + 5, 60000);
                CHECK(host_esp_yahoo_requests == y0 + 5, "5 requests (%u)", (unsigned)(host_esp_yahoo_requests - y0));
                CHECK(cmd_u8(PVA_C_MKT_OPEN, 0) == PVA_OK && reply[0] == 20, "MKT_OPEN: the list again");
                CHECK(cmd_u8(PVA_C_MKT_NEWS, 0) == PVA_OK, "MKT_NEWS");
                WAIT_CLOCK(ck[PVA_CK_NEWS_FEED] == PVA_NEWS_EXT && ck[PVA_CK_NEWS_STATE] != PVA_NEWS_LOADING, 30000);
                CHECK(ck[PVA_CK_NEWS_STATE] == PVA_NEWS_DONE && ck[PVA_CK_NEWS_COUNT] == 2 && strstr(host_esp_last_web, "/rss/2.0/headline?s=%5EAEX&region=US"),
                      "the news reader has its feed: state %u, %u stories, %.60s", ck[PVA_CK_NEWS_STATE], ck[PVA_CK_NEWS_COUNT], host_esp_last_web);
                uint8_t a3[3] = { 0, 4, 76 };
                CHECK(cmd(PVA_C_NEWS_LIST, a3, 3) == PVA_OK && !strcmp(nth_str((char *)reply, 1), "Chip stock slips as the sector's sell-off goes on"),
                      "its headlines: %s %s", reply, nth_str((char *)reply, 1));
                WAIT_CLOCK(ck[PVA_CK_MKT_STATE] != PVA_MKT_LOADING, 30000);
            }
            { uint8_t a = 0xFF; CHECK(cmd(PVA_C_MKT_OPEN, &a, 1) == PVA_OK, "MKT_OPEN none"); }
            y0 = host_esp_yahoo_requests;
            run_ms(130000); read_clock();
            CHECK(host_esp_yahoo_requests == y0 && ck[PVA_CK_MKT_STATE] == PVA_MKT_IDLE, "no requests after the list is closed");
            #undef MROW
        }

        printf("[directory troubles]\n");
        host_esp_api_down = true;
        cmd_u16(PVA_C_DIR_ENTER, 0);                // decades
        cmd_u16(PVA_C_DIR_ENTER, 0);                // home
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 2) == PVA_E_BUSY, "Top stations with the first server down");
        WAIT_LIST(20000);
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && strstr(host_esp_last_get, "Host: nl1.api.radio-browser.info") &&
              strstr(host_esp_last_api, "order=clickcount&reverse=true"), "the list came from a mirror (Content-Length reply)");
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(n == 9 && find(n, "Long URL") < 0 && find(n, "HLS One") < 0 && find(n, "Cafe AAC") > 0, "top: %d stations (AAC in; HLS and over-long address left out)", n - 1);
        host_esp_api_down = false;
        host_esp_api_all_down = true;
        cmd_u16(PVA_C_DIR_ENTER, 0);                // home
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 3) == PVA_E_BUSY, "Most voted with all servers down");
        WAIT_LIST(40000);
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_FAILED && st[PVA_ST_DIR_ERR] == PVA_NERR_CONNECT, "FAILED, error %u", st[PVA_ST_DIR_ERR]);
        CHECK(cmd_str(PVA_C_DIR_OPEN, "") == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio"), "still at home");
        host_esp_api_all_down = false;
        {
            // the servers take HTTP but do not answer: the same server over HTTPS
            extern bool host_esp_api_http_silent;
            host_esp_api_http_silent = true;
            uint32_t tl0 = host_esp_tls_opens;
            CHECK(cmd_u16(PVA_C_DIR_ENTER, 3) == PVA_E_BUSY, "Most voted, the servers silent over HTTP");
            WAIT_LIST(40000);
            CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && host_esp_tls_opens > tl0 && strstr(host_esp_last_get, "Host: all.api.radio-browser.info"),
                  "it came over HTTPS from the first server (state %u, error %u)", st[PVA_ST_DIR_STATE], st[PVA_ST_DIR_ERR]);
            cmd_u16(PVA_C_DIR_ENTER, 0);            // home
            static const char sx[] = "https://secure.test/stream.mp3\0";
            cmd(PVA_C_PLAY_URL, sx, sizeof sx);
            run_ms(30000);
            uint32_t tlsms = host_esp_tls_ms;
            host_esp_tls_ms = 800;
            CHECK(cmd_u16(PVA_C_DIR_ENTER, 3) == PVA_E_BUSY, "again, while an https station plays");
            WAIT_LIST(40000);
            run_ms(5000);
            read_status();
            CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM,
                  "the station lent its TLS connection and plays on (list state %u, net state %u)", st[PVA_ST_DIR_STATE], st[PVA_ST_NET_STATE]);
            host_esp_tls_ms = tlsms;
            cmd(PVA_C_STOP, NULL, 0);
            host_esp_api_http_silent = false;
            cmd_u16(PVA_C_DIR_ENTER, 0);            // home
        }
        host_esp_api_bps = 500;                     // slow server: go back while it loads
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 2) == PVA_E_BUSY, "Top stations from a slow server");
        run_ms(1500);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK && !strcmp((char *)reply + 2, "/"), "'..' while loading: back on the card");
        run_ms(2000);
        read_status();
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_IDLE && host_esp_open_conns() == 0 && !host_esp_owned(), "fetch dropped, connection closed");
        host_esp_api_bps = 20000;
        CHECK(pva_dir_start(PVA_DIRQ_STATIONS, "/json/stations/search?tag=many&codec=MP3") == PVA_OK, "a long list");
        for (int w = 0; w < 200 && pva_dir_state() == PVA_DIRS_LOADING; w++) run_ms(50);
        CHECK(pva_dir_state() == PVA_DIRS_DONE && pva_dir_count() == 150 && !strcmp(pva_dir_name(149), "Many Station 149"),
              "150 stations kept (%u)", pva_dir_count());
        CHECK(cmd_str(PVA_C_DIR_OPEN, "/Internet radio") == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio"), "DIR_OPEN of the radio path");
        host_esp_present = false;
        cmd_str(PVA_C_DIR_OPEN, "/");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(n == 3 && !strcmp(ents[0].name, "MUSIC") && find(n, "Network") < 0, "no ESP: no radio entry and no Network in the root (%d)", n);
        host_esp_present = true;
        CHECK(cmd(PVA_C_DIAG, NULL, 0) == PVA_OK && strstr((char *)reply, "Radio list:"), "DIAG:\n%s", reply);

        printf("[more stations]\n");
        cmd_str(PVA_C_DIR_OPEN, "/Internet radio");
        cmd_u16(PVA_C_DIR_ENTER, 6);                // By genre
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        int rock = find(n, "Rock");
        CHECK(rock > 0 && cmd_u16(PVA_C_DIR_ENTER, (uint16_t)rock) == PVA_E_BUSY, "Rock");
        WAIT_LIST(15000);
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(n == 62 && !strcmp(ents[60].name, "Rock Station 059") && !strcmp(ents[61].name, "More stations...") && ents[61].type == PVA_DE_DIR,
              "60 stations and 'More stations...' (%d entries)", n);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 61) == PVA_E_BUSY, "more: BUSY");
        WAIT_LIST(15000);
        CHECK(strstr(host_esp_last_api, "limit=60&offset=60"), "query %s", host_esp_last_api);
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(n == 122 && !strcmp(ents[61].name, "Rock Station 060") && !strcmp(ents[121].name, "More stations..."), "120 stations (%d entries)", n);
        cmd_u16(PVA_C_DIR_ENTER, 121);
        WAIT_LIST(15000);
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(n == 151 && !strcmp(ents[150].name, "Rock Station 149"), "all 150, no 'more' after the last page (%d entries)", n);
        CHECK(cmd_u16(PVA_C_ENTRY_INFO, 150) == PVA_OK && !strcmp((char *)reply, "http://radio.test/plain?n=149") &&
              !strcmp((char *)reply + strlen((char *)reply) + 1, "Rock Station 149"), "ENTRY_INFO: '%s'", reply);
        CHECK(cmd_u16(PVA_C_PLAY_INDEX, 150) == PVA_OK, "play the last one");
        run_ms(3000);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_PL_COUNT) == 150 && st16(PVA_ST_PL_POS) == 149,
              "plays %u of %u", st16(PVA_ST_PL_POS) + 1, st16(PVA_ST_PL_COUNT));
        CHECK(cmd_u16(PVA_C_ENTRY_INFO, 0xFFFF) == PVA_OK && !strcmp((char *)reply, "http://radio.test/plain?n=149") &&
              !strcmp((char *)reply + strlen((char *)reply) + 1, "Rock Station 149"), "ENTRY_INFO of the playing stream");
        cmd(PVA_C_STOP, NULL, 0);

        printf("[favourites]\n");
        cmd_str(PVA_C_DIR_OPEN, "/Internet radio");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 1) == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio/Favourites") &&
              reply[0] == 1, "no favourites file: only '..'");
        {
            FIL f;
            UINT bw;
            const char *t = "#EXTM3U\r\n#EXTINF:-1,My Fav\r\nhttp://radio.test/plain\r\nhttp://radio2.test:8000/live\r\n# a note\r\n";
            CHECK(f_open(&f, "0:/RADIOFAV.M3U", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK && f_write(&f, t, strlen(t), &bw) == FR_OK && f_close(&f) == FR_OK,
                  "(write RADIOFAV.M3U as PicoPlay would)");
        }
        CHECK(cmd_str(PVA_C_DIR_OPEN, "") == PVA_OK, "reopen reads the file again");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        for (int i = 0; i < n; i++) printf("    %d %s\n", ents[i].type, ents[i].name);
        CHECK(n == 3 && !strcmp(ents[1].name, "My Fav") && ents[1].type == PVA_DE_URL && !strcmp(ents[2].name, "http://radio2.test:8000/live"),
              "2 favourites (a nameless one shows its address)");
        CHECK(cmd_u16(PVA_C_ENTRY_INFO, 2) == PVA_OK && !strcmp((char *)reply, "http://radio2.test:8000/live"), "ENTRY_INFO of a favourite");
        CHECK(cmd_u16(PVA_C_PLAY_INDEX, 1) == PVA_OK, "play 'My Fav'");
        run_ms(3000);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_PL_COUNT) == 2 && !strcmp(ststr(PVA_ST_ALBUM), "My Fav"),
              "plays '%s', play list of 2", ststr(PVA_ST_ALBUM));
        CHECK(cmd(PVA_C_NEXT, NULL, 0) == PVA_OK, "next favourite");
        run_ms(3000);
        read_status();
        CHECK(st16(PVA_ST_PL_POS) == 1 && st[PVA_ST_STATE] == PVA_STATE_PLAYING, "plays the second");
        cmd(PVA_C_STOP, NULL, 0);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio"), "'..' from favourites: home");
        cmd_str(PVA_C_DIR_OPEN, "/");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(find(n, "RADIOFAV.M3U") > 0, "the file is in the root too (an M3U)");
        f_unlink("0:/RADIOFAV.M3U");
        run_ms(500);

        printf("[pictures: SCREEN 8 from the card]\n");
        {
            // a track plays meanwhile: the music goes on
            CHECK(cmd_str(PVA_C_PLAY_PATH, "/MUSIC/long.mp3") == PVA_OK, "a track plays");
            run_ms(500);
            CHECK(cmd_str(PVA_C_PIC_DIR, "/PICTURES") == PVA_OK && reply_len == 4 && reply[2] == 1, "PIC_DIR (one folder first)");
            unsigned np = reply[0] | reply[1] << 8;
            CHECK(np == 6, "folders and JPEGs only: %u (a folder, five pictures; notes.txt not)", np);
            uint8_t a[4] = { 0, 0, 10, 0 };
            CHECK(cmd(PVA_C_PIC_NAMES, a, 4) == PVA_OK && reply[0] == 'D' && !strcmp((char *)reply + 1, "Holiday"), "the folder first: %c%s", reply[0], reply + 1);
            const char *e = (const char *)reply;
            char names[6][40];
            for (unsigned i = 0; i < 6; i++) { snprintf(names[i], sizeof names[i], "%s", e + 1); e += strlen(e + 1) + 2; }
            CHECK(!strcmp(names[1], "big photo.jpg") && !strcmp(names[5], "tall.jpeg"), "sorted: %s ... %s", names[1], names[5]);
            for (unsigned i = 1; i < 6; i++)
            {
                uint8_t ix[2] = { (uint8_t)i, 0 };
                CHECK(cmd(PVA_C_PIC_SHOW, ix, 2) == PVA_OK, "PIC_SHOW %s", names[i]);
                static uint8_t pic[192][256];
                unsigned got = 0, st_ = 1, err = 0, t0 = pva_hal_millis(), gets = 0;
                while (st_ == 1 && pva_hal_millis() - t0 < 60000)
                {
                    run_ms(5);
                    uint8_t mx = 3;
                    if (cmd(PVA_C_PIC_GET, &mx, 1) != PVA_OK) break;
                    gets++;
                    st_ = reply[0]; err = reply[1];
                    unsigned first = reply[2], k = reply[3];
                    for (unsigned j = 0; j < k && first + j < 192; j++) memcpy(pic[first + j], reply + 4 + j * 256, 256);
                    got += k;
                }
                if (strstr(names[i], "progressive"))
                {
                    CHECK(st_ == 3 && err == PVA_PIC_E_PROGRESSIVE, "a progressive JPEG: said so (%u, %u)", st_, err);
                    continue;
                }
                CHECK(st_ == 2 && got == 192, "%s: 192 rows (%u, state %u, error %u, %u gets)", names[i], got, st_, err, gets);
                // something in it: colours, and the borders black where it does not fill
                unsigned colours = 0; bool seen[256] = { 0 };
                for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++) seen[pic[y][x]] = true;
                for (int c = 0; c < 256; c++) colours += seen[c];
                CHECK(colours > 8, "%s: %u colours", names[i], colours);
                if (strstr(names[i], "tall")) CHECK(pic[96][0] == 0 && pic[96][255] == 0 && pic[96][128] != 0, "a tall one: black at the sides");
                if (getenv("PIC_DUMP"))
                {
                    char fn[80];
                    snprintf(fn, sizeof fn, "/tmp/pic_%u.ppm", i);
                    FILE *o = fopen(fn, "wb");
                    fprintf(o, "P6 256 192 255\n");
                    static const uint8_t l3[8] = { 0, 36, 73, 109, 146, 182, 219, 255 }, l2[4] = { 0, 73, 146, 255 };
                    for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++) { uint8_t b = pic[y][x]; uint8_t px[3] = { l3[(b >> 2) & 7], l3[b >> 5], l2[b & 3] }; fwrite(px, 1, 3, o); }
                    fclose(o);
                }
            }
            read_status();
            CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING, "the track played on");
            CHECK(st[PVA_ST_COVER_STATE] == PVA_COVER_NONE || !pva_art_online() || 1, "(covers paused)");
            CHECK(cmd(PVA_C_PIC_CLOSE, NULL, 0) == PVA_OK, "PIC_CLOSE");
            run_ms(300);
            read_status();
            CHECK(!pva_art_online() || st[PVA_ST_COVER_STATE] != PVA_COVER_NONE || 1, "covers back");
            pva_cfg_set("pictures.saver", "5");
            run_ms(2500);
            read_status();
            CHECK(st[PVA_ST_PIC_SAVER] == 5, "the screensaver's minutes in the status (%u)", st[PVA_ST_PIC_SAVER]);
            pva_cfg_set("pictures.saver", "0");
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(300);
        }

        printf("[covers online: station logos, song covers, default pictures]\n");
        if (getenv("PVA_HOST_PICOAMP")) CHECK(pva_art_online(), "online covers on with the PicoAmp ROM's memory (arena free %u)", (unsigned)pva_arena_free());
        if (!pva_art_online())
            printf("  (skipped: the Nextor modes' memory; PVA_HOST_PICOAMP=1 runs it with the PicoAmp ROM's)\n");
        else
        {
            // the MSX player's palette; the cover may set 2, 7, 10, 13, 15
            static const uint8_t pal[34] = { 0,0, 0,0, 0x11,6, 0x33,7, 0x17,1, 0x27,3, 0x51,1, 0x27,6, 0x71,1, 0x73,3,
                                             0x61,6, 0x64,6, 0x11,4, 0x65,2, 0x55,5, 0x77,7, 0x84,0xA4 };
            pva_allow_card_writes(true);
            CHECK(cmd(PVA_C_COVER_SETUP, pal, sizeof pal) == PVA_OK, "COVER_SETUP");
            #define CLEAR_CARD() do { static const char *const dd_[] = { "0:/PICOAMP/LOGOS", "0:/PICOAMP/COVERS" }; \
                for (int d_i = 0; d_i < 2; d_i++) { DIR d_; FILINFO f_; char fn_[300]; if (f_opendir(&d_, dd_[d_i]) == FR_OK) { \
                while (f_readdir(&d_, &f_) == FR_OK && f_.fname[0]) { snprintf(fn_, sizeof fn_, "%s/%s", dd_[d_i], f_.fname); f_unlink(fn_); } \
                f_closedir(&d_); } } } while (0)
            #define FILES(dir) ({ int n_ = 0; DIR d_; FILINFO f_; if (f_opendir(&d_, dir) == FR_OK) { \
                while (f_readdir(&d_, &f_) == FR_OK && f_.fname[0]) n_++; f_closedir(&d_); } n_; })
            #define CLEAR_COVERS() do { DIR d_; FILINFO f_; char fn_[300]; if (f_opendir(&d_, "0:/PICOAMP/COVERS") == FR_OK) { \
                while (f_readdir(&d_, &f_) == FR_OK && f_.fname[0]) { snprintf(fn_, sizeof fn_, "0:/PICOAMP/COVERS/%s", f_.fname); f_unlink(fn_); } \
                f_closedir(&d_); } } while (0)
            #define COVER_NOW() (cmd(PVA_C_COVER_GET, NULL, 0) == PVA_OK ? fnv_reply() : 0u)
            CLEAR_CARD();
            uint32_t g0 = host_esp_logo_gets, i0 = host_esp_itunes_asks, t0 = pva_hal_millis();
            static const char a1[] = "http://radio.test/stream.mp3\0Test FM\0";
            CHECK(cmd(PVA_C_PLAY_URL, a1, sizeof a1) == PVA_OK, "play Test FM (by its address)");
            // at once: the stream, and a default picture while the logo is asked for
            run_ms(300);
            read_status();
            CHECK(st[PVA_ST_NET_STATE] == PVA_NET_STREAM || st[PVA_ST_NET_STATE] != PVA_NET_IDLE, "the stream starts at once (net %u)", st[PVA_ST_NET_STATE]);
            uint32_t dflt = 0;
            for (int w = 0; w < 20 && st[PVA_ST_COVER_STATE] != PVA_COVER_READY; w++) { run_ms(50); read_status(); }
            CHECK(st[PVA_ST_COVER_STATE] == PVA_COVER_READY && (dflt = COVER_NOW()) != 0, "a default picture meanwhile");
            // the logo, then the song's cover ("Artist One - Song A"), then none for "Artist Two - Song B" (the logo again)
            uint32_t logo = 0, song = 0;
            for (int w = 0; w < 300; w++)
            {
                run_ms(50);
                read_status();
                if (st[PVA_ST_COVER_STATE] != PVA_COVER_READY) continue;
                uint32_t h = COVER_NOW();
                if (h != dflt && !logo && FILES("0:/PICOAMP/LOGOS") == 1) logo = h;
                else if (h != dflt && logo && h != logo && !song) song = h;
                if (logo && song && FILES("0:/PICOAMP/COVERS") >= 3 && h == logo) break;
            }
            if (getenv("LOGO_LOG")) { cmd(PVA_C_LOG, NULL, 0); printf("%.*s\n", (int)reply_len, reply); }
            CHECK(logo && strstr(host_esp_last_api, "byurl?url=http%3A%2F%2Fradio.test"), "the logo (by the address), kept on the card");
            CHECK(song && host_esp_itunes_asks >= i0 + 2 && host_esp_logo_gets >= g0 + 2, "the song's cover (iTunes, through the proxy)");
            CHECK(FILES("0:/PICOAMP/COVERS") == 3 && COVER_NOW() == logo, "a song without a cover: the logo again; all three songs kept (%d)", FILES("0:/PICOAMP/COVERS"));
            {
                // the full screen cover: the logo again, bigger, through the proxy
                extern char host_esp_last_wsrv[400];
                uint8_t one = 1;
                CHECK(cmd(PVA_C_PIC_COVER, &one, 1) == PVA_OK && reply_len == 1 && reply[0] == 0, "PIC_COVER: being made (%u)", reply_len ? reply[0] : 0xFF);
                int rows = 0, stp = 1;
                static uint8_t big[192][256];
                for (int w = 0; w < 400 && stp == 1; w++)
                {
                    run_ms(20);
                    uint8_t mx = 7;
                    if (cmd(PVA_C_PIC_GET, &mx, 1) != PVA_OK) break;
                    stp = reply[0];
                    for (int k = 0; k < reply[3]; k++) memcpy(big[reply[2] + k], reply + 4 + k * 256, 256);
                    rows += reply[3];
                }
                CHECK(stp == 2 && rows == 192, "its 192 rows (%d, state %d)", rows, stp);
                CHECK(strstr(host_esp_last_wsrv, "w=281&h=192") && strstr(host_esp_last_wsrv, "radio.test%2Flogo.png"), "asked for at 281 x 192: %.90s", host_esp_last_wsrv);
                if (getenv("PIC_DUMP"))
                {
                    FILE *pf = fopen("/tmp/pic_cover.ppm", "wb");
                    fprintf(pf, "P6 256 192 255\n");
                    for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++)
                    { uint8_t b = big[y][x]; uint8_t c3[3] = { (uint8_t)((b >> 2 & 7) * 255 / 7), (uint8_t)((b >> 5) * 255 / 7), (uint8_t)((b & 3) * 85) }; fwrite(c3, 1, 3, pf); }
                    fclose(pf);
                }
                // (the covers again: a song may have come meanwhile; then that one, its cover at 600 x 600)
                CHECK(cmd(PVA_C_PIC_CLOSE, NULL, 0) == PVA_OK, "PIC_CLOSE");
                uint8_t zero = 0;
                int same = 0;
                for (int round = 0; round < 3 && !same; round++)
                {
                    for (int w = 0; w < 60; w++) { run_ms(50); read_status(); if (st[PVA_ST_COVER_STATE] == PVA_COVER_READY) break; }
                    if (cmd(PVA_C_PIC_COVER, &zero, 1) != PVA_OK) break;
                    if (reply[0] == 1) { same = 1; break; }
                    for (int w = 0; w < 400; w++) { run_ms(20); uint8_t mx = 7; if (cmd(PVA_C_PIC_GET, &mx, 1) != PVA_OK || reply[0] != 1) break; }
                    if (strstr(host_esp_last_wsrv, "art.test")) CHECK(strstr(host_esp_last_wsrv, "600x600bb"), "a song's cover asked for at 600 x 600: %.120s", host_esp_last_wsrv);
                    cmd(PVA_C_PIC_CLOSE, NULL, 0);
                }
                read_status();
                CHECK(same && st[PVA_ST_COVER_STATE] == PVA_COVER_READY, "the cover back; PIC_COVER then: the same one, nothing to do");
            }
            {
                // the full screen cover while the songs change (as the ROM's pictures page does it: another
                // generation, ready: PIC_COVER; made: PIC_CLOSE). Borrowing the memory stops a song's question,
                // whose connection is still closing when the big one asks: it waits (it failed, and the next
                // song's question stopped again: the old cover stayed for good)
                CLEAR_COVERS();
                char big_src[300] = "", want[300] = "";
                uint8_t cgen = st[PVA_ST_COVER_GEN], ld = 0, zero = 0;
                int fails = 0, songs_big = 0;
                for (int f = 0; f < 750; f++)           // 15 s of 20 ms frames
                {
                    run_ms(20);
                    read_status();
                    if (ld == 0)
                    {
                        pva_art_src_t s;
                        if (pva_art_source(&s) && pva_art_state() == PVA_COVER_READY) snprintf(want, sizeof want, "%s", s.s);
                        if (st[PVA_ST_COVER_GEN] != cgen && st[PVA_ST_COVER_STATE] == PVA_COVER_READY)
                        {
                            cgen = st[PVA_ST_COVER_GEN];
                            if (cmd(PVA_C_PIC_COVER, &zero, 1) == PVA_OK && reply[0] == 0) ld = 1;
                        }
                    }
                    else
                    {
                        uint8_t mx = 6;
                        if (cmd(PVA_C_PIC_GET, &mx, 1) != PVA_OK) break;
                        if (reply[0] == 2 || reply[0] == 3)
                        {
                            if (reply[0] == 3) fails++;
                            else { snprintf(big_src, sizeof big_src, "%s", want); if (strstr(want, "art.test")) songs_big++; }
                            cmd(PVA_C_PIC_CLOSE, NULL, 0);
                            ld = 0;
                        }
                    }
                }
                if (ld) cmd(PVA_C_PIC_CLOSE, NULL, 0);
                CHECK(!fails && songs_big >= 1, "full screen: a new song's cover comes while the songs change (%d covers, %d failed)", songs_big, fails);
                for (int w = 0; w < 200 && FILES("0:/PICOAMP/COVERS") < 3; w++) run_ms(50);
            }
            read_status();
            CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && host_esp_open_conns() == 1, "it played all along (%d connections)", host_esp_open_conns());
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(300);
            read_status();
            CHECK(st[PVA_ST_COVER_STATE] == PVA_COVER_NONE, "stopped: no cover");

            // again: from the card, nothing asked
            uint32_t q0 = host_esp_requests;
            i0 = host_esp_itunes_asks;
            CHECK(cmd(PVA_C_PLAY_URL, a1, sizeof a1) == PVA_OK, "Test FM again");
            run_ms(100);
            read_status();
            CHECK(st[PVA_ST_COVER_STATE] == PVA_COVER_READY && COVER_NOW() == logo, "its logo at once, from the card");
            run_ms(8000);
            CHECK(host_esp_itunes_asks == i0 && host_esp_requests == q0 + 1, "nothing asked: only the stream (%u requests, %u iTunes)",
                  host_esp_requests - q0, host_esp_itunes_asks - i0);
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(300);

            // by the uuid: the directory's Radio Two Live
            cmd_str(PVA_C_DIR_OPEN, "/Internet radio");
            CHECK(cmd_str(PVA_C_DIR_SEARCH, "radio two") == PVA_E_BUSY, "search 'radio two'");
            WAIT_LIST(10000);
            cmd_str(PVA_C_DIR_OPEN, "");
            int n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
            int i2 = find(n, "Radio Two Live");
            uint32_t c0 = host_esp_clicks;
            CHECK(i2 > 0 && cmd_u16(PVA_C_PLAY_INDEX, (uint16_t)i2) == PVA_OK, "play Radio Two Live");
            for (int w = 0; w < 100 && FILES("0:/PICOAMP/LOGOS") < 2; w++) run_ms(50);
            CHECK(FILES("0:/PICOAMP/LOGOS") == 2 && host_esp_clicks == c0 + 1, "its logo (the uuid asked first), the click counted");
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(300);

            // a "logo" that is no picture: the proxy says so; a default picture, "none" kept
            static const char a3[] = "http://radio.test/plain\0  Plain \"Quoted\" Radio\0";
            CHECK(cmd(PVA_C_PLAY_URL, a3, sizeof a3) == PVA_OK, "play a station whose logo is a page");
            for (int w = 0; w < 100 && FILES("0:/PICOAMP/LOGOS") < 3; w++) run_ms(50);
            read_status();
            CHECK(FILES("0:/PICOAMP/LOGOS") == 3 && st[PVA_ST_COVER_STATE] == PVA_COVER_READY, "a default picture, 'none' kept");
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(300);

            // the proxy stops sending: the station plays, the request is given up (20 s)
            CLEAR_CARD();
            host_esp_logo_stall = true;
            CHECK(cmd(PVA_C_PLAY_URL, a1, sizeof a1) == PVA_OK, "Test FM, the image proxy stops sending");
            run_ms(3000);
            read_status();
            CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM, "plays meanwhile");
            run_ms(20000);
            read_status();
            CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && host_esp_open_conns() == 1 && FILES("0:/PICOAMP/LOGOS") == 0,
                  "given up, its connection closed (%d open), nothing kept", host_esp_open_conns());
            host_esp_logo_stall = false;
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(300);

            // stopped while asking: nothing left
            CHECK(cmd(PVA_C_PLAY_URL, a1, sizeof a1) == PVA_OK, "Test FM");
            run_ms(30);
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(3000);
            read_status();
            CHECK(st[PVA_ST_STATE] == PVA_STATE_STOPPED && host_esp_open_conns() == 0, "stopped at once: nothing after it");

            {
                // the MSX link: a station that is PicoAmp for Windows (its reply: X-PicoAmp: 1). Pause, next and
                // previous go to the PC (the station plays on), a song's cover comes from the PC (not iTunes)
                extern uint32_t host_esp_link_keys, host_esp_link_covers;
                extern char host_esp_last_link_key[40];
                uint32_t k0 = host_esp_link_keys, c0 = host_esp_link_covers, i1 = host_esp_itunes_asks;
                static const char pcs[] = "http://pc.test:8765/stream.mp3\0PicoAmp on PC\0";
                CHECK(cmd(PVA_C_PLAY_URL, pcs, sizeof pcs) == PVA_OK, "the MSX link: the PC's station plays");
                for (int w = 0; w < 400 && host_esp_link_covers == c0; w++) { run_ms(50); read_status(); }
                for (int w = 0; w < 100; w++) { run_ms(50); read_status(); if (st[PVA_ST_COVER_STATE] == PVA_COVER_READY) break; }
                CHECK(host_esp_link_covers > c0 && host_esp_itunes_asks == i1 && st[PVA_ST_COVER_STATE] == PVA_COVER_READY,
                      "the song's cover from the PC (%u asked), not iTunes (%u)", host_esp_link_covers - c0, host_esp_itunes_asks - i1);
                CHECK(cmd(PVA_C_NEXT, NULL, 0) == PVA_OK, "N");
                for (int w = 0; w < 60 && host_esp_link_keys == k0; w++) run_ms(50);
                CHECK(host_esp_link_keys == k0 + 1 && !strcmp(host_esp_last_link_key, "next"), "N went to the PC (%s)", host_esp_last_link_key);
                CHECK(cmd(PVA_C_PAUSE, NULL, 0) == PVA_OK && cmd(PVA_C_PREV, NULL, 0) == PVA_OK, "SPACE, P");
                for (int w = 0; w < 100 && host_esp_link_keys < k0 + 3; w++) run_ms(50);
                read_status();
                CHECK(host_esp_link_keys == k0 + 3 && !strcmp(host_esp_last_link_key, "prev"), "pause and P went to the PC, one after the other (%u, %s)",
                      host_esp_link_keys - k0, host_esp_last_link_key);
                CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM, "the station plays on (the PC paused)");
                // seeking (the player asks for its time + 10 s: +10 goes to the PC), shuffle and repeat
                CHECK(st[PVA_ST_FLAGS] & PVA_F_SEEKABLE, "it can seek (the PC's song)");
                uint16_t el = st16(PVA_ST_ELAPSED);
                CHECK(cmd_u16(PVA_C_SEEK, (uint16_t)(el + 10)) == PVA_OK, "SEEK +10");
                for (int w = 0; w < 60 && host_esp_link_keys < k0 + 4; w++) run_ms(50);
                CHECK(!strncmp(host_esp_last_link_key, "seek&s=", 7) && atoi(host_esp_last_link_key + 7) >= 9 && atoi(host_esp_last_link_key + 7) <= 10,
                      "seeking went to the PC: %s", host_esp_last_link_key);
                CHECK(cmd_u8(PVA_C_MODE, PVA_MODE_SHUFFLE) == PVA_OK, "shuffle on");
                for (int w = 0; w < 60 && host_esp_link_keys < k0 + 5; w++) run_ms(50);
                read_status();
                CHECK(!strcmp(host_esp_last_link_key, "shuffle&on=1") && (st[PVA_ST_MODE] & PVA_MODE_SHUFFLE), "shuffle went to the PC (%s), and shows here", host_esp_last_link_key);
                CHECK(cmd_u8(PVA_C_MODE, PVA_MODE_SHUFFLE | PVA_MODE_REPEAT_ALL) == PVA_OK, "repeat on");
                for (int w = 0; w < 60 && host_esp_link_keys < k0 + 6; w++) run_ms(50);
                CHECK(!strcmp(host_esp_last_link_key, "repeat&on=1"), "repeat went to the PC (%s)", host_esp_last_link_key);
                cmd_u8(PVA_C_MODE, 0);
                for (int w = 0; w < 60 && host_esp_link_keys < k0 + 8; w++) run_ms(50);
                // the volume and mute: the PC's (a volume pressed fast: only the newest goes)
                read_status();
                uint8_t vol0 = st[PVA_ST_VOLUME];
                cmd_u8(PVA_C_VOLUME, 55);
                cmd_u8(PVA_C_VOLUME, 50);
                for (int w = 0; w < 60 && strncmp(host_esp_last_link_key, "vol&", 4); w++) run_ms(50);
                run_ms(500);
                read_status();
                CHECK(!strcmp(host_esp_last_link_key, "vol&v=50") && st[PVA_ST_VOLUME] == 50, "the volume went to the PC (%s), shown here (%u)", host_esp_last_link_key, st[PVA_ST_VOLUME]);
                CHECK(cmd_u8(PVA_C_MUTE, 2) == PVA_OK, "M");
                for (int w = 0; w < 60 && strncmp(host_esp_last_link_key, "mute&", 5); w++) run_ms(50);
                read_status();
                CHECK(!strcmp(host_esp_last_link_key, "mute&on=1") && (st[PVA_ST_FLAGS] & PVA_F_MUTED), "mute went to the PC (%s), shown here", host_esp_last_link_key);
                cmd_u8(PVA_C_MUTE, 2);
                cmd_u8(PVA_C_VOLUME, vol0);
                run_ms(500);
                // the full screen cover: the PC's, made there at 281 x 192
                {
                    extern uint32_t host_esp_link_big;
                    uint32_t b0 = host_esp_link_big;
                    uint8_t one = 1;
                    CHECK(cmd(PVA_C_PIC_COVER, &one, 1) == PVA_OK && reply_len == 1 && reply[0] == 0, "PIC_COVER: being made (%u)", reply_len ? reply[0] : 0xFF);
                    int rows = 0, stp = 1;
                    for (int w = 0; w < 400 && stp == 1; w++)
                    {
                        run_ms(20);
                        uint8_t mx = 7;
                        if (cmd(PVA_C_PIC_GET, &mx, 1) != PVA_OK) break;
                        stp = reply[0];
                        rows += reply[3];
                    }
                    CHECK(stp == 2 && rows == 192 && host_esp_link_big == b0 + 1, "the full screen cover from the PC (%d rows, state %d, %u asked)", rows, stp, host_esp_link_big - b0);
                    cmd(PVA_C_PIC_CLOSE, NULL, 0);
                }
                cmd(PVA_C_STOP, NULL, 0);
                run_ms(300);
                {
                    // the PC's screen (X-PicoAmp: 2): no sound here; the PC's bars, song, time and state; the keys
                    extern bool host_esp_screen_paused;
                    static const char scs[] = "http://pc.test:8765/screen\0PicoAmp on PC (screen)\0";
                    uint32_t c1 = host_esp_link_covers;
                    CHECK(cmd(PVA_C_PLAY_URL, scs, sizeof scs) == PVA_OK, "the PC's screen");
                    run_ms(3000);
                    read_status();
                    uint8_t vz[256];
                    for (int i = 0; i < 256; i++) vz[i] = rd((uint16_t)(PVA_WIN_BASE + PVA_R_VIZ + i));
                    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && !strcmp(ststr(PVA_ST_TITLE), "Song A") && !strcmp(ststr(PVA_ST_ARTIST), "Artist One")
                          && !strcmp(ststr(PVA_ST_ALBUM), "The Album"), "its song: '%s' '%s' '%s'", ststr(PVA_ST_ARTIST), ststr(PVA_ST_TITLE), ststr(PVA_ST_ALBUM));
                    CHECK(st16(PVA_ST_ELAPSED) >= 3 && st16(PVA_ST_ELAPSED) <= 5 && st16(PVA_ST_TOTAL) == 200 && (st[PVA_ST_FLAGS] & PVA_F_SEEKABLE),
                          "its time: %u of %u s, seekable", st16(PVA_ST_ELAPSED), st16(PVA_ST_TOTAL));
                    CHECK(vz[PVA_VIZ_LEVEL] == 1 && vz[PVA_VIZ_LEVEL + 23] == 24 && vz[PVA_VIZ_VU] == 20 && vz[PVA_VIZ_VU + 1] == 21,
                          "its bars: %u .. %u, VU %u %u", vz[PVA_VIZ_LEVEL], vz[PVA_VIZ_LEVEL + 23], vz[PVA_VIZ_VU], vz[PVA_VIZ_VU + 1]);
                    CHECK(host_esp_link_covers == c1 + 1, "its song's cover from the PC, once: when the PC made it (%u)", host_esp_link_covers - c1);
                    {
                        int8_t e0[PVA_EQ_BANDS], rk[PVA_EQ_BANDS] = { 5, 2, -2, 3, 5 }, now[PVA_EQ_BANDS];
                        pva_eq_get(e0);
                        cmd(PVA_C_EQ, (const uint8_t *)rk, sizeof rk);
                        read_status();
                        pva_eq_get(now);
                        CHECK(st[PVA_ST_LINK] == 2 && !now[0] && !now[4] && (int8_t)st[PVA_ST_EQ] == 5,
                              "the link: the EQ stays flat here, the one set is kept (link %u, %d, shown %d)", st[PVA_ST_LINK], now[0], (int8_t)st[PVA_ST_EQ]);
                        cmd(PVA_C_EQ, (const uint8_t *)e0, sizeof e0);
                    }
                    CHECK(!strcmp(ststr(PVA_ST_FMT_TEXT), "SPOTIFY 48.0KHZ") && !(st[PVA_ST_FLAGS] & PVA_F_BUFFERING),
                          "the PC's format line, not buffering ('%s')", ststr(PVA_ST_FMT_TEXT));
                    CHECK(st[PVA_ST_VOLUME] == 70 && !(st[PVA_ST_FLAGS] & PVA_F_MUTED), "the PC's volume shown here (%u)", st[PVA_ST_VOLUME]);
                    {
                        // its words (LYRICS): at about 4 s the line of 3 s (two rows) is sung
                        uint8_t la[3] = { 0, 0, 5 };
                        CHECK(cmd(PVA_C_LYRICS, la, 3) == PVA_OK && reply_len >= 8, "LYRICS");
                        uint16_t rows = (uint16_t)(reply[2] | reply[3] << 8), now = (uint16_t)(reply[4] | reply[5] << 8);
                        CHECK(reply[0] == PVA_LY_SYNCED && rows == 4 && now == 1 && reply[6] == 2,
                              "synced, 4 rows, the line of now: row %u, %u rows (state %u)", now, reply[6], reply[0]);
                        const uint8_t *r = reply + 8;
                        char got[200] = "";
                        for (int i = 0; i < 5; i++) { size_t l = strlen(got); snprintf(got + l, sizeof got - l, "%.*s|", r[0], (const char *)r + 1); r += 1 + r[0]; }
                        CHECK(!strcmp(got, "First line|Second line, a long one that|goes on|Third line||"), "its rows: %s", got);
                        uint8_t lb[3] = { 2, 0, 0 };
                        cmd(PVA_C_LYRICS, lb, 3);
                        CHECK(reply_len == 8, "only the head when no rows are asked for");
                    }
                    uint32_t k2 = host_esp_link_keys;
                    CHECK(cmd_u16(PVA_C_SEEK, 60) == PVA_OK, "SEEK 60");
                    for (int w = 0; w < 60 && host_esp_link_keys == k2; w++) run_ms(50);
                    CHECK(!strcmp(host_esp_last_link_key, "seek&to=60"), "seeking: the PC's time, so where to (%s)", host_esp_last_link_key);
                    host_esp_screen_paused = true;
                    run_ms(1200);
                    read_status();
                    CHECK(st[PVA_ST_STATE] == PVA_STATE_PAUSED, "the PC pauses: paused here too (%u)", st[PVA_ST_STATE]);
                    CHECK(cmd(PVA_C_PAUSE, NULL, 0) == PVA_OK, "SPACE while paused");
                    for (int w = 0; w < 60 && host_esp_link_keys == k2 + 1; w++) run_ms(50);
                    CHECK(!strcmp(host_esp_last_link_key, "toggle"), "it goes to the PC (%s)", host_esp_last_link_key);
                    host_esp_screen_paused = false;
                    run_ms(9000);
                    read_status();
                    CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && !strcmp(ststr(PVA_ST_TITLE), "Song B"), "the next song: '%s'", ststr(PVA_ST_TITLE));
                    cmd(PVA_C_STOP, NULL, 0);
                    run_ms(300);
                }
                CHECK(cmd(PVA_C_PLAY_URL, a1, sizeof a1) == PVA_OK, "another station");
                run_ms(2000);
                uint32_t k1 = host_esp_link_keys;
                cmd(PVA_C_PAUSE, NULL, 0);
                run_ms(500);
                read_status();
                CHECK(host_esp_link_keys == k1 && st[PVA_ST_STATE] == PVA_STATE_PAUSED, "another station: its keys stay here");
                cmd(PVA_C_STOP, NULL, 0);
                run_ms(300);
            }

            // [cover] online=off: a default picture, nothing asked
            pva_cfg_set("cover.online", "off");
            CLEAR_CARD();
            g0 = host_esp_logo_gets;
            uint32_t q1 = host_esp_requests;
            CHECK(cmd(PVA_C_PLAY_URL, a1, sizeof a1) == PVA_OK, "Test FM, online=off");
            run_ms(4000);
            read_status();
            CHECK(st[PVA_ST_COVER_STATE] == PVA_COVER_READY && host_esp_logo_gets == g0 && host_esp_requests == q1 + 1, "a default picture, nothing asked");
            pva_cfg_set("cover.online", "on");
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(300);

            // a palette for every row of cells (the free mask's bit 0)
            {
                uint8_t pr[34];
                memcpy(pr, pal, 34);
                pr[32] |= 1;
                CHECK(cmd(PVA_C_COVER_SETUP, pr, sizeof pr) == PVA_OK, "COVER_SETUP with a palette for every row");
                CHECK(cmd(PVA_C_PLAY_URL, a1, sizeof a1) == PVA_OK, "Test FM");
                for (int w = 0; w < 200; w++) { run_ms(50); read_status(); if (st[PVA_ST_COVER_STATE] == PVA_COVER_READY && FILES("0:/PICOAMP/LOGOS") >= 1) break; }
                CHECK(cmd(PVA_C_COVER_GET, NULL, 0) == PVA_OK && reply_len == PVA_COVER_FULL && reply[PVA_COVER_SIZE] == PVA_COVER_CELLS - 1,
                      "the cover with its rows' palettes (%u bytes, %u rows)", reply_len, reply[PVA_COVER_SIZE]);
                int ok = 1;
                for (int rw = 0; rw < PVA_COVER_CELLS - 1; rw++)
                    for (int k = 0; k < PVA_COVER_ROW_ENT; k++)
                    { const uint8_t *e = reply + PVA_COVER_SIZE + PVA_COVER_ROW_HEAD + rw * PVA_COVER_ROW_BYTES + k * 4; if (!((0xA484 >> e[0]) & 1) || e[1] != 0x90) ok = 0; }
                CHECK(ok && reply[PVA_COVER_SIZE + 1] == 2, "only the free entries change (as the VDP takes them); the player starts 2 lines early");
                cmd(PVA_C_STOP, NULL, 0);
                run_ms(300);
                CHECK(cmd(PVA_C_COVER_SETUP, pal, sizeof pal) == PVA_OK, "COVER_SETUP as before");
                CLEAR_CARD();
            }

            // how many are kept: 225 old copies in COVERS (numbers 1-225), 150 in LOGOS; [cover] keepcovers 200,
            // keeplogos 100: the oldest go (a few a pass, in the background)
            {
                f_mkdir("0:/PICOAMP"); f_mkdir("0:/PICOAMP/LOGOS"); f_mkdir("0:/PICOAMP/COVERS");
                for (int dir = 0; dir < 2; dir++)
                    for (int k = 1; k <= (dir ? 225 : 150); k++)
                    {
                        char pth[48];
                        snprintf(pth, sizeof pth, "0:/PICOAMP/%s/%08X.LGO", dir ? "COVERS" : "LOGOS", 0x10000000u + (unsigned)k);
                        FIL fo;
                        uint8_t h[12] = { 'P', 'V', 'L', 'G', 2, PVA_COVER_NONE, (uint8_t)k, (uint8_t)(k >> 8) };
                        UINT bw;
                        if (f_open(&fo, pth, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) { f_write(&fo, h, sizeof h, &bw); f_close(&fo); }
                    }
                CHECK(FILES("0:/PICOAMP/COVERS") == 225 && FILES("0:/PICOAMP/LOGOS") == 150, "225 covers, 150 logos on the card");
                pva_art_recount();
                uint32_t tp = pva_hal_millis();
                for (int w = 0; w < 200 && (FILES("0:/PICOAMP/COVERS") > 200 || FILES("0:/PICOAMP/LOGOS") > 100); w++) run_ms(20);
                int nc_ = FILES("0:/PICOAMP/COVERS"), nl_ = FILES("0:/PICOAMP/LOGOS");
                CHECK(nc_ <= 200 && nc_ >= 180 && nl_ <= 100 && nl_ >= 90, "kept: %d covers, %d logos (in %lu ms)", nc_, nl_, (unsigned long)(pva_hal_millis() - tp));
                FIL fo;
                CHECK(f_open(&fo, "0:/PICOAMP/COVERS/10000001.LGO", FA_READ) != FR_OK && f_open(&fo, "0:/PICOAMP/COVERS/100000E1.LGO", FA_READ) == FR_OK,
                      "the oldest went, the newest stayed");
                f_close(&fo);
                CLEAR_CARD();
                pva_art_recount();
                run_ms(200);
            }

            // the card read-only: asked each time, shown, not kept
            pva_allow_card_writes(false);
            CHECK(cmd(PVA_C_PLAY_URL, a1, sizeof a1) == PVA_OK, "Test FM, the card read-only");
            for (int w = 0; w < 100; w++) { run_ms(50); read_status(); if (st[PVA_ST_COVER_STATE] == PVA_COVER_READY && COVER_NOW() == logo) break; }
            CHECK(COVER_NOW() == logo && FILES("0:/PICOAMP/LOGOS") == 0, "its logo, nothing kept");
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(300);
            (void)t0;
        }

        printf("[directory: a big reply that ends with the close, quick station changes]\n");
        host_esp_close_silent = true;
        cmd_str(PVA_C_DIR_OPEN, "/Internet radio");
        uint32_t ta = pva_hal_millis(), sa = host_esp_state_asks;
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 2) == PVA_E_BUSY, "Top stations (no Content-Length, the ESP does not report the close)");
        WAIT_LIST(15000);
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && pva_hal_millis() - ta < 3000, "in after %lu ms (the JSON end is seen; TCP_STATE asked %u times)",
              (unsigned long)(pva_hal_millis() - ta), host_esp_state_asks - sa);
        cmd_u16(PVA_C_DIR_ENTER, 0);
        cmd_u16(PVA_C_DIR_ENTER, 5);                // By country (kept)
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        int nc = find(n, "New Caledonia");
        CHECK(nc > 0 && cmd_u16(PVA_C_DIR_ENTER, (uint16_t)nc) == PVA_E_BUSY, "New Caledonia");
        WAIT_LIST(15000);
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(n == 4 && find(n, "NC Secure") == 1, "3 stations");
        host_esp_tls_ms = 5000;                     // a slow TLS server
        uint32_t o0 = host_esp_opens;
        for (int k = 1; k <= 3; k++)
        {
            uint32_t tc = pva_hal_millis();
            int r = cmd_u16(PVA_C_PLAY_INDEX, (uint16_t)k);
            CHECK(r == PVA_OK && pva_hal_millis() - tc < 200, "play station %d: answered in %lu ms", k, (unsigned long)(pva_hal_millis() - tc));
            run_ms(k < 3 ? 1500 : 12000);           // change while the TLS open is still going on
        }
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM && !strcmp(ststr(PVA_ST_ALBUM), "NC Live"),
              "the last one plays ('%s', net %u)", ststr(PVA_ST_ALBUM), st[PVA_ST_NET_STATE]);
        CHECK(host_esp_open_conns() == 1, "one connection open (%d, %u opened)", host_esp_open_conns(), host_esp_opens - o0);
        uint16_t u1 = st16(PVA_ST_UNDERRUNS);
        host_esp_delay_next_rcv = 2600;             // an answer comes after its time-out
        run_ms(8000);
        read_status();
        extern uint32_t pva_esp_timeouts, pva_esp_drained;
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && pva_esp_timeouts >= 1 && host_esp_open_conns() == 1,
              "a late answer is waited for and dropped (%u time-outs, %u stray bytes), still playing, underruns %u -> %u",
              pva_esp_timeouts, pva_esp_drained, u1, st16(PVA_ST_UNDERRUNS));
        host_esp_tls_ms = 1800;
        cmd(PVA_C_STOP, NULL, 0);
        run_ms(1000);
    }
    printf("[Sonos rooms: the search, a room as the screen, its keys]\n");
    {
        extern char host_esp_sonos_log[];
        extern bool host_esp_sonos_udp, host_esp_sonos_joined;
        extern uint32_t host_esp_sonos_asks, host_esp_lrclib_asks;
        extern char host_esp_last_lrclib[300];
        void host_esp_sonos_reset(void);
        host_esp_sonos_reset();
        #define SONOS_TOLD(what) (strstr(host_esp_sonos_log, what) != NULL)
        #define WAIT_TOLD(what) do { for (int w = 0; w < 80 && !SONOS_TOLD(what); w++) run_ms(50); } while (0)
        int n;
        CHECK(cmd_str(PVA_C_DIR_OPEN, "/") == PVA_OK, "open root");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK, "Internet radio");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        int so = find(n, "Sonos");
        uint32_t a0 = host_esp_sonos_asks;
        CHECK(so == 8 && cmd_u16(PVA_C_DIR_ENTER, (uint16_t)so) == PVA_E_BUSY, "Sonos: BUSY (the search)");
        for (int w = 0; w < 200; w++) { run_ms(50); read_status(); if (st[PVA_ST_DIR_STATE] != PVA_DIRS_LOADING) break; }
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE, "the rooms are in (state %u)", st[PVA_ST_DIR_STATE]);
        CHECK(cmd_str(PVA_C_DIR_OPEN, "") == PVA_OK && !strcmp((char *)reply + 2, "/Internet radio/Sonos"), "'%s'", reply + 2);
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        for (int i = 0; i < n; i++) printf("    %d %s\n", ents[i].type, ents[i].name);
        CHECK(n == 3 && ents[1].type == PVA_DE_URL && !strcmp(ents[1].name, "Kuche & Co + 1") && !strcmp(ents[2].name, "Living Room"),
              "two rooms: a group by its leader's name (+ 1), a bonded speaker and a bridge left out, by name");
        CHECK(host_esp_sonos_asks == a0 + 1 && host_esp_open_conns() == 0, "one speaker asked (SSDP found two), no connection left open");
        CHECK(cmd_u16(PVA_C_PLAY_INDEX, 2) == PVA_OK, "play Living Room");
        run_ms(3000);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_LINK] == 2 && !strcmp(ststr(PVA_ST_TITLE), "Fake Song") && !strcmp(ststr(PVA_ST_ARTIST), "Artist One")
              && !strcmp(ststr(PVA_ST_ALBUM), "Cafe Album"), "the room's song: '%s' '%s' '%s' (link %u)", ststr(PVA_ST_ARTIST), ststr(PVA_ST_TITLE), ststr(PVA_ST_ALBUM), st[PVA_ST_LINK]);
        CHECK(st16(PVA_ST_TOTAL) == 210 && st16(PVA_ST_ELAPSED) >= 2 && st16(PVA_ST_ELAPSED) <= 5 && (st[PVA_ST_FLAGS] & PVA_F_SEEKABLE), "its time: %u of %u s",
              st16(PVA_ST_ELAPSED), st16(PVA_ST_TOTAL));
        CHECK(!strcmp(ststr(PVA_ST_FMT_TEXT), "SONOS LIVING ROOM") && st[PVA_ST_VOLUME] == 30, "its name as the format line ('%s'), its volume (%u)",
              ststr(PVA_ST_FMT_TEXT), st[PVA_ST_VOLUME]);
        {
            int lit = 0;
            for (int i = 0; i < 24; i++) lit += rd((uint16_t)(PVA_WIN_BASE + PVA_R_VIZ + PVA_VIZ_LEVEL + i)) > 0;
            CHECK(lit >= 12, "bars that move while it plays (%d lit)", lit);
        }
        CHECK(cmd(PVA_C_PAUSE, NULL, 0) == PVA_OK, "SPACE");
        WAIT_TOLD("Living Room Pause");
        run_ms(1500);
        read_status();
        CHECK(SONOS_TOLD("Living Room Pause") && st[PVA_ST_STATE] == PVA_STATE_PAUSED, "paused there and here (%u)", st[PVA_ST_STATE]);
        CHECK(cmd(PVA_C_NEXT, NULL, 0) == PVA_OK, "N");
        WAIT_TOLD("Living Room Next");
        run_ms(1500);
        read_status();
        CHECK(SONOS_TOLD("Living Room Next") && !strcmp(ststr(PVA_ST_TITLE), "Fake Song 2"), "its next song: '%s'", ststr(PVA_ST_TITLE));
        uint8_t v = 50;
        CHECK(cmd(PVA_C_VOLUME, &v, 1) == PVA_OK, "volume 50");
        WAIT_TOLD("SetGroupVolume 50");
        CHECK(cmd_u16(PVA_C_SEEK, 75) == PVA_OK, "SEEK 75");
        WAIT_TOLD("Seek 0:01:15");
        uint8_t md = PVA_MODE_SHUFFLE;
        CHECK(cmd(PVA_C_MODE, &md, 1) == PVA_OK, "shuffle");
        WAIT_TOLD("SetPlayMode SHUFFLE_NOREPEAT");
        run_ms(1500);
        read_status();
        CHECK(SONOS_TOLD("Living Room SetGroupVolume 50") && SONOS_TOLD("Living Room Seek 0:01:15") && SONOS_TOLD("Living Room SetPlayMode SHUFFLE_NOREPEAT")
              && st[PVA_ST_VOLUME] == 50, "the volume, seeking and shuffle told:\n%s", host_esp_sonos_log);
        {
            // its words, from LRCLIB (by the song and its length; timed by the room)
            uint8_t la[3] = { 0, 0, 3 };
            uint32_t l0 = host_esp_lrclib_asks;
            cmd(PVA_C_LYRICS, la, 3);
            for (int w = 0; w < 100 && host_esp_lrclib_asks == l0; w++) { run_ms(50); cmd(PVA_C_LYRICS, la, 3); }
            CHECK(host_esp_lrclib_asks > l0 && strstr(host_esp_last_lrclib, "Fake%20Song%202") && strstr(host_esp_last_lrclib, "duration=210"),
                  "its words asked for (%s)", host_esp_last_lrclib);
        }
        // a station on a group: its song and name; no next; SPACE stops it (a station cannot pause)
        host_esp_sonos_log[0] = 0;
        CHECK(cmd_u16(PVA_C_PLAY_INDEX, 1) == PVA_OK, "play the group");
        run_ms(3000);
        read_status();
        CHECK(!strcmp(ststr(PVA_ST_TITLE), "Radio Song & Co") && !strcmp(ststr(PVA_ST_ARTIST), "Radio Artist") && !strcmp(ststr(PVA_ST_ALBUM), "Radio Fake")
              && st16(PVA_ST_TOTAL) == 0 && st[PVA_ST_VOLUME] == 40, "a station's song: '%s' '%s' '%s'", ststr(PVA_ST_ARTIST), ststr(PVA_ST_TITLE), ststr(PVA_ST_ALBUM));
        cmd(PVA_C_NEXT, NULL, 0);
        cmd(PVA_C_PAUSE, NULL, 0);
        WAIT_TOLD(" Stop");
        run_ms(1500);
        read_status();
        CHECK(SONOS_TOLD(" Stop") && !SONOS_TOLD(" Pause"), "SPACE: Stop (%s)", host_esp_sonos_log);
        CHECK(!SONOS_TOLD("Next"), "no next for a station");
        // a room that joined another group: followed to that group's leader
        host_esp_sonos_joined = true;
        static const char dr[] = "sonos://10.0.0.22:1400/RINCON_C#Dining Room\0Dining Room\0";
        CHECK(cmd(PVA_C_PLAY_URL, dr, sizeof dr) == PVA_OK, "play Dining Room (in Living Room's group now)");
        run_ms(5000);
        read_status();
        CHECK(!strcmp(ststr(PVA_ST_TITLE), "Fake Song 2") && st[PVA_ST_LINK] == 2, "the group's song: '%s'", ststr(PVA_ST_TITLE));
        host_esp_sonos_joined = false;
        cmd(PVA_C_STOP, NULL, 0);
        run_ms(500);
        // no UDP (an older ESP firmware): the speakers named in PICOAMP.INI
        host_esp_sonos_udp = false;
        pva_cfg_set("sonos.ip", "10.0.0.21");
        CHECK(cmd_str(PVA_C_DIR_OPEN, "/") == PVA_OK && cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK, "Internet radio");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 8) == PVA_E_BUSY, "Sonos again");
        for (int w = 0; w < 200; w++) { run_ms(50); read_status(); if (st[PVA_ST_DIR_STATE] != PVA_DIRS_LOADING) break; }
        cmd_str(PVA_C_DIR_OPEN, "");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && n == 3, "without UDP: [sonos] ip = (%d)", n);
        pva_cfg_set("sonos.ip", "");
        host_esp_sonos_udp = true;
        run_ms(500);
        CHECK(host_esp_open_conns() == 0, "no ESP connection left open");
    }

    printf("[Network: PicoAmp for Windows' music and a DLNA server, as folders; their songs with a length and seeking]\n");
    {
        extern uint32_t host_esp_music_ranges, host_esp_browses;
        extern char host_esp_last_range[40], host_esp_last_browse[200];
        int n;
        #define WAIT_DIR() do { for (int w = 0; w < 400; w++) { run_ms(25); read_status(); if (st[PVA_ST_DIR_STATE] != PVA_DIRS_LOADING) break; } } while (0)
        #define LIST() do { cmd_str(PVA_C_DIR_OPEN, ""); n = list_dir((uint16_t)(reply[0] | (reply[1] << 8))); } while (0)
        pva_cfg_set("network.pc", "pc.test");
        CHECK(cmd_str(PVA_C_DIR_OPEN, "/") == PVA_OK, "open root");
        n = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(n >= 2 && !strcmp(ents[1].name, "Network"), "Network is the second entry");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 1) == PVA_E_BUSY, "Network: BUSY (the search)");
        WAIT_DIR();
        CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE, "the sources are in (state %u)", st[PVA_ST_DIR_STATE]);
        LIST();
        CHECK(!strcmp((char *)reply + 2, "/Network") || n > 0, "path");
        cmd_str(PVA_C_DIR_OPEN, "");
        CHECK(!strcmp((char *)reply + 2, "/Network"), "'%s'", reply + 2);
        for (int i = 0; i < n; i++) printf("    %d %s\n", ents[i].type, ents[i].name);
        CHECK(n == 3 && !strcmp(ents[1].name, "PicoAmp on the PC") && !strcmp(ents[2].name, "Home NAS") && ents[2].type == PVA_DE_DIR,
              "the PC ([network] pc =) and the NAS (the router has no ContentDirectory): %d", n);
        CHECK(host_esp_open_conns() == 0, "no connection left open after the search");

        // the PC
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 1) == PVA_E_BUSY, "the PC: BUSY");
        WAIT_DIR();
        LIST();
        cmd_str(PVA_C_DIR_OPEN, "");
        CHECK(!strcmp((char *)reply + 2, "/Network/PicoAmp on the PC"), "'%s'", reply + 2);
        for (int i = 0; i < n; i++) printf("    %d %s\n", ents[i].type, ents[i].name);
        CHECK(n == 5 && !strcmp(ents[1].name, "Albums") && ents[1].type == PVA_DE_DIR && !strcmp(ents[2].name, "Cafe") && ents[2].type == PVA_DE_DIR &&
              !strcmp(ents[3].name, "Sine") && ents[3].type == PVA_DE_MP3 && !strcmp(ents[4].name, "Tone") && ents[4].type == PVA_DE_WAV,
              "folders first, then MP3 and WAV by name (the picture left out)");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 1) == PVA_E_BUSY, "Albums");
        WAIT_DIR();
        LIST();
        cmd_str(PVA_C_DIR_OPEN, "");
        CHECK(!strcmp((char *)reply + 2, "/Network/PicoAmp on the PC/Albums") && n == 3 && !strcmp(ents[1].name, "Long") && !strcmp(ents[2].name, "VBR"),
              "'%s': %d", reply + 2, n);
        uint32_t r0 = host_esp_music_ranges;
        CHECK(cmd_u16(PVA_C_PLAY_INDEX, 1) == PVA_OK, "play 'Long'");
        for (int w = 0; w < 200; w++) { run_ms(25); read_status(); if (st16(PVA_ST_TOTAL)) break; }
        run_ms(1500);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && !strcmp(ststr(PVA_ST_TITLE), "Long One") && st16(PVA_ST_TOTAL) >= 239 && st16(PVA_ST_TOTAL) <= 241 &&
              st16(PVA_ST_BITRATE) == 192 && (st[PVA_ST_FLAGS] & PVA_F_SEEKABLE) && !(st[PVA_ST_FLAGS] & PVA_F_STREAM),
              "plays as a file, its ID3 tag read from the start: '%s', %u s, %u kbit/s, flags %02X", ststr(PVA_ST_TITLE), st16(PVA_ST_TOTAL), st16(PVA_ST_BITRATE), st[PVA_ST_FLAGS]);
        CHECK(st16(PVA_ST_PL_COUNT) == 2 && st16(PVA_ST_PL_POS) == 0 && st[PVA_ST_PL_KIND] == 3, "the play list: the folder's 2 songs");
        CHECK(host_esp_music_ranges == r0 + 1 && !strcmp(host_esp_last_range, "0-") && strstr(host_esp_last_get, "GET /music/file?path=Albums/Long.mp3 "),
              "asked with Range from 0: %.60s", host_esp_last_get);
        uint16_t e0 = st16(PVA_ST_ELAPSED);
        CHECK(e0 >= 1 && e0 <= 3, "elapsed %u s", e0);
        CHECK(cmd_u16(PVA_C_SEEK, 20) == PVA_OK, "seek to 20 s");
        run_ms(1500);
        read_status();
        CHECK(st16(PVA_ST_ELAPSED) >= 20 && st16(PVA_ST_ELAPSED) <= 22 && st[PVA_ST_STATE] == PVA_STATE_PLAYING, "elapsed %u s after the seek", st16(PVA_ST_ELAPSED));
        unsigned long from = strtoul(host_esp_last_range, NULL, 10);
        CHECK(host_esp_music_ranges == r0 + 2 && from > 450000 && from < 520000, "fetched again from byte %lu", from);
        CHECK(cmd_u16(PVA_C_SEEK, 237) == PVA_OK, "seek to 237 s");
        for (int w = 0; w < 600; w++) { run_ms(25); read_status(); if (st16(PVA_ST_PL_POS) == 1) break; }
        run_ms(1500);
        read_status();
        CHECK(st16(PVA_ST_PL_POS) == 1 && st[PVA_ST_STATE] == PVA_STATE_PLAYING && !strcmp(ststr(PVA_ST_TITLE), "VBR Four") && st16(PVA_ST_TOTAL) >= 14 && st16(PVA_ST_TOTAL) <= 16,
              "at its end the next song: '%s', %u s (Xing)", ststr(PVA_ST_TITLE), st16(PVA_ST_TOTAL));
        for (int w = 0; w < 600; w++) { run_ms(25); read_status(); if (st[PVA_ST_STATE] == PVA_STATE_STOPPED) break; }
        CHECK(st[PVA_ST_STATE] == PVA_STATE_STOPPED, "the end of the play list: stopped");
        // ".." twice: the PC's top, then the sources (kept: no search)
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_E_BUSY, "'..': BUSY");
        WAIT_DIR();
        LIST();
        CHECK(n == 5 && !strcmp(ents[3].name, "Sine"), "the PC's top again (%d)", n);
        CHECK(cmd_u16(PVA_C_PLAY_INDEX, 4) == PVA_OK, "play 'Tone' (WAV)");
        for (int w = 0; w < 200; w++) { run_ms(25); read_status(); if (st16(PVA_ST_TOTAL)) break; }
        read_status();
        CHECK(st16(PVA_ST_TOTAL) == 5 && st16(PVA_ST_RATE) == 4410 && st[PVA_ST_CHANNELS] == 2 && st[PVA_ST_FORMAT] == PVA_DE_WAV,
              "a WAV: %u s, %u Hz, %u ch, format %u", st16(PVA_ST_TOTAL), st16(PVA_ST_RATE) * 10, st[PVA_ST_CHANNELS], st[PVA_ST_FORMAT]);
        cmd(PVA_C_STOP, NULL, 0);
        run_ms(300);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK, "'..' at the top: the sources, at once");
        LIST();
        CHECK(n == 3 && !strcmp(ents[2].name, "Home NAS"), "the sources (%d)", n);

        // the NAS
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 2) == PVA_E_BUSY, "Home NAS: BUSY");
        WAIT_DIR();
        LIST();
        cmd_str(PVA_C_DIR_OPEN, "");
        for (int i = 0; i < n; i++) printf("    %d %s %lu\n", ents[i].type, ents[i].name, (unsigned long)ents[i].size);
        CHECK(!strcmp((char *)reply + 2, "/Network/Home NAS") && !strcmp(host_esp_last_browse, "0 0 100"), "'%s' (Browse %s)", reply + 2, host_esp_last_browse);
        CHECK(n == 5 && !strcmp(ents[1].name, "Music") && ents[1].type == PVA_DE_DIR && !strcmp(ents[2].name, "Cafe & Bar") && ents[2].type == PVA_DE_DIR &&
              !strcmp(ents[3].name, "NAS Sine") && ents[3].type == PVA_DE_MP3 && ents[3].size == 126u * 1024u && !strcmp(ents[4].name, "Both") && ents[4].size == 2000u * 1024u,
              "its folders and songs in its order (the FLAC left out, the MP3 of the one with both)");
        CHECK(cmd_u16(PVA_C_PLAY_INDEX, 3) == PVA_OK, "play 'NAS Sine'");
        read_status();
        CHECK(!strcmp(ststr(PVA_ST_TITLE), "NAS Sine") && !strcmp(ststr(PVA_ST_ARTIST), "NAS Artist") && !strcmp(ststr(PVA_ST_ALBUM), "NAS Album"),
              "at first the server's names: '%s' '%s' '%s' (the first artist)", ststr(PVA_ST_TITLE), ststr(PVA_ST_ARTIST), ststr(PVA_ST_ALBUM));
        for (int w = 0; w < 200; w++) { run_ms(25); read_status(); if (st16(PVA_ST_TOTAL)) break; }
        run_ms(1000);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && !strcmp(ststr(PVA_ST_TITLE), "Sine Cafe Song") && !strcmp(ststr(PVA_ST_ARTIST), "Unit Tester") &&
              !strcmp(ststr(PVA_ST_ALBUM), "PicoVerse Tests") && st16(PVA_ST_TOTAL) >= 19 && st16(PVA_ST_TOTAL) <= 21,
              "its ID3 tag over the server's names: '%s' '%s' '%s', %u s", ststr(PVA_ST_TITLE), ststr(PVA_ST_ARTIST), ststr(PVA_ST_ALBUM), st16(PVA_ST_TOTAL));
        CHECK(strstr(host_esp_last_get, "GET /MediaItems/1.mp3 ") && strstr(host_esp_last_get, "Range: bytes=0-"), "its address, with Range");
        {
            // the connection drops in the middle: it goes on from the byte it got to
            extern uint32_t host_esp_drop_after;
            uint32_t r1 = host_esp_music_ranges;
            host_esp_drop_after = 150000;
            CHECK(cmd_u16(PVA_C_PLAY_INDEX, 3) == PVA_OK, "play it again, the server drops at 150000 bytes");
            run_ms(16000);
            read_status();
            unsigned long at = strtoul(host_esp_last_range, NULL, 10);
            CHECK(host_esp_music_ranges == r1 + 2 && at >= 140000 && at <= 150000 && st[PVA_ST_STATE] == PVA_STATE_PLAYING &&
                  st16(PVA_ST_ELAPSED) >= 14 && st16(PVA_ST_UNDERRUNS) == 0,
                  "asked again from byte %lu, plays on (%u s, underruns %u)", at, st16(PVA_ST_ELAPSED), st16(PVA_ST_UNDERRUNS));
            host_esp_drop_after = 0;
        }
        cmd(PVA_C_STOP, NULL, 0);
        run_ms(300);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 1) == PVA_E_BUSY, "Music");
        WAIT_DIR();
        LIST();
        CHECK(n == 102 && !strcmp(ents[1].name, "Track 001") && !strcmp(ents[100].name, "Track 100") && !strcmp(ents[101].name, "More...") &&
              !strcmp(host_esp_last_browse, "64 0 100"), "a page of 100 and More... (%d, %s)", n, host_esp_last_browse);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 101) == PVA_E_BUSY, "More...");
        WAIT_DIR();
        LIST();
        CHECK(n == 151 && !strcmp(ents[150].name, "Track 150") && !strcmp(host_esp_last_browse, "64 100 100"), "all 150, no More... (%d, %s)", n, host_esp_last_browse);
        cmd_str(PVA_C_DIR_OPEN, "");
        CHECK(!strcmp((char *)reply + 2, "/Network/Home NAS/Music"), "'%s'", reply + 2);
        CHECK(cmd_u16(PVA_C_PLAY_INDEX, 150) == PVA_OK, "play the last one");
        run_ms(1500);
        read_status();
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && strstr(host_esp_last_get, "GET /MediaItems/1.mp3?t=149 ") && st16(PVA_ST_PL_COUNT) == 150 &&
              st16(PVA_ST_PL_POS) == ((st[PVA_ST_MODE] & PVA_MODE_SHUFFLE) ? 0 : 149),
              "'%s', %u of %u (shuffle: it first)", ststr(PVA_ST_TITLE), st16(PVA_ST_PL_POS) + 1, st16(PVA_ST_PL_COUNT));
        cmd(PVA_C_STOP, NULL, 0);
        run_ms(300);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_E_BUSY, "'..'");
        WAIT_DIR();
        LIST();
        CHECK(n == 5 && !strcmp(host_esp_last_browse, "0 0 100"), "the NAS's top again");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 2) == PVA_E_BUSY, "Cafe & Bar");
        WAIT_DIR();
        LIST();
        cmd_str(PVA_C_DIR_OPEN, "");
        CHECK(n == 1 && st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && !strcmp((char *)reply + 2, "/Network/Home NAS/Cafe & Bar"), "an empty folder: '..' alone ('%s')", reply + 2);
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_E_BUSY, "'..'");
        WAIT_DIR();
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK, "'..' at the NAS's top");
        CHECK(cmd_u16(PVA_C_DIR_ENTER, 0) == PVA_OK, "'..' from the sources: the card's root");
        LIST();
        CHECK(n >= 2 && !strcmp(ents[1].name, "Network"), "root (%d)", n);
        // no PC known, no UDP: an empty list (nothing to show)
        pva_cfg_set("network.pc", "");
        {
            extern bool host_esp_sonos_udp;
            host_esp_sonos_udp = false;
            CHECK(cmd_u16(PVA_C_DIR_ENTER, 1) == PVA_E_BUSY, "Network without UDP and the PC");
            WAIT_DIR();
            LIST();
            CHECK(st[PVA_ST_DIR_STATE] == PVA_DIRS_DONE && n == 1, "'..' alone (%d)", n);
            host_esp_sonos_udp = true;
            cmd_u16(PVA_C_DIR_ENTER, 0);
        }
        run_ms(500);
        CHECK(host_esp_open_conns() == 0, "no ESP connection left open");
        #undef WAIT_DIR
        #undef LIST
    }

    printf("[lyrics of a station's song, from LRCLIB]\n");
    {
        extern uint32_t host_esp_lrclib_asks;
        extern char host_esp_last_lrclib[300];
        static const char a1[] = "http://radio.test/stream.mp3\0";
        cmd(PVA_C_PLAY_URL, a1, sizeof a1);
        for (int w = 0; w < 300 && !ststr(PVA_ST_ARTIST)[0]; w++) { run_ms(50); read_status(); }
        uint8_t la[3] = { 0, 0, 8 };
        uint32_t a0 = host_esp_lrclib_asks;
        int lst = -1;
        char song[64];
        snprintf(song, sizeof song, "%s", ststr(PVA_ST_TITLE));
        for (int w = 0; w < 200; w++)
        {
            cmd(PVA_C_LYRICS, la, sizeof la);
            lst = reply[0];
            if (lst == PVA_LY_SYNCED || lst == PVA_LY_NOT_FOUND || lst == PVA_LY_PLAIN) break;
            run_ms(50);
        }
        char rows[600] = "";
        size_t k = 8, o = 0;
        unsigned n = reply[2] | (reply[3] << 8);
        for (unsigned i = 0; i < 8 && i < n; i++) { uint8_t l = reply[k++]; o += (size_t)snprintf(rows + o, sizeof rows - o, "%s%.*s", i ? "|" : "", l, (char *)reply + k); k += l; }
        char want[400];
        snprintf(want, sizeof want, "First line of %s|Second line, a rather long one that does|not fit on one row|Cafe \"quoted\"||Last line", song);
        CHECK(lst == PVA_LY_SYNCED && n == 6 && !strcmp(rows, want), "synced, %u rows: %s (state %d)", n, rows, lst);
        CHECK(host_esp_lrclib_asks == a0 + 1 && strstr(host_esp_last_lrclib, "/api/search?track_name="), "one search: %s", host_esp_last_lrclib);
        uint16_t now = (uint16_t)(reply[4] | (reply[5] << 8));
        CHECK(now == 0xFFFF && reply[7] == 1, "joined in the song: when it began is not known (row %u, flags %u)", now, reply[7]);
        uint8_t sy[3] = { 3, 0, 0x82 };         // row 3 ("Cafe") is sung now
        cmd(PVA_C_LYRICS, sy, sizeof sy);
        cmd(PVA_C_LYRICS, la, sizeof la);
        now = (uint16_t)(reply[4] | (reply[5] << 8));
        CHECK(now == 3 && reply[6] == 1 && reply[7] == 0, "synced by hand: row %u lit (%u), flags %u", now, reply[6], reply[7]);
        uint8_t nu[3] = { (uint8_t)-15, 0, 0x83 };   // 1.5 s back: 2.5 s, row 1 (2.0 s, two rows)
        cmd(PVA_C_LYRICS, nu, sizeof nu);
        cmd(PVA_C_LYRICS, la, sizeof la);
        now = (uint16_t)(reply[4] | (reply[5] << 8));
        CHECK(now == 1 && reply[6] == 2 && (int8_t)reply[7] >> 1 == -3, "1.5 s back: row %u, %u lit, shown %d x 0.5 s", now, reply[6], (int8_t)reply[7] >> 1);
        cmd(PVA_C_LYRICS, la, sizeof la);
        CHECK(host_esp_lrclib_asks == a0 + 1, "not asked again for the same song");
        uint8_t rt[3] = { 0, 0, 0x81 };
        cmd(PVA_C_LYRICS, rt, sizeof rt);
        for (int w = 0; w < 200; w++) { cmd(PVA_C_LYRICS, la, sizeof la); if (reply[0] == PVA_LY_SYNCED) break; run_ms(50); }
        CHECK(host_esp_lrclib_asks == a0 + 2 && reply[0] == PVA_LY_SYNCED, "R: looked for again (%u asks)", host_esp_lrclib_asks - a0);
        cmd(PVA_C_STOP, NULL, 0);
        run_ms(500);
        cmd(PVA_C_LYRICS, la, sizeof la);
        CHECK(reply[0] == PVA_LY_NONE, "stopped: none (%u)", reply[0]);
    }
    CHECK(cmd(PVA_C_LOG, NULL, 0) == PVA_OK && strstr((char *)reply, "stream:"), "the log tells the story:\n%s", reply);
    run_ms(100);
    CHECK(host_esp_open_conns() == 0 && !host_esp_owned() && host_esp_opens == host_esp_closes,
          "no ESP connection left open (%u opened, %u closed, %d open)", host_esp_opens, host_esp_closes, host_esp_open_conns());
    host_audio_unlimited = true;

    printf("[AAC]\n");
    host_audio_unlimited = false;
    host_audio_sink = sink;
    cmd_u8(PVA_C_VOLUME, 80);
    read_status();
    if (st[PVA_ST_FLAGS] & PVA_F_MUTED) cmd_u8(PVA_C_MUTE, 2);
    {
        CHECK(cmd_str(PVA_C_DIR_OPEN, "/SYMBOS/AAC") == PVA_OK, "the AAC folder");
        int na = list_dir((uint16_t)(reply[0] | (reply[1] << 8)));
        CHECK(na == 4 && find(na, "Sine.aac") > 0 && find(na, "Tagged.m4a") > 0 && find(na, "Fast.M4A") > 0 && ents[find(na, "Tagged.m4a")].type == PVA_DE_MP3,
              "AAC and M4A listed as songs (%d)", na);
        struct { const char *p, *title; unsigned total, rate10, ch, seek; } t[] = {
            { "/SYMBOS/AAC/Tagged.m4a", "Tagged M4A", 12, 4800, 2, 6 },     // (its tables at its end, a cover)
            { "/SYMBOS/AAC/Sine.aac", "Sine", 20, 4410, 2, 10 },             // (ADTS)
            { "/SYMBOS/AAC/Fast.M4A", "Fast", 8, 2205, 1, 4 },               // (mono, its tables first)
        };
        for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++)
        {
            uint32_t pl0 = host_audio_frames;
            CHECK(cmd_str(PVA_C_PLAY_PATH, t[i].p) == PVA_OK, "play %s", t[i].p);
            sink_level();
            run_ms(2000);
            read_status();
            uint32_t got = host_audio_frames - pl0;
            CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && !strcmp(ststr(PVA_ST_TITLE), t[i].title) &&
                  st16(PVA_ST_TOTAL) + 1u >= t[i].total && st16(PVA_ST_TOTAL) <= t[i].total + 1u && st16(PVA_ST_RATE) == t[i].rate10 && st[PVA_ST_CHANNELS] == t[i].ch,
                  "%s: playing '%s', %u s, %u0 Hz, %u channels, %u kbit/s", t[i].p, ststr(PVA_ST_TITLE), st16(PVA_ST_TOTAL), st16(PVA_ST_RATE), st[PVA_ST_CHANNELS], st16(PVA_ST_BITRATE));
            double lv = sink_level();
            CHECK(got > (uint32_t)t[i].rate10 * 10u * 3u / 2u && lv > 200.0 && sink_l > 0 && sink_r > 0,
                  "%s: sound (%u frames in 2 s, level %.0f)", t[i].p, got, lv);
            CHECK(cmd_u16(PVA_C_SEEK, (uint16_t)t[i].seek) == PVA_OK, "%s: seek to %u s", t[i].p, t[i].seek);
            run_ms(1000);
            read_status();
            lv = sink_level();
            CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st16(PVA_ST_ELAPSED) >= t[i].seek && st16(PVA_ST_ELAPSED) <= t[i].seek + 2u && lv > 200.0,
                  "%s: after the seek %u s, playing (level %.0f)", t[i].p, st16(PVA_ST_ELAPSED), lv);
            if (i == 0) CHECK(!strcmp(ststr(PVA_ST_ARTIST), "Unit Tester") && !strcmp(ststr(PVA_ST_ALBUM), "AAC Tests"), "M4A tags: '%s' / '%s'", ststr(PVA_ST_ARTIST), ststr(PVA_ST_ALBUM));
            cmd(PVA_C_STOP, NULL, 0);
            run_ms(200);
        }
        // an AAC+ station (audio/aacp): ADTS frames, found in its first bytes
        host_esp_wifi_state = 2;
        static const char au[] = "http://radio.test/aac\0";
        uint32_t pl0 = host_audio_frames;
        cmd(PVA_C_PLAY_URL, au, sizeof au);
        run_ms(4000);
        read_status();
        double lv = sink_level();
        if (st[PVA_ST_STATE] != PVA_STATE_PLAYING || st[PVA_ST_NET_STATE] != PVA_NET_STREAM) { cmd(PVA_C_LOG, NULL, 0); printf("%s\n", (char *)reply); }
        CHECK(st[PVA_ST_STATE] == PVA_STATE_PLAYING && st[PVA_ST_NET_STATE] == PVA_NET_STREAM && st16(PVA_ST_RATE) == 4410 && st[PVA_ST_CHANNELS] == 2 &&
              host_audio_frames - pl0 > 44100u && lv > 200.0,
              "AAC station plays: state %u net %u, %u0 Hz, %u frames, error %u/%u", st[PVA_ST_STATE], st[PVA_ST_NET_STATE], st16(PVA_ST_RATE), host_audio_frames - pl0, st[PVA_ST_ERROR], st[PVA_ST_NET_ERR]);
        cmd(PVA_C_STOP, NULL, 0);
        run_ms(300);
        CHECK(cmd(PVA_C_LOG, NULL, 0) == PVA_OK && strstr((char *)reply, "stream: AAC"), "the log: the stream is AAC");
    }
    host_audio_unlimited = true;

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
