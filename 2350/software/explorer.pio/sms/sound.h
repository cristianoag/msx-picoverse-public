#pragma once
#include <stdint.h>
#include "../pico/explorer/src/audio/chips/sn76489.h"
#include "../pico/explorer/src/audio/chips/emu2413.h"

// Japanese SMS mute selection. Only titles explicitly launched with FM may
// send F0-F2 here. No discovery reads, aliases or MSX-MUSIC initialization.
typedef struct {
    OPLL *fm;
    unsigned phase;
    uint8_t control;
} sms_sound;

static inline void sms_output(sms_sound *s, sn76489_t *psg, uint16_t addr, uint8_t data) {
    switch ((uint8_t)addr) {
        case 0x7e:
        case 0x7f:
            sn76489_write(psg,data);
            break;
        case 0xf0:
        case 0xf1:
            if (s->fm) OPLL_writeIO(s->fm,addr&1,data);
            break;
        case 0xf2:
            if (s->fm) s->control = data & 3;
            break;
    }
}

// Balance emu2413 against the amplified SMS PSG. Keep the sum wide until
// after mixing so coincident peaks cannot wrap and opposite signs cancel.
static inline int16_t sms_mix_fm(int32_t fm, int32_t tone, uint8_t control) {
    int32_t sample = fm * 5;
    if (control == 3) sample = (tone + sample) / 2;

    // Unity slope up to the knee, then approach the 16-bit ceiling.
    const int32_t knee = 24000, range = INT16_MAX - knee;
    int32_t mag = sample < 0 ? -sample : sample;
    if (mag <= knee) return (int16_t)sample;
    int32_t excess = mag - knee;
    int32_t limited = knee + (range * excess) / (range + excess);
    return (int16_t)(sample < 0 ? -limited : limited);
}

static inline int16_t sms_sample(sms_sound *s, sn76489_t *psg) {
    int32_t tone = sn76489_sample(psg);
    if (!s->fm) return tone;
    // Native YM2413 rate avoids allocating emu2413's sinc converter.
    s->phase += 49716;
    int32_t fm = 0;
    do {
        fm = OPLL_calc(s->fm);
        s->phase -= SN76489_RATE;
    } while (s->phase >= SN76489_RATE);
    switch (s->control) {
        case 1:
        case 3: return sms_mix_fm(fm,tone,s->control);
        case 2: return 0;
        default: return (int16_t)tone;
    }
}
