# Native SMS and NEOS v2 • Explorer 2.71

Experimental pair with NEO9990 Universal in default Superimpose. Use a direct,
unexpanded primary slot. Remove other expansion cards. Verify exclusive port
ownership first, including V9990 P#C and aliases on the companion. Do not
launch on an unverified 6C bus or with an external graphics job running.
There is no reliable software test for two physical drivers. NEO must refuse
preparation when busy. No companion hardware or electrical trace was available
for this implementation.

The list shows the title without its extension and SMS in the type column.
Enter opens the ROM detail screen. Use up/down to select Mapper, Audio,
Volume or Run and left/right to change a setting. Choose Sega (default) or
Codemasters and SN76489 with or without YM2413. Enter on Run saves the
settings in the title's PVC file. Space from the list runs with saved options.
Esc returns. The launcher remembers the file in PICOVERSE.PVL after staging,
before NEOS, so a failed handshake can also leave the title selected.
If the NEOS signature is missing, the menu shows `NEO9990 not detected!`
until a keypress. A version mismatch, slot error or failed staging still
shows `Check SMS, slot or NEOS`.
Both options and last selection require a writable microSD. IDs 25 and 26 fit the
existing five-bit field. Keep the .sms suffix in the name and sidecar to
separate the MSX title of the same name. The flash tool embeds original bytes.
F uses the existing flash copy path. Stage on the Pico before unlocking NEO.
SD still needs room for the complete file in the 4 MiB region.
The flash-copy shortcut F applies in the file list.

## Protocol

See [constants](../sms/neos.h), [Z80 source](../sms/launch.asm) and
[expected transactions](../sms/expected.txt). There is no startup probe.
The Z80 writes 4E 45 4F 53 02 to 6C, selects 10 through 15 in order and
reads immediately after each selector. Expect NEOS, version 02, then both low
capability bits. Reject FF, echo or malformed replies. NEO must hold each
reply stable, ignore unrelated ports, forget invalid sequences and expire
identification after 100 ms idle. W20 prepares without releasing the host
picture, recycling live VRAM, enabling SMS ports or generating interrupts.
R00 is busy, RA5 ready, RE0 failure. NEO expires preparation after 500 ms
idle, refreshed by reads. W00 cancels. WA5 is valid only in READY and has
no final read. NEO must pre-arm the first access, switch visible output at
a frame boundary and disable management and external engines until reset.

The poll loop takes 62 base T states per busy iteration plus MSX opcode waits
(9 M1 fetches). 10,000 iterations allow about 198 ms at 3.579545 MHz with
one wait per M1. Extra cartridge waits consume the remaining margin to
250 ms. Measure on target before relying on this bound. Interrupts are
masked throughout polling. The menu enters with interrupts enabled. Failure
returns with its original slot map and host VDP, and releases staged audio.
The turbo R Z80 request occurs only after READY. Use normal Z80 speed on
other hosts. No R800 timing claim.

## Bus ownership

Memory SM0 waits on /SLTSL and /RD, asserts /WAIT via direction, captures
A0–A15, pulls one token, drives data, releases /WAIT, waits for /RD high
and releases D0–D7. SM1 captures one selected /WR then waits for deassertion.
No page filter exists in these programs. The menu limits responses in
software. Once live all four pages respond. The dedicated PIO2 SM1 samples
/IORQ plus /WR until the trailing edge. No /RD or /WR on interrupt acknowledge
means no transaction. Only the low byte is compared. Only writes to 7E/7F
reach the SN76489. No I/O read SM or /BUSDIR driver is started. The menu
dispatch never goes through MSX mapper/audio discovery or its DMA readers.

