// Host test for the WaveGame port 0x92 protocol of the production firmware:
// the functions below are extracted verbatim from explorer.c, so the 0xD1
// effects prefix, 0xD0 deferral, 0x00-0x3F fades and the 0xD2 V2 handshake run
// as shipped. Only the PIO FIFOs and the audio core API are stood in for.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define EXPLORER_USB_STDIO_DEBUG 0
#define __no_inline_not_in_flash_func(name) name
#define __not_in_flash_func(name) name

static bool wavegame_psg_mirror_active = false;
static bool mp3_core1_started = true;
static char wavegame_dir[] = "/GAME";
static bool wavegame_effect_next = false;
static int8_t wavegame_defer_stream = -1;
static bool wavegame_deferred_valid[2];
static uint8_t wavegame_deferred_data[2];
static uint8_t wavegame_detect_step = 0;
volatile uint8_t mp3_wavegame_status;

static char calls[64][48];
static int call_count;
static bool busy[2];
static void note(const char *fmt, unsigned a, unsigned b) {
    snprintf(calls[call_count++], sizeof calls[0], fmt, a, b);
}
static void ensure_mp3_core1_started(void) {}
bool mp3_wavegame_stream_busy(uint8_t stream) { return busy[stream]; }
void mp3_wavegame_play_index(const char *dir, uint8_t index, bool loop) { (void)dir; note("play(%u,%u)", index, loop); }
void mp3_wavegame_fx_play_index(const char *dir, uint8_t index, bool loop) { (void)dir; note("fxplay(%u,%u)", index, loop); }
void mp3_wavegame_fade_out(uint8_t seconds) { note("fade(%u,%u)", seconds, 0); }
void mp3_wavegame_fx_fade_out(uint8_t seconds) { note("fxfade(%u,%u)", seconds, 0); }
void mp3_wavegame_toggle_pause(void) { note("pause(%u,%u)", 0, 0); }
void mp3_wavegame_fx_toggle_pause(void) { note("fxpause(%u,%u)", 0, 0); }
void mp3_wavegame_resume_previous(void) { note("resume(%u,%u)", 0, 0); }
void mp3_wavegame_fx_resume_previous(const char *dir) { (void)dir; note("fxresume(%u,%u)", 0, 0); }
void mp3_wavegame_play_pause(const char *dir) { (void)dir; note("pausewav(%u,%u)", 0, 0); }

// I/O FIFOs and the read responder.
static uint16_t wr_addr[32]; static uint8_t wr_data[32]; static int wr_head, wr_tail;
static uint16_t rd_addr[32]; static int rd_head, rd_tail;
static bool responded[32]; static uint8_t response[32]; static int response_count;
static int psg_writes;
static inline bool pio_try_get_io_write(uint16_t *addr, uint8_t *data) {
    if (wr_head == wr_tail) return false;
    *addr = wr_addr[wr_tail]; *data = wr_data[wr_tail]; wr_tail++;
    return true;
}
static inline bool pio_try_get_io_read(uint16_t *addr) {
    if (rd_head == rd_tail) return false;
    *addr = rd_addr[rd_tail++];
    return true;
}
static inline void io_read_respond(bool drive, uint8_t data) {
    responded[response_count] = drive; response[response_count] = data; response_count++;
}
static bool main_psg_handle_io_write(uint8_t port, uint8_t data) { (void)port; (void)data; psg_writes++; return true; }

#include "wavegame-production.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void reset(void) {
    call_count = 0; wr_head = wr_tail = rd_head = rd_tail = response_count = psg_writes = 0;
    wavegame_effect_next = false; wavegame_defer_stream = -1;
    wavegame_deferred_valid[0] = wavegame_deferred_valid[1] = false;
    wavegame_detect_step = 0; busy[0] = busy[1] = false; mp3_wavegame_status = 0;
}
static void out92(uint8_t data) { wr_addr[wr_head] = 0x0092; wr_data[wr_head++] = data; wavegame_service_io_run(); }
static void in_port(uint8_t port) { rd_addr[rd_head++] = port; wavegame_service_io_run(); }
static bool call_is(int index, const char *text) { return index < call_count && strcmp(calls[index], text) == 0; }

