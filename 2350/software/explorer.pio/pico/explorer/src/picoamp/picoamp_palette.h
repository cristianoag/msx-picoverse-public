#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// PicoAmp 1.17 ROM, picoamp.asm cov_isr_src. A latched S#1.FH can reach
// H.KEYI after split_kill. The cover palettes then alias page ticker RAM.
// Patch only the launch copy. INIT copies bank 0 from 401Eh to 8000h.
static inline bool picoamp_guard_palette(uint8_t *rom)
{
    static const uint8_t init[] = {0x21,0x1e,0x40,0x11,0,0x80,0x01,0xec,0x3b,0xed,0xb0};
    static const uint8_t fh[] = {0xdb,0x99,0x0f,0x30,0x6b,0x21,0x12,0xed};
    static const uint8_t nf[] = {0x3a,0x12,0xed,0xb7,0x28,0x71,0x3a,0xa4,0xba,0xb7,0x28,0x6b};
    static const uint8_t s0[] = {0xaf,0xd3,0x99,0x3e,0x8f,0xd3,0x99};
    static const uint8_t guard[] = {
        0x0f,                  // rrca                 ; FH -> carry
        0xd2,0x86,0x9f,        // jp nc,.nf           ; original frame path
        0x3a,0xa4,0xba,        // ld a,(split_on)
        0xb7,                  // or a
        0xca,0xfd,0x9f,        // jp z,.s0            ; restore S#0 and chain
        0xc3,0x1b,0x9f         // jp 9F1Bh            ; original line path
    };
    // BBEC..BBFF is free before the font at BC00.
    if (memcmp(rom + 0x10, init, sizeof init) ||
        memcmp(rom + 0x1f34, fh, sizeof fh) ||
        memcmp(rom + 0x1fa4, nf, sizeof nf) ||
        memcmp(rom + 0x201b, s0, sizeof s0))
        return false;
    for (size_t i = 0; i < sizeof guard; ++i)
        if (rom[0x3c0a + i] != 0xff) return false;

    memcpy(rom + 0x3c0a, guard, sizeof guard);
    rom[0x17] += sizeof guard;  // INIT copy length 3BEC -> 3BFA
    memcpy(rom + 0x1f36, "\xc3\xec\xbb", 3); // jp BBEC
    return true;
}
