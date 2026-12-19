/*
 * CP437Translate.h
 * Runtime lookup helpers for the generated CP437 table.
 *
 * Archived work in progress for a future UTF-8 to CP437 translator. The
 * current firmware does not use this file.
 */
#ifndef CP437_TRANSLATE_H
#define CP437_TRANSLATE_H

#include <stdint.h>
#include "CP437Table.h"

static inline bool cp437InRanges(uint32_t cp,
                                 const Cp437Range *ranges,
                                 unsigned int count)
{
    int lo = 0;
    int hi = (int)count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (cp < ranges[mid].first) {
            hi = mid - 1;
        } else if (cp > ranges[mid].last) {
            lo = mid + 1;
        } else {
            return true;
        }
    }
    return false;
}

static inline int8_t cp437LookupBmp(uint16_t cp, uint8_t out[2])
{
    int lo = 0;
    int hi = (int)cp437MapCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        uint16_t key = cp437Map[mid].uni;
        if (cp < key) {
            hi = mid - 1;
        } else if (cp > key) {
            lo = mid + 1;
        } else {
            out[0] = cp437Map[mid].out[0];
            if (cp437Map[mid].len == 2)
                out[1] = cp437Map[mid].out[1];
            return (int8_t)cp437Map[mid].len;
        }
    }
    return -1;
}

static inline int8_t cp437LookupAstral(uint32_t cp, uint8_t out[2])
{
    int lo = 0;
    int hi = (int)cp437Map32Count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        uint32_t key = cp437Map32[mid].uni;
        if (cp < key) {
            hi = mid - 1;
        } else if (cp > key) {
            lo = mid + 1;
        } else {
            out[0] = cp437Map32[mid].out[0];
            if (cp437Map32[mid].len == 2)
                out[1] = cp437Map32[mid].out[1];
            return (int8_t)cp437Map32[mid].len;
        }
    }
    return -1;
}

// Returns:
//   -1 : no mapping, pass the original UTF-8 bytes through
//    0 : drop the character
//    1 : one output byte
//    2 : two output bytes
static inline int8_t cp437TranslateCodepoint(uint32_t cp, uint8_t out[2])
{
    // C1 controls pass through, except NEL which maps to newline.
    if (cp >= 0x0080 && cp <= 0x009F && cp != 0x0085)
        return -1;

    if (cp <= 0xFFFF) {
        int8_t len = cp437LookupBmp((uint16_t)cp, out);
        if (len >= 0)
            return len;
    } else {
        int8_t len = cp437LookupAstral(cp, out);
        if (len >= 0)
            return len;
    }

    if (cp437InRanges(cp, cp437DropRanges, cp437DropRangeCount))
        return 0;

#if SSH_CP437_UNMAPPED_MODE
    uint8_t width = cp437InRanges(cp, cp437WideRanges, cp437WideRangeCount)
                        ? 2
                        : 1;
    out[0] = SSH_CP437_UNMAPPED_BYTE;
    if (width == 2)
        out[1] = SSH_CP437_UNMAPPED_BYTE;
    return (int8_t)width;
#else
    return -1;
#endif
}

#endif /* CP437_TRANSLATE_H */
