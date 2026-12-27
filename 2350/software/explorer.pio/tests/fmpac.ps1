param([string]$CC = "gcc")
$ErrorActionPreference = "Stop"

$root = Split-Path $PSScriptRoot
. (Join-Path $PSScriptRoot "common.ps1")
$firmware = Get-ExplorerSource $root
$menu = Get-Content (Join-Path $root "msx\src\screen_rom.c") -Raw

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

function Get-CType([string]$name) {
    $match = [regex]::Match($firmware, "typedef (?:struct|enum) \{[^}]*\}\s*$name;")
    if (!$match.Success) { throw "Cannot find type $name" }
    return $match.Value
}

# Compile the production functions, not reimplementations of their decisions.
$code = "#define __not_in_flash_func(name) name`n"
$code += "#define __no_inline_not_in_flash_func(name) name`n"
$code += ([regex]::Matches($firmware, '(?m)^#define (?:AUDIO_PROFILE_|MAPPER_)\w+[^\r\n]*') |
    ForEach-Object { $_.Value }) -join "`n"
$layoutNames = 'ROM_NAME_MAX|ROM_RECORD_SIZE|MENU_ROM_SIZE|CONFIG_AREA_SIZE|WIFI_(?:CONFIG|BIOS)_(?:FLASH_OFFSET|ROM_SIZE)|(?:FMPAC|SFG|MSXAUDIO)_BIOS_(?:FLASH_OFFSET|ROM_SIZE)|NEXTOR_DSK_(?:FLASH_OFFSET|ROM_SIZE)|YRW801_(?:FLASH_OFFSET|ROM_SIZE)'
$code += "`n" + (([regex]::Matches($firmware, "(?m)^#define (?:$layoutNames)\b[^\r\n]*") |
    ForEach-Object { $_.Value }) -join "`n") + "`n"
$header = Get-Content (Join-Path $root "pico\explorer\src\core\explorer.h") -Raw
$code += "`n" + [regex]::Match($header, '(?m)^#define MAPPER_PAGES\b[^\r\n]*').Value + "`n"
$code += (Get-CType "audio_mode_t") + "`n"
$code += (Get-CType "fmpac_state_t") + "`nstatic fmpac_state_t system_fmpac;`n"
$code += (Get-CType "sunrise_fmpac_bus_t") + "`n"
$code += (Get-CType "sunrise_scc_bus_t") + "`n"
$code += (Get-CType "sunrise_mapper_bus_t") + "`n"
$code += (Get-CType "bank8_ctx_t") + "`n"
$code += (Get-CType "bank16_ctx_t") + "`n"
foreach ($name in @("is_system_mapper", "is_megaram_mapper",
    "mapper_supports_scc_audio", "dsk_audio_mode_supported", "opl4_game_mapper_supported", "opl4_mapper_supported", "makoto_mapper_supported", "msxaudio_mapper_supported", "resolve_audio_mode", "mapper_page_from_reg",
    "fmpac_sram_enabled", "fmpac_handle_write", "fmpac_handle_read",
    "sunrise_fmpac_drain_writes", "sunrise_scc_drain_writes", "sunrise_mapper_drain_writes", "c2_handle_memory_write")) {
    $code += (Get-CFunction $firmware $name) + "`n"
}
foreach ($name in @("handle_konamiscc_write", "handle_konami_write", "handle_ascii8_write",
    "handle_ascii16_write", "handle_neo8_write", "handle_neo16_write", "handle_ascii16x_write_simple",
    "loadrom_fmpac")) {
    $code += (Get-CFunction $firmware $name) + "`n"
}
$code += [regex]::Match($firmware, 'enum manbow2_flash_state \{[^}]*\};').Value + "`n"
$code += (Get-CType "manbow2_ctx_t") + "`n"
$code += (Get-CType "external_scc_game_t") + "`n"
foreach ($name in @("external_scc_game_init", "external_scc_game_read")) {
    $code += (Get-CFunction $firmware $name) + "`n"
}
foreach ($name in @("record_is_system_rom", "record_is_sunrise_system_rom", "record_disables_psg",
    "record_supports_scc_audio", "record_supports_external_scc_audio",
    "record_supports_dual_psg", "record_supports_msx_music", "record_supports_opl4_game", "record_supports_opl4", "record_supports_makoto", "record_supports_msxaudio", "audio_profile_is_supported",
    "default_audio_profile", "sanitize_audio_profile", "next_audio_profile", "build_audio_text")) {
    $code += (Get-CFunction $menu $name) + "`n"
}

