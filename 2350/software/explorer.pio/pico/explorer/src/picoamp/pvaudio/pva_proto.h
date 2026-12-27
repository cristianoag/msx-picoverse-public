// MSX PICOVERSE PROJECT
// pva_proto.h - PicoVerse Audio Engine (PVA): MSX-visible register window.
//
// The engine is a memory-mapped device in its own cartridge sub-slot. Every
// MSX access to it is a memory cycle, so the Pico holds the Z80 with /WAIT
// until it has answered: no read can ever be missed, unlike an I/O port.
//
// The window is page 1 of the device's (sub-)slot, 4000h-4FFFh. Reads outside
// the window return FFh, writes outside it are ignored. Multi-byte values are
// little endian.
//
//   4000h  16  ID: "PVAUDIO" 00h, api, fw major, fw minor, 0...      (read)
//   4010h   1  CMD_TOKEN   token of the next command                 (read/write)
//   4011h   1  CMD_CODE    writing it posts the command               (write)
//   4012h   1  DONE_TOKEN  token of the last finished command         (read)
//   4013h   1  RESULT      PVA_OK or PVA_E_xxx of that command        (read)
//   4014h   2  REPLY_LEN   bytes in REPLY                             (read)
//   4016h   1  HEARTBEAT   +1 at least every 10 ms while core 1 runs  (read)
//   4017h   1  BUSY        1 while a command executes                 (read)
//   4020h 224  STATUS      live status block, see PVA_ST_xxx          (read)
//   4100h 512  ARGS        command arguments                          (read/write)
//   4400h 2048 REPLY       command reply                              (read)
//
// Command protocol (the MSX never waits in a loop for the engine):
//   1. wait until DONE_TOKEN == the token of the previous command
//   2. write the arguments to ARGS
//   3. write a new token (previous + 1) to CMD_TOKEN, then the code to CMD_CODE
//   4. later (for example on the next timer tick) check DONE_TOKEN == token,
//      then read RESULT, REPLY_LEN and REPLY.
//
// Status block consistency: STATUS+0 is a sequence byte. The engine makes it
// odd before it updates the block and even afterwards. Read it, copy the
// block, read it again; if it changed or is odd, copy again.
//
// This work is licensed under a "Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International
// License". https://creativecommons.org/licenses/by-nc-sa/4.0/

#ifndef PVA_PROTO_H
#define PVA_PROTO_H

#define PVA_API_VERSION     1
#define PVA_FW_MAJOR        0
#define PVA_FW_MINOR        26      // 0.26: the game link (PVA_C_GAME: the MSX as keyboard and joysticks of a game on the PC); 0.25: no halt when a folder on the card grows (big clusters; the turbo R report); 0.24: AAC (.AAC, .M4A, AAC and AAC+ radio); 0.23: PVA_C_APP (PicoTube in the same firmware); 0.22: the USB cable (PicoAmp for Windows as the ESP, the PC's network, its https too); 0.21: Network (PicoAmp for Windows' music and DLNA media servers as folders, their songs with a length and seeking); 0.20: PVA_C_CHARSET (accented letters for the MSX's font); 0.19: Sonos rooms (Internet radio/Sonos: a room as the MSX link's screen and remote); 0.18: the MSX link

#define PVA_WIN_BASE        0x4000u
#define PVA_WIN_SIZE        0x1000u

// window offsets
#define PVA_R_ID            0x000u
#define PVA_R_CMD_TOKEN     0x010u
#define PVA_R_CMD_CODE      0x011u
#define PVA_R_DONE_TOKEN    0x012u
#define PVA_R_RESULT        0x013u
#define PVA_R_REPLY_LEN     0x014u
#define PVA_R_HEARTBEAT     0x016u
#define PVA_R_BUSY          0x017u
// for a stuck or crashed engine (written by core 1 as it goes, read them when
// the heartbeat stops)
#define PVA_R_WHERE         0x018u  // u8  PVA_W_xxx: what core 1 was doing last
#define PVA_R_LAST_CMD      0x019u  // u8  code of the last command it started
#define PVA_R_FAULT         0x01Au  // u8  0, 1 = crash (HardFault), 2 = panic (e.g. out of heap)
#define PVA_R_FAULT_PC      0x01Cu  // u32 program counter of the crash
#define PVA_R_FAULT_TEXT    0xF00u  // char[64] panic message
// visualisation, about 50 updates a second while something plays (see PVA_VIZ_xxx)
#define PVA_R_VIZ           0xC00u
// time of day, place, weather now (see PVA_CK_xxx), engine 0.11
#define PVA_R_CLOCK         0xD00u
#define PVA_CLOCK_SIZE      48u
#define PVA_R_STATUS        0x020u
#define PVA_STATUS_SIZE     224u
#define PVA_R_ARGS          0x100u
#define PVA_ARGS_SIZE       512u
#define PVA_R_REPLY         0x400u
#define PVA_REPLY_SIZE      2048u

