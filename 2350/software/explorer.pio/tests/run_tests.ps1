# Runs every Explorer host test and writes a test report.
#
#   powershell -File tests\run_tests.ps1 [-Tests rename,wifi] [-ReportDir tests\report]
#
# Each test is a self-contained script (tests\<name>.ps1) that exits non-zero on
# failure. Reports written to the report directory:
#   test-report.md    readable summary (also fine to paste in a PR)
#   test-report.html  the same report as a stand-alone page
#   junit.xml         for CI systems
# The exit code is non-zero when any test fails, so "make test" fails too.
param(
    [string[]]$Tests = @(),
    [string]$ReportDir = (Join-Path $PSScriptRoot "report"),
    [int]$TimeoutSec = 900
)
$ErrorActionPreference = "Stop"

$root = Split-Path $PSScriptRoot
$registry = @(
    @{ Name = "sms"; Area = "Native SMS"; What = "Z80 NEOS client, mapper, SRAM and diagnostic ROMs." }
    @{ Name = "firmware_units"; Area = "Firmware layout"; What = "Every src/**/*.inc unit starts and ends at file scope and is included exactly once by explorer.c." },
    @{ Name = "mini_printf";    Area = "MSX menu";        What = "Menu ROM printf/sprintf matches the C library for every menu format string." },
    @{ Name = "menu_size";      Area = "MSX menu";        What = "Menu ROM _CODE ends below the Pico page-buffer window (0xB900)."; Requires = @("msx\build\menu.map") },
    @{ Name = "large_rom";      Area = "MSX menu";        What = "Large ROM/DSK launch rules, help pages, download folder and the openMSX add-on script." },
    @{ Name = "rename";         Area = "File operations"; What = "Rename (R): name cleaning, microSD/flash entries, .PVC sidecars and menu/firmware wiring." },
    @{ Name = "flash_store";    Area = "Flash ROM store"; What = "Copy to flash (F) and delete (D) against a simulated 16 MB NOR flash; tool and firmware layouts agree." },
    @{ Name = "dsk_write_map";  Area = "microSD";         What = "dsk_build_write_map() against the real FatFs on a RAM disk." },
    @{ Name = "dsk_backend";    Area = "microSD";         What = "Sunrise .DSK backend and its Core 1 service loop." },
    @{ Name = "sunrise_sd";     Area = "microSD";         What = "Sunrise microSD backend." },
    @{ Name = "ascii16x_flash"; Area = "Mappers";         What = "ASCII16-X FlashROM device: plain ASC16X presents flash, ASC16X-FR saves." },
    @{ Name = "megaram_scc";    Area = "Mappers";         What = "MegaRAM/SCC decode against the real SCC emulator." },
    @{ Name = "fmpac";          Area = "Mappers";         What = "FM-PAC profile menu/launch rules for every mapper and the UF2 layout." },
    @{ Name = "audio_handoff";  Area = "Audio";           What = "I2S audio pool handoff between the menu player and a launched ROM." },
    @{ Name = "fm_scheduler";   Area = "Audio";           What = "FM/PSG scheduler steady-state loops." },
    @{ Name = "psg_pcm";        Area = "Audio";           What = "PSG volume-register sample streams keep their timing; music writes stay immediate." },
    @{ Name = "sn76489";        Area = "Audio";           What = "SN76489 / Dual PSG profile." },
    @{ Name = "makoto";         Area = "Audio";           What = "Makoto YM2608 profile." },
    @{ Name = "msxaudio";       Area = "Audio";           What = "MSX-AUDIO (Y8950) emulator." },
    @{ Name = "msxaudio_io";    Area = "Audio";           What = "MSX-AUDIO I/O service wiring." },
    @{ Name = "msx_stereo";     Area = "Audio";           What = "MSX-STEREO emulation: YM2413 left and Y8950 right at native rate, routing, rhythm, ADPCM, timer, saturation; OPL4 half rate unchanged." },
    @{ Name = "msx_stereo_io";  Area = "Audio";           What = "MSX-STEREO I/O ports, ordered write queue, Y8950 read hand-off, memory bounds, no-BIOS wiring and audio start." },
    @{ Name = "auto_audio";     Area = "Audio";           What = "AUTO register selection, probes, switching and output frame bounds." },
    @{ Name = "opl4_io";        Area = "Audio";           What = "OPL4 / MoonSound I/O service wiring." },
    @{ Name = "wavegame";       Area = "Audio";           What = "WaveGame audio engine and 0xD1 protocol, using the real mp3.c." },
    @{ Name = "picoamp";        Area = "PicoAmp";         What = "PicoAmp engine host tests, ROM hash pin and firmware image checks."; Requires = @("pico\explorer\build\explorer.bin") },
    @{ Name = "wifi";           Area = "WiFi";            What = "ESP-01 UART bridge." },
    @{ Name = "mp3_memory";     Area = "Memory";          What = "MP3 heap budget against the linked firmware (PICO_HEAP_SIZE and SRAM layout)."; Requires = @("pico\explorer\build\explorer.elf.map") }
)
if ($Tests.Count -gt 0) {
    $unknown = $Tests | Where-Object { $_ -notin ($registry | ForEach-Object { $_.Name }) }
    if ($unknown) { throw "Unknown test(s): $($unknown -join ', ')" }
    $selected = @($registry | Where-Object { $Tests -contains $_.Name })
} else {
    $selected = $registry
}

