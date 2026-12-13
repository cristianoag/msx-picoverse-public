// ESP-01 link probing and status text
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static bool __not_in_flash_func(fh_wifi_wait_byte)(uint8_t *data_out, uint32_t deadline)
{
    while ((int32_t)(time_us_32() - deadline) < 0)
    {
        wifi_service_rx();
        fh_service_msx_reads();
        if (wifi_pop_rx_byte(data_out)) return true;
    }
    return false;
}

// Waits for the ESP-01 UART to fall silent before a query is sent. Leftover
// bytes from a previous transfer are the main reason a status query used to
// desynchronize and report a healthy module as offline.
static void __not_in_flash_func(esp_uart_settle)(void)
{
    uint32_t limit = time_us_32() + ESP_PROBE_QUIET_MAX_US;
    uint32_t quiet = time_us_32() + ESP_PROBE_QUIET_US;
    uint8_t drop;

    wifi_uart_init_once();
    while ((int32_t)(time_us_32() - limit) < 0)
    {
        wifi_service_rx();
        fh_service_msx_reads();
        if (wifi_pop_rx_byte(&drop))
        {
            quiet = time_us_32() + ESP_PROBE_QUIET_US;
            continue;
        }
        if ((int32_t)(time_us_32() - quiet) >= 0) break;
    }
    wifi_hw_rx_drain();
    wifi_reset_fifo();
}

// Reads one framed answer to the 'g' (get access point status) command. The
// reader keeps scanning for a plausible frame until the deadline instead of
// failing on the first mismatched byte, so a late reply from an earlier
// command cannot be mistaken for "no module".
static bool __not_in_flash_func(esp_read_ap_frame)(uint8_t *payload, uint16_t *payload_len,
                                                   uint32_t deadline)
{
    uint8_t data;

    while (fh_wifi_wait_byte(&data, deadline))
    {
        uint8_t size_hi;
        uint8_t size_lo;
        uint16_t size;
        uint16_t keep;
        bool complete = true;

        if (data != 'g') continue;                          // resync on the reply tag
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
        if (data != 0u) continue;                           // not an OK answer
        if (!fh_wifi_wait_byte(&size_hi, deadline)) return false;
        if (!fh_wifi_wait_byte(&size_lo, deadline)) return false;

        size = (uint16_t)(((uint16_t)size_hi << 8) | size_lo);
        if (size < 2u || size > 34u) continue;              // implausible frame

        keep = size;
        if (keep > 33u) keep = 33u;
        for (uint16_t i = 0; i < size; ++i)
        {
            if (!fh_wifi_wait_byte(&data, deadline)) { complete = false; break; }
            if (i < keep) payload[i] = data;
        }
        if (!complete) return false;
        if (payload[0] > ESP_STATION_GOT_IP) continue;      // not a station status byte

        *payload_len = keep;
        return true;
    }
    return false;
}

static bool __not_in_flash_func(fh_wifi_query_ap_status)(uint8_t *payload, uint16_t *payload_len,
                                                         uint32_t timeout_us)
{
    esp_uart_settle();
    uart_putc_raw(WIFI_UART_INSTANCE, 'g');
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();
    return esp_read_ap_frame(payload, payload_len, time_us_32() + timeout_us);
}

