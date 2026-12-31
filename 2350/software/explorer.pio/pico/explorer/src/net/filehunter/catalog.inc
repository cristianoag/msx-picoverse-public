// File Hunter catalog, download and publish
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static bool fh_starts_with(const char *text, const char *prefix)
{
    while (*prefix)
    {
        if (*text++ != *prefix++) return false;
    }
    return true;
}

static bool fh_parse_url(const char *url, fh_url_t *out)
{
    const char *host_start;
    const char *path_start;
    const char *host_end;
    const char *port_start = NULL;
    size_t host_len;
    size_t path_len;

    memset(out, 0, sizeof(*out));
    if (fh_starts_with(url, "https://"))
    {
        out->tls = true;
        out->port = 443u;
        host_start = url + 8;
    }
    else if (fh_starts_with(url, "http://"))
    {
        out->tls = false;
        out->port = 80u;
        host_start = url + 7;
    }
    else
    {
        out->tls = false;
        out->port = 80u;
        host_start = FH_HOST;
        strncpy(out->host, FH_HOST, sizeof(out->host) - 1u);
        strncpy(out->path, url && *url ? url : "/", sizeof(out->path) - 1u);
        return true;
    }

    path_start = strchr(host_start, '/');
    host_end = path_start ? path_start : (host_start + strlen(host_start));
    for (const char *scan = host_start; scan < host_end; ++scan)
    {
        if (*scan == ':')
        {
            port_start = scan + 1;
            host_end = scan;
            break;
        }
    }

    host_len = (size_t)(host_end - host_start);
    if (host_len == 0u || host_len >= sizeof(out->host)) return false;
    memcpy(out->host, host_start, host_len);
    out->host[host_len] = '\0';

    if (port_start)
    {
        unsigned long parsed_port = strtoul(port_start, NULL, 10);
        if (parsed_port == 0u || parsed_port > 65535u) return false;
        out->port = (uint16_t)parsed_port;
    }

    if (!path_start) path_start = "/";
    path_len = strlen(path_start);
    if (path_len >= sizeof(out->path)) return false;
    memcpy(out->path, path_start, path_len + 1u);
    return true;
}

static const char *fh_find_header_value(const char *headers, const char *name)
{
    size_t name_len = strlen(name);
    const char *line = headers;

    while (line && *line)
    {
        const char *line_end = strstr(line, "\r\n");
        const char *value;
        if (!line_end) line_end = line + strlen(line);
        if ((size_t)(line_end - line) > name_len && line[name_len] == ':')
        {
            bool match = true;
            for (size_t i = 0; i < name_len; ++i)
            {
                if (tolower((unsigned char)line[i]) != tolower((unsigned char)name[i]))
                {
                    match = false;
                    break;
                }
            }
            if (match)
            {
                value = line + name_len + 1u;
                while (*value == ' ' || *value == '\t') value++;
                return value;
            }
        }
        if (*line_end == '\0') break;
        line = line_end + 2;
    }
    return NULL;
}

static bool fh_header_value_is_chunked(const char *value)
{
    if (!value) return false;
    while (*value && *value != '\r' && *value != '\n')
    {
        if (tolower((unsigned char)value[0]) == 'c' &&
            tolower((unsigned char)value[1]) == 'h' &&
            tolower((unsigned char)value[2]) == 'u' &&
            tolower((unsigned char)value[3]) == 'n' &&
            tolower((unsigned char)value[4]) == 'k' &&
            tolower((unsigned char)value[5]) == 'e' &&
            tolower((unsigned char)value[6]) == 'd')
            return true;
        value++;
    }
    return false;
}

static bool fh_parse_header_u64(const char *value, uint64_t *out)
{
    if (!value || !out) return false;
    while (*value == ' ' || *value == '\t') value++;
    if (!isdigit((unsigned char)*value)) return false;
    char *end;
    errno = 0;
    uint64_t parsed = strtoull(value, &end, 10);
    if (errno == ERANGE) return false;
    while (*end == ' ' || *end == '\t') end++;
    if (*end != '\0' && *end != '\r' && *end != '\n') return false;
    *out = parsed;
    return true;
}

static int fh_http_month_number(const char *month)
{
    static const char *const months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };

    for (int i = 0; i < 12; ++i)
    {
        if (tolower((unsigned char)month[0]) == tolower((unsigned char)months[i][0]) &&
            tolower((unsigned char)month[1]) == tolower((unsigned char)months[i][1]) &&
            tolower((unsigned char)month[2]) == tolower((unsigned char)months[i][2]))
            return i + 1;
    }
    return 0;
}

