// Makoto YM2608 audio
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// Makoto YM2608 (OPNA) audio profile.
//
// The cartridge answers the Makoto ports that VGMPlay MSX drives:
//   0x14/0x15 FM1 address/data (registers 0x00-0xFF, SSG included),
//   0x16/0x17 FM2 address/data (registers 0x100-0x1FF, ADPCM-B included),
//   reading 0x16 returns the extended status (bit 7 busy, never set).
// The chip (ymfm, 8 MHz) is touched only by Core 1. Where Core 0 owns the MSX
// I/O FIFOs (game ROMs and the mapper-style loops) it queues the writes and
// reads the status latch Core 1 keeps; where Core 1 owns them (plain Nextor
// loops) it applies them directly. A status read that follows a write which
// changes the ADPCM-B or timer flags waits for the queue to drain, so VGMPlay's
// detection (start ADPCM, read status) sees the result.
// The ADPCM-B sample RAM is the top 256 KB of the PSRAM when it is free; the
// chip state and the queue live in the borrowed OPLL table arena. The internal
// rhythm ROM of a real OPNA is not available, so ADPCM-A is silent.
// -----------------------------------------------------------------------
#define MAKOTO_PORT_FM1_ADDR  0x14u
#define MAKOTO_PORT_FM2_DATA  0x17u
#define MAKOTO_ADPCM_RAM_SIZE (256u * 1024u)
#define MAKOTO_ARENA_SIZE     (128u * 1024u)
// The FM chip profiles keep their chip state and queue in the first 32 KB of the
// borrowed OPLL table arena; the rest is free for an ASCII16-X bank cache.
#define FM_ARENA_CHIP_LIMIT   (32u * 1024u)
#define MAKOTO_QUEUE_SIZE     2048u
#define MAKOTO_QUEUE_MASK     (MAKOTO_QUEUE_SIZE - 1u)
#define MAKOTO_QUEUE_FULL_SPINS 4096u
#define MAKOTO_SYNC_TIMEOUT_US 2000u
#define MAKOTO_APPLY_PER_SAMPLE 32u

typedef struct {
    volatile uint32_t head;          // written by Core 0
    volatile uint32_t tail;          // written by Core 1
    volatile uint32_t status;        // extended status latch, written by Core 1
    uint16_t queue[MAKOTO_QUEUE_SIZE]; // (port offset << 8) | data
} makoto_shared_t;

static makoto_shared_t *makoto_sh;
static bool makoto_ready;
static bool makoto_core1_services_io;
static bool makoto_sync_pending;
static uint8_t makoto_addr_fm1;
static uint8_t makoto_addr_fm2;

static void makoto_init(bool core1_services_io)
{
    makoto_ready = false;

    uint8_t *ram = NULL;
    bool automatic = ctrl_audio_selection == AUDIO_PROFILE_AUTO;
    if (psram_bring_up_once())
    {
        const uint32_t ram_offset = PSRAM_TOTAL_SIZE - MAKOTO_ADPCM_RAM_SIZE * (automatic ? 2u : 1u);
        if (psram_mgr.next_free <= ram_offset)
            ram = (uint8_t *)(PSRAM_BASE_ADDR + ram_offset);
    }

    uint8_t *arena = OPLL_borrow_table_memory(MAKOTO_ARENA_SIZE);
    if (!arena)
        return;
    if (automatic)
        arena += 2u * FM_ARENA_CHIP_LIMIT;
    uintptr_t chip_at = ((uintptr_t)arena + 15u) & ~(uintptr_t)15u;
    uintptr_t shared_at = (chip_at + OPNA_StateSize() + 15u) & ~(uintptr_t)15u;
    if (shared_at + sizeof(makoto_shared_t) > (uintptr_t)arena + FM_ARENA_CHIP_LIMIT)
        return;
    if (!OPNA_Attach((void *)chip_at, OPNA_StateSize()))
        return;
    makoto_sh = (makoto_shared_t *)shared_at;
    memset(makoto_sh, 0, sizeof(*makoto_sh));

    OPNA_Reset(ram, ram ? MAKOTO_ADPCM_RAM_SIZE : 0u);
    makoto_core1_services_io = core1_services_io;
    makoto_sync_pending = false;
    makoto_addr_fm1 = 0;
    makoto_addr_fm2 = 0;
    if (!automatic)
        msx_pio_io_bus_init();
    makoto_ready = true;
}

