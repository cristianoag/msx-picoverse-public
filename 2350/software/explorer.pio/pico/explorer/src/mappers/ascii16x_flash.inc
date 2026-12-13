// ASCII16-X FlashROM device and microSD image
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// AMD-compatible FlashROM emulation for ASCII16-X (mapper 22)
// -----------------------------------------------------------------------
// ASCII16-X cartridges are built around an AMD/Spansion-compatible FlashROM
// (the ASCII-X XL 8MB uses an Infineon S29GL064S), and the mapper
// specification exposes it to the MSX: software can erase sectors and
// program bytes to keep save games, high scores or user created levels
// inside the cartridge.
//
// The emulation implements the command set the specification lists as the
// guaranteed minimum - autoselect, CFI query, chip erase, sector erase and
// byte program - plus the software reset.  Sector geometry follows the
// bottom-boot layout the specification documents: eight 8KB sectors
// followed by 64KB sectors.
//
// Addressing note: the S29GL064S is a x16 device wired in byte mode, which
// is what the MSX sees.  Commands are therefore decoded on *word* addresses
// (A-1 is ignored), so the unlock cycles land on byte addresses XAAAh/XAABh
// and X554h/X555h, and the CFI query on X0AAh/X0ABh.  The autoselect
// identifiers and the CFI records likewise sit at word offsets, so the MSX
// reads them at even byte addresses with the word's high byte in between.
// Array data itself is plain byte addressed.
//
// The flash array lives in external PSRAM with the bank cache in front of
// it, so MSX reads still come from the cache while programmed data survives
// bank switches.  The array is mirrored to a byte exact .FLA image on the
// microSD card, written back from Core 0 in small chunks during bus-idle
// gaps so persistence works with every audio profile.

#define FLASH_BOOT_SECTORS      8u        // Number of small boot sectors
#define FLASH_BOOT_SECTOR_SIZE  0x2000u   // 8 KB each
#define FLASH_MAIN_SECTOR_SIZE  0x10000u  // 64 KB for the rest of the device
#define FLASH_ERASE_CHUNK       64u       // Bytes cleared per bus iteration
#define FLASH_CFI_WORDS         0x52u     // CFI records span word 10h-51h

// Command cycle word addresses (byte address >> 1).
#define FLASH_CMD_WORD_AAA      0x555u    // Unlock cycle 1 and command cycle
#define FLASH_CMD_WORD_555      0x2AAu    // Unlock cycle 2
#define FLASH_CMD_WORD_CFI      0x55u     // CFI query (low 8 bits only)

// Largest device the firmware will emulate. With the PSRAM pool reclaimed
// for the array this covers the full 8MB the ASCII-X XL cartridges provide.
#define FLASH_MAX_ARRAY_SIZE    (8u * 1024u * 1024u)

// Persistence granularity and pacing.
#define FLASH_SD_BLOCK_SHIFT    12u
#define FLASH_SD_BLOCK_SIZE     (1u << FLASH_SD_BLOCK_SHIFT)
#define FLASH_SD_MAX_BLOCKS     (FLASH_MAX_ARRAY_SIZE / FLASH_SD_BLOCK_SIZE)
#define FLASH_SD_MAP_WORDS      (FLASH_SD_MAX_BLOCKS / 32u)
// The MSX must leave the flash alone this long before a write-back starts,
// so a burst of byte programs collapses into one pass over the card.
#define FLASH_SD_QUIET_US       250000u
// Minimum spacing between card writes. Core 0 stalls the MSX in /WAIT for
// the duration of each one, so they are paced to leave the bus usable.
#define FLASH_SD_WRITE_GAP_US   4000u
// Consecutive idle passes of the bus loop required before a card write may
// start. A card write blocks Core 0 for milliseconds, which a game running
// its code from the cartridge measures as an enormously stretched access -
// "too slow VDP access" and similar checks trip on exactly that. While the
// MSX is executing from ROM the loop never spins this long, so write-back
// waits for the RAM-resident save routine the specification mandates.
#define FLASH_SD_BUS_QUIET_SPINS 20000u

typedef enum {
    FLASH_IDLE = 0,       // Normal read mode
    FLASH_UNLOCK1,        // Received AAh at word 555h
    FLASH_UNLOCK2,        // Received 55h at word 2AAh
    FLASH_BYTE_PGM,       // Received A0h at word 555h â€“ next write programs
    FLASH_ERASE_SETUP,    // Received 80h at word 555h â€“ awaiting second unlock
    FLASH_ERASE_UNLOCK1,  // Received AAh at word 555h (second unlock cycle)
    FLASH_ERASE_UNLOCK2,  // Received 55h at word 2AAh (second unlock cycle)
    FLASH_AUTOSELECT,     // Received 90h â€“ reads return device identifiers
    FLASH_CFI,            // Received 98h â€“ reads return the CFI records
} flash_cmd_state_t;

