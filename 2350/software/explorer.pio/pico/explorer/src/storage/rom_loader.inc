// Loading ROMs from microSD
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// dest_offset leaves room at the start of the PSRAM region (the .DSK path puts
// its generated disk-emulation header sectors there).
static bool load_sd_image(uint16_t record_index, uint32_t size, uint32_t dest_offset, bool pio_wait) {
    if (!sd_mount_card()) {
        printf("SDLOAD: mount failed\n");
        return false;
    }
    if (record_index >= full_record_count || record_index >= MAX_ROM_RECORDS) {
        printf("SDLOAD: bad record=%u full=%u\n", (unsigned)record_index, (unsigned)full_record_count);
        return false;
    }
    if (sd_path_offsets[record_index] == 0xFFFF) {
        printf("SDLOAD: missing path record=%u\n", (unsigned)record_index);
        return false;
    }

    // SD ROMs are streamed into the 4MB PSRAM region so rom_sram remains
    // available for flash-resident mapper caching. Bring PSRAM up lazily.
    if (!psram_bring_up_once()) {
        printf("SDLOAD: psram bring-up failed\n");
        return false;
    }
    if (dest_offset > sd_rom_region.size || size > sd_rom_region.size - dest_offset) {
        printf("SDLOAD: too large size=%lu offset=%lu region=%lu\n", (unsigned long)size,
               (unsigned long)dest_offset, (unsigned long)sd_rom_region.size);
        return false;
    }

    const char *path = sd_path_buffer + sd_path_offsets[record_index];
    printf("SDLOAD: record=%u size=%lu path=%s\n", (unsigned)record_index, (unsigned long)size, path);

    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ);
    if (fr != FR_OK) {
        printf("SDLOAD: open failed fr=%d\n", (int)fr);
        return false;
    }

    if (pio_wait && f_size(&fil) != size) {
        f_close(&fil);
        return false;
    }
    if (!pio_wait) {
        gpio_init(PIN_WAIT);
        gpio_set_dir(PIN_WAIT, GPIO_OUT);
        gpio_put(PIN_WAIT, 0);
    }

    uint8_t *dst = sd_rom_region.ptr + dest_offset;
    memset(dst, 0, size);

    UINT total = 0;
    while (total < size) {
        UINT to_read = (UINT)((size - total) > 4096 ? 4096 : (size - total));
        UINT br = 0;
        sd_activity_note();
        fr = f_read(&fil, dst + total, to_read, &br);
        if (fr != FR_OK || br == 0) {
            printf("SDLOAD: read stopped fr=%d br=%u total=%u target=%lu\n", (int)fr, (unsigned)br, (unsigned)total, (unsigned long)size);
            break;
        }
        total += br;
    }

    f_close(&fil);
    if (!pio_wait) gpio_set_dir(PIN_WAIT, GPIO_IN);

    if (total != size) {
        printf("SDLOAD: short read total=%u target=%lu\n", (unsigned)total, (unsigned long)size);
        return false;
    }
    printf("SDLOAD: loaded %u bytes\n", (unsigned)total);
    return true;
}

// Map the staged .DSK image back to its sectors on the card so Core 1 can
// write each MSX write through in place. FatFs fast seek resolves the cluster
// chain once here, while Core 0 still owns FatFs. Returns the extent count; 0
// means the image runs read-only (read-only file, too fragmented, or error).
static bool load_rom_from_sd(uint16_t index, uint32_t size, uint32_t offset) {
    return load_sd_image(index, size, offset, false);
}

static uint8_t dsk_build_write_map(uint16_t record_index, uint32_t size, sunrise_dsk_extent_t *extents) {
#if FF_MAX_SS != 512
    (void)record_index; (void)size; (void)extents;
    return 0;
#else
    if (record_index >= full_record_count || sd_path_offsets[record_index] == 0xFFFF) {
        return 0;
    }
    const char *path = sd_path_buffer + sd_path_offsets[record_index];
    // Opening for write makes FatFs refuse read-only files and write-protected
    // cards (FR_DENIED / FR_WRITE_PROTECTED); nothing is written on close.
    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ | FA_WRITE);
    if (fr != FR_OK) {
        printf("DSK: %s not writable (fr=%d), booting read-only\n", path, (int)fr);
        return 0;
    }
    DWORD clmt[1 + 2u * SUNRISE_DSK_MAX_EXTENTS + 1];
    clmt[0] = (DWORD)(sizeof(clmt) / sizeof(clmt[0]));
    fil.cltbl = clmt;
    fr = f_lseek(&fil, CREATE_LINKMAP);
    FATFS *fs = fil.obj.fs;
    uint8_t count = 0;
    uint32_t mapped = 0;
    if (fr == FR_OK) {
        const DWORD *tbl = &clmt[1];
        while (tbl[0] != 0 && count < SUNRISE_DSK_MAX_EXTENTS) {
            uint32_t sectors = (uint32_t)tbl[0] * fs->csize;
            extents[count].image_sector = mapped;
            extents[count].lba = (uint32_t)(fs->database + (LBA_t)fs->csize * (tbl[1] - 2u));
            extents[count].count = sectors;
            mapped += sectors;
            count++;
            tbl += 2;
        }
    } else {
        printf("DSK: link map failed fr=%d (fragmented?)\n", (int)fr);
    }
    fil.cltbl = NULL;
    f_close(&fil);

    if (count == 0 || mapped < size / SUNRISE_DSK_SECTOR_SIZE) {
        return 0;
    }
    return count;
#endif
}