// Core 1 only.
static void makoto_apply(uint8_t offset, uint8_t data)
{
    OPNA_Write(offset, data);
    makoto_sh->status = OPNA_Read(2u);
}

static void makoto_core1_apply_writes(uint32_t budget)
{
    uint32_t tail = makoto_sh->tail;
    if (tail == makoto_sh->head)
        return;
    while (budget-- != 0u && tail != makoto_sh->head)
    {
        uint16_t entry = makoto_sh->queue[tail];
        OPNA_Write(entry >> 8, (uint8_t)entry);
        tail = (tail + 1u) & MAKOTO_QUEUE_MASK;
    }
    makoto_sh->status = OPNA_Read(2u);
    __dmb();
    makoto_sh->tail = tail;
}

static void makoto_queue_write(uint8_t offset, uint8_t data)
{
    uint32_t head = makoto_sh->head;
    uint32_t next = (head + 1u) & MAKOTO_QUEUE_MASK;
    uint32_t spins = 0;
    while (next == makoto_sh->tail)
    {
        if (++spins > MAKOTO_QUEUE_FULL_SPINS)
            return; // Core 1 is stalled: drop the write rather than the bus
    }
    makoto_sh->queue[head] = (uint16_t)(((uint16_t)offset << 8) | data);
    __dmb();
    makoto_sh->head = next;
}

static bool makoto_handle_io_write(uint8_t port, uint8_t data)
{
    if (!makoto_ready || port < MAKOTO_PORT_FM1_ADDR || port > MAKOTO_PORT_FM2_DATA)
        return false;

    uint8_t offset = (uint8_t)(port - MAKOTO_PORT_FM1_ADDR);
    if (makoto_core1_services_io)
    {
        makoto_apply(offset, data);
        return true;
    }

    switch (offset)
    {
    case 0u: makoto_addr_fm1 = data; break;
    case 2u: makoto_addr_fm2 = data; break;
    case 1u:
        if (makoto_addr_fm1 == 0x27u) // timer control
            makoto_sync_pending = true;
        break;
    default:
        // ADPCM-B control, misc control and flag control change the status.
        if (makoto_addr_fm2 <= 0x01u || makoto_addr_fm2 == 0x10u)
            makoto_sync_pending = true;
        break;
    }
    makoto_queue_write(offset, data);
    return true;
}

static bool makoto_handle_io_read(uint8_t port, uint8_t *data)
{
    // Only the extended status is answered: the plain status port conflicts
    // with other expansions, as VGMPlay's own driver notes.
    if (!makoto_ready || port != (MAKOTO_PORT_FM1_ADDR + 2u))
        return false;

    if (makoto_sync_pending)
    {
        uint32_t start = time_us_32();
        while (makoto_sh->tail != makoto_sh->head)
        {
            if ((uint32_t)(time_us_32() - start) > MAKOTO_SYNC_TIMEOUT_US)
                break;
        }
        if (makoto_sh->tail == makoto_sh->head)
            makoto_sync_pending = false;
    }
    *data = (uint8_t)makoto_sh->status;
    return true;
}

// Core 1 owns the I/O FIFOs (plain Nextor loops).
static void makoto_service_io(void)
{
    uint16_t io_addr;
    uint8_t io_data;
    while (pio_try_get_io_write(&io_addr, &io_data))
        makoto_handle_io_write((uint8_t)io_addr, io_data);

    while (pio_try_get_io_read(&io_addr))
    {
        uint8_t data = 0xFFu;
        bool respond = makoto_handle_io_read((uint8_t)io_addr, &data);
        io_read_respond(respond, data);
    }
}

static void makoto_audio_service_buffer(void)
{
    if (!makoto_ready)
        return;

    // Answer I/O first, even when the audio pool is missing: /WAIT is held
    // on every read until it is.
    if (makoto_core1_services_io)
        makoto_service_io();

    if (!ym2151_audio_started || !ym2151_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(ym2151_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (int i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; i++)
    {
        if (makoto_core1_services_io)
            makoto_service_io();
        else
            makoto_core1_apply_writes(MAKOTO_APPLY_PER_SAMPLE);

        int32_t out[2];
        OPNA_Clock(out);
        makoto_sh->status = OPNA_Read(2u);
        samples[i * 2] = apply_audio_volume(out[0]);
        samples[i * 2 + 1] = apply_audio_volume(out[1]);
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(ym2151_audio_pool, buffer);
}
