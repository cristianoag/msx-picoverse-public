// External PSRAM bring-up and allocator
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// External PSRAM (QMI CS1) - hardware init + bump allocator.
// Mirrors the implementation in multirom so the same code paths work
// across the two firmwares. Used for SD-cached ROM storage so that
// rom_sram remains fully available for flash-resident mapper caching.
// -----------------------------------------------------------------------
static inline void __not_in_flash_func(psram_delay_cycles)(uint32_t cycles)
{
    for (volatile uint32_t cycle = 0; cycle < cycles; ++cycle)
    {
        __asm volatile ("nop");
    }
}

static inline void __not_in_flash_func(psram_wait_direct_done)(void)
{
    while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_TXEMPTY_BITS) == 0) { }
    while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) { }
}

static inline void __not_in_flash_func(psram_send_direct_cmd)(uint8_t cmd, bool quad_width)
{
    qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    if (quad_width)
    {
        qmi_hw->direct_tx = QMI_DIRECT_TX_OE_BITS |
                            (QMI_DIRECT_TX_IWIDTH_VALUE_Q << QMI_DIRECT_TX_IWIDTH_LSB) |
                            cmd;
    }
    else
    {
        qmi_hw->direct_tx = cmd;
    }
    psram_wait_direct_done();
    qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    (void)qmi_hw->direct_rx;
}

static bool __no_inline_not_in_flash_func(psram_init)(void)
{
    gpio_set_function(PIN_PSRAM, GPIO_FUNC_XIP_CS1);

    uint32_t irq_state = save_and_disable_interrupts();

    qmi_hw->direct_csr = (30u << QMI_DIRECT_CSR_CLKDIV_LSB) | QMI_DIRECT_CSR_EN_BITS;
    while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0) { }

    // Warm restart path: if PSRAM remained powered it may still be in QPI mode.
    psram_send_direct_cmd(0xF5u, true);
    psram_delay_cycles(128u);

    psram_send_direct_cmd(0x66u, false);
    psram_delay_cycles(128u);
    psram_send_direct_cmd(0x99u, false);
    psram_delay_cycles(50000u);
    psram_send_direct_cmd(0x35u, false);
    psram_delay_cycles(128u);
    // LY68L6400S PSRAM compatibility: Ludovic Avot reported that this chip
    // does not tolerate the optional 0xC0 post-QPI initialization command.
    // psram_send_direct_cmd(0xC0u, false);
    // psram_delay_cycles(128u);

    qmi_hw->direct_csr &= ~(QMI_DIRECT_CSR_ASSERT_CS1N_BITS | QMI_DIRECT_CSR_EN_BITS);

    // PSRAM QMI timing for the system clock (see EXPLORER_SYS_CLOCK_KHZ). The
    // 64 x CLKDIV-cycle select window must stay under the APS6404 8 us tCEM.
    qmi_hw->m[1].timing =
        (QMI_M0_TIMING_PAGEBREAK_VALUE_1024 << QMI_M0_TIMING_PAGEBREAK_LSB) |
        (1u << QMI_M0_TIMING_SELECT_HOLD_LSB) |
        (1u << QMI_M0_TIMING_COOLDOWN_LSB) |
        (EXPLORER_PSRAM_RXDELAY << QMI_M0_TIMING_RXDELAY_LSB) |
        (EXPLORER_PSRAM_MAX_SELECT << QMI_M0_TIMING_MAX_SELECT_LSB) |
        (EXPLORER_PSRAM_MIN_DESELECT << QMI_M0_TIMING_MIN_DESELECT_LSB) |
        (EXPLORER_PSRAM_CLKDIV << QMI_M0_TIMING_CLKDIV_LSB);
    qmi_hw->m[1].rfmt =
        (QMI_M0_RFMT_PREFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_PREFIX_WIDTH_LSB) |
        (QMI_M0_RFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_RFMT_ADDR_WIDTH_LSB) |
        (QMI_M0_RFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_SUFFIX_WIDTH_LSB) |
        (QMI_M0_RFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_RFMT_DUMMY_WIDTH_LSB) |
        (QMI_M0_RFMT_DUMMY_LEN_VALUE_24 << QMI_M0_RFMT_DUMMY_LEN_LSB) |
        (QMI_M0_RFMT_DATA_WIDTH_VALUE_Q << QMI_M0_RFMT_DATA_WIDTH_LSB) |
        (QMI_M0_RFMT_PREFIX_LEN_VALUE_8 << QMI_M0_RFMT_PREFIX_LEN_LSB) |
        (QMI_M0_RFMT_SUFFIX_LEN_VALUE_NONE << QMI_M0_RFMT_SUFFIX_LEN_LSB);
    qmi_hw->m[1].rcmd = (0xEBu << QMI_M0_RCMD_PREFIX_LSB);
    qmi_hw->m[1].wfmt =
        (QMI_M0_WFMT_PREFIX_WIDTH_VALUE_Q << QMI_M0_WFMT_PREFIX_WIDTH_LSB) |
        (QMI_M0_WFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_WFMT_ADDR_WIDTH_LSB) |
        (QMI_M0_WFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_WFMT_SUFFIX_WIDTH_LSB) |
        (QMI_M0_WFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_WFMT_DUMMY_WIDTH_LSB) |
        (QMI_M0_WFMT_DUMMY_LEN_VALUE_NONE << QMI_M0_WFMT_DUMMY_LEN_LSB) |
        (QMI_M0_WFMT_DATA_WIDTH_VALUE_Q << QMI_M0_WFMT_DATA_WIDTH_LSB) |
        (QMI_M0_WFMT_PREFIX_LEN_VALUE_8 << QMI_M0_WFMT_PREFIX_LEN_LSB) |
        (QMI_M0_WFMT_SUFFIX_LEN_VALUE_NONE << QMI_M0_WFMT_SUFFIX_LEN_LSB);
    qmi_hw->m[1].wcmd = (0x38u << QMI_M0_WCMD_PREFIX_LSB);

    xip_ctrl_hw->ctrl |= XIP_CTRL_WRITABLE_M1_BITS;

    restore_interrupts(irq_state);

    // Verify PSRAM via uncached window (bypass XIP cache).
    volatile uint32_t *psram_test = (volatile uint32_t *)0x15000000u;
    psram_test[0] = 0x12345678u;
    return psram_test[0] == 0x12345678u;
}