// ---------------------------------------------------------------- commands
#define PVA_C_PING          0x01    // reply: version text
#define PVA_C_MOUNT         0x02    // (re)mount the microSD card
#define PVA_C_LOG           0x03    // reply: engine log text (oldest first)
#define PVA_C_DIAG          0x04    // reply: diagnostics text
#define PVA_C_DIR_OPEN      0x10    // args: path (0-terminated, "/" = root, "" = reopen the
                                    // current folder); reply: u16 count, path (0-terminated)
#define PVA_C_DIR_READ      0x11    // args: u16 first, u8 max[, u8 A5h]; reply: entries (PVA_DE_xxx). With
                                    // A5h a station's (URL's) size, its bitrate, has PVA_DR_TLS for https
#define PVA_DR_FLAGS        0xA5
#define PVA_DR_TLS          0x80000000u
#define PVA_C_DIR_ENTER     0x12    // args: u16 index of a folder or ".." entry; reply as DIR_OPEN
#define PVA_C_ENTRY_INFO    0x13    // args: u16 index of a station (0xFFFF = the stream that plays);
                                    // reply: address (0-terminated), name (0-terminated)
#define PVA_C_DIR_SEARCH    0x14    // args: text (0-terminated, up to 60): Radio Browser stations whose
                                    // name has it (any case), as Internet radio/Search/<text>; answers
                                    // PVA_E_BUSY and opens by itself as DIR_ENTER does (DIR_STATE)
#define PVA_C_FAV_ADD       0x15    // args: u16 entry of the open list (0xFFFF = the stream that plays):
                                    // the station goes into RADIOFAV.M3U; reply: its name. Only where no
                                    // one else writes the card (PicoAmp ROM): else PVA_E_RDONLY
#define PVA_C_FAV_DEL       0x16    // args: u16 entry of Internet radio/Favourites: it leaves the file,
                                    // the folder is read again (PVA_E_RDONLY as FAV_ADD)
// settings: PICOAMP.INI in the root of the card (engine 0.11)
#define PVA_C_CFG_LOAD      0x17    // read the file (none: empty); the clock starts (PVA_R_CLOCK)
#define PVA_C_CFG_GET       0x18    // args: "section.key" (0-terminated); reply: the value (0-terminated),
                                    // PVA_E_NOTFOUND when it is not set
#define PVA_C_CFG_SET       0x19    // args: "section.key" 0, value 0; PVA_E_FULL when the text would
                                    // pass PVA_CFG_MAX (1000) bytes. In memory until CFG_SAVE
#define PVA_C_CFG_SAVE      0x1A    // write the file. Only where no one else writes the card (PicoAmp
                                    // ROM): else PVA_E_RDONLY (the MSX writes CFG_TEXT through MSX-DOS)
#define PVA_C_CFG_TEXT      0x1B    // reply: the text of the file
#define PVA_C_PLAY_INDEX    0x20    // args: u16 index in the open folder
#define PVA_C_PLAY_PATH     0x21    // args: path
#define PVA_C_PAUSE         0x22    // toggle pause
#define PVA_C_STOP          0x23
#define PVA_C_NEXT          0x24
#define PVA_C_PREV          0x25
#define PVA_C_SEEK          0x26    // args: u16 seconds
#define PVA_C_VOLUME        0x27    // args: u8 0..100
#define PVA_C_MODE          0x28    // args: u8 PVA_MODE_xxx bits
#define PVA_C_EQ            0x2A    // args: 5 x s8 band gains in dB (-12..+12): 60 Hz, 250 Hz,
                                    // 1 kHz, 4 kHz, 12 kHz
#define PVA_C_BALANCE       0x2B    // args: u8 0 (left only) .. 50 (centre) .. 100 (right only)
#define PVA_C_PLAY_URL      0x29    // args: URL (http:// or https://, 0-terminated), then an
                                    // optional station name (0-terminated); MP3 streams
// time, place, weather now (engine 0.11; the clock block PVA_R_CLOCK)
#define PVA_C_CLOCK_INFO    0x30    // reply: place, zone (e.g. Europe/Amsterdam), abbreviation (CET),
                                    // each 0-terminated
#define PVA_C_LOC_IP        0x31    // the place of the internet connection (location.mode=ip)
#define PVA_C_LOC_SEARCH    0x32    // args: text: places of that name; PVA_CK_LOC_STATE goes LOADING,
                                    // then DONE (PVA_CK_LOC_COUNT found) or FAILED
