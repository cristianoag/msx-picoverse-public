// Boot stub and INIT patches
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// OutRun WaveGame copies its RAM entry to CDB0h from ASCII8 bank 32, but
// jumps to CC70h after the splash. On warm boot those 320 intervening bytes
// can contain arbitrary instructions. Correct only this dump in staged PSRAM.
static void patch_outrun_wavegame(uint8_t *image, uint32_t size)
{
    if (size != 33u * 8192u) return;
    static const uint8_t sha1[20] = {
        0xa8, 0x24, 0x43, 0xe4, 0xe3, 0x40, 0x6c, 0xcc, 0x82, 0xa2,
        0x75, 0xfa, 0x86, 0x2c, 0xa9, 0xd8, 0xf8, 0x71, 0x28, 0x05
    };
    uint8_t digest[20];
    sha1_from_buffer(image, size, digest);
    if (memcmp(digest, sha1, sizeof(digest)) != 0) return;
    image[0x24] = 0xB0;
    image[0x25] = 0xCD;
}

// Per-ROM boot patch: the launched game's cartridge INIT is redirected through a
// small stub that applies the 50/60Hz and CPU speed options before jumping to the
// original entry point. The menu cannot do this itself because the warm RST 00h
// reset that boots the ROM re-initialises VDP R9 and returns the turbo R to Z80
// mode. The stub runs as the cartridge INIT with the BIOS in page 0, so the
// main-ROM calls below are valid.
//
//   50/60Hz : the current RG9SAV (0xFFE8) is read back, only bit 1 is flipped
//             (0 = 60Hz/NTSC, 1 = 50Hz/PAL) so the register's other bits survive,
//             and the BIOS WRTVDP entry (0x0047) applies it. On MSX2 WRTVDP
//             routes register 9 through the SUB-ROM, which performs the full
//             machine-correct update of the register and its shadow; a raw port
//             0x99 write does not, and had no effect on real hardware. This is
//             the sequence the Carnivore2 boot menu uses.
//   Turbo   : Panasonic switched-I/O device 8, port 0x41 bit 0 (0 = 5.37MHz),
//             then CIEL Expert3 turbo switch, port 0xB6 bit 7 (1 = turbo on). The
//             Panasonic jr skips only its own write, so the 0xB6 write always runs.
//   R800    : CHGCPU (0x0180) with A=0x81 (R800 ROM mode + turbo LED).
//
// Both CPU fragments re-verify the machine at run time (MSXVER for the turbo R,
// the port 0x40 read-back for Panasonic) because the quick-run path replays a
// stored option without the detail screen's machine check, and the microSD card
// may have been configured on a different computer.
//
// The stub is served by the Pico rather than hidden in the ROM's own padding.
// Earlier releases searched the image for a run of 0x00/0xFF big enough to hold
// the code, which fails on densely packed ROMs -- DSK2ROM images in particular,
// whose reachable block 0 may hold nothing longer than a 6-byte run. Instead the
// stub is now written straight over the bytes that follow the cartridge header,
// their previous contents are kept in boot_patch_saved[], and the Pico restores
// them the instant the MSX reads the stub's last byte. The MSX therefore sees
// the stub only while the BIOS is calling INIT; from the game's first
// instruction onwards the image is byte-for-byte original, so no padding is
// needed and any ROM can be patched. This mirrors how SofaRun applies the
// setting from outside the ROM image, adapted to a cartridge that has to survive
// the launch reset.
#define BOOT_STUB_MAX 32u

