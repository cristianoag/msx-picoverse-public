# Change Log

## PicoVerse 2350 WiFi BIOS v1.3

- Reorganized `firmware/` into `ESP8266/` (existing `ESP8266-UNAPI-Firmware` sources and `dist`) and `ESP32/`.
- Added `firmware/ESP32/ESP32-UNAPI-Firmware` sources copied from [ducasp/ESP32-UNAPI-Firmware](https://github.com/ducasp/ESP32-UNAPI-Firmware) (commit b4cd1d0) for the ESP32-C6 SuperMini supported by hardware v1.31.
- Added a 4 MB flash target (`FLASH_4M`, firmware type `UN32C604`) in `ESP32BOARDS.h` and a 4 MB OTA `partitions.csv`, since the SuperMini has an ESP32-C6FH4 with 4 MB flash.
- Added `firmware/ESP32/dist` with the built `UN32C604_full.bin` (flash at 0x0), `UN32C604_app.bin`, sample `certs.bin`, `flash_esp32c6.bat` and a README with programming steps.

- Fixed EXTBIO hook initialization to fill 11 bytes starting at `EXTBIO+4`, including the fifth hook byte and both DISINT and ENAINT hooks, with `RET`. This prevents stale hook data from executing when Nextor copies and chains the hook. Ported from [cristianoag/msx-picoverse-public#71](https://github.com/cristianoag/msx-picoverse-public/pull/71/changes/67d02b278678c169409bf95a4c20a05acf1a7bc8) and included in Explorer v2.50.
