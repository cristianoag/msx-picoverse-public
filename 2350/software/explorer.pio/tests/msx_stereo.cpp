// Host test of the MSX-STEREO emulation as the Explorer firmware builds it: the
// ymfm YM2413 (left) and Y8950 (right), compiled with OPL4_OUTPUT_STEP=2 like
// ymfm_opl.cpp, so it proves that both stay at the native 49716 Hz while the OPL4
// keeps its half rate. The channel routing, the gains and the saturation are the
// production msxstereo_render()/msxstereo_channel() (extracted by msx_stereo.ps1).
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "emu278b.h"
#include "emuy8950.h"
#include "emuymfm2413.h"
#include "ymfm/ymfm_opl.h"

#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s (line %d)\n", msg, __LINE__); std::exit(1); } } while (0)

// The reduced rate belongs to the OPL4 register set only.
static_assert(OPL4_OUTPUT_STEP == 2, "build with -DOPL4_OUTPUT_STEP=2 like the firmware");
static_assert(ymfm::fm_output_step<ymfm::opll_registers>::value == 1, "YM2413 is native rate");
static_assert(ymfm::fm_output_step<ymfm::opl_registers_base<1>>::value == 1, "Y8950/OPL is native rate");
static_assert(ymfm::fm_output_step<ymfm::opl_registers_base<4>>::value == 2, "OPL4 keeps its half rate");

// What the firmware provides to msxstereo_render(): the global volume and the
// per-frame I/O service (nothing is queued in the host test).
#define __not_in_flash_func(name) name
static uint8_t ctrl_audio_volume = 100;
static void msxstereo_core1_service(void) {}
#define MSXSTEREO_DIAG 0
#define SCC_AUDIO_BUFFER_SAMPLES 256
#include "msxstereo-production.h"

static constexpr unsigned RATE = 49716;
static constexpr uint32_t FM_ARENA_CHIP_LIMIT = 32u * 1024u;
static constexpr uint32_t QUEUE_AND_CONTROL = 2048u * 2u + 5u * 4u; // msxaudio_shared_t

alignas(16) static uint8_t arena[128 * 1024];
static uint8_t ram[256 * 1024];
static int irq_asserts;
static bool irq_line;
static void on_irq(bool asserted) { irq_line = asserted; if (asserted) irq_asserts++; }

// Fresh chips (a placement new in the same arena, as msxstereo_prepare() does).
static void fresh()
{
    CHECK(YMFM2413_Attach(arena, YMFM2413_StateSize()), "YM2413 attach");
    uintptr_t y8950_at = (((uintptr_t)arena + YMFM2413_StateSize()) + 15u) & ~(uintptr_t)15u;
    CHECK(Y8950_Attach((void *)y8950_at, Y8950_StateSize()), "Y8950 attach");
    Y8950_SetIrqCallback(on_irq);
    YMFM2413_Reset();
    Y8950_Reset(ram, sizeof(ram));
    ctrl_audio_volume = 100;
}

static void opll(int reg, int value) { YMFM2413_Write(0, (uint8_t)reg); YMFM2413_Write(1, (uint8_t)value); }
static void y8950(int reg, int value) { Y8950_Write(0, (uint8_t)reg); Y8950_Write(1, (uint8_t)value); }

// YM2413 channel 0 as a plain sine on the user instrument (modulator muted): 9-bit
// fnum and block give fnum * 49716 / 2^(19 - block) Hz.
static void opll_tone(int channel, int fnum, int block)
{
    opll(0x00, 0x21); opll(0x01, 0x21);
    opll(0x02, 0x3F); opll(0x03, 0x00);
    opll(0x04, 0xF0); opll(0x05, 0xF0);
    opll(0x06, 0x0F); opll(0x07, 0x0F);
    opll(0x30 + channel, 0x00);                       // user instrument, full volume
    opll(0x10 + channel, fnum & 0xFF);
    opll(0x20 + channel, 0x10 | (block << 1) | (fnum >> 8));
}

