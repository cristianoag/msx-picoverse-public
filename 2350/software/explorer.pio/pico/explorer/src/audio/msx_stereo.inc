// MSX-STEREO (YM2413 left + Y8950 right) audio
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// MSX-STEREO audio profile: MSX-MUSIC and MSX-AUDIO at the same time, one
// chip per stereo channel, at the chips' native 49716 Hz.
//
//   left   Yamaha YM2413 (OPLL), ports 0x7C (register select) and 0x7D (data):
//          melody and rhythm channels, written only, nothing is read back
//   right  Yamaha Y8950 (MSX-AUDIO), ports 0xC0 (select / status) and 0xC1
//          (data): FM, rhythm and ADPCM-B (256 KB of sample RAM)
//
// The two chips are never mixed: every YM2413 sample goes to the left I2S slot
// and every Y8950 sample to the right one.
//
// It is software that talks to both chips through their I/O ports, so nothing
// is mapped into the MSX memory: no FM-PAC or MSX-AUDIO BIOS, no BIOS work RAM,
// no extra subslot, no expanded slot, no FM-PAC registers or SRAM, and the PSG
// mirror is off. CALL MUSIC and CALL AUDIO do not exist on this profile.
//
// Both chips are ymfm: the standalone MSX-MUSIC profile (emu2413) owns the OPLL
// table arena that the Y8950 and the other FM cores borrow, so the two cannot be
// combined. The ymfm YM2413 is kept at one native period per sample by
// fm_output_step<opll_registers> (ymfm_fm.h), like the Y8950.
//
// Ownership is the MSX-AUDIO's, extended to two chips (it reuses its shared
// queue, read hand-off and audio output): both chips are touched only by Core 1.
// Where Core 0 owns the I/O FIFOs (game ROMs and the mapper-style loops) it puts
// every write of either chip into ONE ordered queue and hands the Y8950 reads
// to Core 1 after Core 1 has applied every earlier write, while /WAIT holds the
// Z80; where Core 1 owns the FIFOs (the plain Nextor loops) it serves the bus
// itself. The Y8950 /INT line is driven from its timers as in MSX-AUDIO.
//
// Memory: the two chip states and the queue are built in the first 32 KB
// (FM_ARENA_CHIP_LIMIT) of the borrowed OPLL table arena, so the ASCII16-X bank
// cache still has the rest; the ADPCM RAM is the top 256 KB of the PSRAM when it
// is free (otherwise ADPCM-B reads 0xFF and the profile still runs).
// -----------------------------------------------------------------------
#define MSXSTEREO_SAMPLE_RATE   49716u   // both chips: clock 3.579545 MHz / 72

// Level of each chip before the global volume, in 1/32 (32 is unity). Both chips
// come out of ymfm at full scale; one full-volume voice peaks at about 3640 on
// the YM2413 and 4110 on the Y8950, so the YM2413 gets 36/32 to play as loud as
// the Y8950 for the same note. Trim either constant to balance the pair.
#define MSXSTEREO_OPLL_GAIN_NUM  36
#define MSXSTEREO_Y8950_GAIN_NUM 32
#define MSXSTEREO_GAIN_SHIFT     5

// Optional diagnostics (see msxstereo_diag_t); compiled out of production builds.
#ifndef MSXSTEREO_DIAG
#define MSXSTEREO_DIAG 0
#endif

static bool msxstereo_ready;

#if MSXSTEREO_DIAG
// Counters of the audio core (Core 1) and of the bus core (Core 0). Cycle counts
// come from the DWT cycle counter of the core that does the work. A window is
// MSXSTEREO_DIAG_WINDOW buffers; msxstereo_diag_last is the last full window.
#define MSXSTEREO_DIAG_WINDOW 1024u
#define MSXSTEREO_DWT_CTRL   (*(volatile uint32_t *)0xE0001000u)
#define MSXSTEREO_DWT_CYCCNT (*(volatile uint32_t *)0xE0001004u)
#define MSXSTEREO_DEMCR      (*(volatile uint32_t *)0xE000EDFCu)
typedef struct {
    uint32_t buffers;
    uint32_t late_buffers;        // a buffer took longer to render than it lasts
    uint32_t opll_cycles;         // YM2413 rendering, summed over the window
    uint32_t y8950_cycles;        // Y8950 rendering
    uint32_t render_cycles;       // whole buffers, I/O service included
    uint32_t max_buffer_cycles;
    uint32_t window_cycles;       // wall clock of the window, for the utilisation
    uint32_t queue_max;           // deepest write queue seen by Core 0
    uint32_t queue_drops;         // writes dropped because Core 1 did not drain
    uint32_t reads;
    uint32_t read_latency_max_us; // Core 0 waiting for a Y8950 read answered by Core 1
} msxstereo_diag_t;
static msxstereo_diag_t msxstereo_diag;      // running window
static msxstereo_diag_t msxstereo_diag_last;  // last full window (read it from a debugger)
static uint32_t msxstereo_diag_window_start;

