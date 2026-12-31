# MSX PicoVerse 2350 Explorer Tool Manual (EN-US)

The Explorer tool creates a UF2 image that flashes the PicoVerse 2350 cartridge with the Explorer firmware. The UF2 bundles:
- PicoVerse 2350 Explorer firmware.
- The full 32KB MSX Explorer menu ROM.
- A configuration table describing each ROM stored in flash (stored in flash immediately after the menu ROM).
- The ROM payloads that will live in Pico flash.
- The integrated File Hunter browser and WiFi configuration support used by the Explorer menu.

Use the Explorer tool when you want a menu that loads ROMs from flash, microSD, embedded Sunrise Nextor SYSTEM entries, and the online File Hunter catalog on the PicoVerse 2350, or if you want to explore advanced features like microSD MP3 playback, SCC/SCC+ audio, Dual PSG audio, MSX-MUSIC, and optional primary PSG mirroring through the cartridge DAC on your MSX computer.

## Requirements

- Windows PC (the distributed binary is a Windows console app).
- A folder containing the `.ROM` files you want stored in flash.
- A PicoVerse 2350 cartridge and USB-C cable.
- Optional: a microSD card (for additional ROMs, MP3/WAV files, and Sunrise Nextor SD storage).
- Optional but required for File Hunter: an ESP-01 / ESP8266 module with compatible firmware, installed on the PicoVerse 2350 WiFi header and configured for your wireless network.

## Limits

