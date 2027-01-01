// Sidecar (.PVC) and ROM source paths
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// sd_pvc_path_from_rom - .PVC options path of a microSD ROM/DSK: the extension
// is replaced, except for .DSK, which keeps it so GAME.DSK and GAME.ROM never
// share GAME.PVC. out may be rom_path itself.
static bool sd_pvc_path_from_rom(const char *rom_path, bool is_dsk, char *out, size_t out_size) {
    size_t len = strlen(rom_path);
    if (len + 1 > out_size) {
        return false;
    }
    memmove(out, rom_path, len + 1);
    char *slash = strrchr(out, '/');
    char *dot = strrchr(out, '.');
    if (!dot || (slash && dot < slash) || is_dsk || has_sms_extension(out)) {
        dot = out + len;
    }
    if ((size_t)(dot - out) + 5u > out_size) {
        return false;
    }
    memcpy(dot, ".PVC", 5u);
    return true;
}

static bool build_pvc_options_path(uint16_t record_index, char *out, size_t out_size) {
    if (!out || out_size == 0 || record_index >= full_record_count) {
        return false;
    }
    ROMRecord *rec = &records[record_index];
    if ((rec->Mapper & (FOLDER_FLAG | MP3_FLAG)) != 0) {
        return false;
    }

    if (mapper_code_from_record_byte(rec->Mapper) == MAPPER_MEGARAM) {
        int written = snprintf(out, out_size, "/%s.flash.PVC", rec->Name);
        return written > 0 && (size_t)written < out_size;
    }

    if ((rec->Mapper & SOURCE_SD_FLAG) != 0) {
        if (sd_path_offsets[record_index] == 0xFFFF) {
            return false;
        }
        return sd_pvc_path_from_rom(sd_path_buffer + sd_path_offsets[record_index], is_dsk_record(rec), out, out_size);
    }

    int written = snprintf(out, out_size, "/%s.flash.PVC", rec->Name);
    return written > 0 && (size_t)written < out_size;
}

// build_rom_source_path - Return the microSD path of the ROM a record was
// loaded from. Flash entries have no file on the card, so they have no path.
static bool build_rom_source_path(uint16_t record_index, char *out, size_t out_size) {
    if (!out || out_size == 0 || record_index >= full_record_count) {
        return false;
    }
    ROMRecord *rec = &records[record_index];
    if ((rec->Mapper & SOURCE_SD_FLAG) == 0 || (rec->Mapper & FOLDER_FLAG) != 0) {
        return false;
    }
    if (sd_path_offsets[record_index] == 0xFFFF) {
        return false;
    }
    const char *rom_path = sd_path_buffer + sd_path_offsets[record_index];
    size_t len = strlen(rom_path);
    if (len + 1 > out_size) {
        return false;
    }
    memcpy(out, rom_path, len + 1);
    return true;
}

// pvc_options_fattime - Timestamp for the .PVC options file of a record. When
// the firmware has no network time the options file inherits the date of the
// ROM it belongs to; flash entries have no file on the card, so they end up on
// the FAT epoch.
static uint32_t pvc_options_fattime(uint16_t record_index) {
    if (file_clock_valid) {
        return file_write_fattime(0u);
    }
    char rom_path[SD_PATH_MAX];
    if (!build_rom_source_path(record_index, rom_path, sizeof(rom_path))) {
        return FATTIME_EPOCH_1980;
    }
    FILINFO info;
    if (f_stat(rom_path, &info) != FR_OK || info.fdate == 0) {
        return FATTIME_EPOCH_1980;
    }
    return file_write_fattime(((uint32_t)info.fdate << 16) | info.ftime);
}