static bool fh_parse_http_timestamp(const char *value, FILINFO *timestamp)
{
    char weekday[5];
    char month_name[4];
    char zone[4];
    int day;
    int year;
    int hour;
    int minute;
    int second;
    int month;

    if (!value || !timestamp) return false;
    if (sscanf(value, "%4s %d %3s %d %d:%d:%d %3s",
               weekday, &day, month_name, &year, &hour, &minute, &second, zone) != 8)
        return false;

    month = fh_http_month_number(month_name);
    if (weekday[3] != ',' || month == 0 || day < 1 || day > 31 ||
        year < 1980 || year > 2107 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59 || second < 0 || second > 59 ||
        tolower((unsigned char)zone[0]) != 'g' ||
        tolower((unsigned char)zone[1]) != 'm' ||
        tolower((unsigned char)zone[2]) != 't')
        return false;

    memset(timestamp, 0, sizeof(*timestamp));
    timestamp->fdate = (WORD)(((year - 1980) << 9) | (month << 5) | day);
    timestamp->ftime = (WORD)((hour << 11) | (minute << 5) | (second / 2));
    return true;
}

static void fh_service_msx_reads_for(uint32_t duration_us)
{
    uint32_t start = time_us_32();
    while ((uint32_t)(time_us_32() - start) < duration_us)
    {
        fh_service_msx_reads();
        tight_loop_contents();
    }
}

static bool fh_deliver_http_body(const uint8_t *data, uint16_t len, fh_http_decoder_t *decoder,
                                 fh_http_body_callback_t callback, void *ctx)
{
    if (!decoder->chunked)
    {
        uint16_t take = len;
        if (decoder->has_content_length)
        {
            if (decoder->content_remaining == 0u)
            {
                decoder->done = true;
                return true;
            }
            if (take > decoder->content_remaining)
                take = (uint16_t)decoder->content_remaining;
        }
        if (take != 0u && !callback(data, take, ctx))
            return false;
        if (decoder->has_content_length)
        {
            decoder->content_remaining -= take;
            if (decoder->content_remaining == 0u)
                decoder->done = true;
        }
        return true;
    }

    while (len > 0u && !decoder->done)
    {
        if (decoder->crlf_to_skip != 0u)
        {
            data++;
            len--;
            decoder->crlf_to_skip--;
            continue;
        }

        if (decoder->remaining == 0u)
        {
            uint8_t ch = *data++;
            len--;
            if (ch == '\n')
            {
                decoder->size_line[decoder->size_len] = '\0';
                char *end;
                errno = 0;
                decoder->remaining = strtoull(decoder->size_line, &end, 16);
                if (errno == ERANGE || end == decoder->size_line || *end != '\0')
                    return false;
                decoder->size_len = 0;
                decoder->size_extension = false;
                if (decoder->remaining == 0u)
                    decoder->done = true;
            }
            else if (ch == ';')
            {
                decoder->size_extension = true;
            }
            else if (ch != '\r' && !decoder->size_extension)
            {
                if (!isxdigit((unsigned char)ch) || decoder->size_len + 1u >= sizeof(decoder->size_line))
                    return false;
                decoder->size_line[decoder->size_len++] = (char)ch;
            }
            continue;
        }

        uint16_t take = len;
        if (take > decoder->remaining)
            take = (uint16_t)decoder->remaining;
        if (take != 0u && !callback(data, take, ctx))
            return false;
        data += take;
        len = (uint16_t)(len - take);
        decoder->remaining -= take;
        if (decoder->remaining == 0u)
            decoder->crlf_to_skip = 2u;
    }

    return true;
}

// Builds the File Hunter request path. An empty query selects the latest
// releases endpoint (newest first, no name filter); any other query goes to the
// name-filtered catalog endpoint. Both return the same packed listing struct and
// take the same &download=<index> selector against the listing they produced.
// `type` picks the ROM or DSK catalog; the server answers both in one format.
static void fh_build_http_path(char *out, size_t out_size, const char *query, uint8_t type, int download_index)
{
    size_t pos = 0;
    const char *suffix = "&download=";
    const char *type_name = (type == FH_TYPE_DSK) ? "dsk" : "rom";

    if (!query || !*query)
    {
        pos += snprintf(out + pos, out_size - pos, FH_LATEST_ENDPOINT "?base=1BA0&type=%s", type_name);
    }
    else
    {
        pos += snprintf(out + pos, out_size - pos, FH_ENDPOINT "?base=1BA0&type=%s&msx=&char=", type_name);
        for (; *query && pos + 4u < out_size; ++query)
        {
            unsigned char ch = (unsigned char)*query;
            if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.')
                out[pos++] = (char)ch;
            else if (ch == ' ')
                out[pos++] = '+';
        }
    }
    pos += snprintf(out + pos, out_size - pos, "%s", suffix);
    if (download_index >= 0)
        snprintf(out + pos, out_size - pos, "%d", download_index);
    else if (pos < out_size)
        out[pos] = '\0';
}

