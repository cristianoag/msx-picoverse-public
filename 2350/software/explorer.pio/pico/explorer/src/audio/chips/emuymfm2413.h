// MSX PICOVERSE PROJECT
// (c) 2026 Cristiano Goncalves
// The Retro Hacker
//
// emuymfm2413.h - C interface to the ymfm Yamaha YM2413 (OPLL) core
//
// Used by the MSX-STEREO profile, which runs this core next to the ymfm Y8950
// (emuy8950.h). The standalone MSX-MUSIC profile keeps using emu2413.
//
// This work is licensed under a "Creative Commons Attribution-NonCommercial-
// ShareAlike 4.0 International License".
// https://creativecommons.org/licenses/by-nc-sa/4.0/

#ifndef EXPLORER_EMUYMFM2413_H
#define EXPLORER_EMUYMFM2413_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The chip state lives in memory lent by the firmware (see YMFM2413_StateSize).
uint32_t YMFM2413_StateSize(void);
bool YMFM2413_Attach(void *memory, uint32_t size);

// Reset the chip (all registers cleared, every channel released).
void YMFM2413_Reset(void);

// Host port access. offset 0 = 0x7C (register select), offset 1 = 0x7D (data).
// The YM2413 has no readable registers.
void YMFM2413_Write(uint32_t offset, uint8_t data);

// Generate exactly one output sample at the chip's native rate
// (clock / 72 = 49716 Hz). The melody channels and the rhythm channels are
// returned separately, before any clamping: the sum of both stays inside
// about +/-32768.
void YMFM2413_ClockSplit(int32_t *melody, int32_t *rhythm);

// Melody + rhythm of one native-rate sample, clamped to the int16 range.
int32_t YMFM2413_Clock(void);

#ifdef __cplusplus
}
#endif

#endif // EXPLORER_EMUYMFM2413_H
