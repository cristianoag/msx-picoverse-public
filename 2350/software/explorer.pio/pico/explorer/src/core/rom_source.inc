// ROM source preparation
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static inline void __not_in_flash_func(prepare_rom_source)(
    uint32_t offset,
    bool cache_enable,
    uint32_t preferred_size,
    const uint8_t **rom_base_out,
    uint32_t *available_length_out)
{
    // Clear any pending boot patch up front. apply_boot_patches() below is only
    // reached on the caching path, so without this a mapper that skips caching
    // would inherit an armed trigger from a previous launch.
    boot_patch_disarm();

    const uint8_t *rom_base = rom_data + offset;
    uint32_t available_length = active_rom_size;

    // For SD-loaded ROMs rom_data points at PSRAM (sd_rom_region.ptr) with
    // offset 0; for flash-resident ROMs it points at QSPI flash. In both
    // cases we copy the leading rom_cache_capacity bytes into the PSRAM ROM
    // cache, leaving the tail to be served from the source via XIP.
    if (preferred_size != 0u && (available_length == 0u || available_length > preferred_size))
    {
        available_length = preferred_size;
    }

    if (cache_enable && available_length > 0u && psram_prepare_rom_cache())
    {
        uint32_t cap = rom_cache_capacity;
        if (cap > CACHE_SIZE) cap = CACHE_SIZE;
        uint32_t bytes_to_cache = (available_length > cap) ? cap : available_length;

        gpio_init(PIN_WAIT);
        gpio_set_dir(PIN_WAIT, GPIO_OUT);
        gpio_put(PIN_WAIT, 0);

        // DMA bulk copy from flash XIP to SRAM (matches multirom). A
        // CPU memcpy() can stall or get truncated for large transfers
        // when this function runs in the PSRAM/QMI-active path.
        int dma_chan = dma_claim_unused_channel(true);
        dma_channel_config dma_cfg = dma_channel_get_default_config(dma_chan);
        channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_8);
        channel_config_set_read_increment(&dma_cfg, true);
        channel_config_set_write_increment(&dma_cfg, true);
        dma_channel_configure(dma_chan, &dma_cfg,
            rom_sram,
            rom_base,
            bytes_to_cache,
            true);
        dma_channel_wait_for_finish_blocking(dma_chan);
        dma_channel_unclaim(dma_chan);

        rom_cached_size = bytes_to_cache;
        // If we cached everything, we can just point to SRAM
        if (active_rom_size <= cap)
        {
            rom_base = rom_sram;
        }

        // Per-ROM 50/60Hz and CPU speed: patch the launched game's cartridge
        // INIT so the options are applied right after the BIOS boot, when the
        // ROM's INIT runs. System entries keep both options zeroed; DSKs use
        // the same frequency patch on their cached Nextor kernel below.
        apply_boot_patches(rom_sram, bytes_to_cache);

        // Release /WAIT only once the cache bookkeeping and the boot patch are
        // in place. The MSX can be stalled mid-read of the cartridge header, so
        // releasing earlier lets that read complete against the unpatched image.
        gpio_set_dir(PIN_WAIT, GPIO_IN);
    }
    else
    {
        rom_cached_size = 0;
    }

    *rom_base_out = rom_base;
    *available_length_out = available_length;
}

static inline void __not_in_flash_func(prepare_sunrise_mapper_rom_source)(
    uint32_t offset,
    bool cache_enable,
    const uint8_t **rom_base_out,
    uint32_t *available_length_out)
{
    const uint8_t *rom_base = rom_data + offset;
    uint32_t available_length = active_rom_size;

    if (cache_enable && available_length > 0u && psram_prepare_rom_cache())
    {
        uint32_t bytes_to_cache = (available_length > CACHE_SIZE)
                                  ? CACHE_SIZE
                                  : available_length;

        int dma_chan = dma_claim_unused_channel(true);
        dma_channel_config dma_cfg = dma_channel_get_default_config(dma_chan);
        channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_8);
        channel_config_set_read_increment(&dma_cfg, true);
        channel_config_set_write_increment(&dma_cfg, true);
        dma_channel_configure(dma_chan, &dma_cfg,
            rom_sram,
            rom_base,
            bytes_to_cache,
            true);
        dma_channel_wait_for_finish_blocking(dma_chan);
        dma_channel_unclaim(dma_chan);

        rom_cached_size = bytes_to_cache;
        if (available_length <= CACHE_SIZE)
        {
            rom_base = rom_sram;
        }
        apply_boot_patches(rom_sram, bytes_to_cache);
    }
    else
    {
        boot_patch_disarm();
        rom_cached_size = 0;
    }

    *rom_base_out = rom_base;
    *available_length_out = available_length;
}