static bool fh_http_get_url(const char *url, fh_http_body_callback_t callback, void *ctx,
                            uint32_t idle_timeout_us, uint8_t redirect_depth, FILINFO *response_timestamp)
{
    fh_url_t parsed;
    uint8_t connection;
    char request[384];
    uint8_t chunk[FH_HTTP_CHUNK_SIZE];
    char headers[768];
    uint16_t header_len = 0;
    uint16_t bytes_read;
    uint32_t last_data;
    uint8_t header_state = 0;
    bool body_started = false;
    bool got_body = false;
    bool tcp_closed = false;
    fh_http_decoder_t decoder;
    int status_code = 0;

    memset(&decoder, 0, sizeof(decoder));
    if (!fh_parse_url(url, &parsed))
    {
        printf("[fh] HTTP parse failed: %s\n", url);
        fflush(stdout);
        return false;
    }

    printf("[fh] HTTP GET host=%s port=%u tls=%u path=%s\n", parsed.host, parsed.port, parsed.tls ? 1u : 0u, parsed.path);
    fflush(stdout);

    if (!fh_wifi_tcp_open_ex(parsed.host, parsed.port, parsed.tls, &connection))
    {
        printf("[fh] HTTP failed before send: TCP open\n");
        fflush(stdout);
        return false;
    }
    int request_len = snprintf(request, sizeof(request),
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: FHBrowser (MSX PicoVerse)\r\nConnection: close\r\n\r\n",
        parsed.path, parsed.host);
    if (request_len <= 0 || request_len >= (int)sizeof(request))
    {
        fh_wifi_tcp_close(connection);
        return false;
    }
    if (!fh_wifi_tcp_send(connection, request, (uint16_t)request_len))
    {
        printf("[fh] HTTP send failed connection=%u\n", connection);
        fflush(stdout);
        fh_wifi_tcp_close(connection);
        return false;
    }
    printf("[fh] HTTP request sent, bytes=%d\n", request_len);
    fflush(stdout);

    last_data = time_us_32();
    while ((uint32_t)(time_us_32() - last_data) < idle_timeout_us)
    {
        if (!fh_wifi_tcp_receive(connection, chunk, sizeof(chunk), &bytes_read))
        {
            tcp_closed = true;
            if (got_body || body_started) break;
            continue;
        }
        if (bytes_read == 0)
        {
            fh_service_msx_reads_for(10000u);
            continue;
        }
        last_data = time_us_32();
        if (body_started)
        {
            if (!fh_deliver_http_body(chunk, bytes_read, &decoder, callback, ctx))
            {
                fh_wifi_tcp_close(connection);
                return false;
            }
            got_body = true;
            if (decoder.done) break;
            continue;
        }
        for (uint16_t i = 0; i < bytes_read; ++i)
        {
            uint8_t ch = chunk[i];
            if (!body_started)
            {
                if (header_len + 1u < sizeof(headers))
                    headers[header_len++] = (char)ch;
                if ((header_state == 0 && ch == '\r') ||
                    (header_state == 1 && ch == '\n') ||
                    (header_state == 2 && ch == '\r') ||
                    (header_state == 3 && ch == '\n'))
                {
                    header_state++;
                    if (header_state == 4)
                    {
                        headers[header_len] = '\0';
                        if (fh_starts_with(headers, "HTTP/"))
                        {
                            char *space = strchr(headers, ' ');
                            if (space) status_code = atoi(space + 1);
                        }
                        printf("[fh] HTTP status=%d\n", status_code);
                        fflush(stdout);
                        if (status_code >= 300 && status_code < 400 && redirect_depth < 4u)
                        {
                            const char *location = fh_find_header_value(headers, "Location");
                            if (location)
                            {
                                char redirect_url[256];
                                uint16_t pos = 0;
                                while (*location && *location != '\r' && *location != '\n' && pos + 1u < sizeof(redirect_url))
                                    redirect_url[pos++] = *location++;
                                redirect_url[pos] = '\0';
                                fh_wifi_tcp_close(connection);
                                if (redirect_url[0] == '/')
                                {
                                    char absolute_url[320];
                                    snprintf(absolute_url, sizeof(absolute_url), "%s://%s%s",
                                             parsed.tls ? "https" : "http", parsed.host, redirect_url);
                                    return fh_http_get_url(absolute_url, callback, ctx, idle_timeout_us,
                                                           (uint8_t)(redirect_depth + 1u), response_timestamp);
                                }
                                return fh_http_get_url(redirect_url, callback, ctx, idle_timeout_us,
                                                       (uint8_t)(redirect_depth + 1u), response_timestamp);
                            }
                        }
                        if (response_timestamp &&
                            !fh_parse_http_timestamp(fh_find_header_value(headers, "Last-Modified"), response_timestamp))
                            (void)fh_parse_http_timestamp(fh_find_header_value(headers, "Date"), response_timestamp);
                        // Seed the firmware wall clock from the server's own
                        // clock. Only "Date" qualifies: "Last-Modified" is the
                        // age of the file being fetched, not the current time.
                        {
                            FILINFO server_now;
                            if (fh_parse_http_timestamp(fh_find_header_value(headers, "Date"), &server_now))
                                file_clock_set_from_fattime(((uint32_t)server_now.fdate << 16) | server_now.ftime);
                        }
                        decoder.chunked = fh_header_value_is_chunked(fh_find_header_value(headers, "Transfer-Encoding"));
                        const char *content_length = fh_find_header_value(headers, "Content-Length");
                        if (!decoder.chunked && content_length) {
                            if (!fh_parse_header_u64(content_length, &decoder.content_remaining)) {
                                printf("[fh] invalid HTTP Content-Length\n");
                                fh_wifi_tcp_close(connection);
                                return false;
                            }
                            decoder.has_content_length = true;
                        }
                        body_started = true;
                        if (i + 1u < bytes_read)
                        {
                            uint16_t body_len = (uint16_t)(bytes_read - i - 1u);
                            if (!fh_deliver_http_body(&chunk[i + 1u], body_len, &decoder, callback, ctx))
                            {
                                fh_wifi_tcp_close(connection);
                                return false;
                            }
                            got_body = true;
                        }
                        break;
                    }
                }
                else
                {
                    header_state = (ch == '\r') ? 1u : 0u;
                }
            }
        }
        if (body_started && !got_body)
            got_body = true;
        if (decoder.done) break;
    }

    fh_wifi_tcp_close(connection);
    if (!body_started)
    {
        printf("[fh] HTTP failed: no headers/body_started\n");
        fflush(stdout);
        return false;
    }
    if (decoder.chunked || decoder.has_content_length)
    {
        printf("[fh] HTTP done=%u chunked=%u content_length=%u remaining=%llu\n",
               decoder.done ? 1u : 0u,
               decoder.chunked ? 1u : 0u,
               decoder.has_content_length ? 1u : 0u,
               (unsigned long long)decoder.content_remaining);
        fflush(stdout);
        return decoder.done;
    }
    printf("[fh] HTTP done=%u got_body=%u tcp_closed=%u no_length=1\n",
           (got_body && tcp_closed) ? 1u : 0u,
           got_body ? 1u : 0u,
           tcp_closed ? 1u : 0u);
    fflush(stdout);
    return got_body && tcp_closed;
}

