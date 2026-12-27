// MSX PICOVERSE PROJECT
// pva_game.c - PicoVerse Audio Engine: the game link (engine 0.26).
//
// The PC runs a game in an emulator (PicoAmp for Windows starts openMSX), its
// picture on the PC's screen; the MSX is its keyboard and joysticks. The MSX
// (PicoAmp's Game link page) hands the engine its requests with PVA_C_GAME; the
// engine sends them over the USB cable to PicoAmp for Windows as a request of its
// own, PVA_FN_GAME, next to the ESP requests (the real ESP-01 would not know it:
// the game link needs the cable). One request on the wire at a time: an input
// that comes while one is on its way waits, and only the newest one goes.
//
// Requests (the first byte says what):
//   1 INPUT   11 rows of the keyboard matrix, joystick port A, port B (as the MSX
//             reads them: a 0 bit is pressed)
//   2 LIST    u16 first, u8 count: the games in PicoAmp for Windows' games folder
//   3 START   u16 game: the emulator starts with it
//   4 STOP    the emulator closes
//   5 STATUS  (nothing)
//   6 CONSOLE PicoLink's hello (LINK.ROM): the MSX's ID bytes, flags
//   8 KMENU   PicoAmp's K page (its own menu): the values, one changed, Start, back
//   9 KFILES  the K page's lists (the game, the machine, the drives' files)
// The answer starts with the same byte, then u8 PVA_GS_xxx, the PC's status text
// (0-terminated); LIST's then has u16 games in all, u8 here, their names
// (0-terminated each).
//
// This work is licensed under a "Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International
// License". https://creativecommons.org/licenses/by-nc-sa/4.0/

#include <string.h>
#include "pva_internal.h"

#define G_ANS_MAX   720u
#define G_REQ_MAX   64u
#define G_TIMEOUT   1500u
#define G_IDLE_MS   3000u           // no PVA_C_GAME for this long: the page has gone, the link is let go

typedef struct
{
    pva_esp_slot_t slot;
    uint8_t  ans[G_ANS_MAX];        // the last whole answer
    uint8_t  rx[G_ANS_MAX];         // the one coming in
    uint16_t ans_len, rx_len;
    uint8_t  req[G_REQ_MAX];        // waiting: a request (not an input)
    uint8_t  req_len;
    uint8_t  inp[16];               // waiting: the newest input
    uint8_t  inp_len;
} game_t;

static game_t *G;
static bool g_held, g_busy;
static uint8_t g_gen;
static uint32_t g_last_cmd;
uint32_t pva_game_sent, pva_game_lost;

static void g_data(const uint8_t *p, size_t n)
{
    if (!G) return;
    size_t k = n;
    if (k > (size_t)(G_ANS_MAX - G->rx_len)) k = (size_t)(G_ANS_MAX - G->rx_len);
    memcpy(G->rx + G->rx_len, p, k);
    G->rx_len = (uint16_t)(G->rx_len + k);
}

static bool g_mem(void)
{
    if (G) return true;
    G = pva_net_spare_take(sizeof *G);
    if (!G) { pva_log("game link: no memory"); return false; }
    G->slot.data = g_data;
    pva_esp_register(&G->slot);
    return true;
}

static void g_let_go(void)
{
    if (G && g_busy) pva_esp_clear(&G->slot);
    g_busy = false;
    if (G) G->req_len = G->inp_len = 0;
    if (g_held) { pva_esp_release(); g_held = false; }
}

static void g_send(const uint8_t *p, size_t n)
{
    G->rx_len = 0;
    pva_esp_request(&G->slot, PVA_FN_GAME, p, n, NULL, 0, G_TIMEOUT);
    g_busy = true;
    pva_game_sent++;
}

void pva_game_poll(void)
{
    if (!G || !g_held) return;
    if (!pva_usb_on() || pva_hal_millis() - g_last_cmd >= G_IDLE_MS) { g_let_go(); return; }
    // (the requests on the wire move only when someone turns this: the stream, the folders and
    // the web do it for theirs; the game link for its own, or it waited for a radio stream)
    pva_esp_io();
    if (g_busy)
    {
        if (!pva_esp_finished(&G->slot)) return;
        if (G->slot.rsp_done && G->slot.rc == 0 && G->rx_len)
        {
            memcpy(G->ans, G->rx, G->rx_len);
            G->ans_len = G->rx_len;
            g_gen++;
        }
        else pva_game_lost++;
        pva_esp_clear(&G->slot);
        g_busy = false;
    }
    if (G->req_len) { g_send(G->req, G->req_len); G->req_len = 0; }
    else if (G->inp_len) { g_send(G->inp, G->inp_len); G->inp_len = 0; }
}

// PVA_C_GAME: args u8 length, the request (length 0: only the answer)
int pva_game_cmd(const uint8_t *args)
{
    uint8_t n = args[0];
    const uint8_t *r = args + 1;
    g_last_cmd = pva_hal_millis();
    bool cable = pva_usb_on();
    if (cable && g_mem() && !g_held && pva_esp_acquire()) g_held = true;
    if (n && cable && g_held)
    {
        if (r[0] == PVA_GQ_INPUT)
        {
            if (n > sizeof G->inp) n = sizeof G->inp;
            memcpy(G->inp, r, n);
            G->inp_len = n;
        }
        else
        {
            if (n > G_REQ_MAX) n = G_REQ_MAX;
            memcpy(G->req, r, n);
            G->req_len = n;
        }
        pva_game_poll();            // (off at once when the wire is free)
    }
    pva_reply_byte(cable && g_held ? 1 : 0);
    pva_reply_byte(g_busy || (G && (G->req_len || G->inp_len)) ? 1 : 0);
    pva_reply_byte(g_gen);
    pva_reply_byte(0);
    uint16_t l = G ? G->ans_len : 0;
    pva_reply_byte((uint8_t)l);
    pva_reply_byte((uint8_t)(l >> 8));
    for (uint16_t i = 0; i < l; i++) pva_reply_byte(G->ans[i]);
    return PVA_OK;
}

#ifdef PVA_HOST
// (the host test has no cable unless it brings pva_usb.c)
__attribute__((weak)) bool pva_usb_on(void) { return false; }
#endif
