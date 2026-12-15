// MSX bus PIO setup and token helpers
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void msx_pio_bus_init(void)
{
    msx_bus.pio = pio0;
    msx_bus.sm_read  = 0;
    msx_bus.sm_write = 1;

    if (!msx_bus_programs_loaded)
    {
        msx_bus.offset_read = pio_add_program(msx_bus.pio, &msx_read_responder_program);
        msx_bus.offset_write = pio_add_program(msx_bus.pio, &msx_write_captor_program);
        msx_bus_programs_loaded = true;
    }
    pio_bus_apply_timing();

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    pio_sm_clear_fifos(msx_bus.pio, msx_bus.sm_read);
    pio_sm_clear_fifos(msx_bus.pio, msx_bus.sm_write);
    pio_sm_restart(msx_bus.pio, msx_bus.sm_read);
    pio_sm_restart(msx_bus.pio, msx_bus.sm_write);

    pio_sm_config cfg_read = msx_read_responder_program_get_default_config(msx_bus.offset_read);
    sm_config_set_in_pins(&cfg_read, PIN_A0);
    sm_config_set_in_shift(&cfg_read, false, false, 16);
    sm_config_set_out_pins(&cfg_read, PIN_D0, 8);
    sm_config_set_out_shift(&cfg_read, true, false, 32);
    sm_config_set_set_pins(&cfg_read, PIN_WAIT, 1);
    sm_config_set_jmp_pin(&cfg_read, PIN_RD);
    sm_config_set_clkdiv(&cfg_read, 1.0f);
    pio_sm_init(msx_bus.pio, msx_bus.sm_read, msx_bus.offset_read, &cfg_read);

    pio_sm_config cfg_write = msx_write_captor_program_get_default_config(msx_bus.offset_write);
    sm_config_set_in_pins(&cfg_write, PIN_A0);
    sm_config_set_in_shift(&cfg_write, false, false, 32);
    sm_config_set_fifo_join(&cfg_write, PIO_FIFO_JOIN_RX);
    sm_config_set_jmp_pin(&cfg_write, PIN_WR);
    sm_config_set_clkdiv(&cfg_write, 1.0f);
    pio_sm_init(msx_bus.pio, msx_bus.sm_write, msx_bus.offset_write, &cfg_write);

    pio_sm_set_pins_with_mask(msx_bus.pio, msx_bus.sm_read, 0u, (1u << PIN_WAIT));
    pio_gpio_init(msx_bus.pio, PIN_WAIT);
    pio_sm_set_consecutive_pindirs(msx_bus.pio, msx_bus.sm_read, PIN_WAIT, 1, false);

    for (uint pin = PIN_D0; pin <= PIN_D7; ++pin)
    {
        pio_gpio_init(msx_bus.pio, pin);
    }

    pio_sm_set_consecutive_pindirs(msx_bus.pio, msx_bus.sm_read, PIN_D0, 8, false);
    pio_sm_set_consecutive_pindirs(msx_bus.pio, msx_bus.sm_write, PIN_D0, 8, false);

    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, true);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, true);
}

