// ESP-01 network client (DNS and TCP)
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static bool fh_wifi_wait_response(uint8_t command, uint8_t *response, uint16_t response_cap,
                                  uint16_t *response_len, uint32_t timeout_us)
{
    uint8_t data;
    uint8_t rc;
    uint8_t size_hi;
    uint8_t size_lo;
    uint16_t size;
    uint16_t keep;
    uint32_t deadline;

    deadline = time_us_32() + timeout_us;
    do {
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
    } while (data != command);

    if (!fh_wifi_wait_byte(&rc, deadline) || rc != 0u) return false;
    if (!fh_wifi_wait_byte(&size_hi, deadline)) return false;
    if (!fh_wifi_wait_byte(&size_lo, deadline)) return false;
    size = (uint16_t)(((uint16_t)size_hi << 8) | size_lo);
    keep = size;
    if (keep > response_cap) keep = response_cap;
    for (uint16_t i = 0; i < size; ++i)
    {
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
        if (i < keep && response) response[i] = data;
    }
    if (response_len) *response_len = keep;
    return true;
}

static bool fh_wifi_command(uint8_t command, const uint8_t *payload, uint16_t payload_len,
                            uint8_t *response, uint16_t response_cap, uint16_t *response_len,
                            uint32_t timeout_us)
{
    wifi_uart_init_once();
    wifi_hw_rx_drain();
    wifi_reset_fifo();

    uart_putc_raw(WIFI_UART_INSTANCE, (char)command);
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len >> 8));
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len & 0xFFu));
    for (uint16_t i = 0; i < payload_len; ++i)
        uart_putc_raw(WIFI_UART_INSTANCE, (char)payload[i]);
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();

    return fh_wifi_wait_response(command, response, response_cap, response_len, timeout_us);
}

static bool fh_wifi_command_report_error(uint8_t command, const uint8_t *payload, uint16_t payload_len,
                                         uint8_t *response, uint16_t response_cap, uint16_t *response_len,
                                         uint8_t *error_code, uint32_t timeout_us)
{
    uint8_t data;
    uint8_t rc;
    uint8_t size_hi;
    uint8_t size_lo;
    uint16_t size;
    uint16_t keep;
    uint32_t deadline;

    wifi_uart_init_once();
    wifi_hw_rx_drain();
    wifi_reset_fifo();

    uart_putc_raw(WIFI_UART_INSTANCE, (char)command);
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len >> 8));
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len & 0xFFu));
    for (uint16_t i = 0; i < payload_len; ++i)
        uart_putc_raw(WIFI_UART_INSTANCE, (char)payload[i]);
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();

    deadline = time_us_32() + timeout_us;
    do {
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
    } while (data != command);

    if (!fh_wifi_wait_byte(&rc, deadline)) return false;
    if (error_code) *error_code = rc;
    if (!fh_wifi_wait_byte(&size_hi, deadline))
    {
        if (response_len) *response_len = 0;
        return rc == 0u;
    }
    if (!fh_wifi_wait_byte(&size_lo, deadline))
    {
        if (response_len) *response_len = 0;
        return rc == 0u;
    }
    size = (uint16_t)(((uint16_t)size_hi << 8) | size_lo);
    keep = size;
    if (keep > response_cap) keep = response_cap;
    for (uint16_t i = 0; i < size; ++i)
    {
        if (!fh_wifi_wait_byte(&data, deadline)) return false;
        if (i < keep && response) response[i] = data;
    }
    if (response_len) *response_len = keep;
    return rc == 0u;
}

static bool fh_parse_ipv4_literal(const char *host, uint8_t ip[4])
{
    const char *cursor = host;

    for (uint8_t part = 0; part < 4u; ++part)
    {
        unsigned long value;
        char *end;

        if (!isdigit((unsigned char)*cursor)) return false;
        value = strtoul(cursor, &end, 10);
        if (value > 255u) return false;
        ip[part] = (uint8_t)value;
        if (part == 3u)
            return *end == '\0';
        if (*end != '.') return false;
        cursor = end + 1;
    }

    return false;
}

