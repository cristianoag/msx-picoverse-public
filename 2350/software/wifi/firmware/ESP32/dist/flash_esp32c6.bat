@echo off
rem Programs the ESP32-C6 SuperMini (4 MB) with the PicoVerse 2350 UNAPI firmware over USB.
rem Usage: flash_esp32c6.bat [COMx] [erase]
rem   COMx   optional serial port; auto-detected when omitted
rem   erase  wipe the whole flash first (clears saved Wi-Fi, certificates and SSH keys)
rem Requires Python and esptool:  pip install esptool
rem If the board is not detected, hold BOOT, tap RESET (or replug USB) and release BOOT.
setlocal
cd /d "%~dp0"

set PORT=
set ERASE=
for %%A in (%*) do (
  if /i "%%A"=="erase" (set ERASE=1) else (set PORT=--port %%A)
)

if defined ERASE (
  python -m esptool --chip esp32c6 %PORT% erase-flash || goto :fail
)
python -m esptool --chip esp32c6 %PORT% --baud 460800 write-flash 0x0 UN32C604_full.bin || goto :fail

echo.
echo Done. Unplug and replug the board, or press RESET.
exit /b 0

:fail
echo.
echo Programming failed.
exit /b 1
