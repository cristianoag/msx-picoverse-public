# MSX PicoVerse 2350 Explorer: MSX-STEREO audio profile

MSX-STEREO (saved audio profile **19**, since Explorer v2.68) emulates **MSX-MUSIC and MSX-AUDIO at the same time**, one chip per stereo channel, for software that drives both sound chips directly through their I/O ports.

| | |
| --- | --- |
| Left channel | Yamaha **YM2413** (MSX-MUSIC / OPLL): melody and rhythm |
| Right channel | Yamaha **Y8950** (MSX-AUDIO): FM, rhythm and ADPCM-B |
| MSX-MUSIC ports | `0x7C` (register select), `0x7D` (data): write only |
| MSX-AUDIO ports | `0xC0` (register select / status), `0xC1` (data) |
| Output | 16-bit stereo I2S at 49,716 Hz (both chips' native rate) |
| ADPCM-B RAM | 256 KB of PSRAM (top of the PSRAM), when free |
| BIOS | none: no FM-PAC BIOS, no MSX-AUDIO BIOS, no work RAM |
| PSG mirror | off |
| System clock | 210 MHz (unchanged) |

The two chips are **never mixed into a mono signal**: every YM2413 sample goes to the left I2S slot and every Y8950 sample to the right one. The per-ROM **Volume** option applies to both channels. Each chip has its own compile-time gain (`MSXSTEREO_OPLL_GAIN_NUM` and `MSXSTEREO_Y8950_GAIN_NUM`, in 1/32, in `pico/explorer/src/audio/msx_stereo.inc`); the defaults (36 and 32) make one full-volume voice peak at the same level on both sides (about 4,100). Every step saturates, so a loud chip clips instead of wrapping and never spills into the other channel.

## What it is for, and what it is not

MSX-STEREO is for software that accesses the chips' ports itself (music players, VGM players, trackers, demos, test programs). **It does not provide BIOS-based detection**: there is no `APRLOPLL` header, no `CALL MUSIC` and no `CALL AUDIO`, and no memory is mapped for either chip. Software that finds the cards through their ROM headers will not find them. Use the **MSX-MUSIC** profile (FM-PAC BIOS) or the **MSX-AUDIO** profile (NMS-1205 BIOS) for that.

Because nothing is mapped, the profile does not add a subslot or an expanded slot, does not restart the MSX at the first boot and does not change the flash layout.

## Where it is offered

The rule is the MSX-AUDIO's (`msxaudio_mapper_supported()`, itself the Makoto's). None of those restrictions came from the BIOS: they come from needing plain I/O ports and 256 KB of PSRAM at the top, so MSX-STEREO is offered for exactly the same entries.

| Entry | MSX-STEREO |
| --- | --- |
| Game ROMs: plain 16/32/48/64 KB, ASCII8, ASCII16, Konami, Konami SCC, NEO-8, NEO-16, Planar64, Manbow2 | Yes |
| ASCII16-X (`ASC16X`, flash presented) | Yes (any size) |
| ASCII16-X FlashROM (`ASC16X-FR`) | Yes up to 4 MB; not offered above 4 MB (the writable array needs all of the PSRAM) |
| Sunrise Nextor SYSTEM entries (SD or USB, with or without the 1 MB mapper) | Yes (Core 1 is shared with the storage backend) |
| Carnivore2 Nextor SYSTEM entries | Yes (no BIOS subslot is taken) |
| `.DSK` images | Yes (not with the DSK **Megaram** option, like the other profiles) |
| Nextor SYSTEM entries with **WiFi: Yes** | No audio profile, as for every profile |
| MegaRAM entries, PicoAmp, folders, MP3/WAV | No |

## Implementation

