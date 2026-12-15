// System clock: 210 MHz base, 300 MHz while the OPL4 profile runs
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.
//
// Explorer boots and serves the menu and every ROM at 210 MHz, the clock its MSX
// bus timings were tuned for (running everything at 300 MHz broke the SCC audio on
// some machines). Only the OPL4 profile needs the extra cycles, so it raises the
// clock at launch (explorer_set_clock(true)); nothing lowers it again because the
// launched ROM never returns to the menu. Everything that is derived from the
// system clock has to follow it:
//   - flash XIP (QMI M0) and PSRAM (QMI M1) timings, which keep roughly the same
//     absolute speed (about 100 MHz flash, 75 MHz PSRAM) through their dividers;
//   - the MSX bus PIO delays, which are counted in PIO cycles (clkdiv 1.0);
//   - the I2S PIO divider, which pico_audio_i2s computes from clk_sys.
// The SD SPI and the WiFi UART run from clk_peri (48 MHz USB PLL) and do not move.

#define EXPLORER_CLOCK_BASE_KHZ       210000u
#define EXPLORER_CLOCK_FAST_KHZ       300000u
#define EXPLORER_QMI_M0_BASE_TIMING   0x40000202u
#define EXPLORER_QMI_M0_FAST_TIMING   0x40000203u
#define PIO_MEM_SETTLE_FAST           4u // msx_write_captor `settle` delay: ~16.7 ns at 300 MHz (2 at 210 MHz)
#define PIO_IO_SPACER_FAST            1u // msx_io_read_responder `spacer` delay: ~6.7 ns at 300 MHz (0 at 210 MHz)

// pico_audio_i2s keeps the frequency its PIO divider was computed for here and
// retunes (against the current clk_sys) whenever the pool's frequency differs.
extern struct {
    audio_buffer_t *playing_buffer;
    uint32_t freq;
    uint8_t pio_sm;
    uint8_t dma_channel;
} shared_state;

static bool explorer_clock_fast = false;
static bool psram_qmi_configured = false; // set once psram_init() has programmed QMI M1

static inline __attribute__((always_inline)) uint32_t psram_qmi_timing(bool fast)
{
    // The 64 x CLKDIV-cycle select window must stay under the APS6404 8 us tCEM.
    return (QMI_M0_TIMING_PAGEBREAK_VALUE_1024 << QMI_M0_TIMING_PAGEBREAK_LSB) |
           ((fast ? 1u : 0u) << QMI_M0_TIMING_SELECT_HOLD_LSB) |
           (1u << QMI_M0_TIMING_COOLDOWN_LSB) |
           ((fast ? 3u : 2u) << QMI_M0_TIMING_RXDELAY_LSB) |
           ((fast ? 37u : 26u) << QMI_M0_TIMING_MAX_SELECT_LSB) |
           ((fast ? 7u : 5u) << QMI_M0_TIMING_MIN_DESELECT_LSB) |
           ((fast ? 3u : 2u) << QMI_M0_TIMING_CLKDIV_LSB);
}

// Runs from RAM: it changes the timing of the flash the caller executes from.
static void __no_inline_not_in_flash_func(explorer_qmi_write)(uint32_t m0, uint32_t m1, bool write_m1)
{
    qmi_hw->m[0].timing = m0;
    if (write_m1)
        qmi_hw->m[1].timing = m1;
}

static uint16_t pio_instr_with_delay(uint16_t instr, uint32_t delay)
{
    return (uint16_t)((instr & ~0x1F00u) | (delay << 8));
}

// Retimes the bus programs that are already loaded for the current clock by
// rewriting the delay field of one instruction each. Called after the clock
// changes and after a program is loaded (which always writes the 210 MHz code).
static void pio_bus_apply_timing(void)
{
    if (msx_bus_programs_loaded)
    {
        uint16_t instr = msx_write_captor_program.instructions[msx_write_captor_offset_settle];
        if (explorer_clock_fast)
            instr = pio_instr_with_delay(instr, PIO_MEM_SETTLE_FAST);
        msx_bus.pio->instr_mem[msx_bus.offset_write + msx_write_captor_offset_settle] = instr;
    }
    if (msx_io_read_program_loaded && !msx_io_read_wait_loaded)
    {
        uint16_t instr = msx_io_read_responder_program.instructions[msx_io_read_responder_offset_spacer];
        if (explorer_clock_fast)
            instr = pio_instr_with_delay(instr, PIO_IO_SPACER_FAST);
        msx_io_bus.pio_read->instr_mem[msx_io_bus.offset_io_read + msx_io_read_responder_offset_spacer] = instr;
    }
}

// Switches between the 210 MHz base clock and 300 MHz. Core 1 must be idle (it
// can run from flash) and the MSX must be held in /WAIT. Flash is slowed down
// before the clock goes up and sped up after it comes down, so it never runs
// above its rated speed.
static void explorer_set_clock(bool fast)
{
    if (fast == explorer_clock_fast)
        return;

    uint32_t m0 = fast ? EXPLORER_QMI_M0_FAST_TIMING : EXPLORER_QMI_M0_BASE_TIMING;
    uint32_t m1 = psram_qmi_timing(fast);
    uint32_t irq_state = save_and_disable_interrupts();
    if (fast)
    {
        explorer_qmi_write(m0, m1, psram_qmi_configured);
        set_sys_clock_khz(EXPLORER_CLOCK_FAST_KHZ, true);
    }
    else
    {
        set_sys_clock_khz(EXPLORER_CLOCK_BASE_KHZ, true);
        explorer_qmi_write(m0, m1, psram_qmi_configured);
    }
    restore_interrupts(irq_state);
    explorer_clock_fast = fast;

    pio_bus_apply_timing();
    shared_state.freq = 0; // the I2S PIO divider was computed for the old clock; retune on the next buffer
}