- Flash ROM entries created by the tool: up to 128 files. ROMs copied from the microSD card with `F` count toward the same 128-entry list.
- Combined Explorer menu limit: 1024 entries per folder view (folders + ROMs + MP3s; the root view also includes ROM files stored directly on the flash memory).
- The cartridge has 16 MB of flash shared by the firmware, menu, hidden BIOS payloads and ROMs. The `F1` status line shows actual usable free space.
- The PC tool caps the combined visible ROM payload at 12 MB. Runtime microSD imports can use additional free flash, provided each ROM fits a sector-aligned contiguous block and the 128-entry list has room.
- ROMs must be at least 8 KB to appear in the microSD list; its size field supports files up to 4 GB minus one byte. ROM execution is limited by the available PSRAM or cartridge flash, not by File Hunter's download limit.
- ROM names in the menu are limited to 60 characters (longer names are truncated).
- File Hunter search text is limited to 24 characters.
- File Hunter downloads are saved as `.ROM` or `.DSK` files in the File Hunter download folder, which is the root of the microSD card until you choose another one with `A` (see [File Hunter download folder](#file-hunter-download-folder)).
- File Hunter ROM downloads have no Explorer-imposed size cap and do not need to fit in PSRAM or flash. The selected microSD filesystem's file-size limit and available space still apply. `.DSK` boot-size restrictions remain unchanged.

## Basic workflow

1. Put all `.ROM` files you want in the Pico flash into a single folder (no subfolders).
2. Run the tool in that folder to create `explorer.uf2`.
3. Put the PicoVerse 2350 into BOOTSEL mode and copy the UF2 to the `RPI-RP2` drive.
4. (Optional) Copy more `.ROM`, `.DSK` and `.MP3` files to a microSD card for SD loading.
5. (Optional) Insert an ESP-01 module and configure WiFi from the Explorer menu if you want to browse File Hunter.
6. Insert the cartridge into your MSX and power on.

You can also try the UF2 in the openMSX emulator before flashing it, with a PC folder as the microSD card: see [MSX PicoVerse 2350 — Explorer in openMSX](./msx-picoverse-2350-openmsx.md).
### Explorer menu capabilities

- **Folder navigation**: Organize your ROMs into folders on the microSD card. Enter folders by pressing Enter or Space on a folder name, and navigate back to parent folders using the ".." entry or by pressing Esc.
- **Search** by ROM name directly on the MSX by pressing `/`, typing part of the name, and pressing Enter to jump to the first match. Note that this feature only searches ROMs inside the current folder. When in the root, it searches all flash and SD ROMs located in the root.
- **File Hunter browser**: Press `F3` to browse online ROM results from File Hunter through the ESP-01 WiFi module, and press `T` to switch to `.DSK` disk images. Results show the name, size, source and type, and selected files can be downloaded and saved to the microSD root or to the download folder you choose.
- **WiFi configuration**: Press `F4` to enter the WiFi setup flow used by the ESP8266P-compatible WiFi firmware.
- **Automatic detection** of MSX models that support 80-column text mode. Compatible machines boot the menu in 80 columns; others fall back to 40 columns, and you can press `C` at any time to toggle between layouts.
- MP3 entries from the microSD card are listed in the menu with a "MP3" type label and open an **MP3 player** screen when selected.
- `.DSK` disk images from the microSD card are listed with a "DSK" type label and **boot the MSX from the image** through the embedded Nextor kernel. A `.DSK` holding several disks joined together boots disk 1 and **swaps disks with the number keys**.
- ROM entries open a ROM screen that lets you inspect mapper detection, choose **audio profiles** including SCC/SCC+, Dual PSG, or MSX-MUSIC where supported, enable optional primary **PSG** mirroring to the DAC, and enable optional WiFi support for Sunrise Nextor entries before running.

## Command-line usage

```
explorer.exe [options]
```

### Options

- `-h`, `--help` : Show usage help and exit.
- `-o <filename>`, `--output <filename>` : Set UF2 output filename (default is `explorer.uf2`).
- `-a`, `--allnextor` : Include every embedded Nextor SYSTEM entry listed below (the eight Nextor Sunrise 2.1.4 entries `-s1` to `-r2`, plus the Nextor 3.0.1 entries `-s3` and `-m3`) while still scanning and appending `.ROM` files from the current folder.
- `-s1`, `--sunrise-sd` : Include Nextor Sunrise 2.1.4 using the on-board microSD card slot.
- `-m1`, `--mapper-sd` : Include Nextor Sunrise 2.1.4 on microSD plus the 1MB PSRAM-backed MSX memory mapper.
- `-c1`, `--carnivore2-sd` : Include Nextor Sunrise 2.1.4 on microSD plus the 1MB mapper and Carnivore2-compatible RAM-mode target for `SROM.COM /D15`.
- `-r1`, `--megaram-sd` : Include Nextor Sunrise 2.1.4 on microSD plus the 1MB mapper and a separate 1MB MegaRAM subslot.
- `-s2`, `--sunrise-usb` : Include Nextor Sunrise 2.1.4 using USB mass storage on the cartridge USB-C port.
- `-m2`, `--mapper-usb` : Include Nextor Sunrise 2.1.4 on USB plus the 1MB PSRAM-backed MSX memory mapper.
- `-c2`, `--carnivore2-usb` : Include Nextor Sunrise 2.1.4 on USB plus the 1MB mapper and Carnivore2-compatible RAM-mode target for `SROM.COM /D15`.
- `-r2`, `--megaram-usb` : Include Nextor Sunrise 2.1.4 on USB plus the 1MB mapper and a separate 1MB MegaRAM subslot.
- `-s3`, `--sunrise3-sd` : Include released Nextor Sunrise 3.0.1 using the on-board microSD card slot. It uses the Sunrise IDE MasterOnly kernel from Konamiman's [SunriseIDE Nextor driver](https://github.com/Konamiman/SunriseIDE-Nextor-driver/releases/tag/v0.1.9-blueMSX-v0.1.5-Nextor-3.0.1) release and behaves like `-s1` otherwise. PicoVerse hardware boot validation of this kernel is still pending; keep backups of the microSD card.
- `-m3`, `--mapper3-sd` : Include the same released Nextor Sunrise 3.0.1 microSD kernel as `-s3`, plus the 1MB PSRAM-backed MSX memory mapper, following the `-m1` layout.
- `-pa`, `--picoamp` : Include the standalone 64 KB PicoAmp player ROM and its PicoVerse Audio Engine mode (MSX2 or later, 64 KB MSX RAM, microSD and I2S DAC). It can be combined with the other options, but `-a` does not implicitly include it.

The Sunrise Nextor options can be combined. Each selected option creates a separate SYSTEM entry in the Explorer flash list, followed by any `.ROM` files found in the current folder. Use `-a` / `--allnextor` when you want all ten Nextor entries (eight Nextor 2.1.4 plus two Nextor 3.0.1 variants) in one UF2. The hidden Nextor 2.1.4 kernel used to boot `.DSK` images is unchanged.

Nextor entries always show the Nextor version in the Explorer menu:

| Option | Menu entry name |
|---|---|
| `-s1` | `Nextor Sunrise 2.1.4 (SD)` |
| `-m1` | `Nextor Sunrise 2.1.4 + 1MB Mapper (SD)` |
| `-c1` | `Nextor Sunrise 2.1.4 + 1MB Mapper + C2 RAM (SD)` |
| `-r1` | `Nextor Sunrise 2.1.4 + 1MB Mapper + 1MB MegaRAM (SD)` |
| `-s2` | `Nextor Sunrise 2.1.4 (USB)` |
| `-m2` | `Nextor Sunrise 2.1.4 + 1MB Mapper (USB)` |
| `-c2` | `Nextor Sunrise 2.1.4 + 1MB Mapper + C2 RAM (USB)` |
| `-r2` | `Nextor Sunrise 2.1.4 + 1MB Mapper + 1MB MegaRAM (USB)` |
| `-s3` | `Nextor Sunrise 3.0.1 (SD)` |
| `-m3` | `Nextor Sunrise 3.0.1 + 1MB Mapper (SD)` |

Per-entry options (audio profile, PSG Mirror, WiFi, SD partition) are saved in a `.PVC` file named after the menu entry, so options saved by a UF2 that used the older names (`Nextor Sunrise IDE ...`, `Nextor Sunrise 3.0.0 Beta 2 ...` or `Nextor Sunrise 3.0.0 ...`) are not picked up and the entries start with default options. Reapply the desired settings to the renamed Nextor 3.0.1 entries.

### PicoAmp player ROM

```
explorer.exe -pa -o explorer_picoamp.uf2
explorer.exe -a -pa -o explorer_all.uf2
```

`-pa` adds **PicoAmp 1.17 by Jzzy** to the flash list, alongside any selected Nextor entries and scanned ROMs. Unlike LoadROM's `-p1` SymbOS setup, this is a standalone cartridge player: no Nextor, mapper RAM, SymbOS or player executable on the card is needed.

Select PicoAmp with Enter, choose **Wifi: Yes** if you have an ESP-01 already configured for your network, and Run. Wifi defaults to No; PicoAmp's Wifi and Volume choices are saved in `PicoAmp 1.17 by Jzzy.flash.PVC`. Settings saved under the earlier `PicoAmp 1.0 by Jzzy`, `PicoAmp 1.3 by Jzzy`, `PicoAmp 1.4 by Jzzy`, `PicoAmp 1.5 by Jzzy` or `PicoAmp 1.8 by Jzzy` entry names are not picked up and must be set again. Explorer's Volume remains a 0-200% DAC gain, separate from the player's own 0-100 volume control. Leave Audio at None and PSG Mirror at No: the player owns core 1 and the DAC, rather than using a cartridge sound-chip profile.

- Play MP3, PCM WAV and M3U playlists from the microSD. The engine mounts the card independently of Explorer's current browsing partition, using FatFs' automatic volume selection.
- The player provides spectrum/oscilloscope views, equalizer, station search and favourites. With Wifi enabled, the engine also supports MP3 internet radio and its clock, weather, news and market-monitor (`$`) pages, covers from MP3 tags, station logos and song covers (online), and a SCREEN 8 pictures browser with slideshow and screensaver, synced lyrics, Sonos rooms as a remote and screen, and a Network folder that plays music from PicoAmp for Windows and DLNA servers. It also plays AAC (`.AAC`, `.M4A` from the card and AAC radio). The game link and the USB cable to PicoAmp for Windows are not available in Explorer (its USB port is the storage host); the PicoTube switch (Y) is not present either. HTTPS follows the upstream ESP protocol and does **not** validate server certificates.
- Favourites (`RADIOFAV.M3U`) and settings (`PICOAMP.INI`) are written by the engine, which has exclusive card ownership in this mode. Nextor and Explorer browsing are not running alongside it.
- The cartridge expands into subslot 0 (four 16 KB ROM banks) and subslot 3 (the `PVAUDIO` register window at `4000h-4FFFh`); subslots 1 and 2 are empty.
- Q exits to BASIC while playback continues; it does not return to Explorer. Power-cycle the cartridge/MSX to return to the Explorer menu.
- The bundled openMSX add-on can list the entry but explicitly refuses to launch it: it does not emulate the RP2350 audio engine.

The ROM and engine 0.26 come from [release 1.17 of Jzzy-dev's PicoAmp project](https://github.com/Jzzy-dev/msx-picoplay-picoamp/releases/tag/1.17) (tag `1.17`, commit `3941f68`), under the upstream CC BY-NC-SA 4.0 notices. The ROM is stored in `2350/software/explorer.pio/resources/PICOAMP.ROM`; the tool Makefile generates `tool/src/picoamp_rom.h` with `xxd`, like the other embedded ROMs. The Explorer-owned engine and hardware adapter live in `pico/explorer/src/picoamp/`.

The adapter keeps the 64 KB ROM, the 8 KB core-1 stack and the 4 KB ESP receive ring in the retired menu-record workspace, borrows the inactive 128 KB OPLL table for the engine arena, and uses 256 KB of PSRAM for streams and auxiliary buffers (the radio buffer, the station directory, news and a 48 KB block for the online covers and logos). The active MSX bus loop/window stays in internal SRAM. It adopts a live Explorer preview audio pool rather than reinitializing the I2S singleton. The menu/WAVEGAME and PicoAmp MP3 paths share an allocator dispatcher; no decoder arena is taken from the menu audio heap.

Validation: `tests/picoamp.ps1` exercises the production register window, ROM banks/subslots, decoder, local playback, settings, simulated ESP/radio/favourites, cold/warm audio setup, UF2 payload bytes and linked SRAM/menu bounds. Physical MSX boot, DAC playback and ESP networking still need hardware testing.

### Example

```
explorer.exe
```

This scans the current directory and generates `explorer.uf2`.

```
explorer.exe -a
```

This includes every embedded Sunrise Nextor SYSTEM entry and also appends supported `.ROM` files from the current folder.

```
explorer.exe -s1 -r1 -r2 -o explorer_nextor.uf2
```

This includes the selected Nextor entries and the supported folder ROMs in one Explorer UF2.

```
explorer.exe -s1 -s3 -o explorer_nextor3.uf2
```

This includes Nextor 2.1.4 and the Nextor 3.0.1 microSD entries side by side, so both kernels can be used on the same card.

```
explorer.exe -m1 -m3 -o explorer_nextor3_mapper.uf2
```

This includes both Nextor versions with the 1MB mapper, as separate microSD SYSTEM entries.

## ROM mapper detection and tags

For the flash entries, the PC tool analyzes each ROM to determine the mapper. If you need to override it, add a mapper tag to the filename before `.ROM`. Tags are case-insensitive.

Supported tags:
`PLA-16`, `PLA-32`, `KonSCC`, `PLN-48`, `PLN-64`, `ASC-08`, `ASC-16`, `Konami`, `NEO-8`, `NEO-16`, `ASC16X`, `ASC16X-FR`, `MANBW2`.

Mapper detection on the Pico (for unknown SD ROMs) and on the PC tool both use a shared SHA-1 ROM database derived from openMSX's `softwaredb.xml`, falling back to heuristic scanning when the SHA-1 is not in the database.

Example:

```
Knight Mare.PLA-32.ROM
```

Notes:
- The `SYSTEM` tag is ignored and cannot be forced.
- Unsupported ROMs are skipped.

## ASCII16-X with FlashROM (`ASC16X-FR`)

ASCII16-X cartridges carry a real FlashROM chip, and the mapper specification lets software erase sectors and program bytes so a game can store save games, high scores or user created levels inside the cartridge itself.

Explorer provides two ASCII16-X mappers:

| Mapper | Tag | Behaviour |
| --- | --- | --- |
| 12 | `ASC16X` | Bank switching plus a flash chip that is only *presented*: autoselect, CFI, byte program and sector/chip erase work on the cached bank (an erase shows the busy status for a moment), so games that probe the chip by programming a byte and reading it back run, but nothing is saved: the change is lost when the bank leaves the cache and the ROM image and the card are never written. |
| 22 | `ASC16X-FR` | Adds the writable FlashROM device and persists it to the microSD card. |

Auto-detection is unchanged: a ROM recognised as ASCII16-X is always detected as plain `ASC16X`. FlashROM emulation is opt-in, either by tagging the file `<name>.ASC16X-FR.ROM` or by selecting **ASC16X-FR** in the **Mapper** field of the ROM screen.

With `ASC16X-FR` the cartridge implements the command set the specification names as the guaranteed minimum — autoselect, CFI query, chip erase, sector erase and byte program — plus the software reset. Sector geometry follows the documented bottom-boot layout: eight 8 KB sectors followed by 64 KB sectors.

The flash contents are mirrored to a file named after the ROM in the root of the microSD card:

```
/<ROM name>.FLA
```

The file has no header: it is a byte exact image of the cartridge flash, so it can be copied off the card and inspected, or used as a ROM image. It is matched to the running cartridge by name and size.

Notes:
- The image is created in full the first time the cartridge runs with a card that has no matching `.FLA`, while the MSX is still held at boot. Restoring an existing image happens at the same point, and line 24 shows "Preparing FlashROM image..." while either runs.
- Write-back runs on Core 0 during gaps in cartridge access, so saving works with every audio profile. The MSX may stutter briefly while a save is being written to the card.
- Without a usable microSD card the flash is still emulated, but its contents are lost at power off.
- The emulated device is sized to the next power of two at or above the ROM size, up to 8 MB (the full size the ASCII-X XL cartridges provide). `ASC16X-FR` always saves: when the PSRAM cannot hold a writable array (see the audio profile limits below) those profiles are not offered instead. With the MSX-MUSIC, YMF278B OPL4 (both versions), Makoto YM2608, MSX-AUDIO and MSX-STEREO profiles the bank cache has to live in PSRAM, and the chips also keep the top of the PSRAM for their sample RAM (2 MB for the OPL4, 256 KB for the others), so the writable device tops out at 4 MB; those profiles are not offered for an `ASC16X-FR` ROM above that (use plain `ASC16X`, whose flash is only presented, for such a ROM). External SCC/SCC+, YM2151/SFG, Dual PSG and SN76489 Franky keep the cache in internal SRAM and the 8 MB device.

## Using microSD with Explorer

Explorer can load ROMs from a microSD card in addition to flash. ROMs on SD are merged into the menu list and marked with the "SD" source tag. You can organize your ROM collection into folders for easier navigation.

- Format Explorer browsing partitions as FAT16, FAT32, or exFAT.
- Explorer can enumerate supported primary and logical partitions. Press `P` while in the `F2` microSD screen to cycle between supported partitions.
- The selected Explorer browsing partition is saved in `/PICOVERSE.PVC` on the first supported partition and restored on later boots.
- The lower status area shows the selected partition label and free MB. In 40-column mode, the label and free-space amount alternate so both remain readable.
- Copy `.ROM`, `.DSK` and `.MP3` files to the root of the card or organize them in subfolders for better organization.
- SD ROMs appear in the menu with the source label "SD".
- `.DSK` disk images appear in the menu with the "DSK" type label and boot through the embedded Nextor kernel (see [Running .DSK disk images](#running-dsk-disk-images)).
- MP3 files appear in the menu with the "MP3" type label and open the MP3 player screen.
- Flash ROMs appear with the source label "FL".
- File Hunter downloads are saved in the download folder (the root of the microSD card by default) and then appear as normal SD ROM or `.DSK` files in that folder's Explorer list.
- Folders are displayed in the menu and can be entered to browse their contents.
- The special ".." entry appears when inside a folder, allowing you to navigate back to the parent directory.

### Sunrise Nextor SD partitions in Explorer

For Sunrise Nextor SD SYSTEM entries, use Left/Right on the ROM screen's `SD Part` option to choose **WHOLE DISK** or a compatible primary FAT16 partition up to 4 GB. This applies to both Nextor 2.1.4 and Nextor 3.0.1 entries.

- **WHOLE DISK** exposes the microSD card as one raw block device, starting at physical sector zero and reporting the card's sector count. Nextor can read the MBR/extended partition chain and map multiple FAT12/FAT16 partitions to drives using its native tools, including `CALL FDISK` and `MAPDRV`. There is no need to remove primary partitions beforehand. The 4 GB FAT16 limit is per partition, not per card; the existing 28-bit ATA interface does not fully address cards larger than 128 GiB.
- **A partition label** exposes only that primary FAT16 partition as the device. Existing saved selections and automatic/default selection remain unchanged: the first compatible primary FAT16 partition is used unless another choice was saved. If none exists, the option shows `WHOLE DISK`.
- The choice is saved in that ROM's `.PVC` options file on the Explorer browsing filesystem. An inserted blank/unmountable card still offers `WHOLE DISK` for initialization, but cannot save options until a supported filesystem is available.

Explorer's `F2` / `P` browsing selection and `/PICOVERSE.PVC` persistence remain independent. FAT32 and exFAT partitions remain available for browsing, ROM loading, MP3/WAV playback, and File Hunter downloads; whole-card access does not add those filesystems to Nextor. Back up the card before partitioning with FDISK, which can remove existing browsing partitions and files, and restart Explorer afterward so it rescans the new layout.

### Running .DSK disk images

Explorer lists `.DSK` floppy disk images found on the microSD card next to the ROMs, with the "DSK" type label. Selecting one and choosing Run boots the MSX from that image (full technical details: [DSK Disk Image Support](./msx-picoverse-2350-dsk-support.md)):

- The image is copied into PSRAM and exposed to the MSX as the disk of a Sunrise IDE interface, driven by the Nextor 2.1.4 kernel that every Explorer UF2 embeds as a hidden payload (no `-s1`/`-a` option is required).
- Nextor mounts the image as a single unpartitioned FAT12 drive. Disks with an MSX-DOS 1 boot sector (the usual game disks with `MSXDOS.SYS`, `AUTOEXEC.BAS` or a boot-sector loader) make Nextor start in MSX-DOS 1 mode automatically; hold `1` during boot to force it for other disks.
- Writes (game saves, `SAVE`, `COPY`) are written straight through to the `.DSK` file on the card, sector by sector, so nothing is lost on power-off. The file's timestamp is not updated.
- The image boots read-only (writes report a disk error) when the file has the read-only attribute or is split into more than 16 fragments on the card. Copy a fragmented image to a freshly formatted card, or defragment it, to make it writable.
- Only standard floppy sizes are listed: the file size must be a multiple of 360 KB (368,640 bytes), made of 360 KB and 720 KB disks, up to 4 MB minus 1 KB. Files of any other size are not shown.
- `.DSK` entries offer **PSG Mirror**, **1MB Mapper**, and the same cartridge audio profiles as the `Nextor Sunrise 2.1.4` entries: **External SCC**, **External SCC+**, **FMPAC/MSX-MUSIC**, **YM2164 SFG05**, **YM2151 SFG01** (with their 4MHZ variants) and **Dual PSG**. On MSX2 and newer, **Frequency** offers **Default**, **60Hz** and **50Hz** (v2.63), saved per image and used by quick run too. The override runs through the cached Nextor kernel, without patching the disk image; disk software can override it. The native SCC/SCC+ and MegaRAM SCC profiles, WiFi, mapper override and CPU speed options are not offered.
  - `1MB Mapper: Yes` boots the image with Nextor plus the 1 MB PSRAM memory mapper, like the `Nextor Sunrise 2.1.4 + 1MB Mapper` entries. Turn it on when a game keeps loading or crashes on a machine with little RAM, such as a 64 KB MSX2+.
  - `Audio: External SCC` / `External SCC+` (since v2.55) adds a virtual Konami SCC (or SCC+) cartridge in expanded subslot 2, for disk games that look for an SCC in another slot.
  - `Audio: FMPAC/MSX-MUSIC` (since v2.55) adds a virtual FM-PAC (FM-PAC BIOS + YM2413) in expanded subslot 2, for disk games with MSX-MUSIC on machines without built-in FM.
  - `Audio: YM2164 SFG05` / `YM2151 SFG01` (since v2.56, also as `4MHZ` variants) adds a virtual Yamaha SFG FM unit (SFG BIOS + YM2164/YM2151) in expanded subslot 2.
  - `Audio: Dual PSG` (since v2.56) adds a second PSG on I/O ports `10h`/`11h`, with no extra subslot.
  - All of these are the same profiles the `Nextor Sunrise 2.1.4` entries offer, and they combine with `1MB Mapper` and PSG Mirror.
  - All choices are saved per image.

#### Multi-disk games

Since Explorer v2.53, a game that came on several disks can be played from **one** `.DSK` file holding all of its disks joined in order:

```
copy /b "GAME (Disk 1).DSK" + "GAME (Disk 2).DSK" GAME.DSK
```

(On Linux or macOS: `cat "GAME (Disk 1).DSK" "GAME (Disk 2).DSK" > GAME.DSK`.)

- Explorer finds the disks inside the file and boots disk 1 in Nextor's disk emulation mode (always MSX-DOS 1).
- When the game asks for another disk, press that disk's number key, together with the key the game asks for, for example `2` + `SPACE` for "insert disk 2 and press space". Keys `1`–`9` select disks 1–9 and `A`–`W` select disks 10–32.
- Alternatively, press `GRAPH` while the disk is being read: the CAPS LED lights and the MSX waits for a disk key.
- The new disk is read on the next disk access. Press the key when the game asks for the disk; holding it while the game is loading continuously can hang Nextor.
- A reset boots disk 1 again. Holding `0` while booting skips emulation mode and boots disk 1 as a plain disk until the game is launched again from the menu.
- Saves go straight into the right disk inside the joined file.
- Up to 11 disks of 360 KB or 5 disks of 720 KB (plus one 360 KB disk) fit in one file.

Current limitations:

- Multi-disk files always boot MSX-DOS 1, so multi-disk software that needs MSX-DOS 2 will not run from a joined file.
- Copy-protected disks and software that programs a floppy controller directly do not work, because there is no floppy controller to emulate.
- Software that needs every byte of RAM may still fail under Nextor, which reserves more work area than a plain floppy disk ROM. Holding `SHIFT` while booting disables an internal floppy drive and frees some memory.
- On machines with an internal floppy drive, the cartridge's drive is `A:` only when the cartridge slot is scanned before the internal disk ROM.

### microSD limitations

- The combined list is capped at 1024 entries per folder view (folders + ROMs + MP3s; the root view can also include flash entries).
- ROMs up to 4 MB keep the normal PSRAM loading path. They are streamed into the cartridge's 8 MB external PSRAM (QMI CS1, 52.5 MHz QPI) and executed from its 4 MB ROM staging region.
- Larger ROMs are listed too. Selecting one with **Enter** or **Space** immediately asks `ROM>4MB: Copy to flash? Y/N` on line 24, instead of scanning the ROM first. `N` cancels without loading options or detecting the mapper. After `Y`, Explorer installs or verifies/reuses the ROM in flash, switches to `F1` and opens that flash entry's ROM screen (`Source: FL`). The ROM does **not** execute automatically: choose mapper, audio and other options, then select **Run**. **Esc** returns to the flash list and keeps the installed ROM. The original file stays on microSD.
- If an entry of the same name and size is already in flash, Explorer compares all its bytes with the SD ROM and opens that flash entry's options without erasing or programming flash or overwriting its saved options. New copies inherit the SD `.PVC` options when present; later changes are saved to `/<name>.flash.PVC`. A different image with the same name is refused; rename the SD ROM or remove the conflicting flash entry before retrying.
- If there is no suitable contiguous block, or the flash list is full, line 24 says `Clean flash in F1, then retry.` Delete selected flash entries with `D`, then return to `F2` and retry. Explorer never deletes other ROMs automatically. A ROM bigger than the cartridge's entire usable ROM area instead reports `ROM exceeds flash capacity.`
- Execution still requires a supported mapper and compatible audio/memory configuration. For example, the writable `ASC16X-FR` array still needs PSRAM: selecting **Run** rejects images above 8 MB, or above 4 MB with MSX-MUSIC, rather than running a truncated writable array. Copying does not apply this launch restriction, so the flash ROM screen remains available to choose a compatible audio profile or the read-only `ASC16X` mapper.

### Copying microSD ROMs to flash

Press `F` on a ROM in the `F2` microSD screen and answer `Y` to copy it into the cartridge's 16 MB flash. Line 24 shows `Copying to flash: XX%` in 80 columns or compact `Flash: XX%` in 40 columns. When the copy is done the ROM appears in the `F1` flash list next to the ROMs added by the tool. To remove a flash entry again, press `D` on it in the `F1` screen.

- The copy preserves saved/selected mapper overrides and filename tags, and copies its `.PVC` options file so audio and other settings carry over. Unknown mappers are detected from the verified flash image **after** copying, without a full SD scan before the transfer. Line 24 shows `Mapper...` during this final check; the menu remains responsive while the detector reads flash.
- Each copy goes into the first free 4 KB aligned space after the ROMs and hidden payloads written by the tool. Space freed by `D` is reused by later copies. The flash list holds up to 128 entries, including the ones made by the tool.
- Only ROMs can be copied, including ROMs above 4 MB that fit the flash. Folders, `.DSK` images and MP3/WAV files are not supported. Manual `F` imports still refuse duplicate names; a large-ROM launch can reuse a byte-identical existing image. Line 24 distinguishes cleanup, total-capacity, mapper/audio, duplicate-name and read/write failures.
- Transfers use 2 KB SRAM batches for SD reads and flash programming, instead of individual 256-byte calls. Programming is still split into 4 KB steps, with a 1 ms menu time slice between steps rather than 3 ms. An 8 MB image needs 4,096 data read/program calls instead of 32,768; scheduled time slices drop from roughly 6.5 to 2.2 seconds, in addition to the flash chip's erase/program time. These are code-path counts, not a measured cartridge speed guarantee.
- While each flash block is erased the MSX waits for the cartridge, so progress can still move in steps. Every programmed batch is verified, and the entry is published only after the image and mapper checks succeed. A rejected mapper or read/write/verification failure leaves no new entry, and its unindexed space can be reused by later copies. Existing flash entries are never erased to make room automatically.
- `D` on a flash entry only marks its slot as deleted. After about 200 copy/delete operations the flash list is rewritten once to reclaim the deleted slots, which takes a fraction of a second.
- Writing a new UF2 with the tool replaces the flash list: ROMs copied from the microSD card have to be copied again.

### Flash capacity and the status line

The centered line-24 status in both `F1` and `F2` uses `Page XX/YY | Available: X.X MB`. `F1` reports usable flash space and `F2` reports the selected microSD browsing partition's free space. Both use one decimal place, rounded down with integer arithmetic so capacity is not overstated; `KB` and `MB` throughout the menu use 1024-byte units. There is no alternating `Max` value or partition-name display.

Total free space does not guarantee a ROM will fit: the copy still needs one contiguous, 4 KB sector-safe block. For example, two separate 4 MB gaps cannot hold one 8 MB ROM. Deleting entries reclaims their unshared sectors for later imports; Explorer does not move existing ROMs to defragment flash. If a UF2 contains more live entries than the 128-entry runtime list can hold, capacity is shown as `Flash list full` until enough entries are deleted.

Questions, flash-copy/check progress, download progress, failures and download-completion prompts use the same centered line-24 renderer. Each item is separated by ` | `: for example, `Page XX/YY | Available: X.X MB | message`. Longer messages temporarily replace the source information, but keep `Page XX/YY | message`. Empty items have no separator. Detail screens use the full line for messages without a page counter. The normal source information returns after the interaction.

### Renaming ROMs and disk images

Press `R` on a ROM or `.DSK` entry to rename it. The bottom line shows `Name:` with the current name; edit it with Backspace and the character keys, then press Enter to rename or Esc to cancel. Pressing Enter without changing anything leaves the entry as it is. The list is reloaded with the cursor on the renamed entry.

- **microSD files**: the file is renamed in its folder. Only the name shown in the menu changes: a mapper tag and the extension stay, so `Knight Mare.PLA-32.ROM` renamed to `Nightmare` becomes `Nightmare.PLA-32.ROM`. The `.PVC` options file and, for ROMs run as `ASC16X-FR`, the `.FLA` FlashROM save are renamed with it.
- **Flash entries**: only the menu entry changes, and the ROM data is not touched. The `/<name>.flash.PVC` options file (and the `.FLA` save of an `ASC16X-FR` ROM) is renamed too.
- Names can be up to 70 characters (32 in 40-column mode, where the field is limited by the screen width). Leading and trailing spaces and trailing dots are dropped, and the characters `\ / : * ? " < > |` are not allowed.
- `Failed` is shown when the name is not valid, another file or flash entry already uses it (flash names are compared ignoring case), an `ASC16X-FR` ROM would take over another ROM's `.FLA` save with the same name, or the microSD card cannot be written. Folders and MP3/WAV files cannot be renamed.
- Renaming the ROM that was executed last stops the menu from reopening on it at the next power-up.

### Creating folders

Press `W` in the `F2` microSD screen to create a folder in the folder being listed, on the current browsing partition. The bottom line shows an empty `Folder:` field; type the name and press Enter to create it, or Esc to cancel. The list is reloaded with the cursor on the new folder. `W` works in an empty folder or an empty card too, and does nothing in the `F1` flash screen.

- Names follow the same rules as renaming: up to 70 characters (32 in 40-column mode), leading and trailing spaces and trailing dots are dropped, and the characters `\ / : * ? " < > |` are not allowed.
- `Failed` is shown when the name is not valid, a file or folder (in any letter case) already uses it, it is a folder name Explorer hides (for example `System Volume Information`), or the microSD card cannot be written.

### Moving files between folders

Press `M` in the `F2` microSD screen to move a ROM, `.DSK` image or MP3/WAV file to another folder of the same partition. It works in two steps, like cut and paste:

1. Select the file and press `M`. The file is marked and line 24 shows `M: move here` while the mark is pending (folders cannot be moved).
2. Browse to the destination folder with Enter on a folder, and Esc or the `..` entry to go up, then press `M` again. The file is moved there and the list reloads with the cursor on it.

- A ROM's or disk image's `.PVC` options file moves with it. An `ASC16X-FR` ROM keeps its `.FLA` save, which is stored in the root under the ROM's name.
- Pressing `M` in the folder the file already is in cancels the move. So do `F1`, `F3` and changing the partition with `P`. `Esc` cancels it when you are already in the root folder.
- `Name exists there` is shown when the destination folder already has a file or folder with that name (in any letter case); the file stays marked so you can try another folder. `Move failed` is shown for any other error, such as a card that cannot be written.

### Performance note: MSX Response Time

MSX computers have slower processors compared to modern hardware. When navigating to a folder with a large number of ROMs (100+), the Pico will scan the directory contents and you will see a blinking "Loading..." message. This is normal behavior:

- **Small folders (< 50 ROMs)**: Directory listing typically completes in 1-2 seconds.
- **Large folders (100-900 ROMs)**: Directory listing may take over 5 seconds depending on the microSD card speed and the number of files.

For the best experience with very large ROM collections, consider organizing ROMs into subfolders by category (e.g., ACTION, PUZZLE, RPG) rather than storing all ROMs in a single folder.

## Menu usage (on MSX)

- **Up/Down**: Move selection up or down in the list.
- **Left/Right**: Change pages (when the list spans multiple pages).
- **Enter**: Open the selected entry. Folders enter the directory, MP3 entries open the MP3 player screen, and ROM entries open the ROM screen.
- **Space**: Enter folders and open MP3 entries like Enter. On ROM entries, quick-run the ROM using saved `.PVC` options when present or default settings when no `.PVC` file exists. Unknown SD ROM mappers are detected before launch.
- **Esc**: Navigate back to the parent folder (when inside a folder). Same as pressing Enter/Space on the ".." entry.
- **F1**: Switch the Explorer list to flash ROMs.
- **F2**: Switch the Explorer list to microSD files and folders.
- **F3**: Open the integrated File Hunter browser.
- **F4**: Open WiFi configuration from a list or the Help screen.
- **F5**: Show the help screen. See [Help screen](#help-screen).
- **P**: In the `F2` microSD screen, cycle through supported FAT16, FAT32, and exFAT partitions. The selected browsing partition is saved in `/PICOVERSE.PVC`.
- **D**: Delete the selected entry after a `Y/N` confirmation. In the `F2` microSD screen it deletes the file, or an **empty** folder (`Delete folder? Y/N`); a folder that still has anything in it is refused with `Folder not empty.` and `..` cannot be deleted. In the `F1` flash screen it removes the flash entry. A deleted ROM or DSK also loses its `.PVC` options file.
- **F**: In the `F2` microSD screen, copy the selected ROM into the cartridge flash after a `Y/N` confirmation. See [Copying microSD ROMs to flash](#copying-microsd-roms-to-flash).
- **R**: Rename the selected ROM or `.DSK` file on the microSD card, or the selected flash entry. See [Renaming ROMs and disk images](#renaming-roms-and-disk-images).
- **W**: In the `F2` microSD screen, create a folder in the current folder. See [Creating folders](#creating-folders).
- **M**: In the `F2` microSD screen, mark the selected file, then press `M` again in another folder to move it there. See [Moving files between folders](#moving-files-between-folders).
- **A**: In the `F2` microSD screen, make the folder you have opened (the one being listed, not the highlighted entry) the File Hunter download folder. Press `ENTER` on a folder to open it first. See [File Hunter download folder](#file-hunter-download-folder).
- **/**: Search ROM names on line 24. Type a partial name and press Enter to jump to the first matching ROM; Esc cancels and restores the current page and source status.
- **C**: Toggle between 40-column and 80-column layouts when your MSX supports it (auto-detects 80-column capable machines and defaults to 80 columns unless forced otherwise).

### Joystick control

Explorer's flash and microSD lists can be driven with a joystick connected to either MSX joystick port (port 1 or 2):

| Joystick | Acts as | Use |
|----------|---------|-----|
| Up / Down / Left / Right | Cursor keys | Move the selection and change pages. A held direction repeats after a short delay. Diagonals are ignored. |
| Fire button A or B | **Space** | Quick-run the selected ROM with its saved `.PVC` options (or defaults), exactly like pressing Space. On folders it enters the folder. |

Notes:

- Both fire buttons do the same thing, and there is no joystick equivalent of **Enter**: open the ROM detail/configuration screen with the keyboard.
- Each press acts once. A fire button that is held while the menu starts is ignored until it is released.
- The joystick only works in the flash and microSD lists. The ROM detail, MP3, File Hunter and help screens, Esc, the F1-F5 keys, the letter shortcuts and the `Y/N` prompts need the keyboard.

### Standard bottom rows

- **Line 23** evenly distributes the gaps between list options. In 80 columns every footer label is enclosed in brackets: `[F1 FLASH]`, `[F2 SD CARD]`, `[F3 FILE HUNTER]`, `[F4 WIFI]`, and `[F5 HELP]`; this also applies to Help and detail-screen controls. The 40-column labels remain unbracketed and unchanged. Gaps differ by at most one character. The selected source stays highlighted while navigating, searching, or displaying messages, with exactly one inverted space before and after its complete label (including brackets in 80 columns). The bar reserves the final two screen columns.
- **Line 24** centers the complete status text, beginning with `Page XX/YY` on every list. `F1` and `F2` add ` | Available: X.X MB`; `F3` adds ` | Listing: ROM` or ` | Listing: DSK`, then ` | Net: Online/Offline` when it fits. The microSD summary remains available after returning from ROM/DSK options. Unavailable capacity is reported as `Available: unknown`, not as zero.
- ROM/DSK option screens show context-specific controls on line 23: Esc to go back, Left/Right to change a value, Up/Down to choose an option, and F5 for help. In 80 columns the hints expand to `[L/R Change value]`, `[U/D Select option]`, and `[ENTER Run]`. The player includes option selection, Enter action, and (in All/Random modes) `[N Next]` / `[P Previous]`; its six bracketed controls use the shorter `[U/D Options]` hint to fit. The 40-column player retains its existing compact hints. F1-F4 are not active on detail screens.
- Search and rename input temporarily use line 24, left-aligned for typing. Esc restores the centered basic list status; F5 cancels the input and opens help. Help keeps the full F1-F5 bar on line 23 with F5 highlighted, and shows `Help N/M - LEFT/RIGHT page, key closes` centered on line 24. See [Help screen](#help-screen).

### Help screen

Press `F5` on any screen (lists, search and rename input, ROM details, the MP3 player and File Hunter) to open the help. It has six pages: browsing the lists, file commands on the microSD card, the ROM screen options, the MP3/WAV player, File Hunter, and an About page with troubleshooting tips plus the firmware version and chip ID of the cartridge. The help opens on the page that matches the screen it was opened from (for example the ROM screen page from a ROM's detail screen).

- **Left/Right**: Previous / next page. Any other key closes the help and returns to the previous screen. `F1`, `F2`, `F3` and `F4` also close it and then switch source or open WiFi setup.
- Line 24 shows `Help N/M - LEFT/RIGHT page, key closes`.
- In 80 columns the pages use the full width and give a longer explanation of each key and option; the 40-column pages are a shorter version of the same pages.
- The text is not stored in the menu ROM: the menu asks the Pico firmware for one page at a time (`CMD_HELP_PAGE`, `CMD_HELP_END`), which keeps the menu ROM small. To change a text, edit `pico/explorer/src/menu/help_text.h` (both column sets must keep the same pages and fit 19 rows of 39/78 characters, which `tests/large_rom.ps1` checks), then rebuild the firmware and run `make` in the `openmsx` folder to refresh the add-on's `help.txt`.

### Folder navigation workflow

1. The root menu lists all flash ROMs and files/folders from the microSD card root.
2. Folders appear in the list with a \<DIR\> indicator.
3. Press Enter or Space on a folder name to enter it and view its contents.
4. While loading a folder (especially large folders with many ROMs), you will see a blinking "Loading..." message on the bottom left corner. This is normal and indicates the Pico is scanning the directory.
5. Once loaded, navigate using Up/Down arrows as usual.
6. Press Esc or select the ".." entry to return to the parent folder or root.
7. Repeat to drill down through nested folders as needed.

## File Hunter browser

Explorer includes an integrated File Hunter browser for PicoVerse 2350 cartridges fitted with an ESP-01 / ESP8266 module. The browser talks directly from the Pico firmware to the ESP module, queries the public File Hunter service, and streams the selected ROM or `.DSK` disk image directly into a temporary file in the download folder (the microSD root by default). It does not buffer the whole download in PSRAM.

The File Hunter integration is inspired by NataliaPC's MSX File Hunter Browser project and uses the public File Hunter catalog endpoint. See the external reference section near the end of this document for the upstream project link.

### Before using File Hunter

- Install an ESP-01 / ESP8266 module on the PicoVerse 2350 WiFi header.
- Use ESP firmware compatible with the ESP8266P / memio command protocol used by PicoVerse.
- Insert a FAT16, FAT32, or exFAT microSD browsing partition. File Hunter downloads are saved to the selected Explorer partition root.
- Explorer mounts the selected microSD browsing partition when the download starts; opening `F2` first is not required.
- Configure WiFi from the Explorer menu if the ESP module has not already been configured for your network.

### Opening File Hunter

Press `F3` from the Explorer menu. The menu frame is drawn immediately, then the lower-left status area shows "Retrieving File Hunter" in 80-column mode or "Retrieving..." in 40-column mode while the first page is fetched.

Opening File Hunter always lists the latest releases, newest first, so the first page shows what was most recently added to File Hunter. The list is refreshed from the server every time you press `F3`, so returning to File Hunter never leaves you on the results of an earlier search. After the first page is loaded, the browser shows the File Hunter result list with the same Explorer frame, footer, page counter, and 40/80-column support used by the normal menu.

The first visit after power-on shows the ROM catalog. Press `T` to switch between the ROM catalog and the `.DSK` disk image catalog. Explorer remembers the last catalog until the MSX is reset, so `F3` reopens it.

### File Hunter list screen

Each result row shows:

- Name on the left.
- Size aligned to the right side of the row.
- Source label `FH`.
- Type label `ROM` or `DSK` aligned at the far right, matching the catalog being browsed.

In 40-column mode, long selected names slide horizontally while the cursor remains on the row. In 80-column mode, longer names fit directly in the wider row.

Line 23 uses the same evenly spaced F-key options as the flash and microSD lists, with F3 highlighted throughout the File Hunter session. Line 24 shows `Page 01/05 | Listing: ROM` or `Page 01/05 | Listing: DSK`, followed by ` | Net: Online` or ` | Net: Offline` when it fits. Fetch/search messages use the same line; longer messages keep the page counter and temporarily replace the catalog/network summary.

### File Hunter controls

- **Up/Down**: Move through the result list.
- **Left/Right**: Change result pages.
- **Enter / Space**: Open the detail screen of the selected result, or its ROM screen when the file is already in the download folder (see [ROM/DSK detail and download workflow](#romdsk-detail-and-download-workflow)).
- **/**: Search File Hunter. Type a query and press Enter to load matching results. Press Esc at the search prompt to cancel.
- **T**: Switch between the ROM and `.DSK` catalogs. The current search is run again in the other catalog; with no search, the latest releases are listed.
- **A**: Choose the download folder. File Hunter opens the microSD list: open the folder with `ENTER` and press `A` there (the highlighted entry is not used, only the folder you have opened); you return to the same File Hunter results. Also works on the detail screen. See [File Hunter download folder](#file-hunter-download-folder).
- **F1**: Leave File Hunter and return to the flash ROM list.
- **F2**: Leave File Hunter and return to the microSD list.
- **F3**: File Hunter is already selected; pressing it again has no effect.
- **F4**: Open WiFi configuration.
- **F5**: Show help, then return to the File Hunter list.
- **C**: Toggle 40/80-column mode when supported.
- **Esc**: Exit File Hunter and return to the normal Explorer menu.

### File Hunter download folder

By default File Hunter saves downloads in the root of the microSD card. Press `A` to choose another folder; the choice is saved on the card and used for every later download, also after a power cycle. There are two ways:

- **From the microSD list (`F2`)**: press `ENTER` on the folder to open it, so its files are listed, and then press `A`. Highlighting a folder is not enough: `A` uses the folder that is open, never the highlighted entry. Line 24 shows `Download folder saved.` The open folder becomes the download folder (the root if you are in the root).
- **From File Hunter**: press `A` in the result list or on a detail screen. Explorer opens the microSD list with `A: use the open folder` on line 24. Open the folder with `ENTER` and press `A` there: you return to File Hunter on the same results (and the same selected entry) without fetching the catalog again. `Esc` in the root folder, `F1` or `F3` cancel the choice.

The File Hunter detail screen shows the current download folder on the `Folder:` line; a long path is shortened to its last part. The folder is stored as text in `/PICOVERSE.PVD` in the root of the browse partition (the partition you are browsing, see `P`), so each partition keeps its own download folder. The path can be at most 96 characters; a deeper folder is refused with `Path too long`. If the saved folder is later deleted or renamed, downloads go to the root of the card, the detail screen shows `/ (folder missing)` and the result message is `Saved in root: folder gone.` Choose a folder again with `A` to fix it.

### Searching File Hunter

Press `/` while inside File Hunter, type part of a title, and press Enter. Explorer sends that text as the File Hunter query and reloads the result list from page 1. The search covers the catalog being browsed (ROM or DSK). Search text is limited to 24 characters.

If the ESP module is not connected to WiFi, the browser reports an offline state and the request fails instead of hanging indefinitely. When WiFi is still associating, the Pico waits briefly and shows a waiting status before reporting failure.

### ROM/DSK detail and download workflow

Selecting a File Hunter result that is not yet in the download folder opens a detail screen showing:

- ROM or DSK name.
- Size.
- Source: `FH`.
- Action: Download.

Line 23 shows only the relevant detail controls: `ESC Back`, `ENTER Save`, and `F5 Help`. The page counter and F1-F4 source/configuration options are hidden and inactive on this screen.

Press Enter or Space on the detail screen to download the selected file. Explorer streams received chunks directly to microSD, so ROM downloads are no longer limited to 4 MB or the PSRAM capacity. Line 24 shows `Download: NN%`, followed by `Finalizing microSD file...` while the completed file is closed and published with File Hunter's filename and a `.ROM` or `.DSK` extension.

When the save succeeds, Explorer opens the ROM (or DSK) screen of the downloaded file right away, with the same options and `Run` action as from the microSD list. A ROM larger than 4 MB shows the `ROM>4MB: Copy to flash? Y/N` prompt instead, exactly as when it is selected in the microSD list. `Esc` on the ROM screen (or `N` on the prompt) returns to the same File Hunter results and entry.

A result whose file is already in the current download folder is not downloaded again: selecting it opens its ROM screen (or the copy-to-flash prompt) directly. To download it again, delete the file first (`D` in the `F2` list).

Failures and cleanup warnings appear on line 24, not in the main detail screen; press any key to continue.

A `.DSK` download is saved only if Explorer can boot it: its size must be a multiple of 360 KB and at most 4 MB minus 1 KB (see [Running .DSK disk images](#running-dsk-disk-images)). Other disk images, such as 180 KB single-sided disks, are rejected after the download with "Unsupported DSK size" and are not written to the card.

### File Hunter limitations and notes

- File Hunter requires a working ESP-01 / ESP8266 module and WiFi connection.
- A microSD card must be present because downloads are saved directly to the card.
- Downloaded files use File Hunter's filename. If a file with the same name already exists in the download folder, it is replaced.
- Downloads are independent of free cartridge flash space: a ROM can be saved to microSD even when it cannot currently be executed.
- A `.part` file is published only after a complete transfer and successful close. Failed transfers leave an existing complete ROM untouched. Replacement temporarily preserves the old file as `.bak` and restores it if publication fails. A power interruption or failed cleanup can leave `.part`/`.bak` files; recover or remove those files on a PC before retrying a blocked replacement.
- Download and save speed depends on WiFi quality, the ESP module firmware, File Hunter response time, and microSD card performance.
- File Hunter entries are online catalog results, not flash entries. After saving, they become SD ROM or `.DSK` entries.
- File Hunter lists each disk of a multi-disk game as a separate entry, so each disk is downloaded as its own `.DSK`. To swap disks with the number keys, join them into one `.DSK` on a PC (see [Running .DSK disk images](#running-dsk-disk-images)).

## Known limitations

- Flash ROMs packaged by the tool must be in the root of the source folder (no subfolders in the flashing process, though SD folders are fully supported in the menu).
- Embedded Sunrise Nextor entries require the matching storage device at runtime: microSD for `-s1`/`-m1`/`-c1`/`-r1`/`-s3`/`-m3`, or USB mass storage for `-s2`/`-m2`/`-c2`/`-r2`. SD entries offer primary FAT16 partitions up to 4 GB or `WHOLE DISK` for native FAT12/FAT16 partition management and blank-card initialization; whole-card access retains the 128 GiB ATA addressing limit.
- ROMs with unknown or unsupported mappers are skipped unless you force a mapper tag.
- Very deep folder nesting (more than 10+ levels) is supported but may have perception of slowness due to repeated folder scans.
- File Hunter browsing is unavailable without an ESP-01 / ESP8266 module, compatible ESP firmware, and a configured WiFi network.
- File Hunter downloads go to the root of the microSD card unless you choose a download folder; Explorer does not create a File Hunter folder by itself.
- ROMs copied to flash with `F` are lost when a new UF2 is written, because the tool rebuilds the flash list.

## MP3 player screen

Selecting an MP3 entry from the microSD card opens a dedicated player screen. MP3 files are not embedded in flash by the Explorer tool; copy them to the microSD card root or to folders on the card, then open the microSD list with `F2`.

The player screen shows the MP3 file name, size, playback status, and elapsed play time. The elapsed counter is refreshed while the screen is open. Total duration is not shown because Explorer does not scan the whole MP3 stream before playback.

The screen displays two selectable action rows:

1. **Action: Play / Stop**: starts playback when stopped, or stops the current file when playing or paused.
2. **Action: Pause / Resume**: pauses the current playback, or resumes it after pausing.

### Controls

- **Up/Down**: Move between the action rows.
- **Enter/Space**: Execute the selected action.
- **Esc**: Stop playback and return to the Explorer list.
- **C**: Toggle 40/80-column layout on supported systems.

### Audio behavior

MP3 decoding runs on the Pico side and streams stereo PCM to the cartridge I2S DAC. The MSX menu remains responsive while playback is active. The DAC mute line is released only while MP3 or ROM audio is active, and is muted again when playback stops or when Explorer returns to idle browsing.

## ROM screen

Selecting a ROM entry opens a ROM details screen before running:

- **Mapper**: Shows the detected mapper (for SD ROMs) and allows manual override using Left/Right. The cycle includes **ASC16X-FR**, which runs an ASCII16-X ROM with FlashROM emulation so the game can save into the cartridge; see [ASCII16-X with FlashROM](#ascii16-x-with-flashrom-asc16x-fr).
- **Audio**: Choose an audio profile with Left/Right (None, SCC, SCC+, external SCC/SCC+, Dual PSG, MSX-MUSIC, SFG01/SFG05, SFG01/SFG05 at 4 MHz, SN76489 Franky, YMF278B OPL4, YMF278B OPL4 (OVERCLOCK), Makoto YM2608, MSX-AUDIO, MSX-STEREO). The menu only cycles through profiles supported by the selected ROM mapper.
- **PSG**: Choose whether to mirror the MSX primary PSG writes through the cartridge DAC. The default is Yes unless saved `.PVC` options override it.
- **Wifi**: For standalone Sunrise Nextor and Sunrise + 1MB mapper entries only, choose whether to expose the ESP8266P WiFi BIOS before running. Carnivore2 and MegaRAM Nextor entries do not expose WiFi. The default is No.
- **SD Part**: For Sunrise Nextor SD entries only, choose the FAT16 partition up to 4 GB that Nextor will boot from. The selected partition is saved with the ROM options.
- **Action: Run**: Press Enter to launch the ROM.
- **Esc**: Return to the menu without running.

If a ROM mapper is unknown, the screen will briefly show "Detecting..." while the Pico attempts detection.

### Audio profile options

- **None**: No extra cartridge audio profile. The ROM still uses the MSX's built-in PSG normally.
- **SCC**: Enables Konami SCC (standard) sound emulation. Use this for games that use the standard SCC chip with shared channel 4/5 waveforms (e.g., *Space Manbow*, *Salamander*, *Nemesis 2*, *Gradius 2*).
- **SCC+**: Enables Konami SCC+ (enhanced/SCC-I) sound emulation. Use this for games or homebrew that require SCC+ features with independent channel 4/5 waveforms.
- **SCC - External**: Exposes a virtual SCC cartridge in a secondary subslot while keeping the selected game mapper in the primary game subslot. Use this for ROMs that look for an SCC cartridge in another slot.
- **SCC+ - External**: Same as **SCC - External**, but with the enhanced SCC+ register model.
- **YM2151 (SFG05)**: Exposes a Yamaha SFG-05-like YM2151 cartridge surface and the SFG-05 BIOS image in a secondary subslot while keeping the selected game mapper in the primary game subslot. Use this for ROMs that scan another slot for SFG/YM2151 hardware.
- **YM2151 (SFG01)**: Exposes the SFG-01 BIOS image with the same YM2151 register surface for software that distinguishes SFG01/SFG05 setups.
- **YM2164 SFG05 4MHZ** and **YM2151 SFG01 4MHZ**: Identical to the two profiles above, except the emulated OPM/OPP core is clocked at 4 MHz instead of the MSX 3.579545 MHz clock. Because pitch, envelopes, LFO and the FM timers are all derived from the chip clock, everything plays back `4000000 / 3579545 = 1.1174x` faster. Use these for arcade conversions and music written for arcade boards, where the YM2151 is normally clocked at 4 MHz.
- **Dual PSG**: Enables a secondary AY-3-8910 compatible PSG on I/O ports `0x10` (register select) and `0x11` (data write), matching the common Carnivore2 / MegaFlashROM / FlashJacks style second-PSG convention. Use this for ROMs or patches that explicitly support dual PSG music.
- **MSX-MUSIC**: Enables YM2413/MSX-MUSIC audio using an FM-PAC-compatible BIOS from the Explorer UF2 flash payload. Use this for regular ROMs that can use MSX-MUSIC ports `0x7C` and `0x7D`; supported Sunrise Nextor SYSTEM entries also expose the FM-PAC BIOS in a free expanded subslot.
- **SN76489 Franky**: Sega-style PSG on mirrored write ports `0x48`/`0x49`, compatible with the Franky/PlaySoniq sound port convention. Includes limited NTSC counter/control behavior for VGMPlay's Franky detection, not a Sega VDP or a full PlaySoniq cartridge.
- **YMF278B OPL4** (saved as profile 18, since v2.68) and **YMF278B OPL4 (OVERCLOCK)** (since v2.64, saved as profile 15; it was called OPL4 22kHz and YMF278B OPL4 before v2.68): Two entries for the same emulation, offered for the same ROMs, so that saved v2.64-v2.67 selections keep their behaviour. **YMF278B OPL4** runs at the normal 210 MHz of Explorer, like every other profile; **YMF278B OPL4 (OVERCLOCK)** raises the RP2350 to 300 MHz when the entry is launched, for more headroom on dense songs. Emulates a MoonSound OPL4 (YMF278B: 18 FM voices plus 24 wave voices) on ports `0xC4`-`0xC7` (FM) and `0x7E`/`0x7F` (wave), with the 2 MB YRW801-M wave ROM and 2 MB of sample RAM, for games and MoonSound software that detect MoonSound. It is offered for game ROMs (plain, ASCII8/16, Konami, Konami SCC, Linear, NEO-8, ASC16X, ASC16X-FR and Manbow2 mappers), the Nextor Sunrise SYSTEM entries (SD or USB, with or without the 1MB mapper) and `.DSK` images, so MoonSound tools can run from Nextor. It is not offered for Carnivore2, MegaRAM (including `.DSK` with **Megaram: Yes**), NEO system entries or folders: those entries allocate mapper/C2/MegaRAM memory that leaves no room for the 2 MB sample RAM at the top of the PSRAM. The chip is rendered at 22.05 kHz (each sample covers two native sample periods, so pitch and tempo are unchanged) and upsampled to the 44.1 kHz DAC, trading some high-end brightness for headroom on dense songs. The profile gives Core 1 to the OPL4: **PSG** mirroring is ignored, and the Konami SCC mapper loses its built-in SCC sound while it is selected. In Nextor the audio core is shared with the storage backend, so heavy disk transfers can briefly delay the sound. The FM timers drive the MSX `/INT` line, as on a real MoonSound. The 2 MB YRW801-M wave ROM is a hidden payload of the Explorer UF2, so it takes 2 MB of the cartridge flash that ROMs could otherwise use. **Sound quality:** this profile shares the cartridge with the ROM or Nextor session, so its audio core runs with its code in flash (through the XIP cache), next to the bus and ROM service. Explorer runs at 210 MHz; only when the **OVERCLOCK** version is launched the RP2350 is raised to 300 MHz, like the dedicated firmware, and stays there until the next power-up (a 300 MHz clock for everything, tried in v2.65-v2.66, broke the SCC audio on some MSX computers, so the menu and every other profile, the plain **YMF278B OPL4** included, stay at 210 MHz). The overclocked version has more headroom but depends on the MSX computer tolerating the faster bus timing; choose the plain one if an MSX misbehaves. On dense polyphonic songs (many FM and wave voices at once) occasional noise or crackle has been heard on hardware, including with ASCII16-X ROMs. That is expected for an audio profile and is not a fault of the ROM: the dedicated OPL4 firmware (LoadROM) runs all of its code from RAM and does nothing else, so it renders the full chip in real time. If the best quality is required, use the dedicated OPL4 firmware; use this profile when the OPL4 must run together with a ROM, Nextor or a `.DSK`.
- **Makoto YM2608** (since v2.64, saved as profile 16): Emulates the Makoto OPNA expansion with an 8 MHz YM2608 (6 FM voices, 3 SSG tones and ADPCM-B with 256 KB of sample RAM) on ports `0x14`/`0x15` (FM1 address/data, registers `0x00`-`0xFF`, SSG included) and `0x16`/`0x17` (FM2 address/data, registers `0x100`-`0x1FF`, ADPCM-B included). Reading `0x16` returns the extended status, which VGMPlay MSX uses to detect the Makoto and to pace ADPCM uploads. It is offered for the same game ROM mappers as OPL4, for the Sunrise and Carnivore2 Nextor SYSTEM entries and for DSKs, but not for MegaRAM, PicoAmp or folders. **PSG** mirroring is ignored: the OPNA has its own SSG. The internal 8 KB rhythm ROM of the YM2608 (`resources/YM2608_ADPCM.ROM`, embedded in the firmware) provides the ADPCM-A drums (bass drum, snare, top cymbal, hi-hat, tom, rim shot); the prescaler registers `0x2D`-`0x2F` are not honored (the chip stays at its default divide-by-6). The chip is rendered at half its native FM rate (about 27.8 kHz, with pitch and tempo unchanged) and interpolated to the 44.1 kHz DAC to leave headroom on dense songs. The FM timers are emulated for software that polls them, but the chip IRQ is not wired to `/INT`. The ADPCM-B sample RAM is the top 256 KB of the PSRAM; it is left out (FM and SSG still work) when a large DSK or ROM image has already taken that space.
- **MSX-AUDIO** (since v2.64, saved as profile 17): Emulates a Philips Music Module with the MSXPro expansion, a Yamaha Y8950 (9 FM voices or 6 plus rhythm, and ADPCM-B with 256 KB of sample RAM) on ports `0xC0` (register select / status) and `0xC1` (data), for software that drives the Y8950 directly. It is offered wherever the Makoto is: game ROMs (same mappers as OPL4), the Sunrise and Carnivore2 Nextor SYSTEM entries and DSKs, but not for MegaRAM, PicoAmp or folders. Unlike the OPL4 and the Makoto it is rendered at the chip's **native rate**, 49,716 Hz (the DAC is retuned to that rate, as for MSX-MUSIC), with no reduction: the Y8950 costs about half of the YM2151 core. The Y8950 is mono, so both channels carry the same signal. **PSG** mirroring is ignored. The FM timers drive the MSX `/INT` line, as on the real card. **The MSX-AUDIO BIOS is served too** (the Philips NMS-1205 BIOS v1.3, a 48 KB hidden payload of the UF2 that costs 48 KB of flash): `CALL AUDIO` and software that looks for the card's ROM header find it, and its work RAM is emulated. The BIOS sits in a subslot of its own, so while the profile is selected the cartridge is an expanded slot, like the SFG's (the first boot of a game ROM restarts the MSX once, as for the SFG and MSX-MUSIC). The ADPCM-B sample RAM is the top 256 KB of the PSRAM; it is left out (FM still works, ADPCM reads return `0xFF`) when a large ROM or DSK image has already taken that space. The 4 MHz clock variant of the LoadROM build is not offered. In Nextor sessions Core 1 is shared with the storage backend, so heavy disk transfers can briefly delay the sound.
- **MSX-STEREO** (since v2.68, saved as profile 19): MSX-MUSIC and MSX-AUDIO **at the same time, one chip per stereo channel**, for software that drives both sound chips directly through their I/O ports: a Yamaha YM2413 on ports `0x7C` (register select) and `0x7D` (data), heard only on the **left** channel (melody and rhythm), and a Yamaha Y8950 on ports `0xC0` (select / status) and `0xC1` (data), heard only on the **right** channel (FM, rhythm and ADPCM-B with 256 KB of sample RAM, left out like for MSX-AUDIO when a large ROM or DSK image has taken that space). The two chips are never mixed: strict stereo separation, with the **Volume** option applied to both channels and a compile-time gain per chip (`MSXSTEREO_OPLL_GAIN_NUM`/`MSXSTEREO_Y8950_GAIN_NUM` in `src/audio/msx_stereo.inc`) to balance them. Both chips come from the bundled `ymfm` library and run at their **native rate**, 49,716 Hz, with every output saturating instead of wrapping. It is offered for exactly the same entries as MSX-AUDIO: game ROMs (same mappers as OPL4), the Sunrise and Carnivore2 Nextor SYSTEM entries and DSKs, not MegaRAM, PicoAmp or folders; with **WiFi: Yes** audio is not available, as for every profile. **It has no BIOS:** there is no FM-PAC or MSX-AUDIO BIOS, no work RAM, no extra subslot and no expanded slot because of it (so no extra restart at the first boot), no FM-PAC registers or SRAM; software that looks for the cards' ROM headers, `CALL MUSIC` and `CALL AUDIO` do not find them, and only software that accesses the ports directly (players, trackers, VGM players, demos) hears the chips. **PSG** mirroring is ignored. The Y8950 timers drive the MSX `/INT` line. With an `ASC16X-FR` ROM above 4 MB the profile is not offered (it keeps the top of the PSRAM for the ADPCM RAM, like the other FM chips). Because Core 1 renders two ymfm chips (about twice the work of MSX-AUDIO), very dense music on both chips at once can run short of time at 210 MHz, and in Nextor sessions the audio core is shared with the storage backend; see [MSX-STEREO](./msx-picoverse-2350-msx-stereo.md) for the details, the hardware test procedure and the diagnostics build.

Explorer treats audio profiles as mutually exclusive: a ROM can run with no extra audio, SCC, SCC+, external SCC/SCC+, Dual PSG, MSX-MUSIC, YM2151/SFG, SN76489 Franky, YMF278B OPL4, YMF278B OPL4 (OVERCLOCK), Makoto YM2608, MSX-AUDIO, or MSX-STEREO (which is itself one profile that runs an MSX-MUSIC YM2413 and an MSX-AUDIO Y8950 together), but not multiple other cartridge audio engines at the same time.

The **PSG** field is independent from the Audio profile. When set to **Yes**, Explorer mirrors writes to the primary MSX PSG ports `0xA0` and `0xA1`, generates matching AY/YM audio on the Pico, and sends that audio through the cartridge I2S DAC. The real MSX PSG is not disabled; the option provides a DAC-side copy of the main PSG. It can be combined with **None**, **SCC**, **SCC+**, external SCC/SCC+, **Dual PSG**, **MSX-MUSIC**, or **YM2151 (SFG01/SFG05)**, so PSG music can be heard through the cartridge DAC together with the selected cartridge audio profile. When **Dual PSG** and **PSG: Yes** are enabled together, Explorer routes Dual PSG to the left channel and the mirrored primary PSG to the right channel for a stereo split. The option defaults to **Yes** unless saved `.PVC` options override it.

The SCC and SCC+ audio profiles work with ROMs using the Konami SCC mapper (`KonSCC`) or the Manbow2 mapper (`MANBW2`). When a ROM is detected as `KonSCC` or `MANBW2`, the ROM screen pre-selects **SCC** in the Audio field; you can change it to None, SCC+, or one of the external SCC profiles before pressing Run. Dual PSG and MSX-MUSIC are not offered for these mappers because the cartridge audio slot is reserved for SCC/SCC+.

The external SCC and SCC+ profiles are available for non-SYSTEM ROM entries and supported Sunrise Nextor SYSTEM entries. Non-SYSTEM ROMs launch in an expanded cartridge layout with the selected game mapper in subslot 0 and the virtual SCC/SCC+ cartridge surface in subslot 1. Supported Sunrise Nextor SYSTEM launches keep Nextor storage in its normal subslot, keep mapper RAM available only for the explicit `+ 1MB Mapper` entries, and place the virtual SCC/SCC+ cartridge in subslot 2 without WiFi or subslot 3 when WiFi is enabled. MegaRAM Nextor entries reserve their expanded layout for Nextor, mapper RAM, and MegaRAM, so Explorer does not offer external SCC/SCC+ for those entries.

The YM2151 SFG01/SFG05 profiles are available for supported non-SYSTEM ROM entries and supported Sunrise Nextor SYSTEM entries. Non-SYSTEM ROMs use the same expanded layout as the external SCC profiles: subslot 0 remains the selected game mapper, while subslot 1 exposes an SFG-like memory-mapped YM2151 surface and the selected Yamaha SFG BIOS image. Supported Sunrise Nextor SYSTEM launches use a mapper-backed expanded layout so Nextor still has RAM available; the SFG surface is placed in subslot 2 without WiFi or subslot 3 when WiFi is enabled. MegaRAM Nextor entries reserve their expanded layout for Nextor, mapper RAM, and MegaRAM, so Explorer does not offer YM2151/SFG for those entries. The implemented SFG memory window responds at slot-local `0x3FF0` for the YM2151 address register and `0x3FF1` for YM2151 data/status. MIDI/keyboard-facing SFG addresses return idle values in this first implementation. The Explorer UF2 stores `SFG_64K.ROM` as a hidden flash payload; the SFG05 profile exposes the first 32K BIOS image and the SFG01 profile exposes the second 32K BIOS image.

The Dual PSG and MSX-MUSIC profiles are available for regular non-SYSTEM ROMs that are not Konami SCC or Manbow2, and supported Sunrise Nextor SYSTEM entries can use the SYSTEM audio service for the supported SYSTEM profiles. When MSX-MUSIC is selected for supported Sunrise Nextor entries, Explorer keeps the Nextor storage layout active and places the FM-PAC BIOS/control surface in subslot 2 without WiFi or subslot 3 with WiFi. These cartridge audio profiles are not offered for NEO system entries, folders, SCC-capable ROMs, Sunrise + 1MB mapper entries, Carnivore2 entries, or MegaRAM entries.

Primary PSG mirroring is intended for normal ROM launches from flash or microSD, including ROMs downloaded from File Hunter after they have been saved to the card. SYSTEM/storage entries that reserve core 1 for storage backends do not use the PSG DAC mirror path.

## SN76489 music and games

The SN76489 profile provides the Franky/PlaySoniq sound port convention:

| Menu profile | Sound writes | Chip behavior | Available entries |
| --- | --- | --- | --- |
| **SN76489 Franky** | `0x48` and `0x49` (mirrors) | Sega PSG, 16-bit noise | Regular ROMs (including Konami SCC/Manbow2 and ASC16X-FR), Sunrise Nextor, Carnivore2 Nextor, and DSK |

Franky is not offered for Nextor + MegaRAM or standalone MegaRAM. It retains the normal WiFi/audio and WAVEGAME exclusions and saves its selection as profile 13 in the existing `.PVC` audio byte. With **PSG: Yes**, the primary PSG is mixed with the SN chip into both DAC channels, including in Nextor sessions. **PSG: No** leaves the real MSX PSG alone and sends only SN audio through the DAC.

### VGMPlay in Nextor

1. Select a Sunrise Nextor SYSTEM entry. Prefer **+ 1MB Mapper**, especially on a machine with only 64 KB RAM.
2. Select **SN76489 Franky** in **Audio**, with **Wifi: No**, then run.
3. Run `VGMPLAY SONG.VGM` (or a VGZ file) from the Nextor command prompt. VGMPlay requires at least 128 KB main RAM and an MSX-DOS 2-compatible environment.
4. Check that VGMPlay identifies **Franky**, rather than its internal-PSG translation fallback. Sound alone does not prove that the selected SN engine is being used.

Franky does not add mapper RAM or change the selected Nextor/DSK memory layout. The former MMM profile (saved ID 14, port `0x3F`) has been removed. Old selections are unsupported and fall back to the entry's normal default audio profile; select Franky and save the options again to use it instead.

The Franky profile accepts sound writes on both ports immediately. Reads provide a limited NTSC vertical/horizontal counter and idle status for sound-driver discovery. There is no Sega video rendering, VRAM, video interrupt output, Game Gear stereo control, or complete Franky/PlaySoniq peripheral emulation. Unmodified Sega console ROMs do not become MSX-compatible merely by enabling this profile.

The engine uses a fixed 3.579545 MHz chip clock and 44.1 kHz DAC output. Three tone channels, noise, latch/data continuation writes, attenuation, reset/mute, and Sega noise and zero-period behavior are emulated. Only one SN chip is provided: dual-SN VGMs and songs requiring an additional FM chip are outside this profile's scope.

## Makoto YM2608 and Mega Drive VGM files

The **Makoto YM2608** profile exposes the chip the way VGMPlay MSX's Makoto driver expects it, so VGMPlay can play YM2608 (OPNA) and YM2203 (OPN) VGMs and, through its frequency translation, YM2612 (Mega Drive/Genesis) VGMs on the FM and SSG voices:

1. Select a Sunrise Nextor SYSTEM entry (or a DSK) with **Wifi: No**, set **Audio** to **Makoto YM2608**, then run. A game ROM that detects a Makoto can use the same profile.
2. Run `VGMPLAY SONG.VGM` from the Nextor command prompt.
3. Check that VGMPlay lists **Makoto** as the sound device.

YM2612 VGMs that use the DAC channel (PCM samples) need the turbo R PCM output that VGMPlay uses for them; the Makoto profile does not add one. A real Makoto has no PCM output other than the ADPCM-B channel, so on other machines those samples are skipped, as with the real card. In Nextor sessions Core 1 is shared with the storage backend, so very dense FM songs may stutter while the card is busy.

## SCC/SCC+ sound emulation

The PicoVerse 2350 Explorer firmware can emulate the Konami SCC and SCC+ (SCC-I) sound chips in hardware, generating audio through an I2S DAC connected to the RP2350. This gives MSX games that use SCC or SCC+ sound their full soundtrack without requiring an original SCC cartridge. Native SCC/SCC+ profiles attach the emulated SCC to Konami SCC or Manbow2 mapper launches; external SCC/SCC+ profiles expose the emulated chip as a separate virtual cartridge subslot for non-SYSTEM ROMs and Sunrise Nextor SYSTEM entries that search another slot for SCC hardware.

## Dual PSG sound emulation

The PicoVerse 2350 Explorer firmware can also emulate a second AY-3-8910 compatible PSG for ROMs that write to the standard secondary PSG ports. The Pico captures writes to `0x10` and `0x11`, feeds them to the emulated PSG, and streams the generated audio through the same I2S DAC path used by the other cartridge audio engines.

The MSX's internal PSG remains active as usual. The Dual PSG profile adds the external/secondary PSG only; software must be written or patched to use ports `0x10` and `0x11` for the extra three channels.

For firmware architecture, port handling, audio routing, and LoadROM/Explorer differences, see the [PicoVerse 2350 Dual PSG implementation guide](./msx-picoverse-2350-dualpsg.md).

## Primary PSG mirroring

Explorer can also mirror the normal MSX PSG output through the cartridge DAC. This is controlled by the separate **PSG** field on the ROM screen, not by the Audio profile field.

When **PSG: Yes** is selected, the Pico captures writes to the primary PSG ports `0xA0` and `0xA1`, feeds them to an AY/YM-compatible `emu2149` instance, and mixes the generated samples into the active I2S audio stream. If no other cartridge audio profile is selected, Explorer starts a PSG-only I2S audio loop. If SCC, SCC+, external SCC/SCC+, Dual PSG, MSX-MUSIC, or YM2151/SFG is selected, the primary PSG mirror is mixed into that profile's DAC stream. In the specific **Dual PSG + PSG** combination, Explorer outputs the Dual PSG stream on left and the primary PSG mirror on right.

This does not replace or mute the physical PSG inside the MSX. It is useful when you want ROM PSG music and effects on the same cartridge DAC output as SCC, Dual PSG, or MSX-MUSIC.

## MSX-MUSIC emulation

The PicoVerse 2350 Explorer firmware can emulate the YM2413/MSX-MUSIC audio chip and expose an FM-PAC-compatible BIOS in an expanded cartridge slot when the **MSX-MUSIC** audio profile is selected. The BIOS is stored as a hidden payload in the Explorer UF2 after the WiFi configuration and ESP8266P BIOS payloads; it is read from flash at launch time and is not compiled into the Pico firmware binary.

MSX-MUSIC uses I/O ports `0x7C` for register select and `0x7D` for data writes, with synthesized audio routed to the same I2S DAC path used by the other Explorer audio profiles. The profile is mutually exclusive with SCC, SCC+, and Dual PSG, and is only offered for regular non-SYSTEM ROMs that are not Konami SCC or Manbow2.

## YM2151 / Yamaha SFG emulation

Explorer can expose a virtual Yamaha SFG01/SFG05-style YM2151 device for supported non-SYSTEM ROMs and Sunrise Nextor SYSTEM entries. For game ROMs, the selected game mapper stays in subslot 0 and the SFG-like surface appears in subslot 1. For Sunrise Nextor SYSTEM entries, Explorer keeps the Nextor ROM and mapper RAM layout active and places the SFG-like surface in the free expanded subslot.

The SFG register window is memory-mapped, following the SFG layout used by emulator and hardware references: slot-local `0x3FF0` selects the YM2151 register, and slot-local `0x3FF1` writes YM2151 data or reads YM2151 status. Outside the top register aperture, the virtual SFG subslot reads from the selected 32K BIOS image stored in the Explorer flash payload.

## External references

- NataliaPC MSX File Hunter Browser: https://github.com/nataliapc/msx_filehunterbrowser
- File Hunter service: http://file-hunter.com/
- RBSC SFG_Cartridge project, used as an SFG register-map and cartridge behavior reference: https://github.com/RBSC/SFG_Cartridge
- openMSX Yamaha SFG implementation, used as an emulator behavior reference: https://github.com/openMSX/openMSX

Author: Cristiano Goncalves
Last updated: 06/13/2026
