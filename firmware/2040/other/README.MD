# Third-Party Firmware for 2040

This directory contains third-party firmware for the PicoVerse 2040 cartridge. These firmware files are maintained separately from the main project and provide alternative functionality for the 2040 hardware.

## Usage

1. Hold **BOOTSEL** while connecting the cartridge to your computer via USB to enter bootloader mode.
2. Copy the desired `.uf2` file to the drive that appears on your computer.
3. Flash only one firmware image at a time. To restore the original firmware, flash the official PicoVerse 2040 UF2 using the same process.

## List of Third-Party Firmware

The following firmware is available for the 2040 variant:

- [`jnaruo_atari2600_core60s_1.00.uf2`](./jnaruo_atari2600_core60s_1.00.uf2): **Atari 2600 emulator v1.00** by Jorge Naruo, for MSX2, MSX2+ and turbo R.
- [`jnaruo_midi_psg_fm_3.00.uf2`](./jnaruo_midi_psg_fm_3.00.uf2): **MIDI PSG/FM v3.00** by Jorge Naruo, an alternative to the original MIDIPAC firmware that adds MSX-MUSIC (FM) alongside PSG.

### Atari 2600 emulator

This firmware turns the PicoVerse 2040 into an Atari 2600 emulator. Store game ROMs on a FAT12-, FAT16- or FAT32-formatted USB drive connected to the cartridge's USB-C port. Use `.BIN`, `.A26` or `.ROM` files in the root directory or in the `ATARI`, `ATARI2600` or `ROMS` folders.

| Where | Control | Action |
| --- | --- | --- |
| Menu | Arrow keys or joystick | Choose a game; eight are displayed at a time |
| Menu | Enter or Space | Load the selected game |
| In-game | Arrow keys or joystick | Move |
| In-game | Space | Fire |
| In-game | F1 / F2 | Difficulty switches for players 1 / 2 |
| In-game | F3 | Toggle color / black-and-white |
| In-game | F4 | SELECT |
| In-game | F5 or R | START |
| In-game | M | Return to the menu |
| In-game | T | Toggle display mode |

This is experimental firmware: it runs at about 95% of the original speed, colors are quantized to the MSX palette, and sound is approximated on the PSG.

### MIDI PSG/FM

The original MIDIPAC firmware supports PSG only. This alternative listens to both the PSG and MSX-MUSIC (FM) simultaneously and sends the output to an external MIDI module using a Roland SC-55 profile. Jorge Naruo developed it with help from Muse AI and tested it on a Roland SC-50. Connect a generic USB-MIDI interface to the cartridge's USB-C port; the firmware itself is flashed via BOOTSEL from a computer, outside the MSX.

The FM timbre table was calibrated with a test ROM covering notes, scales, instruments and volumes in a defined sequence. It was validated in **Aleste**, **Androgynus**, **Psycho World**, **Nemesis** and **Knightmare** on a turbo R, and in **Aleste Gaiden** and **Aleste 2** on an MSX 2.0 without an FM-PAC. On the latter system, the cartridge presents itself as an FM-PAC and FM music starts immediately.

Known limitations: the FM-BIOS is incomplete, SCC is not converted, and sustained noise is slightly reduced. This firmware is experimental.

## Resources

- [Official PicoVerse 2040 MIDI-PAC documentation](https://github.com/cristianoag/msx-picoverse-public/blob/main/docs/msx-picoverse-2040-midipac.md): describes the original PSG-only firmware, not Jorge Naruo's alternative.
