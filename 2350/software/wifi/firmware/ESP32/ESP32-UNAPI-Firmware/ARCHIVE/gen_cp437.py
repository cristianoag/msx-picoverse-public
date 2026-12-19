#!/usr/bin/env python3
"""Generate CP437Table.h for the archived UTF-8 to CP437 translator.

Archived work in progress. The current firmware does not use the generated
table.

Run from the repository root:

    python ARCHIVE/gen_cp437.py

The script fetches the official CP437 mapping from unicode.org and applies the
curated additions.
"""
import re
import unicodedata
import urllib.request
from pathlib import Path

CP437_URL = "https://www.unicode.org/Public/MAPPINGS/VENDORS/MICSFT/PC/CP437.TXT"
OUT_PATH = Path(__file__).resolve().parent / "CP437Table.h"


def fetch_cp437_upper():
    text = urllib.request.urlopen(CP437_URL, timeout=30).read().decode("ascii", "ignore")
    out = {}
    for line in text.splitlines():
        m = re.match(r"0x([0-9A-Fa-f]{2})\s+0x([0-9A-Fa-f]{4})", line)
        if not m:
            continue
        cp = int(m.group(1), 16)
        uni = int(m.group(2), 16)
        if 0x80 <= cp <= 0xFF:
            out[uni] = cp
    if len(out) != 128:
        raise SystemExit(f"expected 128 CP437 upper entries, got {len(out)}")
    return out


def utf8_len(uni):
    if uni <= 0x7F:
        return 1
    if uni <= 0x7FF:
        return 2
    if uni <= 0xFFFF:
        return 3
    return 4


def is_combining(ch):
    return unicodedata.category(ch) in ("Mn", "Mc", "Me")


def latin_fallbacks(existing):
    out = {}
    # Letters without useful NFKD decomposition.
    explicit = {
        0x00D0: "D", 0x00F0: "d",
        0x00D8: "O", 0x00F8: "o",
        0x00DE: "P", 0x00FE: "p",
        0x0141: "L", 0x0142: "l",
        0x0152: "O", 0x0153: "o",
        0x0132: "I", 0x0133: "i",
        0x1E9E: "S",
    }
    for uni, base in explicit.items():
        if uni not in existing:
            out[uni] = ord(base)

    ranges = [
        (0x00C0, 0x00FF),
        (0x0100, 0x017F),
        (0x0180, 0x024F),
        (0x1E00, 0x1EFF),
    ]
    for first, last in ranges:
        for uni in range(first, last + 1):
            if uni in existing or uni in out:
                continue
            ch = chr(uni)
            if not ch.isalpha():
                continue
            d = unicodedata.normalize("NFKD", ch)
            if not d or not d[0].isascii() or not d[0].isalpha():
                continue
            if all(is_combining(c) for c in d[1:]):
                out[uni] = ord(d[0].upper() if ch.isupper() else d[0].lower())
    return out