* `ymfm` for both chips. The standalone MSX-MUSIC profile uses `emu2413`, whose 128 KB `tll_table` is the OPLL table arena that the Y8950 and the other FM cores borrow (`OPLL_borrow_table_memory()`), so the two cannot run together. The standalone MSX-MUSIC and MSX-AUDIO profiles are unchanged.
* `src/audio/chips/emuymfm2413.cpp/.h` wrap `ymfm::ym2413` (placement new in memory lent by the firmware, like `emuy8950`). The Y8950 is the existing `emuy8950` wrapper: ADPCM-B RAM, timers, `/INT`, status reads, the I/O pins, reset.
* `src/audio/msx_stereo.inc` holds the profile. It reuses the MSX-AUDIO's shared queue and read hand-off (`msxaudio_queue_write()`, `msxaudio_chip_read()`), its PSRAM reservation (`msxaudio_reserve_adpcm_ram()`) and its I2S output (`msxaudio_audio_init()`: one pool, adopted from the menu MP3 player when it was playing, retuned to 49,716 Hz).
* **Ownership.** Core 1 owns both chips and does all the emulation and all the audio generation. Where Core 0 owns the I/O FIFOs (game ROMs and the mapper-style loops) it puts **every write of either chip into one ordered queue** (2,048 entries, register address and data in order), and forwards Y8950 reads to Core 1 after Core 1 has applied every earlier write, while `/WAIT` holds the Z80. Where Core 1 owns the FIFOs (the plain Nextor loops) it serves the bus itself. No blocking is added to the cartridge memory paths: a full queue drops a write after a bounded wait instead of stalling the bus, and a read that Core 1 does not answer times out with `0xFF`. Reads of `0x7C`/`0x7D` and of every other port are released undriven.
* **Per frame:** Core 1 services the I/O, renders one YM2413 sample and one Y8950 sample (`YMFM2413_Clock()`, `Y8950_Clock()`), applies each chip's gain and the global volume and stores left and right. I/O is serviced before every frame, so a Y8950 read holds `/WAIT` for at most one frame (about 20 us) plus the render time of that frame.

### The YM2413 must run at its native rate

`ymfm_opl.cpp` is built with `OPL4_OUTPUT_STEP=2`, which makes each generated OPL4 sample cover two native periods. The step is selected per register set (`fm_output_step` in `ymfm_fm.h`): the OPL4 set is reduced and the OPL1 set (Y8950) is native. The OPLL set used to inherit the doubled step, so a 440 Hz YM2413 note measured **880 Hz**. `fm_output_step<opll_registers>` is now pinned to 1, so the YM2413 always advances one native sample per generated sample (440 Hz measured 441 Hz over one second). `OPL4_OUTPUT_STEP` itself stays 2 and the OPL4 keeps its reduced rate (its 20.48 ms timer still fires after 456 samples at 22.05 kHz); Makoto and the other cores do not use these register sets.

### Memory

| Item | Bytes |
| --- | --- |
| YM2413 (`ymfm::ym2413`) | 4,800 |
| Y8950 (`ymfm::y8950`) | 2,624 |
| Queue and control (`msxaudio_shared_t`) | 4,116 |
| Total, with 16-byte alignment | 11,572 of the 32,768-byte chip limit (`FM_ARENA_CHIP_LIMIT`) |

All of it is built in the first 32 KB of the borrowed OPLL table arena, so the ASCII16-X bank cache (which takes the rest of the arena as internal SRAM, 6 slots: there is no BIOS work RAM to leave out) and the FlashROM bank cache are untouched. Permanent SRAM grows by 64 bytes in the linked firmware (the heap keeps 43,752 bytes against the 43,008 the MP3 decoder needs). The 256 KB ADPCM-B RAM is the top of the PSRAM (`psram_mgr.reserved_top` keeps later allocations out of it); when ROM data has already reached it, ADPCM reads return `0xFF` and the FM parts still play.

## Performance (210 MHz)