# These are structural guards, not a simulation of PIO or physical MSX timing.
# .DSK cartridge audio must reuse the Sunrise SCC/FM-PAC/SFG loaders with the DSK
# storage backend (and the entry's 1MB Mapper choice, no WiFi, no MegaRAM), not
# the game-ROM external SCC / standalone FM-PAC / external SFG paths.
$dskCase = [regex]::Match($firmware, "(?s)case MAPPER_DSK:(.*?)break;")
if (!$dskCase.Success -or $dskCase.Groups[1].Value -notmatch "if \(external_scc_audio\)\s*loadrom_sunrise_scc_common\(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper\);") {
    throw "MAPPER_DSK does not route External SCC/SCC+ to loadrom_sunrise_scc_common with the DSK backend"
}
if ($dskCase.Groups[1].Value -notmatch "else if \(audio_mode == AUDIO_MODE_MSX_MUSIC\)\s*loadrom_sunrise_fmpac_common\(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper, false\);") {
    throw "MAPPER_DSK does not route MSX-MUSIC to loadrom_sunrise_fmpac_common with the DSK backend"
}
if ($dskCase.Groups[1].Value -notmatch "else if \(sfg_slot\)\s*loadrom_sunrise_sfg_common\(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper, sfg_variant\);") {
    throw "MAPPER_DSK does not route YM2151/SFG and MSX-AUDIO to loadrom_sunrise_sfg_common with the DSK backend"
}
# The DSK Megaram option reuses the Nextor MegaRAM loaders with the DSK backend
# and keeps the entry's 1MB Mapper choice.
if ($dskCase.Groups[1].Value -notmatch "if \(dsk_megaram\)[^;]*?\{[^}]*loadrom_sunrise_fmpac_common\(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, false, dsk_mapper, true\);[^}]*loadrom_sunrise_megaram_common\(rom_offset, cache_enable, sunrise_dsk_task, sunrise_dsk_set_ide_ctx, dsk_mapper\);") {
    throw "MAPPER_DSK does not route Megaram to the Nextor MegaRAM loaders with the DSK backend"
}
# Dual PSG rides the plain/mapper DSK loops, whose system audio starts it.
foreach ($name in @("loadrom_sunrise_storage", "loadrom_sunrise_mapper_storage")) {
    if ((Get-CFunction $firmware $name) -notmatch "system_audio_init_for_sunrise\(") {
        throw "$name no longer starts the Sunrise system audio (Dual PSG for .DSK)"
    }
}
foreach ($name in @("loadrom_sunrise_fmpac_common", "loadrom_c2_common", "loadrom_sunrise_scc_common",
    "loadrom_sunrise_mapper_storage")) {
    $body = Get-CFunction $firmware $name
    if ($body.IndexOf("system_audio_init_for_sunrise(false)") -gt $body.IndexOf("multicore_launch_core1")) {
        throw "$name launches the consumer before audio initialization"
    }
    $drain = switch ($name) {
        "loadrom_c2_common" { "c2_handle_memory_write" }
        "loadrom_sunrise_scc_common" { "sunrise_scc_drain_writes" }
        "loadrom_sunrise_mapper_storage" { "sunrise_mapper_drain_writes" }
        default { "sunrise_fmpac_drain_writes" }
    }
    if ([regex]::Matches($body, "$drain\(").Count -ne 2) { throw "$name must drain writes twice" }
    $read = $body.LastIndexOf("pio_sm_get(msx_bus.pio, msx_bus.sm_read)")
    if ($body.IndexOf("$drain(", $read) -lt $read) { throw "$name lacks a post-read write drain" }
}