static void msxstereo_diag_note_write(void)
{
    uint32_t depth = (msxaudio_sh->head - msxaudio_sh->tail) & MSXAUDIO_QUEUE_MASK;
    if (depth > msxstereo_diag.queue_max)
        msxstereo_diag.queue_max = depth;
}

#if EXPLORER_USB_STDIO_DEBUG
static void msxstereo_diag_report(void)
{
    msxstereo_diag_t d = msxstereo_diag_last;
    uint32_t frames = d.buffers * SCC_AUDIO_BUFFER_SAMPLES;
    if (frames == 0u)
        return;
    printf("MSX-STEREO: %lu buffers, YM2413 %lu + Y8950 %lu cycles/frame (%lu total), core 1 %lu%% busy, "
           "worst buffer %lu cycles, late %lu, queue max %lu drops %lu, reads %lu (max %lu us)\n",
           (unsigned long)d.buffers, (unsigned long)(d.opll_cycles / frames), (unsigned long)(d.y8950_cycles / frames),
           (unsigned long)(d.render_cycles / frames),
           (unsigned long)(d.window_cycles ? (uint64_t)d.render_cycles * 100u / d.window_cycles : 0u),
           (unsigned long)d.max_buffer_cycles, (unsigned long)d.late_buffers, (unsigned long)d.queue_max,
           (unsigned long)d.queue_drops, (unsigned long)d.reads, (unsigned long)d.read_latency_max_us);
}
#endif
#endif

// A write to one of the four ports, as the queue and the chips see it: bit 0 is
// the register-select/data bit of the port, bit 1 picks the chip (0 YM2413,
// 1 Y8950).
static void __attribute__((noinline)) msxstereo_chip_write(uint8_t offset, uint8_t data)
{
    if ((offset & 2u) != 0u)
        Y8950_Write(offset & 1u, data);
    else
        YMFM2413_Write(offset & 1u, data);
}

static void __attribute__((noinline)) msxstereo_queue_write(uint8_t offset, uint8_t data)
{
    if (msxaudio_core1_owns_io)
    {
        msxstereo_chip_write(offset, data);
        return;
    }

#if MSXSTEREO_DIAG
    uint32_t head = msxaudio_sh->head;
    msxaudio_queue_write(offset, data);
    if (msxaudio_sh->head == head)
        msxstereo_diag.queue_drops++;
    msxstereo_diag_note_write();
#else
    msxaudio_queue_write(offset, data);
#endif
}

static bool msxstereo_handle_io_write(uint8_t port, uint8_t data)
{
    if (!msxstereo_ready)
        return false;
    if (port == MSX_MUSIC_PORT_REG || port == MSX_MUSIC_PORT_DATA)
        msxstereo_queue_write((uint8_t)(port & 1u), data);
    else if (port == MSXAUDIO_PORT_ADDR || port == MSXAUDIO_PORT_DATA)
        msxstereo_queue_write((uint8_t)(2u | (port & 1u)), data);
    else
        return false;
    return true;
}

// Only the Y8950 answers reads: the YM2413 has no readable register, so reads
// of 0x7C/0x7D are released undriven like any foreign port.
static bool msxstereo_handle_io_read(uint8_t port, uint8_t *data)
{
    if (!msxstereo_ready || (port != MSXAUDIO_PORT_ADDR && port != MSXAUDIO_PORT_DATA))
        return false;
#if MSXSTEREO_DIAG
    uint32_t start = time_us_32();
    *data = msxaudio_chip_read((uint8_t)(port & 1u));
    uint32_t waited = (uint32_t)(time_us_32() - start);
    msxstereo_diag.reads++;
    if (waited > msxstereo_diag.read_latency_max_us)
        msxstereo_diag.read_latency_max_us = waited;
#else
    *data = msxaudio_chip_read((uint8_t)(port & 1u));
#endif
    return true;
}