def one_byte_extras(existing):
    out = {}
    def add(uni, cp):
        if uni not in existing and uni not in out:
            out[uni] = cp

    # Latin-1 spacing symbols and letters missing from CP437.
    for uni, cp in {
        0x00A6: ord("|"), 0x00A8: ord('"'), 0x00A9: ord("C"),
        0x00AE: ord("R"), 0x00AF: ord("-"), 0x00B3: ord("3"),
        0x00B4: ord("'"), 0x00B8: ord(","), 0x00B9: ord("1"),
        0x00D7: ord("x"),
    }.items():
        add(uni, cp)

    # Quotes, dashes, ellipsis, bullets.
    for uni in range(0x2018, 0x201C):
        add(uni, ord("'"))
    for uni in range(0x201C, 0x2020):
        add(uni, ord('"'))
    add(0x2032, ord("'"))
    add(0x2033, ord('"'))
    add(0x2039, ord("<"))
    add(0x203A, ord(">"))
    for uni in range(0x2010, 0x2016):
        add(uni, ord("-"))
    add(0x2212, ord("-"))
    for uni in (0x2026, 0x2025, 0x2024):
        add(uni, ord("."))
    add(0x2022, 0xFA)
    add(0x2023, 0xFA)
    add(0x2043, ord("-"))
    add(0x25E6, ord("o"))
    add(0x22C5, 0xFA)

    # Arrows.
    add(0x2190, ord("<"))
    add(0x2191, 0x18)
    add(0x2192, 0x1A)
    add(0x2193, 0x19)
    add(0x2194, 0x1D)
    add(0x2195, 0x12)
    add(0x2196, ord("\\"))
    add(0x2197, ord("/"))
    add(0x2198, ord("\\"))
    add(0x2199, ord("/"))
    add(0x21A8, 0x17)
    add(0x21D0, ord("<"))
    add(0x21D2, 0x1A)
    add(0x21D4, 0x1D)
    add(0x27F5, ord("<"))
    add(0x27F6, 0x1A)
    add(0x2794, 0x1A)
    add(0x279C, 0x1A)

    # Currency, legal, compatibility symbols.
    add(0x20AC, ord("E"))
    add(0x2122, ord("T"))
    add(0x2116, ord("N"))
    add(0x2103, ord("C"))
    add(0x2109, ord("F"))
    add(0x2126, 0xEA)
    add(0x212A, ord("K"))
    add(0x212B, 0x8F)
    add(0x2020, ord("+"))
    add(0x2021, ord("+"))
    add(0x2030, ord("%"))
    add(0x2031, ord("%"))
    add(0x2044, ord("/"))
    add(0x2215, ord("/"))
    add(0xFFFD, ord("?"))

    # Math.
    add(0x226A, ord("<"))
    add(0x226B, ord(">"))
    add(0x2268, ord("<"))
    add(0x2269, ord(">"))
    add(0x2266, 0xF3)
    add(0x2267, 0xF2)
    add(0x221D, ord("~"))
    add(0x2218, ord("o"))
    add(0x2217, ord("*"))
    add(0x2216, ord("\\"))
    add(0x222A, ord("U"))
    add(0x22EE, ord(":"))
    add(0x22EF, ord("."))

    # Shapes and common symbols.
    for uni in (0x25A1, 0x25AA, 0x25AB, 0x25CF):
        add(uni, 0xFE)
    add(0x25B3, 0x1E)
    add(0x25B6, 0x10)
    add(0x25B7, 0x10)
    add(0x25BD, 0x1F)
    add(0x25C0, 0x11)
    add(0x25C1, 0x11)
    for uni in (0x25C6, 0x25C7, 0x25CA, 0x2605, 0x2606):
        add(uni, ord("*"))
    add(0x25CB, ord("o"))
    add(0x2713, ord("v"))
    add(0x2714, ord("v"))
    add(0x2717, ord("x"))
    add(0x2718, ord("x"))
    add(0x2764, 0x03)

    # Box drawing extras.
    for uni, cp in {
        0x2501: 0xCD, 0x2503: 0xBA,
        0x250F: 0xC9, 0x2513: 0xBB, 0x2517: 0xC8, 0x251B: 0xBC,
        0x2523: 0xCC, 0x252B: 0xB9, 0x2533: 0xCB, 0x253B: 0xCA,
        0x254B: 0xCE,
        0x256D: 0xDA, 0x256E: 0xBF, 0x256F: 0xD9, 0x2570: 0xC0,
        0x2504: 0xC4, 0x2505: 0xCD, 0x2506: 0xB3, 0x2507: 0xBA,
        0x2508: 0xC4, 0x2509: 0xCD, 0x250A: 0xB3, 0x250B: 0xBA,
        0x2571: ord("/"), 0x2572: ord("\\"), 0x2573: ord("X"),
    }.items():
        add(uni, cp)
    for uni in range(0x2574, 0x2580):
        add(uni, 0xC4 if (uni - 0x2574) % 2 == 0 else 0xB3)

    # Blocks.
    for uni in range(0x2581, 0x2584):
        add(uni, 0xDC)
    for uni in range(0x2585, 0x2588):
        add(uni, 0xDB)
    for uni in range(0x2589, 0x258C):
        add(uni, 0xDB)
    for uni in range(0x258D, 0x2590):
        add(uni, 0xDD)
    add(0x2594, 0xDF)
    add(0x2595, 0xDE)
    for uni, cp in {
        0x2596: 0xDC, 0x2597: 0xDC, 0x2598: 0xDF, 0x2599: 0xDB,
        0x259A: 0xDB, 0x259B: 0xDB, 0x259C: 0xDB, 0x259D: 0xDF,
        0x259E: 0xDB, 0x259F: 0xDB,
    }.items():
        add(uni, cp)

    # Spaces and separators.
    for uni in list(range(0x2000, 0x200B)) + [0x202F, 0x205F]:
        add(uni, 0x20)
    for uni in (0x2028, 0x2029, 0x0085):
        add(uni, 0x0A)

    # Circled digits 1-9 and circled letters.
    for i in range(9):
        add(0x2460 + i, ord("1") + i)
    for i in range(26):
        add(0x24B6 + i, ord("A") + i)
        add(0x24D0 + i, ord("a") + i)

    return out