#define PVA_C_LOC_LIST      0x33    // reply: u8 count, the places' names (0-terminated each)
#define PVA_C_LOC_PICK      0x34    // args: u8 index in the list: it becomes location.mode=place
// engine 0.12
#define PVA_C_WX_GET        0x35    // reply: the weather now and the next days (PVA_WX_xxx); PVA_E_STATE: none yet
#define PVA_C_SLEEP         0x36    // args: u16 minutes (0 = off): then the music fades out and stops
#define PVA_C_ALARM         0x37    // args: u8 PVA_AL_ON / PVA_AL_WEEKDAYS, u8 hour, u8 minute. Switched on, it
                                    // plays what plays now (or what it played last), fading in; kept in the
                                    // settings ([alarm]). PVA_E_STATE: nothing to play
// the news reader: the favourite feeds ([news] feeds=code,... in PICOAMP.INI), the catalogue, the stories
#define PVA_C_NEWS_FEEDS    0x38    // reply: u8 count, the favourites' names (0-terminated each)
#define PVA_C_NEWS_FETCH    0x39    // args: u8 favourite: PVA_CK_NEWS_STATE goes LOADING, then DONE (COUNT stories)
#define PVA_C_NEWS_LIST     0x3A    // args: u8 first, u8 count, u8 width: reply per story: its time ("20:15"
                                    // today, else "29 Oct") and its title cut to width (0-terminated each)
#define PVA_C_NEWS_ITEM     0x3B    // args: u8 story: reply: the date ("Thu 29 Oct 2026 21:15"), the site,
                                    // (0-terminated each), u8 1 = the feed has the whole text
#define PVA_C_NEWS_TOPICS   0x3C    // reply: u8 count, the catalogue's topics' names
#define PVA_C_NEWS_CAT      0x3D    // args: u8 topic: reply: u8 count, the feeds' names, each after '*'
                                    // (a favourite) or ' '
#define PVA_C_NEWS_ADD      0x3E    // args: u8 topic, u8 feed: a favourite at the end. PVA_E_EXISTS, PVA_E_FULL
#define PVA_C_NEWS_DEL      0x3F    // args: u8 favourite
#define PVA_C_NEWS_MOVE     0x40    // args: u8 favourite, u8 0 = up / 1 = down
#define PVA_C_NEWS_FULL     0x41    // args: u8 story: the full article is fetched (PVA_CK_ART_xxx); from the
                                    // feed when it has it, else the page at the story's link
#define PVA_C_NEWS_TEXT     0x42    // args: u8 story, u8 what (0 summary, 1 the full article as far as it
                                    // is in, else the summary, 2 the title), u16 first line, u8 count,
                                    // u8 width: reply: u16 lines in all, u8 PVA_TXF_xxx, the lines
                                    // (0-terminated each; an empty one between paragraphs)
#define PVA_C_NEWS_INFO     0x43    // reply: lines (0-terminated each): the news' memory and state, then the
                                    // engine's newest log lines (for finding out why a feed does not come)
#define PVA_C_NEWS_SORT     0x44    // args: u8 0 the feed's order, 1 newest first, 2 the other one, FFh ask:
                                    // reply: u8 the order now (kept in [news] sort=feed|date; the stories
                                    // shown are sorted again at once)
#define PVA_C_MUTE          0x45    // args: u8 0 sound on, 1 muted, 2 the other one: reply: u8 muted now. The
                                    // volume stays as it is (PVA_F_MUTED in the status)
// the market monitor (engine 0.13): regions, their lists of instruments, My list ([markets] list=SYM,SYM in
// PICOAMP.INI); the prices come in while a list is open (PVA_CK_MKT_xxx)
#define PVA_C_MKT_LISTS     0x46    // reply: u8 region, u8 regions, u8 lists, u8 the open list (FFh: none), the
                                    // region's name, the lists' names (0-terminated each)
#define PVA_C_MKT_REGION    0x47    // args: u8 region (FEh the next one, FFh ask): reply: u8 region, its name
                                    // (kept in [markets] region=europe|americas|asia; an open list closes)
#define PVA_C_MKT_OPEN      0x48    // args: u8 list (FFh: none, the updates stop): reply: u8 rows. Its prices are
                                    // fetched, and again every minute; the open list once more: now
#define PVA_C_MKT_ROWS      0x49    // args: u8 first, u8 count (40 at most): reply: u8 rows in all, u8 rows here, then per row
                                    // u8 '+' up / '-' down / ' ' unchanged / '?' no price, and 39 characters
                                    // (0-terminated): name 14, price 10, change 8, percent 7
#define PVA_C_MKT_INFO      0x4A    // reply: u8 PVA_MKT_xxx, u8 rows, u16 seconds since the last update (FFFFh:
                                    // none yet), the list's name, the region's, the time of the update ("12:53")
#define PVA_C_MKT_CHART     0x4B    // args: u8 row: the day's course of that instrument is fetched (PVA_CK_MKT_CHART)
                                    // (MKT_CHART: a second argument, u8 range, PVA_MKT_RANGES; after CHART_GET's columns:
                                    // u8 n and n times a level and a text, the price scale; u8 n and n times a column and a
                                    // text, the time scale. Range 0 is the day by its time, the others point after point)