// --- RP2350 QMI dual-chip-select lockup mitigation -------------------------
// File Hunter operations make Core 0 access PSRAM (the 256KB catalog buffer and
// the ROM download/save regions) through the QMI. If the audio Core 1 is
// simultaneously fetching code from flash-XIP (also via the QMI), the RP2350
// can permanently lock the QMI, which hangs Core 1 forever (audio dies and is
// unrecoverable in-session).
//
// Mitigation: before any File Hunter WiFi/PSRAM work, fully quiesce the audio
// Core 1. shutdown_mp3_core1_before_rom_launch() hands the live I2S pool to
// rom_audio_handoff_pool and resets Core 1. A halted Core 1 never fetches from
// flash, so Core 0 becomes the sole QMI user and cannot trip the dual-CS
// lockup. The audio pipeline is preserved (not torn down), so the next
// ensure_mp3_core1_started() re-adopts the pool without re-running
// audio_i2s_setup() (no PIO program / shared-IRQ-handler leak on the vendored
// pico_audio_i2s singleton).
//
// (An earlier multicore_lockout-based attempt parked Core 1 around each PSRAM
// burst, but repeated multicore_lockout_start_blocking() calls hung Core 0
// waiting for the victim to acknowledge - the 2nd lockout cycle never
// completed - which froze the MSX bus. Quiescing the core avoids the lockout
// entirely.)
static void fh_quiesce_audio_for_qmi(void)
{
    if (mp3_core1_started)
        shutdown_mp3_core1_before_rom_launch();
}

static bool fh_http_get_with_timestamp(const char *path, fh_http_body_callback_t callback, void *ctx,
                                       uint32_t idle_timeout_us, FILINFO *response_timestamp)
{
    char url[256];
    bool http_ok;

    // Halt the audio core before touching WiFi/PSRAM (see note above).
    fh_quiesce_audio_for_qmi();

    if (!fh_wifi_wait_connected(FH_WIFI_CONNECT_WAIT_US))
    {
        fh_set_offline_status();
        return false;
    }

    if (fh_starts_with(path, "http://") || fh_starts_with(path, "https://"))
        http_ok = fh_http_get_url(path, callback, ctx, idle_timeout_us, 0, response_timestamp);
    else
    {
        snprintf(url, sizeof(url), "http://" FH_HOST "%s", path);
        http_ok = fh_http_get_url(url, callback, ctx, idle_timeout_us, 0, response_timestamp);
    }
    if (http_ok) esp_link_note_traffic();
    return http_ok;
}

