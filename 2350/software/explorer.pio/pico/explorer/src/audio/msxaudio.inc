// MSX-AUDIO (Y8950) audio
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// MSX-AUDIO (Yamaha Y8950) audio profile, at the chip's native 49716 Hz.
//
// A Philips Music Module with the MSXPro expansion: a Y8950 on ports
// 0xC0 (register select / status) and 0xC1 (data), with 256 KB of ADPCM-B
// sample RAM. Every entry that carries the profile also serves the
// NMS-1205 BIOS (hidden 48 KB flash payload) with its two 4 KB work RAM blocks in
// a subslot of their own, so CALL AUDIO and software that looks for the card's
// header find it; the cartridge is an expanded slot for that, laid out like the
// SFG's: the game or the Nextor kernel first, the BIOS in the next free subslot
// (1 for game ROMs, 2 for Nextor, 3 with Nextor WiFi or for Carnivore2).
//
// It is built like the OPL4 profile, with the same ownership rules: the chip
// (ymfm) is touched only by Core 1. Where Core 0 owns the MSX I/O FIFOs (game
// ROMs and the mapper-style loops) it queues host writes and hands the reads
// that need the chip (status flags, ADPCM data) to Core 1 after it has applied
// every earlier write, while /WAIT holds the Z80; where Core 1 owns the FIFOs
// (the plain Nextor loops) it serves the bus itself. Unlike the OPL4 there is no
// half-rate rendering: the Y8950 costs about half of the YM2151 core Explorer
// already runs, so each generated sample is one native sample and the I2S stream
// is retuned to 49716 Hz, as the MSX-MUSIC profile does. The Y8950 is mono: the
// sample goes to both channels.
//
// Memory: the chip state, the queue and (at its end) the 8 KB of BIOS work RAM are
// built in the borrowed OPLL table
// arena (shared with the other chip profiles, never used together); the 256 KB
// ADPCM RAM is the top of the PSRAM when it is free (otherwise ADPCM-B reads
// 0xFF and the profile still runs).
// -----------------------------------------------------------------------
#define MSXAUDIO_PORT_ADDR      0xC0u
#define MSXAUDIO_PORT_DATA      0xC1u
#define MSXAUDIO_SAMPLE_RATE    49716u   // Y8950 clock 3.579545 MHz / 72
#define MSXAUDIO_RAM_SIZE       (256u * 1024u)
#define MSXAUDIO_ARENA_SIZE     (128u * 1024u)
#define MSXAUDIO_BIOS_RAM_SIZE  (8u * 1024u)
#define MSXAUDIO_QUEUE_SIZE     2048u
#define MSXAUDIO_QUEUE_MASK     (MSXAUDIO_QUEUE_SIZE - 1u)
#define MSXAUDIO_QUEUE_FULL_SPINS 4096u
#define MSXAUDIO_READ_TIMEOUT_US 20000u
#define MSXAUDIO_APPLY_PER_SAMPLE 32u

typedef struct {
    volatile uint32_t head;          // written by Core 0
    volatile uint32_t tail;          // written by Core 1
    volatile uint32_t read_state;    // 0 idle, 1 requested by Core 0, 2 answered by Core 1
    volatile uint32_t read_offset;
    volatile uint32_t read_result;
    uint16_t queue[MSXAUDIO_QUEUE_SIZE]; // (port offset << 8) | data
} msxaudio_shared_t;

static msxaudio_shared_t *msxaudio_sh;
static struct audio_buffer_pool *msxaudio_audio_pool;
static bool msxaudio_audio_started;
static bool msxaudio_ready;
static bool msxaudio_core1_owns_io;  // Core 1 owns the I/O FIFOs and the chip: no queue, no hand-off
static uint8_t *msxaudio_bios_ram;   // two 4 KB work RAM blocks (0x3000/0x7000 and 0xB000/0xF000), in the arena
static const uint8_t *msxaudio_bios_rom; // hidden 48 KB BIOS in flash; image offset == Z80 address
static uint8_t msxaudio_subslot_reg;     // game-ROM loop only: the sunrise/C2 loops keep their own

