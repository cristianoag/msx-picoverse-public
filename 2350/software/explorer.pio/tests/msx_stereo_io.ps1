param([string]$CC = "gcc")
$ErrorActionPreference = "Stop"

$root = Split-Path $PSScriptRoot
. (Join-Path $PSScriptRoot "common.ps1")
$firmware = Get-ExplorerSource $root

function Get-CFunction([string]$source, [string]$name) {
    $match = [regex]::Match($source, "(?m)^(?:static[^\r\n]*|void[^\r\n]*)\b$name\b\)?\s*\([^;{]*\)\s*\{")
    if (!$match.Success) { throw "Cannot find function $name" }
    $start = $match.Index
    $end = $start + $match.Length
    $depth = 1
    while ($depth -gt 0 -and $end -lt $source.Length) {
        if ($source[$end] -eq '{') { $depth++ }
        if ($source[$end] -eq '}') { $depth-- }
        $end++
    }
    if ($depth -ne 0) { throw "Unclosed function $name" }
    return $source.Substring($start, $end - $start)
}

# Compile the production MSX-STEREO I/O service, queue, chip memory layout and
# start sequence (with the MSX-AUDIO queue, read hand-off and audio output they
# reuse), not reimplementations of them.
$code = ""
foreach ($m in [regex]::Matches($firmware, '(?m)^#define (?:MSXAUDIO_(?:PORT_ADDR|PORT_DATA|SAMPLE_RATE|RAM_SIZE|ARENA_SIZE|QUEUE_SIZE|QUEUE_MASK|QUEUE_FULL_SPINS|READ_TIMEOUT_US|APPLY_PER_SAMPLE)|MSXSTEREO_SAMPLE_RATE|MSX_MUSIC_PORT_REG|MSX_MUSIC_PORT_DATA|FM_ARENA_CHIP_LIMIT)\b[^\r\n]*')) {
    $code += $m.Value + "`n"
}
$shared = [regex]::Match($firmware, "typedef struct \{[^}]*\}\s*msxaudio_shared_t;")
if (!$shared.Success) { throw "Cannot find msxaudio_shared_t" }
$code += $shared.Value + "`nstatic msxaudio_shared_t *msxaudio_sh;`n"
foreach ($name in @("msxaudio_queue_write", "msxaudio_chip_read", "msxaudio_reserve_adpcm_ram", "msxaudio_audio_init",
    "msxstereo_chip_write", "msxstereo_queue_write", "msxstereo_handle_io_write", "msxstereo_handle_io_read",
    "msxstereo_service_io", "msxstereo_core1_apply_writes", "msxstereo_core1_service", "msxstereo_prepare", "msxstereo_start")) {
    $code += (Get-CFunction $firmware $name) + "`n"
}

