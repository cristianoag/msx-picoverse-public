# Change Log

## PicoVerse 2040 LoadROM v2.69

- `make romupdate` now refreshes only LoadROM's own `tool/src/romdb.h`, passed to `../tools/gen_romdb.py` with `-o`, no longer the MultiROM copy.

- Build: `tool/Makefile` now supports Linux (from public PR #125 by @pvmm). On Windows it uses the bundled `utils/xxd.exe` and produces `loadrom.exe`; elsewhere it uses the system `xxd` and produces `loadrom`. Added the `XXD`/`EXE` platform variables, replaced hard-coded `loadrom.exe` in the package target, and made `clean` remove the platform output file.
- MSX-MIDI firmware (`pico/midi`): now follows the MSX Datapack Vol. 3 external cartridge specification. Added the write-only configuration port `0xE2` (`midi.h`: `MIDI_PORT_CONFIG`, `MIDI_CONFIG_EN_DENY` bit 7, `MIDI_CONFIG_E8_LIMITED` bit 0). After power-up the cartridge is denied (`EN=1`) with `E8=1`, so it answers no I/O port and never drives the data bus until software enables it. With `EN=0` it answers `0xE0`/`0xE1` (`E8=1`) or `0xE8`–`0xEF` (`E8=0`) and switches between the two ranges automatically on each `0xE2` write. `midi_main.c` maps every I/O read/write through `midi_map_port()`; denied or out-of-range reads are released with a tri-state token. This avoids bus contention with a built-in MSX-MIDI such as the Panasonic FS-A1GT. Not built or hardware-tested yet. Known limits: no `/RESET` input (a warm reset keeps the last `0xE2` value), no 16 KB `MIDI` signature ROM, and `/WAIT` is still asserted on every I/O read.
- Docs: updated `docs/msx-picoverse-2040-msx-midi.md` (new "External Cartridge Configuration (Port `0xE2`)" section, port map, compatibility notes, references), the 2040 features list, the public README and the LoadROM tool manual for the new behavior, and credited @spacemoai (on X/Twitter) for the call-out to follow the MSX-MIDI standard.
- Docs: marked the USB keyboard (`-k`) and USB joystick (`-j`) firmware as **TEST PURPOSES ONLY — USE AT YOUR OWN RISK** (not MSX-spec compliant, may cause bus contention and potentially damage the computer) in `docs/msx-picoverse-2040-keyboard.md`, `docs/msx-picoverse-2040-joystick.md`, the 2040 features list, the public README and the LoadROM tool manual (option list, loading sections and limitations). No firmware change for those two.
- Bumped the aggregate and PC tool versions to v2.69 (`Makefile`, `tool/Makefile`). Firmware, `tool/src/midi_fw.h` and `tool/dist/loadrom.exe` still need to be rebuilt.

## PicoVerse 2040 LoadROM v2.68

- Updated the embedded Nextor 3 ROM from 3.0.0 to the official 128 KB `resources/Nextor-3.0.1.SunriseIDE.MasterOnly.ROM` (SunriseIDE-Nextor-driver release `v0.1.9-blueMSX-v0.1.5-Nextor-3.0.1`). Updated the generated header symbol, `-s3`/`-m3` names/help and related manuals; Nextor 2.1.4, loaders and UF2 layouts are unchanged. Project version stays v2.68.
- Regenerated `tool/src/nextor3.h` and rebuilt `tool/dist/loadrom.exe`. Verified the official ROM/header SHA-256, unchanged tool version, and exact UF2 names, record fields and firmware/kernel bytes for all four Nextor modes and the Nextor 3 aliases. Hardware boot not tested.
- Added `make romupdate` to the aggregate Makefile: runs `../tools/gen_romdb.py` (`PYTHON` overridable) to refresh the ROM mapper SHA1 database `tool/src/romdb.h`. The default `make` now runs it first (a failed download only warns and the committed header is used).
- Refreshed `tool/src/romdb.h` with `make romupdate` (3555 entries, database timestamp 2026-12-11) and rebuilt `tool/dist/loadrom.exe`.
- Bumped the aggregate and PC tool versions to v2.68.

## PicoVerse 2040 LoadROM v2.67

- Joystick firmware (`pico/joystick`): added Xbox 360 wireless receiver (XUSB, interface class `0xFF`/`0x5D`/`0x81`) support to the existing XInput class driver in `xinput_host.c`/`xinput_host.h`. Each receiver interface is one pad slot (up to 4); the driver sends the receiver a presence request, assigns an MSX port when a pad connects, releases it (state back to `0xFF`) when it leaves, and decodes the 20-byte XInput report that follows the 4-byte receiver header. Wired Xbox 360 (`0x5D`/`0x01`) and Xbox One (GIP) handling is unchanged.
- Xbox 360 wired and wireless pads now get their player LED lit for the assigned MSX port (queued and retried from the OUT completion callback while the endpoint is busy).
- HID gamepads and Xbox controllers now share the two MSX ports: `hid_gamepad_port_in_use()` / `xinput_port_in_use()` replace the independent allocators, so a HID pad and an Xbox pad can no longer land on the same port. `XINPUT_MAX_DEVICES` raised from 2 to 4 for the receiver interfaces.
- Bumped the aggregate and PC tool versions to v2.67 and rebuilt `pico/joystick/dist/joystick.bin` (32396 bytes), `tool/src/joystick_fw.h` and `tool/dist/loadrom.exe`. 
- Docs: updated `docs/msx-picoverse-2040-joystick.md` for the wireless receiver, LED and shared port allocation.

## PicoVerse 2040 LoadROM v2.66

- Refreshed the ROM mapper SHA1 database (3363 entries, from the latest Vampier softwaredb) by re-running `gen_romdb.py`: `tool/src/romdb.h`.

- Bumped the aggregate and PC tool versions to v2.66.
- Replaced the Nextor 3 beta 2 resource with the official 128 KB `resources/Nextor-3.0.0.SunriseIDE.MasterOnly.ROM` from release `v0.1.8-blueMSX-v0.1.5-Nextor-3.0`, and updated the generated header symbol.
- Updated `-s3` / `--sunrise3` and `-m3` / `--mapper3` help, SYSTEM names and related manuals for released Nextor 3.0.0. Kept Nextor 2.1.4, USB loaders, mapper types and UF2 layouts unchanged.
- Validation: packaged tool build, official ROM size/SHA-256, released help/version, all four Nextor modes and new aliases pass. Verified exact record names/padding, types, sizes, offsets and firmware/kernel payloads. 

## PicoVerse 2040 Loadrom v2.65

- Version bumped to v2.65 (top-level and tool Makefiles).
- Moved all five RP2040 firmwares (`pico/loadrom`, `pico/keyboard`, `pico/midi`, `pico/midipac`, `pico/joystick`) from Pico SDK 2.2.0 to Pico SDK 2.3.1 (including its bundled TinyUSB), from the Arm GNU Toolchain 13.3.Rel1 to 15.2.Rel1 (GCC 15.2.1) and from picotool 2.2.0-a4 / 2.1.1 to 2.3.1. Each `CMakeLists.txt` now sets `sdkVersion 2.3.1`, `toolchainVersion 15_2_Rel1` and `picotoolVersion 2.3.1`; the keyboard, midi, midipac and joystick files carry the extension's version block twice, and both copies were updated so the later one (which used to pin picotool 2.1.1) no longer overrides the first. The SDK, toolchain, picotool and pioasm are expected under `~/.pico-sdk/sdk/2.3.1`, `~/.pico-sdk/toolchain/15_2_Rel1`, `~/.pico-sdk/picotool/2.3.1` and `~/.pico-sdk/tools/2.3.1`. The old `pico/*/build` directories must be removed once so CMake reconfigures (`make clean` does this).
- Clean `make all` builds all five firmwares and the tool without source changes. `dist/*.bin` sizes (bytes, old to new): loadrom 44500 to 42656, keyboard 28796 to 26984, midi 27460 to 25512, midipac 61172 to 59864, joystick 32036 to 30876. The embedded headers and `tool/dist/loadrom.exe` were regenerated.
- `tool/Makefile` now embeds `pico/joystick/dist/joystick.bin` into `tool/src/joystick_fw.h` like the other firmwares (new rule, build dependency and `clean` entry). Before, that header was a stale hand-made copy that the build never refreshed, so `-j` would have kept shipping the previous joystick firmware. It is now generated by `xxd` with the same symbol name, and a `-j` UF2 was generated with the new 30876-byte image.
- Sanity check: the rebuilt tool generates UF2 files for the keyboard (`-k`) and joystick (`-j`) firmwares. None of the firmwares has been tested on hardware yet; the MSX bus, USB host and MIDI paths need a check on a real MSX with the new SDK and compiler before release.

## PicoVerse 2040 Loadrom v2.64

- Version bumped to v2.64 (top-level and tool Makefiles).
- Added the `-s3` / `--sunrise3` and `-m3` / `--mapper3` tool options for testing Nextor 3, modelled on the 2350 Explorer/LoadROM `-s3` implementation. They build `Nextor Sunrise 3.0.0 Beta 2` and `Nextor Sunrise 3.0.0 Beta 2+Mapper` system images with Konamiman's Nextor 3.0.0 beta 2 Sunrise IDE MasterOnly kernel (128 KB, SunriseIDE-Nextor-driver `v0.1.8-blueMSX-v0.1.5-Nextor-3.0-beta.2` release, same ROM as the 2350 projects). They reuse the existing Sunrise (10) and Sunrise+Mapper (11, 192KB mapper) types, so the RP2040 firmware is unchanged; the beta 2 driver sends the same ATA commands as 2.1.4. Booting beta 2 on hardware is not yet validated.
- `-s`, `-m`, `-s3` and `-m3` are now mutually exclusive, and `-k`, `-i`, `-p`, `-j` reject all four. The Nextor modes still reject an external ROM file. The tool refuses to build a Nextor image whose embedded kernel is not 128 KB. The `-h` help text lists the new options and labels `-s`/`-m` as Nextor 2.1.4.
- Renamed `nextor/kernel/` to `resources/`, which now holds both `Nextor-2.1.4.SunriseIDE.MasterOnly.ROM` and `Nextor-3.0.0-beta2.SunriseIDE.MasterOnly.ROM`. `tool/Makefile` embeds them from there as `tool/src/nextor_sunrise.h` (symbol now `___resources_Nextor_2_1_4_...`) and the new `tool/src/nextor3.h`, and cleans both headers. Removed the stale commented-out non-MasterOnly kernel path.
- Fixed `create_uf2_file()` copying a fixed 50 bytes from the ROM name, which read past the short Nextor name literals and filled the rest of the config-record name field with unrelated strings. The name is now copied up to its terminator into the zero-filled record. A regular ROM UF2 is byte-identical to v2.63's.
- Checked `-s`, `-m`, `-s3` and `-m3` UF2s: firmware, record type (10/11), size, offset and the embedded kernel bytes match the expected 2.1.4 or 3.0.0 beta 2 ROM. Rebuilt `tool/dist/loadrom.exe`.
- Docs: 2040 LoadROM tool manual (option matrix, options, Nextor 3 workflow, limitations), the 2040 Sunrise Nextor implementation notes (embedded kernels and record names) and the public README.
## PicoVerse 2040 Loadrom v2.63

- Version bumped to v2.63 (top-level and tool Makefiles).
- `../tools/gen_romdb.py` now downloads the latest database by default from Vampier's ROM DB (`https://romdb.vampier.net/Archive/xml-msxromsdb.zip`) and reads `softwaredb.xml` from the zip in memory, so a local openMSX install is no longer needed. A local `softwaredb.xml` or `.zip` can still be passed as an argument for offline use. The generated header now records the source and the database timestamp. The script also accepts the `ASCII16-X` and lowercase `konami` mapper names used by this database.
- Regenerated `tool/src/romdb.h` from the 2026-10-03 database: 3115 → 3218 entries (103 added, none removed or changed), including 31 ASCII16-X ROMs (mapper 12) that the old DB never matched. Rebuilt `tool/dist/loadrom.exe`.

## PicoVerse 2040 Loadrom v2.62

- Version bumped to v2.62 (top-level and tool Makefiles).
- Fixed lost bank-switch writes in every banked mapper loop (`banked8_loop` for Konami/Konami-SCC/ASCII8, plus ASCII16, ASCII16-X, Neo-8 and Neo-16). Those loops blocked on `pio_sm_get_blocking()` for the next cartridge read and only drained the memory write captor FIFO before and after it, so game code executing from MSX RAM that issued a burst of segment switches without any intervening cartridge read overflowed the 8-entry RX FIFO. The write state machine then stalled on `push block` and the extra switches were silently dropped, leaving the mapper register on a stale segment (and, with an ASCII16-X/Neo cache miss, forcing the bank refill to run while `/WAIT` was already asserted). Added `pio_get_read_draining_writes()`, which drains the memory write FIFO while waiting for the next read, and switched all banked loops to it. Same fix as PicoVerse 2350 Loadrom v2.70, reported with "Go Figure v1.2" (ASCII16-X), which alternates the page-1 segment twice per call from a page-3 RAM routine and hung on the palette cross-fade.
- Kept the new idle loop at the same read-response latency as the previous blocking wait by sampling `FSTAT` once per iteration and testing the read and write RX-empty flags from that single sample. Polling the two FIFOs with separate `pio_sm_is_rx_fifo_empty()` calls doubled the PIO register accesses in the loop, which on the Cortex-M0+ stretched `/WAIT` on every cartridge read enough to slow VDP transfer loops and trigger "VDP too slow" reports in timing-sensitive games.

## PicoVerse 2040 Loadrom v2.61

- Fixed the PC tool mapper-detection read path to reject truncated ROM reads before hashing or scanning the allocated ROM buffer.
- Version bumped to v2.61 (top-level and tool Makefiles).

## PicoVerse 2040 Loadrom v2.60

- Refreshed the generated ROM mapper SHA1 database from the current openMSX `softwaredb.xml` and updated the generator to parse the new attribute-based XML format.
  
## PicoVerse 2040 Loadrom v2.59

- Bumped the loadrom.pio version to v2.59.
- Changed the PIO LoadROM memory-read `/WAIT` driver to open-drain behaviour: the cartridge now pulls `/WAIT` low only while stretching its own slot read cycles and releases the shared line as hi-Z afterward, avoiding contention with another `/WAIT`-using cartridge in the other MSX slot.
- Changed the MIDI and joystick I/O read `/WAIT` responders to the same open-drain behaviour so those auxiliary firmware targets no longer drive the shared `/WAIT` line high when idle or after an I/O read response.

## PicoVerse 2040 Loadrom v2.58

- Bumped the loadrom.pio version to v2.58.
- Set all loadrom.pio firmware target system clocks to 230 MHz to improve stability with pico boards with bad quality flash memory.