static void __attribute__((noinline)) msxaudio_queue_write(uint8_t offset, uint8_t data)
{
    if (msxaudio_core1_owns_io)
    {
        Y8950_Write(offset, data);
        return;
    }

    uint32_t head = msxaudio_sh->head;
    uint32_t next = (head + 1u) & MSXAUDIO_QUEUE_MASK;
    uint32_t spins = 0;
    while (next == msxaudio_sh->tail)
    {
        if (++spins > MSXAUDIO_QUEUE_FULL_SPINS)
            return; // Core 1 is not draining: drop rather than stall the bus
        tight_loop_contents();
    }
    msxaudio_sh->queue[head] = (uint16_t)(((uint16_t)offset << 8) | data);
    __dmb();
    msxaudio_sh->head = next;
}

static uint8_t __attribute__((noinline)) msxaudio_chip_read(uint8_t offset)
{
    if (msxaudio_core1_owns_io)
        return Y8950_Read(offset);

    msxaudio_sh->read_offset = offset;
    __dmb();
    msxaudio_sh->read_state = 1u;
    uint32_t start = time_us_32();
    while (msxaudio_sh->read_state != 2u)
    {
        if ((uint32_t)(time_us_32() - start) > MSXAUDIO_READ_TIMEOUT_US)
        {
            msxaudio_sh->read_state = 0u;
            return 0xFFu;
        }
    }
    uint8_t result = (uint8_t)msxaudio_sh->read_result;
    msxaudio_sh->read_state = 0u;
    return result;
}

static bool msxaudio_handle_io_write(uint8_t port, uint8_t data)
{
    if (!msxaudio_ready || (port != MSXAUDIO_PORT_ADDR && port != MSXAUDIO_PORT_DATA))
        return false;
    msxaudio_queue_write((uint8_t)(port & 1u), data);
    return true;
}

static bool msxaudio_handle_io_read(uint8_t port, uint8_t *data)
{
    if (!msxaudio_ready || (port != MSXAUDIO_PORT_ADDR && port != MSXAUDIO_PORT_DATA))
        return false;
    *data = msxaudio_chip_read((uint8_t)(port & 1u));
    return true;
}

// Apply the I/O writes captured so far and answer the reads waiting on /WAIT.
// The write drain has its own address variable: the read address must survive it.
static void __attribute__((noinline)) msxaudio_service_io(void)
{
    uint16_t write_addr;
    uint16_t read_addr;
    uint8_t io_data;

    while (pio_try_get_io_write(&write_addr, &io_data))
        (void)msxaudio_handle_io_write((uint8_t)write_addr, io_data);

    while (pio_try_get_io_read(&read_addr))
    {
        // Every write issued before this read is already captured: apply it
        // first so OUT-then-IN stays coherent.
        while (pio_try_get_io_write(&write_addr, &io_data))
            (void)msxaudio_handle_io_write((uint8_t)write_addr, io_data);

        uint8_t data = 0xFFu;
        bool respond = msxaudio_handle_io_read((uint8_t)read_addr, &data);
        io_read_respond(respond, data);
    }
}

static void __attribute__((noinline)) msxaudio_core1_apply_writes(uint32_t budget)
{
    uint32_t tail = msxaudio_sh->tail;
    while (budget-- != 0u && tail != msxaudio_sh->head)
    {
        uint16_t entry = msxaudio_sh->queue[tail];
        Y8950_Write(entry >> 8, (uint8_t)entry);
        tail = (tail + 1u) & MSXAUDIO_QUEUE_MASK;
        msxaudio_sh->tail = tail;
    }
}

// What Core 1 does between two samples: apply queued writes and answer a read
// request from Core 0, or, where Core 1 owns the I/O FIFOs, serve the bus.
static void __attribute__((noinline)) msxaudio_core1_service(void)
{
    if (msxaudio_core1_owns_io)
    {
        msxaudio_service_io();
        return;
    }

    msxaudio_core1_apply_writes(MSXAUDIO_APPLY_PER_SAMPLE);
    if (msxaudio_sh->read_state == 1u)
    {
        msxaudio_core1_apply_writes(MSXAUDIO_QUEUE_SIZE);
        msxaudio_sh->read_result = Y8950_Read(msxaudio_sh->read_offset);
        __dmb();
        msxaudio_sh->read_state = 2u;
    }
}

