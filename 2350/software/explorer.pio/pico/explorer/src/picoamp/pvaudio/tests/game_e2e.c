// The game link end to end: the engine's PVA_C_GAME (pva_game.c) over pva_esp.c and
// pva_usb.c, on a pseudo terminal to PicoAmp for Windows' test build (vesp.c, gamelink.c),
// which runs the game in the blueMSX core (its picoamp.ini: game_core). As the MSX's Game
// link page does: the list, a game started, keys and the joystick, all let go, stop.
//   game_e2e PICOAMP_TEST_BIN CONFIG_DIR
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <time.h>
#include <signal.h>
#include <sys/wait.h>
#include "pva_internal.h"

static int m = -1;
static pid_t pa;

uint32_t pva_hal_millis(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
}
void pva_log(const char *fmt, ...) { (void)fmt; }

// the cable: the pty
void pva_usb_hal_poll(void) { }
bool pva_usb_hal_connected(void) { return m >= 0; }
size_t pva_usb_hal_write(const uint8_t *p, size_t n) { ssize_t k = write(m, p, n); return k > 0 ? (size_t)k : 0; }
size_t pva_usb_hal_read(uint8_t *p, size_t n) { ssize_t k = read(m, p, n); return k > 0 ? (size_t)k : 0; }
bool pva_hal_net_present(void) { return pva_usb_on(); }
bool pva_hal_net_open(void) { return pva_usb_on(); }
void pva_hal_net_close(void) { }
size_t pva_hal_net_write(const uint8_t *p, size_t n) { return pva_usb_on() ? pva_usb_hal_write(p, n) : 0; }
size_t pva_hal_net_read(uint8_t *p, size_t n) { return pva_usb_on() ? pva_usb_hal_read(p, n) : 0; }

// what pva_game.c takes from the engine
void *pva_net_spare_take(size_t n) { return calloc(1, n); }
static uint8_t reply[2048];
static size_t rlen;
void pva_reply_byte(uint8_t b) { if (rlen < sizeof reply) reply[rlen++] = b; }

static int fails;
static void check(bool ok, const char *what) { printf("  %s: %s\n", ok ? "ok" : "FAIL", what); if (!ok) fails++; }

static void run_ms(uint32_t ms)
{
    uint32_t t0 = pva_hal_millis();
    while (pva_hal_millis() - t0 < ms) { pva_usb_poll(pva_hal_millis()); pva_game_poll(); usleep(300); }   // (as the engine's loop: pva_game_poll turns the ESP requests itself)
}

// PVA_C_GAME with a request (n 0: only the answer); then until a new answer is there
static uint8_t args[64];
static bool game(const uint8_t *r, uint8_t n)
{
    uint8_t gen = rlen > 2 ? reply[2] : 0xFF;
    args[0] = n;
    memcpy(args + 1, r, n);
    rlen = 0;
    pva_game_cmd(args);
    if (!n) return true;
    uint32_t t0 = pva_hal_millis();
    while (pva_hal_millis() - t0 < 4000)
    {
        run_ms(5);
        uint8_t z = 0;
        args[0] = 0;
        (void)z;
        rlen = 0;
        pva_game_cmd(args);
        if (reply[0] && reply[2] != gen && !reply[1]) return true;
    }
    return false;
}
static const char *pc_line(void) { return (const char *)reply + 8; }

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "game_e2e PICOAMP_TEST CONFIG\n"); return 2; }
    m = posix_openpt(O_RDWR | O_NOCTTY);
    grantpt(m); unlockpt(m);
    struct termios t;
    if (!tcgetattr(m, &t)) { cfmakeraw(&t); tcsetattr(m, TCSANOW, &t); }
    fcntl(m, F_SETFL, fcntl(m, F_GETFL) | O_NONBLOCK);
    const char *sl = ptsname(m);
    int s = open(sl, O_RDWR | O_NOCTTY);
    if (s >= 0 && !tcgetattr(s, &t)) { cfmakeraw(&t); tcsetattr(s, TCSANOW, &t); }
    pa = fork();
    if (pa == 0)
    {
        setenv("PICOAMP_USB", sl, 1);
        setenv("PICOAMP_CONFIG", argv[2], 1);
        setenv("PICOAMP_GAME_NOAUDIO", "1", 1);
        int f = open("game_e2e_picoamp.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f >= 0) { dup2(f, 1); dup2(f, 2); }
        execl(argv[1], argv[1], "usb on; wait 60000", (char *)NULL);
        _exit(127);
    }
    if (s >= 0) close(s);

    rlen = 0;
    pva_game_cmd((const uint8_t *)"\0");
    check(reply[0] == 0, "no cable yet: the reply says so");
    uint32_t t0 = pva_hal_millis();
    while (!pva_usb_on() && pva_hal_millis() - t0 < 15000) { pva_usb_poll(pva_hal_millis()); usleep(1000); }
    check(pva_usb_on(), "PicoAmp answered the hello: the cable");

    uint8_t q[16] = { PVA_GQ_LIST, 0, 0, 16 };
    check(game(q, 4), "LIST answered");
    check(reply[0] == 1 && reply[6] == PVA_GQ_LIST && reply[7] == PVA_GS_IDLE, "the link is up, the answer is LIST's, no game runs");
    const uint8_t *p = reply + 8 + strlen(pc_line()) + 1;
    unsigned total = p[0] | p[1] << 8, here = p[2];
    printf("  PC: %s; %u games, %u here: %s, %s\n", pc_line(), total, here, p + 3, p + 3 + strlen((const char *)p + 3) + 1);
    check(total == 2 && here == 2 && !strcmp((const char *)p + 3, "Key test.rom"), "the games, sorted");

    q[0] = PVA_GQ_START; q[1] = 0; q[2] = 0;
    check(game(q, 3), "START answered");
    check(reply[7] == PVA_GS_RUNNING && !strcmp(pc_line(), "Key test.rom"), "the emulator runs the game");

    // keys: inputs come faster than the answers; only the newest one waits
    uint8_t in[14];
    memset(in, 0xFF, sizeof in);
    in[0] = PVA_GQ_INPUT;
    in[1 + 8] &= (uint8_t)~0x01;                // space
    args[0] = 14; memcpy(args + 1, in, 14); rlen = 0; pva_game_cmd(args);
    in[1 + 8] = 0xFF;
    in[1 + 6] &= (uint8_t)~0x02;                // CTRL (the space let go before it went: never sent)
    args[0] = 14; memcpy(args + 1, in, 14); rlen = 0; pva_game_cmd(args);
    in[1 + 11] &= (uint8_t)~0x08;               // the joystick: right
    check(game(in, 14), "INPUT answered");
    memset(in + 1, 0xFF, 13);
    check(game(in, 14), "all let go");
    q[0] = PVA_GQ_STOP;
    check(game(q, 1), "STOP answered");
    check(reply[7] == PVA_GS_IDLE, "no game runs now");
    run_ms(300);

    // three seconds without PVA_C_GAME: the page has gone, the link is let go
    run_ms(3300);
    check(pva_esp_quiet(), "the link let go after the page went");

    kill(pa, SIGTERM);
    waitpid(pa, NULL, 0);
    printf("%s\n", fails ? "FAILED" : "all ok");
    return fails ? 1 : 0;
}