typedef enum {
    FLASH_STORE_OFF = 0,  // No card backing; flash emulation is volatile
    FLASH_STORE_READY,    // Image file open, write-back active
} flash_store_state_t;

typedef struct {
    uint16_t          bank_regs[2];
    bank_cache_t      cache;
    flash_cmd_state_t flash_state;

    uint8_t          *array;       // Flash array in PSRAM (NULL = read-only)
    uint32_t          array_size;  // Emulated device size in bytes

    bool              erase_active; // Chunked erase in progress
    uint32_t          erase_pos;
    uint32_t          erase_end;
    uint8_t           status_toggle;

    // Hot-path gates. The bus loop is latency critical: anything it does per
    // iteration widens the /WAIT stretch on every cartridge access, which
    // timing-sensitive games measure and reject. These two flags let the
    // common case run exactly like the read-only mapper, with one load and
    // one branch, instead of testing each condition separately.
    uint8_t           read_special;  // Reads must return status/ID/CFI data
    uint8_t           idle_work;     // Erase or card write-back still pending

    uint16_t          cfi[FLASH_CFI_WORDS];

    // microSD write-back
    flash_store_state_t store;
    uint32_t          dirty_map[FLASH_SD_MAP_WORDS];
    bool              dirty_pending;
    uint32_t          dirty_stamp_us;
    uint32_t          last_write_us;
} ascii16x_flash_state_t;

// The one emulated FlashROM: the plain ASC16X-FR loop and the audio loops
// (external SCC, SFG, MSX-MUSIC and the FM chips) all serve this device.
static ascii16x_flash_state_t fr_state;
static const char *fr_rom_name;    // launched entry's name, keys the .FLA image
static uint32_t fr_idle_spins;     // idle bus passes since the last cartridge access
static FIL  flash_image_fil;
static char flash_image_path[SD_PATH_MAX];
static uint8_t flash_image_chunk[FLASH_SD_BLOCK_SIZE];

// Refresh the bus-loop gates. Called from every place that changes the
// command state, the erase state or the dirty queue.
static inline void __not_in_flash_func(flash_update_gates)(ascii16x_flash_state_t *st)
{
    st->read_special = (uint8_t)(st->erase_active ||
                                 st->flash_state == FLASH_AUTOSELECT ||
                                 st->flash_state == FLASH_CFI);
    st->idle_work    = (uint8_t)(st->erase_active || st->dirty_pending);
}

// Resolve the flash offset a bus address maps to through the mapper.
static inline uint32_t __not_in_flash_func(flash_bus_offset)(
    ascii16x_flash_state_t *st, uint16_t addr)
{
    uint8_t page_idx = ((addr >> 14) & 0x01u) ? 0u : 1u;
    uint32_t bank = bcache_norm_bank(&st->cache, st->bank_regs[page_idx]);
    return (bank << 14) | (uint32_t)(addr & 0x3FFFu);
}

static inline void __not_in_flash_func(flash_mark_dirty)(
    ascii16x_flash_state_t *st, uint32_t offset, uint32_t length)
{
    if (st->store == FLASH_STORE_OFF || length == 0u || offset >= st->array_size)
        return;

    if (offset + length > st->array_size)
        length = st->array_size - offset;

    uint32_t first = offset >> FLASH_SD_BLOCK_SHIFT;
    uint32_t last  = (offset + length - 1u) >> FLASH_SD_BLOCK_SHIFT;
    if (last >= FLASH_SD_MAX_BLOCKS)
        last = FLASH_SD_MAX_BLOCKS - 1u;

    for (uint32_t b = first; b <= last; b++)
        st->dirty_map[b >> 5] |= 1u << (b & 31u);

    st->dirty_stamp_us = time_us_32();
    st->dirty_pending = true;
}

// Sector containing a given flash offset, clipped to the array.
static inline void __not_in_flash_func(flash_sector_bounds)(
    ascii16x_flash_state_t *st, uint32_t off, uint32_t *base, uint32_t *end)
{
    uint32_t boot_span = FLASH_BOOT_SECTORS * FLASH_BOOT_SECTOR_SIZE;

    if (off < boot_span)
        *base = off & ~(FLASH_BOOT_SECTOR_SIZE - 1u);
    else
        *base = off & ~(FLASH_MAIN_SECTOR_SIZE - 1u);

    uint32_t size = (off < boot_span) ? FLASH_BOOT_SECTOR_SIZE : FLASH_MAIN_SECTOR_SIZE;
    uint32_t stop = *base + size;
    *end = (stop > st->array_size) ? st->array_size : stop;
}

