param([string]$CC = "gcc", [string]$OutrunRom)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot
$explorer = Join-Path $root "pico\explorer"
. (Join-Path $PSScriptRoot "common.ps1")
$firmware = Get-ExplorerSource $root
$lib = Join-Path $explorer "lib"
$work = Join-Path $PSScriptRoot (".wavegame-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $work | Out-Null

function Get-CFunction([string]$name) {
    $match = [regex]::Match($firmware, "(?m)^(?:static|void)[^\r\n]*\b$name\b\)?\s*\([^;{]*\)\s*\{")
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

try {
    # Part 1: the real src/mp3/mp3.c (effects stream, queue, status) on the host.
    $exe = Join-Path $work "wavegame_audio.exe"
    & $CC -std=gnu11 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable `
        -I (Join-Path $PSScriptRoot "wavegame_stubs") -I (Join-Path $explorer "src\mp3") -I (Join-Path $explorer "src") `
        -I (Join-Path $lib "no-OS-FatFS-SD-SDIO-SPI-RPi-Pico\src\ff15\source") `
        -I (Join-Path $lib "no-OS-FatFS-SD-SDIO-SPI-RPi-Pico\src\include") `
        -I (Join-Path $lib "picomp3lib\src") `
        (Join-Path $PSScriptRoot "wavegame_audio.c") -lm -o $exe
    if ($LASTEXITCODE -ne 0) { throw "WaveGame audio host compilation failed" }
    $media = Join-Path $work "media"
    New-Item -ItemType Directory $media | Out-Null
    & $exe $media | Where-Object { $_ -match '^(PASS|FAIL)' }
    if ($LASTEXITCODE -ne 0) { throw "WaveGame audio regression failed" }

    # Part 2: the production port 0x92 protocol (prefixes, deferral, V2 handshake).
    $constants = ([regex]::Matches($firmware, '(?m)^#define (?:WAVEGAME_\w+)\s[^\r\n]*') |
        ForEach-Object { $_.Value }) -join "`n"
    $code = ""
    foreach ($name in @("wavegame_stream_busy", "wavegame_execute_command", "wavegame_handle_command",
        "wavegame_run_deferred", "wavegame_service_io_run")) {
        $code += (Get-CFunction $name) + "`n"
    }
    [IO.File]::WriteAllText((Join-Path $work "wavegame-production.h"), $constants + "`n" + $code)
    $exe = Join-Path $work "wavegame_protocol.exe"
    & $CC -std=gnu11 -O1 -Wall -Wextra -Werror -I $work (Join-Path $PSScriptRoot "wavegame_protocol.c") -o $exe
    if ($LASTEXITCODE -ne 0) { throw "WaveGame protocol host compilation failed" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "WaveGame protocol regression failed" }

    # Part 3: bank selection and reads from the appended WaveGame bank.
    $code = [regex]::Match($firmware, 'typedef struct \{[^}]*\}\s*bank8_ctx_t;').Value + "`n"
    foreach ($name in @("handle_konami_write", "handle_konamiscc_write", "handle_ascii8_write",
        "handle_ascii16_write", "banked8_loop", "loadrom_ascii16", "patch_outrun_wavegame")) {
        $code += (Get-CFunction $name) + "`n"
    }
    [IO.File]::WriteAllText((Join-Path $work "wavegame-banks.h"), $code)
    $exe = Join-Path $work "wavegame_banks.exe"
    & $CC -std=gnu11 -O1 -Wall -Wextra -Werror -I $work -I (Join-Path $explorer "src") (Join-Path $PSScriptRoot "wavegame_banks.c") -o $exe
    if ($LASTEXITCODE -ne 0) { throw "WaveGame bank test compilation failed" }
    if ($OutrunRom) { & $exe $OutrunRom } else { & $exe }
    if ($LASTEXITCODE -ne 0) { throw "WaveGame bank regression failed" }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
