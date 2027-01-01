param([string]$AlesteRom, [string]$RomFolder, [switch]$TraceInput)
$ErrorActionPreference = "Stop"
Push-Location (Split-Path $PSScriptRoot)
try {
    python -B -c "import sys; sys.path.insert(0,'sms'); import gen_smsjoydb as db; assert (db.folder/'smsjoydb.h').read_text()==db.generate()"
    if ($LASTEXITCODE) { throw "Regenerate smsjoydb.h with make smsjoydb" }
    python -B sms/build.py
    if ($LASTEXITCODE) { throw "SMS assembly failed" }
    gcc -O2 -Wall -Wextra sms/test_map.c -o build/sms/test_map.exe
    if ($LASTEXITCODE) { throw "SMS mapper test build failed" }
    & ./build/sms/test_map.exe
    if ($LASTEXITCODE) { throw "SMS mapping failed" }
    $loader = Get-Content pico/explorer/src/storage/rom_loader.inc -Raw
    $mapper = Get-Content pico/explorer/src/mappers/sms.inc -Raw
    $options = Get-Content pico/explorer/src/browser/rom_options.inc -Raw
    $config = Get-Content pico/explorer/src/core/config.inc,pico/explorer/src/core/state.inc
    $last = $options.IndexOf("static void split_last_selection_dir(")
    $save = ($config | Where-Object { $_ -match '^#define (PV_LAST_|SOURCE_MODE_|ROM_NAME_MAX |SD_PATH_MAX |CTRL_MAGIC )' }) -join "`n"
    $save += "`n" + $options.Substring($last,$options.IndexOf("static void process_prepare_quick_run_request(")-$last)
    Set-Content -Encoding ASCII build/sms/selection.h $save
    $stage = $loader.Substring(0,$loader.IndexOf("// Map the staged"))
    $start = $mapper.IndexOf("static void __attribute__((noinline)) sms_command")
    $stage += $mapper.Substring($start,$mapper.IndexOf("static void __attribute__((noinline)) __scratch_x")-$start)
    Set-Content -Encoding ASCII build/sms/stage.h $stage
    gcc -O2 -Wall -Wextra -Ibuild/sms sms/test_stage.c -o build/sms/test_stage.exe
    if ($LASTEXITCODE) { throw "SMS staging test build failed" }
    & ./build/sms/test_stage.exe
    if ($LASTEXITCODE) { throw "SMS staging failed" }
    $chips = "pico/explorer/src/audio/chips"
    gcc -O0 "-I$chips" sms/test_sound.c "$chips/sn76489.c" "$chips/emu2413.c" -lm -o build/sms/test_sound.exe
    if ($LASTEXITCODE) { throw "SMS sound test build failed" }
    & ./build/sms/test_sound.exe
    if ($LASTEXITCODE) { throw "SMS mixing failed" }
    gcc -O2 -shared sms/model.c -o build/sms/model.dll
    if ($LASTEXITCODE) { throw "SMS model build failed" }
    python -B sms/test_launch.py
    if ($LASTEXITCODE) { throw "NEOS launch failed" }
    python -B sms/test_auto.py
    if ($LASTEXITCODE) { throw "SMS input analysis failed" }
    python -B sms/test_rom.py
    if ($LASTEXITCODE) { throw "SMS diagnostic failed" }
    if ($AlesteRom) {
        python -B sms/test_game.py $AlesteRom
        if ($LASTEXITCODE) { throw "Aleste joystick test failed" }
    }
    if ($RomFolder) {
        python -B sms/test_folder.py $RomFolder
        if ($LASTEXITCODE) { throw "SMS folder scan failed" }
        if ($TraceInput) {
            python -B sms/trace_input.py $RomFolder
            if ($LASTEXITCODE) { throw "SMS startup trace failed" }
        }
    } elseif ($TraceInput) {
        throw "Pass -RomFolder with -TraceInput"
    }
    if (Test-Path msx/build/menu.map) {
        python -B sms/test_menu.py
        if ($LASTEXITCODE) { throw "SMS menu navigation failed" }
    }
} finally {
    Pop-Location
}
