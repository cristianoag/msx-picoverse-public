// Replay a mapper write followed by one CPU read through the firmware loop.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "romdb/sha1.h"

typedef void (*handler_t)(uint16_t, uint8_t, void *);
static uint8_t rom[33 * 8192];
static uint16_t write_addr, read_addr;
static uint8_t value, result;

static void msx_pio_bus_init(void) {}
static void prepare_rom_source(uint32_t offset, bool cache, uint32_t limit,
                               const uint8_t **base, uint32_t *length)
{
    assert(offset == 0 && cache && limit == 0);
    *base = rom;
    *length = sizeof(rom);
}

#define __not_in_flash_func(name) name
#define __no_inline_not_in_flash_func(name) name
#define wavegame_active true
#define pio_get_read_serving_wavegame(fn, ctx) read_addr
#define pio_get_read_draining_writes(fn, ctx) read_addr
#define pio_drain_writes(fn, ctx) fn(write_addr, value, ctx)
#define read_rom_byte(base, offset) ((base)[offset])
#define pio_build_token(mapped, data) ((mapped) ? (data) : 0xff)
#define pio_sm_put_blocking(pio, sm, token) do { result = (token); return; } while (0)
#include "wavegame-banks.h"

static void test_boot(handler_t handler, uint8_t last, uint16_t entry)
{
    uint8_t regs[] = {0, 1, 2, 3};
    uint32_t size = (last + 1u) * 8192u;
    write_addr = 0x7000;
    read_addr = entry;
    value = last;
    banked8_loop(rom, size, regs, handler);
    assert(result == last);
    value = 2;
    banked8_loop(rom, size, regs, handler);
    assert(result == 2);
    assert(regs[0] == 0 && regs[2] == 2 && regs[3] == 3);
}

static void test_ascii(void)
{
    uint8_t regs[4] = {0};
    write_addr = 0x6800;
    read_addr = 0x6014;
    value = 32;
    banked8_loop(rom, sizeof(rom), regs, handle_ascii8_write);
    assert(result == 32);
    value = 2;
    banked8_loop(rom, sizeof(rom), regs, handle_ascii8_write);
    assert(result == 2 && !regs[0] && !regs[2] && !regs[3]);

    // A 264 KB ASCII16 image has only half of the last 16 KB bank.
    write_addr = 0x77ff;
    value = 16;
    read_addr = 0x9fff;
    loadrom_ascii16(0, true);
    assert(result == 32);
    read_addr = 0xa000;
    loadrom_ascii16(0, true);
    assert(result == 0xff);
    write_addr = 0x7000;
    value = 1;
    loadrom_ascii16(0, true);
    assert(result == 3);
    puts("PASS: ASCII8 bank 32 and ASCII16 partial final bank");
}

static void test_outrun(const char *path)
{
    static uint8_t expected[sizeof(rom)];
    if (path) {
        FILE *file = fopen(path, "rb");
        assert(file && fread(rom, 1, sizeof(rom), file) == sizeof(rom));
        assert(fgetc(file) == EOF);
        fclose(file);
        assert(rom[0x23] == 0xc3 && rom[0x24] == 0x70 && rom[0x25] == 0xcc);
        memcpy(expected, rom, sizeof(rom));
        expected[0x24] = 0xb0;
        expected[0x25] = 0xcd;
        patch_outrun_wavegame(rom, sizeof(rom));
        assert(memcmp(rom, expected, sizeof(rom)) == 0);
        puts("PASS: OutRun WaveGame jumps directly to the copied RAM code");
        rom[sizeof(rom) - 1] ^= 1;
    }
    memcpy(rom + 0x23, "\xc3\x70\xcc", 3);
    memcpy(expected, rom, sizeof(rom));
    patch_outrun_wavegame(rom, sizeof(rom));
    assert(memcmp(rom, expected, sizeof(rom)) == 0);
    puts("PASS: unrelated 264 KB image with the same jump left intact");
}

int main(int argc, char **argv)
{
    for (unsigned i = 0; i < 33; ++i)
        memset(rom + i * 8192, i, 8192);
    test_boot(handle_konami_write, 16, 0x6153);    // Castlevania
    test_boot(handle_konamiscc_write, 16, 0x6000); // F1-Spirit
    test_boot(handle_konamiscc_write, 32, 0x6000); // Gradius

    uint8_t regs[] = {0, 1, 2, 3};
    bank8_ctx_t ctx = { .bank_regs = regs };
    handle_konami_write(0x5fff, 9, &ctx);
    handle_konami_write(0x7fff, 4, &ctx);
    handle_konami_write(0x9fff, 5, &ctx);
    handle_konami_write(0xbfff, 6, &ctx);
    handle_konami_write(0xc000, 9, &ctx);
    assert(regs[0] == 0 && regs[1] == 4 && regs[2] == 5 && regs[3] == 6);
    puts("PASS: WaveGame Konami and Konami SCC appended banks and return");
    test_ascii();
    test_outrun(argc > 1 ? argv[1] : NULL);
    return 0;
}
