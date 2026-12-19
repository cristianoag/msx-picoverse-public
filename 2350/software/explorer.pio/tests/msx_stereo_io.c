#include <assert.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Stubs for the SDK and the rest of the firmware. The functions under test are
// the production ones, extracted by msx_stereo_io.ps1.
// ---------------------------------------------------------------------------
#define MSXSTEREO_DIAG 0
#define SCC_AUDIO_BUFFER_SAMPLES 256
#define PIN_INT 7
#define I2S_MUTE_PIN 11
#define I2S_DATA_PIN 12
#define I2S_BCLK_PIN 13
#define GPIO_IN 0
#define GPIO_OUT 1
#define NUM_DMA_CHANNELS 16
#define AUDIO_BUFFER_FORMAT_PCM_S16 1
#define PSRAM_TOTAL_SIZE (8u * 1024u * 1024u)
#define PSRAM_BASE_ADDR ((uintptr_t)0x11000000u)

typedef unsigned int uint;
static bool msxstereo_ready;
static bool msxaudio_core1_owns_io;
static uint8_t *msxaudio_bios_ram;
static bool msxaudio_audio_started;

typedef struct { uint32_t sample_freq; int format; int channel_count; } audio_format_t;
struct audio_buffer_format { const audio_format_t *format; int sample_stride; };
struct audio_buffer_pool { audio_format_t *format; };
struct audio_i2s_config { int data_pin; int clock_pin_base; unsigned dma_channel; int pio_sm; };
static struct audio_buffer_pool *msxaudio_audio_pool;

// Which SDK calls and chip calls happened, in order.
static char trace[256];
static void note(char c) { size_t n = strlen(trace); assert(n + 1 < sizeof(trace)); trace[n] = c; trace[n + 1] = '\0'; }

static void gpio_init(int pin) { (void)pin; }
static void gpio_put(int pin, int v) { (void)pin; (void)v; }
static void gpio_set_dir(int pin, int dir) { (void)pin; (void)dir; }
static void tight_loop_contents(void) {}
static void __dmb(void) {}
static void opl4_int_line_drive(bool asserted) { (void)asserted; }

static struct audio_buffer_pool handoff_pool_storage;
static audio_format_t handoff_format = { 44100, AUDIO_BUFFER_FORMAT_PCM_S16, 2 };
static bool handoff_available;
static unsigned pools_created, i2s_setups, i2s_connects;
static struct audio_buffer_pool new_pool_storage;
static audio_format_t new_pool_format;
static struct audio_buffer_pool *claim_rom_audio_handoff_pool(void) {
    if (!handoff_available) return NULL;
    handoff_pool_storage.format = &handoff_format;
    return &handoff_pool_storage;
}
static struct audio_buffer_pool *audio_new_producer_pool(const struct audio_buffer_format *f, int count, int samples) {
    (void)count; (void)samples;
    pools_created++;
    new_pool_format = *f->format;
    new_pool_storage.format = &new_pool_format;
    return &new_pool_storage;
}
static bool dma_channel_is_claimed(int ch) { return ch < 3; }
static void audio_i2s_setup(const audio_format_t *f, const struct audio_i2s_config *c) { (void)f; assert(c->dma_channel == 3); i2s_setups++; }
static void audio_i2s_connect(struct audio_buffer_pool *p) { (void)p; i2s_connects++; }
static void audio_i2s_set_enabled(bool on) { (void)on; }

// PSRAM and the borrowed OPLL table arena.
static struct { uint32_t next_free, reserved_top; } psram_mgr;
static bool psram_up = true;
static bool psram_bring_up_once(void) { return psram_up; }
alignas(16) static uint8_t table_arena[128 * 1024];
static bool arena_available = true;
static void *OPLL_borrow_table_memory(uint32_t size) {
    if (!arena_available || size > sizeof(table_arena)) return NULL;
    return table_arena;
}

