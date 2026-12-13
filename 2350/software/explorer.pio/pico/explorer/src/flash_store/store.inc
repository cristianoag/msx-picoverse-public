// Flash ROM store: records and space management
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// -----------------------------------------------------------------------
// Flash ROM store: F copies a microSD ROM into the flash ROM area and D
// removes a flash entry.
//
// Layout, relative to flash_rom (__flash_binary_end rounded up to 4 KB):
//   [menu ROM][config area: 80-byte slots][hidden payloads][ROM images...]
// A copied image is written 4 KB aligned into the first gap between live
// entries that can hold it, and only then is its entry appended to the next
// empty (all 0xFF) config slot, so an interrupted copy leaves no entry behind.
// Deleting an entry programs its first name byte to 0x00. Neither needs an
// erase of the config area; only once every slot has been consumed are the
// four config sectors rewritten with the live entries.
// -----------------------------------------------------------------------
#define FLASH_STORE_SIZE      PICO_FLASH_SIZE_BYTES
#define FLASH_CONFIG_SLOTS    (CONFIG_AREA_SIZE / ROM_RECORD_SIZE)
#define FLASH_ROM_AREA_OFFSET (MSXAUDIO_BIOS_FLASH_OFFSET + MSXAUDIO_BIOS_ROM_SIZE)
#define FLASH_RECORD_DELETED  0x00u
#define FLASH_STORE_CHUNK     2048u
#define FLASH_STORE_BLOCK     65536u

typedef enum {
    FLASH_JOB_IDLE = 0,
    FLASH_JOB_START,
    FLASH_JOB_MATCH,
    FLASH_JOB_WRITE,
    FLASH_JOB_DETECT,
    FLASH_JOB_COMMIT
} flash_job_state_t;

// Program source buffer. It has to be in SRAM: flash and
// PSRAM (both XIP) are unreachable while the flash is being programmed.
static uint8_t flash_store_buf[FLASH_STORE_CHUNK];
// Set when the config area holds more live entries than flash_records[] can
// take (the tool can write up to 138). Space and slots of the unloaded entries
// are unknown, so copying and compaction are refused while it is set.
static bool flash_store_overflow = false;
static volatile flash_job_state_t flash_job_state = FLASH_JOB_IDLE;
static uint16_t flash_job_index = 0;
static uint16_t flash_job_record = 0;
static FIL flash_job_file;
static bool flash_job_file_open = false;
static ROMRecord flash_job_entry;
static uint32_t flash_job_addr = 0;    // Absolute flash offset of the image
static uint32_t flash_job_span = 0;    // Image size rounded up to whole sectors
static uint32_t flash_job_erased = 0;  // Bytes of the span erased so far
static uint32_t flash_job_written = 0; // Image bytes programmed so far
static bool flash_job_show_details = false;
static void flash_store_update_space(void);
static uint8_t __no_inline_not_in_flash_func(menu_read_byte)(uint16_t addr, bool *in_window);
static inline uint16_t __not_in_flash_func(pio_build_token)(bool drive, uint8_t data);

static inline uint32_t flash_store_align_up(uint32_t value, uint32_t align) {
    return (value + align - 1u) & ~(align - 1u);
}

static inline uint32_t flash_store_base(void) {
    return (uint32_t)((uintptr_t)flash_rom - XIP_BASE);
}

static inline uint32_t flash_store_config_base(void) {
    return flash_store_base() + MENU_ROM_SIZE;
}

// Erase (data == NULL) or program a flash range from SRAM with interrupts off.
// Core 1 must already be stopped. The SDK re-enters XIP with the boot-time QMI
// settings, so the faster flash timing set in main() and the PSRAM (CS1)
// window setup are put back before anything touches XIP again.
static void __no_inline_not_in_flash_func(flash_store_op)(uint32_t addr, const uint8_t *data, uint32_t len) {
    uint32_t m0_timing = qmi_hw->m[0].timing;
    uint32_t m1_timing = qmi_hw->m[1].timing;
    uint32_t m1_rfmt = qmi_hw->m[1].rfmt;
    uint32_t m1_rcmd = qmi_hw->m[1].rcmd;
    uint32_t m1_wfmt = qmi_hw->m[1].wfmt;
    uint32_t m1_wcmd = qmi_hw->m[1].wcmd;
    uint32_t xip_ctrl = xip_ctrl_hw->ctrl;
    uint32_t irq_state = save_and_disable_interrupts();
    if (data) {
        flash_range_program(addr, data, len);
    } else {
        flash_range_erase(addr, len);
    }
    qmi_hw->m[0].timing = m0_timing;
    qmi_hw->m[1].timing = m1_timing;
    qmi_hw->m[1].rfmt = m1_rfmt;
    qmi_hw->m[1].rcmd = m1_rcmd;
    qmi_hw->m[1].wfmt = m1_wfmt;
    qmi_hw->m[1].wcmd = m1_wcmd;
    xip_ctrl_hw->ctrl = xip_ctrl;
    restore_interrupts(irq_state);
}