$temp = Join-Path ([IO.Path]::GetTempPath()) ("explorer-fmpac-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $temp | Out-Null
$generated = Join-Path $temp "fmpac-production.h"
$exe = Join-Path $temp "fmpac-test.exe"
$uf2s = @()
try {
    [IO.File]::WriteAllText($generated, $code)
    & $CC -std=c11 -Wall -Wextra -Werror -I $temp (Join-Path $PSScriptRoot "fmpac.c") -o $exe
    if ($LASTEXITCODE -ne 0) { throw "FMPAC host test compilation failed" }
    $creator = Join-Path $root "tool\dist\explorer.exe"
    if (!(Test-Path $creator)) { throw "Build and package the Explorer utility before running this test" }
    $help = & $creator --help
    if ($LASTEXITCODE -ne 0) { throw "Explorer help failed" }
    if (($help -join "`n") -notmatch '-m3, --mapper3-sd\s+Include Nextor Sunrise 3\.0\.1 \+ 1MB mapper') {
        throw "Explorer help does not describe the Nextor 3 mapper option"
    }
    $embedded = Get-Content (Join-Path $root "tool\src\explorer.h") -Raw
    $length = [regex]::Match($embedded, 'unsigned int ___pico_explorer_build_explorer_bin_len = (\d+);')
    if (!$length.Success) { throw "Cannot determine the packaged firmware size" }
    $allEntries = @("0", "1", "2", "3", "4", "5", "6", "7", "8", "9")
    $cases = @(
        @{ Name = "all"; Options = @("-a"); Entries = $allEntries },
        @{ Name = "all-alias"; Options = @("--allnextor"); Entries = $allEntries },
        @{ Name = "mapper"; Options = @("-m1"); Entries = @("1") },
        @{ Name = "nextor3"; Options = @("-s3"); Entries = @("8") },
        @{ Name = "nextor3-mapper"; Options = @("-m3"); Entries = @("9") },
        @{ Name = "nextor3-mapper-alias"; Options = @("--mapper3-sd"); Entries = @("9") },
        @{ Name = "mixed"; Options = @("-m3", "-s3", "-m1"); Entries = @("1", "8", "9") },
        @{ Name = "deduplicated"; Options = @("-a", "-m3", "--mapper3-sd"); Entries = $allEntries }
    )
    Push-Location $temp
    try {
        foreach ($case in $cases) {
            $uf2 = Join-Path $temp ("nextor-" + $case.Name + ".uf2")
            $uf2s += $uf2
            $options = $case.Options
            & $creator @options --output $uf2
            if ($LASTEXITCODE -ne 0) { throw "Nextor image generation failed: $($case.Name)" }
            $entries = $case.Entries
            $env:MSXAUDIO_BIOS_PATH = Join-Path $root "resources\MSXAUDIO_NMS1205.ROM"
            & $exe (Join-Path $root "..\loadrom.pio\fmpac\FMPCCMFC.BIN") $uf2 $length.Groups[1].Value `
                (Join-Path $root "resources\Nextor-2.1.4.SunriseIDE.MasterOnly.ROM") `
                (Join-Path $root "resources\Nextor-3.0.1.SunriseIDE.MasterOnly.ROM") @entries
            if ($LASTEXITCODE -ne 0) { throw "FMPAC/Nextor host tests failed: $($case.Name)" }
        }
    } finally {
        Pop-Location
    }
} finally {
    foreach ($file in (@($generated, $exe) + $uf2s)) {
        if (Test-Path $file) { Remove-Item -LiteralPath $file }
    }
    Remove-Item -LiteralPath $temp
}
