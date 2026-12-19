param([string]$CC = "gcc")
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot
$auto = Get-Content (Join-Path $root "pico\explorer\src\audio\auto.inc") -Raw
# Use the firmware's dispatch and renderer with deterministic chip and DMA stubs.
function Get-AutoSection([string]$start, [string]$end) {
    $a = $auto.IndexOf($start)
    $b = $auto.IndexOf($end)
    if ($a -lt 0 -or $b -le $a) { throw "Cannot extract $start" }
    return $auto.Substring($a, $b - $a)
}
$code = Get-AutoSection "typedef enum" "_Static_assert"
$code += "static auto_state_t *auto_state;" + [Environment]::NewLine
$code += Get-AutoSection "static bool auto_audio_write" "static void auto_service_io"
$code += Get-AutoSection "static void auto_audio_service" "static void core1_auto_audio"
$temp = Join-Path ([IO.Path]::GetTempPath()) ("auto-audio-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $temp | Out-Null
$header = Join-Path $temp "auto-production.h"
$exe = Join-Path $temp "auto.exe"
try {
    [IO.File]::WriteAllText($header, $code)
    & $CC -std=c11 -Wall -Werror -I $temp (Join-Path $PSScriptRoot "auto_audio.c") -o $exe
    if ($LASTEXITCODE) { throw "AUTO test compile failed" }
    & $exe
    if ($LASTEXITCODE) { throw "AUTO test failed" }
} finally {
    Remove-Item -LiteralPath $header,$exe -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $temp
}
