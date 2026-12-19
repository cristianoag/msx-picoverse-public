// ESP-01 UART bridge (MSX Sunrise WiFi UART emulation)
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static uint8_t wifi_rx_fifo[WIFI_RX_FIFO_SIZE];
static volatile uint16_t wifi_rx_head = 0u;
static volatile uint16_t wifi_rx_tail = 0u;
static volatile uint16_t wifi_rx_count = 0u;
static uint8_t wifi_tx_fifo[WIFI_TX_FIFO_SIZE];
static uint16_t wifi_tx_head = 0u;
static uint16_t wifi_tx_tail = 0u;
static uint16_t wifi_tx_count = 0u;
static uint8_t wifi_f2_state = 0xFFu;
static bool wifi_uart_ready = false;
static uint32_t wifi_uart_baud = WIFI_UART_DEFAULT_BAUD;
static uint32_t wifi_tx_busy_deadline_us = 0u;
static bool wifi_rx_underrun = false;
static volatile bool wifi_rx_overflow = false;

static void debug_trace(const char *fmt, ...)
{
#if EXPLORER_USB_STDIO_DEBUG
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    printf("\r\n");
    fflush(stdout);
#else
    (void)fmt;
#endif
}

static inline void __not_in_flash_func(wifi_reset_fifo)(void)
{
    uint32_t irq_state = save_and_disable_interrupts();
    wifi_rx_head = 0u;
    wifi_rx_tail = 0u;
    wifi_rx_count = 0u;
    wifi_rx_underrun = false;
    wifi_rx_overflow = false;
    restore_interrupts(irq_state);
}

static inline bool __not_in_flash_func(wifi_push_rx_byte_locked)(uint8_t data)
{
    if (wifi_rx_count >= WIFI_RX_FIFO_SIZE) return false;
    wifi_rx_fifo[wifi_rx_head] = data;
    wifi_rx_head = (uint16_t)((wifi_rx_head + 1u) & WIFI_RX_FIFO_MASK);
    ++wifi_rx_count;
    return true;
}

static inline bool __not_in_flash_func(wifi_push_rx_byte)(uint8_t data)
{
    uint32_t irq_state = save_and_disable_interrupts();
    bool pushed = wifi_push_rx_byte_locked(data);
    restore_interrupts(irq_state);
    return pushed;
}

static inline bool __not_in_flash_func(wifi_pop_rx_byte)(uint8_t *data_out)
{
    uint32_t irq_state = save_and_disable_interrupts();
    if (wifi_rx_count == 0u)
    {
        restore_interrupts(irq_state);
        return false;
    }
    *data_out = wifi_rx_fifo[wifi_rx_tail];
    wifi_rx_tail = (uint16_t)((wifi_rx_tail + 1u) & WIFI_RX_FIFO_MASK);
    --wifi_rx_count;
    restore_interrupts(irq_state);
    return true;
}

static inline uint16_t __not_in_flash_func(wifi_rx_count_snapshot)(void)
{
    uint32_t irq_state = save_and_disable_interrupts();
    uint16_t count = wifi_rx_count;
    restore_interrupts(irq_state);
    return count;
}

static inline bool __not_in_flash_func(wifi_hw_tx_busy)(void)
{
    return (uart_get_hw(WIFI_UART_INSTANCE)->fr & UART_UARTFR_BUSY_BITS) != 0u;
}

static inline uint32_t __not_in_flash_func(wifi_uart_frame_time_us)(void)
{
    return (10000000u + (wifi_uart_baud - 1u)) / wifi_uart_baud;
}

// The PL011 latches a sticky overrun flag once the 32-byte RX FIFO fills. It has
// to be cleared or it stays set for the rest of the session, and it is the only
// direct evidence that bytes were lost on the wire rather than in software.
static inline void __not_in_flash_func(wifi_clear_hw_overrun)(void)
{
    if ((uart_get_hw(WIFI_UART_INSTANCE)->rsr & UART_UARTRSR_OE_BITS) != 0u)
    {
        uart_get_hw(WIFI_UART_INSTANCE)->rsr = 0xFu;
        wifi_rx_overflow = true;
    }
}

static inline void __not_in_flash_func(wifi_hw_rx_drain)(void)
{
    uint32_t irq_state = save_and_disable_interrupts();
    while (uart_is_readable(WIFI_UART_INSTANCE))
    {
        (void)uart_getc(WIFI_UART_INSTANCE);
    }
    wifi_clear_hw_overrun();
    wifi_rx_overflow = false;
    restore_interrupts(irq_state);
}