// Y8950 channel as a plain sine (carrier only): fnum * 49716 / 2^(20 - block) Hz.
static void y8950_tone(int channel, int fnum, int block)
{
    static const int mod[] = { 0, 1, 2, 8, 9, 10, 16, 17, 18 };
    int m = mod[channel], c = m + 3;
    y8950(0x20 + m, 0x21); y8950(0x20 + c, 0x21);
    y8950(0x40 + m, 0x3F); y8950(0x40 + c, 0x00);
    y8950(0x60 + m, 0xF0); y8950(0x60 + c, 0xF0);
    y8950(0x80 + m, 0x0F); y8950(0x80 + c, 0x0F);
    y8950(0xC0 + channel, 0x01);
    y8950(0xA0 + channel, fnum & 0xFF);
    y8950(0xB0 + channel, 0x20 | (block << 2) | (fnum >> 8));
}

struct Frames
{
    std::vector<int16_t> left, right;
};

// Renders through the production routine, in buffers of 256 frames.
static Frames render(unsigned frames)
{
    Frames out;
    std::vector<int16_t> buffer(256 * 2);
    for (unsigned done = 0; done < frames; done += 256)
    {
        msxstereo_render(buffer.data(), 256);
        for (unsigned i = 0; i < 256; i++)
        {
            out.left.push_back(buffer[i * 2]);
            out.right.push_back(buffer[i * 2 + 1]);
        }
    }
    return out;
}

static unsigned rising_crossings(const std::vector<int16_t> &s, unsigned skip)
{
    unsigned count = 0;
    int32_t prev = 0;
    for (unsigned i = skip; i < s.size(); i++)
    {
        if (prev <= 0 && s[i] > 0)
            count++;
        prev = s[i];
    }
    return count;
}

static int32_t peak(const std::vector<int16_t> &s)
{
    int32_t p = 0;
    for (int16_t v : s)
        p = std::max<int32_t>(p, std::abs((int32_t)v));
    return p;
}

static bool silent(const std::vector<int16_t> &s)
{
    for (int16_t v : s)
        if (v != 0)
            return false;
    return true;
}

static uint64_t energy(const std::vector<int16_t> &s)
{
    uint64_t e = 0;
    for (int16_t v : s)
        e += (uint64_t)((int64_t)v * v);
    return e;
}

static void warm_up(unsigned frames) { render(frames); }

static void test_attach()
{
    CHECK(YMFM2413_StateSize() > 0 && Y8950_StateSize() > 0, "state sizes");
    CHECK(!YMFM2413_Attach(arena + 1, YMFM2413_StateSize()), "misaligned YM2413 memory is refused");
    CHECK(!YMFM2413_Attach(arena, 16), "too small YM2413 memory is refused");
    uint32_t total = ((YMFM2413_StateSize() + 15u) & ~15u) + ((Y8950_StateSize() + 15u) & ~15u) + QUEUE_AND_CONTROL + 32u;
    std::printf("YM2413 %u + Y8950 %u + queue/control %u bytes = %u of the %u byte chip limit\n",
                YMFM2413_StateSize(), Y8950_StateSize(), QUEUE_AND_CONTROL, total, FM_ARENA_CHIP_LIMIT);
    CHECK(total <= FM_ARENA_CHIP_LIMIT, "both chips and the queue fit the first 32 KB of the arena");
}

static void test_pitch()
{
    // YM2413: fnum 290, block 4 = 290 * 49716 / 32768 = 440.0 Hz; the doubled
    // OPL4 step would give 880.
    fresh();
    opll_tone(0, 290, 4);
    Frames f = render(RATE + 4000);
    unsigned hz = rising_crossings(f.left, 4000);
    std::printf("YM2413 fnum 290 block 4: %u Hz, peak %d\n", hz, peak(f.left));
    CHECK(hz >= 438 && hz <= 442, "YM2413 plays 440 Hz at the native rate");
    CHECK(silent(f.right), "right channel stays silent with only the YM2413 playing");

    // Y8950: fnum 0x244, block 4 = 440.0 Hz.
    fresh();
    y8950_tone(0, 0x244, 4);
    f = render(RATE + 4000);
    hz = rising_crossings(f.right, 4000);
    std::printf("Y8950 fnum 0x244 block 4: %u Hz, peak %d\n", hz, peak(f.right));
    CHECK(hz >= 438 && hz <= 442, "Y8950 plays 440 Hz at the native rate");
    CHECK(silent(f.left), "left channel stays silent with only the Y8950 playing");
}