// Program one byte. Flash can only clear bits, so the value is ANDed in.
// The backing array and any cached copy of the bank are both updated. The
// presented flash of plain ASC16X has no array: the cached copy alone takes the
// write, which is what ROMs that probe the chip by programming a byte and
// reading it back need; it is lost when the bank leaves the cache, never saved.
static inline void __not_in_flash_func(flash_program_byte)(
    ascii16x_flash_state_t *st, uint32_t off, uint8_t data)
{
    if (off >= st->array_size)
        return;

    if (st->array != NULL)
    {
        st->array[off] &= data;
        flash_mark_dirty(st, off, 1u);
    }

    int8_t slot = bcache_find(&st->cache, (uint16_t)(off >> 14));
    if (slot >= 0)
        st->cache.slot_base[(uint32_t)slot * st->cache.slot_size + (off & 0x3FFFu)] &= data;
}

// Advance a running erase by one chunk. Called between bus cycles so the
// MSX keeps being serviced while the "chip" is busy.
static inline void __not_in_flash_func(flash_service_erase)(ascii16x_flash_state_t *st)
{
    if (!st->erase_active)
        return;

    uint32_t pos = st->erase_pos;
    uint32_t in_bank = pos & 0x3FFFu;
    uint32_t n = 0x4000u - in_bank;          // never cross a 16KB bank
    if (n > FLASH_ERASE_CHUNK)
        n = FLASH_ERASE_CHUNK;
    if (pos + n > st->erase_end)
        n = st->erase_end - pos;

    if (st->array != NULL)
    {
        memset(st->array + pos, 0xFFu, n);
        flash_mark_dirty(st, pos, n);
    }

    // The presented flash of plain ASC16X has no array: the cached copy alone
    // is erased, so the polling that follows an erase sees FFh.
    int8_t slot = bcache_find(&st->cache, (uint16_t)(pos >> 14));
    if (slot >= 0)
        memset(&st->cache.slot_base[(uint32_t)slot * st->cache.slot_size + in_bank], 0xFFu, n);

    st->erase_pos = pos + n;
    if (st->erase_pos >= st->erase_end)
    {
        st->erase_active = false;
        flash_update_gates(st);
    }
}

static inline void __not_in_flash_func(flash_start_erase)(
    ascii16x_flash_state_t *st, uint32_t base, uint32_t end)
{
    if (end <= base)
        return;
    st->erase_pos = base;
    st->erase_end = end;
    st->erase_active = true;
}

// Autoselect data. Byte-mode identifiers of the S29GL064S the ASCII-X
// cartridges are built with; every sector reports as unprotected. The
// device is x16, so each identifier is a word the MSX reads as two
// consecutive byte addresses.
static inline uint8_t __not_in_flash_func(flash_autoselect_byte)(uint16_t addr)
{
    uint16_t word;

    switch ((addr >> 1) & 0x0Fu)
    {
        case 0x00u: word = 0x0001u; break;  // Manufacturer: AMD / Spansion / Infineon
        case 0x01u: word = 0x227Eu; break;  // Device ID cycle 1
        case 0x02u: word = 0x0000u; break;  // Sector protection: unprotected
        case 0x0Eu: word = 0x2210u; break;  // Device ID cycle 2: 64 Mbit density
        case 0x0Fu: word = 0x2201u; break;  // Device ID cycle 3: bottom boot
        default:    word = 0x0000u; break;
    }

    return (addr & 1u) ? (uint8_t)(word >> 8) : (uint8_t)word;
}

// Read one byte of the CFI records. The records are 8-bit values held in
// the low half of each word, so odd byte addresses read back as zero.
static inline uint8_t __not_in_flash_func(flash_cfi_byte)(
    ascii16x_flash_state_t *st, uint16_t addr)
{
    if (addr & 1u)
        return 0x00u;

    uint16_t index = (addr >> 1) & 0x00FFu;
    return (index < FLASH_CFI_WORDS) ? (uint8_t)st->cfi[index] : 0x00u;
}