static void msx_pio_io_bus_init(void)
{
    // The I/O read responder must live on pio0: D0..D7 are muxed to pio0 (the
    // memory read responder), and only the PIO block a pin is muxed to can
    // drive it. On pio2 its answers never reached the bus, so mapper-port
    // (0xFC-0xFF) and C2 (0xF0-0xF3) readback always came back as 0xFF.
    // Memory and I/O cycles never overlap, so both SMs can share D0..D7.
    // pio0 instruction memory: 13 (mem read) + 6 (mem write) + 13 (I/O read) = 32.
    msx_io_bus.pio_read = pio0;
    msx_io_bus.pio_write = pio2;
    msx_io_bus.sm_io_read  = 2;
    msx_io_bus.sm_io_write = 1;

    bool wait_reads = io_wait_reads_selected();
    if (msx_io_read_program_loaded && msx_io_read_wait_loaded != wait_reads)
    {
        pio_sm_set_enabled(msx_io_bus.pio_read, msx_io_bus.sm_io_read, false);
        pio_remove_program(msx_io_bus.pio_read, msx_io_read_wait_loaded ? &msx_io_read_wait_responder_program
                                                                    : &msx_io_read_responder_program,
                           msx_io_bus.offset_io_read);
        msx_io_read_program_loaded = false;
    }
    if (!msx_io_read_program_loaded)
    {
        const struct pio_program *program = wait_reads ? &msx_io_read_wait_responder_program
                                                     : &msx_io_read_responder_program;
        msx_io_bus.offset_io_read = pio_add_program(msx_io_bus.pio_read, program);
        msx_io_read_wait_loaded = wait_reads;
        msx_io_read_program_loaded = true;
    }
    if (!msx_io_write_program_loaded)
    {
        msx_io_bus.offset_io_write = pio_add_program(msx_io_bus.pio_write, &msx_io_write_captor_program);
        msx_io_write_program_loaded = true;
    }
    pio_bus_apply_timing();

    pio_sm_set_enabled(msx_io_bus.pio_read, msx_io_bus.sm_io_read, false);
    pio_sm_set_enabled(msx_io_bus.pio_write, msx_io_bus.sm_io_write, false);
    pio_sm_clear_fifos(msx_io_bus.pio_read, msx_io_bus.sm_io_read);
    pio_sm_clear_fifos(msx_io_bus.pio_write, msx_io_bus.sm_io_write);
    pio_sm_restart(msx_io_bus.pio_read, msx_io_bus.sm_io_read);
    pio_sm_restart(msx_io_bus.pio_write, msx_io_bus.sm_io_write);

    pio_sm_config cfg_io_read = wait_reads
        ? msx_io_read_wait_responder_program_get_default_config(msx_io_bus.offset_io_read)
        : msx_io_read_responder_program_get_default_config(msx_io_bus.offset_io_read);
    sm_config_set_in_pins(&cfg_io_read, PIN_A0);
    sm_config_set_in_shift(&cfg_io_read, false, false, 16);
    sm_config_set_out_pins(&cfg_io_read, PIN_D0, 8);
    sm_config_set_out_shift(&cfg_io_read, true, false, 32);
    sm_config_set_jmp_pin(&cfg_io_read, PIN_IORQ);
    if (wait_reads)
        sm_config_set_set_pins(&cfg_io_read, PIN_WAIT, 1);
    sm_config_set_clkdiv(&cfg_io_read, 1.0f);
    pio_sm_init(msx_io_bus.pio_read, msx_io_bus.sm_io_read, msx_io_bus.offset_io_read, &cfg_io_read);

    pio_sm_config cfg_io_write = msx_io_write_captor_program_get_default_config(msx_io_bus.offset_io_write);
    sm_config_set_in_pins(&cfg_io_write, PIN_A0);
    sm_config_set_in_shift(&cfg_io_write, false, false, 32);
    sm_config_set_fifo_join(&cfg_io_write, PIO_FIFO_JOIN_RX);
    sm_config_set_jmp_pin(&cfg_io_write, PIN_WR);
    sm_config_set_clkdiv(&cfg_io_write, 1.0f);
    pio_sm_init(msx_io_bus.pio_write, msx_io_bus.sm_io_write, msx_io_bus.offset_io_write, &cfg_io_write);

    for (uint pin = PIN_D0; pin <= PIN_D7; ++pin)
    {
        pio_gpio_init(msx_io_bus.pio_read, pin);
    }
    pio_sm_set_consecutive_pindirs(msx_io_bus.pio_read, msx_io_bus.sm_io_read, PIN_D0, 8, false);

    // /BUSDIR is driven push-pull (released = high), like the Carnivore2 CPLD.
    // Preload the output high before enabling the driver so it never glitches low.
    gpio_init(PIN_BUSSDIR);
    gpio_put(PIN_BUSSDIR, 1);
    gpio_set_dir(PIN_BUSSDIR, GPIO_OUT);

    pio_sm_set_enabled(msx_io_bus.pio_read, msx_io_bus.sm_io_read, true);
    pio_sm_set_enabled(msx_io_bus.pio_write, msx_io_bus.sm_io_write, true);
}