static void test_simultaneous_and_independent()
{
    // Different notes on the two chips, each on its own channel.
    fresh();
    opll_tone(0, 290, 4);          // 440 Hz
    y8950_tone(0, 870, 4);         // 870 * 49716 / 65536 = 660 Hz
    Frames both = render(RATE + 4000);
    unsigned left_hz = rising_crossings(both.left, 4000);
    unsigned right_hz = rising_crossings(both.right, 4000);
    std::printf("together: left %u Hz, right %u Hz\n", left_hz, right_hz);
    CHECK(left_hz >= 438 && left_hz <= 442, "left keeps the YM2413 note");
    CHECK(right_hz >= 657 && right_hz <= 663, "right keeps the Y8950 note");

    // Each channel is sample for sample what its chip makes alone, so nothing
    // leaks between the chips or through shared emulator state.
    fresh();
    opll_tone(0, 290, 4);
    Frames only_opll = render(RATE + 4000);
    fresh();
    y8950_tone(0, 870, 4);
    Frames only_y8950 = render(RATE + 4000);
    CHECK(both.left == only_opll.left, "left is identical with and without the Y8950 playing");
    CHECK(both.right == only_y8950.right, "right is identical with and without the YM2413 playing");
    CHECK(silent(only_opll.right) && silent(only_y8950.left), "an idle chip leaves its channel at exactly zero");
}

static void test_rhythm()
{
    // YM2413 rhythm mode: channels 6-8 become the drums (regs 0x36-0x38 set their
    // volumes). Melody channels stay released, so everything audible is rhythm.
    fresh();
    opll(0x16, 0x20); opll(0x26, 0x05);
    opll(0x17, 0x50); opll(0x27, 0x05);
    opll(0x18, 0xC0); opll(0x28, 0x01);
    opll(0x36, 0x00); opll(0x37, 0x00); opll(0x38, 0x00);
    opll(0x0E, 0x20);              // rhythm on, drums off
    opll(0x0E, 0x3F);              // all five drums on
    int32_t melody_peak = 0, rhythm_peak = 0;
    for (unsigned i = 0; i < 4000; i++)
    {
        int32_t m, r;
        YMFM2413_ClockSplit(&m, &r);
        melody_peak = std::max(melody_peak, std::abs(m));
        rhythm_peak = std::max(rhythm_peak, std::abs(r));
    }
    std::printf("YM2413 rhythm: melody peak %d, rhythm peak %d\n", melody_peak, rhythm_peak);
    CHECK(rhythm_peak > 100 && melody_peak == 0, "the drums come out of the rhythm output");

    fresh();
    opll(0x16, 0x20); opll(0x26, 0x05);
    opll(0x17, 0x50); opll(0x27, 0x05);
    opll(0x18, 0xC0); opll(0x28, 0x01);
    opll(0x36, 0x00); opll(0x37, 0x00); opll(0x38, 0x00);
    opll(0x0E, 0x3F);
    Frames f = render(4096);
    std::printf("YM2413 rhythm through the mixer: left peak %d\n", peak(f.left));
    CHECK(peak(f.left) > 100, "YM2413 rhythm reaches the left channel");
    CHECK(silent(f.right), "YM2413 rhythm never reaches the right channel");

    // Y8950 rhythm: the drum operators of channels 6-8 and the rhythm bit.
    fresh();
    for (int op = 0; op < 0x16; op++)
    {
        if ((op & 7) > 5) continue;
        y8950(0x20 + op, 0x21); y8950(0x40 + op, 0x00); y8950(0x60 + op, 0xF0); y8950(0x80 + op, 0x0F);
    }
    y8950(0xA6, 0x20); y8950(0xB6, 0x09);
    y8950(0xA7, 0x50); y8950(0xB7, 0x09);
    y8950(0xA8, 0xC0); y8950(0xB8, 0x09);
    y8950(0xBD, 0x20); y8950(0xBD, 0x3F);
    f = render(4096);
    std::printf("Y8950 rhythm through the mixer: right peak %d\n", peak(f.right));
    CHECK(peak(f.right) > 100, "Y8950 rhythm reaches the right channel");
    CHECK(silent(f.left), "Y8950 rhythm never reaches the left channel");
}

