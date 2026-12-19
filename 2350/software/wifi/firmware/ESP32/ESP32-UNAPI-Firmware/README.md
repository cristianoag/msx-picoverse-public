# ESP32 UNAPI Firmware

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/R6R2BRGX6)

A sample TCP/IP and SSH UNAPI driver that works with this firmware is available at:

- ROM Version: https://github.com/ducasp/MSX-Development/tree/master/UNAPI_BIOS_CUSTOM_ESP_V2
- `CFGESP` example tool for setting configurations, scanning and joining networks, or updating firmware or certificates through the I/O interface: https://github.com/ducasp/MSX-Development/tree/master/CFGESP
- Memory mapped I/O interface version: https://github.com/ducasp/MSX-Development/tree/master/UPDTESP

# How to build it

You will need Arduino IDE with ESP32 Arduino core 3.3.12 and LibSSH-ESP32 5.10.0 installed.
ESP32 core 4.0.0 does not build with LibSSH-ESP32 5.10.0 yet.

The `UDP_STATE`/`UDP_STATEX` routines need a small addition to the ESP32 Arduino core
Network library (a socket descriptor accessor in `NetworkUdp.h`) so the firmware can
peek datagrams without consuming them. Apply the changes documented in the
`Arduino-ESP32-Core-Modifications` folder before building: `NetworkUdp.h` is required
for compilation (the build fails at `UdpX.fd()` by design otherwise), and
`NetworkManager.cpp` adds the TCP/IP core lock around the DNS cache clear that
prevents an intermittent panic on the first DNS lookup after boot.

I STRONGLY RECOMMEND that you stick to LibSSH-ESP32 5.10.0 and update it with the changed files in the `LibSSH-ESP32-Modifications` folder. Those changes reduce heap fragmentation and keep SSH connections stable during long sessions. The patched files in that folder are for 5.10.0; the older 5.8.0 patches are kept under `ARCHIVE`.

Choose the proper ESP32 module/board you are targeting.

To generate the certificates file, first get the most up-to-date certificate list in PEM format:

https://curl.se/docs/caextract.html

Then use the script available at:

https://github.com/espressif/esp-idf/blob/master/components/mbedtls/esp_crt_bundle/gen_crt_bundle.py

to combine the certificates into a single bundle file. Rename that file to `certs.bin` and upload it to the ESP using a tool like CFGESP / UPDTESP locally or through a web server.

**NOTE**

Google and some other hosts have certificates cross-signed with old certificates from GlobalSign, which they keep for legacy devices that have not been updated. Most modern clients understand the cross-signing and skip the old certificate for the new one. mBED TLS, the base for this development, doesn't handle it well. Until mBED TLS and the Arduino IDE core builds get an update, you can either use an insecure HTTPS connection or download the GlobalSign Root R1 certificate from https://www.globalsign.com/pt-br/repository, convert it from CRT to PEM with `openssl x509 -in Root-R1.crt -inform DER -out Root-R1.pem -outform PEM`, then open `Root-R1.pem` and add it to the certificate list you got from curl.se.

# Concurrent TLS and SSH

TLS and SSH connections can be used together. They share the four connection slots, but how many fit depends on how much free memory is left and how fragmented it is at that moment. Validated TLS uses more memory than insecure TLS, and its CA certificate cache stays resident until the next reset, so later connections have less room.

On a freshly reset ESP32, these were the limits we measured:

- Up to 4 TLS connections, validated or insecure, opened and served one at a time.
- Up to 3 SSH sessions. A fourth is refused.
- 1 SSH session with 1 insecure TLS connection.
- 1 SSH session with 1 validated TLS connection. Opening the validated TLS first is the reliable order; with SSH first it may be accepted or refused depending on the remaining free memory.
- 2 SSH sessions with 1 insecure TLS connection.

Connections that do not fit in the available memory are refused; close connections or reset the ESP32 to recover. With 1 SSH session and 2 validated TLS connections, the SSH session and the first validated TLS connection were accepted and the second was refused. 2 SSH sessions with a validated TLS connection were refused in testing.

# Project Design Constraints

The firmware assumes the other end either has a 2 KB receive buffer or is
fast enough to pick up data at the desired baud rate without a large buffer.

Copyright (c) 2019 - 2026 Oduvaldo Pavan Junior (ducasp@gmail.com)
All rights reserved.

If you integrate this on your hardware, please consider sending a piece of it
as a thank you to the author :) Of course this is not mandatory; if you like
the idea, contact the author at the e-mail address above.

This software uses the ESP32 Arduino core from Espressif.

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Lesser General Public License as
published by the Free Software Foundation, either version 2.1 of the
License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <https://www.gnu.org/licenses/>
