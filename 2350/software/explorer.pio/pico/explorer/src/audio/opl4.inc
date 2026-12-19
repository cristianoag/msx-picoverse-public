// OPL4 / MoonSound audio
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// OPL4 / MoonSound (YMF278B) audio profile, rendered at 22.05 kHz.
//
// The cartridge keeps serving the selected game ROM through the normal mapper
// code (external_scc_game_*) and additionally answers the MoonSound I/O ports:
//   0xC4/0xC5 FM register select / data, 0xC6/0xC7 FM bank 2,
//   0x7E/0x7F wave register select / data.
// Besides game ROMs it runs next to the Sunrise Nextor SYSTEM entries and .DSK
// images, which start it through system_audio_init_for_sunrise() (the same
// hook as the Makoto). Carnivore2 and MegaRAM entries are not served: their
// mapper/C2/MegaRAM regions would leave no room for the 2 MB sample RAM.
//
// The YMF278B (ymfm) lives on Core 1, which is the only core that touches it.
// Where Core 0 owns the MSX I/O FIFOs (game ROMs and the mapper-style loops) it
// never takes a lock that could stall a ROM read:
//   - host writes are queued by Core 0 and applied by Core 1 before each sample;
//   - the host memory window (wave register 0x06) reads/writes the 2 MB wave ROM
//     and the 2 MB PSRAM sample RAM directly on Core 0;
//   - reads that need the chip (FM status, wave registers) are handed to Core 1
//     after it has applied every earlier write, while /WAIT holds the Z80.
// Where Core 1 owns the FIFOs (the plain Nextor loops, which share it with the
// storage backend) it applies writes and answers reads directly.
// The chip renders 22.05 kHz (OPL4_OUTPUT_STEP=2 in CMakeLists.txt, each sample
// covers two native periods); Core 1 linearly interpolates it to the 44.1 kHz
// I2S stream so the pool handed over by the menu can be reused unchanged.
//
// Memory: the ~17 KB chip state and the queue are built in the borrowed OPLL
// table arena (the profile never creates an OPLL), the 2 MB sample RAM is the top
// of the PSRAM and the 2 MB YRW801-M wave ROM is the hidden flash payload.
// -----------------------------------------------------------------------
#define OPL4_PORT_FM_REG     0xC4u
#define OPL4_PORT_FM_DATA    0xC5u
#define OPL4_PORT_FM2_REG    0xC6u
#define OPL4_PORT_FM2_DATA   0xC7u
#define OPL4_PORT_PCM_REG    0x7Eu
#define OPL4_PORT_PCM_DATA   0x7Fu
#define OPL4_SAMPLE_RAM_SIZE (2u * 1024u * 1024u)
// AUTO keeps Y8950 and OPNA sample memory above the MoonSound bank.
#define AUTO_SAMPLE_RAM_SIZE (OPL4_SAMPLE_RAM_SIZE + 2u * MAKOTO_ADPCM_RAM_SIZE)
#define OPL4_MEMORY_MASK     0x3FFFFFu
#define OPL4_QUEUE_SIZE      2048u
#define OPL4_QUEUE_MASK      (OPL4_QUEUE_SIZE - 1u)
#define OPL4_QUEUE_FULL_SPINS 4096u
#define OPL4_READ_TIMEOUT_US 20000u
#define OPL4_APPLY_PER_SAMPLE 32u
#define OPL4_ARENA_SIZE      (128u * 1024u)

typedef struct {
    volatile uint32_t head;          // written by Core 0
    volatile uint32_t tail;          // written by Core 1
    volatile uint32_t read_state;    // 0 idle, 1 requested by Core 0, 2 answered by Core 1
    volatile uint32_t read_offset;
    volatile uint32_t read_result;
    uint16_t queue[OPL4_QUEUE_SIZE]; // (port offset << 8) | data
    uint8_t fm_regs[2][256];         // FM data readback shadows (Core 0)
} opl4_shared_t;

