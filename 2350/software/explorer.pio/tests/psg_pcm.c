#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "emu2149.h"
#include "psg-constants.h"

#define __not_in_flash_func(name) name
#define __no_inline_not_in_flash_func(name) name
#define __scratch_x(group)
#define __scratch_y(group)
typedef unsigned spin_lock_t;
static spin_lock_t lock;
static spin_lock_t *main_psg_lock = &lock;
static PSG main_psg_instance;
static bool main_psg_ready = true;
static uint32_t sim_now;
static unsigned dropped;
static uint32_t time_us_32(void) { return sim_now; }
static uint32_t spin_lock_blocking(spin_lock_t *p) { (void)p; return 0; }
static void spin_unlock(spin_lock_t *p, uint32_t saved) { (void)p; (void)saved; }
static void __dmb(void) {}
static void atrace_note_psg_drop(void) { ++dropped; }
static int16_t clamp_i16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; }
#include "psg-production.h"

#define BUFFER_SAMPLES 256
#define STEP_US (1e6 / 44100.0)

typedef struct { double t; uint8_t vol; } edge_t;
static edge_t edges[4096];
static unsigned edge_count;
static double total_us;

// Run-length volume toggling as the Snake It speech routine does it.
static void build_edges(const uint8_t *rom) {
    const double cycle = 1.0 / 3.579545;
    double t = 5000;
    uint8_t vol = 15;
    for (unsigned i = 0x4C00 - 0x4000; i < 0x54FC - 0x4000 && edge_count < 4096; ++i) {
        edges[edge_count].t = t;
        edges[edge_count++].vol = vol;
        t += (41.0 * (rom[i] ? rom[i] : 256) + 130.0) * cycle;
        if (rom[i]) vol ^= 15;
    }
    total_us = t;
}

// Pulse-width modulation as the Prince of Persia MSX2+ mixer does it: a volume pulse every
// `period` us whose width (1..max_width us) carries the sample.
static void build_pwm(double period, double max_width) {
    edge_count = 0;
    double t = 5000;
    for (unsigned i = 0; i < 1500; ++i) {
        double phase = t / 1e6 * 2 * 3.14159265358979;
        double s = (sin(phase * 440) + 0.7 * sin(phase * 660) + 0.5 * sin(phase * 261)) / 2.2;
        double width = max_width * (0.5 + 0.5 * s);
        if (width < 1) width = 1;
        edges[edge_count].t = t;
        edges[edge_count++].vol = 13;
        edges[edge_count].t = t + width;
        edges[edge_count++].vol = 0;
        t += period;
    }
    total_us = t;
}

static void psg_setup(void) {
    memset(&main_psg_instance, 0, sizeof main_psg_instance);
    main_psg_instance.rate = PSG_SAMPLE_RATE;
    PSG_setVolumeMode(&main_psg_instance, 2);
    PSG_setClock(&main_psg_instance, PSG_CLOCK);
    PSG_setQuality(&main_psg_instance, 1);
    PSG_reset(&main_psg_instance);
    PSG_writeReg(&main_psg_instance, 7, 0xBF);
    main_psg_write_ring_head = main_psg_write_ring_tail = 0;
    main_psg_pcm_detected = main_psg_pcm_paced = false;
    main_psg_pcm_score = 0;
    main_psg_pcm_last_us = 0;
}

// Renders like the firmware: three buffers are produced in a burst as soon as one is
// free, so every buffer is rendered about two buffer periods ahead of its playback.
static unsigned render(int16_t *out, unsigned max_samples, bool defeat_pacing) {
    const double buffer_us = BUFFER_SAMPLES * STEP_US;
    unsigned edge = 0, n = 0;
    bool selected = false;
    while (n < max_samples) {
        unsigned buffer = n / BUFFER_SAMPLES;
        double render_at = buffer < 2 ? 0 : (buffer - 2) * buffer_us;
        for (unsigned j = 0; j < BUFFER_SAMPLES && n < max_samples; ++j, ++n) {
            sim_now = (uint32_t)(render_at + j);
            while (edge < edge_count && edges[edge].t <= sim_now) {
                if (!selected) {
                    main_psg_write_ring_push(MAIN_PSG_PORT_REG, 8);
                    selected = true;
                }
                // Stamp the capture at the Z80 time, not at the drain time.
                uint32_t drain = sim_now;
                sim_now = (uint32_t)edges[edge].t;
                main_psg_write_ring_push(MAIN_PSG_PORT_DATA, edges[edge].vol);
                sim_now = drain;
                ++edge;
            }
            if (defeat_pacing) main_psg_pcm_detected = false;
            out[n] = main_psg_calc_sample_shifted(0);
        }
    }
    return n;
}