#define PVA_C_MKT_CHART_GET 0x4C    // args: u8 columns (8-240), u8 levels (8-120): reply: u8 columns, u8 the level of the previous
                                    // close (0: unknown), the name, the price, the change, the day's high, its low,
                                    // the previous close (0-terminated each), then per column u8: 0 nothing yet,
                                    // else its level 1..levels, +80h below the previous close
#define PVA_C_MKT_MEMBERS   0x4D    // args: u8 row of the open list: an index: the list of its members opens in its
                                    // place (reply: u8 rows; PVA_E_NOTFOUND: the catalogue has none for it). MKT_OPEN
                                    // of the list brings it back
#define PVA_C_MKT_NEWS      0x4E    // args: u8 row: that instrument's headlines are fetched, as the news reader's feed
                                    // PVA_NEWS_EXT (PVA_CK_NEWS_xxx, NEWS_LIST and the other NEWS commands)
#define PVA_C_MKT_SORT      0x4F    // args: u8 order: 0 as the list has them, 1 by percent the risers first, 2 the fallers
                                    // first, FFh ask; reply: u8 order. The rows of ROWS, CHART, MEMBERS and NEWS are in that
                                    // order (again after every update)
#define PVA_C_MKT_TAPE      0x50    // the region's market headlines as a tape: reply: 80 characters from where the tape
                                    // is, which goes one on with every call (an empty text: no headlines yet). They are
                                    // fetched while a list is open, every 15 minutes
// covers (engine 0.14): a track's picture as SCREEN 4 cells, 10 x 10 (80 x 80 pixels), see pva_cover.h
#define PVA_C_COVER_SETUP   0x51    // args: the player's palette (16 x 0RRR0BBB, 00000GGG), u16 the entries the cover may
                                    // set (bit n: entry n). The covers are made only after this
#define PVA_C_PIC_DIR       0x53    // args: a folder (NUL-terminated): its folders and JPEGs, sorted, are listed (engine 0.17);
                                    // the pictures' memory is the covers' until PIC_CLOSE. reply: u16 entries, u16 of them folders
                                    // (they come first). E_FULL: no memory
#define PVA_C_PIC_NAMES     0x54    // args: u16 first, u8 count, u8 width (0: all): reply: per entry 'D' (folder) or 'J'
                                    // (picture), its name (cut to width), NUL
#define PVA_C_PIC_SHOW      0x55    // args: u16 entry (a picture): it is made for SCREEN 8 (256 x 192, GGGRRRBB), in steps
#define PVA_C_PIC_GET       0x56    // args: u8 rows at most (0: 7). reply: u8 0 nothing / 1 making / 2 made (these rows the last) / 3 failed, u8 PVA_PIC_E_xxx,
                                    // u8 the first row here, u8 rows here (0-7), then the rows (256 bytes each)
#define PVA_C_PIC_CLOSE     0x57    // the pictures' memory back to the covers
#define PVA_C_PIC_COVER     0x58    // args: u8 1 = again. The cover that shows, made for SCREEN 8 as PIC_SHOW (its rows: PIC_GET; then PIC_CLOSE).
                                    // reply: u8 0 it is being made, 1 it is the one made last, 2 there is none
#define PVA_C_CHARSET       0x5A    // args: u8 0 plain ASCII (the start; accents dropped), 1 the MSX's international
                                    // character set: é ü ñ Ä Ö ... as the MSX's codes 128-191 (CP437's up to 175,
                                    // then Ã ã Õ õ at 176, 177, 180, 181), in the status, the lists and every
                                    // text reply; the rest still plain letters (engine 0.20)
#define PVA_C_APP           0x5B    // args: u8 1 = PicoTube. The firmware holds PicoTube too (one .uf2 for both):
                                    // the music stops, and some 300 ms after the reply the cartridge starts again as
                                    // PicoTube. The MSX goes to RAM at once and waits about 2 s, then resets (jp 0).
                                    // PVA_E_STATE: no PicoTube in this firmware (engine 0.23)
#define PVA_C_GAME          0x5C    // the game link (engine 0.26): a game runs on the PC (PicoAmp for Windows starts openMSX), the
                                    // MSX is its keyboard and joysticks; over the USB cable only. args: u8 length (0: only the
                                    // answer), the request: u8 PVA_GQ_xxx and its bytes. reply: u8 1 the cable and PicoAmp for
                                    // Windows are there (0 not), u8 1 a request is on its way, u8 gen (+1 with every answer),
                                    // u8 0, u16 length, the last answer: u8 the request's PVA_GQ_xxx, u8 PVA_GS_xxx, the PC's
                                    // status text (0-terminated); LIST's then u16 games in all, u8 here, the names (0-terminated)
