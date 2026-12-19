// MSX PICOVERSE PROJECT
// (c) 2026 Cristiano Goncalves
// The Retro Hacker
//
// emuymfm2413.cpp - ymfm Yamaha YM2413 (OPLL, MSX-MUSIC) wrapper for the Explorer firmware
//
// The MSX-STEREO profile runs the YM2413 and the Y8950 at the same time, so both
// chips come from the bundled ymfm library: the standalone MSX-MUSIC profile
// (emu2413) borrows the OPLL table arena that the Y8950 and the other FM cores
// also use, and cannot coexist with them.
//
// The core runs at the native 49716 Hz (clock 3.579545 MHz / 72): the OPLL is
// a 9-channel, 18-operator FM chip with a built-in 9-bit DAC, so one call to
// generate() is one output sample. fm_output_step<opll_registers> (ymfm_fm.h)
// keeps it at one native period per sample even though ymfm_opl.cpp is built
// with OPL4_OUTPUT_STEP=2 for the OPL4.
//
// The chip has no timers, no status register and no sample memory, so the
// ymfm host interface is the stock no-op one. The OPLL itself is only
// written: reads of ports 0x7C/0x7D are not answered by the cartridge.
//
// ymfm reports the melody channels and the rhythm channels (bass drum, snare,
// tom, cymbal, hi-hat) as two separate outputs; the caller decides how to mix
// them.
//
// This work is licensed under a "Creative Commons Attribution-NonCommercial-
// ShareAlike 4.0 International License".
// https://creativecommons.org/licenses/by-nc-sa/4.0/

#include "emuymfm2413.h"

#include "ymfm/ymfm_opl.h"

#include <cstdint>
#include <new>

namespace
{

class PicoVerseYm2413Interface final : public ymfm::ymfm_interface
{
};

PicoVerseYm2413Interface g_interface;

// The ym2413 object is built in firmware-lent memory (YMFM2413_Attach): Explorer's
// SRAM is full, so the chip lives in the borrowed OPLL table arena.
ymfm::ym2413 *g_ym2413 = nullptr;

inline int32_t clamp_i16(int32_t value)
{
    if (value > 32767)
        return 32767;
    if (value < -32768)
        return -32768;
    return value;
}

} // namespace

extern "C" uint32_t YMFM2413_StateSize(void)
{
    return (uint32_t)sizeof(ymfm::ym2413);
}

extern "C" bool YMFM2413_Attach(void *memory, uint32_t size)
{
    if (!memory || size < sizeof(ymfm::ym2413) || ((uintptr_t)memory & (alignof(ymfm::ym2413) - 1u)) != 0)
        return false;
    g_ym2413 = new (memory) ymfm::ym2413(g_interface);
    return true;
}

extern "C" void YMFM2413_Reset(void)
{
    g_ym2413->reset();
}

extern "C" void YMFM2413_Write(uint32_t offset, uint8_t data)
{
    g_ym2413->write(offset & 1u, data);
}

extern "C" void YMFM2413_ClockSplit(int32_t *melody, int32_t *rhythm)
{
    ymfm::ym2413::output_data sample;
    g_ym2413->generate(&sample, 1);
    *melody = sample.data[0];
    *rhythm = sample.data[1];
}

extern "C" int32_t YMFM2413_Clock(void)
{
    ymfm::ym2413::output_data sample;
    g_ym2413->generate(&sample, 1);
    return clamp_i16(sample.data[0] + sample.data[1]);
}