static void flash_store_serialize(const ROMRecord *rec, uint8_t *out) {
    memset(out, 0, ROM_NAME_MAX);
    memcpy(out, rec->Name, strnlen(rec->Name, ROM_NAME_MAX));
    out[ROM_NAME_MAX] = rec->Mapper;
    write_u32_le(out + ROM_NAME_MAX + 1, (uint32_t)rec->Size);
    write_u32_le(out + ROM_NAME_MAX + 5, (uint32_t)rec->Offset);
}

// Read the flash entries from the config area, skipping deleted slots.
static void flash_store_load_records(void) {
    const uint8_t *slot_ptr = flash_rom + MENU_ROM_SIZE;
    uint16_t count = 0;
    uint16_t slot = 0;
    flash_store_overflow = false;
    for (; slot < FLASH_CONFIG_SLOTS; slot++, slot_ptr += ROM_RECORD_SIZE) {
        if (isEndOfData(slot_ptr)) {
            break;
        }
        if (slot_ptr[0] == FLASH_RECORD_DELETED) {
            continue;
        }
        if (count >= MAX_FLASH_RECORDS) {
            flash_store_overflow = true;
            continue;
        }
        char flash_name[ROM_NAME_MAX + 1];
        memcpy(flash_name, slot_ptr, ROM_NAME_MAX);
        flash_name[ROM_NAME_MAX] = '\0';
        ROMRecord *rec = &flash_records[count];
        memset(rec->Name, 0, sizeof(rec->Name));
        trim_name_copy(rec->Name, flash_name);
        rec->Mapper = slot_ptr[ROM_NAME_MAX];
        rec->Size = read_ulong(slot_ptr + ROM_NAME_MAX + 1);
        rec->Offset = read_ulong(slot_ptr + ROM_NAME_MAX + 5);
        flash_record_slot[count] = (uint8_t)slot;
        count++;
    }
    flash_slots_used = slot;
    flash_record_count = count;
    flash_store_update_space();
}

// Name comparison as the microSD card sees it: case-insensitive, and bounded
// because a full 71-character flash name has no terminator.
static bool flash_names_equal(const char *a, const char *b) {
    for (size_t i = 0; i < ROM_NAME_MAX; i++) {
        if (toupper((unsigned char)a[i]) != toupper((unsigned char)b[i])) {
            return false;
        }
        if (a[i] == '\0') {
            return true;
        }
    }
    return true;
}

static int flash_store_find_entry(const ROMRecord *rec) {
    for (uint16_t i = 0; i < flash_record_count; i++) {
        const ROMRecord *entry = &flash_records[i];
        if (entry->Offset == rec->Offset && entry->Size == rec->Size &&
            strncmp(entry->Name, rec->Name, ROM_NAME_MAX) == 0) {
            return (int)i;
        }
    }
    return -1;
}

// Program bytes at any flash offset, one page at a time. The rest of each page
// is programmed as 0xFF, which leaves the existing contents untouched.
static bool flash_store_patch(uint32_t addr, const uint8_t *data, uint32_t len) {
    uint32_t pos = addr;
    uint32_t done = 0;
    while (done < len) {
        uint32_t page = pos & ~(FLASH_PAGE_SIZE - 1u);
        uint32_t count = page + FLASH_PAGE_SIZE - pos;
        if (count > len - done) {
            count = len - done;
        }
        memset(flash_store_buf, 0xFF, FLASH_PAGE_SIZE);
        memcpy(flash_store_buf + (pos - page), data + done, count);
        flash_store_op(page, flash_store_buf, FLASH_PAGE_SIZE);
        pos += count;
        done += count;
    }
    return memcmp((const void *)(XIP_BASE + addr), data, len) == 0;
}

// Rewrite the config area with only the live entries. The tool starts the menu
// ROM on a sector boundary, so the config area is exactly four sectors of its
// own and nothing else is erased. The new contents are staged in PSRAM.
static bool flash_store_compact(void) {
    uint32_t cfg = flash_store_config_base();
    if ((cfg & (FLASH_SECTOR_SIZE - 1u)) != 0 || flash_store_overflow ||
        !psram_bring_up_once() || !sd_rom_region.ptr || sd_rom_region.size < CONFIG_AREA_SIZE) {
        return false;
    }
    uint8_t *stage = sd_rom_region.ptr;
    printf("FLASHSTORE: compacting %u live of %u slots\n", (unsigned)flash_record_count, (unsigned)flash_slots_used);
    memset(stage, 0xFF, CONFIG_AREA_SIZE);
    for (uint16_t i = 0; i < flash_record_count; i++) {
        flash_store_serialize(&flash_records[i], stage + (uint32_t)i * ROM_RECORD_SIZE);
    }
    for (uint32_t sector = 0; sector < CONFIG_AREA_SIZE; sector += FLASH_SECTOR_SIZE) {
        flash_store_op(cfg + sector, NULL, FLASH_SECTOR_SIZE);
        for (uint32_t done = 0; done < FLASH_SECTOR_SIZE; done += FLASH_STORE_CHUNK) {
            memcpy(flash_store_buf, stage + sector + done, FLASH_STORE_CHUNK);
            flash_store_op(cfg + sector + done, flash_store_buf, FLASH_STORE_CHUNK);
        }
    }
    bool ok = memcmp((const void *)(XIP_BASE + cfg), stage, CONFIG_AREA_SIZE) == 0;
    if (!ok) {
        printf("FLASHSTORE: compaction verify failed\n");
    }
    flash_store_load_records();
    return ok;
}