static inline void __not_in_flash_func(wifi_pio_rx_reset)(void)
{
    wifi_hw_rx_drain();
}

static inline bool __not_in_flash_func(wifi_pop_tx_byte)(uint8_t *data_out)
{
    if (wifi_tx_count == 0u) return false;
    *data_out = wifi_tx_fifo[wifi_tx_tail];
    wifi_tx_tail = (uint16_t)((wifi_tx_tail + 1u) & WIFI_TX_FIFO_MASK);
    --wifi_tx_count;
    return true;
}

// Moves as many queued bytes into the hardware FIFO as it will take without
// waiting. Called from the bus-serving loops, so the ring drains continuously
// while the MSX is doing something else.
static inline void __not_in_flash_func(wifi_service_tx)(void)
{
    uint8_t data;
    while (wifi_tx_count != 0u && uart_is_writable(WIFI_UART_INSTANCE))
    {
        (void)wifi_pop_tx_byte(&data);
        uart_get_hw(WIFI_UART_INSTANCE)->dr = data;
        wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();
    }
}

static inline void __not_in_flash_func(wifi_push_tx_byte)(uint8_t data)
{
    // Fast path: nothing queued and the hardware FIFO has room.
    if (wifi_tx_count == 0u && uart_is_writable(WIFI_UART_INSTANCE))
    {
        uart_get_hw(WIFI_UART_INSTANCE)->dr = data;
        wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();
        return;
    }

    wifi_service_tx();

    if (wifi_tx_count >= WIFI_TX_FIFO_SIZE)
    {
        // 1 KB behind the wire already; the only alternative to waiting here is
        // discarding a byte the BIOS believes it sent, which corrupts the
        // UNAPI stream. One byte time is ~11.6 us.
        while (wifi_tx_count >= WIFI_TX_FIFO_SIZE)
            wifi_service_tx();
    }

    wifi_tx_fifo[wifi_tx_head] = data;
    wifi_tx_head = (uint16_t)((wifi_tx_head + 1u) & WIFI_TX_FIFO_MASK);
    ++wifi_tx_count;
    wifi_service_tx();
}

static inline void __not_in_flash_func(wifi_pio_tx_reset)(void)
{
    while (wifi_tx_count != 0u)
        wifi_service_tx();
    while (wifi_hw_tx_busy()) { }
    wifi_tx_busy_deadline_us = 0u;
}

static inline void __not_in_flash_func(wifi_service_rx)(void)
{
    uint16_t budget = WIFI_RX_SERVICE_BUDGET;
    uint32_t irq_state;

    if (!wifi_uart_ready) return;
    irq_state = save_and_disable_interrupts();
    while (budget-- != 0u && uart_is_readable(WIFI_UART_INSTANCE))
    {
        // Keep emptying the hardware FIFO even when the software ring is full.
        // Leaving bytes behind only converts a software drop into a hardware
        // overrun, which also corrupts the byte that follows it.
        if (!wifi_push_rx_byte_locked((uint8_t)uart_getc(WIFI_UART_INSTANCE)))
            wifi_rx_overflow = true;
    }
    wifi_clear_hw_overrun();
    restore_interrupts(irq_state);
}

// Single entry point for the bus-serving loops: keeps both directions moving.
static inline void __not_in_flash_func(wifi_service)(void)
{
    if (!wifi_uart_ready) return;
    wifi_service_rx();
    wifi_service_tx();
}

static void __not_in_flash_func(wifi_uart_rx_irq)(void)
{
    while (uart_is_readable(WIFI_UART_INSTANCE))
    {
        uint8_t data = (uint8_t)uart_getc(WIFI_UART_INSTANCE);
        if (!wifi_push_rx_byte_locked(data))
            wifi_rx_overflow = true;
    }
    wifi_clear_hw_overrun();
}