// Build the CFI records for the emulated device size. Indices are word
// offsets, which is how the CFI specification numbers them.
static void __not_in_flash_func(flash_build_cfi)(ascii16x_flash_state_t *st)
{
    uint16_t *cfi = st->cfi;
    memset(cfi, 0, sizeof(st->cfi));

    cfi[0x10] = 'Q'; cfi[0x11] = 'R'; cfi[0x12] = 'Y';
    cfi[0x13] = 0x02;                      // Primary command set: AMD/Fujitsu
    cfi[0x15] = 0x40;                      // Primary extended table at 40h
    cfi[0x1B] = 0x27;                      // Vcc min 2.7 V
    cfi[0x1C] = 0x36;                      // Vcc max 3.6 V
    cfi[0x1F] = 0x06;                      // Typical byte program: 2^6 us
    cfi[0x20] = 0x00;                      // No buffered programming
    cfi[0x21] = 0x09;                      // Typical sector erase: 2^9 ms
    cfi[0x22] = 0x13;                      // Typical chip erase: 2^19 ms
    cfi[0x23] = 0x03;                      // Max byte program: 2^3 x typical
    cfi[0x24] = 0x00;                      // No buffered programming
    cfi[0x25] = 0x03;                      // Max sector erase: 2^3 x typical
    cfi[0x26] = 0x02;                      // Max chip erase: 2^2 x typical

    uint8_t size_log2 = 0;
    while ((1u << size_log2) < st->array_size)
        size_log2++;
    cfi[0x27] = size_log2;                 // Device size: 2^n bytes
    cfi[0x28] = 0x00; cfi[0x29] = 0x00;    // Interface: x8 only
    // Byte program is the only write command implemented, so no write
    // buffer is advertised and software cannot pick a buffered algorithm.
    cfi[0x2A] = 0x00;

    uint32_t boot_span = FLASH_BOOT_SECTORS * FLASH_BOOT_SECTOR_SIZE;
    if (st->array_size > boot_span)
    {
        uint32_t main_blocks = (st->array_size - boot_span) / FLASH_MAIN_SECTOR_SIZE;
        cfi[0x2C] = 0x02;                                    // Two erase regions
        cfi[0x2D] = FLASH_BOOT_SECTORS - 1u;                 // 8 x 8KB
        cfi[0x2F] = (uint16_t)(FLASH_BOOT_SECTOR_SIZE >> 8); // Size in 256-byte units
        cfi[0x31] = (uint16_t)((main_blocks - 1u) & 0xFFu);  // n x 64KB
        cfi[0x32] = (uint16_t)((main_blocks - 1u) >> 8);
        cfi[0x34] = (uint16_t)(FLASH_MAIN_SECTOR_SIZE >> 16);
    }
    else
    {
        uint32_t boot_blocks = st->array_size / FLASH_BOOT_SECTOR_SIZE;
        cfi[0x2C] = 0x01;
        cfi[0x2D] = (uint16_t)((boot_blocks - 1u) & 0xFFu);
        cfi[0x2E] = (uint16_t)((boot_blocks - 1u) >> 8);
        cfi[0x2F] = (uint16_t)(FLASH_BOOT_SECTOR_SIZE >> 8);
    }

    cfi[0x40] = 'P'; cfi[0x41] = 'R'; cfi[0x42] = 'I';
    cfi[0x43] = '1'; cfi[0x44] = '3';      // Extended table revision 1.3
    // Everything else in the primary extended table stays zero: no erase
    // suspend, no sector protection and no burst or page mode, none of
    // which this emulation implements.
    cfi[0x4F] = 0x02;                      // Bottom boot sector device
}

// Process a bus write through the AMD flash command state machine.
static inline void __not_in_flash_func(flash_process_write)(
    ascii16x_flash_state_t *st, uint16_t addr, uint8_t data)
{
    // A real device ignores commands while an embedded erase is running.
    // Accepting them here would let a program corrupt the sector being
    // erased, or let a second erase abandon the one in progress.
    if (st->erase_active)
        return;

    // Command cycles are decoded on the word address, so the lowest byte
    // address bit is a don't-care (byte mode A-1).
    uint16_t cmd_word = (uint16_t)((addr >> 1) & 0x07FFu);

    // F0h always returns the device to read mode, and a CFI query needs no
    // unlock sequence, so both are accepted from any read-mode state.
    if (data == 0xF0u &&
        (st->flash_state == FLASH_IDLE || st->flash_state == FLASH_AUTOSELECT ||
         st->flash_state == FLASH_CFI))
    {
        st->flash_state = FLASH_IDLE;
        return;
    }

    if (data == 0x98u && (cmd_word & 0x00FFu) == FLASH_CMD_WORD_CFI &&
        (st->flash_state == FLASH_IDLE || st->flash_state == FLASH_AUTOSELECT))
    {
        st->flash_state = FLASH_CFI;
        return;
    }

    switch (st->flash_state)
    {
        case FLASH_IDLE:
        case FLASH_AUTOSELECT:
        case FLASH_CFI:
            if (cmd_word == FLASH_CMD_WORD_AAA && data == 0xAAu)
                st->flash_state = FLASH_UNLOCK1;
            break;

        case FLASH_UNLOCK1:
            if (cmd_word == FLASH_CMD_WORD_555 && data == 0x55u)
                st->flash_state = FLASH_UNLOCK2;
            else
                st->flash_state = FLASH_IDLE;
            break;

        case FLASH_UNLOCK2:
            if (cmd_word == FLASH_CMD_WORD_AAA)
            {
                switch (data)
                {
                    case 0xA0u: st->flash_state = FLASH_BYTE_PGM;     break;
                    case 0x80u: st->flash_state = FLASH_ERASE_SETUP;  break;
                    case 0x90u: st->flash_state = FLASH_AUTOSELECT;   break;
                    default:    st->flash_state = FLASH_IDLE;         break;
                }
            }
            else
                st->flash_state = FLASH_IDLE;
            break;

        case FLASH_BYTE_PGM:
            flash_program_byte(st, flash_bus_offset(st, addr), data);
            st->flash_state = FLASH_IDLE;
            break;

        case FLASH_ERASE_SETUP:
            if (cmd_word == FLASH_CMD_WORD_AAA && data == 0xAAu)
                st->flash_state = FLASH_ERASE_UNLOCK1;
            else
                st->flash_state = FLASH_IDLE;
            break;

        case FLASH_ERASE_UNLOCK1:
            if (cmd_word == FLASH_CMD_WORD_555 && data == 0x55u)
                st->flash_state = FLASH_ERASE_UNLOCK2;
            else
                st->flash_state = FLASH_IDLE;
            break;

        case FLASH_ERASE_UNLOCK2:
            if (data == 0x30u)
            {
                uint32_t base, end;
                flash_sector_bounds(st, flash_bus_offset(st, addr), &base, &end);
                flash_start_erase(st, base, end);
            }
            else if (data == 0x10u && cmd_word == FLASH_CMD_WORD_AAA)
            {
                flash_start_erase(st, 0u, st->array_size);
            }
            st->flash_state = FLASH_IDLE;
            break;
    }
}

