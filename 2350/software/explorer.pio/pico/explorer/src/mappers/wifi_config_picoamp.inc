// WiFi config and PicoAmp loaders
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

void __no_inline_not_in_flash_func(loadrom_wifi_config_setup)(uint32_t offset)
{
    const uint8_t *wifi_rom_base = flash_rom + offset;
    bool return_requested = false;

    gpio_init(PIN_WAIT);
    gpio_set_dir(PIN_WAIT, GPIO_OUT);
    gpio_put(PIN_WAIT, 0);

    wifi_uart_init_once();
    wifi_f2_state = WIFI_F2_FORCE_SETUP;
    msx_pio_bus_init();

    while (true)
    {
        wifi_service();

        uint16_t waddr;
        uint8_t wdata;
        while (pio_try_get_write(&waddr, &wdata))
        {
            (void)wifi_handle_mem_write(waddr, wdata);
        }

        if (wifi_f2_state == WIFI_CONFIG_RETURN_MENU)
            return_requested = true;

        if (pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
        {
            if (return_requested &&
                !gpio_get(PIN_RD) &&
                ((gpio_get_all() & 0xFFFFu) == 0x0000u))
            {
                return;
            }
            tight_loop_contents();
            continue;
        }

        uint16_t addr = (uint16_t)pio_sm_get_blocking(msx_bus.pio, msx_bus.sm_read);

        while (pio_try_get_write(&waddr, &wdata))
        {
            (void)wifi_handle_mem_write(waddr, wdata);
        }

        if (wifi_f2_state == WIFI_CONFIG_RETURN_MENU)
            return_requested = true;

        if (return_requested && addr == 0x0000u)
        {
            pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(false, 0xFFu));
            return;
        }

        bool in_window = (addr >= 0x4000u && addr <= 0x7FFFu) ||
                         (addr >= WIFI_MEM_F2_ADDR && addr <= WIFI_MEM_DATA_ADDR);
        uint8_t data = wifi_handle_mem_read(wifi_rom_base, WIFI_CONFIG_ROM_SIZE, addr);

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}


static void loadrom_picoamp(uint32_t offset, bool wifi)
{
    msx_pio_bus_init();
    picoamp_bootstrap(msx_bus.pio, msx_bus.sm_read, msx_bus.sm_write);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_read, false);
    pio_sm_set_enabled(msx_bus.pio, msx_bus.sm_write, false);
    hold_msx_wait();

    if (!psram_bring_up_once())
        panic("PicoAmp: PSRAM unavailable");
    if (wifi_uart_ready)
    {
        uart_set_irq_enables(WIFI_UART_INSTANCE, false, false);
        irq_set_enabled(UART1_IRQ, false);
        irq_remove_handler(UART1_IRQ, wifi_uart_rx_irq);
    }
    if (!picoamp_prepare(flash_rom + offset, active_rom_size,
                         records, sizeof(records), sd_rom_region.ptr, sd_rom_region.size,
                         rom_audio_handoff_pool, wifi, ctrl_audio_volume))
        panic("PicoAmp: engine setup failed");
    rom_audio_handoff_pool = NULL;
    // The ROM copy lives in the PicoAmp workspace; patch its INIT like any other
    // cached cartridge image. The frequency option is never offered here.
    vdp_freq_launch = VDP_FREQ_DEFAULT;
    cpu_mode_launch = ctrl_cpu_mode;
    apply_boot_patches(sd_rom_region.ptr, PICOAMP_ROM_SIZE);
    msx_pio_bus_init();
    picoamp_run(msx_bus.pio, msx_bus.sm_read, msx_bus.sm_write,
                &boot_patch_trigger_rel, boot_patch_restore);
}
