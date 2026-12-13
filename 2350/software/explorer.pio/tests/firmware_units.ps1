param()
$ErrorActionPreference = "Stop"

# The firmware units under pico/explorer/src are cut out of one translation unit.
# Each must start and end at file scope (balanced braces, never a stray "}"),
# and explorer.c must include every unit exactly once.
$src = Join-Path (Split-Path $PSScriptRoot) "pico\explorer\src"
$entry = Get-Content (Join-Path $src "explorer.c") -Raw
$included = @([regex]::Matches($entry, '(?m)^#include "([^"]+\.inc)"') | ForEach-Object { $_.Groups[1].Value })
$units = @(Get-ChildItem $src -Recurse -Filter *.inc | ForEach-Object { $_.FullName.Substring($src.Length + 1).Replace('\', '/') })

$problems = @()
foreach ($dup in ($included | Group-Object | Where-Object Count -gt 1)) { $problems += "$($dup.Name) is included $($dup.Count) times" }
foreach ($u in $units) { if ($u -notin $included) { $problems += "$u is not included by explorer.c" } }
foreach ($i in $included) { if ($i -notin $units) { $problems += "explorer.c includes missing unit $i" } }

$noise = '(?s://[^\r\n]*|/\*.*?\*/|"(?:\\.|[^"\\\r\n])*"|''(?:\\.|[^''\\\r\n])+''|(?m:^[ \t]*#[^\r\n]*(?:\\\r?\n[^\r\n]*)*))'
foreach ($u in $units) {
    $text = [regex]::Replace((Get-Content (Join-Path $src $u) -Raw), $noise, "")
    $depth = 0
    $lineNo = 0
    foreach ($line in ($text -split "`n")) {
        $lineNo++
        $depth += ([regex]::Matches($line, '\{')).Count - ([regex]::Matches($line, '\}')).Count
        if ($depth -lt 0) { $problems += "${u}: closes a block it did not open (line $lineNo of the stripped text)"; break }
    }
    if ($depth -gt 0) { $problems += "${u}: ends inside an open block (depth $depth)" }
}
if ($problems.Count -gt 0) { throw ("Firmware units are not cut at file scope:`n  " + ($problems -join "`n  ")) }
"PASS: $($units.Count) firmware units are balanced and each included exactly once"
