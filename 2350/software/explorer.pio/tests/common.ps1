# Shared helpers for the Explorer host tests (dot-source from a test script).

# The firmware is one translation unit: pico/explorer/src/explorer.c includes
# the per-feature .inc files (core/, browser/, mappers/, audio/, ...). The tests
# inspect and extract production code as text, so they read the unit with every
# .inc include expanded in place - the same text the compiler sees.
function Get-ExplorerSource([string]$root) {
    $dir = Join-Path $root "pico\explorer\src"
    $text = Get-Content (Join-Path $dir "explorer.c") -Raw
    return [regex]::Replace($text, '(?m)^#include "([^"]+\.inc)"[^\r\n]*\r?\n', {
        param($m)
        $path = Join-Path $dir ($m.Groups[1].Value -replace '/', '\')
        $part = Get-Content $path -Raw
        if (!$part.EndsWith("`n")) { $part += "`r`n" }
        return $part
    })
}