// Allocation and capacity reporting use the same sector-safe gaps.
static bool flash_store_next_gap(uint32_t *cursor, uint32_t *length) {
    uint32_t base = flash_store_base();
    uint32_t limit = FLASH_STORE_SIZE & ~(FLASH_SECTOR_SIZE - 1u);
    while (*cursor < limit) {
        uint32_t next = limit;
        uint32_t after = *cursor;
        for (uint16_t i = 0; i < flash_record_count; i++) {
            const ROMRecord *rec = &flash_records[i];
            if (rec->Size == 0) {
                continue;
            }
            uint32_t start = base + (uint32_t)rec->Offset;
            uint32_t end = flash_store_align_up(start + (uint32_t)rec->Size, FLASH_SECTOR_SIZE);
            start &= ~(FLASH_SECTOR_SIZE - 1u);
            if (start <= *cursor && end > after) {
                after = end;
            } else if (start > *cursor && start < next) {
                next = start;
            }
        }
        if (after == *cursor) {
            *length = next - *cursor;
            return true;
        }
        *cursor = after;
    }
    return false;
}

static bool flash_store_find_space(uint32_t size, uint32_t *out_addr) {
    if (size == 0 || size > FLASH_STORE_SIZE || flash_store_overflow) {
        return false;
    }
    uint32_t span = flash_store_align_up(size, FLASH_SECTOR_SIZE);
    uint32_t cursor = flash_store_align_up(flash_store_base() + FLASH_ROM_AREA_OFFSET, FLASH_SECTOR_SIZE);
    uint32_t length;
    while (flash_store_next_gap(&cursor, &length)) {
        if (length >= span) {
            *out_addr = cursor;
            return true;
        }
        cursor += length;
    }
    return false;
}

static void flash_store_update_space(void) {
    uint32_t total = 0;
    uint32_t largest = 0;
    uint32_t cursor = flash_store_align_up(flash_store_base() + FLASH_ROM_AREA_OFFSET, FLASH_SECTOR_SIZE);
    uint32_t length;
    if (!flash_store_overflow) {
        while (flash_store_next_gap(&cursor, &length)) {
            total += length;
            if (length > largest) largest = length;
            cursor += length;
        }
    }
    flash_free_kb = flash_store_overflow ? UINT16_MAX : (uint16_t)(total / 1024u);
    flash_largest_kb = (uint16_t)(largest / 1024u);
}

// Mark a config slot as deleted by programming its first name byte to 0x00.
static bool flash_store_tombstone(uint8_t slot) {
    uint8_t tombstone = FLASH_RECORD_DELETED;
    return flash_store_patch(flash_store_config_base() + (uint32_t)slot * ROM_RECORD_SIZE, &tombstone, 1u);
}

// Program rec into the next empty config slot. The caller re-reads the list.
static bool flash_store_append(const ROMRecord *rec) {
    uint16_t slot = flash_slots_used;
    if (slot >= FLASH_CONFIG_SLOTS) {
        return false;
    }
    uint8_t entry[ROM_RECORD_SIZE];
    flash_store_serialize(rec, entry);
    // Any programming attempt dirties the slot, so it is consumed either way.
    flash_slots_used = (uint16_t)(slot + 1u);
    if (!flash_store_patch(flash_store_config_base() + (uint32_t)slot * ROM_RECORD_SIZE, entry, ROM_RECORD_SIZE)) {
        printf("FLASHSTORE: entry write failed slot=%u\n", (unsigned)slot);
        return false;
    }
    return true;
}

static bool flash_store_delete_entry(uint16_t record_index) {
    if (flash_job_state != FLASH_JOB_IDLE) {
        return false;
    }
    int entry = flash_store_find_entry(&records[record_index]);
    if (entry < 0) {
        return false;
    }
    quiesce_mp3_core1_before_sd_work();

    if (!flash_store_tombstone(flash_record_slot[entry])) {
        printf("FLASHSTORE: delete failed slot=%u\n", (unsigned)flash_record_slot[entry]);
        return false;
    }
    printf("FLASHSTORE: deleted '%s' slot=%u\n", flash_records[entry].Name, (unsigned)flash_record_slot[entry]);

    // The entry's .PVC options go with it, as for a deleted microSD file.
    char pvc_path[SD_PATH_MAX];
    if (build_pvc_options_path(record_index, pvc_path, sizeof(pvc_path)) && sd_mount_card()) {
        sd_activity_note();
        (void)f_unlink(pvc_path);
    }

    // Re-read the list from flash: an entry the 128-entry list could not hold
    // before may fit now.
    flash_store_load_records();
    return true;
}