// Renders one 49716 Hz output buffer. Called in a loop by the dedicated Core 1
// and from the shared storage/audio Core 1 of the SYSTEM loops. I/O is serviced
// first, and between samples, even when no buffer is free: /WAIT is held on
// every I/O read until it is answered.
static void msxaudio_audio_service_buffer(void)
{
    if (!msxaudio_ready)
        return;

    msxaudio_core1_service();

    if (!msxaudio_audio_started || !msxaudio_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(msxaudio_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (uint32_t frame = 0; frame < SCC_AUDIO_BUFFER_SAMPLES; frame++)
    {
        msxaudio_core1_service();

        int16_t sample = apply_audio_volume(Y8950_Clock());
        samples[frame * 2] = sample;
        samples[frame * 2 + 1] = sample;
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(msxaudio_audio_pool, buffer);
}

// Like the OPM core, the synthesis runs from flash (XIP) on Core 1.
static void __attribute__((noinline)) core1_msxaudio_audio(void)
{
    while (true)
    {
        msxaudio_audio_service_buffer();
        tight_loop_contents();
    }
}

static void msxaudio_audio_init(void)
{
    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        // pico_audio_i2s retunes the PIO from the pool's format on the next
        // take/give, so writing the rate in place is enough (see
        // msx_music_audio_init(), which does the same with 49716 Hz).
        ((audio_format_t *)handoff_pool->format)->sample_freq = MSXAUDIO_SAMPLE_RATE;
        msxaudio_audio_pool = handoff_pool;
        msxaudio_audio_started = true;
        return;
    }

    static audio_format_t msxaudio_audio_format = {
        .sample_freq = MSXAUDIO_SAMPLE_RATE,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };
    static struct audio_buffer_format msxaudio_producer_format = {
        .format = &msxaudio_audio_format,
        .sample_stride = 4,
    };

    msxaudio_audio_pool = audio_new_producer_pool(&msxaudio_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        msxaudio_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config msxaudio_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    msxaudio_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&msxaudio_audio_format, &msxaudio_i2s_config);
    audio_i2s_connect(msxaudio_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    msxaudio_audio_started = true;
}

// The Philips NMS-1205 BIOS subslot ("Normal0000" mapping): the 48 KB BIOS sits at
// its own address in the 64 KB slot, with work RAM in the 0x3000 and 0xB000
// blocks (mirrored 0x4000 higher) and 0xC000-0xEFFF unmapped.
static bool __no_inline_not_in_flash_func(msxaudio_bios_read)(uint16_t addr, uint8_t *data)
{
    if (!msxaudio_bios_ram) // the chip could not be built: the subslot stays empty
        return false;
    switch (addr >> 12)
    {
    case 0x3:
    case 0x7:
        *data = msxaudio_bios_ram[addr & 0x0FFFu];
        return true;
    case 0xB:
    case 0xF:
        *data = msxaudio_bios_ram[0x1000u + (addr & 0x0FFFu)];
        return true;
    case 0xC:
    case 0xD:
    case 0xE:
        return false;
    default:
        *data = msxaudio_bios_rom[addr];
        return true;
    }
}

static void __no_inline_not_in_flash_func(msxaudio_bios_write)(uint16_t addr, uint8_t data)
{
    if (!msxaudio_bios_ram)
        return;
    switch (addr >> 12)
    {
    case 0x3:
    case 0x7:
        msxaudio_bios_ram[addr & 0x0FFFu] = data;
        break;
    case 0xB:
    case 0xF:
        msxaudio_bios_ram[0x1000u + (addr & 0x0FFFu)] = data;
        break;
    }
}

static void __no_inline_not_in_flash_func(bios_slot_write)(uint16_t addr, uint8_t data)
{
    if (ctrl_audio_selection == AUDIO_PROFILE_AUTO)
        auto_memory_write(addr, data);
    else if (msxaudio_bios_slot)
        msxaudio_bios_write(addr, data);
    else
        sfg_write(addr, data);
}

static bool __no_inline_not_in_flash_func(bios_slot_read)(const uint8_t *sfg_bios_base, uint16_t addr, uint8_t *data)
{
    if (ctrl_audio_selection == AUDIO_PROFILE_AUTO)
        return auto_memory_read(addr, data);
    if (msxaudio_bios_slot)
        return msxaudio_bios_read(addr, data);
    return sfg_read(sfg_bios_base, addr, data);
}

// The 256 KB ADPCM-B RAM is the top of the PSRAM when nothing allocated so far
// reaches into it; NULL (ADPCM-B reads 0xFF, FM still works) otherwise. Also used
// by the MSX-STEREO profile.
static uint8_t *msxaudio_reserve_adpcm_ram(void)
{
    if (!psram_bring_up_once())
        return NULL;
    const uint32_t ram_offset = PSRAM_TOTAL_SIZE - MSXAUDIO_RAM_SIZE;
    if (psram_mgr.next_free > ram_offset)
        return NULL;
    psram_mgr.reserved_top = MSXAUDIO_RAM_SIZE; // nothing allocated later may overlap it
    return (uint8_t *)(PSRAM_BASE_ADDR + ram_offset);
}

// Builds the chip and attaches the ADPCM RAM. Returns false when the arena is
// too small, in which case the entry runs without MSX-AUDIO.
static bool msxaudio_prepare(void)
{
    uint8_t *ram = msxaudio_reserve_adpcm_ram();

    uint8_t *arena = OPLL_borrow_table_memory(MSXAUDIO_ARENA_SIZE);
    if (!arena)
        return false;
    uintptr_t chip_at = ((uintptr_t)arena + 15u) & ~(uintptr_t)15u;
    uintptr_t shared_at = (chip_at + Y8950_StateSize() + 15u) & ~(uintptr_t)15u;
    // The BIOS work RAM takes the end of the arena.
    uintptr_t bios_ram_at = (uintptr_t)arena + MSXAUDIO_ARENA_SIZE - MSXAUDIO_BIOS_RAM_SIZE;
    if (shared_at + sizeof(msxaudio_shared_t) > (uintptr_t)arena + FM_ARENA_CHIP_LIMIT)
        return false;
    if (!Y8950_Attach((void *)chip_at, Y8950_StateSize()))
        return false;
    msxaudio_sh = (msxaudio_shared_t *)shared_at;
    memset(msxaudio_sh, 0, sizeof(*msxaudio_sh));
    msxaudio_bios_ram = (uint8_t *)bios_ram_at;
    memset(msxaudio_bios_ram, 0, MSXAUDIO_BIOS_RAM_SIZE);
    msxaudio_bios_rom = flash_rom + MSXAUDIO_BIOS_FLASH_OFFSET;

    gpio_init(PIN_INT);
    gpio_put(PIN_INT, 0);
    gpio_set_dir(PIN_INT, GPIO_IN);
    Y8950_SetIrqCallback(opl4_int_line_drive);

    Y8950_Reset(ram, ram ? MSXAUDIO_RAM_SIZE : 0u);
    return true;
}

// Prepares the chip, brings up the wait-reads I/O responder and the audio
// output, and marks the profile ready. Returns false (profile off, bus
// untouched) when the chip cannot be built.
static bool msxaudio_start(bool core1_owns_io)
{
    msxaudio_ready = false;
    if (!msxaudio_prepare())
        return false;

    msxaudio_core1_owns_io = core1_owns_io;
    msxaudio_audio_init();
    // The wait-reads responder holds /WAIT on every I/O read until the Pico
    // answers it, so it is only installed once the chip is ready to answer.
    msx_pio_io_bus_init();
    __dmb();
    msxaudio_ready = true;
    return true;
}