static bool fh_wifi_dns(const char *host, uint8_t ip[4])
{
    uint8_t payload[1 + 64];
    uint16_t host_len = (uint16_t)strlen(host);
    uint16_t response_len = 0;

    if (fh_parse_ipv4_literal(host, ip))
    {
        printf("[fh] using IPv4 literal %s -> %u.%u.%u.%u\n", host, ip[0], ip[1], ip[2], ip[3]);
        fflush(stdout);
        return true;
    }
    if (host_len > 63u)
    {
        printf("[fh] DNS skipped: host too long '%s'\n", host);
        fflush(stdout);
        return false;
    }
    payload[0] = 0;
    memcpy(&payload[1], host, host_len);
    if (!fh_wifi_command(206u, payload, (uint16_t)(host_len + 1u), ip, 4, &response_len, 15000000u))
    {
        printf("[fh] DNS failed for '%s'\n", host);
        fflush(stdout);
        return false;
    }
    printf("[fh] DNS %s -> %u.%u.%u.%u, len=%u\n", host, ip[0], ip[1], ip[2], ip[3], response_len);
    fflush(stdout);
    return response_len == 4u;
}

static bool fh_wifi_get_ipinfo(uint8_t index, uint8_t ip[4])
{
    uint16_t response_len = 0;

    if (!fh_wifi_command(2u, &index, 1u, ip, 4u, &response_len, 2000000u))
        return false;
    return response_len == 4u;
}

static void fh_wifi_print_ipinfo(void)
{
    static const char *labels[] = { "", "local", "peer", "subnet", "gateway", "dns1", "dns2" };
    uint8_t ip[4];

    for (uint8_t index = 1u; index <= 6u; ++index)
    {
        if (fh_wifi_get_ipinfo(index, ip))
            printf("[fh] IPINFO %s=%u.%u.%u.%u\n", labels[index], ip[0], ip[1], ip[2], ip[3]);
        else
            printf("[fh] IPINFO %s=failed\n", labels[index]);
        fflush(stdout);
    }
}

static bool fh_wifi_tcp_open_ex(const char *host, uint16_t port, bool tls, uint8_t *connection)
{
    uint8_t ip[4];
    uint8_t params[11 + 64];
    uint16_t params_len = 11u;
    uint8_t response[1];
    uint16_t response_len = 0;
    size_t host_len = strlen(host);

    printf("[fh] TCP open request host=%s port=%u tls=%u\n", host, port, tls ? 1u : 0u);
    fflush(stdout);
    if (host_len > 63u)
    {
        printf("[fh] TCP open failed: host too long\n");
        fflush(stdout);
        return false;
    }
    if (!fh_wifi_dns(host, ip))
    {
        printf("[fh] TCP open failed: DNS/IP step\n");
        fflush(stdout);
        return false;
    }
    memset(params, 0, sizeof(params));
    memcpy(params, ip, 4);
    params[4] = (uint8_t)(port & 0xFFu);
    params[5] = (uint8_t)(port >> 8);
    params[6] = 0xFF;
    params[7] = 0xFF;
    params[8] = 120;
    params[9] = 0;
    params[10] = tls ? 0x04u : 0u;
    if (tls)
    {
        memcpy(params + params_len, host, host_len);
        params_len = (uint16_t)(params_len + host_len);
    }

    uint8_t error_code = 0xFFu;
    if (!fh_wifi_command_report_error(13u, params, params_len, response, sizeof(response), &response_len, &error_code, 60000000u))
    {
        printf("[fh] TCP open command failed host=%s port=%u err=%u len=%u", host, port, error_code, response_len);
        if (response_len >= 1u)
            printf(" close_reason=%u", response[0]);
        printf("\n");
        fflush(stdout);
        return false;
    }
    if (response_len != 1u)
    {
        printf("[fh] TCP open bad response len=%u\n", response_len);
        fflush(stdout);
        return false;
    }
    *connection = response[0];
    printf("[fh] TCP open ok connection=%u\n", *connection);
    fflush(stdout);
    return true;
}

static bool fh_wifi_tcp_open(const char *host, uint8_t *connection)
{
    return fh_wifi_tcp_open_ex(host, 80u, false, connection);
}

static bool fh_wifi_tcp_state(uint8_t connection, uint16_t *available, uint8_t *state)
{
    uint8_t response[16];
    uint16_t response_len = 0;

    if (!fh_wifi_command(16u, &connection, 1u, response, sizeof(response), &response_len, 2000000u))
        return false;
    if (response_len < 4u) return false;
    if (state) *state = response[1];
    if (available) *available = (uint16_t)response[2] | ((uint16_t)response[3] << 8);
    return true;
}

static bool fh_wifi_tcp_send(uint8_t connection, const char *data, uint16_t len)
{
    uint8_t command = 17u;
    uint16_t payload_len = (uint16_t)(len + 2u);
    uint8_t response_dummy;
    uint16_t response_len = 0;

    wifi_uart_init_once();
    wifi_hw_rx_drain();
    wifi_reset_fifo();
    uart_putc_raw(WIFI_UART_INSTANCE, (char)command);
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len >> 8));
    uart_putc_raw(WIFI_UART_INSTANCE, (char)(payload_len & 0xFFu));
    uart_putc_raw(WIFI_UART_INSTANCE, (char)connection);
    uart_putc_raw(WIFI_UART_INSTANCE, 1);
    for (uint16_t i = 0; i < len; ++i)
        uart_putc_raw(WIFI_UART_INSTANCE, data[i]);
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();

    return fh_wifi_wait_response(command, &response_dummy, 0, &response_len, 10000000u);
}