static inline void __not_in_flash_func(handle_ascii16x_flash_write)(uint16_t addr, uint8_t data, void *ctx)
{
    ascii16x_flash_state_t *st = (ascii16x_flash_state_t *)ctx;

    // Feed every write to the flash command state machine first, so a cycle
    // that also hits a bank register resolves against the bank that was
    // selected when the MSX issued it, as it would on real hardware.
    flash_process_write(st, addr, data);
    flash_update_gates(st);

    uint16_t bank = 0;
    uint8_t page = 0xFFu;
    ascii16x_decode_bank_write(addr, data, &bank, &page);
    if (page > 1u) return;

    st->bank_regs[page] = bank;
    st->cache.page_slot[page] = bcache_ensure(&st->cache, bank);
}

// -----------------------------------------------------------------------
// microSD image backing
// -----------------------------------------------------------------------
// The image is a byte exact copy of the emulated flash with no header, so
// it can be pulled off the card and inspected or used as a ROM image. It is
// matched to the running cartridge by name and size only.
static void flash_store_build_path(const char *rom_name)
{
    static const char reserved[] = "\\/:*?\"<>|";

    size_t out = 0;
    flash_image_path[out++] = '/';

    for (size_t i = 0; rom_name[i] != '\0' && i < ROM_NAME_MAX; i++)
    {
        if (out >= sizeof(flash_image_path) - 5u)
            break;

        char c = rom_name[i];
        if ((unsigned char)c < 0x20u || strchr(reserved, c) != NULL)
            c = '_';
        flash_image_path[out++] = c;
    }

    // Trailing dots and spaces are not valid in FAT names.
    while (out > 1u && (flash_image_path[out - 1u] == ' ' || flash_image_path[out - 1u] == '.'))
        out--;

    if (out == 1u)
        flash_image_path[out++] = 'F';

    memcpy(&flash_image_path[out], ".FLA", 5u);
}

// Restore a previously saved image, or arm lazy creation of a new one.
// Runs before the bus is live, so the blocking read here is safe.
static void __no_inline_not_in_flash_func(flash_store_open)(
    ascii16x_flash_state_t *st, const char *rom_name)
{
    st->store = FLASH_STORE_OFF;

    if (st->array == NULL || !sd_mount_card())
        return;

    flash_store_build_path(rom_name);

    // An existing image of the expected size is the saved cartridge flash.
    // Anything else (missing, truncated, grown) is discarded and the array
    // keeps the ROM the cartridge shipped with.
    if (f_open(&flash_image_fil, flash_image_path, FA_READ | FA_WRITE) == FR_OK)
    {
        if (f_size(&flash_image_fil) == (FSIZE_t)st->array_size)
        {
            // Read the file once to confirm it is entirely readable, and only
            // then copy it over the array. An SD-loaded ROM is staged in the
            // very region the array occupies, so a restore that failed half
            // way through would destroy the cartridge contents with no second
            // copy left to rebuild them from.
            bool ok = true;
            for (uint32_t off = 0; off < st->array_size; off += FLASH_SD_BLOCK_SIZE)
            {
                uint32_t n = st->array_size - off;
                if (n > FLASH_SD_BLOCK_SIZE) n = FLASH_SD_BLOCK_SIZE;

                UINT br = 0;
                sd_activity_note();
                if (f_read(&flash_image_fil, flash_image_chunk, (UINT)n, &br) != FR_OK || br != n)
                {
                    ok = false;
                    break;
                }
            }

            if (ok && f_lseek(&flash_image_fil, 0) == FR_OK)
            {
                for (uint32_t off = 0; off < st->array_size; off += FLASH_SD_BLOCK_SIZE)
                {
                    uint32_t n = st->array_size - off;
                    if (n > FLASH_SD_BLOCK_SIZE) n = FLASH_SD_BLOCK_SIZE;

                    UINT br = 0;
                    sd_activity_note();
                    if (f_read(&flash_image_fil, st->array + off, (UINT)n, &br) != FR_OK || br != n)
                    {
                        ok = false;
                        break;
                    }
                }

                if (ok)
                {
                    st->store = FLASH_STORE_READY;
                    return;
                }
            }
        }
        f_close(&flash_image_fil);
    }

    // No usable image yet. Create the whole thing now, while the MSX is still
    // held in /WAIT by the caller. Deferring this until the game programs the
    // flash does not work: the file has to be opened with FA_CREATE_ALWAYS,
    // which truncates it to zero immediately, and the remaining blocks can
    // only be written while the bus is idle - a running game never idles that
    // long, so the card was left holding an empty file that the next boot then
    // rejected for having the wrong size.
    if (f_open(&flash_image_fil, flash_image_path,
               FA_CREATE_ALWAYS | FA_READ | FA_WRITE) != FR_OK)
        return;

    for (uint32_t off = 0; off < st->array_size; off += FLASH_SD_BLOCK_SIZE)
    {
        uint32_t n = st->array_size - off;
        if (n > FLASH_SD_BLOCK_SIZE) n = FLASH_SD_BLOCK_SIZE;

        memcpy(flash_image_chunk, st->array + off, n);

        UINT written = 0;
        sd_activity_note();
        if (f_write(&flash_image_fil, flash_image_chunk, (UINT)n, &written) != FR_OK ||
            written != n)
        {
            f_close(&flash_image_fil);
            f_unlink(flash_image_path);
            return;
        }
    }

    if (f_sync(&flash_image_fil) != FR_OK)
    {
        f_close(&flash_image_fil);
        f_unlink(flash_image_path);
        return;
    }

    st->store = FLASH_STORE_READY;
}