// Apply the I/O writes captured so far and answer the reads waiting on /WAIT
// (Core 1 owns the FIFOs). The write drain has its own address variable: the
// read address must survive it.
static void __attribute__((noinline)) msxstereo_service_io(void)
{
    uint16_t write_addr;
    uint16_t read_addr;
    uint8_t io_data;

    while (pio_try_get_io_write(&write_addr, &io_data))
        (void)msxstereo_handle_io_write((uint8_t)write_addr, io_data);

    while (pio_try_get_io_read(&read_addr))
    {
        // Every write issued before this read is already captured: apply it
        // first so OUT-then-IN stays coherent.
        while (pio_try_get_io_write(&write_addr, &io_data))
            (void)msxstereo_handle_io_write((uint8_t)write_addr, io_data);

        uint8_t data = 0xFFu;
        bool respond = msxstereo_handle_io_read((uint8_t)read_addr, &data);
        io_read_respond(respond, data);
    }
}

static void __attribute__((noinline)) msxstereo_core1_apply_writes(uint32_t budget)
{
    uint32_t tail = msxaudio_sh->tail;
    while (budget-- != 0u && tail != msxaudio_sh->head)
    {
        uint16_t entry = msxaudio_sh->queue[tail];
        msxstereo_chip_write((uint8_t)(entry >> 8), (uint8_t)entry);
        tail = (tail + 1u) & MSXAUDIO_QUEUE_MASK;
        msxaudio_sh->tail = tail;
    }
}

// What Core 1 does between two samples: apply queued writes and answer a Y8950
// read request from Core 0, or, where Core 1 owns the I/O FIFOs, serve the bus.
static void __attribute__((noinline)) msxstereo_core1_service(void)
{
    if (msxaudio_core1_owns_io)
    {
        msxstereo_service_io();
        return;
    }

    msxstereo_core1_apply_writes(MSXAUDIO_APPLY_PER_SAMPLE);
    if (msxaudio_sh->read_state == 1u)
    {
        msxstereo_core1_apply_writes(MSXAUDIO_QUEUE_SIZE);
        msxaudio_sh->read_result = Y8950_Read(msxaudio_sh->read_offset);
        __dmb();
        msxaudio_sh->read_state = 2u;
    }
}

// One chip's sample on its own channel: the chip's gain, then the global volume.
// Both steps saturate, so a loud chip cannot wrap around or spill into the
// other channel.
static inline int16_t msxstereo_channel(int32_t raw, int32_t gain_num)
{
    return apply_audio_volume(clamp_i16((raw * gain_num) >> MSXSTEREO_GAIN_SHIFT));
}

// Renders `frames` stereo frames: YM2413 (melody + rhythm) left, Y8950 (FM,
// rhythm and ADPCM) right. I/O is serviced between frames so a Y8950 read never
// holds /WAIT for more than one frame.
static void __attribute__((noinline)) msxstereo_render(int16_t *samples, uint32_t frames)
{
    for (uint32_t frame = 0; frame < frames; frame++)
    {
        msxstereo_core1_service();

#if MSXSTEREO_DIAG
        uint32_t t0 = MSXSTEREO_DWT_CYCCNT;
        int32_t left = YMFM2413_Clock();
        uint32_t t1 = MSXSTEREO_DWT_CYCCNT;
        int32_t right = Y8950_Clock();
        uint32_t t2 = MSXSTEREO_DWT_CYCCNT;
        msxstereo_diag.opll_cycles += t1 - t0;
        msxstereo_diag.y8950_cycles += t2 - t1;
#else
        int32_t left = YMFM2413_Clock();
        int32_t right = Y8950_Clock();
#endif

        samples[frame * 2] = msxstereo_channel(left, MSXSTEREO_OPLL_GAIN_NUM);
        samples[frame * 2 + 1] = msxstereo_channel(right, MSXSTEREO_Y8950_GAIN_NUM);
    }
}