// The chips: record every call, in order, with its chip and port.
static struct { uint8_t chip, offset, data; } chip_log[4096];
static unsigned chip_log_count;
static uint32_t opll_size = 4800, y8950_size = 2624;
static void *attach_opll, *attach_y8950;
static unsigned attach_calls;
static uint8_t *reset_ram;
static uint32_t reset_ram_size;
static bool reset_called;
static unsigned y8950_status_reads;
static uint32_t YMFM2413_StateSize(void) { return opll_size; }
static bool YMFM2413_Attach(void *m, uint32_t s) { (void)s; attach_opll = m; attach_calls++; return true; }
static void YMFM2413_Reset(void) { note('r'); }
static void YMFM2413_Write(uint32_t offset, uint8_t data) {
    assert(chip_log_count < 4096);
    chip_log[chip_log_count].chip = 0; chip_log[chip_log_count].offset = (uint8_t)offset; chip_log[chip_log_count].data = data;
    chip_log_count++;
}
static uint32_t Y8950_StateSize(void) { return y8950_size; }
static bool Y8950_Attach(void *m, uint32_t s) { (void)s; attach_y8950 = m; attach_calls++; return true; }
static void Y8950_SetIrqCallback(void (*cb)(bool)) { assert(cb == opl4_int_line_drive); note('i'); }
static void Y8950_Reset(uint8_t *ram, uint32_t size) { reset_called = true; reset_ram = ram; reset_ram_size = size; note('R'); }
static void Y8950_Write(uint32_t offset, uint8_t data) {
    assert(chip_log_count < 4096);
    chip_log[chip_log_count].chip = 1; chip_log[chip_log_count].offset = (uint8_t)offset; chip_log[chip_log_count].data = data;
    chip_log_count++;
}
// The status/data a Y8950 read returns depends on how many writes reached the
// chips by then, so a read answered before the writes before it shows.
static uint32_t Y8950_Read(uint32_t offset) { y8950_status_reads++; return (0x40u + chip_log_count + offset * 0x80u) & 0xFFu; }

// Scripted capture FIFOs. A write is "late" when it is captured after the read
// address was dequeued, the window between the two drains of msxstereo_service_io().
static struct { uint16_t addr; uint8_t data; bool late; } writes[8];
static unsigned write_count, write_next;
static uint16_t reads[4];
static unsigned read_count, read_next;
static bool read_dequeued;
static struct { bool in_window; uint8_t data; } responses[4];
static unsigned response_count;

static bool pio_try_get_io_write(uint16_t *addr, uint8_t *data) {
    if (write_next >= write_count) return false;
    if (writes[write_next].late && !read_dequeued) return false;
    *addr = writes[write_next].addr; *data = writes[write_next].data; write_next++;
    return true;
}
static bool pio_try_get_io_read(uint16_t *addr) {
    if (read_next >= read_count) return false;
    *addr = reads[read_next++]; read_dequeued = true;
    return true;
}
static void io_read_respond(bool in_window, uint8_t data) {
    assert(response_count < 4);
    responses[response_count].in_window = in_window; responses[response_count].data = data; response_count++;
}

static bool io_bus_ready_when_installed;
static unsigned io_bus_installs;
static void msx_pio_io_bus_init(void) { io_bus_ready_when_installed = msxstereo_ready; io_bus_installs++; note('b'); }

// Core 1 runs "concurrently": every poll of the clock gives it a turn, like the
// spin of msxaudio_chip_read() waiting for its answer.
static void msxstereo_core1_service(void);
static bool sim_core1;
static uint32_t fake_us;
static uint32_t time_us_32(void) {
    fake_us += 1;
    if (sim_core1) msxstereo_core1_service();
    return fake_us;
}

#include "msxstereo-production.h"

static void reset_world(void) {
    memset(table_arena, 0, sizeof(table_arena));
    memset(chip_log, 0, sizeof(chip_log)); chip_log_count = 0;
    memset(writes, 0, sizeof(writes)); memset(reads, 0, sizeof(reads)); memset(responses, 0, sizeof(responses));
    write_count = write_next = read_count = read_next = response_count = 0;
    read_dequeued = false; sim_core1 = false; fake_us = 0;
    msxstereo_ready = true; msxaudio_core1_owns_io = false;
    static msxaudio_shared_t shared;
    memset(&shared, 0, sizeof(shared));
    msxaudio_sh = &shared;
    trace[0] = '\0';
    y8950_status_reads = 0;
}

static void expect_log(unsigned i, uint8_t chip, uint8_t offset, uint8_t data) {
    assert(i < chip_log_count);
    assert(chip_log[i].chip == chip && chip_log[i].offset == offset && chip_log[i].data == data);
}