NEO owns 7E/7F reads and BE/BF data/control/status, host shadow 98–9B and
its normal 60–6F and 88–8C/8D/8F modes outside SMS. No SMS responses on
DC/DD, 3E/3F or aliases. Other installed devices or the host may
still respond to game writes. No TH latch or Pause/NMI.
Enable YM2413 only on a host without an active MSX-MUSIC or other F0–F2 device.
In that mode F0 selects a YM2413 register, F1 writes data and F2 low bits
select PSG only (0, initial), FM only (1), silence (2) or half-gain sum
(3). There is no F2 detection read. Software requiring it may decline FM.
See the [SMS audio control reference](https://www.smspower.org/Development/AudioControlPort).

Explorer applies 5x gain to SMS FM in modes 1 and 3. Mode 3 averages
the boosted FM and PSG samples. Both modes use a soft limiter above
24,000 before the master volume adjustment. PSG-only output is unchanged.

The host balance test starts each chip fresh and measures one second at
full volume with three distinct PSG tones plus noise or nine distinct FM
instruments. PSG measured 12,100 RMS. FM rose from 2,294 to 11,153 RMS,
about 0.7 dB below PSG. Individual games use different volume settings,
instruments and channel counts, so the balance varies.

In the peak stress test, three full-volume tones plus noise and nine FM voices
produced these absolute 16-bit peaks before the Explorer volume adjustment.
The test rendered one second per setting. These are sample values for this
signal, without any DAC or analog measurements.

| F2 | Peak | Remaining to 32767 |
|---|---:|---:|
| 0 | 28259 | 4508 |
| 1 | 31221 | 1546 |
| 2 | 0 | 32767 |
| 3 | 30200 | 2567 |

USB-C power and HID host scheduling have not been validated. The existing
USB storage stack alone does not establish a safe controller backend.

### Player one

Use the MSX joystick in port 1 or the cursor keys with Space (button 1)
and Ctrl (button 2). Both input sources can be active at once. The launcher
selects AY register 14. The keyboard routine scans rows 8 and 6, preserves
the upper PPI outputs and restores the original row before reading A2.

Explorer patches the staged image during launch. The original file and
flash contents stay intact. Explorer looks up the normalized payload's
SHA-1 in a sorted table before trying control-flow analysis. A validated
copier header is excluded from the hash. Renaming a game has no effect.

The offline database in `sms/smsjoydb.csv` has 466 distinct payload profiles.
Offsets are hexadecimal file positions relative to the normalized payload,
including sites in switchable banks. Direct profiles change only the port
operand of an immediate DC or C0 read. Register profiles change the port
loaded into C or BC. The Rainbow Islands loop is limited to one iteration
to avoid reading A3 for player two. Ghouls n Ghosts (UE) combines both
pads, so its profile clears player two before the merge to prevent AY
bits 6 and 7 from registering as Up and Down. `mask` profiles also narrow
a `CPL; AND FF` any-input test to `AND 3F` for the same reason. All offsets
and expected instructions are checked before the first edit.

Altered Beast (UE), SHA-1 `413986f174799f094a8dd776d91dcf018ee17290`,
waits at 0316 for the title scanline handler to set C21A. On systems
that miss those interrupts, the game records fire presses but never
processes them. Explorer disables the title ripple at 02FB and skips
the wait at 031C. Frame interrupts still drive the title and gameplay.
The joystick reads at 0295, 0673 and 0837 use A2.

The following exact matches also support the MSX keyboard.

- The video diagnostic is checked byte for byte. Its controller read at
  0200 calls the combined routine and repeats the original bit test.
- Alex Kidd in Miracle World (UE), SHA-1
  `8cecf8ed0f765163b2657be1b0a3ce2a9cb767f4`, reads combined input at
  0367 and rejoins its own held and pressed calculation at 03C4.
- Aleste (JUE) [!] with 128 KiB and SHA-1
  `cba75b0d54df3c9a8e399851a05c194c7a05fbfe` gets a 59-byte replacement
  at 0411. The optional test runs the gameplay caller at 19E7 and checks
  held and newly pressed bits at C800 and C801.

For other images Explorer decodes Z80 instructions from reset in the first
32 KiB, following direct branches and calls and the IM 1 vector when detected.
It checks consumers of `IN A,(DC)` and `IN A,(C0)` including low-six-bit masks, saved
registers, OR C0, button tests and held/pressed calculations. For several
patterns it follows a jump or call to the consumer. A separate call site,
RAM pointer and matching held/pressed calculation can identify an additional
routine behind indirect dispatch. That heuristic can mistake data for code.
Conflicting instruction boundaries, analysis limits
or detected direct writes to host PSG/PPI control ports cancel the analysis.

The joystick-only patch changes the read port to A2. Keyboard support also
requires a simple immediate mask, a Sega board, a detected stack setup near reset and 96 consecutive
unreferenced FF bytes in the fixed first KiB. A shared helper replays the
displaced operation. Sites needing a different displaced operation use
joystick only. Indirect reads, other masks and code reached only through
bank switches or computed jumps can be missed. Static analysis cannot rule
out computed references to padding or changes to the AY register selection.
Games that check their ROM contents or rely on exact timing may be affected.

## Handoff trace

Both menu pages must name the same primary slot in A8. EXPTBL bit 7 for
that slot rejects expansion before stage, avoiding the FFFF subslot register.
The page 2 window B900–BAE6 overlays menu data only during launch.
The primary slot number is replicated into all four fields. D holds it.
The final stack access precedes the tail. IM 1, DI, AY silence and host
R1 frame disable are set. MSX2+ also clears R0 line enable and reads S1
then S0. MSX1 reads only S0.

Each row lists machine cycles in order. M denotes M1 opcode read, R an
operand read, W an I/O write. All reads through BAE6 are page 2 launcher
bytes. The example is the emulator trace for primary slot 1.

| A8 | Cycles | Instruction |
|---|---|---|
| D4 | M BAD0 3E, R BAD1 A5 | LD A,A5 |
| D4 | M BAD2 D3, R BAD3 6C, W A56C A5 | OUT (6C),A |
| D4 | M BAD4 7A | LD A,D |
| D4 | M BAD5 D3, R BAD6 A8, W 55A8 55 | OUT (A8),A |
| 55 | M BAD7 31, R BAD8 F0, R BAD9 DF | LD SP,DFF0 |
| 55 | M BADA 01, R BADB 00, R BADC 00 | LD BC,0 |
| 55 | M BADD 11, R BADE 00, R BADF 00 | LD DE,0 |
| 55 | M BAE0 21, R BAE1 00, R BAE2 00 | LD HL,0 |
| 55 | M BAE3 AF | XOR A |
| 55 | M BAE4 C3, R BAE5 00, R BAE6 00 | JP 0000, arm game |
| 55 | M 0000 F3 | First diagnostic opcode from SMS ROM |

The selected read at 0000 is held by the normal PIO /WAIT while the game
loop takes over and enables the preconfigured write captor. The first token
comes from the game. No AB header, stub or menu register remains mapped.
The entry contract leaves alternate registers and IX/IY unspecified.

## ROM compatibility

| Image | Evidence | Limits |
|---|---|---|
| diagnostic.sms, 32 KiB | Z80 model, two buffer types | Simulated IM 1, AY and VDP ports |
| banks.sms, 64 KiB | Z80 model, two buffer types | Four signatures, mirrored stack, FFFF and fixed vectors |
| Alex Kidd in Miracle World (UE) | Input and held/pressed update in Z80 model | Port 1 and keyboard in model, no physical validation |
| Aleste (JUE) [!], 128 KiB | Gameplay input routine in Z80 model | Port 1 and keyboard in model, no physical validation |
| 8/16/32 KiB flat | C tests | Mirrored by size |
| Sega banked | C tests | 16 KiB multiples to 4 MiB, modulo bank policy |
| Codemasters | C tests | Manual selection, 0000/4000/8000, optional upper 8 KiB RAM |
| Other games and boards | Input sites checked on a local collection | Board selection, peripherals and gameplay need separate verification |

Use Sega only for known compatible boards. A TMR SEGA tag does not identify
the mapper. Other boards cannot be reliably detected. Reject malformed
lengths, declared truncation and Game Gear regions. A copier prefix requires
a matching SMS region, exact length and checksum at the shifted header.
Raw ROMs may lack a header. Work RAM and 32 KiB cartridge SRAM are volatile.
FFFC–FFFF write through to RAM. DFFC–DFFF only update RAM. No files are
opened during gameplay. No save flush on reset or power loss.

## Reproduction and hardware acceptance

From 2350/software/explorer.pio with the project's Windows build tools

```powershell
python -m pip install --target build/z80lib z80==1.2.0
python sms/build.py --tool-build
make tool
powershell -ExecutionPolicy Bypass -File tests/sms.ps1
python -B sms/test_pack.py
make test
```

The optional `--tool-build` flag also places both diagnostic files in
`tool/build`. To test a local copy of the supported Aleste revision,
pass `-AlesteRom 'path\to\game.sms'` to `tests/sms.ps1`. No game file is bundled.

Run `tests/sms.ps1 -RomFolder 'path\to\games'` to stage every SMS file
recursively and produce `build/sms/input-report.csv`. The test executes
automatic and database edits in isolation, plus the keyboard and register
input routines with modeled ports. It compares the complete staged payload
against the expected edits. On the local collection, 528 of 540 files hit
the database and 10 used the heuristic. Two failed image validation.

For a second check, add `-TraceInput` to the folder test. This boots staged
images in a simplified Z80 model
with Sega banking and two approximate VDP status behaviors. The resulting
`build/sms/joystick-traces.csv` lists reads observed in at least three
distinct emulated frames. Remaining DC/C0 reads can include player two.
Unconfirmed rows can include games that need more time, different hardware,
or a different startup sequence. A patched read does not establish that
the title is playable. The standard joystick cannot emulate a light gun,
paddle or trackball protocol.

To extend the database, inspect unpatched offsets against decoded instructions
and check that they consume player-one input. Add the full payload SHA-1,
mode, sorted offsets and evidence to the CSV. `trace` denotes repeated
emulator observations, `trace+static` includes additional analyzer sites and
`reviewed` covers individual profiles. Use `make smsjoydb` to regenerate
`sms/smsjoydb.h` offline, rerun the tests and rebuild the firmware. No
game data is included in the database. The MSX ROM database is independent.

[Franky's SofaSMS loader](https://www.louthrax.com/mgr/sofasms.html) also
combines automatic detection with per-game fixes. Explorer uses its own
decoder and keeps player one on MSX port 1.

The packaging check expects only the two generated images in build/sms
and creates build/sms/explorer.uf2 using tool/dist/explorer.exe. The bare
pico/explorer/build/explorer.uf2 lacks the packed Explorer assets.
Build output includes build/sms/diagnostic.sms, build/sms/banks.sms,
build/sms/launch.lst, build/sms/simulated.txt and software *.trace logs.
The staging harness runs the production loader on host files, including a
stale size check. The emulator exercises C mapping against memory buffers.
One run of test_rom.py took 2418 ns per switch and signature read in the
SD buffer and 2339 ns in the flash buffer over 50,000 iterations each.
This includes Python and ctypes overhead. The host does not emulate
the actual SD controller, flash timings, VDP rendering, audio DAC or wires.

1. Check V9990 P#C, bus buffers, /INT, /WAIT, /BUSDIR and slot select on a
   logic analyzer before enabling the pair. Confirm host display through
   prepare, no management I/O on boot, stable selector reads and no dual drive.
2. Test absent companion, incompatible version, busy timeout, failure, Esc,
   and retry. Check restored host interrupts, ordinary ROM, DSK and Nextor.
3. Boot both diagnostics from microSD and packed flash. Capture /SLTSL, /RD,
   /WR, /IORQ, A0–15, D0–7 and A8 change through the first BE/BF transaction.
   Check one response per stretched strobe. Compare with the table and fixture.
4. Verify tiles, moving sprite, hexadecimal frame count, joystick and cursor directions, Space, Ctrl,
   both buttons, 18-frame tone, frame IRQ acknowledgement and silent counter
   reads. The bank test gives a continuous tone on success. Measure FFFF write
   to first read and /WAIT widths for each backing store.
5. Repeat cold and physical resets. Confirm menu, shadow capture and normal
   audio return. Record measured traces separately. No board measurements
   or reset recovery results are included here.

The [Sega header](https://www.smspower.org/Development/ROMHeader),
[banking reference](https://www.smspower.org/Development/Mappers) and
[MSX I/O map](https://map.grauw.nl/resources/msx_io_ports.php) describe
the file and port conventions used for these tests.