# Structural guards for the wiring that a host test cannot see.
$service = Get-CFunction $firmware "msxstereo_service_io"
if ($service -match 'pio_try_get_io_write\(&read_addr' -or $service -notmatch 'pio_try_get_io_read\(&read_addr\)') {
    throw "msxstereo_service_io must keep the read address apart from the write drain's address"
}
# SYSTEM entries (Nextor, Carnivore2, DSK) start it through the shared system audio hooks.
foreach ($hook in @("msxstereo_start\(service_io_on_core1\)", "return msxstereo_handle_io_write\(port, data\)",
    "return msxstereo_handle_io_read\(port, data\)", "msxstereo_audio_service_buffer\(\);",
    "ctrl_audio_selection == AUDIO_PROFILE_MSX_STEREO\)\s*return SYSTEM_AUDIO_PROFILE_MSX_STEREO;")) {
    if ($firmware -notmatch $hook) { throw "system audio hook missing for MSX-STEREO: $hook" }
}
# The game-ROM loop starts the chips and the audio core and serves the I/O.
$fm = Get-CFunction $firmware "loadrom_external_fm"
if ($fm -notmatch '(?s)mode == AUDIO_MODE_MSX_STEREO\)\s*\{[^}]*service_io = msxstereo_service_io;[^}]*core1_task = core1_msxstereo_audio;[^}]*fm_on = msxstereo_start\(false\);') {
    throw "loadrom_external_fm must serve MSX-STEREO with msxstereo_service_io on Core 0 and the stereo audio core"
}
# No BIOS and no expanded slot: the BIOS-subslot state stays off, the expanded
# bootstrap is not run, and the SFG/BIOS loaders are not selected.
if ($fm -notmatch 'msxaudio_bios_slot = \(mode == AUDIO_MODE_MSX_AUDIO\);') {
    throw "Only MSX-AUDIO may enable the BIOS-subslot state"
}
if ($firmware -notmatch 'bool sfg_slot = sfg_audio \|\| msxaudio_audio \|\| auto_audio;\s*msxaudio_bios_slot = msxaudio_audio;') {
    throw "main() must route SFG, MSX-AUDIO and register-only AUTO to the BIOS-subslot loaders"
}
if ($firmware -match 'sfg_slot\s*=[^;]*msxstereo') { throw "MSX-STEREO must not select the BIOS-subslot loaders" }
if ($firmware -notmatch '(?s)bool sfg_audio = system_audio_profile == SYSTEM_AUDIO_PROFILE_YM2151_SFG05 \|\|\s*system_audio_profile == SYSTEM_AUDIO_PROFILE_YM2151_SFG01 \|\|\s*system_audio_profile == SYSTEM_AUDIO_PROFILE_MSX_AUDIO;') {
    throw "Carnivore2 must keep its BIOS subslot for MSX-AUDIO only"
}
$stereo = Get-Content (Join-Path $root "pico\explorer\src\audio\msx_stereo.inc") -Raw
if ($stereo -match 'MSXAUDIO_BIOS_FLASH_OFFSET|FMPAC_BIOS|msxaudio_bios_rom\s*=|msxaudio_bios_slot\s*=\s*true|system_fmpac|fmpac_wait_for_expanded_bootstrap|msxaudio_bios_(?:read|write)') {
    throw "MSX-STEREO must not map a BIOS or use the FM-PAC registers"
}
# The ASCII16-X cache sizing only subtracts the BIOS work RAM for MSX-AUDIO.
if ($fm -notmatch '\(mode == AUDIO_MODE_MSX_AUDIO \? MSXAUDIO_BIOS_RAM_SIZE : 0u\)') {
    throw "The ASCII16-X bank cache must only give up the BIOS work RAM to MSX-AUDIO"
}
# The chips are only ready once the I/O responder exists (prepare, audio, bus, ready).
$start = Get-CFunction $firmware "msxstereo_start"
if ($start.IndexOf("msxstereo_prepare()") -gt $start.IndexOf("msxaudio_audio_init()") -or
    $start.IndexOf("msxaudio_audio_init()") -gt $start.IndexOf("msx_pio_io_bus_init()") -or
    $start.IndexOf("msx_pio_io_bus_init()") -gt $start.IndexOf("msxstereo_ready = true")) {
    throw "msxstereo_start must prepare the chips, start the audio, install the I/O responder, then mark the profile ready"
}
# The Y8950 /INT line is driven by its timers, like the MSX-AUDIO's.
$prepare = Get-CFunction $firmware "msxstereo_prepare"
if ($prepare -notmatch 'Y8950_SetIrqCallback\(opl4_int_line_drive\);' -or $prepare -notmatch 'gpio_set_dir\(PIN_INT, GPIO_IN\);') {
    throw "msxstereo_prepare must route the Y8950 /INT to the open-drain INT pin"
}
# Both chips share the MSX-AUDIO's 49716 Hz output: one pool, no second I2S setup.
if ($firmware -notmatch '#define MSXAUDIO_SAMPLE_RATE\s+49716u' -or
    ([regex]::Matches($firmware, 'sample_freq = MSXAUDIO_SAMPLE_RATE').Count -ne 2)) {
    throw "The shared audio output must retune the handed-over pool and create its own pool at 49716 Hz"
}
# Core 1 is the only core that touches the chips.
foreach ($fn in @("msxstereo_handle_io_write", "msxstereo_handle_io_read", "msxstereo_queue_write")) {
    if ((Get-CFunction $firmware $fn) -match '\b(?:YMFM2413_Write|Y8950_Write|Y8950_Read)\(') {
        throw "$fn must not touch the chips directly (Core 1 owns them); the direct path is msxstereo_chip_write"
    }
}

$temp = Join-Path ([IO.Path]::GetTempPath()) ("explorer-msxstereo-io-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $temp | Out-Null
try {
    [IO.File]::WriteAllText((Join-Path $temp "msxstereo-production.h"), $code)
    $exe = Join-Path $temp "msx-stereo-io.exe"
    & $CC -std=c11 -Wall -Wextra -Werror -I $temp (Join-Path $PSScriptRoot "msx_stereo_io.c") -o $exe
    if ($LASTEXITCODE -ne 0) { throw "MSX-STEREO I/O host test compilation failed" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "MSX-STEREO I/O host test failed" }
} finally {
    Remove-Item $temp -Recurse -Force -ErrorAction SilentlyContinue
}