// Where the stub is written inside the image. Every cached mapper has image
// block 0 mapped at 0x4000 when the BIOS calls a page-1 INIT (ASCII8 resets all
// four 8 KB windows to block 0; the linear, Konami/Konami-SCC and ASCII16
// layouts all start with sequential blocks), so any offset below 8 KB is
// reachable at 0x4000 + offset, and 0x5FF0 is not a bank-switch address for any
// of them.
//
// The top of that 8 KB is used rather than the bytes just after the header.
// Offset 0x10 is the conventional cartridge entry-point area -- on a disk ROM,
// including everything DSK2ROM produces, it holds the driver jump table
// (INIHRD / INIENV / DRIVES / DSKIO / ...). The stub is only visible between
// being installed and the BIOS calling INIT, but during that window the BIOS may
// call one of those entries, which would run stub bytes as a driver routine.
// Nothing calls into the top of block 0 that early.
// The stub must lie wholly inside image block 0 (the first 8 KB). ASCII8 maps
// block 0 into every 8 KB window at reset, so image offset 0x2000 is not what
// follows 0x1FFF at the bus -- a stub straddling that boundary would run off
// into the wrong bytes. It is therefore anchored to end exactly at 0x2000,
// which also keeps it as far from the header entry points as block 0 allows.
#define BOOT_STUB_BLOCK0_END      0x2000u
#define BOOT_STUB_FALLBACK_OFFSET 16u

// Live state for the restore. `boot_patch_trigger_rel` is the image offset of the
// stub's final byte; read_rom_byte() compares against it on every cartridge read,
// so it is set to BOOT_PATCH_TRIGGER_OFF (an offset no read can produce) whenever
// no restore is pending.
#define BOOT_PATCH_TRIGGER_OFF 0xFFFFFFFFu
static volatile uint32_t boot_patch_trigger_rel = BOOT_PATCH_TRIGGER_OFF;
static uint8_t boot_patch_saved[BOOT_STUB_MAX];  // bytes the stub overwrote
static uint8_t boot_patch_saved_len = 0;
static uint8_t boot_patch_saved_init[2];         // original INIT vector
static uint8_t *boot_patch_image = NULL;         // writable cache the stub lives in
static uint32_t boot_patch_offset = 0;           // image offset the stub was written to

// Flash-resident: pure byte assembly, called once per launch, and kept out of SRAM.
static uint8_t __noinline build_boot_stub(uint8_t *stub, uint16_t orig_init)
{
    uint8_t n = 0;

    if (vdp_freq_launch != VDP_FREQ_DEFAULT)
    {
        uint8_t bitop = (vdp_freq_launch == VDP_FREQ_50HZ) ? 0xCFu : 0x8Fu; // set/res 1,a
        stub[n++] = 0x3Au; stub[n++] = 0xE8u; stub[n++] = 0xFFu;             // ld a,(0FFE8h) RG9SAV
        stub[n++] = 0xCBu; stub[n++] = bitop;                                // set 1,a / res 1,a
        stub[n++] = 0x47u;                                                   // ld b,a
        stub[n++] = 0x0Eu; stub[n++] = 0x09u;                                // ld c,9
        stub[n++] = 0xCDu; stub[n++] = 0x47u; stub[n++] = 0x00u;             // call 0047h WRTVDP
    }

    if (cpu_mode_launch == CPU_MODE_R800)
    {
        stub[n++] = 0x3Au; stub[n++] = 0x2Du; stub[n++] = 0x00u;             // ld a,(002Dh) MSXVER
        stub[n++] = 0xFEu; stub[n++] = 0x03u;                                // cp 3 (turbo R)
        stub[n++] = 0x20u; stub[n++] = 0x05u;                                // jr nz,+5
        stub[n++] = 0x3Eu; stub[n++] = 0x81u;                                // ld a,81h (R800 ROM + LED)
        stub[n++] = 0xCDu; stub[n++] = 0x80u; stub[n++] = 0x01u;             // call 0180h (CHGCPU)
    }
    else if (cpu_mode_launch == CPU_MODE_TURBO)
    {
        stub[n++] = 0x3Eu; stub[n++] = 0x08u;                                // ld a,8 (Matsushita id)
        stub[n++] = 0xD3u; stub[n++] = 0x40u;                                // out (40h),a
        stub[n++] = 0xDBu; stub[n++] = 0x40u;                                // in a,(40h)
        stub[n++] = 0xFEu; stub[n++] = 0xF7u;                                // cp ~8
        stub[n++] = 0x20u; stub[n++] = 0x04u;                                // jr nz,+4
        stub[n++] = 0x3Eu; stub[n++] = 0x80u;                                // ld a,80h (bit0=0 -> 5.37MHz)
        stub[n++] = 0xD3u; stub[n++] = 0x41u;                                // out (41h),a
        stub[n++] = 0x3Eu; stub[n++] = 0x80u;                                // ld a,80h (Expert3: bit7 = turbo on)
        stub[n++] = 0xD3u; stub[n++] = 0xB6u;                                // out (0B6h),a
    }

    stub[n++] = 0xC3u;                                                       // jp orig_init
    stub[n++] = (uint8_t)(orig_init & 0xFFu);
    stub[n++] = (uint8_t)(orig_init >> 8);
    return n;
}