static opl4_t opl4_instance;
static opl4_shared_t *opl4_sh;
static bool opl4_ready;
static bool opl4_core1_owns_io;  // Core 1 owns the I/O FIFOs and the chip: no queue, no hand-off
static const uint8_t *opl4_wave_rom;
static uint8_t *opl4_sample_ram;
static struct audio_buffer_pool *opl4_audio_pool;
static bool opl4_audio_started;
static int32_t opl4_prev_out[2];

// Host-visible state owned by Core 0.
static uint8_t opl4_wave_reg;
static uint8_t opl4_wave_reg02;
static uint8_t opl4_wave_addr_hi;
static uint8_t opl4_wave_addr_mid;
static uint8_t opl4_wave_addr_lo;
static uint32_t opl4_mem_addr;
static uint8_t opl4_fm_reg[2];

static uint8_t opl4_port_offset(uint8_t port)
{
    switch (port)
    {
    case OPL4_PORT_FM_REG:    return 0u;
    case OPL4_PORT_FM_DATA:   return 1u;
    case OPL4_PORT_FM2_REG:   return 2u;
    case OPL4_PORT_FM2_DATA:  return 3u;
    case OPL4_PORT_PCM_REG:   return 4u;
    case OPL4_PORT_PCM_DATA:  return 5u;
    default:                  return 0xFFu;
    }
}

// /INT is open-collector and shared with the other cartridges: assert = drive
// low, release = hi-Z. MoonSound replayers pace their tempo from the FM timer.
static void opl4_int_line_drive(bool asserted)
{
    if (asserted)
    {
        gpio_put(PIN_INT, 0);
        gpio_set_dir(PIN_INT, GPIO_OUT);
    }
    else
    {
        gpio_set_dir(PIN_INT, GPIO_IN);
    }
}

static void opl4_queue_write(uint8_t offset, uint8_t data)
{
    if (opl4_core1_owns_io)
    {
        OPL4_Write(&opl4_instance, offset, data);
        return;
    }

    uint32_t head = opl4_sh->head;
    uint32_t next = (head + 1u) & OPL4_QUEUE_MASK;
    uint32_t spins = 0;
    while (next == opl4_sh->tail)
    {
        if (++spins > OPL4_QUEUE_FULL_SPINS)
            return; // Core 1 is not draining: drop rather than stall the bus
        tight_loop_contents();
    }
    opl4_sh->queue[head] = (uint16_t)(((uint16_t)offset << 8) | data);
    __dmb();
    opl4_sh->head = next;
}

static uint8_t opl4_chip_read(uint8_t offset)
{
    if (opl4_core1_owns_io)
        return OPL4_Read(&opl4_instance, offset);

    opl4_sh->read_offset = offset;
    __dmb();
    opl4_sh->read_state = 1u;
    uint32_t start = time_us_32();
    while (opl4_sh->read_state != 2u)
    {
        if ((uint32_t)(time_us_32() - start) > OPL4_READ_TIMEOUT_US)
        {
            opl4_sh->read_state = 0u;
            return 0xFFu;
        }
    }
    uint8_t result = (uint8_t)opl4_sh->read_result;
    opl4_sh->read_state = 0u;
    return result;
}

// Host memory window: 22-bit pointer over the 4 MB map (0-2 MB wave ROM,
// 2-4 MB sample RAM) with auto-increment.
static bool opl4_mem_access_active(void)
{
    return (opl4_wave_reg02 & 0x01u) != 0u;
}

static uint8_t opl4_mem_read(void)
{
    uint32_t addr = opl4_mem_addr & OPL4_MEMORY_MASK;
    uint8_t data = 0xFFu;
    if (addr < YRW801_ROM_SIZE)
        data = opl4_wave_rom[addr];
    else if (addr - YRW801_ROM_SIZE < OPL4_SAMPLE_RAM_SIZE)
        data = ((volatile uint8_t *)opl4_sample_ram)[addr - YRW801_ROM_SIZE];
    opl4_mem_addr = (addr + 1u) & OPL4_MEMORY_MASK;
    return data;
}

