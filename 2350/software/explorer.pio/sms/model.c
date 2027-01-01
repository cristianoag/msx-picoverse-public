#include "input.h"

static sms_map map;
static uint8_t ram[40960], patch[4194304];
static sms_analysis scratch;

const uint8_t *staged(void) { return map.rom; }

int boot(const uint8_t *rom, uint32_t size) {
    if (!sms_image(&rom,&size)) return 0;
    sms_init(&map,sms_joystick(rom,size,patch,&scratch,SMS_SEGA),size,SMS_SEGA,ram);
    return 1;
}
int peek(int addr) { return sms_read(&map,addr); }
void poke(int addr,int data) { sms_write(&map,addr,data); }
