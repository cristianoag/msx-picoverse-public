// Simulated ESP-01 (UNAPI ESP8266 firmware) for the host test and the openMSX
// device: it reads the engine's requests, answers them after a configurable
// delay through a UART of limited speed, and serves HTTP streams made from a
// local MP3 file.
//
// Hosts / URLs it knows:
//   radio.test (10.0.0.1)
//     /stream.mp3     ICY stream, metaint 8192, icy-name "Test FM", titles
//                     "Artist One - Song A", "Artist Two - Song B", ... changing
//     /plain          stream without metadata
//     /redirect       302 to http://radio2.test:8000/live
//     /relative       302 to /stream.mp3
//     /list.pls       audio/x-scpls body pointing at /stream.mp3
//     /aac            content-type audio/aacp
//     /missing        404
//   wsrv.nl (10.0.0.12): the image proxy: ?...&url=<a logo or a cover> answers logo.jpg (a
//     station's logo) or art.jpg (a cover) from host_esp_logo_dir; a .txt: 404 (no picture)
//   itunes.apple.com (10.0.0.13): /search?term=: "Artist One ..." has a cover, the rest none
//   radio2.test (10.0.0.2) port 8000  /live  plain stream
//   secure.test (10.0.0.3)            TLS only, /stream.mp3
//   all.api.radio-browser.info, de1.api.radio-browser.info (10.0.0.4) and
//   nl1.api.radio-browser.info (10.0.0.5): a small Radio Browser API
//     /json/countries           a few countries (UTF-8 escapes, one empty)
//     /json/stations/search     stations by country / tag / order, with AAC,
//                               HLS, broken and over-long ones mixed in;
//                               tag=many gives 150 stations
//     /json/url/<uuid>          counts a click
//     /json/stations/byuuid/<uuid>, /json/stations/byurl?url=   one station
//       (Test FM's favicon is /logo.png, Radio Two Live's /logo.jpg, Plain "Quoted" Radio's /logo.txt)
//   ip-api.com (10.0.0.6)                     /json/?fields=...  Amsterdam by IP
//   geocoding-api.open-meteo.com (10.0.0.7)   /v1/search?name=   places by name
//   api.open-meteo.com (10.0.0.8)             /v1/forecast?...   offset and weather now
//   query1/2.finance.yahoo.com (10.0.0.10/11) /v8/finance/spark?symbols=   prices (https only, 20 symbols)
//   (these three and the Radio Browser send a Date header: host_esp_date_base + time)
//   pc.test (10.0.0.14) port 8765: PicoAmp for Windows' MSX link
//     /stream.mp3     as radio.test's, with "X-PicoAmp: 1" (icy-name "PicoAmp on PC")
//     /cmd?k=...      a key (counted: host_esp_link_keys, host_esp_last_link_key)
//     /cover.jpg?n=   art.jpg (counted: host_esp_link_covers)
//     /screen         its screen (X-PicoAmp: 2): a V line every 40 ms (band b at level b + 1), a T line
//                     every 500 ms (host_esp_screen_ms from the start, 200 s long, playing unless
//                     host_esp_screen_paused), and an S line at once and every 8 s (the next of titles[])
//   Sonos speakers (by their address, port 1400; the SSDP search over UDP finds 10.0.0.20 and .21):
//     10.0.0.20 "Living Room" (RINCON_A, one speaker, a queue of songs), 10.0.0.21 "Kitchen" (RINCON_B,
//     leads a group with "Dining Room", 10.0.0.22, RINCON_C; plays a station); a bonded one and a bridge
//     are in the zone groups too. SOAP: GetZoneGroupState, Get/Set of the transport, position, play mode,
//     group volume and mute, Play, Pause (a station: an error), Stop, Next, Previous, Seek. What they were
//     told: host_esp_sonos_log. host_esp_sonos_udp = false: no UDP (an older ESP firmware)
//     /music/list?path=   its music folder: (top) "Albums", "Caf\xc3\xa9", Sine.mp3, Tone.wav, cover.jpg;
//                         Albums: VBR.mp3, Long.mp3
//     /music/file?path=   a song (cbr128_v23, tone, vbr_v24, long192 from the assets), Range: 206
//                         (host_esp_music_ranges, host_esp_last_range); at host_esp_music_bps
//   10.0.0.30 port 8200: "Home NAS", a DLNA media server (the SSDP search for MediaServer finds it and
//     10.0.0.31, a router without a ContentDirectory): /rootDesc.xml, ContentDirectory Browse at
//     /ctl/ContentDir (relative in the description): 0 has "Music" (64), "Caf\xc3\xa9 & Bar" (65), three
//     items (an MP3, a FLAC: left out, one with a FLAC and an MP3 address); 64 has 150 MP3 items (pages);
//     /MediaItems/1.mp3 cbr128_v23 (Range)
//   anything else: DNS error

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "../pva_internal.h"

// ---------------- configuration (tests change these) ----------------
bool     host_esp_present = true;
const char *host_esp_logo_dir = "assets";
uint32_t host_esp_logo_gets;                // requests for a logo
bool     host_esp_logo_stall;               // the image proxy sends its headers, then nothing
uint32_t host_esp_itunes_asks;              // questions to the iTunes search
uint32_t host_esp_lrclib_asks;              // questions to LRCLIB
char     host_esp_last_lrclib[300];
uint32_t host_esp_link_keys, host_esp_link_covers, host_esp_link_big;   // the MSX link (pc.test)
bool     host_esp_screen_paused;
bool     host_esp_sonos_udp = true;
char     host_esp_sonos_log[4000];
uint32_t host_esp_sonos_asks;
bool     host_esp_sonos_joined;             // Dining Room's group: Living Room leads it now (RINCON_C answers x-rincon:RINCON_A)
char     host_esp_last_link_key[40];
char     host_esp_last_itunes[200];
char     host_esp_last_wsrv[400];              // the last request to the image proxy
uint8_t  host_esp_wifi_state = 2;           // NET_STATE answer, 2 = connected
uint32_t host_esp_uart_bpms = 86;           // 859372 baud / 10 bits / 1000
uint32_t host_esp_server_bps = 24000;       // server sends this many bytes/s (128 kbit/s = 16000)
uint32_t host_esp_latency_ms = 2;           // answer delay of the ESP
uint32_t host_esp_dns_ms = 40;
uint32_t host_esp_open_ms = 60;
uint32_t host_esp_tls_ms = 1800;
uint32_t host_esp_rcv_limit = 1024;         // most data bytes in one TCP_RCV answer
uint32_t host_esp_drop_after = 0;           // close each stream after this many body bytes (0 = never)
uint32_t host_esp_stall_at = 0;             // pause the server at this body byte ...
uint32_t host_esp_stall_ms = 0;             // ... for this long
size_t   host_stream_ram_size = 128u * 1024u;
uint32_t host_esp_rtt_ms = 0;               // > 0: TCP window limit (2144 bytes per round trip)
bool     host_esp_close_silent = true;      // as the real ESP: TCP_RCV of a closed connection
                                            // answers "no data", only TCP_STATE tells the close
uint32_t host_esp_state_asks;
uint32_t host_esp_delay_next_rcv;           // > 0: the next TCP_RCV answer comes this late (once)
bool     host_esp_api_http_silent = false;  // the API takes HTTP connections and never answers (HTTPS works)
bool     host_esp_api_down = false;         // 10.0.0.4 refuses connections (a mirror must be used)
bool     host_esp_api_all_down = false;     // all API servers refuse
uint32_t host_esp_api_bps = 20000;          // API reply speed
uint32_t host_esp_clicks;
uint32_t host_esp_music_ranges;             // Range requests of the PC's and the NAS's songs
uint32_t host_esp_music_bps = 64000;
uint32_t host_esp_browses;                  // ContentDirectory Browse requests
char     host_esp_last_range[40];
char     host_esp_last_browse[200];
char     host_esp_last_click[48];
char     host_esp_last_api[300];
long long host_esp_date_base = 1793303100LL;    // Date headers: 2026-10-29 19:45:00 UTC + the time
bool     host_esp_web_down = false;         // 10.0.0.6..8 refuse connections
bool     host_esp_range = true;             // news.test/big answers Range with 206
uint32_t host_esp_ranges;                   // Range requests news.test had
uint32_t host_esp_redirs;                   // requests for secure.test/go (a redirect)
uint32_t host_esp_web_requests;
uint32_t host_esp_yahoo_requests;           // quote requests query1/2.finance.yahoo.com had
uint32_t host_esp_yahoo_symbols;            // symbols in the last one
bool     host_esp_yahoo_down1;              // query1 answers 503 (query2 works)
int      host_esp_yahoo_move;               // the prices move by this many cents
char     host_esp_last_agent[100];
char     host_esp_last_web[600];

// statistics for the checks
uint32_t host_esp_opens, host_esp_closes, host_esp_tls_opens, host_esp_requests, host_esp_rcvs;
char     host_esp_last_sni[64];
char     host_esp_last_get[300];
uint32_t host_esp_rx_dropped;               // bytes the engine never read (stray)

// ---------------- audio source ----------------
static uint8_t *src;
static size_t   src_len;

