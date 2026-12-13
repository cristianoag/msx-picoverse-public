// FAT timestamps
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// --- File timestamps ---------------------------------------------------------
// The Pico has no battery-backed clock and the MSX does not supply the time, so
// FatFS would stamp every file the firmware creates with a null date. A wall
// clock is therefore seeded from the WiFi module: the "Date" header of any File
// Hunter HTTP response carries the server's current time, and the Pico's own
// microsecond timer keeps it running from there. Files written before any
// network access fall back to a related file's date, or to the FAT epoch.

#define FATTIME_EPOCH_1980 0x00210000u // 1980-01-01 00:00:00 in FAT encoding

static bool file_clock_valid = false;
static uint64_t file_clock_base_secs = 0; // seconds since 1970-01-01 UTC
static uint64_t file_clock_base_us = 0;   // time_us_64() when the base was set

// days_from_civil / civil_from_days - Proleptic Gregorian date <-> days since
// 1970-01-01, using only integer arithmetic so the clock does not depend on the
// C library's time zone handling.
static int32_t days_from_civil(int32_t y, uint32_t m, uint32_t d) {
    y -= (m <= 2u) ? 1 : 0;
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    uint32_t yoe = (uint32_t)(y - era * 400);
    uint32_t doy = (153u * (m + (m > 2u ? (uint32_t)-3 : 9u)) + 2u) / 5u + d - 1u;
    uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

static void civil_from_days(int32_t z, int32_t *y, uint32_t *m, uint32_t *d) {
    z += 719468;
    int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    *d = doy - (153u * mp + 2u) / 5u + 1u;
    *m = mp + (mp < 10u ? 3u : (uint32_t)-9);
    *y = (int32_t)yoe + era * 400 + ((*m <= 2u) ? 1 : 0);
}

// file_clock_set_from_fattime - Seed the wall clock from an absolute date and
// time. Implausible values are ignored so a malformed source cannot poison it.
static void file_clock_set_from_fattime(uint32_t fattime) {
    uint32_t year = ((fattime >> 25) & 0x7Fu) + 1980u;
    uint32_t month = (fattime >> 21) & 0x0Fu;
    uint32_t day = (fattime >> 16) & 0x1Fu;
    uint32_t hour = (fattime >> 11) & 0x1Fu;
    uint32_t minute = (fattime >> 5) & 0x3Fu;
    uint32_t second = (fattime & 0x1Fu) * 2u;

    if (month < 1u || month > 12u || day < 1u || day > 31u ||
        hour > 23u || minute > 59u || second > 59u) {
        return;
    }

    int32_t days = days_from_civil((int32_t)year, month, day);
    if (days < 0) {
        return;
    }
    file_clock_base_secs = (uint64_t)days * 86400ull + hour * 3600u + minute * 60u + second;
    file_clock_base_us = time_us_64();
    file_clock_valid = true;
}

// file_clock_now_fattime - Current wall clock time, or 0 when it was never set.
static uint32_t file_clock_now_fattime(void) {
    if (!file_clock_valid) {
        return 0u;
    }
    uint64_t secs = file_clock_base_secs + (time_us_64() - file_clock_base_us) / 1000000ull;
    int32_t days = (int32_t)(secs / 86400ull);
    uint32_t rem = (uint32_t)(secs % 86400ull);
    int32_t year;
    uint32_t month;
    uint32_t day;

    civil_from_days(days, &year, &month, &day);
    if (year < 1980 || year > 2107) {
        return 0u;
    }
    return ((uint32_t)(year - 1980) << 25) | (month << 21) | (day << 16) |
           ((rem / 3600u) << 11) | (((rem % 3600u) / 60u) << 5) | ((rem % 60u) / 2u);
}

// file_write_fattime - Timestamp for a file the firmware is about to create.
// The WiFi module's time wins, then the caller's fallback (the date of a
// related file), then the FAT epoch. Never returns 0, which FatFS reads as
// "no timestamp at all".
static uint32_t file_write_fattime(uint32_t fallback) {
    uint32_t stamp = file_clock_now_fattime();
    if (stamp == 0u) {
        stamp = fallback;
    }
    return stamp != 0u ? stamp : FATTIME_EPOCH_1980;
}

// file_download_fattime - Timestamp for a downloaded file. The date the server
// reported for the file itself is more meaningful than the current time, so it
// takes priority here.
static uint32_t file_download_fattime(uint32_t reported) {
    if (reported != 0u) {
        return reported;
    }
    return file_write_fattime(0u);
}