// -----------------------------------------------------------------------
// PSRAM Memory Manager - bump allocator for 8MB external PSRAM.
// -----------------------------------------------------------------------
static struct {
    uint32_t next_free;
    uint32_t reserved_top; // bytes at the top of the PSRAM kept out of the allocator (OPL4 sample RAM)
    bool initialised;
} psram_mgr;

static void psram_mem_init(void)
{
    psram_mgr.next_free = 0;
    psram_mgr.reserved_top = 0;
    memset(&sd_rom_region, 0, sizeof(sd_rom_region));
    memset(&rom_cache_region, 0, sizeof(rom_cache_region));
    rom_sram = NULL;
    memset(&mapper_region, 0, sizeof(mapper_region));
    memset(&c2_rom_region, 0, sizeof(c2_rom_region));
    memset(&megaram_region, 0, sizeof(megaram_region));
    memset(&flash_region, 0, sizeof(flash_region));
    memset(&mp3_buffer_region, 0, sizeof(mp3_buffer_region));
    memset(&fh_list_region, 0, sizeof(fh_list_region));
}

static bool psram_alloc(uint32_t size, psram_region_t *region)
{
    if (psram_mgr.next_free + size + psram_mgr.reserved_top > PSRAM_TOTAL_SIZE)
        return false;
    region->offset = psram_mgr.next_free;
    region->size   = size;
    region->ptr    = (uint8_t *)(PSRAM_BASE_ADDR + psram_mgr.next_free);
    psram_mgr.next_free += size;
    return true;
}

