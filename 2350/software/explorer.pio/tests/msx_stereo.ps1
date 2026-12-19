param([string]$CXX = "g++")
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot
. (Join-Path $PSScriptRoot "common.ps1")
$firmware = Get-ExplorerSource $root
$audio = Join-Path $root "pico\explorer\src\audio\chips"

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

# The channel routing, gains and saturation under test are the production ones.
$code = ""
foreach ($m in [regex]::Matches($firmware, '(?m)^#define (?:MSXSTEREO_OPLL_GAIN_NUM|MSXSTEREO_Y8950_GAIN_NUM|MSXSTEREO_GAIN_SHIFT)\b[^\r\n]*')) {
    $code += $m.Value + "`n"
}
if ($code -notmatch 'MSXSTEREO_OPLL_GAIN_NUM' -or $code -notmatch 'MSXSTEREO_Y8950_GAIN_NUM' -or $code -notmatch 'MSXSTEREO_GAIN_SHIFT') {
    throw "The MSX-STEREO gain constants are missing"
}
foreach ($name in @("clamp_i16", "scale_sample_percent_i32", "apply_audio_volume", "msxstereo_channel", "msxstereo_render")) {
    $code += (Get-CFunction $firmware $name) + "`n"
}

# Wiring a host test cannot see. The YM2413 must come from ymfm at one native
# period per sample, even though ymfm_opl.cpp is built with OPL4_OUTPUT_STEP=2.
$fm = Get-Content (Join-Path $audio "ymfm\ymfm_fm.h") -Raw
if ($fm -notmatch 'template<>\s*struct fm_output_step<opll_registers>\s*\{[^}]*value = 1u;') {
    throw "ymfm_fm.h must pin fm_output_step<opll_registers> to one native period"
}
$cmake = Get-Content (Join-Path $root "pico\explorer\CMakeLists.txt") -Raw
if ($cmake -notmatch 'OPL4_OUTPUT_STEP=2' -or $cmake -match 'OPL4_OUTPUT_STEP=1;OPL4_SKIP_INACTIVE_FM=1') {
    throw "ymfm_opl.cpp must keep OPL4_OUTPUT_STEP=2 (the step is specialised per register set)"
}
if ($cmake -notmatch 'src/audio/chips/emuymfm2413\.cpp') { throw "emuymfm2413.cpp is not built" }
# One I2S stream at the chips' native rate, built by the MSX-AUDIO's output code.
$stereo = Get-Content (Join-Path $root "pico\explorer\src\audio\msx_stereo.inc") -Raw
if ($stereo -notmatch '#define MSXSTEREO_SAMPLE_RATE\s+49716u') { throw "MSX-STEREO must run at 49716 Hz" }
if (([regex]::Matches($stereo, 'msxaudio_audio_init\(\)')).Count -ne 1 -or $stereo -match 'audio_i2s_setup|audio_new_producer_pool') {
    throw "MSX-STEREO must reuse the MSX-AUDIO audio output instead of creating a second I2S pool"
}
# Nothing is mapped into the MSX memory: no BIOS, no work RAM, no FM-PAC registers.
if ($stereo -match 'MSXAUDIO_BIOS_FLASH_OFFSET|FMPAC_BIOS|msxaudio_bios_rom\s*=|msxaudio_bios_slot\s*=\s*true|system_fmpac|fmpac_wait_for_expanded_bootstrap') {
    throw "MSX-STEREO must not map a BIOS or use the FM-PAC registers"
}

$temp = Join-Path ([IO.Path]::GetTempPath()) ("explorer-msxstereo-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $temp | Out-Null
try {
    [IO.File]::WriteAllText((Join-Path $temp "msxstereo-production.h"), $code)
    # Same ymfm definitions as the firmware's ymfm_opl.cpp (CMakeLists.txt).
    $exe = Join-Path $temp "msx_stereo.exe"
    & $CXX -std=c++17 -O2 -DOPL4_OUTPUT_STEP=2 -DOPL4_SKIP_INACTIVE_FM=1 -DOPL4_SKIP_INACTIVE_PCM=1 `
        -I $temp -I $audio (Join-Path $PSScriptRoot "msx_stereo.cpp") (Join-Path $audio "emuy8950.cpp") `
        (Join-Path $audio "emuymfm2413.cpp") (Join-Path $audio "emu278b.cpp") (Join-Path $audio "ymfm\ymfm_opl.cpp") `
        (Join-Path $audio "ymfm\ymfm_pcm.cpp") (Join-Path $audio "ymfm\ymfm_adpcm.cpp") -o $exe
    if ($LASTEXITCODE -ne 0) { throw "MSX-STEREO host compilation failed" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "MSX-STEREO emulation regressions failed" }
} finally {
    Remove-Item $temp -Recurse -Force -ErrorAction SilentlyContinue
}
