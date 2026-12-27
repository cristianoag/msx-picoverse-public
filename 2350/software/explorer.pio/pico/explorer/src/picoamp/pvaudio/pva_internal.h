// MSX PICOVERSE PROJECT
// pva_internal.h - PicoVerse Audio Engine internals (core 1 side).

#ifndef PVA_INTERNAL_H
#define PVA_INTERNAL_H

#include "pva.h"

#ifdef PVA_HOST
#define pva_barrier() __sync_synchronize()
#else
#include "hardware/sync.h"
#define pva_barrier() __dmb()
#endif

// register window + mailbox, shared by both cores
extern volatile uint8_t *pva_win;
typedef struct
{
    volatile uint32_t post_count;   // core 0: +1 per CMD_CODE write
    volatile uint8_t  token;
    volatile uint8_t  code;
} pva_mailbox_t;
extern pva_mailbox_t pva_mailbox;

// arena
void *pva_alloc(size_t size);       // zeroed, 4-byte aligned; NULL when full
size_t pva_arena_free(void);
size_t pva_arena_size(void);

// log (engine/LOG command)
void pva_log(const char *fmt, ...);
size_t pva_log_dump(char *out, size_t size);
uint16_t pva_log_count(void);

// hardware layer (pva_hal_pico.c, or the host/emulator one)
bool     pva_hal_audio_init(void);
int16_t *pva_hal_audio_acquire(uint32_t *max_frames);   // NULL: no free buffer
void     pva_hal_audio_commit(uint32_t frames, uint32_t sample_rate);
void     pva_hal_audio_mute(bool mute);
uint32_t pva_hal_millis(void);

// ESP-01 link (UNAPI ESP8266 firmware behind the cartridge UART). The engine
// owns it between open and close; the MSX side's WiFi registers are quiet then.
bool     pva_hal_net_open(void);                         // false: no ESP link
bool     pva_hal_net_present(void);
void     pva_hal_install_fault_handler(void);           // crash notes in the window (firmware)                      // an ESP answered at start-up
void     pva_hal_net_close(void);
size_t   pva_hal_net_write(const uint8_t *p, size_t n);  // non-blocking, bytes taken
size_t   pva_hal_net_read(uint8_t *p, size_t n);         // non-blocking, bytes given
// RAM for the stream buffer outside the arena (NULL: none)
uint8_t *pva_hal_stream_ram(size_t *size);

// decoder (pva_decode.c)
typedef struct
{
    char     title[PVA_ST_TITLE_LEN];
    char     artist[PVA_ST_ARTIST_LEN];
    char     album[PVA_ST_ALBUM_LEN];
    bool     tagged;
    uint8_t  format;                // PVA_DE_MP3 / PVA_DE_WAV
    uint32_t total_seconds;
    uint32_t bitrate_kbps;
    uint32_t sample_rate;
    uint8_t  channels;
    bool     seekable;
    uint32_t pic_pos, pic_len;      // the tag's picture (APIC, JPEG): where in the file; len 0 = none
    bool     pic_front;             // it is the front cover
} pva_track_info_t;

bool pva_dec_init(void);
const char *pva_dec_path(void);           // the file that is open (FatFs path)
int  pva_dec_open(const char *fatfs_path, pva_track_info_t *info);  // PVA_OK / PVA_E_xxx
void pva_dec_close(void);
bool pva_dec_active(void);
// Produce at most one block of audio. Returns 1 if audio was produced,
// 0 if nothing could be done now (no free buffer), -1 at the end of the track.
int  pva_dec_step(void);
int  pva_dec_seek(uint32_t seconds);
uint32_t pva_dec_elapsed(void);
uint32_t pva_dec_elapsed_ms(void);
void pva_dec_set_volume(uint8_t vol);     // 0..100
void pva_dec_set_balance(uint8_t bal);    // 0 left .. 50 centre .. 100 right
void pva_dec_vu(uint8_t *l, uint8_t *r);
uint8_t pva_dec_last_fresult(void);

