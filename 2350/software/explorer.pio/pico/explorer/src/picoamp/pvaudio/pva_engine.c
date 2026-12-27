// MSX PICOVERSE PROJECT
// pva_engine.c - PicoVerse Audio Engine: commands, folders, play list (core 1).
//
// This work is licensed under a "Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International
// License". https://creativecommons.org/licenses/by-nc-sa/4.0/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff.h"
#include "pva_internal.h"
#include "pva_cover.h"

#define DIR_MAX         1024u
#define DIR_POOL        (16u * 1024u)
#define PL_MAX          512u
#define PL_POOL         (16u * 1024u)
#define PATH_MAX_LEN    240u
#define STATUS_MS       40u
#define HEARTBEAT_MS    5u

typedef struct { uint32_t size; uint16_t name; uint8_t type; uint8_t pad; } dent_t;

static FATFS    fs;
static bool     mounted;
static uint8_t  mount_fr = 0xFF;
static uint8_t  last_fr;

// open folder
static dent_t  *dir_ent;
static char    *dir_pool;
static uint32_t dir_pool_used;
static uint16_t dir_count;
static char     cur_dir[PATH_MAX_LEN + 1];   // "" = root, else "/A/B"
static bool     dir_open;
static uint8_t  dir_gen;

// play list (full paths, "/A/B/x.mp3")
static uint16_t *pl_off;
static uint16_t *pl_order;
static char     *pl_pool;
static uint32_t  pl_pool_used;
static uint16_t  pl_count, pl_pos;
static uint8_t   pl_kind;
static char      pl_m3u_dir[PATH_MAX_LEN + 1];

// playback
static uint8_t  state = PVA_STATE_STOPPED;
static uint8_t  mode;
static uint8_t  volume = 80;
static bool     muted;
static uint8_t  balance = 50;
static uint8_t  play_error;
static uint16_t track_id;
static pva_track_info_t info;
static uint32_t rng = 12345;

static uint8_t *args;               // PVA_ARGS_SIZE, in the arena
static uint8_t *reply;
static uint32_t reply_len;
static uint32_t handled_post;
static uint32_t last_status_ms, last_hb_ms, last_poll_ms, max_gap_ms;
static uint8_t  hb;
static uint8_t  seq;
static bool     status_dirty = true;
static const uint8_t *stack_base;
static size_t   stack_size;
static bool     ready;              // all buffers allocated; else only PING/LOG/DIAG

// streams: play list entries "http(s)://...", optionally followed by
// STATION_SEP and a station name (from #EXTINF or PLAY_URL)
#define STATION_SEP     '\x1f'
#define URL_MAX_LEN     255u
static bool     buffering;          // a stream fills its buffer, no decoding
static uint32_t prefill;            // bytes to wait for before decoding
static uint16_t stream_underruns;
static uint8_t  shown_title_gen;
static char     given_station[PVA_ST_ALBUM_LEN];

// internet radio: virtual folders over the Radio Browser directory
#define RADIO_ENTRY     "Internet radio"
#define RADIO_PATH      "/" RADIO_ENTRY
enum { V_CARD, V_HOME, V_COUNTRIES, V_GENRES, V_DECADES, V_STATIONS, V_FAVS, V_NET, V_NDIR };
#define NET_ENTRY       "Network"           // the music of other computers in the house (pva_media.c)
#define NET_PATH        "/" NET_ENTRY
#define NET_MORE        "More..."
#define NETFILE         '\x1e'              // a play list entry: a song of Network (its address, name, artist, album)
#define FAV_FILE        "/RADIOFAV.M3U"     // favourites (PicoPlay writes it through SymbOS)
#define FAV_FOLDER      "Favourites"
#define SONOS_FOLDER    "Sonos"             // the Sonos rooms of the network (pva_sonos.c), a station list
#define PAGE_STATIONS   60u
#define MORE_ENTRY      "More stations..."
static char     st_query[200];      // the station list's query, for "more"
static uint16_t st_offset;
static bool     st_more;            // the list ends with MORE_ENTRY
static uint8_t  vlevel;             // V_CARD: cur_dir is a folder on the card
static uint8_t  vparent;            // where ".." of a station list goes
static bool     radio_entry;        // the card's root listing starts with RADIO_ENTRY
static bool     dir_wait;           // a list is being fetched
static uint8_t  want_level, want_parent;
static char     want_title[48];
static uint8_t  dstate, derr;       // PVA_ST_DIR_STATE / DIR_ERR
static uint16_t ccache_n;           // countries kept in pva_dir_cache()
static bool     sonos_wait;         // the Sonos rooms are searched (pva_sonos.c: its memory is pva_dir_cache())
static bool     media_wait;         // Network: its sources are searched or a folder is asked for (pva_media.c, the same memory)
static bool     net_entry;          // the root listing has NET_ENTRY (after RADIO_ENTRY)

// ---------------------------------------------------------------- helpers
static void fs_refresh(void)
{
    // Nextor writes the card behind FatFS' back (raw sectors through the
    // Sunrise IDE emulation): drop FatFS' cached sector before every command.
    if (mounted && !fs.wflag)
        fs.winsect = (LBA_t)0 - 1;
}

static bool do_mount(void)
{
    f_mount(NULL, "0:", 0);
    FRESULT fr = f_mount(&fs, "0:", 1);
    mount_fr = (uint8_t)fr;
    mounted = (fr == FR_OK);
    if (mounted)
        pva_log("mounted FAT%s, %lu KB clusters", fs.fs_type == FS_FAT12 ? "12" : fs.fs_type == FS_FAT16 ? "16" : fs.fs_type == FS_FAT32 ? "32" : "ex",
                (unsigned long)(fs.csize / 2u));
    else
    {
        last_fr = (uint8_t)fr;
        pva_log("mount failed, FRESULT %d", (int)fr);
    }
    return mounted;
}