int main(void) {
    // Direct mode (Core 1 owns the FIFOs): the four ports reach the right chip and
    // register-select/data bit; everything else is left alone.
    reset_world();
    msxaudio_core1_owns_io = true;
    assert(msxstereo_handle_io_write(0x7C, 0x0E) && msxstereo_handle_io_write(0x7D, 0x20));
    assert(msxstereo_handle_io_write(0xC0, 0x08) && msxstereo_handle_io_write(0xC1, 0x7F));
    assert(chip_log_count == 4);
    expect_log(0, 0, 0, 0x0E); expect_log(1, 0, 1, 0x20); expect_log(2, 1, 0, 0x08); expect_log(3, 1, 1, 0x7F);
    const uint8_t foreign[] = {0x7B, 0x7E, 0x7F, 0xC2, 0xC3, 0xC4, 0xA0, 0xA1, 0xA8, 0x98, 0x99, 0x10, 0x11, 0x00, 0xFC, 0xFF, 0x14, 0x15};
    for (unsigned i = 0; i < sizeof(foreign); i++) {
        uint8_t v = 0;
        assert(!msxstereo_handle_io_write(foreign[i], 0x55) && !msxstereo_handle_io_read(foreign[i], &v));
    }
    assert(chip_log_count == 4);
    uint8_t value = 0;
    assert(msxstereo_handle_io_read(0xC0, &value) && value == (uint8_t)(0x40 + 4));      // status
    assert(msxstereo_handle_io_read(0xC1, &value) && value == (uint8_t)(0x40 + 4 + 0x80)); // data
    assert(!msxstereo_handle_io_read(0x7C, &value) && !msxstereo_handle_io_read(0x7D, &value));
    assert(y8950_status_reads == 2);

    // Not ready (chips missing): nothing is applied or answered.
    reset_world();
    msxaudio_core1_owns_io = true;
    msxstereo_ready = false;
    assert(!msxstereo_handle_io_write(0x7C, 1) && !msxstereo_handle_io_write(0xC1, 1) && !msxstereo_handle_io_read(0xC0, &value));
    assert(chip_log_count == 0 && y8950_status_reads == 0);

    // Core 0 owns the FIFOs: every write of either chip goes through ONE ordered
    // queue. Interleaved writes reach the chips in the order the Z80 issued them.
    reset_world();
    static const struct { uint8_t port, data; } script[] = {
        {0x7C, 0x30}, {0xC0, 0x01}, {0x7D, 0x11}, {0xC1, 0x22}, {0x7C, 0x0E}, {0x7D, 0x20},
        {0xC0, 0xBD}, {0xC1, 0x3F}, {0x7C, 0x16}, {0x7D, 0x20}, {0xC0, 0xA0}, {0xC1, 0x44},
    };
    for (unsigned i = 0; i < 12; i++) assert(msxstereo_handle_io_write(script[i].port, script[i].data));
    assert(chip_log_count == 0); // queued, not applied
    msxstereo_core1_service(); // one service slice
    assert(chip_log_count == 12);
    for (unsigned i = 0; i < 12; i++) {
        bool y = script[i].port >= 0xC0;
        expect_log(i, y ? 1 : 0, script[i].port & 1u, script[i].data);
    }
    assert(msxaudio_sh->head == msxaudio_sh->tail);

    // A slice applies at most MSXAUDIO_APPLY_PER_SAMPLE writes, so a burst cannot
    // keep the audio loop from rendering; the rest follow on the next slices.
    reset_world();
    for (unsigned i = 0; i < 100; i++) assert(msxstereo_handle_io_write((i & 1u) ? 0xC1 : 0x7D, (uint8_t)i));
    msxstereo_core1_service();
    assert(chip_log_count == MSXAUDIO_APPLY_PER_SAMPLE);
    msxstereo_core1_service(); msxstereo_core1_service(); msxstereo_core1_service();
    assert(chip_log_count == 100);
    for (unsigned i = 0; i < 100; i++) expect_log(i, (i & 1u) ? 1 : 0, 1, (uint8_t)i);

    // A Y8950 read is answered by Core 1 only after every earlier write of BOTH
    // chips has been applied (the status depends on them).
    reset_world();
    sim_core1 = true;
    for (unsigned i = 0; i < 40; i++) assert(msxstereo_handle_io_write((i & 1u) ? 0xC1 : 0x7D, (uint8_t)i));
    assert(chip_log_count == 0);
    assert(msxstereo_handle_io_read(0xC0, &value));
    assert(chip_log_count == 40 && y8950_status_reads == 1 && value == (uint8_t)(0x40 + 40));
    // Read of the data port, then a foreign read and a YM2413 read: released, no chip access.
    assert(msxstereo_handle_io_read(0xC1, &value) && value == (uint8_t)(0x40 + 40 + 0x80));
    assert(!msxstereo_handle_io_read(0x7C, &value) && !msxstereo_handle_io_read(0xC4, &value));
    assert(y8950_status_reads == 2);
    sim_core1 = false;

    // A Core 1 that does not answer cannot hang the bus: the read times out with 0xFF.
    reset_world();
    assert(msxstereo_handle_io_read(0xC0, &value) && value == 0xFF);
    assert(msxaudio_sh->read_state == 0u);

    // A full queue drops writes after a bounded wait instead of stalling the bus,
    // and what was queued stays intact and in order.
    reset_world();
    for (unsigned i = 0; i < MSXAUDIO_QUEUE_SIZE + 50; i++) (void)msxstereo_handle_io_write((i & 1u) ? 0xC1 : 0x7D, (uint8_t)(i * 3u));
    unsigned queued = (msxaudio_sh->head - msxaudio_sh->tail) & MSXAUDIO_QUEUE_MASK;
    assert(queued == MSXAUDIO_QUEUE_SIZE - 1u);
    for (unsigned i = 0; i < MSXAUDIO_QUEUE_SIZE; i++) msxstereo_core1_service();
    assert(chip_log_count == MSXAUDIO_QUEUE_SIZE - 1u);
    for (unsigned i = 0; i < chip_log_count; i++) expect_log(i, (i & 1u) ? 1 : 0, 1, (uint8_t)(i * 3u));

    // Core 1 owns the FIFOs (plain Nextor loops): a write that lands between the
    // two drains must not change the port the read is answered for.
    reset_world();
    msxaudio_core1_owns_io = true;
    reads[0] = 0x00C0; read_count = 1;
    writes[0].addr = 0x00C1; writes[0].data = 0x12; writes[0].late = true; write_count = 1;
    msxstereo_core1_service();
    assert(chip_log_count == 1);
    expect_log(0, 1, 1, 0x12);
    assert(response_count == 1 && responses[0].in_window && responses[0].data == (uint8_t)(0x40 + 1));

    // Writes captured before a read are applied in order first (OUT-then-IN), for
    // both chips; the YM2413 read and a foreign read are released undriven.
    reset_world();
    msxaudio_core1_owns_io = true;
    writes[0].addr = 0x007C; writes[0].data = 0x10;
    writes[1].addr = 0x00C0; writes[1].data = 0x07;
    writes[2].addr = 0x007D; writes[2].data = 0x55;
    writes[3].addr = 0x00C1; writes[3].data = 0x01;
    write_count = 4;
    reads[0] = 0x00C1; reads[1] = 0x007C; reads[2] = 0x0099; read_count = 3;
    msxstereo_service_io();
    assert(chip_log_count == 4);
    expect_log(0, 0, 0, 0x10); expect_log(1, 1, 0, 0x07); expect_log(2, 0, 1, 0x55); expect_log(3, 1, 1, 0x01);
    assert(response_count == 3 && responses[0].in_window && responses[0].data == (uint8_t)(0x40 + 4 + 0x80));
    assert(!responses[1].in_window && !responses[2].in_window && y8950_status_reads == 1);

    // Core 1 owns the FIFOs and the chips are not ready: every read is released.
    reset_world();
    msxaudio_core1_owns_io = true; msxstereo_ready = false;
    reads[0] = 0x00C0; read_count = 1;
    writes[0].addr = 0x00C1; writes[0].data = 0x01; write_count = 1;
    msxstereo_service_io();
    assert(chip_log_count == 0 && response_count == 1 && !responses[0].in_window);

    // ADPCM-B RAM: the top 256 KB of the PSRAM when nothing allocated reaches it,
    // reserved against later allocations; otherwise none (reads 0xFF, FM still runs).
    reset_world();
    psram_up = true; psram_mgr.next_free = 4u * 1024u * 1024u; psram_mgr.reserved_top = 0;
    uint8_t *ram = msxaudio_reserve_adpcm_ram();
    assert((uintptr_t)ram == PSRAM_BASE_ADDR + PSRAM_TOTAL_SIZE - MSXAUDIO_RAM_SIZE);
    assert(psram_mgr.reserved_top == MSXAUDIO_RAM_SIZE);
    psram_mgr.next_free = PSRAM_TOTAL_SIZE - MSXAUDIO_RAM_SIZE; psram_mgr.reserved_top = 0;
    assert(msxaudio_reserve_adpcm_ram() != NULL && psram_mgr.reserved_top == MSXAUDIO_RAM_SIZE); // exactly fits
    psram_mgr.next_free = PSRAM_TOTAL_SIZE - MSXAUDIO_RAM_SIZE + 1u; psram_mgr.reserved_top = 0;
    assert(msxaudio_reserve_adpcm_ram() == NULL && psram_mgr.reserved_top == 0u); // ROM data would be overwritten
    psram_up = false;
    assert(msxaudio_reserve_adpcm_ram() == NULL);
    psram_up = true;

    // Chip memory: both chips and the shared queue are built in the first 32 KB of
    // the borrowed arena (the ASCII16-X bank cache takes the rest), aligned and
    // within the limit, with no BIOS work RAM.
    reset_world();
    psram_mgr.next_free = 0; psram_mgr.reserved_top = 0;
    msxaudio_bios_ram = (uint8_t *)1;
    attach_calls = 0;
    assert(msxstereo_prepare());
    assert(attach_calls == 2 && reset_called && reset_ram_size == MSXAUDIO_RAM_SIZE && reset_ram != NULL);
    uintptr_t base = (uintptr_t)table_arena, opll_at = (uintptr_t)attach_opll, y_at = (uintptr_t)attach_y8950, sh = (uintptr_t)msxaudio_sh;
    assert(opll_at >= base && opll_at % 16u == 0 && y_at % 16u == 0 && sh % 16u == 0);
    assert(opll_at + opll_size <= y_at && y_at + y8950_size <= sh);
    assert(sh + sizeof(msxaudio_shared_t) <= base + FM_ARENA_CHIP_LIMIT);
    assert(msxaudio_bios_ram == NULL);
    assert(sizeof(msxaudio_shared_t) == 4u * 5u + 2u * MSXAUDIO_QUEUE_SIZE);
    // Without ADPCM RAM the chips still start.
    reset_world(); psram_up = false; reset_called = false;
    assert(msxstereo_prepare() && reset_called && reset_ram == NULL && reset_ram_size == 0u);
    psram_up = true;
    // Sizes that do not fit the first 32 KB are refused before anything is built.
    reset_world(); attach_calls = 0; opll_size = 20000; y8950_size = 10000;
    assert(!msxstereo_prepare() && attach_calls == 0);
    opll_size = 4800; y8950_size = 2624;
    // No arena at all.
    reset_world(); arena_available = false; attach_calls = 0;
    assert(!msxstereo_prepare() && attach_calls == 0);
    arena_available = true;

    // Start order: prepare the chips, one audio output (the MSX-AUDIO's, retuned to
    // 49716 Hz when handed over from the menu player), then the I/O responder, and
    // only then the profile is ready. A failed start leaves the bus untouched.
    reset_world(); psram_mgr.next_free = 0;
    msxstereo_ready = false; handoff_available = true; pools_created = i2s_setups = i2s_connects = 0; io_bus_installs = 0;
    handoff_format.sample_freq = 44100; msxaudio_audio_started = false; msxaudio_audio_pool = NULL;
    assert(msxstereo_start(false));
    assert(msxstereo_ready && !msxaudio_core1_owns_io && io_bus_installs == 1 && !io_bus_ready_when_installed);
    assert(handoff_format.sample_freq == 49716u && MSXSTEREO_SAMPLE_RATE == 49716u);
    assert(msxaudio_audio_pool == &handoff_pool_storage && msxaudio_audio_started);
    assert(pools_created == 0 && i2s_setups == 0); // no second I2S peripheral or pool
    // Cold start: one stereo pool at 49716 Hz and one I2S setup.
    reset_world(); psram_mgr.next_free = 0;
    msxstereo_ready = false; handoff_available = false; pools_created = i2s_setups = i2s_connects = 0; io_bus_installs = 0;
    msxaudio_audio_started = false; msxaudio_audio_pool = NULL;
    assert(msxstereo_start(true));
    assert(msxaudio_core1_owns_io && pools_created == 1 && i2s_setups == 1 && i2s_connects == 1 && msxaudio_audio_started);
    assert(new_pool_format.sample_freq == 49716u && new_pool_format.channel_count == 2);
    // Failed start.
    reset_world(); arena_available = false;
    msxstereo_ready = false; pools_created = i2s_setups = 0; io_bus_installs = 0;
    assert(!msxstereo_start(false) && !msxstereo_ready && io_bus_installs == 0 && pools_created == 0 && i2s_setups == 0);
    arena_available = true;

    printf("PASS: MSX-STEREO I/O dispatch, ordered queue, read hand-off, allocation bounds and audio start\n");
    return 0;
}