int main(void) {
    // V1 behaviour is untouched: plain commands reach the music stream, reads stay silent.
    reset();
    out92(0x45); out92(0x85); out92(0x03); out92(0x25); out92(0xC0); out92(0xE0); out92(0xF0);
    CHECK(call_count == 7 && call_is(0, "play(5,0)") && call_is(1, "play(5,1)") && call_is(2, "fade(3,0)") &&
          call_is(3, "fade(37,0)") && call_is(4, "pause(0,0)") && call_is(5, "resume(0,0)") &&
          call_is(6, "pausewav(0,0)"), "music commands: %d calls, first=%s", call_count, calls[0]);
    in_port(0x92);
    in_port(0xA2);
    CHECK(response_count == 2 && !responded[0] && !responded[1], "unidentified reads must not be driven");

    // V2 handshake: 0xD2, then signature, version, and live status afterwards.
    reset();
    out92(0xD2);
    CHECK(call_count == 0, "0xD2 must not reach the audio core");
    in_port(0x92);
    in_port(0x92);
    mp3_wavegame_status = 0x05;
    in_port(0x92);
    mp3_wavegame_status = 0x0A;
    in_port(0x92);
    in_port(0x99);
    CHECK(response_count == 5 && responded[0] && response[0] == 0xAF && responded[1] && response[1] == 0x02 &&
          responded[2] && response[2] == 0x05 && responded[3] && response[3] == 0x0A && !responded[4],
          "handshake: %02x %02x %02x %02x", response[0], response[1], response[2], response[3]);
    out92(0xD2);
    in_port(0x92);
    CHECK(responded[5] && response[5] == 0xAF, "0xD2 must restart the handshake");

    // The write and the read that follows it are served in one pass, in order.
    reset();
    wr_addr[wr_head] = 0x0092; wr_data[wr_head++] = 0xD2;
    rd_addr[rd_head++] = 0x92;
    wavegame_service_io_run();
    CHECK(response_count == 1 && responded[0] && response[0] == 0xAF, "write must be drained before the read");

    // 0xD1 sends exactly one command to the effects stream.
    reset();
    out92(0xD1); out92(0x43);
    out92(0x43);
    out92(0xD1); out92(0x83);
    out92(0xD1); out92(0x00);
    out92(0xD1); out92(0xC0);
    out92(0xD1); out92(0xE0);
    out92(0xD1); out92(0xF0);
    out92(0x41);
    CHECK(call_count == 7 && call_is(0, "fxplay(3,0)") && call_is(1, "play(3,0)") && call_is(2, "fxplay(3,1)") &&
          call_is(3, "fxfade(0,0)") && call_is(4, "fxpause(0,0)") && call_is(5, "fxresume(0,0)") &&
          call_is(6, "play(1,0)"), "effect prefix: %d calls", call_count);

    // A handshake request cancels a pending effects prefix.
    reset();
    out92(0xD1); out92(0xD2); out92(0x42);
    CHECK(call_count == 1 && call_is(0, "play(2,0)"), "prefix survived 0xD2");

    // 0xD0 defers the next command until the stream is idle.
    reset();
    busy[0] = true;
    out92(0xD0); out92(0x42);
    CHECK(call_count == 0 && wavegame_deferred_valid[0], "deferred command ran while music was busy");
    wavegame_service_io_run();
    CHECK(call_count == 0, "deferred command ran too early");
    busy[0] = false;
    wavegame_service_io_run();
    CHECK(call_count == 1 && call_is(0, "play(2,0)") && !wavegame_deferred_valid[0], "deferred command did not run");
    out92(0xD0); out92(0x43);
    CHECK(call_count == 2 && call_is(1, "play(3,0)"), "idle stream must run a deferred command at once");

    // Deferral per stream: effect deferral leaves the music stream alone.
    reset();
    busy[1] = true;
    out92(0xD1); out92(0xD0); out92(0x82);
    CHECK(call_count == 0 && wavegame_deferred_valid[1] && !wavegame_deferred_valid[0], "effect deferral state");
    out92(0x44);
    CHECK(call_count == 1 && call_is(0, "play(4,0)"), "music must not wait for the effects stream");
    busy[1] = false;
    wavegame_service_io_run();
    CHECK(call_count == 2 && call_is(1, "fxplay(2,1)"), "deferred effect did not run");

    // Other ports' writes still feed the PSG mirror, other reads are released.
    reset();
    wavegame_psg_mirror_active = true;
    wr_addr[wr_head] = 0x00A1; wr_data[wr_head++] = 0x12;
    wavegame_service_io_run();
    in_port(0xA2);
    CHECK(psg_writes == 1 && response_count == 1 && !responded[0], "PSG mirror / read release");

    if (failures == 0) printf("PASS: WaveGame port 0x92 protocol: V1 commands, V2 handshake/status, effects prefix, per-stream deferral, 6-bit fades\n");
    return failures ? 1 : 0;
}