// shared ESP link (pva_esp.c)
#define PVA_FN_NETSTATE     3u
#define PVA_FN_TCPOPEN      13u
#define PVA_FN_TCPCLOSE     14u
#define PVA_FN_TCPABORT     15u
#define PVA_FN_TCPSTATE     16u
#define PVA_FN_TCPSEND      17u
#define PVA_FN_TCPRCV       18u
#define PVA_FN_DNS          206u
#define PVA_FN_UDPOPEN      8u      // (the Sonos search: SSDP over UDP)
#define PVA_FN_UDPCLOSE     9u
#define PVA_FN_UDPSEND      11u
#define PVA_FN_UDPRCV       12u
#define PVA_FN_GAME         240u    // the game link (pva_game.c): PicoAmp for Windows only, over the USB cable
#define PVA_RC_NO_FREE_CONN 9u      // UNAPI ERR_NO_FREE_CONN
typedef struct pva_esp_slot
{
    uint8_t  txq[320];
    uint16_t txq_len;
    uint8_t  want_fn;           // 0 = nothing asked
    bool     queued;            // waits for the wire
    uint32_t timeout_ms;
    // the answer
    bool     rsp_done, rsp_timeout;
    uint8_t  rc;
    uint16_t pgot;              // payload bytes received
    uint8_t  pfirst[8];         // first payload bytes (ip, conn, state)
    uint32_t rcv_data;          // TCP_RCV data bytes (given to 'data')
    void   (*data)(const uint8_t *p, size_t n);
} pva_esp_slot_t;
void pva_esp_register(pva_esp_slot_t *s);
// the game link (pva_game.c)
int  pva_game_cmd(const uint8_t *args);
void pva_game_poll(void);
bool pva_usb_on(void);
bool pva_esp_acquire(void);     // take the link (false: no ESP)
void pva_esp_release(void);
bool pva_esp_link_open(void);
void pva_esp_request(pva_esp_slot_t *s, uint8_t fn, const uint8_t *a, size_t n, const uint8_t *b, size_t m, uint32_t timeout);
void pva_esp_finish_now(pva_esp_slot_t *s, uint8_t fn);
bool pva_esp_finished(const pva_esp_slot_t *s);
void pva_esp_clear(pva_esp_slot_t *s);
void pva_esp_shorten(pva_esp_slot_t *s, uint32_t ms);
void pva_esp_io(void);
bool pva_esp_quiet(void);       // no request on the wire (the link may change transport now)

uint8_t pva_net_conn(void);     // the stream's ESP connection (0 = none)
uint8_t *pva_net_spare(size_t *size);   // stream RAM the ring does not use
void   pva_net_lend_tls(bool on);     // a web request borrows the stream's TLS connection (the ESP-01 has one)
bool   pva_net_tls_free(void);        // the stream holds none now
bool   pva_net_is_tls(void);          // the stream's URL is https
void   *pva_net_ring_borrow(size_t n, bool make_room);  // the ring's end for a stream that needs little of it (NULL: no); pva_net_ring_return()
void    pva_net_ring_return(void);
void   *pva_net_spare_take(size_t n);   // a piece of it for good (NULL: none left)
void   *pva_net_ring_idle(size_t n);     // the stream ring while no stream plays (covers): NULL else
#define PVA_ART_KEEP (48u * 1024u)       // stream RAM kept for the covers' online part (a big stream RAM only)
void   *pva_net_art_block(size_t n);     // that block, once (NULL: none)
uint8_t pva_dir_conn(void);     // the directory's

// the Radio Browser directory (pva_dir.c)
#define PVA_DIRQ_COUNTRIES  1
#define PVA_DIRQ_STATIONS   2
bool        pva_dir_init(void);
bool        pva_dir_available(void);
int         pva_dir_start(uint8_t kind, const char *path);  // PVA_OK / PVA_E_NOWIFI / PVA_E_BUSY
void        pva_dir_cancel(void);
int         pva_dir_more(const char *path);     // continue the list (entries are added)
uint16_t    pva_dir_raw(void);                  // stations in the last reply, before the filters
void        pva_dir_poll(void);
bool        pva_dir_busy(void);
uint8_t     pva_dir_state(void);    // PVA_DIRS_xxx
uint8_t     pva_dir_error(void);
uint16_t    pva_dir_http(void);
uint8_t     pva_dir_kind(void);
bool        pva_dir_truncated(void);
uint16_t    pva_dir_count(void);
const char *pva_dir_name(uint16_t i);
const char *pva_dir_url(uint16_t i);
const char *pva_dir_uuid(uint16_t i);
uint16_t    pva_dir_num(uint16_t i);  // bitrate (stations) or station count (countries)
void        pva_dir_click(const char *uuid);
void        pva_dir_urlenc(char *out, size_t size, const char *s);
void        pva_dir_clear(void);                // the results emptied (a list made here: the Sonos rooms)
bool        pva_dir_add(const char *name, const char *url);   // a station added to them (false: no room)
void        pva_dir_sort(void);                 // by name (folders first: extra "d...")
bool        pva_dir_add_entry(const char *name, const char *url, const char *extra, uint16_t num);   // (extra: uuid's place)
uint8_t    *pva_dir_cache(size_t *size);    // RAM the engine may use to keep a list