// One-shot setup: kept out of line, since GCC's inlining choice for it flips with
// unrelated code added to the unit and each inlined copy costs about 350 bytes of
// the SRAM that the MP3 heap needs.
static void __attribute__((noinline)) __not_in_flash_func(wifi_uart_init_once)(void)
{
    if (wifi_uart_ready) return;

    (void)uart_init(WIFI_UART_INSTANCE, wifi_uart_baud);
    gpio_set_function(PIN_ESP_UART_TX, GPIO_FUNC_UART_AUX);
    gpio_set_function(PIN_ESP_UART_RX, GPIO_FUNC_UART_AUX);
    uart_set_format(WIFI_UART_INSTANCE, 8, 1, UART_PARITY_NONE);
    uart_set_hw_flow(WIFI_UART_INSTANCE, false, false);
    uart_set_fifo_enabled(WIFI_UART_INSTANCE, true);

    wifi_hw_rx_drain();
    wifi_f2_state = 0xFFu;
    wifi_reset_fifo();
    wifi_tx_head = 0u;
    wifi_tx_tail = 0u;
    wifi_tx_count = 0u;
    wifi_tx_busy_deadline_us = 0u;
    wifi_uart_ready = true;

    int uart_irq = (WIFI_UART_INSTANCE == uart0) ? UART0_IRQ : UART1_IRQ;
    irq_set_exclusive_handler(uart_irq, wifi_uart_rx_irq);
    irq_set_priority(uart_irq, WIFI_UART_IRQ_PRIORITY);
    irq_set_enabled(uart_irq, true);
    uart_set_irq_enables(WIFI_UART_INSTANCE, true, false);
}

static inline void __not_in_flash_func(wifi_handle_cmd_write)(uint8_t cmd)
{
    wifi_uart_init_once();
    if (cmd == 20u)
    {
        wifi_reset_fifo();
        wifi_pio_tx_reset();
        wifi_pio_rx_reset();
    }
}

static inline uint8_t __not_in_flash_func(wifi_status_read)(void)
{
    wifi_uart_init_once();
    wifi_service();
    // SymbOS probes bits 7 and 3 before sending any ESP commands.
    uint8_t status = WIFI_STATUS_QUICK_RX | WIFI_STATUS_FREE_BITS;
    uint16_t rx_count = wifi_rx_count_snapshot();
    if (rx_count != 0u) status |= WIFI_STATUS_RX_READY;
    if (rx_count >= WIFI_RX_FIFO_SIZE) status |= WIFI_STATUS_RX_FULL;
    if (wifi_tx_count != 0u || wifi_hw_tx_busy() || !uart_is_writable(WIFI_UART_INSTANCE) ||
        (int32_t)(time_us_32() - wifi_tx_busy_deadline_us) < 0)
    {
        status |= WIFI_STATUS_TX_BUSY;
    }
    if (wifi_rx_underrun || wifi_rx_overflow)
    {
        status |= WIFI_STATUS_UNDERRUN;
        wifi_rx_underrun = false;
        wifi_rx_overflow = false;
    }
    return status;
}

static inline uint8_t __not_in_flash_func(wifi_data_read)(void)
{
    wifi_uart_init_once();

    uint8_t data;
    wifi_service();
    if (wifi_pop_rx_byte(&data)) return data;

    uint32_t deadline = time_us_32() + WIFI_QUICK_WAIT_US;
    while ((int32_t)(time_us_32() - deadline) < 0)
    {
        wifi_service();
        if (wifi_pop_rx_byte(&data)) return data;
    }

    wifi_rx_underrun = true;
    return 0xFFu;
}

static inline bool __not_in_flash_func(wifi_handle_mem_write)(uint16_t addr, uint8_t data)
{
    if (addr == WIFI_MEM_F2_ADDR) { wifi_f2_state = data; return true; }
    if (addr == WIFI_MEM_CMD_ADDR) { wifi_handle_cmd_write(data); return true; }
    if (addr == WIFI_MEM_DATA_ADDR)
    {
        wifi_uart_init_once();
        wifi_push_tx_byte(data);
        return true;
    }
    return false;
}

static inline uint8_t __not_in_flash_func(wifi_handle_mem_read)(const uint8_t *wifi_rom_base, uint32_t wifi_rom_size, uint16_t addr)
{
    if (addr == WIFI_MEM_F2_ADDR) return wifi_f2_state;
    if (addr == WIFI_MEM_CMD_ADDR) return wifi_data_read();
    if (addr == WIFI_MEM_DATA_ADDR) return wifi_status_read();
    if (addr >= 0x4000u && addr <= 0x7FFFu)
    {
        uint32_t rel = (uint32_t)(addr - 0x4000u);
        if (rel < wifi_rom_size) return wifi_rom_base[rel];
    }
    return 0xFFu;
}
