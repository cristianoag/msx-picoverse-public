// File Hunter menu window reads
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static uint16_t fh_read_le16(const uint8_t *ptr)
{
    return (uint16_t)ptr[0] | ((uint16_t)ptr[1] << 8);
}

static void fh_copy_status_prefix(const char *prefix);
static void fh_set_offline_status(void);
static bool fh_wifi_wait_byte(uint8_t *data_out, uint32_t deadline);
static bool fh_wifi_get_ap_connected(bool *connected);
static bool fh_wifi_wait_connected(uint32_t timeout_us);

static uint8_t __not_in_flash_func(fh_read_window_byte)(uint16_t addr, bool *in_window)
{
    uint8_t data = 0xFFu;
    *in_window = false;

    if (addr >= 0x4000u && addr <= 0xBFFFu)
    {
        *in_window = true;
        if (addr >= FH_CTRL_BASE && addr <= (FH_CTRL_BASE + 0x0Fu))
        {
            switch (addr)
            {
                case FH_COUNT_L: data = (uint8_t)(fh_catalog_count & 0xFFu); break;
                case FH_COUNT_H: data = (uint8_t)((fh_catalog_count >> 8) & 0xFFu); break;
                case FH_PAGE: data = fh_page_index; break;
                case FH_STATUS: data = fh_status; break;
                case FH_PROGRESS_L: data = (uint8_t)(fh_progress_percent & 0xFFu); break;
                case FH_PROGRESS_H: data = (uint8_t)((fh_progress_percent >> 8) & 0xFFu); break;
                case FH_RESULT: data = fh_result; break;
            }
        }
        else if (addr >= FH_DATA_BASE && addr < (FH_DATA_BASE + (FH_RECORD_SIZE * FH_FILES_PER_PAGE)))
        {
            data = page_buffer[addr - FH_DATA_BASE];
        }
        else if (addr >= CTRL_CHIP_ID_BASE && addr < (CTRL_CHIP_ID_BASE + CTRL_CHIP_ID_SIZE))
        {
            data = (uint8_t)pico_chip_id[addr - CTRL_CHIP_ID_BASE];
        }
        else if (addr == CTRL_NET_STATUS)
        {
            data = esp_net_status;
        }
        else if (addr == CTRL_DISK_ACT)
        {
            data = sd_activity_counter;
        }
        else if (addr >= FH_STATUS_TEXT_BASE && addr < (FH_STATUS_TEXT_BASE + FH_STATUS_TEXT_SIZE))
        {
            data = (uint8_t)fh_wifi_status_text[addr - FH_STATUS_TEXT_BASE];
        }
    }

    return data;
}

static uint8_t __not_in_flash_func(fh_read_menu_window_byte)(uint16_t addr, bool *in_window)
{
    uint8_t data = 0xFFu;
    *in_window = false;

    if (addr >= 0x4000u && addr <= 0xBFFFu)
    {
        *in_window = true;
        if (addr >= FH_CTRL_BASE && addr <= (FH_CTRL_BASE + 0x0Fu))
        {
            switch (addr)
            {
                case FH_COUNT_L: data = (uint8_t)(fh_catalog_count & 0xFFu); break;
                case FH_COUNT_H: data = (uint8_t)((fh_catalog_count >> 8) & 0xFFu); break;
                case FH_PAGE: data = fh_page_index; break;
                case FH_STATUS: data = fh_status; break;
                case FH_CMD: data = ctrl_cmd_state; break;
                case FH_PROGRESS_L: data = (uint8_t)(fh_progress_percent & 0xFFu); break;
                case FH_PROGRESS_H: data = (uint8_t)((fh_progress_percent >> 8) & 0xFFu); break;
                case FH_RESULT: data = fh_result; break;
            }
        }
        else if (addr >= CTRL_CHIP_ID_BASE && addr < (CTRL_CHIP_ID_BASE + CTRL_CHIP_ID_SIZE))
        {
            data = (uint8_t)pico_chip_id[addr - CTRL_CHIP_ID_BASE];
        }
        else if (addr == CTRL_NET_STATUS)
        {
            data = esp_net_status;
        }
        else if (addr == CTRL_DISK_ACT)
        {
            data = sd_activity_counter;
        }
        else if (addr >= FH_STATUS_TEXT_BASE && addr < (FH_STATUS_TEXT_BASE + FH_STATUS_TEXT_SIZE))
        {
            data = (uint8_t)fh_wifi_status_text[addr - FH_STATUS_TEXT_BASE];
        }
        else if (addr >= FH_DATA_BASE && addr < (FH_DATA_BASE + (FH_RECORD_SIZE * FH_FILES_PER_PAGE)))
        {
            data = page_buffer[addr - FH_DATA_BASE];
        }
        else
        {
            uint32_t rel = addr - 0x4000u;
            if (rel < MENU_ROM_SIZE)
                data = rom_sram[rel];
        }
    }

    return data;
}

static void __not_in_flash_func(fh_service_msx_reads)(void)
{
    while (!pio_sm_is_rx_fifo_empty(msx_bus.pio, msx_bus.sm_read))
    {
        uint16_t addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
        bool in_window;
        uint8_t data = fh_service_menu_window ?
            fh_read_menu_window_byte(addr, &in_window) :
            fh_read_window_byte(addr, &in_window);
        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));
    }
}

static uint32_t fh_read_le32(const uint8_t *ptr)
{
    return (uint32_t)ptr[0] |
           ((uint32_t)ptr[1] << 8) |
           ((uint32_t)ptr[2] << 16) |
           ((uint32_t)ptr[3] << 24);
}

static void fh_set_catalog_message(const char *message)
{
    memset(fh_catalog, 0, sizeof(fh_catalog));
    fh_catalog_loaded = false;
    fh_catalog_message = message && *message;
    if (message && *message)
    {
        strncpy(fh_catalog[0].name, message, ROM_NAME_MAX);
        fh_catalog[0].name[ROM_NAME_MAX] = '\0';
        fh_catalog_count = 1;
    }
    else
    {
        fh_catalog_count = 0;
    }
}

static void __noinline fh_set_empty_catalog_message(void)
{
    fh_set_catalog_message(fh_active_type == FH_TYPE_DSK ? "No File Hunter DSKs found" : "No File Hunter ROMs found");
}