// Write back one dirty block. Returns true if a block was written.
static bool __not_in_flash_func(flash_store_flush_step)(ascii16x_flash_state_t *st)
{
    for (uint32_t w = 0; w < FLASH_SD_MAP_WORDS; w++)
    {
        uint32_t bits = st->dirty_map[w];
        if (bits == 0u) continue;

        uint32_t bit = (uint32_t)__builtin_ctz(bits);
        uint32_t block = (w << 5) + bit;
        uint32_t off = block << FLASH_SD_BLOCK_SHIFT;

        // Clear before copying out: a program that lands while the block is
        // in flight sets the bit again and is written on the next pass.
        st->dirty_map[w] &= ~(1u << bit);

        if (off >= st->array_size)
            return false;

        uint32_t n = st->array_size - off;
        if (n > FLASH_SD_BLOCK_SIZE) n = FLASH_SD_BLOCK_SIZE;

        memcpy(flash_image_chunk, st->array + off, n);

        UINT written = 0;
        sd_activity_note();
        if (f_lseek(&flash_image_fil, (FSIZE_t)off) != FR_OK ||
            f_write(&flash_image_fil, flash_image_chunk, (UINT)n, &written) != FR_OK ||
            written != n)
        {
            // Put it back so a transient card error does not lose the save.
            st->dirty_map[w] |= 1u << bit;
            st->dirty_pending = true;
            st->dirty_stamp_us = time_us_32();
            return true;
        }

        return true;
    }

    // Nothing left: commit the directory entry and stop.
    f_sync(&flash_image_fil);
    st->dirty_pending = false;
    return false;
}

// Called from the bus loop whenever the MSX is not asking for anything.
// Performs at most one card operation per call and only after the flash has
// been quiet, so the /WAIT stretch each write causes stays spread out.
static inline void __not_in_flash_func(flash_store_service)(ascii16x_flash_state_t *st)
{
    if (!st->dirty_pending || st->erase_active)
        return;
    if (st->store == FLASH_STORE_OFF)
        return;

    uint32_t now = time_us_32();
    if ((now - st->dirty_stamp_us) < FLASH_SD_QUIET_US)
        return;
    if ((now - st->last_write_us) < FLASH_SD_WRITE_GAP_US)
        return;

    st->last_write_us = now;

    (void)flash_store_flush_step(st);

    flash_update_gates(st);
}