#define PVA_GQ_INPUT        1       // 11 keyboard matrix rows, joystick port A, port B (a 0 bit is pressed)
#define PVA_GQ_LIST         2       // u16 first, u8 count (at most 16)
#define PVA_GQ_START        3       // u16 game
#define PVA_GQ_STOP         4
#define PVA_GQ_STATUS       5
#define PVA_GQ_CONSOLE      6       // PicoLink's hello: the MSX's ID bytes (002Bh-002Dh), u8 flags (bit 0: it just started)
#define PVA_GQ_KMENU        8       // PicoAmp's K page, its own menu: the ID bytes, u8 act, u8 item, u8 arg (picoamp/gamelink.asm)
#define PVA_GQ_KFILES       9       // the K page's lists: u8 act, u8 item, u16 index
#define PVA_GS_IDLE         0       // no game runs
#define PVA_GS_RUNNING      1       // the emulator runs the game
#define PVA_GS_NOEMU        2       // PicoAmp for Windows has no emulator set (or it would not start)
#define PVA_GS_NOGAMES      3       // no games folder, or no games in it
#define PVA_C_LYRICS        0x59    // args: u16 first row, u8 rows (20 at most; 0: only the head). The words of what the PC
                                    // plays (the MSX link's screen, engine 0.18; the PC wraps them to 40 characters):
                                    // reply: u8 PVA_LY_xxx, u8 gen (+1 when they change), u16 rows, u16 the row of now
                                    // (the first row of the line sung now; not synced: where the song is; FFFFh none),
                                    // u8 rows of the line sung now (0: none lit), u8 0, then per row u8 length, its text
                                    // (in the MSX's character set)
#define PVA_LY_NONE          0      // nothing plays from the PC
#define PVA_LY_LOOKING       1
#define PVA_LY_SYNCED        2
#define PVA_LY_PLAIN         3
#define PVA_LY_INSTRUMENTAL  4
#define PVA_LY_NOT_FOUND     5
#define PVA_PIC_E_OPEN       1
#define PVA_PIC_E_FORMAT     2      // not a JPEG it reads (or broken)
#define PVA_PIC_E_PROGRESSIVE 3     // a progressive JPEG (TJpgDec reads baseline ones)
#define PVA_PIC_E_SIZE       4
#define PVA_C_COVER_GET     0x52    // reply: the cover's palette (32 bytes: the player's, its free entries the cover's), 800
                                    // pattern bytes (the cells row by row, 8 each, bit 7 the left pixel), 800 colour bytes
                                    // (first << 4 | second). PVA_E_BUSY: still in the making, PVA_E_NOTFOUND: none
#define PVA_COVER_BYTES     1632
// (engine 0.15: a station's logo too; 0.16: online covers for songs and files, default pictures)
#define PVA_COVER_NONE      0       // PVA_ST_COVER_STATE
#define PVA_COVER_MAKING    1
#define PVA_COVER_READY     2
#define PVA_MKT_RANGES      8       // MKT_CHART's ranges: 0 1D, 1 5D, 2 1M, 3 6M, 4 YTD, 5 1Y, 6 5Y, 7 all
#define PVA_MKT_NOW         0xFD    // MKT_OPEN: what is open (a list or an index's members) once more, now
#define PVA_NEWS_EXT        0xFE    // the news' feed number of a feed that is not one of My feeds
#define PVA_MKT_ROWS        100     // instruments in a list at most
#define PVA_MKT_IDLE        0
#define PVA_MKT_LOADING     1
#define PVA_MKT_DONE        2
#define PVA_MKT_FAILED      3
#define PVA_TXF_LOADING     0x01    // the article is still coming in
#define PVA_TXF_ARTICLE     0x02    // these are the article's lines (else the summary's)
#define PVA_TXF_FAILED      0x04    // there is no article (the summary instead)
#define PVA_TXF_PART        0x08    // only a part: the radio needed its TLS connection back (FULL again: all)

// results
#define PVA_OK              0x00
#define PVA_E_UNKNOWN       0x01    // unknown command
#define PVA_E_ARGS          0x02    // bad arguments
#define PVA_E_NOCARD        0x03    // microSD not mounted
#define PVA_E_NOTFOUND      0x04    // path or file not found
#define PVA_E_FORMAT        0x05    // not a playable file
#define PVA_E_IO            0x06    // read error (see PVA_ST_FRESULT)
#define PVA_E_RANGE         0x07    // index out of range
#define PVA_E_STATE         0x08    // not possible in this state
#define PVA_E_NET           0x09    // network failure (see PVA_ST_NET_ERR)
#define PVA_E_NOWIFI        0x0A    // no ESP WiFi link in this firmware (-w), or no memory for streams
#define PVA_E_EXISTS        0x0C    // FAV_ADD: already a favourite
#define PVA_E_RDONLY        0x0D    // FAV_ADD/DEL: the card is Nextor's to write (MSX-DOS writes the file)
#define PVA_E_FULL          0x0E    // FAV_ADD: RADIOFAV.M3U would pass 4 KB
#define PVA_E_BUSY          0x0B    // DIR_ENTER: the list is being fetched; it opens by itself when
                                    // PVA_ST_DIR_STATE turns READY (then DIR_GEN changes)

