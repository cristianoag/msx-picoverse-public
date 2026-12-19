// AUTO uses the expanded game or Sunrise loop. Core 0 owns the bus in both.
// Keep probes independent. Address selects and reads never steal playback.
// The three FM engines have distinct queues in 32 KiB slices of the OPLL
// arena. Only the selected engine is clocked, at a fixed 44.1 kHz I2S rate.
typedef enum {
    AUTO_IDLE, AUTO_OPL4, AUTO_OPNA, AUTO_MSX_FM, AUTO_SFG, AUTO_SCC, AUTO_AY, AUTO_SN
} auto_chip_t;

typedef struct {
    volatile auto_chip_t selected;
    sn76489_t sn;
    sn76489_bus_t bus;
    uint32_t phase;
    bool opl4_irq, y8950_irq, second_frame;
    uint8_t fm_control;
} auto_state_t;

_Static_assert(3u * FM_ARENA_CHIP_LIMIT + sizeof(auto_state_t) <= OPL4_ARENA_SIZE,
               "AUTO state exceeds the borrowed OPLL table");
_Static_assert(MAKOTO_ADPCM_RAM_SIZE == MSXAUDIO_RAM_SIZE, "AUTO ADPCM bank size mismatch");
static auto_state_t *auto_state;

static void auto_update_irq(void)
{
    auto_chip_t chip = auto_state->selected;
    opl4_int_line_drive((chip == AUTO_OPL4 && auto_state->opl4_irq) ||
                        (chip == AUTO_MSX_FM && auto_state->y8950_irq));
}

static void auto_opl4_irq(bool asserted)
{
    auto_state->opl4_irq = asserted;
    auto_update_irq();
}

static void auto_y8950_irq(bool asserted)
{
    auto_state->y8950_irq = asserted;
    auto_update_irq();
}

static void auto_audio_init(void)
{
    // The last slice also leaves room for alignment padding.
    uint8_t *arena = OPLL_borrow_table_memory(OPL4_ARENA_SIZE);
    if (!arena)
        panic("AUTO: OPLL table unavailable");
    auto_state = (auto_state_t *)(arena + 3u * FM_ARENA_CHIP_LIMIT);
    memset(auto_state, 0, sizeof(*auto_state));
    sn76489_reset(&auto_state->sn);
    dual_psg_core1_services_io = false;
    dual_psg_init();
    ym2151_init(YM2151_SFG05);
    scc_audio_init_for_type(SCC_ENHANCED);

    msxaudio_core1_owns_io = false;
    msxstereo_ready = msxstereo_prepare();
    makoto_init(false);
    opl4_core1_owns_io = false;
    opl4_ready = opl4_prepare();
    if (opl4_ready)
        opl4_set_irq_line_callback(auto_opl4_irq);
    if (msxstereo_ready)
        Y8950_SetIrqCallback(auto_y8950_irq);
    opl4_audio_init();
    __dmb();
}

static bool auto_audio_write(uint8_t port, uint8_t data)
{
    if (opl4_handle_io_write(port, data))
    {
        if (port & 1u)
            auto_state->selected = AUTO_OPL4;
    }
    else if (msxstereo_handle_io_write(port, data))
    {
        if (port & 1u)
            auto_state->selected = AUTO_MSX_FM;
    }
    else if (makoto_handle_io_write(port, data))
    {
        if (port & 1u)
            auto_state->selected = AUTO_OPNA;
    }
    else if (dual_psg_handle_io_write(port, data))
    {
        if (port == PSG_PORT_DATA)
            auto_state->selected = AUTO_AY;
    }
    else if (port == 0x48u || port == 0x49u)
    {
        dual_psg_write_ring_push(port, data);
        auto_state->selected = AUTO_SN;
    }
    else if (port == 0x89u)
        sn76489_franky_write(&auto_state->bus, port);
    else
        return false;
    return true;
}

static bool auto_audio_read(uint8_t port, uint8_t *data)
{
    return opl4_handle_io_read(port, data) ||
           msxstereo_handle_io_read(port, data) ||
           makoto_handle_io_read(port, data) ||
           ((port == 0x48u || port == 0x49u || port == 0x89u) &&
            sn76489_franky_read(&auto_state->bus, port, time_us_64(), data));
}

static void auto_scc_write(uint16_t addr, uint8_t data)
{
    SCC_write(&scc_instance, addr, data);
    if (scc_instance.active && addr >= scc_instance.base_adr + 0x800u &&
        addr <= scc_instance.base_adr + 0x8ffu)
        auto_state->selected = AUTO_SCC;
}

// Only registers are decoded. In particular no AB header or SFG BIOS is
// returned. The SFG-01 and SFG-05 use the same OPM register interface.
static void auto_memory_write(uint16_t addr, uint8_t data)
{
    // FM-PAC uses the page-one aliases of the SFG IRQ/MIDI registers.
    // Keep the SFG auxiliaries at their native addresses in page zero.
    if (addr == 0x7ff4u || addr == 0x7ff5u)
        auto_audio_write(addr == 0x7ff4u ? MSX_MUSIC_PORT_REG : MSX_MUSIC_PORT_DATA, data);
    else if (addr == 0x7ff6u)
        auto_state->fm_control = data;
    else if ((addr & 0x3fffu) >= 0x3ff0u && (addr & 0x3fffu) <= 0x3ff6u)
    {
        sfg_write(addr, data);
        if ((addr & 0x3fffu) == 0x3ff1u)
            auto_state->selected = AUTO_SFG;
    }
    else
        auto_scc_write(addr, data);
}