static void test_adpcm()
{
    // Upload a sample through the data port, read it back and play it: ADPCM-B
    // goes to the right channel only.
    fresh();
    uint8_t pattern[24];
    for (unsigned i = 0; i < sizeof(pattern); i++) pattern[i] = (uint8_t)(0xA5 ^ (i * 29));
    y8950(0x07, 0x01);
    y8950(0x08, 0x02);
    y8950(0x09, 0x00); y8950(0x0A, 0x00);
    y8950(0x0B, 0xFF); y8950(0x0C, 0xFF);
    y8950(0x07, 0x60);
    for (unsigned i = 0; i < sizeof(pattern); i++) y8950(0x0F, pattern[i]);
    CHECK(std::memcmp(ram, pattern, sizeof(pattern)) == 0, "uploaded bytes land in the ADPCM RAM");
    y8950(0x07, 0x01);
    y8950(0x07, 0x20);
    Y8950_Write(0, 0x0F);
    (void)Y8950_Read(1); (void)Y8950_Read(1);
    bool same = true;
    for (unsigned i = 0; i < sizeof(pattern); i++)
        same = same && Y8950_Read(1) == pattern[i];
    CHECK(same, "ADPCM RAM reads back through the data port");

    // Play 0x5000 bytes of a strongly alternating sample at a fast delta-N.
    for (unsigned i = 0; i < 0x1000; i++) ram[i] = (i & 1) ? 0x77 : 0x99;
    y8950(0x07, 0x01);
    y8950(0x08, 0x02);
    y8950(0x09, 0x00); y8950(0x0A, 0x00);
    y8950(0x0B, 0x7F); y8950(0x0C, 0x00);
    y8950(0x10, 0x00); y8950(0x11, 0x20);
    y8950(0x12, 0xFF);
    y8950(0x07, 0xA0);
    Frames f = render(4096);
    std::printf("Y8950 ADPCM through the mixer: right peak %d\n", peak(f.right));
    CHECK(peak(f.right) > 100, "ADPCM-B reaches the right channel");
    CHECK(silent(f.left), "ADPCM-B never reaches the left channel");

    // Without sample RAM ADPCM-B reads 0xFF and the chip still runs.
    Y8950_Reset(nullptr, 0);
    y8950(0x07, 0x01); y8950(0x08, 0x02);
    y8950(0x09, 0x00); y8950(0x0A, 0x00); y8950(0x0B, 0xFF); y8950(0x0C, 0xFF);
    y8950(0x07, 0x20);
    Y8950_Write(0, 0x0F);
    (void)Y8950_Read(1); (void)Y8950_Read(1);
    CHECK(Y8950_Read(1) == 0xFF, "no ADPCM RAM reads 0xFF");
    y8950_tone(0, 0x244, 4);
    f = render(RATE / 2);
    CHECK(peak(f.right) > 100, "FM still plays without ADPCM RAM");
}