// Renders one 49716 Hz output buffer. Called in a loop by the dedicated Core 1
// and from the shared storage/audio Core 1 of the SYSTEM loops. I/O is serviced
// first, and between samples, even when no buffer is free: /WAIT is held on
// every I/O read until it is answered.
static void msxstereo_audio_service_buffer(void)
{
    if (!msxstereo_ready)
        return;

    msxstereo_core1_service();

    if (!msxaudio_audio_started || !msxaudio_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(msxaudio_audio_pool, false);
    if (!buffer)
        return;

#if MSXSTEREO_DIAG
    uint32_t begin = MSXSTEREO_DWT_CYCCNT;
#endif
    msxstereo_render((int16_t *)buffer->buffer->bytes, SCC_AUDIO_BUFFER_SAMPLES);
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(msxaudio_audio_pool, buffer);

#if MSXSTEREO_DIAG
    uint32_t used = MSXSTEREO_DWT_CYCCNT - begin;
    msxstereo_diag.buffers++;
    msxstereo_diag.render_cycles += used;
    if (used > msxstereo_diag.max_buffer_cycles)
        msxstereo_diag.max_buffer_cycles = used;
    // A buffer lasts 256 / 49716 s: the core is late when rendering it takes longer.
    if (used > (uint32_t)(((uint64_t)clock_get_hz(clk_sys) * SCC_AUDIO_BUFFER_SAMPLES) / MSXSTEREO_SAMPLE_RATE))
        msxstereo_diag.late_buffers++;
    if (msxstereo_diag.buffers >= MSXSTEREO_DIAG_WINDOW)
    {
        msxstereo_diag.window_cycles = MSXSTEREO_DWT_CYCCNT - msxstereo_diag_window_start;
        uint32_t queue_max = msxstereo_diag.queue_max;
        msxstereo_diag_last = msxstereo_diag;
        memset(&msxstereo_diag, 0, sizeof(msxstereo_diag));
        msxstereo_diag.queue_max = queue_max;
        msxstereo_diag_window_start = MSXSTEREO_DWT_CYCCNT;
    }
#if EXPLORER_USB_STDIO_DEBUG
    if (getchar_timeout_us(0) == 'm')
        msxstereo_diag_report();
#endif
#endif
}

// Like the OPM core, the synthesis runs from flash (XIP) on Core 1.
static void __attribute__((noinline)) core1_msxstereo_audio(void)
{
#if MSXSTEREO_DIAG
    MSXSTEREO_DEMCR |= (1u << 24);
    MSXSTEREO_DWT_CTRL |= 1u;
    msxstereo_diag_window_start = MSXSTEREO_DWT_CYCCNT;
#endif
    while (true)
    {
        msxstereo_audio_service_buffer();
        tight_loop_contents();
    }
}

// Builds both chips and the shared queue in the borrowed OPLL table arena and
// attaches the ADPCM RAM. Returns false when the arena is too small, in which
// case the entry runs without MSX-STEREO.
static bool msxstereo_prepare(void)
{
    uint8_t *ram = msxaudio_reserve_adpcm_ram();

    uint8_t *arena = OPLL_borrow_table_memory(MSXAUDIO_ARENA_SIZE);
    if (!arena)
        return false;
    uintptr_t opll_at = ((uintptr_t)arena + 15u) & ~(uintptr_t)15u;
    uintptr_t y8950_at = (opll_at + YMFM2413_StateSize() + 15u) & ~(uintptr_t)15u;
    uintptr_t shared_at = (y8950_at + Y8950_StateSize() + 15u) & ~(uintptr_t)15u;
    // The state of the chips stays in the first 32 KB: the ASCII16-X bank cache
    // takes the rest of the arena.
    if (shared_at + sizeof(msxaudio_shared_t) > (uintptr_t)arena + FM_ARENA_CHIP_LIMIT)
        return false;
    if (!YMFM2413_Attach((void *)opll_at, YMFM2413_StateSize()) ||
        !Y8950_Attach((void *)y8950_at, Y8950_StateSize()))
        return false;
    msxaudio_sh = (msxaudio_shared_t *)shared_at;
    memset(msxaudio_sh, 0, sizeof(*msxaudio_sh));
    msxaudio_bios_ram = NULL; // no BIOS and no work RAM on this profile

    gpio_init(PIN_INT);
    gpio_put(PIN_INT, 0);
    gpio_set_dir(PIN_INT, GPIO_IN);
    Y8950_SetIrqCallback(opl4_int_line_drive);

    YMFM2413_Reset();
    Y8950_Reset(ram, ram ? MSXAUDIO_RAM_SIZE : 0u);
    return true;
}

// The I2S stream is the MSX-AUDIO's: one pool at 49716 Hz, adopted from the menu
// MP3 player when it was playing.
static bool msxstereo_start(bool core1_owns_io)
{
    msxstereo_ready = false;
    if (!msxstereo_prepare())
        return false;

    msxaudio_core1_owns_io = core1_owns_io;
    msxaudio_audio_init();
    // The wait-reads responder holds /WAIT on every I/O read until the Pico
    // answers it, so it is only installed once the chips are ready to answer.
    msx_pio_io_bus_init();
    __dmb();
    msxstereo_ready = true;
    return true;
}
