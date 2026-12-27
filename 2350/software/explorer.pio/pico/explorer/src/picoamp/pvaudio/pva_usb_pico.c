// MSX PICOVERSE PROJECT
// pva_usb_pico.c - the cartridge's USB port as a serial port to the PC (TinyUSB's
// CDC device), for pva_usb.c: the ESP over a cable. Only in PicoAmp's ROM type,
// which does not use the port as a USB host (the Nextor types do, for USB storage):
// the port starts as a device there, never as both.
// Raspberry Pi's vendor id and the SDK's serial port id, as PicoTube: PicoAmp for
// Windows finds the port by them and waits for the hello.
//
// This work is licensed under a "Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International
// License". https://creativecommons.org/licenses/by-nc-sa/4.0/

#ifndef PVA_HOST
#include <string.h>
#include "tusb.h"
#include "pico/unique_id.h"
#include "pva_internal.h"

#if CFG_TUD_ENABLED && CFG_TUD_CDC

static const tusb_desc_device_t dev = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE, .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC, .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .idVendor = 0x2E8A, .idProduct = 0x000A, .bcdDevice = 0x0100,
    .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3, .bNumConfigurations = 1
};

enum { ITF_CDC, ITF_CDC_DATA, ITF_N };
#define CFG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)
static const uint8_t cfg[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_N, 0, CFG_LEN, 0, 100),            // (100 mA: the MSX powers it)
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, 0x81, 8, 0x02, 0x82, 64),
};

uint8_t const *tud_descriptor_device_cb(void) { return (uint8_t const *)&dev; }
uint8_t const *tud_descriptor_configuration_cb(uint8_t index) { (void)index; return cfg; }

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    static uint16_t d[40];
    char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    const char *s;
    switch (index)
    {
    case 0: d[1] = 0x0409; d[0] = (uint16_t)(TUSB_DESC_STRING << 8 | 4); return d;
    case 1: s = "PicoVerse"; break;
    case 2: s = "PicoAmp (PicoVerse 2350)"; break;
    case 3: pico_get_unique_board_id_string(serial, sizeof serial); s = serial; break;
    case 4: s = "PicoAmp link"; break;
    default: return NULL;
    }
    size_t n = strlen(s);
    if (n > 39) n = 39;
    for (size_t i = 0; i < n; i++) d[1 + i] = (uint8_t)s[i];
    d[0] = (uint16_t)(TUSB_DESC_STRING << 8 | (2 * n + 2));
    return d;
}

static bool up;
void pva_usb_hal_poll(void)
{
    if (!up)
    {
        tusb_rhport_init_t init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO };
        tusb_init(0, &init);
        up = true;
    }
    tud_task();
}
bool pva_usb_hal_connected(void) { return up && tud_cdc_connected(); }
size_t pva_usb_hal_write(const uint8_t *p, size_t n)
{
    if (!up || !tud_cdc_connected()) return 0;
    size_t k = tud_cdc_write(p, (uint32_t)n);
    tud_cdc_write_flush();
    return k;
}
size_t pva_usb_hal_read(uint8_t *p, size_t n)
{
    if (!up || !tud_cdc_available()) return 0;
    return tud_cdc_read(p, (uint32_t)n);
}

#else   // (a firmware without the device stack: no cable)
void pva_usb_hal_poll(void) { }
bool pva_usb_hal_connected(void) { return false; }
size_t pva_usb_hal_write(const uint8_t *p, size_t n) { (void)p; (void)n; return 0; }
size_t pva_usb_hal_read(uint8_t *p, size_t n) { (void)p; (void)n; return 0; }
#endif
#endif