static bool fh_http_get(const char *path, fh_http_body_callback_t callback, void *ctx,
                        uint32_t idle_timeout_us)
{
    return fh_http_get_with_timestamp(path, callback, ctx, idle_timeout_us, NULL);
}

#if __has_include("../../../../../../nexus/pico/nexus_tracker.inc")
#include "../../../../../../nexus/pico/nexus_tracker.inc"
#else
static inline void nexus_tracker_checkin_once(void) { }
#endif

typedef struct {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
    bool overflowed;
} fh_list_download_t;

static bool fh_list_body_callback(const uint8_t *data, uint16_t len, void *ctx)
{
    fh_list_download_t *download = (fh_list_download_t *)ctx;
    if (download->len + len > download->cap)
    {
        download->overflowed = true;
        return false;
    }
    memcpy(download->data + download->len, data, len);
    download->len += len;
    return true;
}

static bool fh_parse_catalog(const uint8_t *data, uint32_t len)
{
    uint16_t raw_count = 0;
    uint32_t pos = 0;
    uint32_t base_ptr;
    uint32_t string_start;

    fh_catalog_count = 0;
    fh_catalog_message = false;
    if (len < 4u) return false;

    while (pos + 4u <= len)
    {
        uint32_t name_ptr = fh_read_le32(data + pos);
        if (name_ptr == 0u) break;
        if (pos + 7u > len) return false;
        raw_count++;
        pos += 7u;
    }
    if (pos + 4u > len) return false;
    if (raw_count == 0u)
    {
        fh_catalog_loaded = true;
        return true;
    }

    base_ptr = fh_read_le32(data);
    string_start = pos + 4u;
    pos = 0;
    for (uint16_t i = 0; i < raw_count && fh_catalog_count < FH_MAX_RESULTS; ++i, pos += 7u)
    {
        uint32_t name_ptr = fh_read_le32(data + pos);
        uint32_t name_offset;
        uint32_t source;
        uint16_t out = 0;

        if (name_ptr < base_ptr) continue;
        name_offset = string_start + (name_ptr - base_ptr);
        if (name_offset >= len) continue;

        memset(&fh_catalog[fh_catalog_count], 0, sizeof(fh_catalog[fh_catalog_count]));
        source = name_offset;
        while (source < len && data[source] != 0u && out < ROM_NAME_MAX)
            fh_catalog[fh_catalog_count].name[out++] = (char)data[source++];
        fh_catalog[fh_catalog_count].name[out] = '\0';
        fh_catalog[fh_catalog_count].size_kb = fh_read_le16(data + pos + 4u);
        if (fh_catalog[fh_catalog_count].name[0] != '\0')
            fh_catalog_count++;
    }

    fh_catalog_loaded = true;
    return true;
}

// Copies the MSX-supplied query and catalog type out of the shared buffer. An
// empty query is a meaningful value here: it selects the latest-releases
// endpoint, so it must not be replaced with a name filter. The type byte sits
// after the query text and is captured with it, so a later download always uses
// the catalog its index came from. Kept out of line so it stays in flash rather
// than growing the RAM-resident command handlers that call it.
static void __noinline fh_copy_query_from_buffer(char *out, size_t out_size)
{
    size_t i;
    fh_active_type = (fh_query[FH_QUERY_TYPE_OFFSET] == FH_TYPE_DSK) ? FH_TYPE_DSK : FH_TYPE_ROM;
    if (out_size == 0) return;
    for (i = 0; i + 1u < out_size && i < FH_QUERY_TYPE_OFFSET; ++i)
    {
        char ch = (char)fh_query[i];
        if (ch == '\0') break;
        out[i] = ch;
    }
    out[i] = '\0';
}

static bool fh_fetch_catalog(const char *query)
{
    char path[192];

    if (!fh_prepare_list_region()) return false;

    fh_list_download_t download = { fh_list_region.ptr, 0, fh_list_region.size, false };

    fh_build_http_path(path, sizeof(path), query, fh_active_type, -1);
    if (!fh_http_get(path, fh_list_body_callback, &download, 3000000u))
    {
        if (download.overflowed)
        {
            fh_set_catalog_message("Too many results. Refine search");
            return true;
        }
        return false;
    }
    return fh_parse_catalog(download.data, download.len);
}

#define FH_DOWNLOAD_PATH_SIZE (FH_DOWNLOAD_DIR_MAX + ROM_NAME_MAX + 6u)

typedef struct {
    bool metadata_done;
    bool size_exact;
    bool file_open;
    bool failed;
    char metadata_line[128];
    uint8_t metadata_len;
    uint64_t expected_size;
    FSIZE_t written;
    uint16_t fallback_size_kb;
    char path[FH_DOWNLOAD_PATH_SIZE];
    char temp_path[FH_DOWNLOAD_PATH_SIZE + 5u];
} fh_sd_download_t;