static inline uint8_t __not_in_flash_func(read_rom_byte)(const uint8_t *rom_base, uint32_t rel)
{
    uint8_t value = (rel < rom_cached_size) ? rom_sram[rel] : rom_base[rel];
    // Boot-patch restore. Normally a single compare against a sentinel that no
    // read can match; it only fires on the stub's final byte, once per launch.
    if (rel == boot_patch_trigger_rel) boot_patch_restore();
    return value;
}

static inline uint16_t __not_in_flash_func(pio_build_token)(bool drive, uint8_t data)
{
    uint8_t dir_mask = drive ? 0xFFu : 0x00u;
    return (uint16_t)data | ((uint16_t)dir_mask << 8);
}

static inline bool __not_in_flash_func(pio_try_get_write)(uint16_t *addr_out, uint8_t *data_out)
{
    if (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_write))
        return false;

    uint32_t sample = pio_sm_get(msx_bus.pio, msx_bus.sm_write);
    *addr_out = (uint16_t)(sample & 0xFFFFu);
    *data_out = (uint8_t)((sample >> 16) & 0xFFu);
    return true;
}

static inline bool __not_in_flash_func(pio_try_get_io_write)(uint16_t *addr_out, uint8_t *data_out)
{
    if (pio_sm_is_rx_fifo_empty(msx_io_bus.pio_write, msx_io_bus.sm_io_write))
        return false;

    uint32_t sample = pio_sm_get(msx_io_bus.pio_write, msx_io_bus.sm_io_write);
    *addr_out = (uint16_t)(sample & 0xFFFFu);
    *data_out = (uint8_t)((sample >> 16) & 0xFFu);
    atrace_note_io_write(*addr_out, *data_out);
    return true;
}

static inline bool __not_in_flash_func(pio_try_get_io_read)(uint16_t *addr_out)
{
    if (pio_sm_is_rx_fifo_empty(msx_io_bus.pio_read, msx_io_bus.sm_io_read))
        return false;

    *addr_out = (uint16_t)pio_sm_get(msx_io_bus.pio_read, msx_io_bus.sm_io_read);
    return true;
}

// Answer an I/O read captured by msx_io_read_responder. When we drive the data
// bus, /BUSDIR is pulled low for the rest of the cycle, as the Carnivore2 does
// for its mapper (0xFC-0xFF) and config ports. Machines that buffer the
// cartridge data bus (such as the Philips NMS 8245) otherwise never pass the
// answer to the Z80: the sub-ROM sizes "USER RAM" on the boot logo by reading
// back port 0xFC, so it only saw the internal 128KB mapper.
#define IO_READ_BUSDIR_SPIN_LIMIT 4096u
static inline void __not_in_flash_func(io_read_respond)(bool in_window, uint8_t data)
{
    if (!in_window)
    {
        pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read, pio_build_token(false, data));
        return;
    }

    gpio_put(PIN_BUSSDIR, 0);
    pio_sm_put_blocking(msx_io_bus.pio_read, msx_io_bus.sm_io_read, pio_build_token(true, data));
    // Hold until the I/O cycle ends (/RD or /IORQ high). Nothing else can use
    // the bus meanwhile; the bound only guards against a stuck bus.
    const uint32_t cycle_mask = (1u << PIN_RD) | (1u << PIN_IORQ);
    for (uint32_t spin = 0; spin < IO_READ_BUSDIR_SPIN_LIMIT; ++spin)
    {
        if (sio_hw->gpio_in & cycle_mask)
            break;
    }
    gpio_put(PIN_BUSSDIR, 1);
}