// directory entry in a DIR_READ reply: u8 type, u32 size, u8 len, name[len]
#define PVA_DE_DIR          1
#define PVA_DE_MP3          2
#define PVA_DE_WAV          3
#define PVA_DE_M3U          4
#define PVA_DE_PARENT       5       // ".." (not in the root)
#define PVA_DE_URL          6       // stream (PVA_ST_FORMAT while a stream plays)
#define PVA_NAME_MAX        63      // longest name in a reply (longer ones are cut)

// play modes
#define PVA_MODE_REPEAT_ALL 0x01
#define PVA_MODE_SHUFFLE    0x02
#define PVA_MODE_REPEAT_ONE 0x04

// ------------------------------------------------------------ status block
#define PVA_ST_SEQ          0       // u8  odd while the engine updates the block
#define PVA_ST_STATE        1       // u8  PVA_STATE_xxx
#define PVA_ST_FLAGS        2       // u8  PVA_F_xxx
#define PVA_ST_VOLUME       3       // u8  0..100
#define PVA_ST_ELAPSED      4       // u16 seconds
#define PVA_ST_TOTAL        6       // u16 seconds, 0 = unknown
#define PVA_ST_BITRATE      8       // u16 kbit/s
#define PVA_ST_RATE         10      // u16 sample rate / 10
#define PVA_ST_CHANNELS     12      // u8
#define PVA_ST_ERROR        13      // u8  last PVA_E_xxx of playback
#define PVA_ST_FRESULT      14      // u8  last FatFS FRESULT that failed
#define PVA_ST_TRACK_ID     15      // u16 +1 for every new track
#define PVA_ST_VU_L         17      // u8  0..15
#define PVA_ST_VU_R         18      // u8  0..15
#define PVA_ST_PL_POS       19      // u16 position in the play list (0-based)
#define PVA_ST_PL_COUNT     21      // u16 tracks in the play list
#define PVA_ST_MODE         23      // u8  PVA_MODE_xxx
#define PVA_ST_UNDERRUNS    24      // u16 audio buffer underruns
#define PVA_ST_MOUNT_FR     26      // u8  FRESULT of the last mount
#define PVA_ST_DIR_GEN      27      // u8  +1 for every DIR_OPEN
#define PVA_ST_UPTIME       28      // u16 seconds since power on
#define PVA_ST_LOG_COUNT    30      // u16 log lines written
#define PVA_ST_TITLE        32      // char[48] title (tag or file name), 0-terminated
#define PVA_ST_ARTIST       80      // char[40]
#define PVA_ST_ALBUM        120     // char[40]
#define PVA_ST_TITLE_LEN    48
#define PVA_ST_ARTIST_LEN   40
#define PVA_ST_ALBUM_LEN    40
#define PVA_ST_FORMAT       160     // u8  PVA_DE_MP3 / PVA_DE_WAV of the track
#define PVA_ST_PL_KIND      161     // u8  0 = folder, 1 = M3U play list, 2 = URL, 3 = a folder of Network (its songs)
// streams (all 0 when no stream plays)
#define PVA_ST_NET_STATE    162     // u8  PVA_NET_xxx
#define PVA_ST_BUF_PCT      163     // u8  stream buffer fill, 0..100
#define PVA_ST_NET_RATE     164     // u16 received bytes per second / 100 (0.1 KB/s)
#define PVA_ST_RECONNECTS   166     // u16
#define PVA_ST_NET_ERR      168     // u8  PVA_NERR_xxx of the last failure
#define PVA_ST_HTTP         169     // u16 last HTTP status
#define PVA_ST_BUF_KB       171     // u16 buffer size in KB
// for a player that redraws only what changed
#define PVA_ST_DISP_GEN     173     // u8  +1 whenever something a player shows changed (not VU,
                                    //     uptime or log count; the buffer and rate below are coarse)