// Best normalized correlation of the rendered stream against the ideal waveform over
// every constant delay up to 70 ms.
static double best_correlation(const int16_t *out, unsigned n) {
    static double ideal[200000];
    unsigned slots = (unsigned)(total_us / STEP_US) + 1;
    assert(slots < 200000);
    for (unsigned s = 0; s < slots; ++s) {
        double a = s * STEP_US, b = a + STEP_US, sum = 0;
        for (unsigned e = 0; e < edge_count; ++e) {
            double te = edges[e].t, tn = e + 1 < edge_count ? edges[e + 1].t : total_us;
            double lo = te > a ? te : a, hi = tn < b ? tn : b;
            if (hi > lo) sum += (hi - lo) * edges[e].vol;
        }
        ideal[s] = sum / STEP_US;
    }
    // The mirror removes DC (about 55 Hz high-pass) and low-passes pulse-width sound, so
    // compare both signals after the same high-pass and a ~3.7 kHz box filter.
    static double hx[200000], hy[200000], fx[200000], fy[200000];
    double px = 0, py = 0, qx = 0, qy = 0;
    for (unsigned s = 0; s < slots; ++s) { qx = ideal[s] - px + qx * (1 - 1.0 / 128); px = ideal[s]; hx[s] = qx; }
    for (unsigned s = 0; s < n; ++s) { qy = out[s] - py + qy * (1 - 1.0 / 128); py = out[s]; hy[s] = qy; }
    for (unsigned s = 0; s < slots; ++s) {
        double sx = 0;
        unsigned c = 0;
        for (unsigned k = 0; k < 12 && k <= s; ++k, ++c) sx += hx[s - k];
        fx[s] = sx / c;
    }
    for (unsigned s = 0; s < n; ++s) {
        double sy = 0;
        unsigned c = 0;
        for (unsigned k = 0; k < 12 && k <= s; ++k, ++c) sy += hy[s - k];
        fy[s] = sy / c;
    }
    double best = -1;
    for (unsigned delay = 0; delay < 1500; ++delay) {
        double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
        unsigned count = 0;
        for (unsigned s = 0; s + delay < n && s < slots; ++s) {
            double x = fx[s], y = fy[s + delay];
            sx += x; sy += y; sxx += x * x; syy += y * y; sxy += x * y;
            ++count;
        }
        double cov = sxy - sx * sy / count, vx = sxx - sx * sx / count, vy = syy - sy * sy / count;
        if (vx > 0 && vy > 0) {
            double r = cov / sqrt(vx * vy);
            if (r > best) best = r;
        }
    }
    return best;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *f = fopen(argv[1], "rb");
    assert(f);
    static uint8_t rom[32768];
    assert(fread(rom, 1, sizeof rom, f) == sizeof rom);
    fclose(f);
    build_edges(rom);

    unsigned samples = (unsigned)((total_us + 60000) / STEP_US);
    static int16_t paced[200000], flat[200000];
    psg_setup();
    render(paced, samples, false);
    assert(main_psg_pcm_detected || dropped == 0);
    double r_paced = best_correlation(paced, samples);
    psg_setup();
    render(flat, samples, true);
    double r_flat = best_correlation(flat, samples);
    printf("correlation with the Z80 waveform: timed %.3f, applied at render time %.3f, dropped %u\n",
           r_paced, r_flat, dropped);
    fflush(stdout);
    assert(dropped == 0);
    assert(r_paced > 0.9);
    assert(r_paced > r_flat + 0.2);

    // The pulse width is the signal: even pulses shorter than one output sample must survive,
    // and ~20 writes/ms must fit the queue.
    static const double widths[] = { 60, 25, 12 };
    for (unsigned i = 0; i < 3; ++i) {
        build_pwm(100, widths[i]);
        samples = (unsigned)((total_us + 60000) / STEP_US);
        psg_setup();
        dropped = 0;
        render(paced, samples, false);
        double r = best_correlation(paced, samples);
        int peak = 0;
        for (unsigned s = samples / 4; s < samples / 2; ++s) {
            int v = paced[s] < 0 ? -paced[s] : paced[s];
            if (v > peak) peak = v;
        }
        printf("PWM, 100 us period, pulses up to %.0f us: correlation %.3f, peak %d, dropped %u\n",
               widths[i], r, peak, dropped);
        fflush(stdout);
        assert(dropped == 0);
        assert(r > 0.85);
        // Quiet modulation is lifted to a level well above the unamplified ~200-800 peak.
        assert(peak > 900 && peak < 4000);
    }

    // Ordinary music never enters the timed path: a frame of register writes applies at once.
    psg_setup();
    sim_now = 100000;
    main_psg_write_ring_push(MAIN_PSG_PORT_REG, 8);
    main_psg_write_ring_push(MAIN_PSG_PORT_DATA, 12);
    main_psg_write_ring_push(MAIN_PSG_PORT_REG, 9);
    main_psg_write_ring_push(MAIN_PSG_PORT_DATA, 7);
    (void)main_psg_calc_sample_shifted(0);
    assert(!main_psg_pcm_paced && main_psg_instance.reg[8] == 12 && main_psg_instance.reg[9] == 7);
    puts("PASS: volume-register sample streams keep their timing; music writes stay immediate");
    return 0;
}
