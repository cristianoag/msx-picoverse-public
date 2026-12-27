# Third-Party Firmware for 2350

This directory contains third-party firmware for the PicoVerse 2350 cartridge. These firmware files are maintained separately from the main project and provide alternative functionality for the 2350 hardware.

## Usage

1. Hold **BOOTSEL** while connecting the cartridge to your computer via USB to enter bootloader mode.
2. Copy the desired `.uf2` file to the drive that appears on your computer.
3. Flash only one firmware image at a time. To restore the original firmware, flash the official PicoVerse 2350 UF2 using the same process.

## List of Third-Party Firmware

The following firmware is available for the 2350 variant:

- [`jzzy-dev_picoamp_1.17.uf2`](./jzzy-dev_picoamp_1.17.uf2): **PicoAmp 1.17 (standard)** by [Jzzy-dev](https://github.com/Jzzy-dev), a standalone music player for MSX2 or later without ESP-01 WiFi.
- [`jzzy-dev_picoamp_wifi_1.17.uf2`](./jzzy-dev_picoamp_wifi_1.17.uf2): **PicoAmp 1.17 (WiFi)** by [Jzzy-dev](https://github.com/Jzzy-dev), the same player with ESP-01 WiFi support.

### PicoAmp 1.17 (standard)

This firmware boots directly into PicoAmp on an MSX2 or later. It plays MP3, WAV, AAC and M4A files from the cartridge's microSD card and provides a spectrum analyser, oscilloscope, equalizer, favourites and album art.

This build does not include ESP-01 WiFi; a USB cable to [PicoAmp for Windows](https://github.com/Jzzy-dev/win-picoamp) can provide network features through the PC.

Both PicoAmp builds require a PicoVerse 2350 with microSD and an I2S DAC, and a primary MSX cartridge slot (not a slot expander).

### PicoAmp 1.17 (WiFi)

This is the same player with ESP-01 WiFi support for MP3 and AAC internet radio, station search, and online features such as lyrics, weather and news. The ESP-01 must already be configured for your network.

The player also supports network music from PicoAmp for Windows or UPnP/DLNA servers and Sonos room control.

## Resources

- [PicoPlay & PicoAmp source code and documentation](https://github.com/Jzzy-dev/msx-picoplay-picoamp)
- [PicoAmp 1.17 release](https://github.com/Jzzy-dev/msx-picoplay-picoamp/releases/tag/1.17)
- [PicoAmp player manual](https://github.com/Jzzy-dev/msx-picoplay-picoamp/blob/1.17/picoamp/README.md)