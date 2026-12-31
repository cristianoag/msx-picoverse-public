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
- [`jnaruo_zx_spectrum_tk_24.00.uf2`](./jnaruo_zx_spectrum_tk_24.00.uf2): **ZX Spectrum/TK emulator v24 (ZX24)** by Jorge Naruo, for MSX2, MSX2+ and turbo R.
- [`jnaruo_colecovision_5.00.uf2`](./jnaruo_colecovision_5.00.uf2): **ColecoVision emulator v5 (COLECO5)** by Jorge Naruo, for MSX2, MSX2+ and turbo R.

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

### ZX Spectrum/TK emulator

This firmware turns the PicoVerse 2040 into a ZX Spectrum 48K/128K and Microdigital TK90X/TK95 emulator, drawn on the MSX screen. Jorge Naruo developed it with Muse AI and tested it on an MSX 2.0. The on-screen messages are in Portuguese.

#### Requirements

- An MSX2, MSX2+ or turbo R computer. MSX1 is not supported.
- A PicoVerse **2040** cartridge (not the 2350).
- A FAT32-formatted USB drive, connected to the cartridge's USB-C port with an adapter.
- Your own machine ROMs. No BIOS ROMs or games are included.

#### Preparing the USB drive

Copy the ROMs for the machines you want to use to the **root** of the drive, with these exact names and sizes. The menu shows `ROM <file> OK` or `FALTA <file>` (missing) for the selected machine.

| File | Size (bytes) | Machine |
| --- | --- | --- |
| `zx48.rom` | 16,384 | ZX Spectrum 48K |
| `tk90x.rom` | 16,384 | Microdigital TK90X |
| `tk95.rom` | 16,384 | Microdigital TK95 |
| `zx128.rom` | 32,768 | ZX Spectrum 128K |

Put games and programs in the root directory or in the `SPECTRUM`, `ZX` or `ROMS` folders. The menu lists up to 64 items, eight per page.

| Format | Notes |
| --- | --- |
| `.Z80`, `.SNA` | 48K and 128K snapshots, loaded instantly. A 128K snapshot switches to the ZX128 profile. |
| `.TAP` | Standard-loader tapes, with automatic `LOAD`, multi-load and rewind. Load 128K games with the ZX128 profile. |

After preparing the drive, flash the UF2, connect the drive to the cartridge and turn the MSX on. The menu shows `ZX SPECTRUM/TK PVDE ZX24`, VER 24.

#### Controls

| Where | Control | Action |
| --- | --- | --- |
| Menu | Up / Down or joystick | Choose an item |
| Menu | Left / Right | Change page |
| Menu | `<` / `>` | Change machine (ZX48, TK90X, TK95, ZX128) |
| Menu | A | Toggle AY sound for 48K/TK (on by default; always on for ZX128) |
| Menu | Enter, Space or joystick 1 fire | Load the selected item |
| Menu | T | Internal test (no ROM needed) |
| In-game | Shift | CAPS SHIFT |
| In-game | Ctrl or Graph | SYMBOL SHIFT |
| In-game | Return / Space | ENTER / SPACE |
| In-game | BS or Del | Delete (CAPS SHIFT + 0) |
| In-game | MSX punctuation keys | Matching SYMBOL SHIFT combination |
| In-game | Arrow keys or joystick 1 | Kempston joystick (default) |
| In-game | F1 | Toggle Kempston / Sinclair Interface 2 |
| In-game | F2 | Reset the emulated machine |
| In-game | F3 | NMI |
| In-game | Shift + F2 (F7) | Rewind the `.TAP` tape |
| In-game | Shift + F1 (F6) | On-screen diagnostics |
| In-game | STOP | Pause |
| In-game | ESC | Return to the menu |

In the ZX128 menu, press F1 to move the cursor with the arrow keys, or use Shift + 6 (down) and Shift + 7 (up). In 48K/TK BASIC, one key enters a whole keyword (for example, P is `PRINT`, S is `SAVE` and J is `LOAD`). The ZX128 editor accepts commands typed letter by letter.

#### Saving programs

`SAVE` works in every profile and writes a `.TAP` file to the root of the USB drive, then reads it back to verify it. It supports programs (including `SAVE ... LINE`), `SCREEN$`, `CODE` and `DATA`. In 48K/TK BASIC, press S, type the name between quotes, press Enter, then press Enter again at the tape prompt.

Existing files are never overwritten: repeated names get a number (`TESTE.TAP`, `TESTE1.TAP`), and unnamed saves become `GRAVA.TAP`. If the direct write fails, the screen shows `SAVE NA FILA! ESC PARA GRAVAR`. Press ESC to write the file from the menu, and do **not** turn the computer off while that banner is visible. Check the menu message:

- `SALVO DIRETO OK` or `SALVO NO ESC OK`: the file was saved.
- `ERRO: SAVE NAO GRAVOU`: the file was **not** saved.

#### Known limitations

- No `.TZX` files or custom pulse (EAR) loaders. `.TAP` files must use the standard ROM loader.
- No true multicolour, mid-frame border stripes or fine ULA timing effects.
- Digitized speech has limited quality, because all sound goes through the MSX PSG.
- No +2A/+3, Pentagon, Timex, ULAplus or Interface 1 support.
- This firmware is experimental. Use it at your own risk.

#### License and credits

The firmware is free for personal and community use, and the author asks that it, or products containing it, not be sold. The emulator core, display adapter and MSX program are MIT-licensed. The RP2040 firmware is under [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/), following the PicoVerse bus and menu strategy by Cristiano Gonçalves. It also uses FatFs (ChaN's license), the Raspberry Pi Pico SDK (BSD-3-Clause) and TinyUSB (MIT).

Credits: Jorge Naruo (idea, hardware, testing and validation) and Muse AI (development). ZX Spectrum, TK90X and TK95 belong to their respective owners; this hobby project is not affiliated with them.

### ColecoVision emulator

This firmware turns the PicoVerse 2040 into a ColecoVision emulator. The cartridge emulates the console, and the MSX displays the picture (SCREEN 4), plays the sound on its PSG and reads the controls. Jorge Naruo developed it with Muse AI. The on-screen messages are in Portuguese.

#### Requirements

- An MSX2, MSX2+ or turbo R computer. The turbo R runs it in Z80 mode.
- A PicoVerse **2040** cartridge (not the 2350).
- A USB drive, connected to the cartridge's USB-C port with an OTG adapter.
- Your own game ROMs. No games or commercial BIOS are included.

#### Preparing the USB drive

Copy `.COL` or `.ROM` files of 1 KB to 32 KB to the root directory or to the `COLECO`, `COLECOVISION` or `ROMS` folders. The menu lists up to 64 games, and short 8.3 file names work best. The firmware never writes to the drive.

The firmware has its own built-in BIOS replacement covering the most common routines. Some games need the original BIOS: for maximum compatibility, copy your own 8 KB dump to the **root** of the drive as `coleco.rom`. It is loaded automatically and is not listed as a game.

Flash the UF2, connect the drive to the cartridge and turn the MSX on to open the menu.

#### Controls

| Where | Control | Action |
| --- | --- | --- |
| Menu | Up / Down or joystick 1 | Choose a game |
| Menu | Enter, Space or joystick trigger | Load the selected game |
| Menu | T | Internal test cartridge |
| In-game | Arrow keys or joystick 1 | Player 1 directions |
| In-game | Space or Z | Player 1 button 1 |
| In-game | X | Player 1 button 2 |
| In-game | 0 to 9 | Player 1 keypad digits |
| In-game | `-` / `=` | Player 1 keypad `*` / `#` |
| In-game | Joystick 2 | Player 2 directions and both buttons |
| In-game | M | Return to the menu |
| In-game | D | Toggle on-screen diagnostics |

The player 2 keypad is not mapped. With diagnostics on, some tiles at the top of the screen may turn into numbers; press D again to turn them off.

#### Compatibility and known limitations

The author tested the emulator on a Gradiente MSX 2.0 and a turbo R with **Keystone Kapers**, **H.E.R.O.**, **Zaxxon** and **Moonsweeper**. The v5 fix for player selection in **Defender** was verified only on a PC, using the original BIOS.

- The screen is rendered once per frame, so mid-frame video changes appear in the next frame.
- No spinner or Super Action Controller support.
- SN76489 noise shares PSG channel C with the third tone.
- ROMs larger than 32 KB, including MegaCart games, cannot be loaded from the menu.
- This firmware is experimental. Use it at your own risk.

#### License and credits

The firmware is free for personal and community use, and the author asks that it, or products containing it, not be sold. The emulator, MSX program and display engine are MIT-licensed. The RP2040 firmware is under [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/), following the PicoVerse bus and menu strategy by Cristiano Gonçalves. It also uses FatFs (ChaN's license), the Raspberry Pi Pico SDK (BSD-3-Clause) and TinyUSB (MIT).

Credits: Jorge Naruo (idea, hardware, testing and validation) and Muse AI (development). ColecoVision belongs to its respective owners; this hobby project is not affiliated with them.

## Resources

- [Official PicoVerse 2040 MIDI-PAC documentation](https://github.com/cristianoag/msx-picoverse-public/blob/main/docs/msx-picoverse-2040-midipac.md): describes the original PSG-only firmware, not Jorge Naruo's alternative.