// stream input for the decoder (pva_decode.c)
int  pva_dec_open_stream(pva_track_info_t *info);       // MP3 from pva_net_read()
bool pva_dec_is_stream(void);
int  pva_dec_open_remote(pva_track_info_t *info);       // a song from a music server (pva_net_start_file): MP3 or WAV, its length, seeking
bool pva_dec_is_remote(void);
bool pva_dec_remote_want(uint32_t *at);                 // the song is to come again from this byte (true once)
bool pva_dec_take_info(void);                           // its tags and length are known now (true once)
void pva_dec_frame_info(pva_track_info_t *info);        // rate/channels/bitrate of the last frame

// network streams (pva_net.c)
typedef struct
{
    uint8_t  state;                 // PVA_NET_xxx
    uint8_t  err;                   // PVA_NERR_xxx of the last failure
    uint16_t http;                  // last HTTP status
    uint32_t rx_bytes;              // audio bytes received
    uint32_t rate_bps;              // bytes per second, about the last 2 s
    uint16_t reconnects;
    uint16_t rcv_max;               // TCP_RCV request size in use
    uint32_t dns_ms, open_ms;       // time of the last DNS lookup and TCP/TLS open
    uint32_t back_ms;               // after the last lend: its reconnect, until audio comes again
    uint32_t gaps;                  // receive pauses longer than 500 ms
    uint32_t longest_gap_ms;
    uint32_t esp_errors;            // ESP answers with an error code
    uint32_t overflow;              // UART bytes lost (ring full)
    bool     tls;
    uint8_t  title_gen;             // +1 for every new stream title
} pva_net_stats_t;

bool pva_net_init(size_t keep);     // keep: bytes of the stream RAM left to the spare (the news)
int    pva_net_start(const char *url);          // PVA_OK, PVA_E_ARGS, PVA_E_NOWIFI
void   pva_net_stop(void);
void   pva_net_poll(void);
bool   pva_net_active(void);
size_t pva_net_read(uint8_t *dst, size_t n);    // audio bytes from the buffer
int    pva_net_start_file(const char *url, uint32_t from);   // a song from a music server, from this byte (Range)
uint32_t pva_net_file_total(void);              // its length (0: not known yet)
bool   pva_net_file_done(void);                 // all of it is in the buffer (or was)
size_t pva_net_buffered(void);
size_t pva_net_capacity(void);
bool   pva_net_ended(void);                     // failed for good and the buffer is empty
const pva_net_stats_t *pva_net_stats(void);
const char *pva_net_station(void);              // icy-name (or "")
uint8_t     pva_net_picoamp(void);    // the station is PicoAmp for Windows (the MSX link): 1 its sound, 2 its screen (0 no): the keys go to it
const char *pva_net_stream_title(void);         // StreamTitle (or "")
const char *pva_net_host(void);

// equalizer (pva_eq.c)
void pva_eq_set(const int8_t *gains);           // PVA_EQ_BANDS gains in dB
void pva_eq_get(int8_t *gains);
void pva_eq_reset(void);                        // a new track: clear the filter state
void pva_eq_process(int16_t *stereo, uint32_t frames, uint32_t rate);

// visualisation (pva_viz.c)
void pva_viz_init(void);
void pva_viz_feed(const int16_t *stereo, uint32_t frames, uint32_t rate);
void pva_viz_poll(bool playing);
void pva_viz_get(uint8_t *levels, uint8_t *peaks, uint8_t *vu_lr);
// the bars from elsewhere (the MSX link's screen: the PC's): levels 0..31 (PVA_VIZ_BANDS), VU, 64 scope samples;
// shown for 0.5 s; the arrays stay the caller's (they are read until then)
void pva_viz_set(const uint8_t *levels, const uint8_t *vu_lr, const int8_t *scope);