static bool fh_wifi_tcp_receive(uint8_t connection, uint8_t *buffer, uint16_t cap, uint16_t *bytes_read)
{
    uint8_t command = 18u;
    uint8_t payload[3];
    uint8_t data;
    uint8_t rc;
    uint8_t size_hi;
    uint8_t size_lo;
    uint16_t response_size;
    uint16_t response_len = 0;
    uint16_t keep;
    uint32_t deadline;

    if (cap > FH_HTTP_CHUNK_SIZE) cap = FH_HTTP_CHUNK_SIZE;
    fh_tcp_last_error = 0;
    payload[0] = connection;
    payload[1] = (uint8_t)(cap & 0xFFu);
    payload[2] = (uint8_t)(cap >> 8);

    wifi_uart_init_once();
    wifi_hw_rx_drain();
    wifi_reset_fifo();
    uart_putc_raw(WIFI_UART_INSTANCE, (char)command);
    uart_putc_raw(WIFI_UART_INSTANCE, 0);
    uart_putc_raw(WIFI_UART_INSTANCE, (char)sizeof(payload));
    for (uint16_t i = 0; i < sizeof(payload); ++i)
        uart_putc_raw(WIFI_UART_INSTANCE, (char)payload[i]);
    wifi_tx_busy_deadline_us = time_us_32() + wifi_uart_frame_time_us();

    deadline = time_us_32() + 20000000u;
    do {
        if (!fh_wifi_wait_byte(&data, deadline)) {
            fh_tcp_last_error = 0xFEu;
            *bytes_read = 0;
            return false;
        }
    } while (data != command);

    if (!fh_wifi_wait_byte(&rc, deadline))
    {
        fh_tcp_last_error = 0xFEu;
        *bytes_read = 0;
        return false;
    }

    if (rc == 3u)
    {
        *bytes_read = 0;
        return true;
    }
    if (rc != 0u)
    {
        fh_tcp_last_error = rc;
        *bytes_read = 0;
        return false;
    }

    if (!fh_wifi_wait_byte(&size_hi, deadline) ||
        !fh_wifi_wait_byte(&size_lo, deadline))
    {
        fh_tcp_last_error = 0xFEu;
        *bytes_read = 0;
        return false;
    }

    response_size = (uint16_t)(((uint16_t)size_hi << 8) | size_lo);
    keep = response_size;
    if (keep > cap + 2u)
    {
        fh_tcp_last_error = 0xFDu;
        keep = 0u;
    }
    for (uint16_t i = 0; i < response_size; ++i)
    {
        if (!fh_wifi_wait_byte(&data, deadline)) {
            fh_tcp_last_error = 0xFEu;
            *bytes_read = 0;
            return false;
        }
        if (i < keep) fh_tcp_buffer[i] = data;
        if ((i & 0x1Fu) == 0x1Fu) fh_service_msx_reads();
    }
    if (fh_tcp_last_error == 0xFDu)
    {
        *bytes_read = 0;
        return false;
    }
    response_len = keep;

    if (response_len <= 2u)
    {
        uint16_t available = 0;
        uint8_t state = 0;

        *bytes_read = 0;
        if (fh_wifi_tcp_state(connection, &available, &state) && available == 0u && state == 0u)
            return false;
        return true;
    }
    *bytes_read = (uint16_t)(response_len - 2u);
    memcpy(buffer, &fh_tcp_buffer[2], *bytes_read);
    return true;
}

static void fh_wifi_tcp_close(uint8_t connection)
{
    uint8_t payload = connection;
    (void)fh_wifi_command(14u, &payload, 1, NULL, 0, NULL, 2000000u);
}

typedef bool (*fh_http_body_callback_t)(const uint8_t *data, uint16_t len, void *ctx);

typedef struct {
    bool chunked;
    bool done;
    bool has_content_length;
    bool size_extension;
    uint64_t content_remaining;
    uint64_t remaining;
    char size_line[24];
    uint8_t size_len;
    uint8_t crlf_to_skip;
} fh_http_decoder_t;

typedef struct {
    char host[64];
    char path[192];
    uint16_t port;
    bool tls;
} fh_url_t;