static bool fh_parse_download_size(const char *line, uint16_t fallback_size_kb,
                                   uint64_t *size, bool *exact)
{
    const char *ptr = strstr(line, "size:");
    if (!ptr)
    {
        ptr = line;
        while (*ptr == ' ' || *ptr == '\t') ptr++;
        if (!(strlen(ptr) >= 5u && tolower((unsigned char)ptr[0]) == 's' &&
            tolower((unsigned char)ptr[1]) == 'i' &&
            tolower((unsigned char)ptr[2]) == 'z' &&
            tolower((unsigned char)ptr[3]) == 'e' && ptr[4] == ':'))
            ptr = NULL;
    }
    *exact = ptr != NULL;
    *size = (uint64_t)fallback_size_kb * 1024u;
    if (ptr)
    {
        ptr += 5;
        while (*ptr == ' ' || *ptr == '\t') ptr++;
        if (!isdigit((unsigned char)*ptr)) return false;
        errno = 0;
        *size = strtoull(ptr, NULL, 10);
        if (errno == ERANGE || *size > (uint64_t)(FSIZE_t)-1) return false;
    }
    return true;
}

static uint16_t fh_download_percent(uint64_t written, uint64_t expected)
{
    if (expected == 0u) return 0;
    if (written >= expected) return 100;
    uint16_t low = 0;
    uint16_t high = 100;
    while (low + 1u < high) {
        uint16_t percent = (uint16_t)((low + high) / 2u);
        uint64_t threshold = (expected / 100u) * percent +
                             ((expected % 100u) * percent + 99u) / 100u;
        if (written >= threshold) low = percent;
        else high = percent;
    }
    return low;
}

static bool fh_sd_download_body_callback(const uint8_t *data, uint16_t len, void *ctx)
{
    fh_sd_download_t *download = (fh_sd_download_t *)ctx;
    const uint8_t *ptr = data;
    uint16_t remaining = len;

    while (!download->metadata_done && remaining > 0u)
    {
        uint8_t ch = *ptr++;
        remaining--;
        if (ch == '\n')
        {
            download->metadata_line[download->metadata_len] = '\0';
            if (!fh_parse_download_size(download->metadata_line, download->fallback_size_kb,
                                        &download->expected_size, &download->size_exact))
            {
                fh_copy_status_prefix("Download failed: invalid size");
                download->failed = true;
                return false;
            }
            fatfs_set_fattime_override(file_download_fattime(((uint32_t)fh_download_timestamp.fdate << 16) |
                                                             fh_download_timestamp.ftime));
            FRESULT fr = f_open(&fh_download_file, download->temp_path, FA_CREATE_ALWAYS | FA_WRITE);
            if (fr != FR_OK) {
                snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Save open failed: %u", (unsigned)fr);
                download->failed = true;
                return false;
            }
            download->file_open = true;
            download->metadata_done = true;
            fh_progress_percent = 0;
            break;
        }
        if (ch != '\r') {
            if (download->metadata_len + 1u >= sizeof(download->metadata_line)) {
                fh_copy_status_prefix("Download failed: metadata");
                download->failed = true;
                return false;
            }
            download->metadata_line[download->metadata_len++] = (char)ch;
        }
    }

    if (!download->metadata_done)
        return true;

    if (remaining > 0u)
    {
        if ((uint64_t)remaining > (uint64_t)(FSIZE_t)-1 - download->written ||
            (download->size_exact && (download->written > download->expected_size ||
             remaining > download->expected_size - download->written))) {
            fh_copy_status_prefix("Download exceeds file size");
            download->failed = true;
            return false;
        }
        UINT written = 0;
        sd_activity_note();
        FRESULT fr = f_write(&fh_download_file, ptr, remaining, &written);
        if (fr != FR_OK || written != remaining) {
            if (fr == FR_OK) fh_copy_status_prefix("microSD full. Press key.");
            else snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Save write failed: %u", (unsigned)fr);
            download->failed = true;
            return false;
        }
        download->written += written;
    }

    fh_progress_percent = fh_download_percent(download->written, download->expected_size);
    fh_service_msx_reads();
    return true;
}

static bool fh_filename_has_extension(const char *filename, const char *ext3)
{
    size_t len = strlen(filename);
    const char *ext;
    if (len < 4u) return false;
    ext = filename + len - 4u;
    return ext[0] == '.' &&
           tolower((unsigned char)ext[1]) == ext3[0] &&
           tolower((unsigned char)ext[2]) == ext3[1] &&
           tolower((unsigned char)ext[3]) == ext3[2];
}