// streaming JSON (pva_json.c)
#define PVA_JSON_DEPTH      6
#define PVA_JSON_VALUE      1       // a value: path, its text, index in the innermost array
#define PVA_JSON_END        2       // an object ended (path = where it was)
typedef struct pva_json pva_json_t;
typedef void (*pva_json_cb)(pva_json_t *j, int ev, const char *path, const char *val, uint16_t idx);
struct pva_json
{
    pva_json_cb cb;
    void    *user;
    uint8_t  depth;
    bool     is_arr[PVA_JSON_DEPTH];
    uint16_t idx[PVA_JSON_DEPTH];
    char     name[PVA_JSON_DEPTH][32];
    bool     in_str, esc, is_key, expect_key, have_val, seen, done;
    uint8_t  uhex, klen;
    uint32_t ucp;
    char     key[32];
    char     val[200];
    uint16_t vlen;
    char     pbuf[96];
};
void pva_json_reset(pva_json_t *j);         // keeps cb and user
void pva_json_byte(pva_json_t *j, char c);

// web requests (pva_web.c)
#define PVA_WEB_IDLE        0
#define PVA_WEB_BUSY        1
#define PVA_WEB_DONE        2
#define PVA_WEB_FAILED      3
typedef bool (*pva_web_body_fn)(const uint8_t *p, size_t n);   // true: enough
typedef void (*pva_web_done_fn)(bool ok);
bool     pva_web_init(void);
int      pva_web_get(const char *url, pva_web_body_fn body, pva_web_done_fn done);
// a SOAP request (POST, text/xml): action and body stay the caller's until 'done'
int      pva_web_soap(const char *url, const char *action, const char *body, size_t len, pva_web_body_fn bodyfn, pva_web_done_fn done);
void     pva_web_poll(void);
bool     pva_web_busy(void);
void     pva_web_abort(void);
void     pva_web_no_lend(void);         // the next request does not borrow the stream's TLS connection
uint8_t  pva_web_result(void);
uint8_t  pva_web_error(void);           // PVA_NERR_xxx
uint16_t pva_web_http(void);

// settings text, PICOAMP.INI (pva_cfg.c)
#define PVA_CFG_MAX         1000u   // the MSX reads it in one reply
void        pva_cfg_load(const char *t, size_t n);
void        pva_cfg_setup(void);            // its text in the arena (pva_core1_init)
char       *pva_cfg_buffer(void);           // (PVA_CFG_MAX + 1 bytes to read the file into; NULL before setup)
const char *pva_cfg_text(size_t *n);
bool        pva_cfg_get(const char *sk, char *out, size_t size);   // "section.key"
bool        pva_cfg_set(const char *sk, const char *val);          // false: no room
uint8_t     pva_cfg_gen(void);

// time, place and weather now (pva_clock.c)
void pva_clock_http_date(const char *v);
bool pva_clock_have_time(void);
void pva_clock_civil(uint32_t epoch, int *year, uint8_t *mon, uint8_t *day, uint8_t *hour, uint8_t *min, uint8_t *wday);  // (wday: 0 Monday)
void pva_clock_poll(void);
void pva_clock_enable(void);
void pva_clock_cfg_changed(void);
int  pva_clock_info(void);
int  pva_clock_loc_ip(void);
int  pva_clock_search(const char *text);
int  pva_clock_list(void);
int  pva_clock_pick(uint8_t i);
int  pva_clock_wx(void);
bool pva_clock_local(uint8_t *hour, uint8_t *min, uint8_t *wday);
void pva_engine_extra(uint8_t *out);     // PVA_CK_EXTRA.. (sleep, alarm, news)