// One-time PSRAM bring-up + region carve-out. Idempotent. Returns false if
// the hardware probe fails or any allocation cannot be satisfied.
static bool psram_bring_up_once(void)
{
    if (psram_mgr.initialised) return true;
    if (!psram_init()) return false;
    psram_mem_init();
    // 4MB region for SD-loaded ROMs.
    if (!psram_alloc(SD_ROM_MAX_SIZE, &sd_rom_region)) return false;
    psram_mgr.initialised = true;
    return true;
}

static bool psram_prepare_mapper_region(void)
{
    if (!psram_bring_up_once()) return false;
    if (mapper_region.size == MAPPER_SIZE) return true;
    return psram_alloc(MAPPER_SIZE, &mapper_region);
}

static bool psram_prepare_c2_region(void)
{
    if (!psram_bring_up_once()) return false;
    if (c2_rom_region.size == MAPPER_SIZE) return true;
    return psram_alloc(MAPPER_SIZE, &c2_rom_region);
}

static bool psram_prepare_megaram_region(void)
{
    if (!psram_bring_up_once()) return false;
    if (megaram_region.size == MEGARAM_SIZE) return true;
    return psram_alloc(MEGARAM_SIZE, &megaram_region);
}

static bool psram_prepare_mp3_buffer(void)
{
    if (!psram_bring_up_once()) return false;
    if (mp3_buffer_region.ptr && mp3_buffer_region.size >= MP3_PSRAM_BUFFER_SIZE) return true;
    if (!psram_alloc(MP3_PSRAM_BUFFER_SIZE, &mp3_buffer_region)) return false;
    mp3_set_external_buffer(mp3_buffer_region.ptr, mp3_buffer_region.size);
    return true;
}

// Reclaim the PSRAM pool for the ASCII16-X flash array.
//
// The array is by far the largest PSRAM consumer, and every other region is
// dead by the time a ROM is running: the menu's 256KB ROM cache only serves
// the menu ROM, the 4MB SD staging region is unused for a flash-resident ROM
// (and *is* the array for an SD-loaded one), MP3 playback is shut down before
// launch, and File Hunter cannot run while a game is up. Without this the
// bump allocator still holds the menu cache and the SD region, leaving under
// 4MB free, so anything but a small device fails to allocate.
static bool psram_prepare_flash_region(uint32_t size)
{
    if (!psram_bring_up_once()) return false;
    if (flash_region.size >= size) return true;

    psram_mgr.next_free = 0;
    memset(&sd_rom_region, 0, sizeof(sd_rom_region));
    memset(&rom_cache_region, 0, sizeof(rom_cache_region));
    rom_sram = NULL;
    memset(&mapper_region, 0, sizeof(mapper_region));
    memset(&c2_rom_region, 0, sizeof(c2_rom_region));
    memset(&megaram_region, 0, sizeof(megaram_region));
    memset(&mp3_buffer_region, 0, sizeof(mp3_buffer_region));
    memset(&fh_list_region, 0, sizeof(fh_list_region));
    memset(&flash_region, 0, sizeof(flash_region));

    return psram_alloc(size, &flash_region);
}

static bool psram_prepare_rom_cache(void)
{
    if (!psram_bring_up_once()) return false;
    if (rom_cache_region.size == CACHE_SIZE)
    {
        rom_sram = rom_cache_region.ptr;
        return true;
    }
    if (!psram_alloc(CACHE_SIZE, &rom_cache_region)) return false;
    rom_sram = rom_cache_region.ptr;
    return true;
}

static bool fh_prepare_list_region(void)
{
    if (!psram_bring_up_once()) return false;
    if (fh_list_region.ptr && fh_list_region.size >= FH_HTTP_BUFFER_SIZE) return true;
    return psram_alloc(FH_HTTP_BUFFER_SIZE, &fh_list_region);
}
