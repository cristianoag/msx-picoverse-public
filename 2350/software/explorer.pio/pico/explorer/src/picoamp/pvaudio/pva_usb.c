// MSX PICOVERSE PROJECT
// pva_usb.c - PicoVerse Audio Engine: the ESP link over a USB cable to the PC.
//
// With a USB cable from the PicoVerse to the PC, PicoAmp for Windows can be the
// engine's ESP: it answers the same UNAPI ESP8266 requests (pva_esp.c) with the
// PC's own network, at the cable's speed. When the PC opens the cartridge's USB
// serial port (DTR), the cartridge says "PICOAMP USB 1" every half second;
// PicoAmp answers "VESP 1", and from the next quiet moment on (no request on the
// wire) the engine's requests go over the cable instead of the UART. When the PC
// closes the port, or the cable is pulled, the UART (the ESP-01) again.
// The USB side itself is the firmware's (pva_usb_hal_*: TinyUSB's CDC device on
// the cartridge, a pseudo terminal in the host test).
//
// This work is licensed under a "Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International
// License". https://creativecommons.org/licenses/by-nc-sa/4.0/

#include <string.h>
#include "pva_internal.h"

static bool usb_on, usb_heard;      // (heard: PicoAmp answered; it takes over between requests)
static uint32_t said_at;
static char heard[16];
static uint8_t heard_n;
uint32_t pva_usb_switches;          // (how often the link changed: a request on its way is lost then)

bool pva_usb_on(void) { return usb_on; }

void pva_usb_poll(uint32_t now)
{
    pva_usb_hal_poll();
    if (!pva_usb_hal_connected())
    {
        if (usb_on) { usb_on = false; pva_usb_switches++; }
        usb_heard = false;
        heard_n = 0;
        return;
    }
    if (usb_on) return;
    if (usb_heard)
    {
        if (pva_esp_quiet()) { usb_on = true; usb_heard = false; pva_usb_switches++; }
        return;
    }
    if (now - said_at >= 500u)
    {
        static const char hello[] = "PICOAMP USB 1\r\n";
        pva_usb_hal_write((const uint8_t *)hello, sizeof hello - 1);
        said_at = now;
    }
    uint8_t c;
    while (!usb_heard && pva_usb_hal_read(&c, 1) == 1)
    {
        if (c == '\n' || c == '\r')
        {
            heard[heard_n] = 0;
            if (!strcmp(heard, "VESP 1")) usb_heard = true;
            heard_n = 0;
        }
        else if (heard_n < sizeof heard - 1) heard[heard_n++] = (char)c;
    }
}