static void opl4_mem_write(uint8_t data)
{
    uint32_t addr = opl4_mem_addr & OPL4_MEMORY_MASK;
    if (addr >= YRW801_ROM_SIZE && addr - YRW801_ROM_SIZE < OPL4_SAMPLE_RAM_SIZE)
        ((volatile uint8_t *)opl4_sample_ram)[addr - YRW801_ROM_SIZE] = data;
    opl4_mem_addr = (addr + 1u) & OPL4_MEMORY_MASK;
}

static void opl4_bus_write(uint8_t offset, uint8_t data)
{
    switch (offset)
    {
    case 0u:
    case 2u:
        opl4_fm_reg[offset >> 1] = data;
        opl4_queue_write(offset, data);
        break;
    case 1u:
    case 3u:
        opl4_sh->fm_regs[offset >> 1][opl4_fm_reg[offset >> 1]] = data;
        opl4_queue_write(offset, data);
        break;
    case 4u:
        opl4_wave_reg = data;
        opl4_queue_write(4u, data);
        break;
    case 5u:
        switch (opl4_wave_reg)
        {
        case 0x02u:
            opl4_wave_reg02 = data & 0x1Fu;
            opl4_queue_write(5u, data);
            break;
        case 0x03u:
            opl4_wave_addr_hi = data & 0x3Fu;
            break;
        case 0x04u:
            opl4_wave_addr_mid = data;
            break;
        case 0x05u:
            opl4_wave_addr_lo = data;
            opl4_mem_addr = (((uint32_t)opl4_wave_addr_hi << 16) | ((uint32_t)opl4_wave_addr_mid << 8) |
                             (uint32_t)opl4_wave_addr_lo) & OPL4_MEMORY_MASK;
            break;
        case 0x06u:
            if (opl4_mem_access_active())
                opl4_mem_write(data);
            else
                opl4_queue_write(5u, data);
            break;
        default:
            opl4_queue_write(5u, data);
            break;
        }
        break;
    default:
        break;
    }
}

static uint8_t opl4_bus_read(uint8_t offset)
{
    switch (offset)
    {
    case 0u:
        return opl4_chip_read(0u);               // status: timer flags and the one-shot chip ID
    case 1u:
        return opl4_sh->fm_regs[0][opl4_fm_reg[0]];
    case 3u:
        return opl4_sh->fm_regs[1][opl4_fm_reg[1]];
    case 5u:
        switch (opl4_wave_reg)
        {
        case 0x03u: return opl4_wave_addr_hi;
        case 0x04u: return opl4_wave_addr_mid;
        case 0x05u: return opl4_wave_addr_lo;
        case 0x06u: return opl4_mem_access_active() ? opl4_mem_read() : 0xFFu;
        default:    return opl4_chip_read(5u);   // device ID and the other wave registers
        }
    default:
        return 0xFFu;
    }
}

static bool opl4_handle_io_write(uint8_t port, uint8_t data)
{
    uint8_t offset = opl4_port_offset(port);
    if (!opl4_ready || offset == 0xFFu)
        return false;
    opl4_bus_write(offset, data);
    return true;
}

static bool opl4_handle_io_read(uint8_t port, uint8_t *data)
{
    uint8_t offset = opl4_port_offset(port);
    if (!opl4_ready || offset == 0xFFu)
        return false;
    *data = opl4_bus_read(offset);
    return true;
}

// Apply the I/O writes captured so far and answer the reads waiting on /WAIT.
// Every other port is released untouched. Kept in flash (the game loop only
// calls it when a capture FIFO has data) to spare the scarce internal SRAM.
static void __attribute__((noinline)) opl4_service_io(void)
{
    uint16_t write_addr;
    uint16_t read_addr;
    uint8_t io_data;

    while (pio_try_get_io_write(&write_addr, &io_data))
        (void)opl4_handle_io_write((uint8_t)write_addr, io_data);

    while (pio_try_get_io_read(&read_addr))
    {
        // The Z80 is sequential, so every write issued before this read has
        // already been captured: apply it first so OUT-then-IN stays coherent.
        // The drain has its own address variable, the read address must survive it.
        while (pio_try_get_io_write(&write_addr, &io_data))
            (void)opl4_handle_io_write((uint8_t)write_addr, io_data);

        uint8_t data = 0xFFu;
        bool respond = opl4_handle_io_read((uint8_t)read_addr, &data);
        io_read_respond(respond, data);
    }
}

