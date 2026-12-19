# Archived: UTF-8 to CP437 translator

This folder holds an unfinished UTF-8 to CP437 translator for the ESP32
firmware. The current firmware does not use it, and there is no plan to finish
it in the near future.

The MSX SSH client and MSX2ANSI now handle terminal rendering. The firmware
passes PTY output through unchanged, so this translator is not needed.

## Files

- `CP437Table.h`: generated lookup table.
- `CP437Translate.h`: lookup and fallback helpers.
- `gen_cp437.py`: generator for `CP437Table.h`.

The table maps UTF-8 code points to CP437 bytes. It is width-aware and
shrink-only: the original design capped output at the UTF-8 input length. See
the file headers for details.

## If this work is revived

1. Move the files into the firmware source tree.
2. Include `CP437Translate.h` in the SSH receive path.
3. Call `cp437TranslateCodepoint()` for UTF-8 text.
4. Run `python ARCHIVE/gen_cp437.py` after changing the mapping rules.

Do not enable it for a session that already receives CP437 bytes. It expects
UTF-8 input.

The generator downloads the official CP437 mapping from unicode.org and applies
the curated additions in the script.

The files are kept for reference. No API or behavior is guaranteed.