def two_byte_bmp(existing):
    out = {}
    def add(uni, a, b):
        if uni not in existing and uni not in out:
            out[uni] = (a, b)

    # Fullwidth ASCII and the two white parentheses.
    for uni in range(0xFF01, 0xFF5F):
        add(uni, uni - 0xFEE0, 0x20)
    add(0xFF5F, ord("("), 0x20)
    add(0xFF60, ord(")"), 0x20)
    add(0x3000, 0x20, 0x20)

    # Fullwidth signs with a CP437 or ASCII equivalent.
    for uni, a in {
        0xFFE0: 0x9B,  # cent
        0xFFE1: 0x9C,  # pound
        0xFFE2: 0xAA,  # not
        0xFFE3: ord("-"),  # macron
        0xFFE4: ord("|"),  # broken bar
        0xFFE5: 0x9D,  # yen
        0xFFE6: ord("W"),  # won
    }.items():
        add(uni, a, 0x20)

    return out


def two_byte_astral():
    out = {}
    # Enclosed alphanumeric supplement. These are emoji-like two-column glyphs.
    for i in range(11):
        out[0x1F100 + i] = (ord("0") + (0 if i < 2 else i - 1), ord(".") if i == 0 else ord(","))
    for i in range(26):
        out[0x1F110 + i] = (ord("A") + i, 0x20)
    out[0x1F12A] = (ord("S"), 0x20)
    out[0x1F12B] = (ord("C"), 0x20)
    out[0x1F12C] = (ord("R"), 0x20)
    out[0x1F12D] = (ord("C"), ord("D"))
    out[0x1F12E] = (ord("W"), ord("Z"))
    for first, count in ((0x1F130, 26), (0x1F150, 26), (0x1F170, 26)):
        for i in range(count):
            out[first + i] = (ord("A") + i, 0x20)
    out[0x1F18A] = (ord("P"), 0x20)
    out[0x1F18B] = (ord("I"), ord("C"))
    out[0x1F18C] = (ord("P"), ord("A"))
    out[0x1F18D] = (ord("S"), ord("A"))
    out[0x1F18E] = (ord("A"), ord("B"))
    out[0x1F18F] = (ord("W"), ord("C"))
    out[0x1F190] = (ord("D"), ord("J"))
    return out


def ranges_from_predicate(predicate):
    ranges = []
    start = None
    prev = None
    for uni in range(0x110000):
        ok = predicate(uni)
        if ok:
            if start is None:
                start = uni
            prev = uni
        else:
            if start is not None:
                ranges.append((start, prev))
                start = None
    if start is not None:
        ranges.append((start, prev))
    return ranges


def merge_ranges(ranges):
    merged = []
    for first, last in sorted(ranges):
        if not merged or first > merged[-1][1] + 1:
            merged.append([first, last])
        else:
            merged[-1][1] = max(merged[-1][1], last)
    return [(first, last) for first, last in merged]