static void __attribute__((noinline)) opl4_core1_apply_writes(uint32_t budget)
{
    uint32_t tail = opl4_sh->tail;
    while (budget-- != 0u && tail != opl4_sh->head)
    {
        uint16_t entry = opl4_sh->queue[tail];
        OPL4_Write(&opl4_instance, entry >> 8, (uint8_t)entry);
        tail = (tail + 1u) & OPL4_QUEUE_MASK;
        opl4_sh->tail = tail;
    }
}

// What Core 1 does between two samples: apply queued writes and answer a read
// request from Core 0, or, where Core 1 owns the I/O FIFOs, serve the bus.
static void __attribute__((noinline)) opl4_core1_service(void)
{
    if (opl4_core1_owns_io)
    {
        opl4_service_io();
        return;
    }

    opl4_core1_apply_writes(OPL4_APPLY_PER_SAMPLE);
    if (opl4_sh->read_state == 1u)
    {
        opl4_core1_apply_writes(OPL4_QUEUE_SIZE);
        opl4_sh->read_result = OPL4_Read(&opl4_instance, opl4_sh->read_offset);
        __dmb();
        opl4_sh->read_state = 2u;
    }
}

// Renders at most one 44.1 kHz output buffer (two output frames per chip
// sample). Called in a loop by the dedicated Core 1 and from the shared
// storage/audio Core 1 of the SYSTEM loops. I/O is serviced first, and between
// samples, even when no buffer is free: /WAIT is held on every I/O read until
// it is answered.
static void opl4_audio_service_buffer(void)
{
    if (!opl4_ready)
        return;

    opl4_core1_service();

    if (!opl4_audio_started || !opl4_audio_pool)
        return;

    struct audio_buffer *buffer = take_audio_buffer(opl4_audio_pool, false);
    if (!buffer)
        return;

    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    for (uint32_t frame = 0; frame < SCC_AUDIO_BUFFER_SAMPLES; frame += 2u)
    {
        opl4_core1_service();

        int32_t out[2];
        OPL4_Clock(&opl4_instance, out);
        samples[frame * 2]     = apply_audio_volume((opl4_prev_out[0] + out[0]) >> 1);
        samples[frame * 2 + 1] = apply_audio_volume((opl4_prev_out[1] + out[1]) >> 1);
        samples[frame * 2 + 2] = apply_audio_volume(out[0]);
        samples[frame * 2 + 3] = apply_audio_volume(out[1]);
        opl4_prev_out[0] = out[0];
        opl4_prev_out[1] = out[1];
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(opl4_audio_pool, buffer);
}

// Like the OPM core, the synthesis runs from flash (XIP) on Core 1.
static void __attribute__((noinline)) core1_opl4_audio(void)
{
    while (true)
    {
        opl4_audio_service_buffer();
        tight_loop_contents();
    }
}

static void opl4_audio_init(void)
{
    gpio_init(I2S_MUTE_PIN);
    gpio_set_dir(I2S_MUTE_PIN, GPIO_OUT);
    gpio_put(I2S_MUTE_PIN, 1);

    struct audio_buffer_pool *handoff_pool = claim_rom_audio_handoff_pool();
    if (handoff_pool)
    {
        opl4_audio_pool = handoff_pool;
        opl4_audio_started = true;
        return;
    }

    static audio_format_t opl4_audio_format = {
        .sample_freq = 44100,
        .format = AUDIO_BUFFER_FORMAT_PCM_S16,
        .channel_count = 2,
    };
    static struct audio_buffer_format opl4_producer_format = {
        .format = &opl4_audio_format,
        .sample_stride = 4,
    };

    opl4_audio_pool = audio_new_producer_pool(&opl4_producer_format, 3, SCC_AUDIO_BUFFER_SAMPLES);

    int dma_channel = -1;
    for (int ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            dma_channel = ch;
            break;
        }
    }
    if (dma_channel < 0) {
        opl4_audio_pool = NULL;
        return;
    }

    static struct audio_i2s_config opl4_i2s_config = {
        .data_pin = I2S_DATA_PIN,
        .clock_pin_base = I2S_BCLK_PIN,
        .dma_channel = 0,
        .pio_sm = 2,
    };
    opl4_i2s_config.dma_channel = (uint)dma_channel;

    audio_i2s_setup(&opl4_audio_format, &opl4_i2s_config);
    audio_i2s_connect(opl4_audio_pool);
    audio_i2s_set_enabled(true);
    gpio_put(I2S_MUTE_PIN, 0);
    opl4_audio_started = true;
}