An RP2350 at 210 MHz has about 4,224 cycles per stereo frame at 49,716 Hz. Core 1 now renders two ymfm chips per frame instead of one. Measured on the host (x86, same ymfm code and the firmware's `OPL4_OUTPUT_STEP=2` build, 9 voices playing on each chip, the worst case): a stereo frame costs **1.8-1.9 times** a Y8950 frame (YM2413 about 295 ns, Y8950 about 274 ns, both 489-566 ns on the host). Absolute host numbers say nothing about the RP2350, and idle channels are skipped (`OPL4_SKIP_INACTIVE_FM`), so real music costs less than that worst case. **No RP2350 measurement has been made.** If 210 MHz turns out to be too little for very dense music on both chips, the options are the optional 300 MHz variant (as the OPL4 OVERCLOCK profile does, with its caveat that some MSX computers do not tolerate the faster bus timing; it is deliberately not enabled here) or rendering the dense chip at a lower rate. Neither is implemented.

### Diagnostics build

Set `EXPLORER_MSXSTEREO_DIAG` to `1` in `pico/explorer/CMakeLists.txt` (it is `0` in production) to build the profile with counters, kept per window of 1,024 buffers in `msxstereo_diag_last`: cycles per frame of the YM2413 and of the Y8950 (DWT cycle counter of Core 1), total render cycles per frame and the worst buffer, the audio core utilisation, **late buffers** (a buffer that took longer to render than it lasts, 256 / 49,716 s), the deepest write queue seen by Core 0, **queue overflows** (dropped writes), and the **Y8950 read latency** (the longest Core 0 wait for Core 1's answer). With `EXPLORER_USB_STDIO_DEBUG` too, sending `m` to the CDC port prints the last window.

## Hardware test procedure

This profile has **not been tested on RP2350 hardware**; the host tests (`make test`: `msx_stereo`, `msx_stereo_io`) cover the emulation, the routing and the I/O service only. On a real MSX:

1. **Stereo separation and pitch** (no special software): in an MSX-BASIC session started from an entry with the MSX-STEREO profile (a plain game ROM, a Nextor entry or a `.DSK`), run

   ```basic
   10 REM YM2413 440 Hz on the LEFT channel (instrument 1, volume 3)
   20 OUT &H7C,&H30:OUT &H7D,&H13
   30 OUT &H7C,&H10:OUT &H7D,&H22
   40 OUT &H7C,&H20:OUT &H7D,&H19
   50 REM Y8950 660 Hz on the RIGHT channel
   60 FOR I=1 TO 11:READ R,V:OUT &HC0,R:OUT &HC1,V:NEXT
   70 DATA &H20,&H21,&H23,&H21,&H40,&H3F,&H43,&H00,&H60,&HF0,&H63,&HF0
   80 DATA &H80,&H0F,&H83,&H0F,&HC0,&H01,&HA0,&H66,&HB0,&H33
   ```

   Expected: a tone only in the left speaker and a higher tone only in the right one. Disconnect one side to confirm the other stays silent. Stop with `OUT &H7C,&H20:OUT &H7D,&H09` and `OUT &HC0,&HB0:OUT &HC1,&H13`. `PRINT INP(&HC0)` should read `6` (the status bits that always read 1) when no timer has fired.
2. **Software that uses both chips**: a VGM player or tracker that plays a YM2413 and a Y8950 together (for example a VGM with both chips), looking for: each chip only on its own side, correct pitch against the same song on openMSX or a real MSX-MUSIC/MSX-AUDIO pair (a doubled pitch on the left would mean the native-rate fix is missing), ADPCM-B samples (drums or speech) on the right only and not choppy, and rhythm-mode drums on the left (YM2413) and the right (Y8950).
3. **Underruns and bus stability**: play a dense song (many voices on both chips) for several minutes, from a game ROM and from a Nextor entry (where Core 1 also serves the storage). Listen for crackle, dropouts or slowed tempo (underruns), check that the MSX does not hang or glitch (the VDP interrupt, the keyboard and the disk stay responsive) and, with the diagnostics build, that late buffers stay at 0 and the queue overflows at 0. Note the cycles per frame of each chip against the roughly 4,224 available.
4. **Timers and `/INT`**: software that waits on a Y8950 timer (`INP(&HC0)` bits 6 and 7, or an interrupt handler) should keep time; a wrong tempo would point at the sample rate.
5. **Other profiles**: launch the same entry with MSX-MUSIC and with MSX-AUDIO afterwards and confirm they still work (their BIOS, `CALL MUSIC`/`CALL AUDIO` and the expanded slot).

## Limitations

* No BIOS, so no `CALL MUSIC`/`CALL AUDIO` and no detection through the cards' ROM headers; no FM-PAC registers or SRAM.
* The YM2413 is not readable (the real chip has no readable register) and its rhythm section is ymfm's: it follows ymfm's accuracy.
* Real MSX hardware that already has a built-in MSX-MUSIC also answers ports `0x7C`/`0x7D`: both play (the machine's chip in the machine's mix, the cartridge's on the left).
* The audio core is shared with the storage backend in Nextor sessions, so heavy disk transfers can briefly delay the sound.
* Throughput at 210 MHz with both chips under heavy load has not been measured on the RP2350 (see above).

## openMSX

The openMSX add-on creates an `MSX-MUSIC` device on ports `0x7C`/`0x7D` with `<mode>left</mode>` and a `MSX-AUDIO` device on `0xC0`/`0xC1` with 256 KB of sample RAM and `<mode>right</mode>` (the device balances read `-100` and `+100`), with no BIOS mapped and no subslot. openMSX's `MSX-MUSIC` device insists on a ROM image, so the add-on gives it a 16 KB file of `0xFF` that is never mapped. If the emulated machine already has an MSX-MUSIC (for example the C-BIOS machines), it answers on the same ports too. See [the openMSX guide](./msx-picoverse-2350-openmsx.md).