int host_esp_load_audio(const char *mp3_path)
{
    FILE *f = fopen(mp3_path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    free(src);
    src = malloc((size_t)n);
    src_len = fread(src, 1, (size_t)n, f) ;
    fclose(f);
    // skip an ID3v2 tag: a stream starts with frames
    if (src_len > 10 && !memcmp(src, "ID3", 3))
    {
        size_t t = 10u + (((size_t)src[6] & 0x7F) << 21 | ((size_t)src[7] & 0x7F) << 14 | ((size_t)src[8] & 0x7F) << 7 | (src[9] & 0x7F));
        if (t < src_len) { memmove(src, src + t, src_len - t); src_len -= t; }
    }
    return 0;
}

// the /aac station's sound: ADTS frames (an .aac file)
static uint8_t *asrc;
static size_t   asrc_len;
int host_esp_load_aac(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    free(asrc);
    asrc = malloc((size_t)n);
    asrc_len = fread(asrc, 1, (size_t)n, f);
    fclose(f);
    return 0;
}

// ---------------- byte queues ----------------
typedef struct { uint8_t *b; size_t len, cap; } bq_t;
static void bq_put(bq_t *q, const void *p, size_t n)
{
    if (q->len + n > q->cap) { q->cap = (q->len + n) * 2 + 256; q->b = realloc(q->b, q->cap); }
    memcpy(q->b + q->len, p, n);
    q->len += n;
}
static void bq_drop(bq_t *q, size_t n) { if (n > q->len) n = q->len; memmove(q->b, q->b + n, q->len - n); q->len -= n; }

// pending answers: released to the UART at 'at'
typedef struct ans { uint32_t at; bq_t data; struct ans *next; } ans_t;
static ans_t *answers;
static bq_t uart_rx;            // bytes on their way to the engine (already "on the wire")
static bq_t tx;                 // request bytes from the engine
static bool owned;
static uint32_t now_ms;

static void answer(uint32_t delay, uint8_t fn, uint8_t rc, const void *p, size_t n)
{
    ans_t *a = calloc(1, sizeof *a);
    a->at = now_ms + delay;
    uint8_t h[4] = { fn, rc, (uint8_t)(n >> 8), (uint8_t)n };
    bq_put(&a->data, h, 4);
    if (rc == 0 && n) bq_put(&a->data, p, n);
    ans_t **pp = &answers;
    while (*pp) pp = &(*pp)->next;
    *pp = a;
}

// ---------------- connections / HTTP servers ----------------
typedef struct
{
    bool     used, tls, udp;
    uint8_t  ip[4];
    uint16_t port;
    bq_t     reqbuf;
    bool     got_request;
    bq_t     out;               // bytes the server has sent (TCP receive buffer of the ESP)
    // stream generator
    int      kind;              // 0 none, 1 icy, 2 plain, 3 fixed body (headers+body in out already)
    uint32_t metaint, until_meta, title_no, meta_count;
    size_t   src_pos;
    bool     aac;                       // (/aac: the AAC source's ADTS frames)
    uint32_t body_sent;
    double   credit;
    bool     closed;            // server closed (after the data in 'out')
    uint32_t stall_until;
    bq_t     pend;              // kind 4: reply that trickles out at host_esp_api_bps
    uint32_t scr_ms, scr_t_ms, scr_song_ms;   // kind 5: the MSX link's screen (pc.test/screen): when it last sent
} conn_t;
static conn_t conns[5];         // 1..4

static const char *titles[] = { "Artist One - Song A", "Artist Two - Song B", "Caf\xc3\xa9 Trio - Song C" };

static void http_reply(conn_t *c, const char *head, const char *body)
{
    bq_put(&c->out, head, strlen(head));
    if (body) bq_put(&c->out, body, strlen(body));
    c->kind = 3;
    c->closed = true;
}

// ---------------- the Radio Browser API ----------------
typedef struct { const char *name, *url, *codec, *country, *tags; int bitrate, hls, ok; } st_t;
static const st_t stations[] = {
    { "Test FM", "http://radio.test/stream.mp3", "MP3", "The Netherlands", "pop,80s,rock", 128, 0, 1 },
    { "Radio Two Live", "http://radio2.test:8000/live", "MP3", "Germany", "jazz,smooth jazz", 128, 0, 1 },
    { "  Plain \\\"Quoted\\\" Radio", "http://radio.test/plain", "mp3", "The Netherlands", "jazz,90s", 128, 0, 1 },
    { "Caf\\u00e9 AAC", "http://radio.test/aac", "AAC+", "Germany", "jazz", 64, 0, 1 },
    { "HLS One", "http://radio.test/hls.m3u8", "MP3", "Germany", "pop", 128, 1, 1 },
    { "Broken FM", "http://radio.test/stream.mp3", "MP3", "Germany", "pop,jazz", 128, 0, 0 },
    { "Secure Jazz", "https://secure.test/stream.mp3", "MP3", "C\\u00f4te D'ivoire", "jazz,80s", 192, 0, 1 },
    { "NC Secure", "https://secure.test/stream.mp3", "MP3", "New Caledonia", "pacific", 128, 0, 1 },
    { "NC Plain", "http://radio.test/plain", "MP3", "New Caledonia", "pacific", 128, 0, 1 },
    { "NC Live", "http://radio2.test:8000/live", "MP3", "New Caledonia", "pacific", 128, 0, 1 },
    { "Long URL", "http://radio.test/stream.mp3?xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", "MP3", "Germany", "pop", 128, 0, 1 },
};

static const char *favicon(const st_t *t)
{
    if (!strcmp(t->url, "http://radio.test/stream.mp3") && !strcmp(t->name, "Test FM")) return "http:\\/\\/radio.test\\/logo.png";
    if (!strcmp(t->url, "http://radio2.test:8000/live")) return "http://radio.test/logo.jpg";
    if (!strcmp(t->url, "http://radio.test/plain") && t->name[0] == ' ') return "http://radio.test/logo.txt";
    return "";
}

static void station_json(bq_t *b, const st_t *t, int i)
{
    char j[1200];
    int n = snprintf(j, sizeof j,
        "{\"changeuuid\":\"c-%d\",\"stationuuid\":\"9617a958-0601-11e8-ae97-52543be04c%02d\",\"serveruuid\":null,"
        "\"name\":\"%s\",\"url\":\"%s\",\"url_resolved\":\"%s\",\"homepage\":\"http://x.test/\",\"favicon\":\"%s\","
        "\"tags\":\"%s\",\"country\":\"%s\",\"countrycode\":\"XX\",\"iso_3166_2\":null,\"state\":\"\","
        "\"language\":\"dutch,english\",\"languagecodes\":\"nl\",\"votes\":%d,\"lastchangetime\":\"2024-01-01 10:00:00\","
        "\"codec\":\"%s\",\"bitrate\":%d,\"hls\":%d,\"lastcheckok\":%d,\"clickcount\":%d,\"clicktrend\":-1,"
        "\"ssl_error\":0,\"geo_lat\":52.1,\"geo_long\":-4.5e0,\"has_extended_info\":false}",
        i, i % 100, t->name, t->url, t->url, favicon(t), t->tags, t->country, 100 - i, t->codec, t->bitrate, t->hls, t->ok, 1000 - i);
    bq_put(b, j, (size_t)n);
}

static void date_hdr(char *out, size_t size);
static void api(conn_t *c, const char *path)
{
    bq_t b = { 0 };
    snprintf(host_esp_last_api, sizeof host_esp_last_api, "%s", path);
    bool clen = c->ip[3] == 5;              // the second server always sends Content-Length
    if (!strncmp(path, "/json/countries", 15))
    {
        const char *j = "[{\"name\":\"C\\u00f4te D'ivoire\",\"iso_3166_1\":\"CI\",\"stationcount\":12},\n"
                        " {\"name\":\"Germany\",\"iso_3166_1\":\"DE\",\"stationcount\":3210},\n"
                        " {\"name\":\"New Caledonia\",\"iso_3166_1\":\"NC\",\"stationcount\":3},\n"
                        " {\"name\":\"Nowhere\",\"iso_3166_1\":\"NO\",\"stationcount\":0},\n"
                        " {\"name\":\"The Netherlands\",\"iso_3166_1\":\"NL\",\"stationcount\":987}]";
        bq_put(&b, j, strlen(j));
    }
    else if (!strncmp(path, "/json/stations/search?", 22))
    {
        const char *q = path + 22;
        char country[64] = "", tag[64] = "";
        const char *p;
        if ((p = strstr(q, "country=")) && (p == q || p[-1] == '&')) sscanf(p + 8, "%63[^&]", country);
        if ((p = strstr(q, "tag="))) sscanf(p + 4, "%63[^&]", tag);
        char name[64] = "";
        if ((p = strstr(q, "name=")) && (p == q || p[-1] == '&')) sscanf(p + 5, "%63[^&]", name);
        for (char *s2 = name, *d = name; ; )
        {
            if (*s2 == '%' && s2[1] && s2[2]) { char h[3] = { s2[1], s2[2], 0 }; *d++ = (char)strtol(h, NULL, 16); s2 += 3; }
            else if (!(*d++ = *s2++)) break;
        }
        // undo the URL encoding
        for (char *s2 = country, *d = country; ; )
        {
            if (*s2 == '%' && s2[1] && s2[2]) { char h[3] = { s2[1], s2[2], 0 }; *d++ = (char)strtol(h, NULL, 16); s2 += 3; }
            else if (!(*d++ = *s2++)) break;
        }
        for (char *s2 = tag, *d = tag; ; )
        {
            if (*s2 == '%' && s2[1] && s2[2]) { char h[3] = { s2[1], s2[2], 0 }; *d++ = (char)strtol(h, NULL, 16); s2 += 3; }
            else if (!(*d++ = *s2++)) break;
        }
        bq_put(&b, "[", 1);
        int n = 0;
        int limit = 100000, offset = 0;
        if ((p = strstr(q, "limit="))) limit = atoi(p + 6);
        if ((p = strstr(q, "offset="))) offset = atoi(p + 7);
        if (!strcmp(tag, "many") || !strcmp(tag, "rock"))
        {
            // 150 stations, in pages (limit / offset)
            for (int i = offset; i < 150 && i < offset + limit; i++)
            {
                char nm[40];
                snprintf(nm, sizeof nm, "%s Station %03d", tag[0] == 'r' ? "Rock" : "Many", i);
                char su[48];
                snprintf(su, sizeof su, "http://radio.test/plain?n=%03d", i);
                st_t t = { nm, su, "MP3", "Germany", tag, 128, 0, 1 };
                if (n++) bq_put(&b, ",", 1);
                station_json(&b, &t, i);
            }
        }
        else
            for (int i = 0; i < (int)(sizeof stations / sizeof stations[0]); i++)
            {
                const st_t *t = &stations[i];
                char cj[64];
                // the country in the table is JSON-escaped: compare the escape of 'country'
                snprintf(cj, sizeof cj, "%s", t->country);
                if (!strcmp(cj, "C\\u00f4te D'ivoire")) snprintf(cj, sizeof cj, "C\xc3\xb4te D'ivoire");
                if (country[0] && strcmp(country, cj)) continue;
                if (tag[0] && !strstr(t->tags, tag)) continue;
                if (name[0])                    // a part of the name, any case
                {
                    char a[200], b2[64];
                    size_t k;
                    for (k = 0; t->name[k] && k < sizeof a - 1; k++) a[k] = (char)tolower((unsigned char)t->name[k]);
                    a[k] = 0;
                    for (k = 0; name[k] && k < sizeof b2 - 1; k++) b2[k] = (char)tolower((unsigned char)name[k]);
                    b2[k] = 0;
                    if (!strstr(a, b2)) continue;
                }
                if (n++) bq_put(&b, ",", 1);
                station_json(&b, t, i);
            }
        bq_put(&b, "]", 1);
    }
    else if (!strncmp(path, "/json/stations/byuuid/", 22) || !strncmp(path, "/json/stations/byurl?url=", 25))
    {
        char want[300] = "";
        const char *q = path[15] == 'u' ? path + 22 : path + 25;
        size_t k = 0;
        for (; *q && *q != '&' && k + 1 < sizeof want; q++)
        {
            if (*q == '%' && q[1] && q[2]) { char h[3] = { q[1], q[2], 0 }; want[k++] = (char)strtol(h, NULL, 16); q += 2; }
            else want[k++] = *q;
        }
        want[k] = 0;
        bq_put(&b, "[", 1);
        for (int i = 0; i < (int)(sizeof stations / sizeof stations[0]); i++)
        {
            char u[64];
            snprintf(u, sizeof u, "9617a958-0601-11e8-ae97-52543be04c%02d", i % 100);
            if (path[15] == 'u' ? strcmp(want, u) : strcmp(want, stations[i].url)) continue;
            station_json(&b, &stations[i], i);
            break;
        }
        bq_put(&b, "]", 1);
    }
    else if (!strncmp(path, "/json/url/", 10))
    {
        host_esp_clicks++;
        snprintf(host_esp_last_click, sizeof host_esp_last_click, "%s", path + 10);
        const char *j = "{\"ok\":true,\"message\":\"retrieved station url\",\"stationuuid\":\"x\",\"name\":\"x\",\"url\":\"http://radio.test/stream.mp3\"}";
        bq_put(&b, j, strlen(j));
    }
    else
    {
        http_reply(c, "HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\n\r\n", "<html>no</html>");
        free(b.b);
        return;
    }
    if (b.len < 2048) clen = true;          // nginx: small replies have a length, big ones end with the close
    char hd[260], dt[64];
    date_hdr(dt, sizeof dt);
    snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nServer: nginx\r\nContent-Type: application/json; charset=utf-8\r\n%s\r\n", dt);
    if (clen) { char l[40]; snprintf(l, sizeof l, "Content-Length: %u\r\n", (unsigned)b.len); snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n%s%s\r\n", dt, l); }
    bq_put(&c->out, hd, strlen(hd));
    bq_put(&c->pend, b.b, b.len);
    free(b.b);
    c->kind = 4;
    c->credit = 0;
}

static void date_hdr(char *out, size_t size)
{
    static const char *wd[] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };
    static const char *mo[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    long long t = host_esp_date_base + now_ms / 1000u;
    long long days = t / 86400; int rem = (int)(t % 86400);
    // civil from days
    long long z = days + 719468, era = z / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    long long y = (long long)yoe + era * 400 + (m <= 2);
    snprintf(out, size, "Date: %s, %02u %s %lld %02d:%02d:%02d GMT\r\n", wd[days % 7], d, mo[m - 1], y, rem / 3600, rem / 60 % 60, rem % 60);
}

static void web_json(conn_t *c, const char *j)
{
    char hd[300], dt[64];
    date_hdr(dt, sizeof dt);
    snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: application/json; charset=utf-8\r\n%sContent-Length: %u\r\n\r\n",
             dt, (unsigned)strlen(j));
    bq_put(&c->out, hd, strlen(hd));
    bq_put(&c->pend, j, strlen(j));
    c->kind = 4;
    c->credit = 0;
}

static void web(conn_t *c, const char *path)
{
    host_esp_web_requests++;
    snprintf(host_esp_last_web, sizeof host_esp_last_web, "%s", path);
    if (c->ip[3] == 6 && !strncmp(path, "/json/", 6))
    {
        web_json(c, "{\"status\":\"success\",\"countryCode\":\"NL\",\"regionName\":\"North Holland\",\"city\":\"Amsterdam\","
                    "\"lat\":52.3759,\"lon\":4.8975,\"timezone\":\"Europe/Amsterdam\",\"offset\":3600}");
        return;
    }
    if (c->ip[3] == 7 && !strncmp(path, "/v1/search?", 11))
    {
        if (strstr(path, "name=zur"))
            web_json(c, "{\"results\":[{\"id\":2657896,\"name\":\"Z\\u00fcrich\",\"latitude\":47.36667,\"longitude\":8.55,"
                        "\"elevation\":429.0,\"feature_code\":\"PPLA\",\"country_code\":\"CH\",\"timezone\":\"Europe/Zurich\","
                        "\"population\":341730,\"postcodes\":[\"8000\",\"8001\"],\"country_id\":2658434,\"country\":\"Switzerland\","
                        "\"admin1\":\"Zurich\"},{\"id\":1,\"name\":\"Zurich\",\"latitude\":43.0367,\"longitude\":-77.5,"
                        "\"country_code\":\"US\",\"admin1\":\"New York\",\"timezone\":\"America/New_York\"}],\"generationtime_ms\":1.2}");
        else if (strstr(path, "name=sydney"))
            web_json(c, "{\"results\":[{\"name\":\"Sydney\",\"latitude\":-33.86785,\"longitude\":151.20732,\"country_code\":\"AU\","
                        "\"admin1\":\"New South Wales\",\"timezone\":\"Australia/Sydney\"}],\"generationtime_ms\":0.9}");
        else web_json(c, "{\"generationtime_ms\":0.4}");
        return;
    }
    if (c->ip[3] == 8 && !strncmp(path, "/v1/forecast?", 13))
    {
        char j[2000];
        bool syd = strstr(path, "latitude=-33") != NULL;
        bool daily = strstr(path, "&daily=") != NULL;
        int n = snprintf(j, sizeof j, "{\"latitude\":%s,\"longitude\":4.9,\"generationtime_ms\":0.03,\"utc_offset_seconds\":%d,"
                 "\"timezone\":\"%s\",\"timezone_abbreviation\":\"%s\",\"elevation\":13.0,"
                 "\"current_units\":{\"time\":\"iso8601\",\"interval\":\"seconds\",\"temperature_2m\":\"\\u00b0C\",\"weather_code\":\"wmo code\"},"
                 "\"current\":{\"time\":\"2026-10-29T20:45\",\"interval\":900,\"temperature_2m\":%s,\"weather_code\":%d,"
                 "\"apparent_temperature\":%s,\"relative_humidity_2m\":87,\"wind_speed_10m\":14.8,\"is_day\":0}",
                 syd ? "-33.87" : "52.37", syd ? 39600 : 3600, syd ? "Australia/Sydney" : "Europe/Amsterdam", syd ? "AEDT" : "CET",
                 syd ? "21.6" : "-0.4", syd ? 1 : 61, syd ? "20.9" : "-3.5");
        if (daily)
            n += snprintf(j + n, sizeof j - (size_t)n, ",\"daily_units\":{\"time\":\"iso8601\"},\"daily\":{"
                 "\"time\":[\"2026-10-29\",\"2026-10-30\",\"2026-10-31\",\"2026-11-01\",\"2026-11-02\",\"2026-11-03\"],"
                 "\"weather_code\":[61,3,0,71,95,null],"
                 "\"temperature_2m_max\":[8.4,10.1,12.0,2.5,15.2,null],"
                 "\"temperature_2m_min\":[-1.2,3.3,4.0,-5.5,9.9,null],"
                 "\"precipitation_probability_max\":[80,20,0,65,100,null],"
                 "\"wind_speed_10m_max\":[25.4,18.0,9.6,30.2,61.5,null]}");
        snprintf(j + n, sizeof j - (size_t)n, "}");
        web_json(c, j);
        return;
    }
    http_reply(c, "HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\n\r\n", "<html>no</html>");
}

// RSS feeds: news.test (10.0.0.9): /rss (RSS 2.0, CDATA, entities, HTML), /rdf (RSS 1.0),
// /atom (Atom), /many (60 stories), /content (the whole text in the feed), /1 (an article's page)
// Yahoo Finance's spark service as it answered on 2026-11-13: an object per symbol it knows
static void yahoo(conn_t *c, const char *path, const char *req)
{
    host_esp_yahoo_requests++;
    snprintf(host_esp_last_web, sizeof host_esp_last_web, "%s", path);
    const char *ua = strstr(req, "\r\nUser-Agent: ");
    host_esp_last_agent[0] = 0;
    if (ua) sscanf(ua + 14, "%99[^\r]", host_esp_last_agent);
    if (!c->tls) { http_reply(c, "HTTP/1.1 400 Bad Request\r\n\r\n", NULL); return; }
    if (c->ip[3] == 10 && host_esp_yahoo_down1) { http_reply(c, "HTTP/1.1 503 Service Unavailable\r\n\r\n", "busy"); return; }
    if (strncmp(host_esp_last_agent, "Mozilla/5.0", 11)) { http_reply(c, "HTTP/1.1 429 Too Many Requests\r\n\r\n", "Edge: Too Many Requests"); return; }
    const char *q = strstr(path, "symbols=");
    if (strncmp(path, "/v8/finance/spark?", 18) || !q) { http_reply(c, "HTTP/1.1 404 Not Found\r\n\r\n", "{}"); return; }
    bool chart = strstr(path, "interval=15m") != NULL;
    // the longer ranges: 5 days of hours, days, weeks, months since 1992
    unsigned hist_n = strstr(path, "range=5d") ? 46u : strstr(path, "range=1mo") ? 24u : strstr(path, "range=6mo") ? 133u : strstr(path, "range=ytd") ? 223u :
                      strstr(path, "range=1y") ? 256u : strstr(path, "range=5y") ? 262u : strstr(path, "range=max") ? 410u : 0u;
    unsigned hist_step = strstr(path, "interval=60m") ? 3600u : strstr(path, "interval=1wk") ? 604800u : strstr(path, "interval=1mo") ? 2629800u : 86400u;
    static char j[20000];
    size_t o = 0;
    unsigned n = 0;
    j[o++] = '{';
    for (q += 8; *q && *q != '&'; )
    {
        char sym[40];
        size_t k = 0;
        while (*q && *q != '&' && *q != ',')
        {
            char ch = *q++;
            if (ch == '%' && q[0] && q[1]) { char h[3] = { q[0], q[1], 0 }; ch = (char)strtol(h, NULL, 16); q += 2; }
            if (k < sizeof sym - 1) sym[k++] = ch;
        }
        sym[k] = 0;
        if (*q == ',') q++;
        n++;
        if (!strncmp(sym, "GONE", 4)) continue;             // a symbol the service does not know: left out
        // prices in cents from the name, a few as the real ones were
        unsigned h = 0;
        for (const char *s = sym; *s; s++) h = h * 31u + (unsigned char)*s;
        long prev = 1000 + (long)(h % 500000u), price = prev + (long)(h % 2001u) - 1000 + host_esp_yahoo_move;
        if (!strcmp(sym, "^AEX")) { prev = 114012; price = 114103 + host_esp_yahoo_move; }
        if (!strcmp(sym, "ASML.AS")) { prev = 137680; price = 136520; }
        if (!strcmp(sym, "FLAT")) price = prev;
        if (o > 1) j[o++] = ',';
        if (!strcmp(sym, "EURUSD=X"))                       // (a small change comes as -4.0E-4)
            o += (size_t)snprintf(j + o, sizeof j - o, "\"EURUSD=X\":{\"timestamp\":[1794570750],\"end\":null,\"dataGranularity\":300,"
                "\"symbol\":\"EURUSD=X\",\"fulldayChange\":-4.0E-4,\"fulldayChangePercent\":-0.0332,\"fulldayPrice\":1.1056,"
                "\"close\":[1.1056],\"previousClose\":null,\"chartPreviousClose\":1.1059,\"start\":null}");
        else if (!strcmp(sym, "OLDFORM"))                   // without the fullday fields: the last close counts
            o += (size_t)snprintf(j + o, sizeof j - o, "\"OLDFORM\":{\"timestamp\":[1,2,3],\"symbol\":\"OLDFORM\","
                "\"close\":[10.5,null,12.25],\"previousClose\":12.0,\"chartPreviousClose\":null}");
        else if (hist_n)                                    // from a tenth of the price up to it, with a wave
        {
            o += (size_t)snprintf(j + o, sizeof j - o, "\"%s\":{\"timestamp\":[", sym);
            for (unsigned i = 0; i < hist_n; i++)
                o += (size_t)snprintf(j + o, sizeof j - o, "%s%lu", i ? "," : "", 1794556800ul - (unsigned long)(hist_n - 1u - i) * hist_step);
            o += (size_t)snprintf(j + o, sizeof j - o, "],\"end\":null,\"symbol\":\"%s\",\"dataGranularity\":300,\"start\":null,\"close\":[", sym);
            for (unsigned i = 0; i < hist_n; i++)
            {
                long v = price / 10 + (long)((long long)(price - price / 10) * i / (hist_n - 1u)) + ((i / 8u) % 2u ? 37 : -37);
                if (i == hist_n - 1u) v = price;
                o += (size_t)snprintf(j + o, sizeof j - o, "%s%ld.%02ld", i ? "," : "", v / 100, v % 100);
            }
            o += (size_t)snprintf(j + o, sizeof j - o, "],\"previousClose\":null,\"chartPreviousClose\":%ld.%02ld,\"fulldayChange\":1.0,"
                "\"fulldayChangePercent\":0.1,\"fulldayPrice\":%ld.%02ld}", (price / 10) / 100, (price / 10) % 100, price / 100, price % 100);
        }
        else if (chart)
            o += (size_t)snprintf(j + o, sizeof j - o, "\"%s\":{\"timestamp\":[1794556800,1794557700,1794558600,1794559500,1794560400,1794561300,"
                "1794562200,1794563100],\"end\":1794587400,\"symbol\":\"%s\",\"previousClose\":%ld.%02ld,\"chartPreviousClose\":%ld.%02ld,"
                "\"fulldayChange\":0.91,\"fulldayChangePercent\":0.08,\"fulldayPrice\":%ld.%02ld,"
                "\"close\":[%ld.%02ld,%ld.%02ld,null,%ld.%02ld,%ld.%02ld,%ld.%02ld,%ld.%02ld,%ld.%02ld],\"dataGranularity\":300,\"start\":1794556800}",
                sym, sym, prev / 100, prev % 100, prev / 100, prev % 100, price / 100, price % 100,
                (prev - 200) / 100, (prev - 200) % 100, (prev - 100) / 100, (prev - 100) % 100, (prev + 100) / 100, (prev + 100) % 100,
                (prev + 300) / 100, (prev + 300) % 100, (prev + 200) / 100, (prev + 200) % 100, (prev + 50) / 100, (prev + 50) % 100,
                price / 100, price % 100);
        else
            o += (size_t)snprintf(j + o, sizeof j - o, "\"%s\":{\"timestamp\":[1794569895],\"end\":null,\"dataGranularity\":300,\"symbol\":\"%s\","
                "\"fulldayChange\":%.2f,\"fulldayChangePercent\":0.077,\"fulldayPrice\":%ld.%02ld,\"close\":[%ld.%02ld],"
                "\"previousClose\":null,\"chartPreviousClose\":%ld.%02ld,\"start\":null}",
                sym, sym, (double)(price - prev) / 100.0, price / 100, price % 100, price / 100, price % 100, prev / 100, prev % 100);
    }
    j[o++] = '}';
    j[o] = 0;
    host_esp_yahoo_symbols = n;
    if (n > 20)
    {
        http_reply(c, "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\n\r\n", "{\"spark\":{\"result\":null,\"error\":{\"code\":\"Bad Request\","
                   "\"description\":\"Number of symbols needs to be less than or equal to 20\"}}}");
        return;
    }
    web_json(c, j);
}

static void news(conn_t *c, const char *path)
{
    host_esp_web_requests++;
    snprintf(host_esp_last_web, sizeof host_esp_last_web, "%s", path);
    bq_t b = { 0 };
    char t[600];
    if (!strncmp(path, "/rss/2.0/headline?s=", 20))    // Yahoo Finance's feed for a symbol, as it answered on 2026-11-13
    {
        http_reply(c, "HTTP/1.1 200 OK\r\nContent-Type: application/xml\r\n\r\n",
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<rss version=\"2.0\">\n    <channel>\n"
            "        <copyright>Copyright (c) 2026 Yahoo Inc. All rights reserved.</copyright>\n"
            "        <description>Latest Financial News for ASML.AS</description>\n        <image>\n            <height>45</height>\n"
            "            <link>http://finance.yahoo.com/q/h?s=ASML.AS</link>\n            <title>Yahoo! Finance: ASML.AS News</title>\n"
            "            <url>https://s.yimg.com/rz/stage/p/yahoo_finance_en-US_h_p_finance_2.png</url>\n            <width>144</width>\n        </image>\n"
            "        <item>\n            <description>A chip maker's stock declined on Friday as the rest of the sector also fell.</description>\n"
            "            <guid isPermaLink=\"false\">48ad1294-079c-405a-ab92-d2b35a979ce5</guid>\n"
            "            <link>https://finance.yahoo.com/markets/article/chip-stock-slips-144818245.html?.tsrc=rss</link>\n"
            "            <pubDate>Fri, 13 Nov 2026 14:48:18 +0000</pubDate>\n            <title>Chip stock slips as the sector's sell-off goes on</title>\n        </item>\n"
            "        <item>\n            <description>An analyst cut the maker of chip machines to Hold a day after a record quarter.</description>\n"
            "            <guid isPermaLink=\"false\">ebdd36d2-d681-3cd8-a10b-34ddc0395d9d</guid>\n"
            "            <link>https://finance.yahoo.com/news/analyst-cut-131500123.html?.tsrc=rss</link>\n"
            "            <pubDate>Fri, 13 Nov 2026 13:15:00 +0000</pubDate>\n            <title>Analyst cuts chip machine maker to Hold</title>\n        </item>\n"
            "    </channel>\n</rss>\n");
        return;
    }
    if (!strcmp(path, "/rss"))
    {
        const char *x = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<rss version=\"2.0\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
            "<channel><title>Test News</title><link>http://news.test/</link><description>Channel text</description>"
            "<image><title>Test News</title><url>http://news.test/logo.png</url></image>"
            "<item><title><![CDATA[Caf\xc3\xa9 owners & \"friends\" meet]]></title><link>http://news.test/1</link>"
            "<description><![CDATA[<p>The first <b>story</b>, with   spaces\nand a line.</p><img src=\"x.jpg\"/>]]></description>"
            "<pubDate>Thu, 29 Oct 2026 20:15:00 GMT</pubDate><guid isPermaLink=\"false\">a1</guid></item>\n"
            "<item><title>Second &amp; &#8220;quoted&#8221; &lt;tag&gt; story</title>"
            "<description>&lt;p&gt;Escaped &amp;amp; HTML &lt;a href=&quot;x&quot;&gt;link&lt;/a&gt;.&lt;/p&gt;</description>"
            "<pubDate>Thu, 29 Oct 2026 19:00:00 +0100</pubDate><media:thumbnail url=\"t.jpg\" width=\"240\"/></item>\n"
            "<!-- a comment <item><title>no</title></item> -->"
            "<item><title>Third: no description</title><pubDate>Wed, 28 Oct 2026 08:00:00 GMT</pubDate></item>"
            "</channel></rss>";
        bq_put(&b, x, strlen(x));
    }
    else if (!strcmp(path, "/rdf"))
    {
        const char *x = "<?xml version=\"1.0\"?><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\" xmlns=\"http://purl.org/rss/1.0/\">"
            "<channel rdf:about=\"x\"><title>RDF</title></channel>"
            "<item rdf:about=\"y\"><title>RDF story</title><description>RDF text</description><dc:date>2026-10-29T18:30:00Z</dc:date></item>"
            "</rdf:RDF>";
        bq_put(&b, x, strlen(x));
    }
    else if (!strcmp(path, "/atom"))
    {
        const char *x = "<?xml version=\"1.0\"?><feed xmlns=\"http://www.w3.org/2005/Atom\"><title>Atom</title>"
            "<entry><title type=\"html\">Atom story</title><link href=\"x\"/><summary>Atom text</summary><updated>2026-10-29T17:00:00Z</updated></entry></feed>";
        bq_put(&b, x, strlen(x));
    }
    else if (!strcmp(path, "/content"))
    {
        const char *h = "<rss xmlns:content=\"http://purl.org/rss/1.0/modules/content/\"><channel><item><title>Long one</title>"
                        "<link>http://news.test/2</link><description>Short summary.</description><content:encoded><![CDATA[";
        bq_put(&b, h, strlen(h));
        for (int i = 0; i < 12; i++)
        {
            int n = snprintf(t, sizeof t, "<p>Paragraph %d of the whole story in the feed, with enough words to make a line or two.</p>", i + 1);
            bq_put(&b, t, (size_t)n);
        }
        const char *e = "]]></content:encoded><pubDate>Thu, 29 Oct 2026 20:00:00 GMT</pubDate></item></channel></rss>";
        bq_put(&b, e, strlen(e));
    }
    else if (!strcmp(path, "/1"))
    {
        const char *x = "<!DOCTYPE html><html><head><title>x</title><script>var a=\"<p>no script text</p>\";</script><style>p{}</style></head>"
            "<body><header><p>Site menu text that is long enough to be kept if not skipped.</p></header>"
            "<nav><p>Home News Sport Weather and more links in the navigation bar</p></nav>"
            "<article><h1>Cafe owners meet</h1><p class=\"x\">The first paragraph of the article, long enough to be kept as text.</p>"
            "<figure><img src=\"a.jpg\"><figcaption>A photo caption that should not appear in the text at all.</figcaption></figure>"
            "<p>Second paragraph with <a href=\"x\">a link</a> &amp; an entity, caf&eacute; and &#8220;quotes&#8221; &mdash; done.</p>"
            "<p>Share</p><!-- a comment <p>no comment text here at all, really not</p> -->"
            "<p>Third paragraph: the end of the article\ntext, again long enough \xe2\x80\x93 really.</p></article>"
            "<footer><p>Copyright footer text that is long enough but must be skipped.</p></footer></body></html>";
        bq_put(&b, x, strlen(x));
    }
    else if (!strcmp(path, "/bigfeed"))
    {
        const char *f = "<rss><channel><item><title>A long read</title><link>https://news.test/big</link>"
                        "<description>Its summary.</description><pubDate>Thu, 29 Oct 2026 20:00:00 GMT</pubDate></item></channel></rss>";
        bq_put(&b, f, strlen(f));
    }
    else if (!strcmp(path, "/big"))
    {
        // a page of about 150 KB: scripts first, then 40 paragraphs
        bq_put(&b, "<html><head><script>", 20);
        for (int i = 0; i < 1500; i++) bq_put(&b, "var x=1234567890+abcdefghij-klmnopqrstuvwxyz*ABCDEFGHIJKLMNOPQRSTUVWXY;\n", 72);
        bq_put(&b, "</script></head><body><article>", 31);
        for (int i = 0; i < 40; i++)
        {
            int n = snprintf(t, sizeof t, "<p>Paragraph %d of the long read, with enough words in it to be kept as text. "
                             "<span class=\"some-long-class-name another-class\">More</span> words follow here.</p>", i + 1);
            bq_put(&b, t, (size_t)n);
        }
        bq_put(&b, "</article></body></html>", 24);
        unsigned long from = 0;
        const char *rg = strstr((char *)c->reqbuf.b, "Range: bytes=");
        if (rg) { from = strtoul(rg + 13, NULL, 10); host_esp_ranges++; }
        char hd[300], dt[64];
        date_hdr(dt, sizeof dt);
        if (rg && host_esp_range && from < b.len)
            snprintf(hd, sizeof hd, "HTTP/1.1 206 Partial Content\r\nContent-Type: text/html\r\n%sContent-Range: bytes %lu-%lu/%lu\r\n"
                     "Content-Length: %lu\r\n\r\n", dt, from, (unsigned long)b.len - 1, (unsigned long)b.len, (unsigned long)b.len - from);
        else
        {
            from = 0;
            snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n%sContent-Length: %lu\r\n\r\n", dt, (unsigned long)b.len);
        }
        bq_put(&c->out, hd, strlen(hd));
        bq_put(&c->pend, b.b + from, b.len - from);
        free(b.b);
        c->kind = 4;
        c->credit = 0;
        return;
    }
    else if (!strcmp(path, "/many"))
    {
        bq_put(&b, "<rss><channel>", 14);
        for (int i = 0; i < 60; i++)
        {
            int n = snprintf(t, sizeof t, "<item><title>Story %02d</title><description>Text of story %02d, a bit longer to fill the pool "
                             "with some words that go on and on.</description><pubDate>Thu, 29 Oct 2026 12:%02d:00 GMT</pubDate></item>\n", i, i, i % 60);
            bq_put(&b, t, (size_t)n);
        }
        bq_put(&b, "</channel></rss>", 16);
    }
    else
    {
        http_reply(c, "HTTP/1.1 404 Not Found\r\n\r\n", "no");
        return;
    }
    char hd[200], dt[64];
    date_hdr(dt, sizeof dt);
    snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\n%s\r\n", dt);   // no length: it ends with the close
    bq_put(&c->out, hd, strlen(hd));
    bq_put(&c->pend, b.b, b.len);
    free(b.b);
    c->kind = 4;
    c->credit = 0;
}

// ---------------- pretend Sonos speakers ----------------
typedef struct { const char *id, *name; bool radio; char state[20]; int track; uint32_t t0, at; int vol, mute; char mode[24]; } sonos_t;
static sonos_t sonos_dev[3] = {
    { "RINCON_A", "Living Room", false, "PLAYING", 1, 0, 0, 30, 0, "NORMAL" },
    { "RINCON_B", "Kitchen", true, "PLAYING", 1, 0, 0, 40, 0, "NORMAL" },
    { "RINCON_C", "Dining Room", true, "PLAYING", 1, 0, 0, 40, 0, "NORMAL" },
};

static void xesc(char *o, size_t n, const char *s)       // XML escaping, once
{
    size_t k = 0;
    for (; *s && k + 7 < n; s++)
    {
        const char *e = *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : NULL;
        if (e) { memcpy(o + k, e, strlen(e)); k += strlen(e); } else o[k++] = *s;
    }
    o[k] = 0;
}

static void sonos_log(const char *who, const char *what, const char *args)
{
    size_t l = strlen(host_esp_sonos_log);
    snprintf(host_esp_sonos_log + l, sizeof host_esp_sonos_log - l, "%s %s %s\n", who, what, args);
}

static const char *sx_arg(const char *body, const char *name, char *out, size_t n)
{
    char t[40];
    snprintf(t, sizeof t, "<%s>", name);
    const char *p = strstr(body, t);
    out[0] = 0;
    if (!p) return out;
    p += strlen(t);
    size_t k = strcspn(p, "<");
    if (k >= n) k = n - 1;
    memcpy(out, p, k);
    out[k] = 0;
    return out;
}

static void sonos_serve(conn_t *c, const char *r)
{
    host_esp_sonos_asks++;
    sonos_t *d = &sonos_dev[c->ip[3] - 20];
    const char *body = strstr(r, "\r\n\r\n");
    body = body ? body + 4 : "";
    char act[200] = "";
    const char *sa = strstr(r, "SOAPACTION: \"");
    if (sa) sscanf(sa + 13, "%199[^\"]", act);
    const char *a = strchr(act, '#');
    a = a ? a + 1 : act;
    static char x[16384], m[4096], m2[8192];
    x[0] = 0;
    uint32_t el = (strcmp(d->state, "PLAYING") ? d->at : (now_ms - d->t0)) / 1000;
    if (!strcmp(a, "GetZoneGroupState"))
    {
        snprintf(m, sizeof m,
            "<ZoneGroupState><ZoneGroups>"
            "<ZoneGroup Coordinator=\"RINCON_A\" ID=\"RINCON_A:1\"><ZoneGroupMember UUID=\"RINCON_A\" Location=\"http://10.0.0.20:1400/xml/device_description.xml\" ZoneName=\"Living Room\" SoftwareVersion=\"80.1-12345\"/>"
            "<ZoneGroupMember UUID=\"RINCON_S\" Location=\"http://10.0.0.23:1400/xml/device_description.xml\" ZoneName=\"Living Room\" Invisible=\"1\"/>%s</ZoneGroup>"
            "<ZoneGroup Coordinator=\"RINCON_B\" ID=\"RINCON_B:2\"><ZoneGroupMember UUID=\"RINCON_B\" Location=\"http://10.0.0.21:1400/xml/device_description.xml\" ZoneName=\"K&#252;che &amp; Co\">"
            "<Satellite UUID=\"RINCON_X\" Location=\"http://10.0.0.24:1400/xml/device_description.xml\" ZoneName=\"Kitchen\" Invisible=\"1\"/></ZoneGroupMember>"
            "%s</ZoneGroup>"
            "<ZoneGroup Coordinator=\"RINCON_Z\" ID=\"RINCON_Z:3\"><ZoneGroupMember UUID=\"RINCON_Z\" Location=\"http://10.0.0.25:1400/xml/device_description.xml\" ZoneName=\"Boost\" IsZoneBridge=\"1\"/></ZoneGroup>"
            "</ZoneGroups><VanishedDevices/></ZoneGroupState>",
            host_esp_sonos_joined ? "<ZoneGroupMember UUID=\"RINCON_C\" Location=\"http://10.0.0.22:1400/xml/device_description.xml\" ZoneName=\"Dining Room\"/>" : "",
            host_esp_sonos_joined ? "" : "<ZoneGroupMember UUID=\"RINCON_C\" Location=\"http://10.0.0.22:1400/xml/device_description.xml\" ZoneName=\"Dining Room\"/>");
        xesc(m2, sizeof m2, m);
        snprintf(x, sizeof x, "<ZoneGroupState>%s</ZoneGroupState>", m2);
    }
    else if (!strcmp(a, "GetPositionInfo") && d == &sonos_dev[2] && host_esp_sonos_joined)
        snprintf(x, sizeof x, "<Track>1</Track><TrackDuration>0:00:00</TrackDuration><TrackMetaData></TrackMetaData><TrackURI>x-rincon:RINCON_A</TrackURI><RelTime>0:00:00</RelTime>");
    else if (!strcmp(a, "GetPositionInfo") && d->radio)
    {
        snprintf(m, sizeof m, "<DIDL-Lite xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:r=\"urn:schemas-rinconnetworks-com:metadata-1-0/\"><item><dc:title>x-sonosapi-stream:s1234</dc:title>"
                 "<r:streamContent>Radio Artist - Radio Song &amp; Co</r:streamContent></item></DIDL-Lite>");
        xesc(m2, sizeof m2, m);
        snprintf(x, sizeof x, "<Track>1</Track><TrackDuration>0:00:00</TrackDuration><TrackMetaData>%s</TrackMetaData><TrackURI>x-sonosapi-stream:s1234?sid=254</TrackURI><RelTime>0:01:00</RelTime>", m2);
    }
    else if (!strcmp(a, "GetPositionInfo"))
    {
        char t[40];
        snprintf(t, sizeof t, d->track == 1 ? "Fake Song" : "Fake Song %d", d->track);
        snprintf(m, sizeof m, "<DIDL-Lite xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\"><item id=\"-1\"><res>x</res>"
                 "<upnp:albumArtURI>/getaa?s=1&amp;u=x-sonos-spotify%%3a%d</upnp:albumArtURI><dc:title>%s</dc:title><dc:creator>Artist One</dc:creator><upnp:album>Caf&#233; Album</upnp:album></item></DIDL-Lite>", d->track, t);
        xesc(m2, sizeof m2, m);
        unsigned e = el > 210 ? 210 : el;
        snprintf(x, sizeof x, "<Track>%d</Track><TrackDuration>0:03:30</TrackDuration><TrackMetaData>%s</TrackMetaData><TrackURI>x-sonos-spotify:track%d</TrackURI><RelTime>0:%02u:%02u</RelTime>",
                 d->track, m2, d->track, e / 60, e % 60);
    }
    else if (!strcmp(a, "GetTransportInfo")) snprintf(x, sizeof x, "<CurrentTransportState>%s</CurrentTransportState><CurrentTransportStatus>OK</CurrentTransportStatus>", d->state);
    else if (!strcmp(a, "GetTransportSettings")) snprintf(x, sizeof x, "<PlayMode>%s</PlayMode>", d->mode);
    else if (!strcmp(a, "GetGroupVolume")) snprintf(x, sizeof x, "<CurrentVolume>%d</CurrentVolume>", d->vol);
    else if (!strcmp(a, "GetGroupMute")) snprintf(x, sizeof x, "<CurrentMute>%d</CurrentMute>", d->mute);
    else if (!strcmp(a, "GetMediaInfo"))
    {
        snprintf(m, sizeof m, "<DIDL-Lite xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><item><dc:title>Radio Fake</dc:title></item></DIDL-Lite>");
        xesc(m2, sizeof m2, m);
        snprintf(x, sizeof x, "<NrTracks>1</NrTracks><CurrentURIMetaData>%s</CurrentURIMetaData>", m2);
    }
    else
    {
        char v[64] = "";
        const char *u = strstr(body, a);
        const char *args = u ? strchr(u, '>') : NULL;
        char ab[200] = "";
        if (args) { size_t k = strcspn(args + 1, "/"); snprintf(ab, sizeof ab, "%.*s", (int)(k > 0 ? k - 1 : 0), args + 1); }
        char *ins = strstr(ab, "<InstanceID>0</InstanceID>");
        if (ins) memmove(ins, ins + 26, strlen(ins + 26) + 1);
        sonos_log(d->name, a, sx_arg(body, "Target", v, sizeof v)[0] ? v : sx_arg(body, "NewPlayMode", v, sizeof v)[0] ? v
                  : sx_arg(body, "DesiredVolume", v, sizeof v)[0] ? v : sx_arg(body, "DesiredMute", v, sizeof v)[0] ? v : "");
        if (!strcmp(a, "Play")) { if (strcmp(d->state, "PLAYING")) d->t0 = now_ms - d->at; snprintf(d->state, sizeof d->state, "PLAYING"); }
        else if (!strcmp(a, "Pause") && d->radio) { http_reply(c, "HTTP/1.0 500 Internal Server Error\r\nContent-Type: text/xml\r\n\r\n", "<s:Envelope><s:Body><s:Fault><detail><UPnPError><errorCode>701</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>"); return; }
        else if (!strcmp(a, "Pause") || !strcmp(a, "Stop")) { if (!strcmp(d->state, "PLAYING")) d->at = now_ms - d->t0; snprintf(d->state, sizeof d->state, "%s", !strcmp(a, "Pause") ? "PAUSED_PLAYBACK" : "STOPPED"); }
        else if (!strcmp(a, "Next")) { d->track++; d->t0 = now_ms; d->at = 0; }
        else if (!strcmp(a, "Previous")) { if (d->track > 1) d->track--; d->t0 = now_ms; d->at = 0; }
        else if (!strcmp(a, "Seek")) { int h, mi, se; if (sscanf(sx_arg(body, "Target", v, sizeof v), "%d:%d:%d", &h, &mi, &se) == 3) { d->at = (uint32_t)(h * 3600 + mi * 60 + se) * 1000u; d->t0 = now_ms - d->at; } }
        else if (!strcmp(a, "SetPlayMode")) snprintf(d->mode, sizeof d->mode, "%s", sx_arg(body, "NewPlayMode", v, sizeof v));
        else if (!strcmp(a, "SetGroupVolume")) d->vol = atoi(sx_arg(body, "DesiredVolume", v, sizeof v));
        else if (!strcmp(a, "SetGroupMute")) d->mute = atoi(sx_arg(body, "DesiredMute", v, sizeof v));
        else { http_reply(c, "HTTP/1.0 500 Internal Server Error\r\n\r\n", NULL); return; }
    }
    static char out[20000];
    snprintf(out, sizeof out, "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><u:%sResponse xmlns:u=\"%.*s\">%s</u:%sResponse></s:Body></s:Envelope>",
             a, (int)(a - act > 0 ? a - act - 1 : 0), act, x, a);
    char hd[160];
    snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nContent-Length: %u\r\n\r\n", (unsigned)strlen(out));
    http_reply(c, hd, out);
}

void host_esp_sonos_reset(void)
{
    for (int i = 0; i < 3; i++) { snprintf(sonos_dev[i].state, sizeof sonos_dev[i].state, "PLAYING"); sonos_dev[i].track = 1; sonos_dev[i].t0 = now_ms; sonos_dev[i].at = 0;
                                  sonos_dev[i].vol = i ? 40 : 30; sonos_dev[i].mute = 0; snprintf(sonos_dev[i].mode, sizeof sonos_dev[i].mode, "NORMAL"); }
    host_esp_sonos_log[0] = 0;
    host_esp_sonos_joined = false;
}

// a song from the assets, all or from the Range's first byte, as a music server sends it (kind 6)
static void music_file(conn_t *c, const char *r, const char *asset, const char *type)
{
    char fn[300];
    snprintf(fn, sizeof fn, "%s/%s", host_esp_logo_dir, asset);
    size_t n = 0;
    FILE *fp = fopen(fn, "rb");
    if (!fp) { http_reply(c, "HTTP/1.0 404 Not Found\r\n\r\n", NULL); return; }
    static uint8_t b[8 << 20];
    n = fread(b, 1, sizeof b, fp);
    fclose(fp);
    unsigned long from = 0;
    const char *rg = strstr(r, "\r\nRange: bytes=");
    char hd[300];
    if (rg)
    {
        host_esp_music_ranges++;
        from = strtoul(rg + 15, NULL, 10);
        snprintf(host_esp_last_range, sizeof host_esp_last_range, "%lu-", from);
        if (from >= n) { snprintf(hd, sizeof hd, "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */%u\r\n\r\n", (unsigned)n); http_reply(c, hd, NULL); return; }
        snprintf(hd, sizeof hd, "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\nContent-Range: bytes %lu-%u/%u\r\nContent-Length: %lu\r\n\r\n",
                 type, from, (unsigned)n - 1u, (unsigned)n, (unsigned long)(n - from));
    }
    else snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\nContent-Length: %u\r\n\r\n", type, (unsigned)n);
    bq_put(&c->pend, hd, strlen(hd));
    bq_put(&c->pend, b + from, n - from);
    c->kind = 6;
    c->closed = false;
}

static void pct_dec(char *t)
{
    char *o = t;
    for (const char *i = t; *i; i++)
    {
        if (*i == '%' && i[1] && i[2]) { char h[3] = { i[1], i[2], 0 }; *o++ = (char)strtol(h, NULL, 16); i += 2; }
        else *o++ = *i;
    }
    *o = 0;
}

static void pc_music(conn_t *c, const char *path, const char *r)
{
    const char *q = strstr(path, "path=");
    char rel[300] = "";
    if (q) snprintf(rel, sizeof rel, "%s", q + 5);
    pct_dec(rel);
    if (!strncmp(path, "/music/list", 11))
    {
        if (!rel[0]) http_reply(c, "HTTP/1.0 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n",
                                "f Tone.wav\nd Albums\nf Sine.mp3\nf cover.jpg\nd Caf\xc3\xa9\n");
        else if (!strcmp(rel, "Albums")) http_reply(c, "HTTP/1.0 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n", "f VBR.mp3\nf Long.mp3\n");
        else if (!strcmp(rel, "Caf\xc3\xa9")) http_reply(c, "HTTP/1.0 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n", "");
        else http_reply(c, "HTTP/1.0 404 Not Found\r\nContent-Type: text/plain\r\n\r\n", "no such folder\n");
        return;
    }
    static const char *const map[][3] = { { "Sine.mp3", "cbr128_v23.mp3", "audio/mpeg" }, { "Tone.wav", "tone.wav", "audio/wav" },
                                          { "Albums/VBR.mp3", "vbr_v24.mp3", "audio/mpeg" }, { "Albums/Long.mp3", "long192.mp3", "audio/mpeg" } };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (!strcmp(rel, map[i][0])) { music_file(c, r, map[i][1], map[i][2]); return; }
    http_reply(c, "HTTP/1.0 404 Not Found\r\n\r\n", "no such song\n");
}

// the NAS: its description, ContentDirectory Browse, its songs
static void nas_serve(conn_t *c, const char *path, const char *r)
{
    if (c->ip[3] == 31) { http_reply(c, "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\n\r\n",
                                     "<?xml version=\"1.0\"?><root><device><friendlyName>Router</friendlyName><serviceList><service>"
                                     "<serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/ctl/IPConn</controlURL>"
                                     "</service></serviceList></device></root>"); return; }
    if (!strcmp(path, "/rootDesc.xml"))
    {
        http_reply(c, "HTTP/1.1 200 OK\r\nContent-Type: text/xml; charset=\"utf-8\"\r\n\r\n",
                   "<?xml version=\"1.0\"?>\n<root xmlns=\"urn:schemas-upnp-org:device-1-0\"><specVersion><major>1</major></specVersion>"
                   "<device><deviceType>urn:schemas-upnp-org:device:MediaServer:1</deviceType><friendlyName>Home NAS</friendlyName>"
                   "<serviceList><service><serviceType>urn:schemas-upnp-org:service:ConnectionManager:1</serviceType>"
                   "<controlURL>ctl/ConnMgr</controlURL></service>"
                   "<service><serviceType>urn:schemas-upnp-org:service:ContentDirectory:1</serviceType><serviceId>urn:upnp-org:serviceId:ContentDirectory</serviceId>"
                   "<controlURL>ctl/ContentDir</controlURL><eventSubURL>/evt/ContentDir</eventSubURL></service></serviceList></device></root>");
        return;
    }
    if (!strncmp(path, "/MediaItems/", 12)) { music_file(c, r, "cbr128_v23.mp3", "audio/mpeg"); return; }
    if (strncmp(r, "POST /ctl/ContentDir", 20)) { http_reply(c, "HTTP/1.1 404 Not Found\r\n\r\n", NULL); return; }
    host_esp_browses++;
    const char *body = strstr(r, "\r\n\r\n");
    body = body ? body + 4 : "";
    char id[64], st[12], cnt[12];
    sx_arg(body, "ObjectID", id, sizeof id);
    sx_arg(body, "StartingIndex", st, sizeof st);
    sx_arg(body, "RequestedCount", cnt, sizeof cnt);
    snprintf(host_esp_last_browse, sizeof host_esp_last_browse, "%s %s %s", id, st, cnt);
    static char didl[65536], x[140000], out[150000];
    int total = 0, ret = 0;
    size_t k = (size_t)snprintf(didl, sizeof didl, "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\">");
    if (!strcmp(id, "0"))
    {
        k += (size_t)snprintf(didl + k, sizeof didl - k,
             "<container id=\"64\" parentID=\"0\" restricted=\"1\" childCount=\"150\"><dc:title>Music</dc:title><upnp:class>object.container.storageFolder</upnp:class></container>"
             "<container id=\"65\" parentID=\"0\" restricted=\"1\"><dc:title>Caf&#233; &amp; Bar</dc:title><upnp:class>object.container</upnp:class></container>"
             "<item id=\"i1\" parentID=\"0\" restricted=\"1\"><dc:title>NAS Sine</dc:title><upnp:artist role=\"Performer\">NAS Artist</upnp:artist><upnp:artist>Someone Else</upnp:artist>"
             "<dc:creator>Creator</dc:creator><upnp:album>NAS Album</upnp:album><upnp:class>object.item.audioItem.musicTrack</upnp:class>"
             "<res size=\"129193\" duration=\"0:00:20.000\" protocolInfo=\"http-get:*:audio/mpeg:DLNA.ORG_PN=MP3\">http://10.0.0.30:8200/MediaItems/1.mp3</res></item>"
             "<item id=\"i2\" parentID=\"0\"><dc:title>Lossless</dc:title><res protocolInfo=\"http-get:*:audio/flac:*\">http://10.0.0.30:8200/MediaItems/2.flac</res></item>"
             "<item id=\"i3\" parentID=\"0\"><dc:title>Both</dc:title><dc:creator>Two Formats</dc:creator><res protocolInfo=\"http-get:*:audio/flac:*\">http://10.0.0.30:8200/MediaItems/3.flac</res>"
             "<res size=\"2048000\" protocolInfo=\"http-get:*:audio/mpeg:*\">\n http://10.0.0.30:8200/MediaItems/3.mp3 </res></item>");
        total = ret = 5;
    }
    else if (!strcmp(id, "64"))
    {
        int a = atoi(st), n = atoi(cnt);
        total = 150;
        for (int i = a; i < a + n && i < total; i++, ret++)
            k += (size_t)snprintf(didl + k, sizeof didl - k,
                 "<item id=\"64$%d\" parentID=\"64\"><dc:title>Track %03d</dc:title><upnp:artist>Band</upnp:artist><upnp:album>Long Album</upnp:album>"
                 "<res size=\"129193\" protocolInfo=\"http-get:*:audio/mpeg:*\">http://10.0.0.30:8200/MediaItems/1.mp3?t=%d</res></item>", i, i + 1, i);
    }
    else if (!strcmp(id, "65")) total = ret = 0;
    else
    {
        http_reply(c, "HTTP/1.1 500 Internal Server Error\r\nContent-Type: text/xml\r\n\r\n",
                   "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><s:Fault><detail><UPnPError><errorCode>701</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>");
        return;
    }
    snprintf(didl + k, sizeof didl - k, "</DIDL-Lite>");
    xesc(x, sizeof x, didl);
    snprintf(out, sizeof out, "<?xml version=\"1.0\" encoding=\"utf-8\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
             "<s:Body><u:BrowseResponse xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\"><Result>%s</Result><NumberReturned>%d</NumberReturned>"
             "<TotalMatches>%d</TotalMatches><UpdateID>7</UpdateID></u:BrowseResponse></s:Body></s:Envelope>", x, ret, total);
    char hd[160];
    snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nContent-Length: %u\r\n\r\n", (unsigned)strlen(out));
    bq_put(&c->pend, hd, strlen(hd));
    bq_put(&c->pend, out, strlen(out));
    c->kind = 4;
    c->closed = false;
}

static void serve(conn_t *c)
{
    char *r = (char *)c->reqbuf.b;
    char path[600] = "", hosth[128] = "";
    sscanf(r, "GET %599s", path);
    if (strncmp(path, "/json/", 6) && strncmp(path, "/v1/", 4) && strncmp(path, "/v8/", 4) && strncmp(path, "/rss/2.0/", 9) && c->ip[3] < 12) { char *qm = strchr(path, '?'); if (qm) *qm = 0; }
   // a stream's ?query does not matter
    char *h = strstr(r, "\r\nHost: ");
    if (h) sscanf(h + 8, "%127[^\r]", hosth);
    snprintf(host_esp_last_get, sizeof host_esp_last_get, "%s", r);
    host_esp_requests++;
    bool icy_meta = strstr(r, "Icy-MetaData: 1") != NULL;
    bool r1 = c->ip[3] == 1, r2 = c->ip[3] == 2, sec = c->ip[3] == 3;
    if (c->ip[3] >= 20 && c->ip[3] <= 22) { sonos_serve(c, r); return; }
    if (c->ip[3] == 30 || c->ip[3] == 31) { nas_serve(c, path, r); return; }
    if (c->ip[3] >= 6 && c->ip[3] <= 8) { web(c, path); return; }
    if (c->ip[3] == 9) { news(c, path); return; }
    if (c->ip[3] == 10 || c->ip[3] == 11) { yahoo(c, path, r); return; }
    if (c->ip[3] == 12)
    {
        // the image proxy
        host_esp_logo_gets++;
        snprintf(host_esp_last_wsrv, sizeof host_esp_last_wsrv, "%s", path);
        const char *u = strstr(path, "url=");
        char want[300] = "";
        size_t k = 0;
        for (const char *q = u ? u + 4 : ""; *q && *q != '&' && k + 1 < sizeof want; q++)
        {
            if (*q == '%' && q[1] && q[2]) { char h[3] = { q[1], q[2], 0 }; want[k++] = (char)strtol(h, NULL, 16); q += 2; }
            else want[k++] = *q;
        }
        want[k] = 0;
        if (host_esp_logo_stall)
        {
            static const char hd[] = "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: 9000\r\n\r\n\xff\xd8";
            bq_put(&c->out, hd, sizeof hd - 1);
            c->kind = 3;
            c->closed = false;
            return;
        }
        const char *file = strstr(want, ".txt") ? NULL : strstr(want, "art.test") ? "art.jpg" : "logo.jpg";
        char fn[300];
        FILE *fp = NULL;
        if (file) { snprintf(fn, sizeof fn, "%s/%s", host_esp_logo_dir, file); fp = fopen(fn, "rb"); }
        if (!fp) { http_reply(c, "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\n\r\n", "Error 404: Unable to parse the image"); return; }
        static uint8_t im[65536];
        size_t n = fread(im, 1, sizeof im, fp);
        fclose(fp);
        char hd[160];
        snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n", (unsigned)n);
        bq_put(&c->out, hd, strlen(hd));
        bq_put(&c->out, im, n);
        c->kind = 3;
        c->closed = true;
        return;
    }
    if (c->ip[3] == 13)
    {
        host_esp_itunes_asks++;
        snprintf(host_esp_last_itunes, sizeof host_esp_last_itunes, "%s", path);
        if (strstr(path, "Artist%20One"))
            http_reply(c, "HTTP/1.1 200 OK\r\nContent-Type: text/javascript\r\n\r\n",
                       "\n\n\n{\n \"resultCount\":1,\n \"results\": [\n{\"wrapperType\":\"track\", \"artistName\":\"Artist One\", "
                       "\"artworkUrl60\":\"https://art.test/one/60x60bb.jpg\", \"artworkUrl100\":\"https://art.test/one/100x100bb.jpg\"}]\n}\n");
        else
            http_reply(c, "HTTP/1.1 200 OK\r\nContent-Type: text/javascript\r\n\r\n", "\n\n\n{\n \"resultCount\":0,\n \"results\": []\n}\n");
        return;
    }
    if (c->ip[3] == 15)
    {
        // LRCLIB: /api/get finds nothing; /api/search: plain lyrics first (no synced), then the synced ones
        host_esp_lrclib_asks++;
        snprintf(host_esp_last_lrclib, sizeof host_esp_last_lrclib, "%s", path);
        if (!strncmp(path, "/api/get?", 9))
        {
            http_reply(c, "HTTP/1.1 404 Not Found\r\nContent-Type: application/json\r\n\r\n",
                       "{\"code\":404,\"name\":\"TrackNotFound\",\"message\":\"Failed to find specified track\"}");
            return;
        }
        const char *t = strstr(path, "track_name=");
        char tn[64] = "";
        if (t) { t += 11; size_t k = 0; while (*t && *t != '&' && k < sizeof tn - 1) { if (!strncmp(t, "%20", 3)) { tn[k++] = ' '; t += 3; } else tn[k++] = *t++; } tn[k] = 0; }
        char b[2000];
        snprintf(b, sizeof b,
                 "[{\"id\":1,\"trackName\":\"%s\",\"duration\":180.0,\"instrumental\":false,\"plainLyrics\":\"Plain one\\nPlain two\",\"syncedLyrics\":null},"
                 "{\"id\":2,\"trackName\":\"%s\",\"duration\":200.0,\"instrumental\":false,\"plainLyrics\":\"x\","
                 "\"syncedLyrics\":\"[ar: Someone]\\n[00:00.50] First line of %s\\n[00:02.00][00:30.00] Second line, a rather long one that does not fit on one row\\n"
                 "[00:04.00] Caf\\u00e9 \\\"quoted\\\"\\n[00:06.00]\\n[00:08.5] Last line\"},"
                 "{\"id\":3,\"trackName\":\"later\",\"syncedLyrics\":\"[00:01.00] not this one\\n[00:03.00] second\\n[00:05.00] third\\n[00:07.00] fourth\\n[00:09.00] fifth\"}]", tn, tn, tn);
        http_reply(c, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n", b);
        return;
    }
    if (c->ip[3] == 4 || c->ip[3] == 5)
    {
        if (host_esp_api_http_silent && !c->tls) return;
        if (!strstr(r, "User-Agent: ")) { http_reply(c, "HTTP/1.1 403 Forbidden\r\n\r\n", NULL); return; }
        api(c, path);
        return;
    }
    if (c->ip[3] == 14)
    {
        // PicoAmp for Windows' MSX link
        if (!strncmp(path, "/cmd?k=", 7))
        {
            host_esp_link_keys++;
            snprintf(host_esp_last_link_key, sizeof host_esp_last_link_key, "%s", path + 7);
            http_reply(c, "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\n", "ok\n");
            return;
        }
        if (!strncmp(path, "/cover.jpg", 10))
        {
            host_esp_link_covers++;
            if (strstr(path, "w=281")) host_esp_link_big++;
            char fn[300];
            snprintf(fn, sizeof fn, "%s/art.jpg", host_esp_logo_dir);
            FILE *fp = fopen(fn, "rb");
            if (!fp) { http_reply(c, "HTTP/1.0 404 Not Found\r\n\r\n", NULL); return; }
            static uint8_t im[65536];
            size_t n = fread(im, 1, sizeof im, fp);
            fclose(fp);
            char hd[160];
            snprintf(hd, sizeof hd, "HTTP/1.0 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n", (unsigned)n);
            bq_put(&c->out, hd, strlen(hd));
            bq_put(&c->out, im, n);
            c->kind = 3;
            c->closed = true;
            return;
        }
        if (!strncmp(path, "/music/", 7)) { pc_music(c, path, r); return; }
        if (!strncmp(path, "/screen", 7))
        {
            static const char hd[] = "HTTP/1.0 200 OK\r\nContent-Type: text/x-picoamp-screen\r\nicy-name: PicoAmp on PC\r\nX-PicoAmp: 2\r\n\r\n";
            bq_put(&c->out, hd, sizeof hd - 1);
            c->kind = 5;
            c->scr_ms = c->scr_t_ms = 0;
            c->scr_song_ms = now_ms;
            c->title_no = 0;
            c->meta_count = 0;
            return;
        }
        if (!strncmp(path, "/stream.mp3", 11))
        {
            char hd[300];
            snprintf(hd, sizeof hd, "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\nicy-name: PicoAmp on PC\r\n%sX-PicoAmp: 1\r\n\r\n",
                     icy_meta ? "icy-metaint: 8192\r\n" : "");
            bq_put(&c->out, hd, strlen(hd));
            c->kind = 1;
            c->metaint = icy_meta ? 8192 : 0;
            c->until_meta = c->metaint;
            return;
        }
        http_reply(c, "HTTP/1.0 404 Not Found\r\n\r\n", NULL);
        return;
    }
    if (sec && !c->tls) { http_reply(c, "HTTP/1.1 400 Bad Request\r\n\r\n", NULL); return; }
    if (sec && !strcmp(path, "/go")) { host_esp_redirs++; http_reply(c, "HTTP/1.1 302 Found\r\nLocation: https://secure.test/stream.mp3\r\n\r\n", NULL); return; }
    if ((r1 && !strcmp(path, "/stream.mp3")) || (sec && !strcmp(path, "/stream.mp3")))
    {
        char hd[300];
        snprintf(hd, sizeof hd, "ICY 200 OK\r\nicy-name: %s\r\ncontent-type: audio/mpeg\r\n%s\r\n",
                 sec ? "Secure Radio" : "Test FM", icy_meta ? "icy-metaint: 8192\r\n" : "");
        bq_put(&c->out, hd, strlen(hd));
        c->kind = 1;
        c->metaint = icy_meta ? 8192 : 0;
        c->until_meta = c->metaint;
        return;
    }
    if ((r1 && !strcmp(path, "/plain")) || (r2 && c->port == 8000 && !strcmp(path, "/live")))
    {
        const char *hd = "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\nServer: test\r\n\r\n";
        bq_put(&c->out, hd, strlen(hd));
        c->kind = 2;
        return;
    }
    if (r1 && !strcmp(path, "/redirect")) { http_reply(c, "HTTP/1.1 302 Found\r\nLocation: http://radio2.test:8000/live\r\n\r\n", NULL); return; }
    if (r1 && !strcmp(path, "/relative")) { http_reply(c, "HTTP/1.1 301 Moved\r\nLocation: /stream.mp3\r\n\r\n", NULL); return; }
    if (r1 && !strcmp(path, "/list.pls"))
    {
        http_reply(c, "HTTP/1.1 200 OK\r\nContent-Type: audio/x-scpls\r\n\r\n",
                   "[playlist]\r\nNumberOfEntries=1\r\nFile1=http://radio.test/stream.mp3\r\nTitle1=Test FM\r\nLength1=-1\r\n");
        return;
    }
    if (r1 && (!strcmp(path, "/logo.png") || !strcmp(path, "/logo.jpg")))
    {
        host_esp_logo_gets++;
        if (host_esp_logo_stall)
        {
            static const char hd[] = "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: 90000\r\n\r\n\x89PNG\r\n\x1a\n";
            bq_put(&c->out, hd, sizeof hd - 1);
            c->kind = 3;
            c->closed = false;
            return;
        }
        char fn[300];
        snprintf(fn, sizeof fn, "%s/%s", host_esp_logo_dir, path + 1);
        FILE *fp = fopen(fn, "rb");
        if (!fp) { http_reply(c, "HTTP/1.1 404 Not Found\r\n\r\n", NULL); return; }
        static uint8_t img[200000];
        size_t n = fread(img, 1, sizeof img, fp);
        fclose(fp);
        char hd[160];
        snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: image/%s\r\nContent-Length: %u\r\n\r\n", path[7] == 'p' ? "png" : "jpeg", (unsigned)n);
        bq_put(&c->out, hd, strlen(hd));
        bq_put(&c->out, img, n);
        c->kind = 3;
        c->closed = true;
        return;
    }
    if (r1 && !strcmp(path, "/logo.txt")) { host_esp_logo_gets++; http_reply(c, "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n", "<html>a page, no picture</html>"); return; }
    if (r1 && !strcmp(path, "/aac"))
    {
        // an AAC+ station: ADTS frames, no titles
        const char *hd = "HTTP/1.0 200 OK\r\nContent-Type: audio/aacp\r\nicy-name: Cafe AAC\r\n\r\n";
        bq_put(&c->out, hd, strlen(hd));
        c->kind = 2;
        c->aac = true;
        return;
    }
    if (r1 && !strcmp(path, "/ogg")) { http_reply(c, "HTTP/1.1 200 OK\r\nContent-Type: audio/ogg\r\n\r\n", "OggS"); return; }
    http_reply(c, "HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\n\r\n", "<html>no</html>");
}

static void gen(conn_t *c, uint32_t ms)
{
    if (c->kind == 4 || c->kind == 6)
    {
        // an API reply: at host_esp_api_bps, then the server closes (6: a song, at host_esp_music_bps)
        c->credit += (double)(c->kind == 6 ? host_esp_music_bps : host_esp_api_bps) * ms / 1000.0;
        size_t k = (size_t)c->credit;
        if (k > c->pend.len) k = c->pend.len;
        if (c->out.len > 16384) k = 0;
        // (a song: the connection drops after host_esp_drop_after bytes, as a stream's)
        if (c->kind == 6 && host_esp_drop_after && c->body_sent + k >= host_esp_drop_after)
        {
            k = host_esp_drop_after > c->body_sent ? host_esp_drop_after - c->body_sent : 0;
            if (k > c->pend.len) k = c->pend.len;
            bq_put(&c->out, c->pend.b, k);
            bq_drop(&c->pend, c->pend.len);
            c->body_sent += k;
            c->closed = true;
            return;
        }
        c->body_sent += k;
        c->credit -= (double)k;
        bq_put(&c->out, c->pend.b, k);
        bq_drop(&c->pend, k);
        if (!c->pend.len) c->closed = true;
        return;
    }
    if (c->kind == 5 && !c->closed)
    {
        // the MSX link's screen: lines, in time
        char l[200];
        if (!c->meta_count || now_ms - c->scr_song_ms >= 8000)
        {
            // (as the PC: at the start its cover's state first, C)
            if (!c->meta_count) { int k = snprintf(l, sizeof l, "C%u\n", (unsigned)c->title_no + 1); bq_put(&c->out, l, (size_t)k); }
            // S<artist> TAB <title> TAB <album>
            const char *t = titles[c->title_no++ % 3], *d = strstr(t, " - ");
            int n = snprintf(l, sizeof l, "S%.*s\t%s\tThe Album\n", (int)(d - t), t, d + 3);
            bq_put(&c->out, l, (size_t)n);
            // its words: synced, one line in two rows
            static const char ly[] = "Ls\nR1000\tFirst line\nR3000\tSecond line, a long one that\nR3000\tgoes on\nR6000\tThird line\nL.\n";
            bq_put(&c->out, ly, sizeof ly - 1);
            c->scr_song_ms = now_ms;
            c->meta_count = 1;
        }
        if (c->meta_count == 1 && now_ms - c->scr_song_ms >= 1000)
        {
            // a second later: its cover is made there; and the PC's format line
            int n = snprintf(l, sizeof l, "C%u\nFSPOTIFY 48.0KHZ\n", (unsigned)c->title_no);
            bq_put(&c->out, l, (size_t)n);
            c->meta_count = 2;
        }
        if (now_ms - c->scr_t_ms >= 500)
        {
            int n = snprintf(l, sizeof l, "T %lu 200 %c 70 0\n", (unsigned long)(now_ms - c->scr_song_ms + 1000 + (getenv("HOST_ESP_T_PLUS") ? atol(getenv("HOST_ESP_T_PLUS")) : 0)), host_esp_screen_paused ? 'a' : 'p');
            bq_put(&c->out, l, (size_t)n);
            c->scr_t_ms = now_ms;
        }
        if (now_ms - c->scr_ms >= 40)
        {
            int n = 0;
            l[n++] = 'V';
            for (int b = 0; b < 24; b++) l[n++] = (char)('0' + b + 1);
            l[n++] = '0' + 20; l[n++] = '0' + 21;
            for (int i = 0; i < 64; i++) l[n++] = (char)(' ' + (i * 4 + 128 - 128 + 1) / 3);
            l[n++] = '\n';
            bq_put(&c->out, l, (size_t)n);
            c->scr_ms = now_ms;
        }
        return;
    }
    if (c->kind != 1 && c->kind != 2) return;
    if (c->closed) return;
    if (c->stall_until && now_ms < c->stall_until) return;
    double bps = host_esp_server_bps;
    if (host_esp_rtt_ms && 2144.0 * 1000.0 / host_esp_rtt_ms < bps) bps = 2144.0 * 1000.0 / host_esp_rtt_ms;
    c->credit += bps * ms / 1000.0;
    size_t want = (size_t)c->credit;
    if (c->out.len > 16384) want = 0;           // TCP window full: server waits
    c->credit -= (double)want;
    if (c->credit > 4096) c->credit = 4096;
    uint8_t tmp[4096];
    while (want)
    {
        size_t k = want > sizeof tmp ? sizeof tmp : want;
        size_t o = 0;
        while (o < k)
        {
            if (c->metaint && c->until_meta == 0)
            {
                // a title every 6th block (about 3 s at 128 kbit/s), else an empty block
                if (c->meta_count++ % 6u == 0u)
                {
                    char m[96] = { 0 };
                    int n = snprintf(m, sizeof m, "StreamTitle='%s';", titles[c->title_no++ % 3]);
                    int blocks = (n + 15) / 16;
                    tmp[o++] = (uint8_t)blocks;
                    bq_put(&c->out, tmp, o);
                    o = 0;
                    bq_put(&c->out, m, (size_t)blocks * 16u);
                }
                else tmp[o++] = 0;
                c->until_meta = c->metaint;
                continue;
            }
            const uint8_t *S = c->aac ? asrc : src;
            size_t SL = c->aac ? asrc_len : src_len;
            if (!SL) { c->closed = true; break; }           // (no sound loaded)
            tmp[o++] = S[c->src_pos];
            c->src_pos = (c->src_pos + 1) % SL;
            c->body_sent++;
            if (c->metaint) c->until_meta--;
            if (host_esp_stall_at && c->body_sent == host_esp_stall_at) { c->stall_until = now_ms + host_esp_stall_ms; host_esp_stall_at = 0; break; }
            if (host_esp_drop_after && c->body_sent >= host_esp_drop_after) { c->closed = true; break; }
        }
        bq_put(&c->out, tmp, o);
        want -= k;
        if (c->closed || (c->stall_until && now_ms < c->stall_until)) break;
    }
}

static int dns(const char *name, uint8_t *ip)
{
    static const struct { const char *n; uint8_t ip[4]; } t[] = {
        { "radio.test", { 10, 0, 0, 1 } }, { "radio2.test", { 10, 0, 0, 2 } }, { "secure.test", { 10, 0, 0, 3 } },
        { "all.api.radio-browser.info", { 10, 0, 0, 4 } }, { "de1.api.radio-browser.info", { 10, 0, 0, 4 } },
        { "nl1.api.radio-browser.info", { 10, 0, 0, 5 } }, { "ip-api.com", { 10, 0, 0, 6 } },
        { "geocoding-api.open-meteo.com", { 10, 0, 0, 7 } }, { "api.open-meteo.com", { 10, 0, 0, 8 } },
        { "news.test", { 10, 0, 0, 9 } }, { "feeds.finance.yahoo.com", { 10, 0, 0, 9 } },
        { "query1.finance.yahoo.com", { 10, 0, 0, 10 } }, { "query2.finance.yahoo.com", { 10, 0, 0, 11 } },
        { "wsrv.nl", { 10, 0, 0, 12 } }, { "itunes.apple.com", { 10, 0, 0, 13 } }, { "pc.test", { 10, 0, 0, 14 } },
        { "lrclib.net", { 10, 0, 0, 15 } } };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (!strcmp(name, t[i].n)) { memcpy(ip, t[i].ip, 4); return 0; }
    unsigned a, b, c, d;
    if (sscanf(name, "%u.%u.%u.%u", &a, &b, &c, &d) == 4) { ip[0] = (uint8_t)a; ip[1] = (uint8_t)b; ip[2] = (uint8_t)c; ip[3] = (uint8_t)d; return 0; }   // (an address)
    return -1;
}

static void request(const uint8_t *p, size_t n)
{
    uint8_t fn = p[0];
    const uint8_t *a = p + 3;
    size_t len = n - 3;
    uint32_t L = host_esp_latency_ms;
    switch (fn)
    {
        case 3: answer(L, fn, 0, &host_esp_wifi_state, 1); break;
        case 206:
        {
            char name[80] = "";
            size_t k = len - 1 < sizeof name - 1 ? len - 1 : sizeof name - 1;
            memcpy(name, a + 1, k);
            name[k] = 0;
            uint8_t ip[4];
            if (dns(name, ip) == 0) answer(host_esp_dns_ms, fn, 0, ip, 4);
            else answer(host_esp_dns_ms, fn, 2, NULL, 0);
            break;
        }
        case 13:
        {
            int slot = 0;
            for (int i = 1; i <= 4; i++) if (!conns[i].used) { slot = i; break; }
            bool tls = (a[10] & 0x04) != 0;
            bool tls_busy = false;
            for (int i = 1; i <= 4; i++) if (conns[i].used && conns[i].tls) tls_busy = true;
            if (!slot || (tls && tls_busy)) { answer(host_esp_open_ms, fn, 9, NULL, 0); break; }   // ERR_NO_FREE_CONN
            uint16_t port = (uint16_t)(a[4] | (a[5] << 8));
            bool known = (a[0] == 10 && ((a[3] >= 1 && a[3] <= 15) || (a[3] >= 20 && a[3] <= 22 && port == 1400) || (a[3] == 30 && port == 8200) || (a[3] == 31 && port == 1900)));
            if ((a[3] == 4 && host_esp_api_down) || ((a[3] == 4 || a[3] == 5) && host_esp_api_all_down) || (a[3] >= 6 && a[3] <= 9 && host_esp_web_down)) known = false;
            if (!slot || !known || (a[3] == 2 && port != 8000) || (a[3] == 14 && port != 8765)) { answer(host_esp_open_ms, fn, 3, NULL, 0); break; }
            conn_t *c = &conns[slot];
            memset(c, 0, sizeof *c);
            c->used = true;
            c->tls = tls;
            memcpy(c->ip, a, 4);
            c->port = port;
            host_esp_opens++;
            if (tls)
            {
                host_esp_tls_opens++;
                size_t k = len > 11 ? len - 11 : 0;
                if (k > sizeof host_esp_last_sni - 1) k = sizeof host_esp_last_sni - 1;
                memcpy(host_esp_last_sni, a + 11, k);
                host_esp_last_sni[k] = 0;
            }
            uint8_t cn = (uint8_t)slot;
            answer(host_esp_open_ms + (tls ? host_esp_tls_ms : 0), fn, 0, &cn, 1);
            break;
        }
        case 14:
        case 15:
        {
            uint8_t cn = a[0];
            if (cn >= 1 && cn <= 4 && conns[cn].used)
            {
                free(conns[cn].reqbuf.b);
                free(conns[cn].out.b);
                free(conns[cn].pend.b);
                memset(&conns[cn], 0, sizeof conns[cn]);
                host_esp_closes++;
                answer(L, fn, 0, NULL, 0);
            }
            else answer(L, fn, 11, NULL, 0);
            break;
        }
        case 17:
        {
            uint8_t cn = a[0];
            if (cn < 1 || cn > 4 || !conns[cn].used) { answer(L, fn, 11, NULL, 0); break; }
            conn_t *c = &conns[cn];
            bq_put(&c->reqbuf, a + 2, len - 2);
            uint8_t z = 0;
            bq_put(&c->reqbuf, &z, 1);
            c->reqbuf.len--;
            const char *eoh = strstr((char *)c->reqbuf.b, "\r\n\r\n");
            const char *cl = strstr((char *)c->reqbuf.b, "Content-Length: ");
            bool whole = eoh && (!cl || cl > eoh || c->reqbuf.len >= (size_t)(eoh + 4 - (char *)c->reqbuf.b) + (size_t)atoi(cl + 16));
            if (!c->got_request && whole) { c->got_request = true; serve(c); }
            answer(L, fn, 0, NULL, 0);
            break;
        }
        case 18:
        {
            host_esp_rcvs++;
            uint8_t cn = a[0];
            uint16_t want = (uint16_t)(a[1] | (a[2] << 8));
            if (cn < 1 || cn > 4 || !conns[cn].used) { answer(L, fn, 11, NULL, 0); break; }
            conn_t *c = &conns[cn];
            if (c->out.len == 0 && c->closed && !host_esp_close_silent) { answer(L, fn, 11, NULL, 0); break; }
            size_t k = c->out.len;
            if (k > want) k = want;
            if (k > host_esp_rcv_limit) k = host_esp_rcv_limit;
            uint8_t *buf = malloc(k + 2);
            buf[0] = 0; buf[1] = 0;
            memcpy(buf + 2, c->out.b, k);
            bq_drop(&c->out, k);
            answer(L + host_esp_delay_next_rcv, fn, 0, buf, k + 2);
            host_esp_delay_next_rcv = 0;
            free(buf);
            break;
        }
        case 16:
        {
            host_esp_state_asks++;
            uint8_t cn = a[0];
            if (cn < 1 || cn > 4 || !conns[cn].used) { answer(L, fn, 11, NULL, 0); break; }
            conn_t *c = &conns[cn];
            uint8_t r[16] = { 0 };
            r[1] = c->closed ? 7 : 4;               // CLOSE-WAIT / ESTABLISHED
            r[2] = (uint8_t)c->out.len;
            r[3] = (uint8_t)(c->out.len >> 8);
            r[6] = 0xFF; r[7] = 0xFF;
            answer(L, fn, 0, r, 16);
            break;
        }
        case 8:                                 // UDP_OPEN: [port][transient] -> the connection
        {
            if (!host_esp_sonos_udp) { answer(L, fn, 1, NULL, 0); break; }
            int slot = 0;
            for (int i = 1; i <= 4; i++) if (!conns[i].used) { slot = i; break; }
            if (!slot) { answer(L, fn, 9, NULL, 0); break; }
            memset(&conns[slot], 0, sizeof conns[slot]);
            conns[slot].used = conns[slot].udp = true;
            host_esp_opens++;
            uint8_t cn = (uint8_t)slot;
            answer(L, fn, 0, &cn, 1);
            break;
        }
        case 9:                                 // UDP_CLOSE
        {
            uint8_t cn = a[0];
            if (cn >= 1 && cn <= 4 && conns[cn].used && conns[cn].udp) { free(conns[cn].out.b); memset(&conns[cn], 0, sizeof conns[cn]); host_esp_closes++; answer(L, fn, 0, NULL, 0); }
            else answer(L, fn, 11, NULL, 0);
            break;
        }
        case 11:                                // UDP_SEND: [conn][ip 4][port 2][data]: the search answered by two speakers
        {
            uint8_t cn = a[0];
            if (cn < 1 || cn > 4 || !conns[cn].used || !conns[cn].udp) { answer(L, fn, 11, NULL, 0); break; }
            uint16_t port = (uint16_t)(a[5] | (a[6] << 8));
            if (a[1] == 239 && a[2] == 255 && a[3] == 255 && a[4] == 250 && port == 1900 && memmem(a + 7, len - 7, "ZonePlayer", 10))
                for (int k = 20; k <= 21; k++)
                {
                    char m[300];
                    int n = snprintf(m, sizeof m, "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age = 1800\r\nEXT:\r\nLOCATION: http://10.0.0.%d:1400/xml/device_description.xml\r\n"
                                                  "SERVER: Linux UPnP/1.0 Sonos/80.1\r\nST: urn:schemas-upnp-org:device:ZonePlayer:1\r\n\r\n", k);
                    uint8_t h[8] = { 10, 0, 0, (uint8_t)k, 0x6C, 0x07, (uint8_t)(n >> 8), (uint8_t)n };   // (from :1900; its length first, for the queue)
                    bq_put(&conns[cn].out, h, 8);
                    bq_put(&conns[cn].out, m, (size_t)n);
                }
            if (a[1] == 239 && a[2] == 255 && a[3] == 255 && a[4] == 250 && port == 1900 && memmem(a + 7, len - 7, "MediaServer", 11))
                for (int k = 30; k <= 31; k++)
                {
                    char m[300];
                    int n = snprintf(m, sizeof m, "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nEXT:\r\nLocation: http://10.0.0.%d:%s\r\n"
                                                  "SERVER: Linux/5 UPnP/1.0 MiniDLNA/1.3\r\nST: urn:schemas-upnp-org:device:MediaServer:1\r\n\r\n", k, k == 30 ? "8200/rootDesc.xml" : "1900/igd.xml");
                    uint8_t h[8] = { 10, 0, 0, (uint8_t)k, 0x6C, 0x07, (uint8_t)(n >> 8), (uint8_t)n };
                    bq_put(&conns[cn].out, h, 8);
                    bq_put(&conns[cn].out, m, (size_t)n);
                }
            answer(L, fn, 0, NULL, 0);
            break;
        }
        case 12:                                // UDP_RCV: [conn][size 2] -> [ip 4][port 2][data], or ERR_NO_DATA
        {
            uint8_t cn = a[0];
            if (cn < 1 || cn > 4 || !conns[cn].used || !conns[cn].udp) { answer(L, fn, 11, NULL, 0); break; }
            conn_t *c = &conns[cn];
            if (c->out.len < 8) { answer(L, fn, 3, NULL, 0); break; }
            size_t n = (size_t)(c->out.b[6] << 8 | c->out.b[7]);
            uint8_t *buf = malloc(6 + n);
            memcpy(buf, c->out.b, 6);
            memcpy(buf + 6, c->out.b + 8, n);
            bq_drop(&c->out, 8 + n);
            answer(L, fn, 0, buf, 6 + n);
            free(buf);
            break;
        }
        default:
            answer(L, fn, 1, NULL, 0);
    }
}

static void parse_tx(void)
{
    while (tx.len >= 3)
    {
        size_t len = ((size_t)tx.b[1] << 8) | tx.b[2];
        if (tx.len < 3 + len) return;
        request(tx.b, 3 + len);
        bq_drop(&tx, 3 + len);
    }
}

// called every simulated millisecond
void host_esp_tick(uint32_t now)
{
    uint32_t ms = now > now_ms ? now - now_ms : 0;
    now_ms = now;
    for (int i = 1; i <= 4; i++) if (conns[i].used) gen(&conns[i], ms ? ms : 0);
    // move released answers onto the wire, at most uart_bpms bytes per ms
    size_t budget = (size_t)host_esp_uart_bpms * (ms ? ms : 1);
    while (answers && answers->at <= now_ms && budget)
    {
        ans_t *a = answers;
        size_t k = a->data.len < budget ? a->data.len : budget;
        bq_put(&uart_rx, a->data.b, k);
        bq_drop(&a->data, k);
        budget -= k;
        if (!a->data.len) { answers = a->next; free(a->data.b); free(a); }
    }
}

void host_esp_reset(void)
{
    for (int i = 1; i <= 4; i++) { free(conns[i].reqbuf.b); free(conns[i].out.b); free(conns[i].pend.b); memset(&conns[i], 0, sizeof conns[i]); }
    while (answers) { ans_t *a = answers; answers = a->next; free(a->data.b); free(a); }
    uart_rx.len = 0;
    tx.len = 0;
}

// a connection some earlier program left open in the ESP (survives an MSX reset)
void host_esp_leftover(bool tls)
{
    for (int i = 1; i <= 4; i++)
        if (!conns[i].used) { memset(&conns[i], 0, sizeof conns[i]); conns[i].used = true; conns[i].tls = tls; conns[i].ip[0] = 192; host_esp_opens++; return; }
}

int host_esp_open_conns(void)
{
    int n = 0;
    for (int i = 1; i <= 4; i++) n += conns[i].used;
    return n;
}

bool host_esp_owned(void) { return owned; }

// ---------------- HAL ----------------
bool pva_hal_net_present(void) { return host_esp_present; }

bool pva_hal_net_open(void)
{
    if (!host_esp_present) return false;
    owned = true;
    return true;
}

void pva_hal_net_close(void)
{
    owned = false;
    host_esp_rx_dropped += (uint32_t)uart_rx.len;
    uart_rx.len = 0;
}

size_t pva_hal_net_write(const uint8_t *p, size_t n)
{
    if (!owned) return 0;
    bq_put(&tx, p, n);
    parse_tx();
    return n;
}

size_t pva_hal_net_read(uint8_t *p, size_t n)
{
    if (!owned) return 0;
    if (n > uart_rx.len) n = uart_rx.len;
    memcpy(p, uart_rx.b, n);
    bq_drop(&uart_rx, n);
    return n;
}

static uint8_t stream_ram[256u * 1024u];
uint8_t *pva_hal_stream_ram(size_t *size)
{
    *size = host_stream_ram_size < sizeof stream_ram ? host_stream_ram_size : sizeof stream_ram;
    return *size ? stream_ram : NULL;
}