// IMPACT1 (musix.004) and 720-345.DSK poll bit 7 after every byte except
// the last, with both timers masked. A missing BRDY IRQ stalls the Z80.
static void test_player_upload()
{
    fresh();
    for (unsigned bank = 0; bank < 2; ++bank)
    {
        y8950(4, 0x78);
        y8950(7, 1); y8950(8, 0);
        y8950(9, 0); y8950(10, bank * 0x10);
        y8950(11, 0xff); y8950(12, bank * 0x10 + 0x0f);
        y8950(16, 0xf0); y8950(7, 0x60);
        CHECK(!(Y8950_Read(0) & 0x80) && !irq_line, "masked transfer stays quiet");
        y8950(4, 0x60);
        for (unsigned i = 0; i < 0x4000; ++i)
        {
            y8950(15, (i ^ bank) & 0xff);
            y8950(4, 0x80);
            if (i == 0x3fff) break;
            uint8_t status = Y8950_Read(0);
            if ((status & 0xf8) != 0x88 || !irq_line)
            {
                std::printf("upload bank %u byte %u status %02x\n", bank, i, status);
                CHECK(false, "player needs IRQ + BRDY without early EOS");
                return;
            }
        }
        y8950(4, 0x78); y8950(4, 0x80); y8950(7, 1);
        CHECK(!irq_line && !(Y8950_Read(0) & 0x80), "upload releases /INT before EI");
        for (unsigned i = 0; i < 0x4000; ++i)
            CHECK(ram[bank * 0x4000 + i] == uint8_t(i ^ bank), "complete 16 KB sample bank");
    }
}

static void test_timer()
{
    // Timer 1: 256 ticks of 80 us = 20.48 ms = 1018 samples at 49716 Hz, and it
    // raises /INT once.
    fresh();
    irq_asserts = 0;
    y8950(0x04, 0x80);
    y8950(0x02, 0x00);
    y8950(0x04, 0x01);
    unsigned fired = 0;
    for (unsigned i = 1; i <= 4000 && !fired; i++)
    {
        int16_t pair[2];
        msxstereo_render(pair, 1);
        if (Y8950_Read(0) & 0x40) fired = i;
    }
    std::printf("Y8950 timer 1 flag after %u frames\n", fired);
    CHECK(fired >= 1008 && fired <= 1028, "timer 1 fires after 20.48 ms next to the YM2413");
    CHECK(irq_asserts == 1 && (Y8950_Read(0) & 0x80) != 0, "timer raises /INT once and sets the IRQ status bit");
    y8950(0x04, 0x80);
    CHECK((Y8950_Read(0) & 0xC0) == 0, "flag reset releases the status bits");
    CHECK((Y8950_Read(0) & 0x06) == 0x06, "status bits 1 and 2 read as 1");
}

static void test_saturation()
{
    // Gain and volume saturate instead of wrapping: full-scale input at the
    // largest per-ROM volume (200%) stays at the rails with the right sign.
    ctrl_audio_volume = 200;
    CHECK(msxstereo_channel(32767, 32) == 32767 && msxstereo_channel(-32768, 32) == -32768, "full scale at 200% saturates");
    CHECK(msxstereo_channel(20000, 32) == 32767 && msxstereo_channel(-20000, 32) == -32768, "overdriven samples clip, not wrap");
    CHECK(msxstereo_channel(1000, 32) == 2000, "in-range samples scale linearly");
    CHECK(msxstereo_channel(32767, 64) == 32767 && msxstereo_channel(-32768, 64) == -32768, "a doubled gain saturates too");
    ctrl_audio_volume = 100;
    CHECK(msxstereo_channel(12345, 32) == 12345 && msxstereo_channel(-12345, 32) == -12345, "unity at 100%");
    ctrl_audio_volume = 50;
    CHECK(msxstereo_channel(20000, 32) == 10000, "the global volume applies to the channel");
    ctrl_audio_volume = 0;
    CHECK(msxstereo_channel(32767, 32) == 0, "volume 0 mutes");
    ctrl_audio_volume = 100;

    // Every chip voice at full level on both chips: the output follows the
    // clamped chip sum and never wraps.
    fresh();
    for (int ch = 0; ch < 9; ch++)
    {
        opll_tone(ch, 200 + ch * 20, 4);
        y8950_tone(ch, 400 + ch * 30, 4);
    }
    ctrl_audio_volume = 200;
    Frames f = render(20000);
    ctrl_audio_volume = 100;
    std::printf("nine voices per chip at 200%%: left peak %d, right peak %d\n", peak(f.left), peak(f.right));
    CHECK(peak(f.left) > 0 && peak(f.right) > 0, "both channels play");
    // Compare with a run of the chips alone: samples must be the saturated 2x.
    fresh();
    for (int ch = 0; ch < 9; ch++)
    {
        opll_tone(ch, 200 + ch * 20, 4);
        y8950_tone(ch, 400 + ch * 30, 4);
    }
    bool match = true;
    for (unsigned i = 0; i < 20000 && match; i++)
    {
        int32_t l = YMFM2413_Clock(), r = Y8950_Clock();
        int32_t gl = std::max(-32768, std::min(32767, (l * MSXSTEREO_OPLL_GAIN_NUM) >> MSXSTEREO_GAIN_SHIFT));
        int32_t gr = std::max(-32768, std::min(32767, (r * MSXSTEREO_Y8950_GAIN_NUM) >> MSXSTEREO_GAIN_SHIFT));
        int32_t el = std::max(-32768, std::min(32767, gl * 2));
        int32_t er = std::max(-32768, std::min(32767, gr * 2));
        match = f.left[i] == el && f.right[i] == er;
    }
    CHECK(match, "output is the chip sample with its gain at 200%, saturated, with no wrap-around");
}