# Every test script must be registered, otherwise it would silently never run.
if ($Tests.Count -eq 0) {
    $registered = $registry | ForEach-Object { $_.Name }
    $unregistered = Get-ChildItem $PSScriptRoot -Filter *.ps1 |
        Where-Object { $_.BaseName -notin $registered -and $_.Name -notin @("common.ps1", "run_tests.ps1") }
    if ($unregistered) { throw "Test scripts missing from run_tests.ps1: $(($unregistered | ForEach-Object Name) -join ', ')" }
}

New-Item -ItemType Directory -Force $ReportDir | Out-Null
$ReportDir = (Resolve-Path $ReportDir).Path
$work = Join-Path ([IO.Path]::GetTempPath()) ("explorer-tests-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $work | Out-Null
$psExe = (Get-Process -Id $PID).Path

$results = @()
$suiteWatch = [Diagnostics.Stopwatch]::StartNew()
$started = Get-Date
try {
    $index = 0
    foreach ($t in $selected) {
        $index++
        $r = [ordered]@{ Name = $t.Name; Area = $t.Area; What = $t.What; Status = "PASS"; Seconds = 0.0; Summary = ""; Output = "" }
        $missing = @()
        if ($t.Requires) { $missing = @($t.Requires | Where-Object { !(Test-Path (Join-Path $root $_)) }) }
        if ($missing.Count -gt 0) {
            $r.Status = "SKIP"
            $r.Summary = "Build artifact missing: $($missing -join ', ') (build it first, e.g. make pico)"
        } else {
            $script = Join-Path $PSScriptRoot ($t.Name + ".ps1")
            $out = Join-Path $work ($t.Name + ".out")
            $err = Join-Path $work ($t.Name + ".err")
            $watch = [Diagnostics.Stopwatch]::StartNew()
            $p = Start-Process -FilePath $psExe -PassThru -NoNewWindow -RedirectStandardOutput $out -RedirectStandardError $err `
                -ArgumentList @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$script`"")
            $null = $p.Handle
            if (!$p.WaitForExit($TimeoutSec * 1000)) {
                Stop-Process -Id $p.Id -Force
                $r.Status = "FAIL"
                $r.Summary = "Timed out after $TimeoutSec s"
            } else {
                $p.WaitForExit()
                if ($p.ExitCode -ne 0) { $r.Status = "FAIL" }
            }
            $watch.Stop()
            $r.Seconds = [math]::Round($watch.Elapsed.TotalSeconds, 1)
            $text = ""
            foreach ($f in @($out, $err)) { if (Test-Path $f) { $text += (Get-Content $f -Raw -ErrorAction SilentlyContinue) } }
            $r.Output = ($text -replace "`r", "").TrimEnd()
            if (!$r.Summary) {
                $lines = @($r.Output -split "`n" | Where-Object { $_.Trim() })
                $pass = @($lines | Where-Object { $_ -match "^PASS" })
                if ($pass.Count -gt 0) { $r.Summary = $pass[-1] -replace "^PASS:?\s*", "" }
                elseif ($lines.Count -gt 0) { $r.Summary = $lines[-1] }
            }
        }
        $results += [pscustomobject]$r
        "{0,2}/{1} {2,-5} {3,-16} {4,6:N1}s  {5}" -f $index, $selected.Count, $r.Status, $t.Name, $r.Seconds, $r.Summary
    }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
$suiteWatch.Stop()

$passed = @($results | Where-Object Status -eq "PASS").Count
$failed = @($results | Where-Object Status -eq "FAIL").Count
$skipped = @($results | Where-Object Status -eq "SKIP").Count
$overall = if ($failed -gt 0) { "FAIL" } else { "PASS" }
$duration = [math]::Round($suiteWatch.Elapsed.TotalSeconds, 1)

# Report header facts
$version = ""
$mk = Join-Path $root "Makefile"
if (Test-Path $mk) {
    $m = [regex]::Match((Get-Content $mk -Raw), '(?m)^VERSION\s*\?=\s*(\S+)')
    if ($m.Success) { $version = $m.Groups[1].Value }
}
$git = ""
try {
    $sha = (& git -C $root rev-parse --short HEAD 2>$null)
    $dirty = (& git -C $root status --porcelain -- . 2>$null)
    if ($sha) { $git = "$sha" + $(if ($dirty) { " (uncommitted changes)" } else { "" }) }
} catch { }
$gccVersion = ""
try { $gccVersion = ((& gcc --version 2>$null) | Select-Object -First 1) } catch { }
$image = ""
$bin = Join-Path $root "pico\explorer\build\explorer.bin"
if (Test-Path $bin) {
    $item = Get-Item $bin
    $image = "explorer.bin, {0:N0} bytes, SHA-256 {1}" -f $item.Length, (Get-FileHash $bin -Algorithm SHA256).Hash
}
$hostText = "$([Environment]::OSVersion.VersionString), PowerShell $($PSVersionTable.PSVersion)"
$title = "PicoVerse 2350 Explorer $version - Host Test Report".Replace("  ", " ")

function Format-Duration([double]$s) {
    if ($s -ge 60) { return "{0}m {1:00}s" -f [int][math]::Floor($s / 60), [int]($s % 60) }
    return "{0:N1}s" -f $s
}
function Get-Tail([string]$text, [int]$count = 40) {
    $lines = @($text -split "`n")
    if ($lines.Count -le $count) { return $text }
    return "... ($($lines.Count - $count) earlier lines omitted)`n" + (($lines | Select-Object -Last $count) -join "`n")
}
$areas = $results | Group-Object Area

# ---- Markdown -------------------------------------------------------------
$md = New-Object System.Collections.Generic.List[string]
$md.Add("# $title")
$md.Add("")
$md.Add("**Result: $overall** - $passed passed, $failed failed, $skipped skipped, $($results.Count) total in $(Format-Duration $duration)")
$md.Add("")
$md.Add("| | |")
$md.Add("|---|---|")
$md.Add("| Generated | $($started.ToString('yyyy-MM-dd HH:mm:ss')) |")
if ($version) { $md.Add("| Explorer version | $version |") }
if ($git) { $md.Add("| Git commit | $git |") }
$md.Add("| Host | $hostText |")
if ($gccVersion) { $md.Add("| Compiler | $gccVersion |") }
if ($image) { $md.Add("| Firmware image | $image |") }
$md.Add("")
$md.Add("## Results by area")
$md.Add("")
$md.Add("| Area | Tests | Passed | Failed | Skipped |")
$md.Add("|---|---:|---:|---:|---:|")
foreach ($g in $areas) {
    $md.Add("| $($g.Name) | $($g.Count) | $(@($g.Group | Where-Object Status -eq 'PASS').Count) | $(@($g.Group | Where-Object Status -eq 'FAIL').Count) | $(@($g.Group | Where-Object Status -eq 'SKIP').Count) |")
}
$md.Add("")
$md.Add("## Test details")
$md.Add("")
$md.Add("| # | Test | Area | What it verifies | Result | Time | Outcome |")
$md.Add("|--:|---|---|---|:-:|--:|---|")
$n = 0
foreach ($r in $results) {
    $n++
    $outcome = ($r.Summary -replace "\|", "\|")
    $md.Add("| $n | ``$($r.Name)`` | $($r.Area) | $($r.What) | $($r.Status) | $(Format-Duration $r.Seconds) | $outcome |")
}
$bad = @($results | Where-Object Status -eq "FAIL")
if ($bad.Count -gt 0) {
    $md.Add("")
    $md.Add("## Failures")
    foreach ($r in $bad) {
        $md.Add("")
        $md.Add("### $($r.Name)")
        $md.Add("")
        $md.Add('```')
        $md.Add((Get-Tail $r.Output))
        $md.Add('```')
    }
}
$md.Add("")
$md.Add("Re-run a single test with ``powershell -File tests\<name>.ps1``; the whole suite with ``make test``.")
[IO.File]::WriteAllText((Join-Path $ReportDir "test-report.md"), (($md -join "`r`n") + "`r`n"), (New-Object Text.UTF8Encoding($false)))

# ---- HTML -----------------------------------------------------------------
Remove-Item Alias:H -ErrorAction SilentlyContinue   # H is Get-History's alias
function H([string]$s) { return [Net.WebUtility]::HtmlEncode($s) }
$h = New-Object System.Collections.Generic.List[string]
$h.Add("<!DOCTYPE html><html lang=`"en`"><head><meta charset=`"utf-8`"><title>$(H $title)</title><style>")
$h.Add("body{font:14px/1.45 Segoe UI,Arial,sans-serif;margin:2em auto;max-width:1100px;color:#222}h1{font-size:1.5em}")
$h.Add("table{border-collapse:collapse;width:100%;margin:.5em 0 1.5em}th,td{border:1px solid #ccc;padding:4px 8px;text-align:left;vertical-align:top}th{background:#f0f0f0}")
$h.Add(".PASS{color:#0a7a2f;font-weight:600}.FAIL{color:#c0152f;font-weight:600}.SKIP{color:#9a6a00;font-weight:600}.r{text-align:right}")
$h.Add("pre{background:#f6f6f6;border:1px solid #ddd;padding:8px;overflow:auto}.banner{padding:8px 12px;border-radius:4px;color:#fff;background:$(if ($overall -eq 'PASS') { '#0a7a2f' } else { '#c0152f' })}")
$h.Add("</style></head><body>")
$h.Add("<h1>$(H $title)</h1>")
$h.Add("<p class=`"banner`">Result: $overall &mdash; $passed passed, $failed failed, $skipped skipped, $($results.Count) total in $(H (Format-Duration $duration))</p>")
$h.Add("<table><tr><th>Generated</th><td>$($started.ToString('yyyy-MM-dd HH:mm:ss'))</td></tr>")
if ($version) { $h.Add("<tr><th>Explorer version</th><td>$(H $version)</td></tr>") }
if ($git) { $h.Add("<tr><th>Git commit</th><td>$(H $git)</td></tr>") }
$h.Add("<tr><th>Host</th><td>$(H $hostText)</td></tr>")
if ($gccVersion) { $h.Add("<tr><th>Compiler</th><td>$(H $gccVersion)</td></tr>") }
if ($image) { $h.Add("<tr><th>Firmware image</th><td>$(H $image)</td></tr>") }
$h.Add("</table><h2>Results by area</h2><table><tr><th>Area</th><th class=`"r`">Tests</th><th class=`"r`">Passed</th><th class=`"r`">Failed</th><th class=`"r`">Skipped</th></tr>")
foreach ($g in $areas) {
    $h.Add("<tr><td>$(H $g.Name)</td><td class=`"r`">$($g.Count)</td><td class=`"r`">$(@($g.Group | Where-Object Status -eq 'PASS').Count)</td><td class=`"r`">$(@($g.Group | Where-Object Status -eq 'FAIL').Count)</td><td class=`"r`">$(@($g.Group | Where-Object Status -eq 'SKIP').Count)</td></tr>")
}
$h.Add("</table><h2>Test details</h2><table><tr><th>#</th><th>Test</th><th>Area</th><th>What it verifies</th><th>Result</th><th class=`"r`">Time</th><th>Outcome</th></tr>")
$n = 0
foreach ($r in $results) {
    $n++
    $h.Add("<tr><td>$n</td><td><code>$(H $r.Name)</code></td><td>$(H $r.Area)</td><td>$(H $r.What)</td><td class=`"$($r.Status)`">$($r.Status)</td><td class=`"r`">$(H (Format-Duration $r.Seconds))</td><td>$(H $r.Summary)</td></tr>")
}
$h.Add("</table>")
if ($bad.Count -gt 0) {
    $h.Add("<h2>Failures</h2>")
    foreach ($r in $bad) { $h.Add("<h3>$(H $r.Name)</h3><pre>$(H (Get-Tail $r.Output))</pre>") }
}
$h.Add("</body></html>")
[IO.File]::WriteAllText((Join-Path $ReportDir "test-report.html"), (($h -join "`r`n") + "`r`n"), (New-Object Text.UTF8Encoding($false)))

# ---- JUnit ----------------------------------------------------------------
function X([string]$s) { return [Security.SecurityElement]::Escape($s) }
$x = New-Object System.Collections.Generic.List[string]
$x.Add('<?xml version="1.0" encoding="UTF-8"?>')
$x.Add("<testsuites><testsuite name=`"explorer.pio host tests`" tests=`"$($results.Count)`" failures=`"$failed`" skipped=`"$skipped`" time=`"$duration`" timestamp=`"$($started.ToString('s'))`">")
foreach ($r in $results) {
    $x.Add("<testcase classname=`"$(X $r.Area)`" name=`"$(X $r.Name)`" time=`"$($r.Seconds)`">")
    if ($r.Status -eq "FAIL") { $x.Add("<failure message=`"$(X $r.Summary)`">$(X (Get-Tail $r.Output))</failure>") }
    elseif ($r.Status -eq "SKIP") { $x.Add("<skipped message=`"$(X $r.Summary)`"/>") }
    else { $x.Add("<system-out>$(X $r.Output)</system-out>") }
    $x.Add("</testcase>")
}
$x.Add("</testsuite></testsuites>")
[IO.File]::WriteAllText((Join-Path $ReportDir "junit.xml"), (($x -join "`r`n") + "`r`n"), (New-Object Text.UTF8Encoding($false)))

""
"${overall}: $passed passed, $failed failed, $skipped skipped in $(Format-Duration $duration)"
"Report: $(Join-Path $ReportDir 'test-report.md')"
if ($failed -gt 0) { exit 1 }