// Builds the device for the launched entry: the array in PSRAM, the bank
// cache, the CFI records and the .FLA image sync. Runs once, with the MSX
// still held in /WAIT. writable (ASC16X-FR) always gets a real array, and
// fails (returns false) when none fits. Plain ASC16X asks for none: the device
// is only presented: programs and erases reach the bank cache alone, so they read back but are never kept (fr_state.array is NULL).
// Also returns false when not even the bank cache fits; the caller then serves
// the ROM read-only.
//
// The FM chip profiles borrow the OPLL table arena and reserve the top of the
// PSRAM (fr_arena_busy, psram_mgr.reserved_top). The bank cache then takes the
// arena beyond the chip's own 32 KB (a few slots, still internal SRAM) and a
// writable array cannot grow into the reserved top: that lowers the largest
// ASC16X-FR from 8 MB to 4 MB. MSX-MUSIC owns the arena outright, so there the
// cache lives in PSRAM.
static bool __attribute__((noinline)) ascii16x_flash_setup(uint32_t offset, const char *rom_name, bool writable)
{
    ascii16x_flash_state_t *const st = &fr_state;
    memset(st, 0, sizeof(*st));

    const uint8_t *rom_base;
    uint32_t available_length;

    prepare_rom_source(offset, false, 0u, &rom_base, &available_length);

    // The bank cache normally lives in internal SRAM borrowed from the OPLL
    // table. Claim it before the array so we know whether PSRAM has to be
    // reserved for a cache as well.
    uint8_t *cache_store = ascii16x_borrow_sram_cache();
    uint8_t cache_slots = (uint8_t)ASCII16X_SRAM_SLOTS;
    if (cache_store == NULL)
        cache_store = ascii16x_borrow_chip_arena_cache(&cache_slots);
    uint32_t cache_reserve = (cache_store != NULL) ? 0u : CACHE_SIZE;

    // Size the emulated device like the real thing: a power of two at least
    // as large as the cartridge ROM, so banks past the end of the ROM read
    // as erased (FFh) and out-of-range bank numbers wrap at the device size.
    uint32_t cap = FLASH_MAX_ARRAY_SIZE - cache_reserve - psram_mgr.reserved_top;
    uint32_t array_size = FLASH_MAIN_SECTOR_SIZE;
    while (array_size < active_rom_size && (array_size << 1) <= cap)
        array_size <<= 1;

    // A writable device has to hold the whole ROM. When the PSRAM cannot take
    // an array that large (an 8MB ROM next to the OPL4's sample RAM, say) an
    // ASC16X-FR cannot run: it must always save, so it never degrades into a
    // device that drops writes.
    if (writable && array_size >= active_rom_size)
    {
        // An SD-loaded ROM is already staged in the writable 4MB PSRAM region,
        // so that copy becomes the flash array directly. A flash-resident ROM
        // has to be copied into a region of its own first, which reclaims the
        // PSRAM pool (see psram_prepare_flash_region).
        if (rom_data_in_ram && rom_data == sd_rom_region.ptr && array_size <= sd_rom_region.size)
        {
            st->array = sd_rom_region.ptr;
            if (active_rom_size < array_size)
                memset(st->array + active_rom_size, 0xFFu, array_size - active_rom_size);
        }
        else if (!rom_data_in_ram && psram_prepare_flash_region(array_size))
        {
            st->array = flash_region.ptr;
            uint32_t copied = (active_rom_size < array_size) ? active_rom_size : array_size;
            memcpy(st->array, rom_data + offset, copied);
            if (copied < array_size)
                memset(st->array + copied, 0xFFu, array_size - copied);
        }
    }

    if (writable && st->array == NULL)
        return false;

    const uint8_t *source;
    uint32_t source_length;
    if (st->array != NULL)
    {
        source = st->array;
        source_length = array_size;
    }
    else
    {
        // Plain ASC16X: the flash is only presented, the ROM itself is read
        // through the cache.
        array_size = FLASH_MAIN_SECTOR_SIZE;
        while (array_size < active_rom_size && array_size < FLASH_MAX_ARRAY_SIZE)
            array_size <<= 1;
        source = rom_data + offset;
        source_length = active_rom_size;
    }
    st->array_size = array_size;

    // The array may have reclaimed the pool, so a PSRAM-backed bank cache has
    // to be allocated after it.
    if (cache_store == NULL)
    {
        if (!psram_prepare_rom_cache())
            return false;
        cache_store = rom_sram;
        cache_slots = (uint8_t)(CACHE_SIZE / ASCII16X_SLOT_SIZE);
    }

    // Restore a saved image (or arm creation of one) while the MSX is still
    // held in /WAIT by the caller, so the bank cache below is never filled
    // from a half-restored array. Does nothing without an array.
    flash_store_open(st, rom_name);

    flash_build_cfi(st);

    bcache_init(&st->cache, ASCII16X_SLOT_SIZE, 2, source, source_length,
                cache_store, cache_slots);
    bcache_prefill(&st->cache);

    st->cache.page_slot[0] = bcache_find(&st->cache, 0);
    st->cache.page_slot[1] = st->cache.page_slot[0];

    rom_cached_size = 0;

    flash_update_gates(st);
    return true;
}

