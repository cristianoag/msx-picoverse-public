param([string]$CC = "gcc", [string]$Rom = "C:\DevArea\MSX\SD_2350\MSX1\P-S\Snake It (1986)(Al Alamiah)(KW).rom")
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot
if (!(Test-Path -LiteralPath $Rom)) { Write-Output "SKIP: $Rom not found"; exit 0 }
. (Join-Path $PSScriptRoot "common.ps1")
$firmware = Get-ExplorerSource $root

function Get-CFunction([string]$name) {
    $match = [regex]::Match($firmware, "(?m)^static[^\r\n]*\b$name\b\)?\s*\([^;{]*\)\s*\{")
    if (!$match.Success) { throw "Cannot find production function $name" }
    $end = $match.Index + $match.Length
    $depth = 1
    while ($depth -gt 0 -and $end -lt $firmware.Length) {
        if ($firmware[$end] -eq '{') { $depth++ }
        if ($firmware[$end] -eq '}') { $depth-- }
        $end++
    }
    if ($depth -ne 0) { throw "Unclosed function $name" }
    return $firmware.Substring($match.Index, $end - $match.Index)
}

$constants = ([regex]::Matches($firmware,
    '(?m)^#define (?:MAIN_PSG_\w+|PSG_(?:CLOCK|SAMPLE_RATE|VOLUME_SHIFT))\b[^\r\n]*') |
    ForEach-Object { $_.Value }) -join "`n"
$stateStart = $firmware.IndexOf("static volatile uint16_t main_psg_write_ring[")
$stateEnd = $firmware.IndexOf("#define MAIN_PSG_PCM_TARGET", $stateStart)
if ($stateStart -lt 0 -or $stateEnd -le $stateStart) { throw "Missing PSG ring state" }
$code = $firmware.Substring($stateStart, $stateEnd - $stateStart) + "`n"
foreach ($name in @("main_psg_write_ring_push", "main_psg_pcm_refresh_dc_locked", "main_psg_apply_ring_locked",
    "main_psg_pcm_leave_locked", "main_psg_pcm_tick_locked", "main_psg_pcm_finish_locked",
    "main_psg_calc_sample_shifted")) {
    $code += (Get-CFunction $name) + "`n"
}
$work = Join-Path $PSScriptRoot (".psg-pcm-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $work | Out-Null
try {
    [IO.File]::WriteAllText((Join-Path $work "psg-constants.h"), $constants)
    [IO.File]::WriteAllText((Join-Path $work "psg-production.h"), $code)
    $audio = Join-Path $root "pico\explorer\src\audio\chips"
    $exe = Join-Path $work "psg_pcm.exe"
    & $CC -std=c11 -O2 -Wall -Wextra -Werror -I $work -I $audio (Join-Path $PSScriptRoot "psg_pcm.c") (Join-Path $audio "emu2149.c") -lm -o $exe
    if ($LASTEXITCODE -ne 0) { throw "PSG PCM host compilation failed" }
    & $exe $Rom
    if ($LASTEXITCODE -ne 0) { throw "PSG PCM regressions failed" }
} finally {
    foreach ($name in @("psg-constants.h", "psg-production.h", "psg_pcm.exe")) {
        $file = Join-Path $work $name
        if (Test-Path $file) { Remove-Item -LiteralPath $file }
    }
    Remove-Item -LiteralPath $work
}