// Drops any pending patch without touching the image. Called at the start of a
// launch so state left over from an earlier one can never arm a restore against
// a cache that has since been refilled with a different ROM.
static void __not_in_flash_func(boot_patch_disarm)(void)
{
    boot_patch_trigger_rel = BOOT_PATCH_TRIGGER_OFF;
    boot_patch_image = NULL;
    boot_patch_saved_len = 0;
}

// Puts the ROM image back exactly as it was: the bytes the stub overwrote and the
// original INIT vector. Called from read_rom_byte() the moment the MSX reads the
// stub's last byte, which is the high half of its `jp orig_init` operand -- the
// Z80 has the whole jump by then and never reads the stub again. Restoring the
// INIT vector too means a later soft reset re-runs the untouched game rather than
// jumping into bytes that are no longer a stub.
static void __not_in_flash_func(boot_patch_restore)(void)
{
    boot_patch_trigger_rel = BOOT_PATCH_TRIGGER_OFF;

    uint8_t *img = boot_patch_image;
    if (!img) return;

    for (uint8_t i = 0; i < boot_patch_saved_len; i++)
    {
        img[boot_patch_offset + i] = boot_patch_saved[i];
    }
    img[2] = boot_patch_saved_init[0];
    img[3] = boot_patch_saved_init[1];

    boot_patch_image = NULL;
    boot_patch_saved_len = 0;
}

static void __not_in_flash_func(apply_boot_patches)(uint8_t *img, uint32_t cached_len)
{
    boot_patch_disarm();

    if (vdp_freq_launch == VDP_FREQ_DEFAULT && cpu_mode_launch == CPU_MODE_DEFAULT) return;
    if (cached_len < 16u || img[0] != 'A' || img[1] != 'B') return;

    uint16_t orig_init = (uint16_t)img[2] | ((uint16_t)img[3] << 8);
    // The stub is served from page 1, which the BIOS only has mapped when it
    // calls an INIT that lives there. A page-2 INIT would run with page 1 still
    // holding RAM, so those ROMs are left alone.
    if (orig_init < 0x4000u || orig_init > 0x7FFFu) return;

    uint8_t stub[BOOT_STUB_MAX];
    uint8_t len = build_boot_stub(stub, orig_init);
    // Sit the stub against the end of block 0; fall back to just after the header
    // on images too small to reach it.
    uint32_t offset;
    if (cached_len >= BOOT_STUB_BLOCK0_END)
    {
        offset = BOOT_STUB_BLOCK0_END - (uint32_t)len;
    }
    else
    {
        offset = BOOT_STUB_FALLBACK_OFFSET;
        if (cached_len < offset + (uint32_t)len) return;
    }
    uint16_t stub_addr = (uint16_t)(0x4000u + offset);

    // Keep what the stub is about to cover, including the INIT vector, so the
    // image can be put back byte-for-byte once the stub has run.
    for (uint8_t i = 0; i < len; i++)
    {
        boot_patch_saved[i] = img[offset + i];
        img[offset + i] = stub[i];
    }
    boot_patch_saved_len = len;
    boot_patch_saved_init[0] = img[2];
    boot_patch_saved_init[1] = img[3];
    boot_patch_image = img;
    boot_patch_offset = offset;

    img[2] = (uint8_t)(stub_addr & 0xFFu);                                   // INIT vector -> stub
    img[3] = (uint8_t)(stub_addr >> 8);

    // Arm the restore on the stub's final byte. Set last so a read racing this
    // setup cannot see a trigger for a half-installed stub.
    boot_patch_trigger_rel = offset + (uint32_t)len - 1u;
}