#define PVA_ST_DISP_BUF     174     // u8  buffer fill in steps of 10 %, with a dead band
#define PVA_ST_DISP_RATE    175     // u16 receive rate (0.1 KB/s), sampled every 5 s
// the internet radio directory (virtual folders under "[Internet radio]")
#define PVA_ST_DIR_STATE    177     // u8  PVA_DIRS_xxx of the last list fetched
#define PVA_ST_DIR_ERR      178     // u8  PVA_NERR_xxx when it failed
#define PVA_ST_EQ           179     // s8[5] equalizer band gains in dB
#define PVA_ST_BALANCE      184     // u8  0..100, 50 = centre
#define PVA_ST_COVER_GEN    185     // u8  +1 when the cover changes (engine 0.14)
#define PVA_ST_COVER_STATE  186     // u8  PVA_COVER_xxx
#define PVA_ST_PIC_SAVER    187     // u8  the screensaver after this many minutes ([pictures] saver; 0 off; engine 0.17)
#define PVA_ST_FMT_TEXT     188     // char[22] the MSX link's screen mode: the PC's format line ("SPOTIFY 48.0KHZ"), else ""
#define PVA_ST_FMT_TEXT_LEN 22
#define PVA_ST_LINK         210     // u8  the MSX link plays: 1 the PC's sound, 2 its screen (0 not); the EQ and balance are the PC's then
#define PVA_EQ_BANDS        5
#define PVA_EQ_MAX_DB       12

#define PVA_W_LOOP          1       // main loop
#define PVA_W_COMMAND       2
#define PVA_W_STREAM        3       // network stream
#define PVA_W_RADIO         4       // station directory
#define PVA_W_DECODE        5
#define PVA_W_STATUS        6
#define PVA_W_CARD          7       // microSD for Nextor

// PVA_R_VIZ block: offsets
#define PVA_VIZ_SEQ         0x00    // u8  odd while it is updated, +2 per update
#define PVA_VIZ_COUNT       0x01    // u8  bands (PVA_VIZ_BANDS)
#define PVA_VIZ_TOP         0x02    // u8  highest level (PVA_VIZ_MAX)
#define PVA_VIZ_LEVEL       0x04    // u8[24] band levels, 60 Hz .. 16 kHz on a log scale, 2 dB a step
#define PVA_VIZ_PEAK        0x20    // u8[24] peaks (held a moment, then falling)
#define PVA_VIZ_VU          0x40    // u8[2] left, right peak level 0..31 (2 dB a step)
#define PVA_VIZ_SCOPE       0x48    // s8[64] the newest samples (mono, every 4th)
#define PVA_VIZ_FREQ        0x90    // u16[24] centre frequency of each band in Hz (for labels)
#define PVA_VIZ_BANDS       24
#define PVA_VIZ_MAX         31
#define PVA_VIZ_WAVE        64

// PVA_R_CLOCK block: offsets. Local time of the place (UTC when the zone is not known yet)
#define PVA_CK_SEQ          0       // u8  odd while it is updated
#define PVA_CK_FLAGS        1       // u8  PVA_CKF_xxx
#define PVA_CK_SEC          2       // u8  0..59
#define PVA_CK_MIN          3
#define PVA_CK_HOUR         4       // u8  0..23
#define PVA_CK_WDAY         5       // u8  0 = Monday .. 6 = Sunday
#define PVA_CK_DAY          6       // u8  1..31
#define PVA_CK_MONTH        7       // u8  1..12
#define PVA_CK_YEAR         8       // u16
#define PVA_CK_OFFSET       10      // s16 minutes east of UTC (with summer time)
#define PVA_CK_LOC_STATE    12      // u8  PVA_LOCS_xxx of LOC_SEARCH
#define PVA_CK_LOC_COUNT    13      // u8  places found
#define PVA_CK_GEN          14      // u8  +1 when the place, zone or weather changed (CLOCK_INFO again)
#define PVA_CK_WCODE        15      // u8  WMO weather code now (0 clear .. 99 thunderstorm)
#define PVA_CK_TEMP         16      // s16 temperature now, 0.1 degrees C
#define PVA_CK_ABBR         18      // char[8] zone abbreviation (CET, CEST, GMT+1 ...)
#define PVA_CK_SYNCS        26      // u8  +1 for every time the clock was set
#define PVA_CK_ERR          27      // u8  PVA_NERR_xxx of the last failed request
// engine 0.12
#define PVA_CK_EXTRA        28      // (the engine's part:)
#define PVA_CK_SLEEP        28      // u8  minutes the sleep timer has left (0 = off)
#define PVA_CK_ALARM        29      // u8  PVA_AL_xxx
#define PVA_CK_AL_HOUR      30      // u8  the alarm's time
#define PVA_CK_AL_MIN       31
#define PVA_CK_NEWS_STATE   32      // u8  PVA_NEWS_xxx of the feed asked for last
#define PVA_CK_NEWS_COUNT   33      // u8  its stories
#define PVA_CK_NEWS_FEED    34      // u8  which feed
#define PVA_CK_NEWS_ERR     35      // u8  PVA_NERR_xxx when it failed
#define PVA_CK_ART_STATE    36      // u8  PVA_ART_xxx of the full article
#define PVA_CK_ART_STORY    37      // u8  its story
#define PVA_CK_ART_LEN      38      // u16 bytes of its text so far
#define PVA_CK_ART_KB       40      // u16 KB read from the web for it
#define PVA_CK_ART_PCT      42      // u8  % of the page read (FF: its size is not known)
#define PVA_CK_ART_WAIT     43      // u8  1: between two pieces, the radio fills its buffer; 2: the reading waits
                                    // for the radio (0: reading)
