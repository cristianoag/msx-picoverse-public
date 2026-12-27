// USB cable end to end: the engine's ESP link (pva_esp.c) over pva_usb.c, on a pseudo
// terminal to PicoAmp for Windows' test build (its virtual ESP, vesp.c), which makes the
// real connections. The test fetches a file from a local web server through it:
// the hello, the switch, DNS, TCP open / send / receive / close.
//   usb_e2e PICOAMP_TEST_BIN CONFIG_DIR HOST PORT PATH EXPECTED_BYTES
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

// the engine's link: only the cable here (no ESP-01)
bool pva_hal_net_present(void) { return pva_usb_on(); }
bool pva_hal_net_open(void) { return pva_usb_on(); }
void pva_hal_net_close(void) { }
size_t pva_hal_net_write(const uint8_t *p, size_t n) { return pva_usb_on() ? pva_usb_hal_write(p, n) : 0; }
size_t pva_hal_net_read(uint8_t *p, size_t n) { return pva_usb_on() ? pva_usb_hal_read(p, n) : 0; }

static pva_esp_slot_t slot;
static size_t got;
static char head[64];
static void data(const uint8_t *p, size_t n)
{
    if (got < sizeof head - 1) { size_t k = n < sizeof head - 1 - got ? n : sizeof head - 1 - got; memcpy(head + got, p, k); }
    got += n;
}

static bool ask(uint8_t fn, const uint8_t *a, size_t n, const uint8_t *b, size_t k, uint32_t ms)
{
    pva_esp_request(&slot, fn, a, n, b, k, ms);
    while (!pva_esp_finished(&slot)) { pva_esp_io(); pva_usb_poll(pva_hal_millis()); usleep(200); }
    return slot.rsp_done && slot.rc == 0;
}

static int fails;
static void check(bool ok, const char *what) { printf("  %s: %s\n", ok ? "ok" : "FAIL", what); if (!ok) fails++; }

int main(int argc, char **argv)
{
    if (argc < 7) { fprintf(stderr, "usb_e2e PICOAMP_TEST CONFIG HOST PORT PATH BYTES\n"); return 2; }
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
        setenv("PICOAMP_VESP_TLS_AS_HTTP", "1", 1);  // (its https as http: the local server)
        int f = open("usb_e2e_picoamp.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f >= 0) { dup2(f, 1); dup2(f, 2); }
        execl(argv[1], argv[1], "usb on; wait 60000", (char *)NULL);
        _exit(127);
    }
    if (s >= 0) close(s);
    pva_esp_register(&slot);
    slot.data = data;

    // the hello, PicoAmp's answer, the switch
    uint32_t t0 = pva_hal_millis();
    while (!pva_usb_on() && pva_hal_millis() - t0 < 15000) { pva_usb_poll(pva_hal_millis()); usleep(1000); }
    check(pva_usb_on(), "PicoAmp answered the hello: the link is the cable");
    check(pva_hal_net_present() && pva_esp_acquire(), "the engine has a network");

    uint8_t zero = 0;
    bool ok = ask(PVA_FN_DNS, &zero, 1, (const uint8_t *)argv[3], strlen(argv[3]), 5000);
    check(ok && slot.pgot >= 4, "DNS over the cable");
    uint8_t a[11];
    memcpy(a, slot.pfirst, 4);
    int port = atoi(argv[4]);
    a[4] = (uint8_t)port; a[5] = (uint8_t)(port >> 8); a[6] = a[7] = 0xFF; a[8] = a[9] = 0; a[10] = 0;
    ok = ask(PVA_FN_TCPOPEN, a, 11, NULL, 0, 5000);
    uint8_t conn = slot.pfirst[0];
    check(ok && conn, "TCP open");
    char req[300];
    int rn = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", argv[5], argv[3]);
    uint8_t sa[2] = { conn, 1 };
    check(ask(PVA_FN_TCPSEND, sa, 2, (const uint8_t *)req, (size_t)rn, 5000), "TCP send");
    uint32_t t1 = pva_hal_millis();
    long want = atol(argv[6]);
    while (pva_hal_millis() - t1 < 20000)
    {
        uint8_t ra[3] = { conn, 0x00, 0x04 };       // (1024 a time, as the engine)
        bool r = ask(PVA_FN_TCPRCV, ra, 3, NULL, 0, 3000);
        if (!r) break;                              // (the end: closed)
        if ((long)got >= want + 100) break;
    }
    uint32_t ms = pva_hal_millis() - t1;
    printf("  %zu bytes in %u ms (%.0f KB/s)\n", got, (unsigned)ms, ms ? got / 1.024 / ms : 0.0);
    check(!strncmp(head, "HTTP/1.", 7) && (long)got > want, "the file came (its header, then the body)");
    ask(PVA_FN_TCPCLOSE, &conn, 1, NULL, 0, 3000);

    // https, as the engine asks for it (TLS, the host name after the 11 bytes): the PC makes
    // the request with its own HTTPS client and gives back the reply
    a[10] = 0x04;
    ok = ask(PVA_FN_TCPOPEN, a, 11, (const uint8_t *)argv[3], strlen(argv[3]) + 1, 5000);
    conn = slot.pfirst[0];
    check(ok && conn, "TLS open");
    rn = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: PicoPlay/0.2\r\nConnection: close\r\n\r\n", argv[5], argv[3]);
    sa[0] = conn;
    // (in two parts, as the engine sends a long request)
    check(ask(PVA_FN_TCPSEND, sa, 2, (const uint8_t *)req, 20, 5000) && ask(PVA_FN_TCPSEND, sa, 2, (const uint8_t *)req + 20, (size_t)rn - 20, 5000), "TLS send");
    got = 0;
    memset(head, 0, sizeof head);
    t1 = pva_hal_millis();
    while (pva_hal_millis() - t1 < 20000)
    {
        uint8_t ra[3] = { conn, 0x00, 0x04 };
        bool r = ask(PVA_FN_TCPRCV, ra, 3, NULL, 0, 3000);
        if (!r) break;
        if (!slot.rcv_data) usleep(2000);
    }
    printf("  https: %zu bytes, \"%.15s\"\n", got, head);
    check(!strncmp(head, "HTTP/1.0 200 OK", 15) && (long)got > want, "the https reply came (status, headers, body)");
    ask(PVA_FN_TCPCLOSE, &conn, 1, NULL, 0, 3000);
    pva_esp_release();
    kill(pa, SIGTERM);
    waitpid(pa, NULL, 0);
    printf("%s\n", fails ? "usb e2e: FAILED" : "usb e2e: ok");
    return fails ? 1 : 0;
}