// Builds the chip, wave ROM and sample RAM. Returns false when memory for any
// of them is missing, in which case the game runs without OPL4 audio.
static bool opl4_prepare(void)
{
    if (!psram_bring_up_once())
        return false;
    bool automatic = ctrl_audio_selection == AUDIO_PROFILE_AUTO;
    uint32_t reserve = automatic ? AUTO_SAMPLE_RAM_SIZE : OPL4_SAMPLE_RAM_SIZE;
    const uint32_t sample_ram_offset = PSRAM_TOTAL_SIZE - reserve;
    if (psram_mgr.next_free > sample_ram_offset)
        return false;
    psram_mgr.reserved_top = reserve; // nothing allocated later may overlap it
    opl4_sample_ram = (uint8_t *)(PSRAM_BASE_ADDR + sample_ram_offset);
    opl4_wave_rom = flash_rom + YRW801_FLASH_OFFSET;

    uint8_t *arena = OPLL_borrow_table_memory(OPL4_ARENA_SIZE);
    if (!arena)
        return false;
    if (automatic)
        arena += FM_ARENA_CHIP_LIMIT;
    uintptr_t chip_at = ((uintptr_t)arena + 15u) & ~(uintptr_t)15u;
    uintptr_t shared_at = (chip_at + OPL4_StateSize() + 15u) & ~(uintptr_t)15u;
    if (shared_at + sizeof(opl4_shared_t) > (uintptr_t)arena + FM_ARENA_CHIP_LIMIT)
        return false;
    if (!OPL4_Attach((void *)chip_at, OPL4_StateSize()))
        return false;
    opl4_sh = (opl4_shared_t *)shared_at;
    memset(opl4_sh, 0, sizeof(*opl4_sh));

    gpio_init(PIN_INT);
    gpio_put(PIN_INT, 0);
    gpio_set_dir(PIN_INT, GPIO_IN);
    opl4_set_irq_line_callback(opl4_int_line_drive);

    OPL4_Reset(&opl4_instance, opl4_wave_rom, YRW801_ROM_SIZE, opl4_sample_ram, OPL4_SAMPLE_RAM_SIZE);
    opl4_prev_out[0] = 0;
    opl4_prev_out[1] = 0;
    opl4_wave_reg = opl4_wave_reg02 = 0;
    opl4_wave_addr_hi = opl4_wave_addr_mid = opl4_wave_addr_lo = 0;
    opl4_mem_addr = 0;
    opl4_fm_reg[0] = opl4_fm_reg[1] = 0;
    return true;
}

// Prepares the chip, brings up the wait-reads I/O responder and the audio
// output, and marks the profile ready. Returns false (profile off, bus
// untouched) when memory for the chip or the sample RAM is missing.
static bool opl4_start(bool core1_owns_io)
{
    opl4_ready = false;
    if (!opl4_prepare())
        return false;

    opl4_core1_owns_io = core1_owns_io;
    opl4_audio_init();
    // The wait-reads responder holds /WAIT on every I/O read until the Pico
    // answers it, so it is only installed once the chip is ready to answer.
    msx_pio_io_bus_init();
    __dmb();
    opl4_ready = true;
    return true;
}