// Bus-side view of the device, shared by the plain loop below and the audio
// loops. Only 0x4000-0xBFFF answers; everything else is released.
static inline bool __not_in_flash_func(fr_read_byte)(ascii16x_flash_state_t *st, uint16_t addr, uint8_t *data)
{
    *data = 0xFFu;
    if (addr < 0x4000u || addr > 0xBFFFu)
        return false;

    if (st->read_special)
    {
        if (st->erase_active)
        {
            // Busy status: DQ7 low, DQ6 toggling, DQ3 set (erase timer
            // expired). Any read of the device reports it while erasing.
            st->status_toggle ^= 0x40u;
            *data = 0x08u | st->status_toggle;
        }
        else if (st->flash_state == FLASH_AUTOSELECT)
        {
            *data = flash_autoselect_byte(addr);
        }
        else
        {
            *data = flash_cfi_byte(st, addr);
        }
    }
    else
    {
        uint8_t page_idx = ((addr >> 14) & 0x01u) ? 0u : 1u;
        int8_t slot = st->cache.page_slot[page_idx];
        if (slot >= 0)
            *data = st->cache.slot_base[(uint32_t)slot * st->cache.slot_size + (addr & 0x3FFFu)];
    }
    return true;
}

// Out-of-line entry points for the audio loops (one copy in SRAM, not one per loop).
static bool __no_inline_not_in_flash_func(fr_game_read)(uint16_t addr, uint8_t *data)
{
    return fr_read_byte(&fr_state, addr, data);
}

static void __no_inline_not_in_flash_func(fr_game_write)(uint16_t addr, uint8_t data)
{
    fr_idle_spins = 0;
    handle_ascii16x_flash_write(addr, data, &fr_state);
}

// Erase steps and card write-back for the audio loops, which call it when
// fr_state.idle_work is set: with bus_busy after answering a read (only an
// erase keeps moving), otherwise on an idle pass (a card write also waits for
// the bus to stay quiet).
static void __no_inline_not_in_flash_func(fr_service)(bool bus_busy)
{
    ascii16x_flash_state_t *st = &fr_state;
    if (st->erase_active)
    {
        flash_service_erase(st);
        return;
    }
    if (bus_busy)
    {
        fr_idle_spins = 0;
        return;
    }
    if (++fr_idle_spins > FLASH_SD_BUS_QUIET_SPINS)
    {
        fr_idle_spins = 0;
        flash_store_service(st);
    }
}

// -----------------------------------------------------------------------
// loadrom_ascii16x_flash - ASCII16-X with the FlashROM device (mappers 12 and 22)
// -----------------------------------------------------------------------
// writable (mapper 22) keeps programs and erases and syncs the .FLA image;
// without it (plain mapper 12) the chip is only presented, for ROMs that probe
// for it before saving, and nothing is kept beyond the bank cache.
void __no_inline_not_in_flash_func(loadrom_ascii16x_flash)(uint32_t offset, bool cache_enable,
                                                           const char *rom_name, bool writable)
{
    if (!ascii16x_flash_setup(offset, rom_name, writable))
    {
        // No writable array (ASC16X-FR) or not even the bank cache (ASC16X):
        // fall back to the plain read-only mapper rather than leaving the
        // cartridge dead.
        loadrom_ascii16x(offset, cache_enable);
        return;
    }

    ascii16x_flash_state_t *const st = &fr_state;

    msx_pio_bus_init();

    const uint32_t read_empty  = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_read);
    const uint32_t write_empty = 1u << (PIO_FSTAT_RXEMPTY_LSB + msx_bus.sm_write);
    uint32_t idle_spins = 0;

    while (true)
    {
        uint16_t addr;

        // Wait for the next read. This is the latency-critical path: the MSX
        // sits in /WAIT from the moment a read is captured until the token is
        // pushed below, so the loop stays as thin as the read-only mapper's
        // unless the flash device actually needs attention.
        while (true)
        {
            uint32_t fstat = msx_bus.pio->fstat;

            if (!(fstat & read_empty))
            {
                addr = (uint16_t)pio_sm_get(msx_bus.pio, msx_bus.sm_read);
                idle_spins = 0;
                break;
            }

            if (!(fstat & write_empty))
            {
                pio_drain_writes_only(handle_ascii16x_flash_write, st);
                idle_spins = 0;
            }
            else if (st->idle_work)
            {
                // An erase is cheap and must keep moving; a card write blocks
                // Core 0 for milliseconds, so it waits for a genuinely quiet
                // bus (the MSX running its save routine from RAM) instead of
                // stalling a game that is executing from the cartridge.
                if (st->erase_active)
                    flash_service_erase(st);
                else if (++idle_spins > FLASH_SD_BUS_QUIET_SPINS)
                {
                    idle_spins = 0;
                    flash_store_service(st);
                }
            }
        }

        pio_drain_writes_only(handle_ascii16x_flash_write, st);

        uint8_t data;
        bool in_window = fr_read_byte(st, addr, &data);

        pio_sm_put_blocking(msx_bus.pio, msx_bus.sm_read, pio_build_token(in_window, data));

        // Keep an erase moving even while the MSX polls without ever
        // leaving the bus idle.
        if (st->erase_active)
            flash_service_erase(st);
    }
}