#define PVA_CK_MKT_STATE    44      // u8  PVA_MKT_xxx of the open list (engine 0.13)
#define PVA_CK_MKT_GEN      45      // u8  +1 when its prices changed (MKT_ROWS again)
#define PVA_CK_MKT_CHART    46      // u8  PVA_MKT_xxx of the chart asked for
#define PVA_CK_MKT_ERR      47      // u8  PVA_NERR_xxx of the last failed update
#define PVA_ART_IDLE        0
#define PVA_ART_LOADING     1
#define PVA_ART_DONE        2
#define PVA_ART_FAILED      3
#define PVA_AL_ON           0x01
#define PVA_AL_RINGING      0x02    // it went off (until a command stops or changes the music)
#define PVA_AL_WEEKDAYS     0x04    // Monday to Friday only
#define PVA_NEWS_IDLE       0
#define PVA_NEWS_LOADING    1
#define PVA_NEWS_DONE       2
#define PVA_NEWS_FAILED     3
#define PVA_NEWS_NOMEM      4
#define PVA_CKF_TIME        0x01    // the time is known (from the internet)
#define PVA_CKF_ZONE        0x02    // the zone is known (else the time is UTC)
#define PVA_CKF_WEATHER     0x04    // temperature and weather code are valid
#define PVA_CKF_BUSY        0x08    // a request runs
#define PVA_CKF_FAILED      0x10    // the last request failed (PVA_CK_ERR)
// WX_GET reply
#define PVA_WX_NDAYS        0       // u8  days that follow (today first)
#define PVA_WX_IS_DAY       1       // u8  1 = daylight now
#define PVA_WX_TEMP         2       // s16 0.1 C now
#define PVA_WX_FEEL         4       // s16 0.1 C, as it feels
#define PVA_WX_HUM          6       // u8  % humidity
#define PVA_WX_CODE         7       // u8  WMO code now
#define PVA_WX_WIND         8       // u8  km/h
#define PVA_WX_DAY0         10      // then per day:
#define PVA_WX_DAYSIZE      9
#define PVA_WXD_WDAY        0       // u8  0 = Monday
#define PVA_WXD_MDAY        1       // u8  day of the month
#define PVA_WXD_CODE        2       // u8  WMO code
#define PVA_WXD_PP          3       // u8  % chance of rain (FFh: unknown)
#define PVA_WXD_WIND        4       // u8  km/h, the most
#define PVA_WXD_TMAX        5       // s16 0.1 C
#define PVA_WXD_TMIN        7       // s16 0.1 C
#define PVA_LOCS_IDLE       0
#define PVA_LOCS_LOADING    1
#define PVA_LOCS_DONE       2
#define PVA_LOCS_FAILED     3

#define PVA_STATE_STOPPED   0
#define PVA_STATE_PLAYING   1
#define PVA_STATE_PAUSED    2
#define PVA_STATE_LOADING   3

#define PVA_F_MOUNTED       0x01
#define PVA_F_TAGS          0x02    // title/artist come from a tag
#define PVA_F_SEEKABLE      0x04
#define PVA_F_DIR_OPEN      0x08
#define PVA_F_STREAM        0x10    // a stream plays (title = stream title, album = station)
#define PVA_F_BUFFERING     0x20    // the stream is filling its buffer (no audio yet)
#define PVA_F_TLS           0x40    // the stream comes over https
#define PVA_F_MUTED         0x80    // the sound is muted (PVA_CMD_MUTE)

#define PVA_NET_IDLE        0
#define PVA_NET_LOOKUP      1       // DNS
#define PVA_NET_CONNECT     2       // TCP / TLS open
#define PVA_NET_REQUEST     3       // HTTP request and headers
#define PVA_NET_STREAM      4       // receiving audio
#define PVA_NET_RETRY       5       // waiting before a reconnect
#define PVA_NET_FAILED      6

#define PVA_NERR_NONE       0
#define PVA_NERR_NOWIFI     1       // no ESP or not connected to an access point
#define PVA_NERR_DNS        2
#define PVA_NERR_CONNECT    3       // TCP/TLS open refused
#define PVA_NERR_HTTP       4       // HTTP status not 200 (see PVA_ST_HTTP)
#define PVA_NERR_FORMAT     5       // not MP3 (AAC, Ogg, HLS ...)
#define PVA_NERR_TIMEOUT    6       // the ESP or the server stopped answering
#define PVA_NERR_CLOSED     7       // the server closed the stream
#define PVA_NERR_URL        8       // bad URL, too many redirects

#define PVA_DIRS_IDLE       0
#define PVA_DIRS_LOADING    1
#define PVA_DIRS_DONE       2
#define PVA_DIRS_FAILED     3

#endif