// Probes the ESP-01 with retries. Returns true when the module answered at
// all; *online tells whether it is joined to an access point.
static bool __not_in_flash_func(esp_probe_link)(bool *online)
{
    uint32_t connect_deadline = time_us_32() + ESP_CONNECTING_WAIT_US;
    // Once a thorough probe has established that no module is fitted, keep the
    // later checks short so polling the indicator never stalls the MSX.
    uint8_t max_attempts = (esp_link_probed && !esp_link_module_present) ? 1u : ESP_PROBE_ATTEMPTS;
    bool answered = false;

    *online = false;
    esp_link_ssid[0] = '\0';

    for (;;)
    {
        for (uint8_t attempt = 0; attempt < max_attempts; ++attempt)
        {
            uint8_t payload[34];
            uint16_t payload_len = 0;

            if (fh_wifi_query_ap_status(payload, &payload_len, ESP_PROBE_TIMEOUT_US))
            {
                answered = true;
                // STATION_GOT_IP is the only state that means "joined". The
                // SSID that follows is informational: the firmware can return
                // it empty while the link is perfectly up, which the previous
                // check reported as offline.
                if (payload[0] == ESP_STATION_GOT_IP)
                {
                    uint16_t i = 1u;
                    while (i < payload_len && (i - 1u) < (sizeof(esp_link_ssid) - 1u) &&
                           payload[i] != 0u)
                    {
                        esp_link_ssid[i - 1u] = (char)payload[i];
                        ++i;
                    }
                    esp_link_ssid[i - 1u] = '\0';
                    *online = true;
                    return true;
                }
                if (payload[0] != ESP_STATION_CONNECTING) return true;
                break;  // still joining: wait below and probe again
            }
            // A truncated command leaves the ESP-01 receive parser waiting for
            // data; it only falls back to idle after 250 ms, so pause before
            // retrying instead of declaring the module missing.
            if ((attempt + 1u) < max_attempts)
                fh_service_msx_reads_for(ESP_PARSER_RESET_US);
        }

        if (!answered) return false;
        if ((int32_t)(time_us_32() - connect_deadline) >= 0) return true;
        fh_service_msx_reads_for(250000u);
    }
}

// Single link check used by callers that only need a yes/no answer (the Nexus
// tracker include). Returns false when the module did not answer at all.
static bool __not_in_flash_func(fh_wifi_get_ap_connected)(bool *connected)
{
    bool online = false;
    bool answered = esp_probe_link(&online);

    esp_link_store(answered, online);
    *connected = (esp_net_status == NET_STATUS_ONLINE);
    return answered || *connected;
}

static bool __not_in_flash_func(fh_wifi_wait_connected)(uint32_t timeout_us)
{
    uint32_t deadline = time_us_32() + timeout_us;

    for (;;)
    {
        bool online = false;
        bool answered = esp_probe_link(&online);

        esp_link_store(answered, online);
        if (esp_net_status == NET_STATUS_ONLINE) return true;
        if (!answered) return false;  // no module fitted: do not stall the transfer
        if ((int32_t)(time_us_32() - deadline) >= 0) return false;
        fh_copy_status_prefix("Waiting for Wi-Fi...");
        fh_service_msx_reads_for(250000u);
    }
}

// Refreshes the cached ESP-01 link state exposed through CTRL_NET_STATUS.
// Probing is rate limited so the MSX can poll the indicator freely, and the
// back-off is much longer when no module answered at all.
static void __not_in_flash_func(esp_link_refresh)(bool force)
{
    uint32_t ttl = esp_link_module_present ? ESP_CACHE_PRESENT_US : ESP_CACHE_ABSENT_US;
    bool online = false;
    bool answered;

    if (!force && esp_link_probed && (uint32_t)(time_us_32() - esp_link_checked_us) < ttl)
        return;

    answered = esp_probe_link(&online);
    esp_link_store(answered, online);
}

static void __not_in_flash_func(fh_update_wifi_status_text)(void)
{
    esp_link_refresh(false);

    if (esp_net_status != NET_STATUS_ONLINE)
    {
        fh_set_offline_status();
        return;
    }
    if (esp_link_ssid[0] == '\0')
    {
        fh_copy_status_prefix("Connected to network");
        return;
    }

    // Kept short so the text stays clear of the control bytes that share the
    // status window (CTRL_VDP_FREQ / CTRL_NET_STATUS at 0xBFA0).
    {
        const char *prefix = "Connected to ";
        uint16_t out = 0;
        uint16_t i;

        while (out < 31u && prefix[out] != '\0')
        {
            fh_wifi_status_text[out] = prefix[out];
            ++out;
        }
        for (i = 0; out < 31u && esp_link_ssid[i] != '\0'; ++i)
            fh_wifi_status_text[out++] = esp_link_ssid[i];
        fh_wifi_status_text[out] = '\0';
    }
}