// news feeds (pva_news.c)
int  pva_news_cmd(uint8_t code, const uint8_t *args);   // PVA_C_NEWS_xxx
#define PVA_NEWS_KEEP (24u * 1024u)    // the news' memory from the stream RAM (Nextor modes)
void pva_news_init(size_t keep);       // takes 'keep' bytes of the stream RAM (before the directory does)
void pva_news_poll(void);
void pva_news_state(uint8_t *out);      // PVA_CK_NEWS_STATE.. (11 bytes)
typedef struct { const char *name; } pva_news_topic_t;
typedef struct { uint8_t topic; const char *code, *name, *url; } pva_news_feed_t;
extern const pva_news_topic_t pva_news_topics[];   // ends with a NULL name
extern const pva_news_feed_t  pva_news_cat[];      // ends with a NULL name
extern const char pva_news_default_favs[];
char    pva_fold_ascii(uint32_t c);     // a character to the MSX font's ASCII (0: none)
int64_t pva_days_from_civil(int y, unsigned m, unsigned d);
void    pva_civil_from_days(int64_t z, int *y, unsigned *m, unsigned *d);
bool    pva_clock_utc(int64_t *now, int32_t *offset);   // false: no time yet (offset 0 without the zone)

// the market monitor (pva_markets.c, its catalogue pva_markets_cat.c)
typedef struct { const char *sym, *name; uint8_t dec; } pva_mkt_item_t;
typedef struct { uint8_t region; const char *name; const pva_mkt_item_t *items; uint8_t n; } pva_mkt_list_t;
extern const char *const pva_mkt_region_codes[];    // end with NULL
extern const char *const pva_mkt_region_names[];
extern const pva_mkt_list_t pva_mkt_lists[];        // ends with a NULL name
typedef struct { const char *sym, *name; const pva_mkt_item_t *items; uint8_t n; } pva_mkt_members_t;
extern const pva_mkt_members_t pva_mkt_members[];   // an index's symbol and its members; ends with a NULL symbol
int  pva_news_fetch_url(const char *name, const char *url);   // a feed that is not one of My feeds (PVA_NEWS_EXT)
void pva_markets_init(void);
void pva_markets_poll(void);
int  pva_markets_cmd(uint8_t code, const uint8_t *args);    // PVA_C_MKT_xxx
void pva_markets_state(uint8_t *out);               // PVA_CK_MKT_STATE.. (4 bytes)
const char *pva_clock_zone(void);                   // "Europe/Amsterdam" ("": not known yet)
pva_json_t *pva_clock_json(void);                   // the clock's JSON reader (one web request runs at a time)
void pva_web_agent(const char *ua);                 // the next request's User-Agent (then the usual one again)

// replies (pva_engine.c)
void pva_reply_byte(uint8_t b);
void pva_reply_str(const char *s);
size_t pva_log_tail(char *out, size_t size);     // the newest log lines, 0-terminated each
uint32_t pva_web_length(void);                   // the body's Content-Length (0: none)
bool     pva_web_lending(void);                  // the radio lent its TLS connection to this request
int      pva_web_get_from(const char *url, uint32_t from, pva_web_body_fn body, pva_web_done_fn done);
void     pva_web_hold(bool on);                  // the body's reading waits (the connection stays)
void pva_reply_patch16(uint32_t at, uint16_t v);   // a u16 at that place of the reply (little-endian)

// helpers
int  pva_kind_from_name(const char *name);   // PVA_DE_xxx or 0
bool pva_is_m4a(const char *name);          // an .M4A: from the card only (not from a music server)
void pva_copy_ascii(char *dst, size_t size, const char *src, size_t src_len);
// the MSX's own accented letters (PVA_C_CHARSET 1): the folding keeps them as Latin-1 (0xC0-0xFF:
// folding again gives the same); text for the MSX becomes its codes there
extern bool pva_msx_chars;
size_t pva_to_msx(char *dst, size_t size, const char *src, size_t n);     // the text for the MSX (any of the three)
size_t pva_to_utf8(char *dst, size_t size, const char *src);              // for the web and the card