// Kept out of line to avoid growing the RAM-resident command handler.
static bool __noinline fh_build_download_path(const char *name, uint8_t type, const char *dir, char *path, size_t path_size)
{
    char filename[ROM_NAME_MAX + 5u];
    size_t out = 0;
    bool dsk = (type == FH_TYPE_DSK);

    if (!path || path_size == 0u) return false;
    if (!name || *name == '\0') name = "FILEHUNT";

    for (size_t i = 0; name[i] != '\0' && out + 1u < sizeof(filename); ++i)
    {
        unsigned char ch = (unsigned char)name[i];
        if (ch < 32u || ch == '/' || ch == '\\' || ch == ':' || ch == '*' ||
            ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|')
        {
            ch = '_';
        }
        filename[out++] = (char)ch;
    }

    while (out > 0u && (filename[out - 1u] == ' ' || filename[out - 1u] == '.'))
        --out;

    if (out == 0u)
    {
        memcpy(filename, "FILEHUNT", 8u);
        out = 8u;
    }

    filename[out] = '\0';
    if (!fh_filename_has_extension(filename, dsk ? "dsk" : "rom") && out + 4u < sizeof(filename))
    {
        memcpy(filename + out, dsk ? ".DSK" : ".ROM", 5u);
    }

    int length = snprintf(path, path_size, "%s/%s", strcmp(dir, "/") == 0 ? "" : dir, filename);
    return length > 0 && (size_t)length < path_size;
}

static bool fh_publish_download(const fh_sd_download_t *download)
{
    char backup[FH_DOWNLOAD_PATH_SIZE + 5u];
    FRESULT fr = f_rename(download->temp_path, download->path);
    if (fr == FR_EXIST) {
        snprintf(backup, sizeof(backup), "%s.bak", download->path);
        fr = f_rename(download->path, backup);
        if (fr != FR_OK) {
            snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Replace failed: %u", (unsigned)fr);
            return false;
        }
        fr = f_rename(download->temp_path, download->path);
        if (fr != FR_OK) {
            FRESULT restore = f_rename(backup, download->path);
            printf("[fh] publish failed %u, restore %u: %s\n", (unsigned)fr, (unsigned)restore, backup);
            fh_copy_status_prefix(restore == FR_OK ? "Save rename failed" : "Save failed; .bak kept");
            return false;
        }
        FRESULT cleanup = f_unlink(backup);
        if (cleanup != FR_OK) {
            printf("[fh] backup cleanup failed %u: %s\n", (unsigned)cleanup, backup);
            fh_copy_status_prefix("Saved; remove .bak. Press key.");
            return true;
        }
    }
    if (fr != FR_OK) {
        snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Save rename failed: %u", (unsigned)fr);
        return false;
    }
    // No text on a clean save: the menu goes straight to the ROM screen.
    fh_wifi_status_text[0] = '\0';
    return true;
}

// When the selected entry is in the download folder, mark it as the entry the
// next microSD list opens on, so the menu can show its ROM screen. It reuses the
// last-selection restore without writing it to the card.
static bool __noinline fh_select_downloaded(void)
{
    char path[FH_DOWNLOAD_PATH_SIZE];
    char dir[FH_DOWNLOAD_DIR_MAX + 1u];
    bool dir_missing = false;
    FILINFO info;

    ctrl_ack_value = 0;
    if (fh_selected_index >= fh_catalog_count) return false;
    fh_quiesce_audio_for_qmi();
    if (!sd_mount_card()) return false;
    fh_download_dir_resolve(dir, &dir_missing);
    if (!fh_build_download_path(fh_catalog[fh_selected_index].name, fh_active_type, dir, path, sizeof(path)) ||
        strlen(path) >= sizeof(last_selection_path) ||
        f_stat(path, &info) != FR_OK || (info.fattrib & AM_DIR) != 0) {
        return false;
    }
    // Only files the microSD list shows can be selected there.
    if (fh_active_type == FH_TYPE_DSK
            ? !dsk_support_available() || !dsk_size_supported((uint32_t)info.fsize)
            : info.fsize < MIN_ROM_SIZE) {
        return false;
    }
    last_selection_source = SOURCE_MODE_SD;
    strcpy(last_selection_path, path);
    split_last_selection_dir();
    last_selection_restore_pending = true;
    last_selection_unsaved = true;
    return true;
}

static bool fh_download_selected(void)
{
    char path[192];
    char save_dir[FH_DOWNLOAD_DIR_MAX + 1u];
    bool dir_missing = false;
    fh_sd_download_t download;
    fh_wifi_status_text[0] = '\0';
    if (fh_selected_index >= fh_catalog_count) {
        fh_copy_status_prefix("Invalid download selection");
        printf("[fh] invalid download index %u\n", (unsigned)fh_selected_index);
        return false;
    }
    fh_quiesce_audio_for_qmi();
    if (!sd_mount_card()) {
        fh_copy_status_prefix("No microSD card. Press key.");
        printf("[fh] microSD mount failed\n");
        return false;
    }

    fh_build_http_path(path, sizeof(path), fh_active_query, fh_active_type, (int)fh_selected_index);
    memset(&download, 0, sizeof(download));
    memset(&fh_download_timestamp, 0, sizeof(fh_download_timestamp));
    fh_download_dir_resolve(save_dir, &dir_missing);
    if (!fh_build_download_path(fh_catalog[fh_selected_index].name, fh_active_type, save_dir,
                                download.path, sizeof(download.path))) {
        fh_copy_status_prefix("Invalid download filename");
        printf("[fh] download path does not fit\n");
        return false;
    }
    snprintf(download.temp_path, sizeof(download.temp_path), "%s.part", download.path);
    download.fallback_size_kb = fh_catalog[fh_selected_index].size_kb;
    fh_progress_percent = 0;
    bool http_ok = fh_http_get_with_timestamp(path, fh_sd_download_body_callback, &download, 20000000u,
                                              &fh_download_timestamp);
    bool ok = http_ok && download.metadata_done && !download.failed && download.written != 0u &&
              (!download.size_exact || download.written == download.expected_size);
    if (!ok && !download.failed) {
        if (!http_ok)
            snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Download failed: TCP %u %u%%",
                     (unsigned)fh_tcp_last_error, (unsigned)fh_progress_percent);
        else if (!download.metadata_done)
            fh_copy_status_prefix("Download failed: no metadata");
        else
            fh_copy_status_prefix("Download failed: incomplete file");
    }
    if (ok && fh_active_type == FH_TYPE_DSK &&
        (download.written > UINT32_MAX || !dsk_size_supported((uint32_t)download.written))) {
        fh_copy_status_prefix("Unsupported DSK size. Press key.");
        ok = false;
    }
    if (ok) {
        fh_result = FH_RESULT_SAVING;
        fh_copy_status_prefix("Finalizing microSD file...");
        fh_service_msx_reads_for(250000u);
        FRESULT fr = f_close(&fh_download_file);
        if (fr != FR_OK) {
            snprintf(fh_wifi_status_text, sizeof(fh_wifi_status_text), "Save close failed: %u", (unsigned)fr);
            ok = false;
        } else {
            download.file_open = false;
            ok = fh_publish_download(&download);
        }
    }
    if (download.file_open) {
        FRESULT fr = f_close(&fh_download_file);
        if (fr != FR_OK) printf("[fh] cleanup close failed: %u\n", (unsigned)fr);
    }
    fatfs_set_fattime_override(0u);
    if (ok) {
        fh_progress_percent = 100;
        // 1 makes the menu open the ROM screen of the saved file.
        fh_result = fh_select_downloaded() ? 1u : 0u;
        if (dir_missing) {
            fh_copy_status_prefix("Saved in root: folder gone. Press key.");
        } else if (!fh_result && !fh_wifi_status_text[0]) {
            fh_copy_status_prefix("Saved to microSD. Press key.");
        }
    } else {
        FRESULT fr = f_unlink(download.temp_path);
        if (fr != FR_OK && fr != FR_NO_FILE && fr != FR_NO_PATH) {
            printf("[fh] partial file cleanup failed %u: %s\n", (unsigned)fr, download.temp_path);
        }
        printf("[fh] %s\n", fh_wifi_status_text);
        fh_result = 0;
    }
    return ok;
}