static void test_opl4_rate()
{
    // The OPL4 in the same translation unit keeps its half rate: one OPL4 sample
    // stands for two native periods, so the 20.48 ms timer 1 fires after
    // 20.48 ms * 22050 = 451 generated samples.
    alignas(16) static uint8_t opl4_arena[32768];
    static uint8_t opl4_rom[1024], opl4_ram[1024];
    CHECK(OPL4_Attach(opl4_arena, OPL4_StateSize()), "OPL4 attach");
    opl4_t chip;
    OPL4_Reset(&chip, opl4_rom, sizeof(opl4_rom), opl4_ram, sizeof(opl4_ram));
    OPL4_Write(&chip, 0, 0x02); OPL4_Write(&chip, 1, 0x00);
    OPL4_Write(&chip, 0, 0x04); OPL4_Write(&chip, 1, 0x01);
    unsigned fired = 0;
    for (unsigned i = 1; i <= 2000 && !fired; i++)
    {
        int32_t out[2];
        OPL4_Clock(&chip, out);
        if (OPL4_Read(&chip, 0) & 0x40) fired = i;
    }
    std::printf("OPL4 timer 1 flag after %u samples (22.05 kHz)\n", fired);
    CHECK(fired >= 445 && fired <= 458, "OPL4 timer still runs at its half rate");
}

static void bench()
{
    // Host cost of one stereo frame, relative to the Y8950 alone. Absolute
    // numbers say nothing about the RP2350; the ratio does.
    const unsigned frames = RATE * 4;
    auto run = [&](bool opll_on, bool y8950_on) {
        fresh();
        if (opll_on) for (int ch = 0; ch < 9; ch++) opll_tone(ch, 200 + ch * 20, 4);
        if (y8950_on) for (int ch = 0; ch < 9; ch++) y8950_tone(ch, 400 + ch * 30, 4);
        warm_up(4096);
        std::vector<int16_t> buf(256 * 2);
        auto t0 = std::chrono::steady_clock::now();
        for (unsigned done = 0; done < frames; done += 256)
            msxstereo_render(buf.data(), 256);
        auto t1 = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::nano>(t1 - t0).count() / frames;
    };
    double both = run(true, true), y_only = run(false, true), o_only = run(true, false);
    std::printf("host cost per frame, 9 voices: both chips %.0f ns, Y8950 only %.0f ns, YM2413 only %.0f ns (ratio both/Y8950 %.2f)\n",
                both, y_only, o_only, both / y_only);
}

int main()
{
    test_attach();
    test_pitch();
    test_simultaneous_and_independent();
    test_rhythm();
    test_adpcm();
    test_player_upload();
    test_timer();
    test_saturation();
    test_opl4_rate();
    bench();
    std::puts("PASS: MSX-STEREO YM2413/Y8950 pitch and routing, rhythm, ADPCM, timer, saturation, OPL4 half rate unchanged");
    return 0;
}