// Sonos speakers in the network (pva_sonos.c): the rooms (a search), and one room as the MSX link's
// screen: pva_net plays "sonos://<ip>:<port>/<RINCON id>#<room>" as such a station
void        pva_sonos_init(void);               // (before pva_dir_init: its UDP slot from the spare RAM)
int         pva_sonos_search(void);             // the rooms into pva_dir's results: PVA_E_BUSY, then pva_sonos_state()
uint8_t     pva_sonos_state(void);              // PVA_DIRS_xxx of the search
uint8_t     pva_sonos_error(void);              // PVA_NERR_xxx
void        pva_sonos_cancel(void);
bool        pva_sonos_url(const char *u);       // a sonos:// address
int         pva_sonos_start(const char *u);     // (pva_net_start)
void        pva_sonos_stop(void);
bool        pva_sonos_on(void);                 // a room plays
size_t      pva_sonos_read(uint8_t *dst, size_t n);   // its screen's lines, as the PC's /screen sends them
void        pva_sonos_key(const char *k);       // a key, as the MSX link's (/cmd?k=...)
void        pva_sonos_poll(void);
pva_esp_slot_t *pva_sonos_udp(void);            // the search's UDP slot (Network's search borrows it)
void        pva_sonos_udp_back(void);
uint8_t    *pva_net_sonos_mem(size_t *size);    // the stream ring while a room plays (no sound comes)
// covers (pva_art.c)
bool    pva_art_init(void);
void    pva_art_track(const char *fatfs_path, uint32_t pic_pos, uint32_t pic_len, const char *artist, const char *album, const char *title);
void    pva_art_none(void);
void    pva_art_station(const char *url, const char *uuid, const char *name);
void    pva_art_song(const char *artist, const char *title);
void    pva_art_song_direct(const char *img_url);    // the song's cover at this address (80 x 80 JPEG, no proxy): the MSX link
bool    pva_art_online(void);
uint8_t *pva_art_borrow(size_t *n);     // the covers' memory for the pictures (NULL: none); covers stop
void    pva_art_giveback(void);         // and back: the cover of what plays is made again
void    pva_cover_redo(void);           // (pva_engine.c: the cover of what plays, again)
// pictures (pva_pics.c)
void    pva_pics_poll(void);
int     pva_pics_cmd(uint8_t code, const uint8_t *args, size_t n);
void    pva_pics_close(void);
bool    pva_pics_open(void);
uint8_t pva_pics_saver(void);
const char *pva_net_url(void);
bool    pva_card_writes(void);
// the default pictures (pva_art_defaults.c): 80 x 80 baseline JPEGs
#define PVA_ART_DEFAULTS 3
extern const uint8_t *const pva_art_default[PVA_ART_DEFAULTS];
extern const uint16_t pva_art_default_len[PVA_ART_DEFAULTS];
extern const uint8_t *const pva_art_default_big[PVA_ART_DEFAULTS];
extern const uint16_t pva_art_default_big_len[PVA_ART_DEFAULTS];
// what the cover shows, for a bigger picture of it (the pictures' full screen cover)
enum { PVA_SRC_NONE, PVA_SRC_FILE, PVA_SRC_MEM, PVA_SRC_URL };
typedef struct
{
    uint8_t     kind;
    const char *s;                  // a file's path (FatFS), a picture's address
    uint32_t    pos, len;           // a file: where the JPEG is in it (len 0: all of it)
    const uint8_t *p;               // a picture in memory (len bytes)
} pva_art_src_t;
bool    pva_art_source(pva_art_src_t *s);
void    pva_art_recount(void);              // the card's copies counted again (kept to [cover] keeplogos, keepcovers)   // false: no cover (or one in the making)

void    pva_art_poll(void);
int     pva_art_cmd(uint8_t code, const uint8_t *args);
uint8_t pva_art_state(void);
uint8_t pva_art_gen(void);

// ---------------------------------------------------------------- Network (pva_media.c)
int         pva_media_search(const char *pc);   // PVA_E_BUSY: the sources are looked for (pc: "http://ip:port" of PicoAmp for Windows, or "")
int         pva_media_open(uint8_t i);          // a source's top folder, into the directory's results: PVA_E_BUSY
int         pva_media_enter(const char *id, const char *name);
int         pva_media_up(void);                 // PVA_E_RANGE: at the source's top
int         pva_media_next(void);               // the folder's next page, added
bool        pva_media_more(void);               // the folder has more than the list
void        pva_media_poll(void);
void        pva_media_cancel(void);
uint8_t     pva_media_state(void);              // PVA_DIRS_xxx
uint8_t     pva_media_error(void);
bool        pva_media_valid(void);              // the sources are known (the work memory kept)
uint8_t     pva_media_count(void);
const char *pva_media_name(uint8_t i);
void        pva_media_where(char *out, size_t n);  // "Source/Folder/..."

#endif