static bool auto_memory_read(uint16_t addr, uint8_t *data)
{
    if (addr == 0x7ff6u)
    {
        *data = auto_state->fm_control;
        return true;
    }
    if (addr == 0x7ff4u || addr == 0x7ff5u)
        return false;
    return sfg_read(NULL, addr, data) || external_scc_read(addr, data);
}

static void auto_service_io(void)
{
    uint16_t rd, wr;
    uint8_t data;
    while (pio_try_get_io_write(&wr, &data))
        auto_audio_write((uint8_t)wr, data);
    while (pio_try_get_io_read(&rd))
    {
        while (pio_try_get_io_write(&wr, &data))
            auto_audio_write((uint8_t)wr, data);
        data = 0xffu;
        bool respond = auto_audio_read((uint8_t)rd, &data);
        io_read_respond(respond, data);
    }
}

// Drain even the inactive chips, including pending status/data reads that
// have the Z80 held on /WAIT. Only Core 1 touches the synthesis engines.
static void auto_drain(void)
{
    if (opl4_ready && (opl4_sh->head != opl4_sh->tail || opl4_sh->read_state == 1u))
        opl4_core1_service();
    if (msxstereo_ready && (msxaudio_sh->head != msxaudio_sh->tail || msxaudio_sh->read_state == 1u))
        msxstereo_core1_service();
    if (makoto_ready && makoto_sh->head != makoto_sh->tail)
        makoto_core1_apply_writes(MAKOTO_APPLY_PER_SAMPLE);
    while (dual_psg_write_ring_tail != dual_psg_write_ring_head)
    {
        __dmb();
        uint32_t tail = dual_psg_write_ring_tail;
        uint16_t entry = dual_psg_write_ring[tail];
        if ((entry >> 8) == PSG_PORT_REG || (entry >> 8) == PSG_PORT_DATA)
            PSG_writeIO(&psg_instance, entry >> 8, (uint8_t)entry);
        else
            sn76489_write(&auto_state->sn, (uint8_t)entry);
        dual_psg_write_ring_tail = (tail + 1u) & DUAL_PSG_WRITE_RING_MASK;
    }
}

static void auto_audio_service(void)
{
    auto_drain();
    if (!opl4_audio_started || !opl4_audio_pool)
        return;
    struct audio_buffer *buffer = take_audio_buffer(opl4_audio_pool, false);
    if (!buffer)
        return;
    int16_t *samples = (int16_t *)buffer->buffer->bytes;
    auto_chip_t previous = AUTO_IDLE;
    auto_update_irq();
    for (unsigned i = 0; i < SCC_AUDIO_BUFFER_SAMPLES; ++i)
    {
        auto_drain();
        auto_chip_t chip = auto_state->selected;
        if (chip != previous)
        {
            auto_update_irq();
            previous = chip;
        }
        int32_t out[2] = {0, 0};
        switch (chip)
        {
        case AUTO_OPL4:
            // A switch can occur on the last frame. Emit exactly one
            // frame each time and retain the other half across buffers.
            if (auto_state->second_frame)
            {
                out[0] = opl4_prev_out[0];
                out[1] = opl4_prev_out[1];
            }
            else
            {
                OPL4_Clock(&opl4_instance, out);
                for (unsigned ch = 0; ch < 2; ++ch)
                {
                    int32_t next = out[ch];
                    out[ch] = (opl4_prev_out[ch] + next) >> 1;
                    opl4_prev_out[ch] = next;
                }
            }
            auto_state->second_frame = !auto_state->second_frame;
            break;
        case AUTO_OPNA:
            OPNA_Clock(out);
            makoto_sh->status = OPNA_Read(2u);
            break;
        case AUTO_MSX_FM:
            // Advance the pair at their native clock, including during
            // mixed YM2413/Y8950 playback, without retuning the DMA pool.
            auto_state->phase += MSXSTEREO_SAMPLE_RATE;
            while (auto_state->phase >= PSG_SAMPLE_RATE)
            {
                out[0] = YMFM2413_Clock();
                out[1] = Y8950_Clock();
                auto_state->phase -= PSG_SAMPLE_RATE;
            }
            out[0] = out[1] = clamp_i16(out[0] + out[1]);
            break;
        case AUTO_SFG:
            ym2151_calc_stereo_sample(samples, i);
            continue;
        case AUTO_SCC:
            out[0] = out[1] = scc_apply_gain(SCC_calc(&scc_instance));
            break;
        case AUTO_AY:
            out[0] = out[1] = PSG_calc(&psg_instance) * (1 << PSG_VOLUME_SHIFT);
            break;
        case AUTO_SN:
            out[0] = out[1] = sn76489_sample(&auto_state->sn);
            break;
        default:
            break;
        }
        samples[2*i] = apply_audio_volume(out[0]);
        samples[2*i + 1] = apply_audio_volume(out[1]);
    }
    buffer->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
    give_audio_buffer(opl4_audio_pool, buffer);
}

static void core1_auto_audio(void)
{
    while (true)
        auto_audio_service();
}