static void __not_in_flash_func(fh_build_page_buffer)(void)
{
    memset(page_buffer, 0, FH_RECORD_SIZE * FH_FILES_PER_PAGE);
    uint16_t start = (uint16_t)fh_page_index * FH_FILES_PER_PAGE;
    for (uint16_t row = 0; row < FH_FILES_PER_PAGE; row++)
    {
        uint16_t idx = start + row;
        if (idx >= fh_catalog_count)
            break;
        uint8_t *dst = &page_buffer[row * FH_RECORD_SIZE];
        strncpy((char *)dst, fh_catalog[idx].name, ROM_NAME_MAX);
        dst[FH_RECORD_FLAG_OFFSET] = fh_catalog_message ? FH_RECORD_FLAG_MESSAGE : 0u;
        uint16_t size_kb = fh_catalog[idx].size_kb;
        dst[FH_RECORD_SIZE_OFFSET] = (uint8_t)(size_kb & 0xFFu);
        dst[FH_RECORD_SIZE_OFFSET + 1u] = (uint8_t)((size_kb >> 8) & 0xFFu);
    }
}

static void __not_in_flash_func(fh_copy_status_prefix)(const char *prefix)
{
    uint16_t i = 0;
    while (i + 1u < FH_STATUS_TEXT_SIZE && prefix[i] != '\0')
    {
        fh_wifi_status_text[i] = prefix[i];
        ++i;
    }
    fh_wifi_status_text[i] = '\0';
}

static void __not_in_flash_func(fh_set_offline_status)(void)
{
    fh_copy_status_prefix("Offline");
}
