// Run with superzazu/z80, also used by PicoAmp's upstream test rig.
// gcc -I build/pa-z80 tests/picoamp_palette.c build/pa-z80/z80.c -o build/palette.exe
// build/palette.exe resources/PICOAMP.ROM
#include <assert.h>
#include <stdio.h>
#include "z80.h"
#include "../pico/explorer/src/picoamp/picoamp_palette.h"

static uint8_t ram[65536], rom[65536], fh, status, latch;
static unsigned controls, palette, nonzero;
static uint8_t read_mem(void *p, uint16_t a) { (void)p; return ram[a]; }
static void write_mem(void *p, uint16_t a, uint8_t v) { (void)p; ram[a] = v; }
static uint8_t input(z80 *cpu, uint8_t port)
{
    (void)cpu;
    assert(port == 0x99 && status == 1);
    return fh;
}
static void output(z80 *cpu, uint8_t port, uint8_t value)
{
    (void)cpu;
    if (port == 0x9a) {
        ++palette;
        nonzero += value != 0;
    } else {
        assert(port == 0x99);
        if (!(controls++ & 1)) latch = value;
        else if (value == 0x8f) status = latch;
    }
}

static unsigned run(unsigned split, unsigned flag, unsigned phase)
{
    memset(ram, 0, sizeof ram);
    unsigned length = rom[0x17] + 256u * rom[0x18];
    assert(length <= 0x3c00);
    memcpy(ram + 0x8000, rom + 0x1e, length);
    ram[0xbaa4] = split;
    ram[0xed12] = phase;
    fh = flag;
    controls = palette = nonzero = status = 0;
    z80 cpu;
    z80_init(&cpu);
    cpu.read_byte = read_mem;
    cpu.write_byte = write_mem;
    cpu.port_in = input;
    cpu.port_out = output;
    cpu.pc = 0x9f0e; // cov_isr_src
    cpu.sp = 0xf000;
    for (int i = 0; cpu.pc && i < 256; ++i) z80_step(&cpu);
    assert(!cpu.pc && cpu.sp == 0xf002 && status == 0 && !(controls & 1));
    return palette;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file && fread(rom, 1, sizeof rom, file) == sizeof rom);
    fclose(file);
    assert(run(0, 1, 0) == 32 && nonzero == 0);
    assert(picoamp_guard_palette(rom));
    assert(!picoamp_guard_palette(rom));
    assert(run(0, 1, 0) == 0 && controls == 4 && ram[0xed12] == 0);
    assert(run(0, 1, 1) == 0 && ram[0xed12] == 1);
    assert(run(1, 1, 0) == 32 && ram[0xed12] == 1);
    assert(run(1, 0, 1) == 32 && ram[0xed12] == 0);
    assert(run(1, 0, 0) == 0);
    puts("PASS: inactive split with FH writes 32 zero bytes before fix, none after. Active split and frame recovery preserved.");
}