def main():
    exact = fetch_cp437_upper()
    low = {
        0x263A: 0x01, 0x263B: 0x02, 0x2665: 0x03, 0x2666: 0x04,
        0x2663: 0x05, 0x2660: 0x06, 0x2642: 0x0B, 0x266B: 0x0E,
        0x263C: 0x0F, 0x25BA: 0x10, 0x25C4: 0x11, 0x2195: 0x12,
        0x203C: 0x13, 0x00B6: 0x14, 0x00A7: 0x15, 0x25AC: 0x16,
        0x21A8: 0x17, 0x2191: 0x18, 0x2193: 0x19, 0x2192: 0x1A,
        0x221F: 0x1C, 0x2194: 0x1D, 0x25B2: 0x1E, 0x25BC: 0x1F,
    }
    mapping = {}
    for source in (exact, low):
        for uni, cp in source.items():
            mapping.setdefault(uni, (1, cp, 0))
    for uni, cp in latin_fallbacks(mapping).items():
        mapping.setdefault(uni, (1, cp, 0))
    for uni, cp in one_byte_extras(mapping).items():
        mapping.setdefault(uni, (1, cp, 0))
    for uni, pair in two_byte_bmp(mapping).items():
        mapping.setdefault(uni, (2, pair[0], pair[1]))

    astral = two_byte_astral()

    forbidden = {0x00, 0x07, 0x08, 0x09, 0x0A, 0x0C, 0x0D, 0x1B, 0x7F}
    allowed_newline = {0x2028, 0x2029, 0x0085}
    for uni, (ln, a, b) in mapping.items():
        if uni <= 0x7F:
            raise SystemExit(f"ASCII key in table: U+{uni:04X}")
        if ln not in (1, 2):
            raise SystemExit(f"bad len U+{uni:04X}: {ln}")
        if ln > utf8_len(uni):
            raise SystemExit(f"output longer than input U+{uni:04X}")
        for cp in (a, b)[:ln]:
            if cp in forbidden and not (cp == 0x0A and uni in allowed_newline):
                raise SystemExit(f"forbidden output U+{uni:04X}: {cp:02X}")
    for uni, (a, b) in astral.items():
        if uni > 0x10FFFF:
            raise SystemExit(f"bad astral key: {uni:X}")
        if 2 > utf8_len(uni):
            raise SystemExit(f"astral output longer than input U+{uni:04X}")

    drop_ranges = ranges_from_predicate(
        lambda uni: unicodedata.category(chr(uni)) in ("Mn", "Mc", "Me", "Cf")
    )
    wide_ranges = ranges_from_predicate(
        lambda uni: unicodedata.east_asian_width(chr(uni)) in ("W", "F")
    )
    # Emoji-like blocks that Python's East Asian Width data reports as narrow
    # or ambiguous but that render as two columns in terminal fonts.
    wide_ranges = merge_ranges(
        wide_ranges
        + [
            (0x1F000, 0x1F0FF),  # mahjong tiles, playing cards
            (0x1F100, 0x1F1E5),  # enclosed alphanumeric supplement
            (0x1F200, 0x1F2FF),  # enclosed ideographic supplement
        ]
    )

    def fmt_ranges(ranges):
        lines = []
        for a, b in ranges:
            lines.append(f"    {{ 0x{a:04X}, 0x{b:04X} }},")
        return "\n".join(lines)

    def fmt_map(entries):
        lines = []
        for uni in sorted(entries):
            ln, a, b = entries[uni]
            if ln == 1:
                lines.append(f"    {{ 0x{uni:04X}, 1, {{ 0x{a:02X}, 0x00 }} }},")
            else:
                lines.append(f"    {{ 0x{uni:04X}, 2, {{ 0x{a:02X}, 0x{b:02X} }} }},")
        return "\n".join(lines)

    def fmt_map32(entries):
        lines = []
        for uni in sorted(entries):
            a, b = entries[uni]
            lines.append(f"    {{ 0x{uni:05X}, 2, {{ 0x{a:02X}, 0x{b:02X} }} }},")
        return "\n".join(lines)

    header = f"""/*
 * CP437Table.h
 * Generated UTF-8 to CP437 translation table.
 *
 * Archived work in progress for a future UTF-8 to CP437 translator. The
 * current firmware does not use this file.
 *
 * This file is generated by gen_cp437.py. Do not edit by hand.
 *
 * The table is static const so it stays in flash. The main table holds BMP
 * codepoints. Astral codepoints are handled by the small 32-bit table.
 */
#ifndef CP437TABLE_H
#define CP437TABLE_H

#include <stdint.h>

/* 1 = replace unmapped characters with the placeholder below.
 * 0 = pass unmapped UTF-8 through unchanged. */
#ifndef SSH_CP437_UNMAPPED_MODE
#define SSH_CP437_UNMAPPED_MODE 1
#endif

#ifndef SSH_CP437_UNMAPPED_BYTE
#define SSH_CP437_UNMAPPED_BYTE 0xA8
#endif

struct Cp437Map {{
    uint16_t uni;
    uint8_t  len;
    uint8_t  out[2];
}};

struct Cp437Map32 {{
    uint32_t uni;
    uint8_t  len;
    uint8_t  out[2];
}};

struct Cp437Range {{
    uint32_t first;
    uint32_t last;
}};

static const Cp437Map cp437Map[] = {{
{fmt_map(mapping)}
}};

static const Cp437Map32 cp437Map32[] = {{
{fmt_map32(astral)}
}};

/* Combining, enclosing, and format characters: drop them. */
static const Cp437Range cp437DropRanges[] = {{
{fmt_ranges(drop_ranges)}
}};

/* East Asian Wide/Fullwidth ranges: two columns. */
static const Cp437Range cp437WideRanges[] = {{
{fmt_ranges(wide_ranges)}
}};

static const unsigned int cp437MapCount =
    sizeof(cp437Map) / sizeof(cp437Map[0]);
static const unsigned int cp437Map32Count =
    sizeof(cp437Map32) / sizeof(cp437Map32[0]);
static const unsigned int cp437DropRangeCount =
    sizeof(cp437DropRanges) / sizeof(cp437DropRanges[0]);
static const unsigned int cp437WideRangeCount =
    sizeof(cp437WideRanges) / sizeof(cp437WideRanges[0]);

#endif /* CP437TABLE_H */
"""
    OUT_PATH.write_text(header, encoding="utf-8", newline="\n")
    print(f"BMP entries: {len(mapping)}")
    print(f"Astral entries: {len(astral)}")
    print(f"Drop ranges: {len(drop_ranges)}")
    print(f"Wide ranges: {len(wide_ranges)}")
    print(f"Header bytes: {len(header.encode('utf-8'))}")


if __name__ == "__main__":
    main()