static char upc(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static int name_cmp(const char *a, const char *b)
{
    for (;; a++, b++)
    {
        char ca = upc(*a), cb = upc(*b);
        if (ca != cb || !ca) return (int)(uint8_t)ca - (int)(uint8_t)cb;
    }
}

static int dent_cmp(const void *pa, const void *pb)
{
    const dent_t *a = pa, *b = pb;
    if (a->type == PVA_DE_PARENT) return -1;
    if (b->type == PVA_DE_PARENT) return 1;
    bool da = a->type == PVA_DE_DIR, db = b->type == PVA_DE_DIR;
    if (da != db) return da ? -1 : 1;
    return name_cmp(dir_pool + a->name, dir_pool + b->name);
}

static void fatfs_path(char *out, size_t size, const char *path)
{
    snprintf(out, size, "0:%s", path[0] ? path : "/");
}

static uint32_t reply_cap = PVA_REPLY_SIZE;
static void set_reply_byte(uint8_t b)
{
    if (reply_len < reply_cap) reply[reply_len++] = b;
}

static void set_reply_str(const char *s)
{
    // (the MSX's accented letters: its codes; else as it is)
    if (pva_msx_chars && reply_len < PVA_REPLY_SIZE - 1)
    {
        reply_len += (uint32_t)pva_to_msx((char *)reply + reply_len, PVA_REPLY_SIZE - reply_len, s, strlen(s));
        set_reply_byte(0);
        return;
    }
    while (*s && reply_len < PVA_REPLY_SIZE - 1) reply[reply_len++] = (uint8_t)*s++;
    set_reply_byte(0);
}

static void set_reply_text(const char *s, size_t n)
{
    if (n > reply_cap) n = reply_cap;
    memcpy(reply, s, n);
    reply_len = (uint32_t)n;
}

void pva_reply_byte(uint8_t b) { set_reply_byte(b); }
void pva_reply_str(const char *s) { set_reply_str(s); }
void pva_reply_patch16(uint32_t at, uint16_t v) { if (at + 1 < reply_len) { reply[at] = (uint8_t)v; reply[at + 1] = (uint8_t)(v >> 8); } }

// ---------------------------------------------------------------- folders
static int read_dir(const char *path)
{
    char fp[PATH_MAX_LEN + 8];
    DIR d;
    FILINFO fno;
    fatfs_path(fp, sizeof fp, path);
    fs_refresh();
    FRESULT fr = f_opendir(&d, fp);
    if (fr != FR_OK)
    {
        last_fr = (uint8_t)fr;
        pva_log("opendir %d: %.30s", (int)fr, fp);
        return (fr == FR_NO_PATH || fr == FR_NO_FILE || fr == FR_INVALID_NAME) ? PVA_E_NOTFOUND : PVA_E_IO;
    }
    dir_count = 0;
    dir_pool_used = 0;
    if (path[0])
    {
        dir_ent[0].type = PVA_DE_PARENT;
        dir_ent[0].size = 0;
        dir_ent[0].name = 0;
        memcpy(dir_pool, "..", 3);
        dir_pool_used = 3;
        dir_count = 1;
    }
    bool full = false;
    for (;;)
    {
        fr = f_readdir(&d, &fno);
        if (fr != FR_OK) { last_fr = (uint8_t)fr; pva_log("readdir %d", (int)fr); break; }
        if (!fno.fname[0]) break;
        if (fno.fattrib & (AM_HID | AM_SYS)) continue;
        if (fno.fname[0] == '.') continue;          // ".", "..", "._" files
        uint8_t type;
        if (fno.fattrib & AM_DIR) type = PVA_DE_DIR;
        else
        {
            int k = pva_kind_from_name(fno.fname);
            if (!k) continue;
            type = (uint8_t)k;
        }
        size_t l = strlen(fno.fname) + 1;
        if (dir_count >= DIR_MAX || dir_pool_used + l > DIR_POOL) { full = true; break; }
        dent_t *e = &dir_ent[dir_count++];
        e->type = type;
        e->size = (uint32_t)fno.fsize;
        e->name = (uint16_t)dir_pool_used;
        memcpy(dir_pool + dir_pool_used, fno.fname, l);
        dir_pool_used += (uint32_t)l;
    }
    f_closedir(&d);
    if (full) pva_log("folder cut at %u entries", (unsigned)dir_count);
    qsort(dir_ent, dir_count, sizeof(dent_t), dent_cmp);
    radio_entry = false;
    if (!path[0] && pva_dir_available() && pva_hal_net_present() && dir_pool_used + sizeof RADIO_ENTRY <= DIR_POOL)
    {
        // the internet radio directory comes first in the root
        if (dir_count >= DIR_MAX) dir_count--;
        memmove(dir_ent + 1, dir_ent, dir_count * sizeof(dent_t));
        dir_ent[0].type = PVA_DE_DIR;
        dir_ent[0].size = 0;
        dir_ent[0].name = (uint16_t)dir_pool_used;
        memcpy(dir_pool + dir_pool_used, RADIO_ENTRY, sizeof RADIO_ENTRY);
        dir_pool_used += sizeof RADIO_ENTRY;
        dir_count++;
        radio_entry = true;
    }
    net_entry = false;
    if (!path[0] && pva_dir_available() && pva_hal_net_present() && dir_pool_used + sizeof NET_ENTRY <= DIR_POOL)
    {
        // Network next
        uint16_t at = radio_entry ? 1u : 0u;
        if (dir_count >= DIR_MAX) dir_count--;
        memmove(dir_ent + at + 1, dir_ent + at, (dir_count - at) * sizeof(dent_t));
        dir_ent[at].type = PVA_DE_DIR;
        dir_ent[at].size = 0;
        dir_ent[at].name = (uint16_t)dir_pool_used;
        memcpy(dir_pool + dir_pool_used, NET_ENTRY, sizeof NET_ENTRY);
        dir_pool_used += sizeof NET_ENTRY;
        dir_count++;
        net_entry = true;
    }
    if (path != cur_dir)
        snprintf(cur_dir, sizeof cur_dir, "%s", path);
    vlevel = V_CARD;
    dir_open = true;
    dir_gen++;
    return PVA_OK;
}

// ---------------------------------------------------------------- internet radio
static const char *const home_names[] = { FAV_FOLDER, "Top stations", "Most voted", "Trending now", "By country", "By genre", "By decade", SONOS_FOLDER };
static const char *const home_order[] = { "clickcount", "votes", "clicktrend" };
static const char *const genres[] = {
    "pop", "rock", "classic rock", "hard rock", "metal", "punk", "alternative", "indie", "jazz", "smooth jazz",
    "blues", "soul", "funk", "disco", "rnb", "hip hop", "rap", "reggae", "latin", "salsa", "country", "folk",
    "classical", "opera", "ambient", "chillout", "lounge", "dance", "electronic", "house", "techno", "trance",
    "drum and bass", "dubstep", "eurodance", "schlager", "chanson", "world", "christmas", "kids", "news", "talk",
    "sports", "comedy", "soundtrack", "instrumental", "piano", "new age", "gospel", "christian",
};
static const char *const decades[][2] = {
    { "1950s", "50s" }, { "1960s", "60s" }, { "1970s", "70s" }, { "1980s", "80s" }, { "1990s", "90s" },
    { "2000s", "00s" }, { "2010s", "10s" }, { "Oldies", "oldies" },
};
#define N_HOME      (sizeof home_names / sizeof home_names[0])
#define N_GENRES    (sizeof genres / sizeof genres[0])
#define N_DECADES   (sizeof decades / sizeof decades[0])

static void v_begin(uint8_t level, const char *title)
{
    vlevel = level;
    dir_count = 1;
    dir_ent[0].type = PVA_DE_PARENT;
    dir_ent[0].size = 0;
    dir_ent[0].name = 0;
    memcpy(dir_pool, "..", 3);
    dir_pool_used = 3;
    if (level == V_HOME) snprintf(cur_dir, sizeof cur_dir, "%s", RADIO_PATH);
    else if (level == V_NET) snprintf(cur_dir, sizeof cur_dir, "%s", NET_PATH);
    else if (level == V_NDIR) snprintf(cur_dir, sizeof cur_dir, "%s/%s", NET_PATH, title);
    else snprintf(cur_dir, sizeof cur_dir, "%s/%s", RADIO_PATH, title);
    radio_entry = false;
    net_entry = false;
    dir_open = true;
}

static void v_add(const char *name, uint8_t type, uint32_t size)
{
    char nm[PVA_NAME_MAX + 1];
    pva_copy_ascii(nm, sizeof nm, name, strlen(name));
    size_t l = strlen(nm) + 1;
    if (l < 2 || dir_count >= DIR_MAX || dir_pool_used + l > DIR_POOL) return;
    dent_t *e = &dir_ent[dir_count++];
    e->type = type;
    e->size = size;
    e->name = (uint16_t)dir_pool_used;
    memcpy(dir_pool + dir_pool_used, nm, l);
    dir_pool_used += (uint32_t)l;
}

// a station with its address after the name in the pool (favourites)
static void v_add_url(const char *name, const char *url)
{
    uint16_t before = dir_count;
    size_t ul = strlen(url) + 1;
    if (dir_pool_used + PVA_NAME_MAX + 1 + ul > DIR_POOL) return;
    v_add(name[0] ? name : url, PVA_DE_URL, 0);
    if (dir_count == before) return;
    memcpy(dir_pool + dir_pool_used, url, ul);
    dir_pool_used += (uint32_t)ul;
}

static void fav_build(void);
static bool is_url(const char *p);
static void alarm_apply(void);

static void v_end(void)
{
    dir_gen++;
    status_dirty = true;
}

// countries in the cache: [u16 stations][UTF-8 name][0] ...
static const uint8_t *ccache_entry(uint16_t i)
{
    size_t sz;
    const uint8_t *c = pva_dir_cache(&sz);
    if (!c || i >= ccache_n) return NULL;
    for (uint16_t k = 0; k < i; k++) c += 2 + strlen((const char *)c + 2) + 1;
    return c;
}

static void v_build(uint8_t level)
{
    switch (level)
    {
        case V_HOME:
            v_begin(V_HOME, "");
            for (unsigned i = 0; i < N_HOME; i++) v_add(home_names[i], PVA_DE_DIR, 0);
            break;
        case V_GENRES:
            v_begin(V_GENRES, "By genre");
            for (unsigned i = 0; i < N_GENRES; i++)
            {
                char t[24];
                snprintf(t, sizeof t, "%s", genres[i]);
                t[0] = upc(t[0]);
                v_add(t, PVA_DE_DIR, 0);
            }
            break;
        case V_DECADES:
            v_begin(V_DECADES, "By decade");
            for (unsigned i = 0; i < N_DECADES; i++) v_add(decades[i][0], PVA_DE_DIR, 0);
            break;
        case V_COUNTRIES:
        {
            v_begin(V_COUNTRIES, "By country");
            size_t sz;
            const uint8_t *c = pva_dir_cache(&sz);
            for (uint16_t i = 0; c && i < ccache_n; i++)
            {
                uint16_t n = (uint16_t)(c[0] | (c[1] << 8));
                v_add((const char *)c + 2, PVA_DE_DIR, n);
                c += 2 + strlen((const char *)c + 2) + 1;
            }
            break;
        }
        case V_STATIONS:
            v_begin(V_STATIONS, want_title);
            for (uint16_t i = 0; i < pva_dir_count(); i++) v_add(pva_dir_name(i), PVA_DE_URL, pva_dir_num(i));
            if (st_more) v_add(MORE_ENTRY, PVA_DE_DIR, 0);
            break;
        case V_FAVS:
            v_begin(V_FAVS, FAV_FOLDER);
            fav_build();
            break;
        case V_NET:
            v_begin(V_NET, "");
            for (uint8_t i = 0; i < pva_media_count(); i++) v_add(pva_media_name(i), PVA_DE_DIR, 0);
            break;
        case V_NDIR:
        {
            char where[PATH_MAX_LEN - sizeof NET_PATH];
            pva_media_where(where, sizeof where);
            v_begin(V_NDIR, where);
            for (uint16_t i = 0; i < pva_dir_count(); i++)
            {
                const char *x = pva_dir_uuid(i);
                uint8_t t = x[0] == 'd' ? PVA_DE_DIR : x[1] == 'W' ? PVA_DE_WAV : PVA_DE_MP3;
                uint16_t before = dir_count;
                v_add(pva_dir_name(i), t, (uint32_t)pva_dir_num(i) * 1024u);
                if (dir_count == before) v_add("?", t, 0);      // (one for each: the list's entries are the results')
            }
            if (pva_media_more()) v_add(NET_MORE, PVA_DE_DIR, 0);
            break;
        }
    }
    v_end();
}

// a list has come in
static void radio_list_ready(void)
{
    if (want_level == V_COUNTRIES)
    {
        size_t sz, o = 0;
        uint8_t *c = pva_dir_cache(&sz);
        ccache_n = 0;
        for (uint16_t i = 0; c && i < pva_dir_count(); i++)
        {
            const char *nm = pva_dir_name(i);
            size_t l = strlen(nm) + 1;
            if (o + 2 + l > sz) break;
            uint16_t n = pva_dir_num(i);
            c[o] = (uint8_t)n; c[o + 1] = (uint8_t)(n >> 8);
            memcpy(c + o + 2, nm, l);
            o += 2 + l;
            ccache_n++;
        }
    }
    else
    {
        vparent = want_parent;
        // a full page (before the filters) may have more after it
        st_more = pva_dir_raw() >= PAGE_STATIONS && !pva_dir_truncated();
    }
    v_build(want_level);
    pva_log("radio: %u in %.40s", (unsigned)(dir_count - 1u), want_level == V_COUNTRIES ? "By country" : want_title);
}

static int radio_fetch(uint8_t level, uint8_t parent, const char *title, const char *query)
{
    char path[300];
    uint8_t k = level == V_COUNTRIES ? PVA_DIRQ_COUNTRIES : PVA_DIRQ_STATIONS;
    if (k == PVA_DIRQ_COUNTRIES) snprintf(path, sizeof path, "/json/countries?hidebroken=true&order=name");
    else snprintf(path, sizeof path, "/json/stations/search?%s&hidebroken=true&limit=60", query);
    int r = pva_dir_start(k, path);
    if (k == PVA_DIRQ_STATIONS) { snprintf(st_query, sizeof st_query, "%s", query); st_offset = 0; }
    if (r != PVA_OK) { dstate = PVA_DIRS_FAILED; derr = PVA_NERR_NOWIFI; status_dirty = true; return r; }
    want_level = level;
    want_parent = parent;
    snprintf(want_title, sizeof want_title, "%s", title);
    dir_wait = true;
    dstate = PVA_DIRS_LOADING;
    derr = 0;
    status_dirty = true;
    return PVA_E_BUSY;
}

// "More stations...": the next page, added to the list
static int radio_more(void)
{
    char path[300];
    uint16_t off = (uint16_t)(st_offset + PAGE_STATIONS);
    snprintf(path, sizeof path, "/json/stations/search?%s&hidebroken=true&limit=%u&offset=%u",
             st_query, (unsigned)PAGE_STATIONS, (unsigned)off);
    int r = pva_dir_more(path);
    if (r != PVA_OK) return r;
    st_offset = off;
    want_level = V_STATIONS;
    want_parent = vparent;
    dir_wait = true;
    dstate = PVA_DIRS_LOADING;
    derr = 0;
    status_dirty = true;
    return PVA_E_BUSY;
}

static void radio_poll(void)
{
    pva_dir_poll();
    pva_sonos_poll();
    pva_media_poll();
    if (media_wait)
    {
        uint8_t st = pva_media_state();
        if (st == PVA_DIRS_LOADING) return;
        media_wait = false;
        if (st == PVA_DIRS_DONE)
        {
            dstate = PVA_DIRS_DONE;
            v_build(want_level);
            pva_log("network: %u in the list", (unsigned)(dir_count - 1u));
        }
        else
        {
            dstate = PVA_DIRS_FAILED;
            derr = pva_media_error() ? pva_media_error() : PVA_NERR_TIMEOUT;
            // (a folder's entries were the results: the list is ".." alone now)
            if (vlevel == V_NDIR && !pva_dir_count()) { char t[sizeof cur_dir]; snprintf(t, sizeof t, "%s", cur_dir + sizeof NET_PATH); v_begin(V_NDIR, t); v_end(); }
            status_dirty = true;
        }
        return;
    }
    if (sonos_wait)
    {
        uint8_t st = pva_sonos_state();
        if (st == PVA_DIRS_LOADING) return;
        sonos_wait = false;
        if (st == PVA_DIRS_DONE)
        {
            dstate = PVA_DIRS_DONE;
            vparent = V_HOME;
            st_more = false;
            v_build(V_STATIONS);
            pva_log("radio: %u in Sonos", (unsigned)(dir_count - 1u));
        }
        else
        {
            dstate = PVA_DIRS_FAILED;
            derr = pva_sonos_error() ? pva_sonos_error() : PVA_NERR_TIMEOUT;
            status_dirty = true;
        }
        return;
    }
    if (!dir_wait) return;
    uint8_t st = pva_dir_state();
    if (st == PVA_DIRS_DONE)
    {
        dir_wait = false;
        dstate = PVA_DIRS_DONE;
        radio_list_ready();
    }
    else if (st == PVA_DIRS_FAILED || st == PVA_DIRS_IDLE)
    {
        dir_wait = false;
        dstate = PVA_DIRS_FAILED;
        derr = pva_dir_error() ? pva_dir_error() : PVA_NERR_TIMEOUT;
        status_dirty = true;
    }
}

static void radio_stop_wait(void)
{
    if (media_wait) { pva_media_cancel(); media_wait = false; dstate = PVA_DIRS_IDLE; status_dirty = true; }
    if (sonos_wait) { pva_sonos_cancel(); sonos_wait = false; dstate = PVA_DIRS_IDLE; status_dirty = true; }
    if (!dir_wait) return;
    pva_dir_cancel();
    dir_wait = false;
    dstate = PVA_DIRS_IDLE;
    status_dirty = true;
}

static int net_wait(int r, uint8_t level);
static int net_search(void);

static int radio_parent(void)
{
    radio_stop_wait();
    switch (vlevel)
    {
        case V_HOME:      return read_dir("");
        case V_NET:       return read_dir("");
        case V_NDIR:
        {
            if (!pva_media_valid()) return net_search();     // (its memory was used for something else)
            int r = pva_media_up();
            if (r == PVA_E_RANGE) { if (pva_media_valid()) { v_build(V_NET); return PVA_OK; } return net_search(); }
            return net_wait(r, V_NDIR);
        }
        case V_STATIONS:  v_build(vparent == V_COUNTRIES && !ccache_n ? V_HOME : vparent); return PVA_OK;
        default:          v_build(V_HOME); return PVA_OK;
    }
}

// ---------------------------------------------------------------- Network
static void net_pc(char *out, size_t n);

// a Network job runs: its list when it is done (radio_poll)
static int net_wait(int r, uint8_t level)
{
    if (r != PVA_E_BUSY) { dstate = PVA_DIRS_FAILED; derr = PVA_NERR_NOWIFI; status_dirty = true; return r == PVA_OK ? PVA_E_STATE : r; }
    want_level = level;
    media_wait = true;
    dstate = PVA_DIRS_LOADING;
    derr = 0;
    status_dirty = true;
    return PVA_E_BUSY;
}

// Network: the sources are searched (PicoAmp for Windows, the media servers), then their list
static int net_search(void)
{
    radio_stop_wait();
    ccache_n = 0;                       // (its memory is Network's now: the countries are asked again)
    char pc[80];
    net_pc(pc, sizeof pc);
    return net_wait(pva_media_search(pc), V_NET);
}

// Internet radio/Sonos: the rooms are searched, then a station list as the directory's
static int sonos_fetch(void)
{
    radio_stop_wait();
    ccache_n = 0;                       // (its memory is the search's now: the countries are asked again)
    int r = pva_sonos_search();
    if (r != PVA_E_BUSY) { dstate = PVA_DIRS_FAILED; derr = PVA_NERR_NOWIFI; status_dirty = true; return r; }
    want_level = V_STATIONS;
    want_parent = V_HOME;
    snprintf(want_title, sizeof want_title, "%s", SONOS_FOLDER);
    sonos_wait = true;
    dstate = PVA_DIRS_LOADING;
    derr = 0;
    status_dirty = true;
    return PVA_E_BUSY;
}

static int radio_enter(uint16_t idx)
{
    char q[200], enc[160];
    const char *nm = dir_pool + dir_ent[idx].name;
    switch (vlevel)
    {
        case V_NET:
            radio_stop_wait();
            if (!pva_media_valid()) return net_search();
            return net_wait(pva_media_open((uint8_t)(idx - 1u)), V_NDIR);
        case V_NDIR:
            radio_stop_wait();
            if (idx - 1u >= pva_dir_count()) return pva_media_more() ? net_wait(pva_media_next(), V_NDIR) : PVA_E_RANGE;
            return net_wait(pva_media_enter(pva_dir_url((uint16_t)(idx - 1u)), pva_dir_name((uint16_t)(idx - 1u))), V_NDIR);
        case V_HOME:
        {
            unsigned i = idx - 1u;
            if (i == 0) { radio_stop_wait(); v_build(V_FAVS); return PVA_OK; }
            if (i <= 3)
            {
                snprintf(q, sizeof q, "order=%s&reverse=true", home_order[i - 1u]);
                return radio_fetch(V_STATIONS, V_HOME, home_names[i], q);
            }
            radio_stop_wait();
            if (i == 4)
            {
                if (ccache_n) { v_build(V_COUNTRIES); return PVA_OK; }
                return radio_fetch(V_COUNTRIES, V_HOME, "By country", "");
            }
            if (i == 7) return sonos_fetch();
            v_build(i == 5 ? V_GENRES : V_DECADES);
            return PVA_OK;
        }
        case V_STATIONS:
            if (st_more && idx + 1u == dir_count) return radio_more();
            return PVA_E_ARGS;
        case V_COUNTRIES:
        {
            const uint8_t *c = ccache_entry((uint16_t)(idx - 1u));
            if (!c) return PVA_E_RANGE;
            pva_dir_urlenc(enc, sizeof enc, (const char *)c + 2);
            snprintf(q, sizeof q, "country=%s&countryExact=true&order=clickcount&reverse=true", enc);
            char t[48];
            snprintf(t, sizeof t, "By country/%s", nm);
            return radio_fetch(V_STATIONS, V_COUNTRIES, t, q);
        }
        case V_GENRES:
        case V_DECADES:
        {
            unsigned i = idx - 1u;
            const char *tag = vlevel == V_GENRES ? (i < N_GENRES ? genres[i] : NULL) : (i < N_DECADES ? decades[i][1] : NULL);
            if (!tag) return PVA_E_RANGE;
            pva_dir_urlenc(enc, sizeof enc, tag);
            snprintf(q, sizeof q, "tag=%s&order=clickcount&reverse=true", enc);
            char t[48];
            snprintf(t, sizeof t, "%s/%s", vlevel == V_GENRES ? "By genre" : "By decade", nm);
            return radio_fetch(V_STATIONS, vlevel, t, q);
        }
        default:
            return PVA_E_ARGS;
    }
}

// DIR_SEARCH: stations whose name has the text, as a station list under the
// directory's home (".." goes there)
static int cmd_dir_search(void)
{
    char text[64], enc[200], q[260], t[48];
    size_t n = 0;
    while (n < sizeof text - 1 && n < PVA_ARGS_SIZE && args[n]) { text[n] = (char)args[n]; n++; }
    text[n] = 0;
    char *s = text;
    while (*s == ' ') s++;
    n = strlen(s);
    while (n && s[n - 1] == ' ') s[--n] = 0;
    if (!*s) return PVA_E_ARGS;
    if (!pva_dir_available() || !pva_hal_net_present()) return PVA_E_NOWIFI;
    radio_stop_wait();
    pva_dir_urlenc(enc, sizeof enc, s);
    snprintf(q, sizeof q, "name=%s&order=clickcount&reverse=true", enc);
    snprintf(t, sizeof t, "Search/%.38s", s);
    pva_log("radio: search %.40s", s);
    return radio_fetch(V_STATIONS, V_HOME, t, q);
}

static void reply_dir_header(void)
{
    set_reply_byte((uint8_t)(dir_count & 0xFF));
    set_reply_byte((uint8_t)(dir_count >> 8));
    char shown[PATH_MAX_LEN + 1];
    pva_copy_ascii(shown, sizeof shown, cur_dir[0] ? cur_dir : "/", PATH_MAX_LEN);
    set_reply_str(shown);
}

// Path from the MSX side to an absolute "/A/B" path on the card ("" = root).
// Accepts '\\' or '/', an optional drive ("A:"), no leading separator
// (taken from the root), repeated separators, "." and "..".
static bool normalise_path(char *out, size_t size, const char *in)
{
    size_t o = 0;
    if (!size) return false;
    if (((in[0] >= 'A' && in[0] <= 'Z') || (in[0] >= 'a' && in[0] <= 'z')) && in[1] == ':') in += 2;
    out[0] = 0;
    while (*in)
    {
        while (*in == '/' || *in == '\\') in++;
        if (!*in) break;
        const char *e = in;
        while (*e && *e != '/' && *e != '\\') e++;
        size_t n = (size_t)(e - in);
        if (n == 1 && in[0] == '.') { in = e; continue; }
        if (n == 2 && in[0] == '.' && in[1] == '.')
        {
            while (o > 0 && out[o - 1] != '/') o--;
            if (o > 0) o--;
            out[o] = 0;
            in = e;
            continue;
        }
        if (o + 1 + n + 1 > size) return false;
        out[o++] = '/';
        memcpy(out + o, in, n);
        o += n;
        out[o] = 0;
        in = e;
    }
    return true;
}

static int cmd_dir_open(void)
{
    char path[PATH_MAX_LEN + 1];
    args[PVA_ARGS_SIZE - 1] = 0;
    if (!mounted && !do_mount()) return PVA_E_NOCARD;
    if (args[0] == 0 && vlevel != V_CARD)
    {
        if (vlevel == V_FAVS) v_build(V_FAVS);     // PicoPlay may have changed the file
        reply_dir_header();             // the radio list on show
        return PVA_OK;
    }
    if (args[0] == 0)
    {
        int r = read_dir(cur_dir);
        if (r != PVA_OK && cur_dir[0]) { cur_dir[0] = 0; r = read_dir(cur_dir); }
        if (r != PVA_OK) return r;
    }
    else
    {
        if (!normalise_path(path, sizeof path, (const char *)args)) return PVA_E_ARGS;
        radio_stop_wait();
        if (!strcmp(path, NET_PATH) && pva_dir_available() && pva_hal_net_present())
        {
            if (vlevel == V_NET || (vlevel == V_NDIR && pva_media_valid())) { v_build(V_NET); reply_dir_header(); return PVA_OK; }
            return net_search();
        }
        if (!strcmp(path, RADIO_PATH) && pva_dir_available())
        {
            v_build(V_HOME);
            reply_dir_header();
            return PVA_OK;
        }
        int r = read_dir(path);
        if (r != PVA_OK) return r;
    }
    reply_dir_header();
    return PVA_OK;
}

static int cmd_dir_enter(void)
{
    if (!dir_open) return PVA_E_STATE;
    uint16_t idx = (uint16_t)(args[0] | (args[1] << 8));
    if (idx >= dir_count) return PVA_E_RANGE;
    char path[PATH_MAX_LEN + 1];
    if (vlevel != V_CARD)
    {
        int r = dir_ent[idx].type == PVA_DE_PARENT ? radio_parent() : dir_ent[idx].type == PVA_DE_DIR ? radio_enter(idx) : PVA_E_ARGS;
        if (r != PVA_OK) return r;
        reply_dir_header();
        return PVA_OK;
    }
    if (radio_entry && idx == 0)
    {
        v_build(V_HOME);
        reply_dir_header();
        return PVA_OK;
    }
    if (net_entry && idx == (radio_entry ? 1u : 0u))
    {
        int r = net_search();
        if (r == PVA_OK) reply_dir_header();
        return r;
    }
    if (dir_ent[idx].type == PVA_DE_PARENT)
    {
        snprintf(path, sizeof path, "%s", cur_dir);
        char *s = strrchr(path, '/');
        if (s) *s = 0;
    }
    else if (dir_ent[idx].type == PVA_DE_DIR)
    {
        if (strlen(cur_dir) + 1 + strlen(dir_pool + dir_ent[idx].name) > PATH_MAX_LEN) return PVA_E_ARGS;
        snprintf(path, sizeof path, "%s/%s", cur_dir, dir_pool + dir_ent[idx].name);
    }
    else
        return PVA_E_ARGS;
    int r = read_dir(path);
    if (r != PVA_OK) return r;
    reply_dir_header();
    return PVA_OK;
}

static int cmd_dir_read(void)
{
    if (!dir_open) return PVA_E_STATE;
    uint16_t first = (uint16_t)(args[0] | (args[1] << 8));
    uint8_t max = args[2];
    bool flags = args[3] == PVA_DR_FLAGS;      // (a 4th byte A5h: a station's size has PVA_DR_TLS)
    for (uint16_t i = first; i < dir_count && max; i++, max--)
    {
        const dent_t *e = &dir_ent[i];
        char shown[PVA_NAME_MAX + 1];
        pva_copy_ascii(shown, sizeof shown, dir_pool + e->name, 255);
        pva_to_msx(shown, sizeof shown, shown, strlen(shown));      // (the MSX's letters, or plain ones)
        uint8_t l = (uint8_t)strlen(shown);
        if (reply_len + 6u + l > PVA_REPLY_SIZE) break;
        uint32_t size = e->size;
        if (flags && e->type == PVA_DE_URL)
        {
            const char *u = vlevel == V_STATIONS && i ? pva_dir_url((uint16_t)(i - 1u)) :
                            vlevel == V_FAVS ? dir_pool + e->name + strlen(dir_pool + e->name) + 1 : "";
            if (u && !strncmp(u, "https:", 6)) size |= PVA_DR_TLS;
        }
        set_reply_byte(e->type);
        set_reply_byte((uint8_t)size);
        set_reply_byte((uint8_t)(size >> 8));
        set_reply_byte((uint8_t)(size >> 16));
        set_reply_byte((uint8_t)(size >> 24));
        set_reply_byte(l);
        memcpy(reply + reply_len, shown, l);
        reply_len += l;
    }
    return PVA_OK;
}

// ---------------------------------------------------------------- play list
static uint32_t rand32(void)
{
    rng = rng * 1664525u + 1013904223u;
    return rng;
}

static void pl_clear(void)
{
    pl_count = 0;
    pl_pos = 0;
    pl_pool_used = 0;
    pl_kind = 0;
    pl_m3u_dir[0] = 0;
}

static bool pl_add(const char *path)
{
    size_t l = strlen(path) + 1;
    if (pl_count >= PL_MAX || pl_pool_used + l > PL_POOL) return false;
    pl_off[pl_count] = (uint16_t)pl_pool_used;
    pl_order[pl_count] = pl_count;
    memcpy(pl_pool + pl_pool_used, path, l);
    pl_pool_used += (uint32_t)l;
    pl_count++;
    return true;
}

// Shuffle the order, keeping track 'first' at the front.
static void pl_shuffle(uint16_t first)
{
    for (uint16_t i = 0; i < pl_count; i++) pl_order[i] = i;
    if (pl_count < 2) return;
    for (uint16_t i = pl_count - 1; i > 0; i--)
    {
        uint16_t j = (uint16_t)(rand32() % (i + 1u));
        uint16_t t = pl_order[i]; pl_order[i] = pl_order[j]; pl_order[j] = t;
    }
    for (uint16_t i = 0; i < pl_count; i++)
        if (pl_order[i] == first) { pl_order[i] = pl_order[0]; pl_order[0] = first; break; }
}

static void pl_unshuffle(void)
{
    uint16_t cur = pl_count ? pl_order[pl_pos] : 0;
    for (uint16_t i = 0; i < pl_count; i++) pl_order[i] = i;
    pl_pos = cur;
}

// Line reader for M3U files
typedef struct { FIL *f; uint8_t buf[512]; UINT len, pos; bool eof; } line_reader_t;

static bool read_line(line_reader_t *lr, char *out, size_t size)
{
    size_t o = 0;
    bool any = false;
    for (;;)
    {
        if (lr->pos >= lr->len)
        {
            if (lr->eof) break;
            if (f_read(lr->f, lr->buf, sizeof lr->buf, &lr->len) != FR_OK || lr->len == 0) { lr->eof = true; lr->len = 0; break; }
            lr->pos = 0;
        }
        char c = (char)lr->buf[lr->pos++];
        any = true;
        if (c == '\n') break;
        if (c == '\r') continue;
        if (o + 1 < size) out[o++] = c;
    }
    out[o] = 0;
    return any;
}

static FIL *m3u_file;
static line_reader_t *m3u_lr;
static int load_m3u(const char *m3u_path)
{
    char fp[PATH_MAX_LEN + 8];
    fatfs_path(fp, sizeof fp, m3u_path);
    fs_refresh();
    FRESULT fr = f_open(m3u_file, fp, FA_READ);
    if (fr != FR_OK) { last_fr = (uint8_t)fr; return PVA_E_NOTFOUND; }
    pl_clear();
    pl_kind = 1;
    snprintf(pl_m3u_dir, sizeof pl_m3u_dir, "%s", m3u_path);
    char *s = strrchr(pl_m3u_dir, '/');
    if (s) *s = 0;
    memset(m3u_lr, 0, sizeof *m3u_lr);
    m3u_lr->f = m3u_file;
    char line[URL_MAX_LEN + 8], path[PATH_MAX_LEN + 1];
    char extinf[PVA_ST_ALBUM_LEN] = "";
    bool first = true;
    while (read_line(m3u_lr, line, sizeof line))
    {
        char *p = line;
        if (first && (uint8_t)p[0] == 0xEF && (uint8_t)p[1] == 0xBB && (uint8_t)p[2] == 0xBF) p += 3;
        first = false;
        while (*p == ' ' || *p == '\t') p++;
        size_t l = strlen(p);
        while (l && (p[l - 1] == ' ' || p[l - 1] == '\t')) p[--l] = 0;
        if (!strncmp(p, "#EXTINF:", 8))
        {
            const char *c = strchr(p, ',');
            if (c) pva_copy_ascii(extinf, sizeof extinf, c + 1, strlen(c + 1));
            continue;
        }
        if (!*p || *p == '#') continue;
        if (strstr(p, "://"))
        {
            if (strncmp(p, "http://", 7) && strncmp(p, "https://", 8)) { extinf[0] = 0; continue; }
            char e[URL_MAX_LEN + PVA_ST_ALBUM_LEN + 2];
            if (strlen(p) > URL_MAX_LEN) { extinf[0] = 0; continue; }
            int n = snprintf(e, sizeof e, "%s", p);
            if (extinf[0]) snprintf(e + n, sizeof e - (size_t)n, "%c%s", STATION_SEP, extinf);
            extinf[0] = 0;
            if (!pl_add(e)) { pva_log("play list cut at %u", (unsigned)pl_count); break; }
            continue;
        }
        extinf[0] = 0;
        for (char *q = p; *q; q++) if (*q == '\\') *q = '/';
        if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') p += 2;
        if (!pva_kind_from_name(p) || pva_kind_from_name(p) == PVA_DE_M3U) continue;
        if (p[0] == '/') snprintf(path, sizeof path, "%s", p);
        else snprintf(path, sizeof path, "%s/%s", pl_m3u_dir, p);
        if (!pl_add(path)) { pva_log("play list cut at %u", (unsigned)pl_count); break; }
    }
    f_close(m3u_file);
    pva_log("M3U: %u tracks", (unsigned)pl_count);
    return pl_count ? PVA_OK : PVA_E_FORMAT;
}

// The favourites file: an M3U (#EXTINF names, http(s) lines) in the root.
static void fav_build(void)
{
    char fp[PATH_MAX_LEN + 8];
    if (!mounted && !do_mount()) return;
    fatfs_path(fp, sizeof fp, FAV_FILE);
    fs_refresh();
    if (f_open(m3u_file, fp, FA_READ) != FR_OK) return;
    memset(m3u_lr, 0, sizeof *m3u_lr);
    m3u_lr->f = m3u_file;
    char line[URL_MAX_LEN + 8], name[PVA_NAME_MAX + 1] = "";
    while (read_line(m3u_lr, line, sizeof line))
    {
        char *p = line;
        if ((uint8_t)p[0] == 0xEF && (uint8_t)p[1] == 0xBB && (uint8_t)p[2] == 0xBF) p += 3;
        while (*p == ' ' || *p == '\t') p++;
        size_t l = strlen(p);
        while (l && (p[l - 1] == ' ' || p[l - 1] == '\t')) p[--l] = 0;
        if (!strncmp(p, "#EXTINF:", 8))
        {
            const char *c = strchr(p, ',');
            if (c) pva_copy_ascii(name, sizeof name, c + 1, strlen(c + 1));
            continue;
        }
        if (!*p || *p == '#') continue;
        if (is_url(p) && strlen(p) <= URL_MAX_LEN) v_add_url(name, p);
        name[0] = 0;
    }
    f_close(m3u_file);
}

static void link_base(char *o, size_t n);
static uint8_t link_now(void);
// PicoAmp for Windows' address: [network] pc = in PICOAMP.INI ("192.168.1.20", ":8765" or a URL), else
// the MSX link that plays, else a favourite on its port (8765: "http://192.168.1.20:8765/screen")
static void net_pc(char *out, size_t n)
{
    char v[80];
    out[0] = 0;
    if (pva_cfg_get("network.pc", v, sizeof v) && v[0])
    {
        const char *h = strstr(v, "://") ? strstr(v, "://") + 3 : v;
        size_t k = strcspn(h, "/");
        snprintf(out, n, "http://%.*s%s", (int)k, h, memchr(h, ':', k) ? "" : ":8765");
        return;
    }
    if (link_now()) { link_base(out, n); return; }
    char fp[PATH_MAX_LEN + 8];
    if (!mounted && !do_mount()) return;
    fatfs_path(fp, sizeof fp, FAV_FILE);
    fs_refresh();
    if (f_open(m3u_file, fp, FA_READ) != FR_OK) return;
    memset(m3u_lr, 0, sizeof *m3u_lr);
    m3u_lr->f = m3u_file;
    char line[URL_MAX_LEN + 8];
    while (!out[0] && read_line(m3u_lr, line, sizeof line))
    {
        char *p = strstr(line, "http://");
        char *q = p ? strstr(p, ":8765/") : NULL;
        if (q && !memchr(p + 7, '/', (size_t)(q - p - 7))) snprintf(out, n, "%.*s", (int)(q + 5 - p), p);
    }
    f_close(m3u_file);
}

// a station's address and name: entry 'idx' of the open list (a station
// list or the favourites), or the stream that plays (0xFFFF)
static int station_info(uint16_t idx, char *u, size_t usize, char *nm, size_t nsize)
{
    if (idx == 0xFFFF)
    {
        if (!pl_count || !pva_dec_is_stream()) return PVA_E_STATE;
        const char *e = pl_pool + pl_off[pl_order[pl_pos]];
        const char *sep = strchr(e, STATION_SEP);
        size_t n = sep ? (size_t)(sep - e) : strlen(e);
        if (n >= usize) return PVA_E_ARGS;
        memcpy(u, e, n);
        u[n] = 0;
        snprintf(nm, nsize, "%s", given_station[0] ? given_station : info.album);
    }
    else
    {
        if (!dir_open || idx >= dir_count || dir_ent[idx].type != PVA_DE_URL) return PVA_E_ARGS;
        const char *n0 = dir_pool + dir_ent[idx].name;
        snprintf(nm, nsize, "%s", n0);
        if (vlevel == V_STATIONS) snprintf(u, usize, "%s", pva_dir_url((uint16_t)(idx - 1u)));
        else if (vlevel == V_FAVS) snprintf(u, usize, "%s", n0 + strlen(n0) + 1);
        else return PVA_E_ARGS;
    }
    return u[0] ? PVA_OK : PVA_E_ARGS;
}

// ENTRY_INFO: address and name of a station in the open list (0xFFFF = the
// stream that plays), for PicoPlay's favourites
static int cmd_entry_info(void)
{
    uint16_t idx = (uint16_t)(args[0] | (args[1] << 8));
    char u[URL_MAX_LEN + 1];
    char nm[PVA_NAME_MAX + 1];
    int r = station_info(idx, u, sizeof u, nm, sizeof nm);
    if (r != PVA_OK) return r;
    set_reply_str(u);
    set_reply_str(nm);
    return PVA_OK;
}

// ---------------------------------------------------------------- favourites
// FAV_ADD / FAV_DEL: the engine changes RADIOFAV.M3U itself, but only where
// the firmware said nobody else writes the card (no Nextor: the PicoAmp
// ROM). Under MSX-DOS the program writes the file through Nextor instead.
#define FAV_MAX 4096u               // as PicoPlay: the file stays within 4 KB
static bool card_writes;
bool pva_card_writes(void) { return card_writes; }

void pva_allow_card_writes(bool on) { card_writes = on; }

// The file is changed in place through m3u_file and the line reader's
// 512-byte buffer, so the favourites need no memory of their own.
typedef struct { FSIZE_t s0, e, size; bool found, last_eol; } fav_scan_t;

static FSIZE_t lr_tell(const line_reader_t *lr) { return f_tell(lr->f) - (FSIZE_t)(lr->len - lr->pos); }

// Open RADIOFAV.M3U (mode) and find the line that is exactly 'u': s0 = the
// start of its #EXTINF line (or of the line), e = after its line end. The
// file stays open on FR_OK (also when not found); FR_NO_FILE when it is not
// there.
static FRESULT fav_scan(const char *u, BYTE mode, fav_scan_t *sc)
{
    char fp[PATH_MAX_LEN + 8];
    memset(sc, 0, sizeof *sc);
    sc->last_eol = true;
    fs_refresh();
    fatfs_path(fp, sizeof fp, FAV_FILE);
    FRESULT fr = f_open(m3u_file, fp, mode);
    if (fr != FR_OK) return fr;
    sc->size = f_size(m3u_file);
    memset(m3u_lr, 0, sizeof *m3u_lr);
    m3u_lr->f = m3u_file;
    char line[URL_MAX_LEN + 8];
    FSIZE_t start = 0, ext = (FSIZE_t)-1;
    while (!sc->found && read_line(m3u_lr, line, sizeof line))
    {
        if (!strncmp(line, "#EXTINF", 7)) ext = start;
        else if (!strcmp(line, u)) { sc->found = true; sc->s0 = ext != (FSIZE_t)-1 ? ext : start; sc->e = lr_tell(m3u_lr); }
        else if (line[0]) ext = (FSIZE_t)-1;
        start = lr_tell(m3u_lr);
    }
    if (sc->size)
    {
        BYTE c = 0;
        UINT got = 0;
        if (f_lseek(m3u_file, sc->size - 1u) == FR_OK && f_read(m3u_file, &c, 1, &got) == FR_OK && got == 1)
            sc->last_eol = c == 10 || c == 13;
    }
    return FR_OK;
}

static int fav_fail(FRESULT fr) { last_fr = (uint8_t)fr; f_close(m3u_file); return PVA_E_IO; }

// FAV_ADD: args u16 entry of the open list, 0xFFFF = the stream that plays;
// reply: the station's name
static int cmd_fav_add(void)
{
    if (!card_writes) return PVA_E_RDONLY;
    uint16_t idx = (uint16_t)(args[0] | (args[1] << 8));
    char u[URL_MAX_LEN + 1], nm[PVA_NAME_MAX + 1];
    int r = station_info(idx, u, sizeof u, nm, sizeof nm);
    if (r != PVA_OK) return r;
    if (!mounted && !do_mount()) return PVA_E_NOCARD;
    fav_scan_t sc;
    FRESULT fr = fav_scan(u, FA_READ | FA_WRITE | FA_OPEN_ALWAYS, &sc);
    if (fr != FR_OK) { last_fr = (uint8_t)fr; return PVA_E_IO; }
    if (sc.found) { f_close(m3u_file); return PVA_E_EXISTS; }
    char add[URL_MAX_LEN + PVA_NAME_MAX * 3 + 32];
    size_t n = 0;
    if (!sc.size) n = (size_t)snprintf(add, sizeof add, "#EXTM3U\r\n");
    else if (!sc.last_eol) n = (size_t)snprintf(add, sizeof add, "\r\n");
    char nm8[PVA_NAME_MAX * 3 + 1];
    pva_to_utf8(nm8, sizeof nm8, nm);          // (the file: UTF-8)
    n += (size_t)snprintf(add + n, sizeof add - n, "#EXTINF:-1,%s\r\n%s\r\n", nm8, u);
    if (sc.size + n > FAV_MAX) { f_close(m3u_file); return PVA_E_FULL; }
    UINT put = 0;
    if ((fr = f_lseek(m3u_file, sc.size)) != FR_OK) return fav_fail(fr);
    if ((fr = f_write(m3u_file, add, (UINT)n, &put)) != FR_OK || put != n) return fav_fail(fr ? fr : FR_DENIED);
    if ((fr = f_close(m3u_file)) != FR_OK) { last_fr = (uint8_t)fr; return PVA_E_IO; }
    if (vlevel == V_FAVS) v_build(V_FAVS);
    pva_log("favourites: + %.40s", nm);
    set_reply_str(nm);
    return PVA_OK;
}

// FAV_DEL: args u16 entry of Internet radio/Favourites; the list is read again
static int cmd_fav_del(void)
{
    if (!card_writes) return PVA_E_RDONLY;
    uint16_t idx = (uint16_t)(args[0] | (args[1] << 8));
    if (vlevel != V_FAVS || idx == 0xFFFF) return PVA_E_ARGS;
    char u[URL_MAX_LEN + 1], nm[PVA_NAME_MAX + 1];
    int r = station_info(idx, u, sizeof u, nm, sizeof nm);
    if (r != PVA_OK) return r;
    if (!mounted && !do_mount()) return PVA_E_NOCARD;
    fav_scan_t sc;
    FRESULT fr = fav_scan(u, FA_READ | FA_WRITE, &sc);
    if (fr == FR_NO_FILE) return PVA_E_NOTFOUND;
    if (fr != FR_OK) { last_fr = (uint8_t)fr; return PVA_E_IO; }
    if (!sc.found) { f_close(m3u_file); return PVA_E_NOTFOUND; }
    // move the rest of the file down over the station's lines, then cut it
    FSIZE_t from = sc.e, to = sc.s0;
    while (from < sc.size)
    {
        UINT got = 0, put = 0;
        if ((fr = f_lseek(m3u_file, from)) != FR_OK || (fr = f_read(m3u_file, m3u_lr->buf, sizeof m3u_lr->buf, &got)) != FR_OK) return fav_fail(fr);
        if (!got) break;
        if ((fr = f_lseek(m3u_file, to)) != FR_OK || (fr = f_write(m3u_file, m3u_lr->buf, got, &put)) != FR_OK || put != got) return fav_fail(fr ? fr : FR_DENIED);
        from += got;
        to += got;
    }
    if ((fr = f_lseek(m3u_file, to)) != FR_OK || (fr = f_truncate(m3u_file)) != FR_OK) return fav_fail(fr);
    if ((fr = f_close(m3u_file)) != FR_OK) { last_fr = (uint8_t)fr; return PVA_E_IO; }
    v_build(V_FAVS);
    pva_log("favourites: - %.40s", nm);
    return PVA_OK;
}

// ---------------------------------------------------------------- settings
#define CFG_FILE        "/PICOAMP.INI"

// CFG_LOAD: read PICOAMP.INI (none: empty settings); the clock starts
static int cmd_cfg_load(void)
{
    char fp[PATH_MAX_LEN + 8];
    char *t = pva_cfg_buffer();             // (read straight into the settings' own text)
    UINT got = 0;
    if (t && (mounted || do_mount()))
    {
        fs_refresh();
        fatfs_path(fp, sizeof fp, CFG_FILE);
        FRESULT fr = f_open(m3u_file, fp, FA_READ);
        if (fr == FR_OK)
        {
            fr = f_read(m3u_file, t, PVA_CFG_MAX, &got);
            f_close(m3u_file);
            if (fr != FR_OK) got = 0;
        }
    }
    pva_cfg_load(t ? t : "", got);
    pva_art_recount();
    pva_clock_enable();
    alarm_apply();
    pva_log("settings: %u bytes", (unsigned)got);
    return PVA_OK;
}

static int cmd_cfg_get(void)
{
    char k[64], v[PVA_NAME_MAX * 2];
    args[PVA_ARGS_SIZE - 1] = 0;
    snprintf(k, sizeof k, "%s", (const char *)args);
    if (!pva_cfg_get(k, v, sizeof v)) return PVA_E_NOTFOUND;
    set_reply_str(v);
    return PVA_OK;
}

static int cmd_cfg_set(void)
{
    args[PVA_ARGS_SIZE - 1] = 0;
    const char *k = (const char *)args;
    size_t kl = strlen(k);
    if (!kl || kl > 60 || kl + 2 >= PVA_ARGS_SIZE) return PVA_E_ARGS;
    const char *v = k + kl + 1;
    if (!pva_cfg_set(k, v)) return PVA_E_FULL;
    if (!strncmp(k, "location.", 9)) pva_clock_cfg_changed();
    return PVA_OK;
}

static int cmd_cfg_save(void)
{
    if (!card_writes) return PVA_E_RDONLY;
    if (!mounted && !do_mount()) return PVA_E_NOCARD;
    char fp[PATH_MAX_LEN + 8];
    size_t n;
    const char *t = pva_cfg_text(&n);
    fs_refresh();
    fatfs_path(fp, sizeof fp, CFG_FILE);
    FRESULT fr = f_open(m3u_file, fp, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) { last_fr = (uint8_t)fr; return PVA_E_IO; }
    UINT put = 0;
    fr = f_write(m3u_file, t, (UINT)n, &put);
    FRESULT fc = f_close(m3u_file);
    if (fr != FR_OK || fc != FR_OK || put != n) { last_fr = (uint8_t)(fr ? fr : fc); return PVA_E_IO; }
    return PVA_OK;
}

static int cmd_cfg_text(void)
{
    size_t n;
    const char *t = pva_cfg_text(&n);
    set_reply_text(t, n);
    return PVA_OK;
}

// ---------------------------------------------------------------- playback
static void set_title_from_path(const char *path)
{
    const char *n = strrchr(path, '/');
    n = n ? n + 1 : path;
    char tmp[PVA_ST_TITLE_LEN];
    pva_copy_ascii(tmp, sizeof tmp, n, 255);
    char *dot = strrchr(tmp, '.');
    if (dot && dot != tmp) *dot = 0;
    memcpy(info.title, tmp, sizeof info.title);
}

static bool is_url(const char *p) { return !strncmp(p, "http://", 7) || !strncmp(p, "https://", 8) || pva_sonos_url(p); }

static void split_stream_title(const char *t)
{
    // "Artist - Title" -> artist, title
    const char *d = strstr(t, " - ");
    if (d && d != t)
    {
        size_t a = (size_t)(d - t);
        if (a >= sizeof info.artist) a = sizeof info.artist - 1;
        memcpy(info.artist, t, a);
        info.artist[a] = 0;
        snprintf(info.title, sizeof info.title, "%s", d + 3);
    }
    else
    {
        snprintf(info.title, sizeof info.title, "%s", t);
        info.artist[0] = 0;
    }
}

static bool link_mem(void);
static bool ly_used;
static void scr_reset(void);

static int open_stream(const char *entry)
{
    char u[URL_MAX_LEN + 1];
    const char *sep = strchr(entry, STATION_SEP);
    size_t n = sep ? (size_t)(sep - entry) : strlen(entry);
    if (n > URL_MAX_LEN) return PVA_E_ARGS;
    memcpy(u, entry, n);
    u[n] = 0;
    given_station[0] = 0;
    const char *uuid = NULL;
    if (sep)
    {
        const char *sep2 = strchr(sep + 1, STATION_SEP);
        size_t k = sep2 ? (size_t)(sep2 - sep - 1) : strlen(sep + 1);
        if (k >= sizeof given_station) k = sizeof given_station - 1;
        memcpy(given_station, sep + 1, k);
        given_station[k] = 0;
        if (sep2) uuid = sep2 + 1;
    }
    int r = pva_net_start(u);
    if (r != PVA_OK) return r;
    scr_reset();
    if (ly_used) link_mem();                // (the words' memory now, while the ring is empty)
    if (uuid) pva_dir_click(uuid);          // Radio Browser counts the station's listeners
    pva_art_station(u, uuid, given_station);    // its logo (online: it comes when it comes)
    r = pva_dec_open_stream(&info);
    if (r != PVA_OK) { pva_art_none(); pva_net_stop(); return r; }
    snprintf(info.album, sizeof info.album, "%s", given_station);
    if (given_station[0]) snprintf(info.title, sizeof info.title, "%s", given_station);
    else
    {
        // the host name until the station tells its name
        const char *h = strstr(u, "://");
        h = h ? h + 3 : u;
        size_t k = 0;
        while (h[k] && h[k] != '/' && h[k] != ':' && k + 1 < sizeof info.title) k++;
        memcpy(info.title, h, k);
        info.title[k] = 0;
    }
    buffering = true;
    prefill = (uint32_t)(pva_net_capacity() / 4u);
    if (prefill > 24u * 1024u) prefill = 24u * 1024u;
    stream_underruns = 0;
    shown_title_gen = 0;
    return PVA_OK;
}

// a song of Network: "address 1F name 1F artist 1F album" (its tags, length and format come with
// its first bytes: pva_dec_take_info in the loop)
static int open_remote(const char *entry)
{
    char u[URL_MAX_LEN + 1];
    const char *f[3] = { "", "", "" };
    size_t fl[3] = { 0, 0, 0 };
    const char *sep = strchr(entry, STATION_SEP);
    size_t n = sep ? (size_t)(sep - entry) : strlen(entry);
    if (n > URL_MAX_LEN) return PVA_E_ARGS;
    memcpy(u, entry, n);
    u[n] = 0;
    for (int i = 0; i < 3 && sep; i++)
    {
        f[i] = sep + 1;
        sep = strchr(f[i], STATION_SEP);
        fl[i] = sep ? (size_t)(sep - f[i]) : strlen(f[i]);
    }
    if (pva_net_active() && !pva_dec_is_remote()) pva_net_stop();
    scr_reset();
    int r = pva_net_start_file(u, 0);
    if (r != PVA_OK) return r;
    r = pva_dec_open_remote(&info);
    if (r != PVA_OK) { pva_net_stop(); return r; }
    given_station[0] = 0;
    pva_copy_ascii(info.title, sizeof info.title, f[0], fl[0]);
    pva_copy_ascii(info.artist, sizeof info.artist, f[1], fl[1]);
    pva_copy_ascii(info.album, sizeof info.album, f[2], fl[2]);
    pva_art_none();
    buffering = true;
    prefill = 16u * 1024u;
    stream_underruns = 0;
    return PVA_OK;
}

// the cover of what plays, again (the pictures gave the covers' memory back)
void pva_cover_redo(void)
{
    if (state == PVA_STATE_STOPPED) { pva_art_none(); return; }
    if (pva_dec_is_stream())
    {
        pva_art_station(pva_net_url(), NULL, given_station);
        pva_art_song(info.artist, info.title);
    }
    else if (pva_dec_is_remote()) pva_art_song(info.artist, info.title);
    else pva_art_track(pva_dec_path(), info.pic_pos, info.pic_len, info.artist, info.album, info.title);
}

static int open_remote(const char *entry);

static int open_track(const char *path)
{
    if (path[0] == NETFILE) return open_remote(path + 1);
    if (is_url(path)) return open_stream(path);
    buffering = false;
    if (pva_net_active()) pva_net_stop();
    char fp[PATH_MAX_LEN + 8];
    fatfs_path(fp, sizeof fp, path);
    fs_refresh();
    int r = pva_dec_open(fp, &info);
    if (r == PVA_E_NOTFOUND && pl_kind == 1)
    {
        // M3U written on another computer: try the file name in the list's folder
        const char *n = strrchr(path, '/');
        n = n ? n + 1 : path;
        char alt[PATH_MAX_LEN + 8];
        snprintf(alt, sizeof alt, "0:%s/%s", pl_m3u_dir, n);
        r = pva_dec_open(alt, &info);
    }
    if (r == PVA_OK && !info.title[0]) set_title_from_path(path);
    if (r == PVA_OK) pva_art_track(pva_dec_path(), info.pic_pos, info.pic_len, info.artist, info.album, info.title);
    return r;
}

// Start playing play list position 'pos', skipping tracks that fail.
static int play_pos(uint16_t pos)
{
    if (!pl_count) return PVA_E_STATE;
    int r = PVA_E_STATE;
    for (uint16_t tries = 0; tries < pl_count && tries < 16; tries++)
    {
        uint16_t p = (uint16_t)((pos + tries) % pl_count);
        const char *path = pl_pool + pl_off[pl_order[p]];
        r = open_track(path);
        if (r == PVA_OK)
        {
            pl_pos = p;
            track_id++;
            play_error = 0;
            state = PVA_STATE_PLAYING;
            pva_hal_audio_mute(buffering);      // a stream stays silent until its buffer is filled
            pva_log("play %u/%u %.32s", (unsigned)(p + 1), (unsigned)pl_count, info.title);
            status_dirty = true;
            return PVA_OK;
        }
        play_error = (uint8_t)r;
        pva_log("skip %.40s (%d)", path, r);
    }
    state = PVA_STATE_STOPPED;
    status_dirty = true;
    return r;
}

static void scr_reset(void);

static void stop_playback(void)
{
    scr_reset();
    pva_dec_set_volume(muted ? 0 : volume);   // (the MSX link's volume was the PC's: this one's again)
    pva_art_none();
    if (pva_dec_is_stream() || pva_net_active()) pva_net_stop();
    buffering = false;
    pva_dec_close();
    state = PVA_STATE_STOPPED;
    pva_hal_audio_mute(true);
    status_dirty = true;
}

static void track_ended(void)
{
    if (pva_dec_is_stream())
    {
        // a stream only ends when it failed for good
        play_error = PVA_E_NET;
        stop_playback();
        pva_log("stream ended (error %u)", (unsigned)pva_net_stats()->err);
        return;
    }
    if (mode & PVA_MODE_REPEAT_ONE) { play_pos(pl_pos); return; }
    if (pl_pos + 1u < pl_count) { play_pos((uint16_t)(pl_pos + 1u)); return; }
    if (mode & PVA_MODE_REPEAT_ALL)
    {
        if (mode & PVA_MODE_SHUFFLE) pl_shuffle(pl_order[0]);
        play_pos(0);
        return;
    }
    stop_playback();
    pva_log("end of play list");
}

static int cmd_play_index(void)
{
    if (!dir_open) return PVA_E_STATE;
    uint16_t idx = (uint16_t)(args[0] | (args[1] << 8));
    if (idx >= dir_count) return PVA_E_RANGE;
    const dent_t *sel = &dir_ent[idx];
    char path[PATH_MAX_LEN + 1];
    if (vlevel == V_NDIR && (sel->type == PVA_DE_MP3 || sel->type == PVA_DE_WAV))
    {
        // the folder's songs make the play list: address, name, artist, album
        uint16_t n = pva_dir_count();
        if (n + 1u + (pva_media_more() ? 1u : 0u) != dir_count || idx > n) return PVA_E_STATE;
        stop_playback();
        pl_clear();
        pl_kind = 3;
        uint16_t start = 0;
        for (uint16_t i = 0; i < n; i++)
        {
            const char *x = pva_dir_uuid(i);
            if (x[0] != 'f') continue;
            char e[URL_MAX_LEN + 3 * PVA_ST_ALBUM_LEN + 8];
            const char *alb = strchr(x + 2, '\x1f');
            int al = alb ? (int)(alb - x - 2) : (int)strlen(x + 2);
            snprintf(e, sizeof e, "%c%s%c%.*s%c%.*s%c%.*s", NETFILE, pva_dir_url(i), STATION_SEP, PVA_ST_ALBUM_LEN - 1, pva_dir_name(i),
                     STATION_SEP, al < PVA_ST_ALBUM_LEN ? al : PVA_ST_ALBUM_LEN - 1, x + 2, STATION_SEP, PVA_ST_ALBUM_LEN - 1, alb ? alb + 1 : "");
            if (i + 1u == idx) start = pl_count;
            if (!pl_add(e)) break;
        }
        if (!pl_count) return PVA_E_STATE;
        if (mode & PVA_MODE_SHUFFLE) { pl_shuffle(start); start = 0; }
        return play_pos(start);
    }
    if (sel->type == PVA_DE_URL && vlevel == V_STATIONS)
    {
        // the list's stations make the play list
        if (pva_dir_kind() != PVA_DIRQ_STATIONS || pva_dir_count() + 1u + (st_more ? 1u : 0u) != dir_count) return PVA_E_STATE;
        stop_playback();
        pl_clear();
        pl_kind = 2;
        uint16_t start = 0;
        for (uint16_t i = 0; i < pva_dir_count(); i++)
        {
            char e[URL_MAX_LEN + PVA_ST_ALBUM_LEN + 44];
            char nm[PVA_ST_ALBUM_LEN];
            pva_copy_ascii(nm, sizeof nm, dir_pool + dir_ent[i + 1u].name, 255);
            const char *u = pva_dir_url(i);
            if (strlen(u) > URL_MAX_LEN) continue;
            snprintf(e, sizeof e, "%s%c%s%c%s", u, STATION_SEP, nm, STATION_SEP, pva_dir_uuid(i));
            if (i + 1u == idx) start = pl_count;
            if (!pl_add(e)) break;
        }
        if (!pl_count) return PVA_E_STATE;
        if (mode & PVA_MODE_SHUFFLE) { pl_shuffle(start); start = 0; }
        return play_pos(start);
    }
    if (sel->type == PVA_DE_URL && vlevel == V_FAVS)
    {
        stop_playback();
        pl_clear();
        pl_kind = 2;
        uint16_t start = 0;
        for (uint16_t i = 1; i < dir_count; i++)
        {
            const char *nm = dir_pool + dir_ent[i].name, *u = nm + strlen(nm) + 1;
            char e[URL_MAX_LEN + PVA_ST_ALBUM_LEN + 2];
            char n2[PVA_ST_ALBUM_LEN];
            snprintf(n2, sizeof n2, "%s", nm);
            if (strlen(u) > URL_MAX_LEN) continue;
            snprintf(e, sizeof e, "%s%c%s", u, STATION_SEP, n2);
            if (i == idx) start = pl_count;
            if (!pl_add(e)) break;
        }
        if (!pl_count) return PVA_E_STATE;
        if (mode & PVA_MODE_SHUFFLE) { pl_shuffle(start); start = 0; }
        return play_pos(start);
    }
    if (sel->type == PVA_DE_M3U)
    {
        snprintf(path, sizeof path, "%s/%s", cur_dir, dir_pool + sel->name);
        stop_playback();
        int r = load_m3u(path);
        if (r != PVA_OK) return r;
        if (mode & PVA_MODE_SHUFFLE) pl_shuffle((uint16_t)(rand32() % pl_count));
        return play_pos(0);
    }
    if (sel->type != PVA_DE_MP3 && sel->type != PVA_DE_WAV) return PVA_E_FORMAT;
    stop_playback();
    pl_clear();
    uint16_t start = 0;
    for (uint16_t i = 0; i < dir_count; i++)
    {
        const dent_t *e = &dir_ent[i];
        if (e->type != PVA_DE_MP3 && e->type != PVA_DE_WAV) continue;
        if (i == idx) start = pl_count;
        snprintf(path, sizeof path, "%s/%s", cur_dir, dir_pool + e->name);
        if (!pl_add(path))
        {
            pva_log("play list cut at %u", (unsigned)pl_count);
            if (i <= idx) { pl_clear(); snprintf(path, sizeof path, "%s/%s", cur_dir, dir_pool + sel->name); pl_add(path); start = 0; }
            break;
        }
    }
    if (mode & PVA_MODE_SHUFFLE) { pl_shuffle(start); start = 0; }
    return play_pos(start);
}

static int play_url(const char *u, const char *name)
{
    size_t ul = strlen(u);
    if (!is_url(u) || ul > URL_MAX_LEN) return PVA_E_ARGS;
    char e[URL_MAX_LEN + PVA_ST_ALBUM_LEN + 2];
    int n = snprintf(e, sizeof e, "%s", u);
    if (name[0])
    {
        char nm[PVA_ST_ALBUM_LEN];
        pva_copy_ascii(nm, sizeof nm, name, strlen(name));
        snprintf(e + n, sizeof e - (size_t)n, "%c%s", STATION_SEP, nm);
    }
    stop_playback();
    pl_clear();
    pl_kind = 2;
    pl_add(e);
    return play_pos(0);
}

// args: URL, 0, optional station name, 0
static int cmd_play_url(void)
{
    args[PVA_ARGS_SIZE - 1] = 0;
    const char *u = (const char *)args;
    size_t ul = strlen(u);
    return play_url(u, ul + 1 < PVA_ARGS_SIZE ? u + ul + 1 : "");
}

static int play_path(const char *p)
{
    char path[PATH_MAX_LEN + 1];
    if (is_url(p)) return play_url(p, "");
    if (!normalise_path(path, sizeof path, p) || !path[0]) return PVA_E_ARGS;
    if (!mounted && !do_mount()) return PVA_E_NOCARD;
    stop_playback();
    if (pva_kind_from_name(path) == PVA_DE_M3U)
    {
        int r = load_m3u(path);
        if (r != PVA_OK) return r;
        return play_pos(0);
    }
    pl_clear();
    pl_add(path);
    return play_pos(0);
}

static int cmd_play_path(void)
{
    args[PVA_ARGS_SIZE - 1] = 0;
    return play_path((const char *)args);
}

// ---------------------------------------------------------------- sleep timer, alarm
#define SLEEP_FADE_MS   30000u      // the last 30 s of the sleep timer fade out
#define ALARM_FADE_MS   60000u      // the alarm fades in over a minute
static bool     sleep_on, al_on, al_weekdays, al_ringing, al_fired, al_fading;
static uint32_t sleep_end, al_fade_start, sa_last;
static uint8_t  al_hour = 7, al_min = 0;
static uint8_t  fade_vol = 0xFF;    // the volume a fade has set (FF: none)

static void fade_to(uint8_t v)
{
    if (v != fade_vol) { fade_vol = v; pva_dec_set_volume(muted ? 0 : v); }
}

static void fade_end(void)
{
    if (fade_vol != 0xFF) { fade_vol = 0xFF; pva_dec_set_volume(muted ? 0 : volume); }
}

// the [alarm] settings
static void alarm_apply(void)
{
    char v[16];
    pva_cfg_get("alarm.on", v, sizeof v);
    al_on = !strcmp(v, "on");
    pva_cfg_get("alarm.days", v, sizeof v);
    al_weekdays = !strcmp(v, "weekdays");
    pva_cfg_get("alarm.time", v, sizeof v);
    int h, m;
    if (sscanf(v, "%d:%d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60) { al_hour = (uint8_t)h; al_min = (uint8_t)m; }
}

static void alarm_ring(void)
{
    char what[URL_MAX_LEN + 1], name[PVA_ST_ALBUM_LEN];
    pva_cfg_get("alarm.play", what, sizeof what);
    pva_cfg_get("alarm.name", name, sizeof name);
    if (!what[0]) return;
    fade_to(0);
    int r = is_url(what) ? play_url(what, name) : (mounted || do_mount() ? play_path(what) : PVA_E_NOCARD);
    pva_log("alarm: %.40s (%d)", name[0] ? name : what, r);
    if (r != PVA_OK) { fade_end(); return; }
    al_ringing = true;
    al_fading = true;
    al_fade_start = pva_hal_millis();
}

static void sleep_alarm_poll(void)
{
    uint32_t now = pva_hal_millis();
    if (now - sa_last < 100u) return;
    sa_last = now;
    if (sleep_on)
    {
        int32_t rem = (int32_t)(sleep_end - now);
        if (rem <= 0)
        {
            sleep_on = false;
            if (state != PVA_STATE_STOPPED) stop_playback();
            fade_end();
            pva_log("sleep: stopped");
        }
        else if ((uint32_t)rem < SLEEP_FADE_MS)
            fade_to((uint8_t)((uint32_t)volume * (uint32_t)rem / SLEEP_FADE_MS));
    }
    else if (al_fading)
    {
        uint32_t el = now - al_fade_start;
        if (el >= ALARM_FADE_MS) { al_fading = false; fade_end(); }
        else fade_to((uint8_t)((uint32_t)volume * el / ALARM_FADE_MS));
    }
    uint8_t h, m, wd;
    if (al_on && pva_clock_local(&h, &m, &wd))
    {
        if (h == al_hour && m == al_min)
        {
            if (!al_fired && (!al_weekdays || wd < 5)) { al_fired = true; alarm_ring(); }
        }
        else al_fired = false;
    }
}

// SLEEP: args u16 minutes, 0 = off
static int cmd_sleep(void)
{
    uint16_t m = (uint16_t)(args[0] | (args[1] << 8));
    sleep_on = m != 0;
    sleep_end = pva_hal_millis() + (uint32_t)m * 60000u;
    if (!sleep_on) fade_end();
    return PVA_OK;
}

// ALARM: args u8 flags (PVA_AL_ON, PVA_AL_WEEKDAYS), u8 hour, u8 minute
static int cmd_alarm(void)
{
    bool on = args[0] & PVA_AL_ON;
    if (args[1] > 23 || args[2] > 59) return PVA_E_ARGS;
    if (on)
    {
        // what plays now becomes the alarm's (else the one it had)
        if (pl_count && state != PVA_STATE_STOPPED)
        {
            char e[URL_MAX_LEN + PVA_ST_ALBUM_LEN + 2];
            snprintf(e, sizeof e, "%s", pl_pool + pl_off[pl_order[pl_pos]]);
            char *sep = strchr(e, STATION_SEP);
            const char *name = "";
            if (sep)
            {
                *sep = 0;
                name = sep + 1;
                char *sep2 = strchr(sep + 1, STATION_SEP);
                if (sep2) *sep2 = 0;
            }
            if (!name[0] && pva_dec_is_stream()) name = given_station[0] ? given_station : info.album;
            if (!pva_cfg_set("alarm.play", e) || !pva_cfg_set("alarm.name", name)) return PVA_E_FULL;
        }
        else
        {
            char v[8];
            if (!pva_cfg_get("alarm.play", v, sizeof v) || !v[0]) return PVA_E_STATE;
        }
    }
    char t[8];
    snprintf(t, sizeof t, "%02u:%02u", (unsigned)args[1], (unsigned)args[2]);
    if (!pva_cfg_set("alarm.on", on ? "on" : "off") || !pva_cfg_set("alarm.time", t) ||
        !pva_cfg_set("alarm.days", (args[0] & PVA_AL_WEEKDAYS) ? "weekdays" : "daily"))
        return PVA_E_FULL;
    alarm_apply();
    al_fired = false;
    al_ringing = false;
    return PVA_OK;
}

void pva_engine_extra(uint8_t *out)
{
    memset(out, 0, PVA_CLOCK_SIZE - PVA_CK_EXTRA);
    if (sleep_on)
    {
        uint32_t rem = sleep_end - pva_hal_millis();
        uint32_t mins = (rem + 59999u) / 60000u;
        out[PVA_CK_SLEEP - PVA_CK_EXTRA] = (uint8_t)(mins > 255u ? 255u : mins < 1u ? 1u : mins);
    }
    out[PVA_CK_ALARM - PVA_CK_EXTRA] = (uint8_t)((al_on ? PVA_AL_ON : 0) | (al_ringing ? PVA_AL_RINGING : 0) | (al_weekdays ? PVA_AL_WEEKDAYS : 0));
    out[PVA_CK_AL_HOUR - PVA_CK_EXTRA] = al_hour;
    out[PVA_CK_AL_MIN - PVA_CK_EXTRA] = al_min;
    pva_news_state(&out[PVA_CK_NEWS_STATE - PVA_CK_EXTRA]);
    pva_markets_state(&out[PVA_CK_MKT_STATE - PVA_CK_EXTRA]);
}

static bool link_plays(void);
static void link_key(const char *k);
static void link_base(char *o, size_t n);

static int cmd_mode(void)
{
    uint8_t m = args[0] & (PVA_MODE_REPEAT_ALL | PVA_MODE_SHUFFLE | PVA_MODE_REPEAT_ONE);
    if (link_plays())
    {
        // the PC's shuffle and repeat (kept here too: the player shows them)
        uint8_t rep = PVA_MODE_REPEAT_ALL | PVA_MODE_REPEAT_ONE;
        if ((m ^ mode) & PVA_MODE_SHUFFLE) link_key((m & PVA_MODE_SHUFFLE) ? "shuffle&on=1" : "shuffle&on=0");
        if ((m ^ mode) & rep) link_key((m & PVA_MODE_REPEAT_ONE) ? "repeat&on=2" : (m & PVA_MODE_REPEAT_ALL) ? "repeat&on=1" : "repeat&on=0");
        mode = m;
        return PVA_OK;
    }
    bool was = mode & PVA_MODE_SHUFFLE, now = m & PVA_MODE_SHUFFLE;
    mode = m;
    if (pl_count && now && !was)
    {
        uint16_t cur = pl_order[pl_pos];
        pl_shuffle(cur);
        pl_pos = 0;
    }
    else if (pl_count && was && !now)
        pl_unshuffle();
    return PVA_OK;
}

void pva_set_stack(const uint8_t *base, size_t size) { stack_base = base; stack_size = size; }

static size_t stack_used(void)
{
    if (!stack_base) return 0;
    size_t i = 0;
    while (i < stack_size && stack_base[i] == 0xA5) i++;   // stack grows down to the base
    return stack_size - i;
}

// ---------------------------------------------------------------- text replies
static int cmd_diag(void)
{
    char t[1400];
    uint32_t up = pva_hal_millis() / 1000u;
    // lines of at most ~56 characters: PicoPlay's text window wraps at 60
    int n = snprintf(t, sizeof t,
        "PicoVerse Audio Engine %d.%d (API %d)\r\n"
        "Uptime %lu s, heartbeat %u, longest gap %lu ms\r\n"
        "microSD: %s (mount FRESULT %d)\r\n",
        PVA_FW_MAJOR, PVA_FW_MINOR, PVA_API_VERSION,
        (unsigned long)up, (unsigned)hb, (unsigned long)max_gap_ms,
        mounted ? "mounted" : "not mounted", (int)mount_fr);
    if (mounted)
        n += snprintf(t + n, sizeof t - (size_t)n, "Volume: FAT%s, %lu sectors, cluster %u KB\r\n",
                      fs.fs_type == FS_FAT12 ? "12" : fs.fs_type == FS_FAT16 ? "16" : fs.fs_type == FS_FAT32 ? "32" : "ex",
                      (unsigned long)((fs.n_fatent - 2u) * fs.csize), (unsigned)(fs.csize / 2u));
    n += snprintf(t + n, sizeof t - (size_t)n,
        "Folder: %.36s (%u entries)\r\n"
        "Play list: %u, position %u, mode %u\r\n"
        "State %u, error %u, last FRESULT %d/%d\r\n"
        "Track: %u Hz, %u ch, %lu kbit/s, %lu s\r\n"
        "Arena free %lu, stack %lu/%lu, log %u lines\r\n",
        cur_dir[0] ? cur_dir : "/", (unsigned)dir_count,
        (unsigned)pl_count, (unsigned)pl_pos, (unsigned)mode,
        (unsigned)state, (unsigned)play_error, (int)last_fr, (int)pva_dec_last_fresult(),
        (unsigned)info.sample_rate, (unsigned)info.channels, (unsigned long)info.bitrate_kbps, (unsigned long)info.total_seconds,
        (unsigned long)pva_arena_free(), (unsigned long)stack_used(), (unsigned long)stack_size, (unsigned)pva_log_count());
    const pva_net_stats_t *ns = pva_net_stats();
    if (pva_net_active() || ns->rx_bytes || ns->err)
    {
        uint32_t need = info.bitrate_kbps * 10u / 8u;      // 0.1 KB/s
        n += snprintf(t + n, sizeof t - (size_t)n,
            "Stream: %.40s%s\r\n"
            "  net state %u, error %u, HTTP %u\r\n"
            "  %lu.%lu KB/s (needs %lu.%lu), %lu KB received\r\n"
            "  buffer %lu/%lu KB%s, underruns %u, reconnects %u\r\n"
            "  gaps %lu, longest %lu ms, ESP errors %lu, lost %lu\r\n"
            "  DNS %lu ms, open %lu ms, read size %u\r\n",
            pva_net_host(), ns->tls ? " (TLS)" : "",
            (unsigned)ns->state, (unsigned)ns->err, (unsigned)ns->http,
            (unsigned long)(ns->rate_bps / 1000u), (unsigned long)((ns->rate_bps / 100u) % 10u),
            (unsigned long)(need / 10u), (unsigned long)(need % 10u), (unsigned long)(ns->rx_bytes / 1024u),
            (unsigned long)(pva_net_buffered() / 1024u), (unsigned long)(pva_net_capacity() / 1024u), buffering ? " filling" : "",
            (unsigned)stream_underruns, (unsigned)ns->reconnects,
            (unsigned long)ns->gaps, (unsigned long)ns->longest_gap_ms, (unsigned long)ns->esp_errors, (unsigned long)ns->overflow,
            (unsigned long)ns->dns_ms, (unsigned long)ns->open_ms, (unsigned)ns->rcv_max);
    }
    else if (!pva_net_capacity())
        n += snprintf(t + n, sizeof t - (size_t)n, "Streams: no buffer memory\r\n");
    {
        int8_t g[PVA_EQ_BANDS];
        pva_eq_get(g);
        n += snprintf(t + n, sizeof t - (size_t)n, "Sound: volume %u, balance %u, EQ %d %d %d %d %d dB\r\n",
                      (unsigned)volume, (unsigned)balance, g[0], g[1], g[2], g[3], g[4]);
    }
    if (pva_dir_available())
        n += snprintf(t + n, sizeof t - (size_t)n, "Radio list: state %u, %u entries%s, error %u, HTTP %u\r\n",
                      (unsigned)pva_dir_state(), (unsigned)pva_dir_count(), pva_dir_truncated() ? " (cut)" : "",
                      (unsigned)pva_dir_error(), (unsigned)pva_dir_http());
    set_reply_text(t, (size_t)n);
    return PVA_OK;
}

// ---------------------------------------------------------------- the MSX link
// A station that is PicoAmp for Windows (its reply says X-PicoAmp: 1) plays what
// that PC plays: pause, next, previous, seeking (by the difference: the station's
// time is not the song's), shuffle and repeat go to it (GET <its address>/cmd?k=...,
// one after the other through the web client), and a song's cover comes from it
// (/cover.jpg, made for the MSX there).
#define RK_MAX 4
static char    rk_q[RK_MAX][16];
static uint8_t rk_n;
static uint32_t rk_title_gen;

// the MSX link's sound is the PC's: no equalizer or balance here while it plays (the user's are kept
// and come back after it; set meanwhile, they are kept for then)
static bool    link_remote;
static int8_t  user_eq[PVA_EQ_BANDS];
static uint8_t user_balance = 50;

static uint8_t link_now(void) { return state != PVA_STATE_STOPPED && pva_dec_is_stream() ? pva_net_picoamp() : 0; }

static void link_sound(void)
{
    bool r = link_now() != 0;
    if (r == link_remote) return;
    link_remote = r;
    if (r)
    {
        static const int8_t flat[PVA_EQ_BANDS];
        pva_eq_get(user_eq);
        user_balance = balance;
        pva_eq_set(flat);
        pva_dec_set_balance(50);
    }
    else
    {
        pva_eq_set(user_eq);
        balance = user_balance;
        pva_dec_set_balance(balance);
    }
    status_dirty = true;
}

// (the screen: also while the PC pauses)
static bool link_plays(void)
{
    uint8_t k = pva_net_picoamp();
    return (state == PVA_STATE_PLAYING || (state == PVA_STATE_PAUSED && k == 2)) && pva_dec_is_stream() && k;
}

// ---- its screen (X-PicoAmp: 2): no sound here, the PC's bars, song, time and state, as lines
//   V<24 levels, '0' + 0..31><VU left, right><64 scope samples, ' ' + (s + 128) / 3>
//   T <elapsed ms> <length s> <p playing | a paused | s stopped> [<volume> <muted 0/1>]
//   S<artist> TAB <title> TAB <album>   (in the MSX's character set)
//   L<s synced | p plain | i instrumental | n none | l looking | - nothing>  the words begin (rows follow)
//   R<ms, -1 not synced> TAB <a row of words>                                one row (40 characters at most)
//   L.                                                                       the words end
#define LY_ROWS  200
#define LY_POOL  6000
typedef struct { int32_t ms; uint16_t off; uint8_t len; } ly_row_t;
typedef struct
{
    ly_row_t row[LY_ROWS];
    char     pool[LY_POOL];
    uint16_t n, used;
    uint8_t  state, gen;
} lyr_t;
static lyr_t *lyr;                  // (as the screen's)

typedef struct
{
    uint8_t  lv[PVA_VIZ_BANDS], vu[2];
    int8_t   scope[PVA_VIZ_WAVE];
    char     t[PVA_ST_TITLE_LEN], a[PVA_ST_ARTIST_LEN], al[PVA_ST_ALBUM_LEN];
    char     num[32];
    uint8_t  kind, field;
    uint16_t pos;
    int32_t  el_ms;
    uint32_t at;
    uint16_t total;
    bool     on, plays;
    bool     has_c;                 // the PC says when its cover is made (C lines)
    uint32_t cgen;
    char     fmt[PVA_ST_FMT_TEXT_LEN];  // the PC's format line ("SPOTIFY 48.0KHZ")
} scr_t;
static scr_t *scr;                  // (the end of the stream ring, lent while the screen plays: no memory of its own)

// ---- the words of what plays here (a file, a station): from LRCLIB, as PicoAmp for Windows has them
//   /api/get?artist_name=&track_name=&album_name=&duration=   a file with its length
//   /api/search?track_name=&artist_name= (q=)                 else, or when that found nothing: the best it finds
// The reply is read as it comes (an answer of many songs is big): the first synced lyrics of the right length
// end it; plain ones are kept until then. Its rows (40 characters, ASCII) go where the screen's go.
#define LY_LINE  160
typedef struct
{
    uint32_t hash;                  // the song looked for (0: none)
    uint16_t want_s;                // its length (0: not known)
    uint8_t  step;                  // 0 nothing to do, 1 ask /api/get, 2 ask /api/search, 3 asked
    uint8_t  best;                  // what is in the rows: 0 nothing, 1 plain, 2 synced, 3 instrumental
    uint8_t  cur;                   // the string being read: 0 another, 1 plain, 2 synced (rows reset)
    bool     done, expect_key, in_str, is_key, esc;
    uint8_t  depth, uhex, u8need;
    uint32_t arr, ucp, u8cp;        // (arr: a bit per depth, 1 an array)
    int32_t  obj_dur;               // the object's duration (-1: not given)
    bool     obj_instr, arr_tried_search, untimed;
    uint32_t retry_at;              // no answer: asked again from then (0: not)
    char     key[24], num[12];
    uint8_t  klen, nlen;
    char     line[LY_LINE];
    uint8_t  llen;
    char     q[3][100];             // artist, title, album (URL-encoded on asking)
} lyo_t;
static lyo_t   *lyo;
static bool     ly_fetching;        // a request of lyo's runs
static uint32_t song_at_ms;         // when the station's song began (its title came)
static bool     song_untimed;       // (its title was the stream's first: it began before, when is not known)
static int32_t  ly_off_ms;          // the words' time moved (synced by hand, [ ])
static int32_t  ly_nudge_ms;        // of it, by [ ] since (shown in the head)
static bool     ly_used;            // the lyrics page was used: the words' memory is kept from a stream's start

// (another stream, or none: the ring is the stream's again)
static void scr_reset(void)
{
    if (ly_fetching) { pva_web_abort(); ly_fetching = false; }
    scr = NULL;
    lyr = NULL;
    lyo = NULL;
    pva_net_ring_return();
}

// the screen's, the words' memory: the end of the stream ring (lent while a file plays, or a stream that leaves room)
static bool link_mem_room(bool make_room)
{
    if (scr) return true;
    size_t a = (sizeof(scr_t) + 3u) & ~(size_t)3u, b = (sizeof(lyr_t) + 3u) & ~(size_t)3u;
    uint8_t *m = pva_net_ring_borrow(a + b + sizeof(lyo_t), make_room);
    if (!m) return false;
    scr = (scr_t *)(void *)m;
    lyr = (lyr_t *)(void *)(m + a);
    lyo = (lyo_t *)(void *)(m + a + b);
    lyr->gen = 1;
    return true;
}
static bool link_mem(void) { return link_mem_room(false); }

static uint32_t scr_elapsed(void)
{
    int32_t e = scr->el_ms + (scr->plays ? (int32_t)(pva_hal_millis() - scr->at) : 0);
    if (e < 0) e = 0;
    if (scr->total && e / 1000 > scr->total) e = scr->total * 1000;
    return (uint32_t)e / 1000u;
}

static void link_base(char *o, size_t n);
// the PC's cover of what plays, fetched again
static void scr_cover(void)
{
    char u[URL_MAX_LEN + 32];
    link_base(u, URL_MAX_LEN);
    size_t l = strlen(u);
    snprintf(u + l, sizeof u - l, "/cover.jpg?n=%u", (unsigned)++rk_title_gen);
    pva_art_song_direct(u);
}

static void scr_line(void)
{
    switch (scr->kind)
    {
        case 'V':
            if (scr->pos >= PVA_VIZ_BANDS + 2 + PVA_VIZ_WAVE) pva_viz_set(scr->lv, scr->vu, scr->scope);
            break;
        case 'L':
            if (!lyr) break;
            if (scr->num[0] == '.') { lyr->gen++; break; }          // (complete: the player takes them)
            lyr->state = scr->num[0] == 's' ? PVA_LY_SYNCED : scr->num[0] == 'p' ? PVA_LY_PLAIN : scr->num[0] == 'i' ? PVA_LY_INSTRUMENTAL
                       : scr->num[0] == 'n' ? PVA_LY_NOT_FOUND : scr->num[0] == 'l' ? PVA_LY_LOOKING : PVA_LY_NONE;
            lyr->n = lyr->used = 0;
            ly_off_ms = ly_nudge_ms = 0;
            lyr->gen++;
            break;
        case 'R':
            // (its text went to the pool as it came; here the row is counted)
            if (lyr && scr->field == 1 && lyr->n < LY_ROWS)
            {
                ly_row_t *r = &lyr->row[lyr->n];
                r->len = (uint8_t)(lyr->used - r->off);
                lyr->n++;
            }
            break;
        case 'T':
        {
            long e = 0, t = 0, v = -1, mu = 0;
            char c = 's';
            scr->num[scr->pos < sizeof scr->num ? scr->pos : sizeof scr->num - 1] = 0;
            if (sscanf(scr->num, "%ld %ld %c %ld %ld", &e, &t, &c, &v, &mu) >= 2)
            {
                // (the PC's volume and mute: shown here, the MSX's own sound is off)
                if (v >= 0 && v <= 100 && !(rk_n && !strncmp(rk_q[rk_n - 1], "vol&", 4))) { volume = (uint8_t)v; muted = mu != 0; }
                scr->el_ms = (int32_t)e;
                scr->at = pva_hal_millis();
                scr->total = (uint16_t)(t > 65535 ? 65535 : t < 0 ? 0 : t);
                scr->plays = c == 'p';
                uint8_t ns = c == 'p' ? PVA_STATE_PLAYING : PVA_STATE_PAUSED;    // (stopped there: paused here, the station stays)
                if (state != PVA_STATE_STOPPED && ns != state) state = ns;
                status_dirty = true;
            }
            break;
        }
        case 'S':
            if (strcmp(scr->t, info.title) || strcmp(scr->a, info.artist) || strcmp(scr->al, info.album))
            {
                memcpy(info.title, scr->t, sizeof info.title);
                memcpy(info.artist, scr->a, sizeof info.artist);
                memcpy(info.album, scr->al, sizeof info.album);
                if (pva_sonos_on()) pva_art_song(info.artist, info.title);     // (a Sonos room: the song's cover online)
                else if (!scr->has_c) scr_cover();      // (a PC without C lines: its cover now, may be the last one)
                status_dirty = true;
            }
            break;
        case 'C':
        {
            // the PC made the cover of what plays (a new one, or none: then the default picture)
            scr->num[scr->pos < sizeof scr->num ? scr->pos : sizeof scr->num - 1] = 0;
            uint32_t g = (uint32_t)strtoul(scr->num, NULL, 10);
            if (!scr->has_c || g != scr->cgen)
            {
                scr->has_c = true;
                scr->cgen = g;
                scr_cover();
            }
            break;
        }
        case 'F':
            scr->num[scr->pos < sizeof scr->fmt ? scr->pos : sizeof scr->fmt - 1] = 0;
            if (strcmp(scr->fmt, scr->num)) { memcpy(scr->fmt, scr->num, sizeof scr->fmt); scr->fmt[sizeof scr->fmt - 1] = 0; status_dirty = true; }
            break;
    }
}

static void scr_byte(uint8_t c)
{
    if (c == '\n') { scr_line(); scr->kind = 0; return; }
    if (!scr->kind)
    {
        scr->kind = c;
        scr->pos = 0;
        scr->field = 0;
        scr->num[0] = 0;
        if (c == 'S') { scr->t[0] = scr->a[0] = scr->al[0] = 0; }
        return;
    }
    uint16_t i = scr->pos++;
    switch (scr->kind)
    {
        case 'L':
            if (i == 0) scr->num[0] = (char)c;
            break;
        case 'R':
            if (!lyr || lyr->n >= LY_ROWS) break;
            if (scr->field == 0)
            {
                if (c == '\t')
                {
                    scr->num[i < sizeof scr->num ? i : sizeof scr->num - 1] = 0;
                    lyr->row[lyr->n].ms = (int32_t)atol(scr->num);
                    lyr->row[lyr->n].off = lyr->used;
                    scr->field = 1;
                }
                else if (i < sizeof scr->num - 1) scr->num[i] = (char)c;
            }
            else if (lyr->used < LY_POOL && lyr->used - lyr->row[lyr->n].off < 60) lyr->pool[lyr->used++] = (char)c;
            break;
        case 'V':
            if (i < PVA_VIZ_BANDS) scr->lv[i] = (uint8_t)(c - '0');
            else if (i < PVA_VIZ_BANDS + 2) scr->vu[i - PVA_VIZ_BANDS] = (uint8_t)(c - '0');
            else if (i < PVA_VIZ_BANDS + 2 + PVA_VIZ_WAVE) scr->scope[i - PVA_VIZ_BANDS - 2] = (int8_t)((c - ' ') * 3 - 128);
            break;
        case 'T':
        case 'C':
        case 'F':
            if (i < sizeof scr->num - 1) scr->num[i] = (char)c;
            break;
        case 'S':
        {
            if (c == '\t') { scr->field++; scr->pos = 0; break; }
            char *f = scr->field == 0 ? scr->a : scr->field == 1 ? scr->t : scr->field == 2 ? scr->al : NULL;
            size_t n = scr->field == 0 ? sizeof scr->a : scr->field == 1 ? sizeof scr->t : sizeof scr->al;
            if (f && i + 1u < n) { f[i] = (char)c; f[i + 1] = 0; }
            break;
        }
    }
}

// LYRICS: the words, the row of now, the rows asked for (see pva_proto.h)
// a row of words (ASCII, at most 40), with its time
static void ly_row(int32_t ms, const char *t, uint8_t n)
{
    if (lyr->n >= LY_ROWS || lyr->used + n > LY_POOL) return;
    ly_row_t *r = &lyr->row[lyr->n++];
    r->ms = ms;
    r->off = lyr->used;
    r->len = n;
    memcpy(lyr->pool + lyr->used, t, n);
    lyr->used = (uint16_t)(lyr->used + n);
}

// a line of the lyrics read: "[01:02.50] words" (synced) or "words"; long ones in rows of 40 (at the spaces)
static void ly_line_done(void)
{
    char *t = lyo->line;
    t[lyo->llen] = 0;
    lyo->llen = 0;
    int32_t ms = -1;
    if (lyo->cur == 2)
    {
        // its time (the first of its tags); a line without one ("[ar: ...]", text) is not a sung one
        bool any = false;
        while (*t == '[')
        {
            unsigned m = 0, sec = 0, fr = 0, fd = 0;
            const char *c = t + 1;
            bool ok = *c >= '0' && *c <= '9';
            while (*c >= '0' && *c <= '9') m = m * 10u + (unsigned)(*c++ - '0');
            if (ok && *c == ':') c++; else ok = false;
            if (ok) { while (*c >= '0' && *c <= '9') sec = sec * 10u + (unsigned)(*c++ - '0'); }
            if (ok && (*c == '.' || *c == ':')) { c++; while (*c >= '0' && *c <= '9') { if (fd < 3) { fr = fr * 10u + (unsigned)(*c - '0'); fd++; } c++; } }
            while (fd && fd < 3) { fr *= 10u; fd++; }
            const char *e = strchr(t, ']');
            if (!e) break;
            if (ok && *c == ']' && !any) { ms = (int32_t)((m * 60u + sec) * 1000u + fr); any = true; }
            t = (char *)e + 1;
        }
        if (!any) return;
    }
    while (*t == ' ') t++;
    size_t len = strlen(t);
    while (len && t[len - 1] == ' ') len--;
    size_t off = 0;
    do
    {
        size_t take = len - off;
        if (take > 40)
        {
            take = 40;
            size_t sp = take;
            while (sp > 0 && t[off + sp] != ' ') sp--;
            if (sp > 0) take = sp;
        }
        ly_row(ms, t + off, (uint8_t)take);
        off += take;
        while (off < len && t[off] == ' ') off++;
    } while (off < len);
}

static void ly_cp(uint32_t cp)
{
    if (!lyo->cur) return;
    if (cp == '\n') { ly_line_done(); return; }
    if (cp == '\r') return;
    char a = cp == '\t' ? ' ' : pva_fold_ascii(cp);
    if (a && lyo->llen < LY_LINE - 1) lyo->line[lyo->llen++] = a;
}

static bool ly_dur_ok(void)
{
    if (!lyo->want_s || lyo->obj_dur < 0) return true;
    int32_t d = lyo->obj_dur - (int32_t)lyo->want_s;
    return d >= -10 && d <= 10;
}

static void ly_value_end(void)
{
    if (!lyo->nlen) return;
    lyo->num[lyo->nlen] = 0;
    if (!strcmp(lyo->key, "duration")) lyo->obj_dur = (int32_t)strtol(lyo->num, NULL, 10);
    else if (!strcmp(lyo->key, "instrumental")) lyo->obj_instr = !strcmp(lyo->num, "true");
    lyo->nlen = 0;
}

// the answer as it comes
static void ly_byte(char ch)
{
    uint8_t c = (uint8_t)ch;
    lyo_t *L = lyo;
    if (L->in_str)
    {
        uint32_t cp;
        if (L->uhex)
        {
            int v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : 0;
            L->ucp = (L->ucp << 4) | (uint32_t)v;
            if (--L->uhex) return;
            cp = L->ucp >= 0xD800 && L->ucp < 0xE000 ? '?' : L->ucp;
        }
        else if (L->esc)
        {
            L->esc = false;
            if (c == 'u') { L->uhex = 4; L->ucp = 0; return; }
            cp = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' || c == 'f' ? ' ' : c;
        }
        else if (c == '\\') { L->esc = true; return; }
        else if (c == '"')
        {
            L->in_str = false;
            if (L->is_key) { L->key[L->klen] = 0; return; }
            if (L->cur)
            {
                if (L->llen) ly_line_done();
                L->best = L->cur;
                if (L->cur == 2) L->done = true;
                L->cur = 0;
            }
            return;
        }
        else if (c >= 0x80)
        {
            // UTF-8
            if (c >= 0xC0) { L->u8need = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1; L->u8cp = c & (c >= 0xF0 ? 7u : c >= 0xE0 ? 15u : 31u); return; }
            if (!L->u8need) return;
            L->u8cp = (L->u8cp << 6) | (c & 63u);
            if (--L->u8need) return;
            cp = L->u8cp;
        }
        else cp = c;
        if (L->is_key) { if (L->klen < sizeof L->key - 1 && cp < 0x80) L->key[L->klen++] = (char)cp; }
        else ly_cp(cp);
        return;
    }
    bool in_obj = L->depth && !((L->arr >> (L->depth - 1)) & 1u);
    switch (c)
    {
        case '"':
            L->in_str = true;
            L->is_key = in_obj && L->expect_key;
            if (L->is_key) { L->klen = 0; break; }
            // a string value: the lyrics? (the rows start again for them)
            L->cur = 0;
            if (!strcmp(L->key, "syncedLyrics") && L->best < 2 && ly_dur_ok()) L->cur = 2;
            else if (!strcmp(L->key, "plainLyrics") && (L->best == 0 || L->best == 3)) L->cur = 1;
            if (L->cur) { lyr->n = lyr->used = 0; L->llen = 0; }
            break;
        case ':': L->expect_key = false; L->nlen = 0; break;
        case ',': ly_value_end(); L->expect_key = in_obj; break;
        case '{':
        case '[':
            if (L->depth < 31) { if (c == '[') L->arr |= 1u << L->depth; else L->arr &= ~(1u << L->depth); }
            L->depth++;
            L->expect_key = c == '{';
            if (c == '{') { L->obj_dur = -1; L->obj_instr = false; L->key[0] = 0; }
            break;
        case '}':
        case ']':
            ly_value_end();
            if (c == '}' && L->obj_instr && L->best == 0) L->best = 3;
            if (L->depth) L->depth--;
            L->expect_key = false;
            break;
        default:
            if (c > ' ' && L->nlen < sizeof L->num - 1) L->num[L->nlen++] = (char)c;
            else if (c <= ' ') ly_value_end();
            break;
    }
}

static bool ly_body(const uint8_t *p, size_t n)
{
    if (!lyo) return true;
    for (size_t i = 0; i < n && !lyo->done; i++) ly_byte((char)p[i]);
    return lyo->done;
}

static void ly_done(bool ok)
{
    ly_fetching = false;
    if (!lyo || lyo->step != 3) return;
    if (ok && lyo->best == 0 && pva_web_http() >= 500) ok = false;
    if (lyo->best == 0 && lyo->want_s && lyo->q[0][0] && !lyo->arr_tried_search)
    {
        lyo->arr_tried_search = true;
        lyo->step = 2;          // (the one song was not there: the search)
        return;
    }
    lyo->step = 0;
    lyo->retry_at = !ok && lyo->best == 0 ? (pva_hal_millis() + 20000u) | 1u : 0;
    lyr->state = lyo->best == 2 ? PVA_LY_SYNCED : lyo->best == 1 ? PVA_LY_PLAIN : lyo->best == 3 ? PVA_LY_INSTRUMENTAL : PVA_LY_NOT_FOUND;
    if (lyo->best == 3 || lyo->best == 0) lyr->n = lyr->used = 0;
    lyr->gen++;
    pva_log("lyrics: %s, %u rows", lyo->best == 2 ? "synced" : lyo->best == 1 ? "plain" : lyo->best == 3 ? "instrumental" : ok ? "none" : "no answer",
            (unsigned)lyr->n);
}

// the song now (a file's, a station's): looked for when it changes and the lyrics page asks
// a Sonos room plays: the words are looked for here (as a file's: by its length), timed by the room
static bool ly_sonos(void) { return pva_sonos_on() && scr && scr->on; }

static void ly_want(void)
{
    // (a station: a song's title, not only its name; "Artist - Title", or a title alone: then searched by it)
    if (state == PVA_STATE_STOPPED || !info.title[0] || (pva_dec_is_stream() && !info.artist[0] && (!shown_title_gen || !strcmp(info.title, info.album)))) { if (lyo->hash) { lyo->hash = 0; lyo->step = 0; lyr->state = PVA_LY_NONE; lyr->n = lyr->used = 0; lyr->gen++; } return; }
    uint32_t h = 2166136261u;
    for (const char *c = info.artist; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    h = (h ^ 1u) * 16777619u;
    for (const char *c = info.title; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    if (!h) h = 1;
    if (h == lyo->hash) return;
    if (ly_fetching) { pva_web_abort(); ly_fetching = false; }
    lyo->hash = h;
    ly_off_ms = ly_nudge_ms = 0;
    bool so = ly_sonos();
    lyo->untimed = !so && pva_dec_is_stream() && song_untimed;
    lyo->retry_at = 0;
    lyo->want_s = so ? scr->total : pva_dec_is_stream() ? 0 : (uint16_t)info.total_seconds;
    snprintf(lyo->q[0], sizeof lyo->q[0], "%s", info.artist);
    snprintf(lyo->q[1], sizeof lyo->q[1], "%s", info.title);
    snprintf(lyo->q[2], sizeof lyo->q[2], "%s", so ? (scr->total ? info.album : "") : pva_dec_is_stream() ? "" : info.album);
    lyo->arr_tried_search = false;
    lyo->step = lyo->want_s && info.artist[0] ? 1 : 2;
    lyo->best = 0;
    lyr->state = PVA_LY_LOOKING;
    lyr->n = lyr->used = 0;
    lyr->gen++;
}

// (in the loop) ask LRCLIB when there is something to ask and the web is free
static void ly_poll(void)
{
    if (!lyo || (lyo->step != 1 && lyo->step != 2) || ly_fetching || pva_web_busy()) return;
    if (!pva_hal_net_present()) { lyo->step = 0; lyr->state = PVA_LY_NOT_FOUND; lyr->gen++; return; }
    char a[300], t[300], al[300], u[1000];
    pva_dir_urlenc(a, sizeof a, lyo->q[0]);
    pva_dir_urlenc(t, sizeof t, lyo->q[1]);
    pva_dir_urlenc(al, sizeof al, lyo->q[2]);
    if (lyo->step == 1)
        snprintf(u, sizeof u, "https://lrclib.net/api/get?artist_name=%s&track_name=%s&album_name=%s&duration=%u", a, t, al, (unsigned)lyo->want_s);
    else if (lyo->q[0][0]) snprintf(u, sizeof u, "https://lrclib.net/api/search?track_name=%s&artist_name=%s", t, a);
    else snprintf(u, sizeof u, "https://lrclib.net/api/search?q=%s", t);
    // the reader from the start
    lyo->done = lyo->in_str = lyo->is_key = lyo->esc = lyo->expect_key = false;
    lyo->depth = lyo->uhex = lyo->u8need = lyo->klen = lyo->nlen = lyo->llen = lyo->cur = 0;
    lyo->arr = 0;
    lyo->key[0] = 0;
    lyo->obj_dur = -1;
    lyo->obj_instr = false;
    lyo->step = 3;
    if (pva_web_get(u, ly_body, ly_done) == PVA_OK) ly_fetching = true;
    else { lyo->step = 0; lyr->state = PVA_LY_NOT_FOUND; lyr->gen++; }
}

// the song's time now, in ms (a station: since its title came)
static int32_t ly_song_ms(void)
{
    if (ly_sonos()) return scr->el_ms + (scr->plays ? (int32_t)(pva_hal_millis() - scr->at) : 0);
    if (pva_dec_is_stream()) return (int32_t)(pva_hal_millis() - song_at_ms);
    return (int32_t)pva_dec_elapsed_ms();
}

static int cmd_lyrics(void)
{
    bool scr_on = lyr && scr && scr->on && pva_net_picoamp() == 2 && state != PVA_STATE_STOPPED && !pva_sonos_on();
    bool own = false;
    ly_used = true;                         // (from now on a stream keeps the words' memory from its start)
    if (!scr_on && state != PVA_STATE_STOPPED && (pva_net_picoamp() != 2 || ly_sonos()) && link_mem_room(true))
    {
        ly_want();
        own = true;
    }
    bool on = scr_on || own;
    if (own)
    {
        ly_used = true;
        // no answer: asked again after a while
        if (lyo->retry_at && (int32_t)(pva_hal_millis() - lyo->retry_at) >= 0 && lyr->state == PVA_LY_NOT_FOUND) { lyo->hash = 0; ly_want(); }
    }
    int32_t raw = !on ? 0 : own ? ly_song_ms() : scr->el_ms + (scr->plays ? (int32_t)(pva_hal_millis() - scr->at) : 0);
    // the page's actions (args[2] >= 0x80): 0x81 look again, 0x82 the row args[0..1] is sung now, 0x83 the time by args[0] x 100 ms
    if (on && args[2] >= 0x80)
    {
        uint8_t act = args[2];
        args[2] = 0;
        if (act == 0x81 && own) { lyo->hash = 0; ly_want(); }
        else if (act == 0x82)
        {
            uint16_t r = (uint16_t)(args[0] | (args[1] << 8));
            if (r < lyr->n && lyr->row[r].ms >= 0) { ly_off_ms = lyr->row[r].ms - raw; ly_nudge_ms = 0; if (own) lyo->untimed = false; }
        }
        else if (act == 0x83)
        {
            ly_off_ms += (int32_t)(int8_t)args[0] * 100;
            ly_nudge_ms += (int32_t)(int8_t)args[0] * 100;
            if (own) lyo->untimed = false;
        }
        args[0] = args[1] = 0;
    }
    bool untimed = own && lyo->untimed;
    uint16_t first;
    uint8_t want;
    first = (uint16_t)(args[0] | (args[1] << 8));
    want = args[2] > 20 ? 20 : args[2];
    uint8_t st_ = on ? lyr->state : PVA_LY_NONE;
    uint16_t n = on && (st_ == PVA_LY_SYNCED || st_ == PVA_LY_PLAIN) ? lyr->n : 0;
    uint16_t now = 0xFFFF;
    uint8_t lit = 0;
    if (n && st_ == PVA_LY_SYNCED && !untimed)
    {
        // the last row begun (its time passed), back to the first of its line (the rows of one time)
        int32_t e = raw + ly_off_ms;
        for (uint16_t i = 0; i < n && lyr->row[i].ms <= e; i++) if (lyr->row[i].ms >= 0) now = i;
        if (now != 0xFFFF)
        {
            int32_t ms = lyr->row[now].ms;
            while (now && lyr->row[now - 1].ms == ms) now--;
            for (uint16_t i = now; i < n && lyr->row[i].ms == ms; i++) lit++;
        }
    }
    else if (n && (own && !ly_sonos() ? info.total_seconds && !pva_dec_is_stream() : scr->total))
    {
        // not synced: where the song is, in rows
        bool fl = own && !ly_sonos();
        uint32_t e = fl ? pva_dec_elapsed() : scr_elapsed(), tot = fl ? info.total_seconds : scr->total;
        now = (uint16_t)((uint32_t)n * e / tot);
        if (now >= n) now = (uint16_t)(n - 1);
    }
    uint8_t *o = reply;
    o[0] = st_;
    o[1] = on ? lyr->gen : 0;
    o[2] = (uint8_t)n; o[3] = (uint8_t)(n >> 8);
    o[4] = (uint8_t)now; o[5] = (uint8_t)(now >> 8);
    o[6] = lit;
    {
        // bit 0: synced, but when the song began is not known (sync it by hand); bits 1-7: [ ]'s moves, 0.5 s each (signed)
        int32_t h = ly_nudge_ms >= 0 ? (ly_nudge_ms + 250) / 500 : -((-ly_nudge_ms + 250) / 500);
        if (h > 63) h = 63;
        if (h < -64) h = -64;
        o[7] = (uint8_t)((untimed && st_ == PVA_LY_SYNCED ? 1 : 0) | (uint8_t)((uint8_t)h << 1));
    }
    uint32_t k = 8;
    for (uint16_t i = 0; i < want; i++)
    {
        uint16_t r = (uint16_t)(first + i);
        if (r >= n) { o[k++] = 0; continue; }
        uint8_t l = lyr->row[r].len > 42 ? 42 : lyr->row[r].len;
        // (the MSX's letters, or plain ones: the PC's rows come in the MSX's codes already)
        char t[44];
        memcpy(t, lyr->pool + lyr->row[r].off, l);
        t[l] = 0;
        l = (uint8_t)pva_to_msx(t, sizeof t, t, l);
        o[k++] = l;
        memcpy(o + k, t, l);
        k += l;
    }
    reply_len = k;
    return PVA_OK;
}

// the screen's lines as they come (the decoder does not run: there is no sound)
static void scr_poll(void)
{
    if (!link_mem()) return;
    if (!scr->on)
    {
        lyr->state = PVA_LY_NONE;
        lyr->n = lyr->used = 0;
        lyr->gen++;
        lyo->hash = 0;
        scr->on = true;
        scr->kind = 0;
        buffering = false;
        pva_hal_audio_mute(true);
        status_dirty = true;
        pva_log("msx link: the PC's screen");
    }
    uint8_t b[64];
    size_t n;
    for (int k = 0; k < 8 && (n = pva_net_read(b, sizeof b)) > 0; k++)
        for (size_t i = 0; i < n; i++) scr_byte(b[i]);
    if (pva_net_ended()) { scr->on = false; track_ended(); }
}

// "http://192.168.1.20:8765/stream.mp3" -> "http://192.168.1.20:8765"
static void link_base(char *o, size_t n)
{
    snprintf(o, n, "%s", pva_net_url());
    char *p = strstr(o, "://");
    p = p ? strchr(p + 3, '/') : NULL;
    if (p) *p = 0;
}

static void link_key(const char *k)
{
    if (pva_sonos_on()) { pva_sonos_key(k); return; }       // (a Sonos room: its keys, pva_sonos.c)
    // (a volume after a volume not sent yet: only the newest goes, the keys repeat fast)
    if (rk_n && !strncmp(k, "vol&", 4) && !strncmp(rk_q[rk_n - 1], "vol&", 4)) rk_n--;
    if (rk_n < RK_MAX) snprintf(rk_q[rk_n++], sizeof rk_q[0], "%s", k);
    pva_log("msx link: %s", k);
}

static bool rk_body(const uint8_t *p, size_t n) { (void)p; (void)n; return true; }
static void rk_done(bool ok) { if (!ok) pva_log("msx link: the key did not arrive (%u)", (unsigned)pva_web_error()); }

static void link_poll(void)
{
    if (!rk_n) return;
    if (!pva_net_picoamp()) { rk_n = 0; return; }
    if (pva_web_busy()) return;
    char u[URL_MAX_LEN + 24];
    link_base(u, URL_MAX_LEN);
    size_t l = strlen(u);
    snprintf(u + l, sizeof u - l, "/cmd?k=%s", rk_q[0]);
    pva_web_no_lend();
    if (pva_web_get(u, rk_body, rk_done) == PVA_OK || !pva_web_busy())
    {
        // (sent, or no WiFi: gone either way)
        memmove(rk_q, rk_q + 1, sizeof rk_q[0] * (size_t)(rk_n - 1));
        rk_n--;
    }
}

static int execute(uint8_t code)
{
    // the music is the listener's again: the alarm stops ringing (and fading in)
    if (code == PVA_C_PLAY_INDEX || code == PVA_C_PLAY_PATH || code == PVA_C_PLAY_URL || code == PVA_C_STOP ||
        code == PVA_C_PAUSE || code == PVA_C_NEXT || code == PVA_C_PREV)
    {
        al_ringing = false;
        if (al_fading) { al_fading = false; fade_end(); }
    }
    if (!ready && code != PVA_C_PING && code != PVA_C_LOG && code != PVA_C_DIAG)
        return PVA_E_STATE;
    switch (code)
    {
        case PVA_C_PING:
            pva_msx_chars = false;          // (a program starts: plain letters until it asks, PVA_C_CHARSET)
        {
            char t[40];
            int n = snprintf(t, sizeof t, "PVAUDIO %d.%d", PVA_FW_MAJOR, PVA_FW_MINOR);
            set_reply_text(t, (size_t)n + 1u);
            return PVA_OK;
        }
        case PVA_C_MOUNT:
            stop_playback();
            radio_stop_wait();
            vlevel = V_CARD;
            dir_open = false;
            return do_mount() ? PVA_OK : PVA_E_NOCARD;
        case PVA_C_LOG:
            reply_len = (uint32_t)pva_log_dump((char *)reply, reply_cap);
            return PVA_OK;
        case PVA_C_DIAG:      return cmd_diag();
        case PVA_C_DIR_OPEN:  return cmd_dir_open();
        case PVA_C_DIR_READ:  return cmd_dir_read();
        case PVA_C_DIR_ENTER: return cmd_dir_enter();
        case PVA_C_ENTRY_INFO: return cmd_entry_info();
        case PVA_C_DIR_SEARCH: return cmd_dir_search();
        case PVA_C_FAV_ADD:   return cmd_fav_add();
        case PVA_C_FAV_DEL:   return cmd_fav_del();
        case PVA_C_CFG_LOAD:  return cmd_cfg_load();
        case PVA_C_CFG_GET:   return cmd_cfg_get();
        case PVA_C_CFG_SET:   return cmd_cfg_set();
        case PVA_C_CFG_SAVE:  return cmd_cfg_save();
        case PVA_C_CFG_TEXT:  return cmd_cfg_text();
        case PVA_C_CLOCK_INFO: return pva_clock_info();
        case PVA_C_LOC_IP:    return pva_clock_loc_ip();
        case PVA_C_LOC_SEARCH: args[PVA_ARGS_SIZE - 1] = 0; return pva_clock_search((const char *)args);
        case PVA_C_LOC_LIST:  return pva_clock_list();
        case PVA_C_LOC_PICK:  return pva_clock_pick(args[0]);
        case PVA_C_WX_GET:    return pva_clock_wx();
        case PVA_C_SLEEP:     return cmd_sleep();
        case PVA_C_ALARM:     return cmd_alarm();
        case PVA_C_NEWS_FEEDS: case PVA_C_NEWS_FETCH: case PVA_C_NEWS_LIST: case PVA_C_NEWS_ITEM:
        case PVA_C_NEWS_TOPICS: case PVA_C_NEWS_CAT: case PVA_C_NEWS_ADD: case PVA_C_NEWS_DEL:
        case PVA_C_NEWS_MOVE: case PVA_C_NEWS_FULL: case PVA_C_NEWS_TEXT: case PVA_C_NEWS_INFO:
        case PVA_C_NEWS_SORT:
            return pva_news_cmd(code, args);
        case PVA_C_MKT_LISTS: case PVA_C_MKT_REGION: case PVA_C_MKT_OPEN: case PVA_C_MKT_ROWS:
        case PVA_C_MKT_INFO: case PVA_C_MKT_CHART: case PVA_C_MKT_CHART_GET:
        case PVA_C_MKT_MEMBERS: case PVA_C_MKT_NEWS: case PVA_C_MKT_SORT: case PVA_C_MKT_TAPE:
            return pva_markets_cmd(code, args);
        case PVA_C_COVER_SETUP: case PVA_C_COVER_GET:
            return pva_art_cmd(code, args);
        case PVA_C_PIC_DIR: case PVA_C_PIC_NAMES: case PVA_C_PIC_SHOW: case PVA_C_PIC_GET: case PVA_C_PIC_CLOSE: case PVA_C_PIC_COVER:
            args[PVA_ARGS_SIZE - 1] = 0;
            return pva_pics_cmd(code, args, strlen((const char *)args));
        case PVA_C_GAME:      return pva_game_cmd(args);
        case PVA_C_PLAY_INDEX: return cmd_play_index();
        case PVA_C_PLAY_PATH: return cmd_play_path();
        case PVA_C_PLAY_URL:  return cmd_play_url();
        case PVA_C_PAUSE:
            if (link_plays()) { link_key("toggle"); return PVA_OK; }    // (the PC pauses: silence comes, the station stays)
            if (state == PVA_STATE_PLAYING) { state = PVA_STATE_PAUSED; pva_hal_audio_mute(true); }
            else if (state == PVA_STATE_PAUSED) { state = PVA_STATE_PLAYING; pva_hal_audio_mute(buffering); }
            else if (state == PVA_STATE_STOPPED && pl_count) return play_pos(pl_pos);
            else return PVA_E_STATE;
            return PVA_OK;
        case PVA_C_STOP:
            stop_playback();
            play_error = 0;
            return PVA_OK;
        case PVA_C_NEXT:
            if (link_plays()) { link_key("next"); return PVA_OK; }
            if (!pl_count) return PVA_E_STATE;
            if (pl_pos + 1u < pl_count) return play_pos((uint16_t)(pl_pos + 1u));
            return play_pos(0);
        case PVA_C_PREV:
            if (link_plays()) { link_key("prev"); return PVA_OK; }
            if (!pl_count) return PVA_E_STATE;
            if (pva_dec_active() && pva_dec_elapsed() >= 3u) return play_pos(pl_pos);
            return play_pos(pl_pos ? (uint16_t)(pl_pos - 1u) : (uint16_t)(pl_count - 1u));
        case PVA_C_SEEK:
        {
            if (link_plays())
            {
                // the screen: the PC's time, so where to; the sound: the station's time is not the song's,
                // so the difference to the player's (it asks for its time +-10 s)
                char k[16];
                int to = (int)(args[0] | (args[1] << 8));
                if (pva_net_picoamp() == 2) snprintf(k, sizeof k, "seek&to=%d", to);
                else
                {
                    int d = to - (int)pva_dec_elapsed();
                    snprintf(k, sizeof k, "seek&s=%d", d < -999 ? -999 : d > 999 ? 999 : d);
                }
                link_key(k);
                return PVA_OK;
            }
            if (!pva_dec_active()) return PVA_E_STATE;
            if (!info.seekable) return PVA_E_STATE;
            return pva_dec_seek((uint32_t)(args[0] | (args[1] << 8)));
        }
        case PVA_C_VOLUME:
            if (link_plays())
            {
                // the PC's volume (Spotify's when it follows it): the sound is the PC's, at its volume
                char k[16];
                volume = args[0] > 100 ? 100 : args[0];
                snprintf(k, sizeof k, "vol&v=%u", (unsigned)volume);
                link_key(k);
                status_dirty = true;
                return PVA_OK;
            }
            volume = args[0] > 100 ? 100 : args[0];
            pva_dec_set_volume(muted ? 0 : volume);
            if (fade_vol != 0xFF) fade_vol = 0xFE;     // (the fade sets it again)
            return PVA_OK;
        case PVA_C_MUTE:
            if (link_plays())
            {
                muted = args[0] == 2 ? !muted : args[0] != 0;
                link_key(muted ? "mute&on=1" : "mute&on=0");
                status_dirty = true;
                set_reply_byte(muted);
                return PVA_OK;
            }
            muted = args[0] == 2 ? !muted : args[0] != 0;
            pva_dec_set_volume(muted ? 0 : (fade_vol < 0xFE ? fade_vol : volume));
            status_dirty = true;
            set_reply_byte(muted);
            return PVA_OK;
        case PVA_C_MODE:
            return cmd_mode();
        case PVA_C_LYRICS:
            return cmd_lyrics();
        case PVA_C_CHARSET:
            pva_msx_chars = args[0] == 1;
            status_dirty = true;
            return PVA_OK;
        case PVA_C_APP:
            if (args[0] != 1) return PVA_E_ARGS;
            if (!pva_app_switch(args[0], false)) return PVA_E_STATE;
            stop_playback();
            pva_app_switch(args[0], true);
            return PVA_OK;
        case PVA_C_BALANCE:
            if (link_remote) { user_balance = args[0] > 100 ? 100 : args[0]; return PVA_OK; }
            balance = args[0] > 100 ? 100 : args[0];
            pva_dec_set_balance(balance);
            status_dirty = true;
            return PVA_OK;
        case PVA_C_EQ:
            if (link_remote) { memcpy(user_eq, args, sizeof user_eq); return PVA_OK; }
            pva_eq_set((const int8_t *)args);
            status_dirty = true;
            return PVA_OK;
        default:
            return PVA_E_UNKNOWN;
    }
}

// (the firmware's own, when it holds PicoTube too)
__attribute__((weak)) bool pva_app_switch(uint8_t to, bool go) { (void)to; (void)go; return false; }

static void publish_status(void);

static void handle_command(void)
{
    uint32_t post = pva_mailbox.post_count;
    if (post == handled_post) return;
    pva_barrier();
    uint8_t token = pva_mailbox.token;
    uint8_t code = pva_mailbox.code;
    handled_post = post;
    pva_win[PVA_R_BUSY] = 1;
    pva_win[PVA_R_LAST_CMD] = code;
    pva_win[PVA_R_WHERE] = PVA_W_COMMAND;
    for (uint32_t i = 0; i < PVA_ARGS_SIZE; i++) args[i] = pva_win[PVA_R_ARGS + i];
    reply_len = 0;
    int r = execute(code);
    for (uint32_t i = 0; i < reply_len; i++) pva_win[PVA_R_REPLY + i] = reply[i];
    pva_win[PVA_R_RESULT] = (uint8_t)r;
    pva_win[PVA_R_REPLY_LEN] = (uint8_t)(reply_len & 0xFF);
    pva_win[PVA_R_REPLY_LEN + 1] = (uint8_t)(reply_len >> 8);
    // the status must already show what the command did when the MSX sees it done
    publish_status();
    status_dirty = false;
    pva_barrier();
    pva_win[PVA_R_DONE_TOKEN] = token;
    pva_win[PVA_R_BUSY] = 0;
}

// ---------------------------------------------------------------- status block
static uint8_t *st_new, *st_pub;    // PVA_STATUS_SIZE each, in the arena
static uint8_t  disp_gen, disp_buf;
static uint16_t disp_rate;
static uint32_t disp_rate_ms;
static void st8(uint32_t o, uint8_t v) { st_new[o] = v; }
static void st16(uint32_t o, uint16_t v) { st8(o, (uint8_t)v); st8(o + 1, (uint8_t)(v >> 8)); }
static void ststr(uint32_t o, const char *s, uint32_t size)
{
    // (the MSX's letters, or plain ones: the MSX link's PC sends the MSX's codes)
    char t[160];
    if (size <= sizeof t) { pva_to_msx(t, size, s, strlen(s)); s = t; }
    uint32_t i = 0;
    for (; i + 1 < size && s[i]; i++) st8(o + i, (uint8_t)s[i]);
    for (; i < size; i++) st8(o + i, 0);
}

// Build the block, and only when it differs from the published one, copy it
// into the window inside the sequence-byte bracket (so a reader rarely has
// to retry).
static void publish_status(void)
{
    uint8_t vl = 0, vr = 0;
    if (state == PVA_STATE_PLAYING) pva_dec_vu(&vl, &vr);
    bool active = pva_dec_active();
    bool strm = active && pva_dec_is_stream();
    if (strm) pva_dec_frame_info(&info);
    bool screen = scr && scr->on && pva_net_picoamp() == 2 && state != PVA_STATE_STOPPED;
    st8(PVA_ST_STATE, state);
    st8(PVA_ST_FLAGS, (uint8_t)((mounted ? PVA_F_MOUNTED : 0) | (info.tagged && active ? PVA_F_TAGS : 0) |
                                ((info.seekable || link_plays()) && active ? PVA_F_SEEKABLE : 0) | (dir_open ? PVA_F_DIR_OPEN : 0) |
                                (strm ? PVA_F_STREAM : 0) | (strm && buffering && !screen ? PVA_F_BUFFERING : 0) |
                                (strm && pva_net_is_tls() ? PVA_F_TLS : 0) | (muted ? PVA_F_MUTED : 0)));
    st8(PVA_ST_VOLUME, volume);
    st16(PVA_ST_ELAPSED, screen ? (uint16_t)scr_elapsed() : active ? (uint16_t)pva_dec_elapsed() : 0);
    st16(PVA_ST_TOTAL, screen ? scr->total : active ? (uint16_t)info.total_seconds : 0);
    st16(PVA_ST_BITRATE, active ? (uint16_t)info.bitrate_kbps : 0);
    st16(PVA_ST_RATE, active ? (uint16_t)(info.sample_rate / 10u) : 0);
    st8(PVA_ST_CHANNELS, active ? info.channels : 0);
    st8(PVA_ST_ERROR, play_error);
    st8(PVA_ST_FRESULT, last_fr ? last_fr : pva_dec_last_fresult());
    st16(PVA_ST_TRACK_ID, track_id);
    st8(PVA_ST_VU_L, vl);
    st8(PVA_ST_VU_R, vr);
    st16(PVA_ST_PL_POS, pl_pos);
    st16(PVA_ST_PL_COUNT, pl_count);
    st8(PVA_ST_MODE, mode);
    st16(PVA_ST_UNDERRUNS, stream_underruns);
    st8(PVA_ST_MOUNT_FR, mount_fr);
    st8(PVA_ST_DIR_GEN, dir_gen);
    st16(PVA_ST_UPTIME, (uint16_t)(pva_hal_millis() / 1000u));
    st16(PVA_ST_LOG_COUNT, pva_log_count());
    ststr(PVA_ST_TITLE, active || state != PVA_STATE_STOPPED ? info.title : "", PVA_ST_TITLE_LEN);
    ststr(PVA_ST_ARTIST, active ? info.artist : "", PVA_ST_ARTIST_LEN);
    ststr(PVA_ST_ALBUM, active ? info.album : "", PVA_ST_ALBUM_LEN);
    st8(PVA_ST_FORMAT, active ? info.format : 0);
    st8(PVA_ST_PL_KIND, pl_kind);
    {
        const pva_net_stats_t *ns = pva_net_stats();
        size_t cap = pva_net_capacity();
        st8(PVA_ST_NET_STATE, strm ? ns->state : 0);
        st8(PVA_ST_BUF_PCT, strm && cap ? (uint8_t)(pva_net_buffered() * 100u / cap) : 0);
        st16(PVA_ST_NET_RATE, strm ? (uint16_t)(ns->rate_bps / 100u) : 0);
        st16(PVA_ST_RECONNECTS, strm ? ns->reconnects : 0);
        st8(PVA_ST_NET_ERR, ns->err);
        st16(PVA_ST_HTTP, ns->http);
        st16(PVA_ST_BUF_KB, (uint16_t)(cap / 1024u));
    }
    {
        int8_t g[PVA_EQ_BANDS];
        if (link_remote) memcpy(g, user_eq, sizeof g); else pva_eq_get(g);
        for (int i = 0; i < PVA_EQ_BANDS; i++) st8(PVA_ST_EQ + (uint32_t)i, (uint8_t)g[i]);
    }
    st8(PVA_ST_BALANCE, link_remote ? user_balance : balance);
    st8(PVA_ST_LINK, link_now());
    st8(PVA_ST_COVER_GEN, pva_art_gen());
    st8(PVA_ST_COVER_STATE, pva_art_state());
    st8(PVA_ST_PIC_SAVER, pva_pics_saver());
    ststr(PVA_ST_FMT_TEXT, screen ? scr->fmt : "", PVA_ST_FMT_TEXT_LEN);
    st8(PVA_ST_DIR_STATE, dstate);
    st8(PVA_ST_DIR_ERR, derr);
    // display fields: coarse buffer level and rate, then the generation
    {
        uint8_t pct = st_new[PVA_ST_BUF_PCT];
        if (!strm) disp_buf = 0;
        else if (pct >= 97) disp_buf = 100;
        else if (pct + 12u < disp_buf || pct >= disp_buf + 10u) disp_buf = (uint8_t)((pct / 10u) * 10u);
        uint32_t now = pva_hal_millis();
        if (!strm) disp_rate = 0;
        else if (now - disp_rate_ms >= 5000u || !disp_rate)
        {
            disp_rate = (uint16_t)(st_new[PVA_ST_NET_RATE] | (st_new[PVA_ST_NET_RATE + 1] << 8));
            disp_rate_ms = now;
        }
        st8(PVA_ST_DISP_BUF, disp_buf);
        st16(PVA_ST_DISP_RATE, disp_rate);
        // compare everything except the sequence, VU levels, uptime, log count,
        // the raw buffer level and rate, and the generation itself
        static uint8_t view[PVA_STATUS_SIZE];
        uint8_t tmp[PVA_STATUS_SIZE];
        memcpy(tmp, st_new, PVA_STATUS_SIZE);
        tmp[PVA_ST_SEQ] = tmp[PVA_ST_VU_L] = tmp[PVA_ST_VU_R] = 0;
        tmp[PVA_ST_UPTIME] = tmp[PVA_ST_UPTIME + 1] = 0;
        tmp[PVA_ST_LOG_COUNT] = tmp[PVA_ST_LOG_COUNT + 1] = 0;
        tmp[PVA_ST_BUF_PCT] = tmp[PVA_ST_NET_RATE] = tmp[PVA_ST_NET_RATE + 1] = 0;
        tmp[PVA_ST_DISP_GEN] = 0;
        if (memcmp(tmp, view, PVA_STATUS_SIZE))
        {
            memcpy(view, tmp, PVA_STATUS_SIZE);
            disp_gen++;
        }
        st8(PVA_ST_DISP_GEN, disp_gen);
    }
    st_new[PVA_ST_SEQ] = st_pub[PVA_ST_SEQ];
    if (!memcmp(st_new, st_pub, PVA_STATUS_SIZE)) return;
    seq = (uint8_t)(seq | 1u);
    pva_win[PVA_R_STATUS + PVA_ST_SEQ] = seq;
    pva_barrier();
    for (uint32_t i = 1; i < PVA_STATUS_SIZE; i++)
        if (st_new[i] != st_pub[i]) pva_win[PVA_R_STATUS + i] = st_new[i];
    memcpy(st_pub, st_new, PVA_STATUS_SIZE);
    pva_barrier();
    seq = (uint8_t)(seq + 1u);
    pva_win[PVA_R_STATUS + PVA_ST_SEQ] = seq;
    st_pub[PVA_ST_SEQ] = seq;
}

// ---------------------------------------------------------------- core 1
void pva_core1_init(void)
{
    pva_hal_install_fault_handler();
    args = pva_alloc(PVA_ARGS_SIZE);
    st_new = pva_alloc(PVA_STATUS_SIZE);
    st_pub = pva_alloc(PVA_STATUS_SIZE);
    m3u_file = pva_alloc(sizeof(FIL));
    m3u_lr = pva_alloc(sizeof(line_reader_t));
    dir_ent = pva_alloc(DIR_MAX * sizeof(dent_t));
    dir_pool = pva_alloc(DIR_POOL);
    pl_off = pva_alloc(PL_MAX * sizeof(uint16_t));
    pl_order = pva_alloc(PL_MAX * sizeof(uint16_t));
    pl_pool = pva_alloc(PL_POOL);
    reply = pva_alloc(PVA_REPLY_SIZE);
    bool dec_ok = pva_dec_init();
    // the Nextor modes leave the engine less RAM: the news then takes some of the stream RAM
    // the news keeps 24 KB of the stream RAM (the stream's buffer: 72 KB); also in the PicoAmp ROM,
    // whose arena's last 46 KB are the covers' (online)
    size_t news_keep = PVA_NEWS_KEEP;
    bool net_ok = pva_net_init(news_keep);
    pva_cfg_setup();                    // (the settings' text: from the stream RAM's spare part)
    pva_viz_init();                     // takes some of the stream RAM; before the directory
    if (net_ok && news_keep) pva_news_init(news_keep);
    if (net_ok && !pva_web_init()) pva_log("web: no memory");
    if (net_ok) pva_markets_init();
    if (net_ok) pva_sonos_init();
    if (net_ok && !pva_dir_init()) pva_log("radio directory: no memory");
    bool hal_ok = pva_hal_audio_init();
    // covers: their memory is the stream ring while a file plays (or the arena's)
    pva_log(!pva_art_init() ? "covers: off (no memory)" : pva_art_online() ? "covers: on, online too" : "covers: on (files; online needs the PicoAmp ROM's memory)");
    pva_hal_audio_mute(true);
    pva_log("engine %d.%d start, arena free %lu", PVA_FW_MAJOR, PVA_FW_MINOR, (unsigned long)pva_arena_free());
    static uint8_t reply_fallback[64];
    if (!reply) { reply = reply_fallback; reply_cap = sizeof reply_fallback; }
    ready = dir_ent && dir_pool && pl_off && pl_order && pl_pool && reply != reply_fallback && dec_ok &&
            args && st_new && st_pub && m3u_file && m3u_lr && net_ok;
    if (!ready)
        pva_log("ERROR: arena too small, engine disabled");
    if (!hal_ok)
        pva_log("ERROR: I2S audio init failed");
    rng ^= pva_hal_millis();
    do_mount();
    handled_post = 0;                   // a command that started the engine is executed
    last_poll_ms = pva_hal_millis();
    publish_status();
    pva_win[PVA_R_BUSY] = 0;
}

bool pva_core1_busy(void) { return state == PVA_STATE_PLAYING || pva_net_active() || pva_dir_busy(); }
bool pva_command_pending(void) { return pva_mailbox.post_count != 0; }

bool pva_core1_poll(void)
{
    bool work = false;
    uint32_t now = pva_hal_millis();
    uint32_t gap = now - last_poll_ms;
    if (gap > max_gap_ms) max_gap_ms = gap;
    last_poll_ms = now;

    pva_win[PVA_R_WHERE] = PVA_W_LOOP;
    if (pva_mailbox.post_count != handled_post)
    {
        handle_command();
        work = true;
    }

    pva_win[PVA_R_WHERE] = PVA_W_RADIO;
    radio_poll();
    pva_web_poll();
    ly_poll();
    pva_clock_poll();
    pva_news_poll();
    pva_markets_poll();
    sleep_alarm_poll();
    link_poll();
    pva_win[PVA_R_WHERE] = PVA_W_STREAM;
    if (pva_net_active())
    {
        pva_net_poll();
        const pva_net_stats_t *ns = pva_net_stats();
        if (ns->title_gen != shown_title_gen && pva_dec_is_stream())
        {
            song_untimed = shown_title_gen == 0;
            shown_title_gen = ns->title_gen;
            split_stream_title(pva_net_stream_title());
            song_at_ms = pva_hal_millis();
            if (pva_net_picoamp())
            {
                // the MSX link: the cover of what the PC plays, from the PC
                char u[URL_MAX_LEN + 32];
                link_base(u, URL_MAX_LEN);
                size_t l = strlen(u);
                snprintf(u + l, sizeof u - l, "/cover.jpg?n=%u", (unsigned)++rk_title_gen);
                pva_art_song_direct(u);
            }
            else pva_art_song(info.artist, info.title);      // its cover (online)
            status_dirty = true;
        }
        if (pva_dec_is_stream() && !given_station[0] && pva_net_station()[0] && strcmp(info.album, pva_net_station()))
        {
            snprintf(info.album, sizeof info.album, "%s", pva_net_station());
            if (!info.artist[0] && !shown_title_gen) snprintf(info.title, sizeof info.title, "%s", info.album);
            status_dirty = true;
        }
    }

    if (state != PVA_STATE_STOPPED && pva_dec_is_remote())
    {
        // a song of Network: fetched again from another byte (past a big tag, a seek)
        uint32_t at;
        if (pva_dec_remote_want(&at))
        {
            char u[URL_MAX_LEN + 1];
            snprintf(u, sizeof u, "%s", pva_net_url());
            if (pva_net_start_file(u, at) == PVA_OK)
            {
                buffering = true;
                pva_hal_audio_mute(true);
                prefill = 16u * 1024u;
            }
            else { play_error = PVA_E_NET; stop_playback(); }
            status_dirty = true;
        }
        // its tags, its length: the song's cover (online)
        if (pva_dec_take_info())
        {
            pva_log("network: %.24s, %lu s, %lu kbit/s", info.title, (unsigned long)info.total_seconds, (unsigned long)info.bitrate_kbps);
            pva_art_song(info.artist, info.title);
            status_dirty = true;
        }
    }
    pva_win[PVA_R_WHERE] = PVA_W_DECODE;
    link_sound();
    if (ready && state != PVA_STATE_STOPPED && pva_dec_is_stream() && pva_net_picoamp() == 2)
        scr_poll();                     // the MSX link's screen
    else if (ready && state == PVA_STATE_PLAYING && (pva_dec_is_stream() || pva_dec_is_remote()) && buffering)
    {
        // wait until the buffer has 'prefill' bytes (or the stream gave up, or a song is all in)
        size_t b = pva_net_buffered();
        if (b >= prefill || ((pva_net_stats()->state == PVA_NET_FAILED || pva_net_file_done()) && b))
        {
            buffering = false;
            pva_hal_audio_mute(false);
            status_dirty = true;
            pva_log("stream: playing, buffer %lu KB", (unsigned long)(b / 1024u));
        }
        else if (pva_net_ended())
            track_ended();
    }
    else if (ready && state == PVA_STATE_PLAYING)
    {
        int r = pva_dec_step();
        if (r == 0 && (pva_dec_is_stream() || pva_dec_is_remote()) && pva_net_buffered() < 2048u && !pva_net_ended() && !pva_net_file_done())
        {
            // the buffer ran dry: fill it again (more this time)
            buffering = true;
            pva_hal_audio_mute(true);
            stream_underruns++;
            prefill = (uint32_t)(pva_net_capacity() / 2u);
            if (prefill > 48u * 1024u) prefill = 48u * 1024u;
            status_dirty = true;
            {
                uint32_t have = pva_net_stats()->rate_bps / 100u, need = info.bitrate_kbps * 10u / 8u;
                pva_log("stream: empty, got %lu.%lu KB/s, needs %lu.%lu",
                        (unsigned long)(have / 10u), (unsigned long)(have % 10u), (unsigned long)(need / 10u), (unsigned long)(need % 10u));
            }
        }
        if (r != 0) work = true;
        if (r < 0)
        {
            uint8_t fr = pva_dec_last_fresult();
            if (fr) { play_error = PVA_E_IO; }
            track_ended();
        }
    }

    if (now - last_hb_ms >= HEARTBEAT_MS)
    {
        last_hb_ms = now;
        pva_win[PVA_R_HEARTBEAT] = ++hb;
    }
    pva_viz_poll(state == PVA_STATE_PLAYING && !buffering);
    {
        uint8_t g = pva_art_gen();
        pva_art_poll();                 // a cover in the making: a step
        pva_pics_poll();                // a picture in the making: about 2 ms
        pva_game_poll();                // the game link's requests (the cable)
        if (g != pva_art_gen()) status_dirty = true;
    }
    pva_win[PVA_R_WHERE] = PVA_W_STATUS;
    if (status_dirty || now - last_status_ms >= STATUS_MS)
    {
        last_status_ms = now;
        status_dirty = false;
        publish_status();
    }
    return work;
}
