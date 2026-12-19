# ESP32 UNAPI Firmware Arduino ESP32 Core Modifications

The ESP32 firmware needs two additions to the Arduino ESP32 core `Network`
library:

1. `NetworkUdp.h`: a public accessor for the underlying lwIP socket descriptor
   of `NetworkUDP`.
2. `NetworkManager.cpp`: hold the lwIP TCPIP core lock around `dns_clear_cache()`
   in `NetworkManager::hostByName()`.

The UDP descriptor is required by the non destructive UDP `UDP_STATE` /
`UDP_STATEX` routines: with the socket descriptor the firmware can peek the
oldest pending datagram using `recvfrom(..., MSG_PEEK, ...)`, which does not
consume, reorder or alter any datagram. The upstream `NetworkUDP::parsePacket()`
is destructive (it removes the datagram from the socket into an internal
buffer) and returns 0 if a datagram is already buffered, so calling it from a
state query loses data.

The `NetworkManager.cpp` change fixes an intermittent crash on the first DNS
lookup after boot: `hostByName()` clears the lwIP DNS cache when the interface
address state first becomes non-zero. If the async SNTP lookup of
`pool.ntp.org` (started by `configTime()` in setup) has a DNS timer active at
that moment, unlocked `dns_clear_cache()` calls `sys_untimeout()`, which
asserts `Required to lock TCPIP core functionality!` and panics. Wrapping the
call with the same `LOCK_TCPIP_CORE()` / `sys_thread_tcpip()` pattern used by
`esp32-hal-time.c` fixes the panic; SNTP can stay asynchronous.

## What changes

`libraries/Network/src/NetworkUdp.h` adds one public method to `NetworkUDP`:

```cpp
int fd() const { return udp_server; }
```

`libraries/Network/src/NetworkManager.cpp` adds the lock include and wraps
`dns_clear_cache()`:

```cpp
#ifdef CONFIG_LWIP_TCPIP_CORE_LOCKING
#include "lwip/priv/tcpip_priv.h"
#endif
...
#ifdef CONFIG_LWIP_TCPIP_CORE_LOCKING
    if (!sys_thread_tcpip(LWIP_CORE_LOCK_QUERY_HOLDER)) {
      LOCK_TCPIP_CORE();
    }
#endif
    dns_clear_cache();
#ifdef CONFIG_LWIP_TCPIP_CORE_LOCKING
    if (sys_thread_tcpip(LWIP_CORE_LOCK_QUERY_HOLDER)) {
      UNLOCK_TCPIP_CORE();
    }
#endif
```

Both full patched files are kept in this folder for easy review and
reproduction.

## How to apply

1. Locate the Arduino ESP32 core installation. In the Arduino IDE the path is
   usually:
   - Windows: `%LOCALAPPDATA%\Arduino15\packages\esp32\hardware\esp32\<version>\libraries\Network\src\`
   - Linux: `~/.arduino15/packages/esp32/hardware/esp32/<version>/libraries/Network/src/`
   - macOS: `~/Library/Arduino15/packages/esp32/hardware/esp32/<version>/libraries/Network/src/`
2. Replace `NetworkUdp.h` and `NetworkManager.cpp` in that `src` folder with
   the files from this folder (or apply the equivalent edits manually if your
   core version differs).
3. Do a clean rebuild (Arduino IDE: Sketch > Clean Build Folder, or close and
   reopen the IDE) so the patched files are picked up by every translation
   unit. `flash.ps1` uses a fresh build path per compile, so CLI builds pick
   them up automatically once the files are copied.

## Tested core versions

The files in this folder correspond to the `Network` library from the
arduino-esp32 3.3.x series. The firmware was built with core 3.3.12. The
`NetworkUdp.h` file in 3.3.10, 3.3.12, and 4.0.0 is the same apart from the
added `fd()` line. The `NetworkManager.cpp` fix applies to 3.3.x where
`CONFIG_LWIP_TCPIP_CORE_LOCKING` is enabled; verify both patches after any core
update.

The current firmware and LibSSH-ESP32 5.10.0 build with core 3.3.12. Core 4.0.0
uses ESP-IDF 6 / Mbed TLS 4, which breaks LibSSH-ESP32 5.10.0 because
`mbedtls/cipher.h` and `mbedtls/gcm.h` are no longer in the public include
path. Use 3.3.12 unless LibSSH-ESP32 is updated for Mbed TLS 4.

## Verify

Run from PowerShell, replacing `<version>` with the installed core version:

```powershell
Select-String -Path "$env:LOCALAPPDATA\Arduino15\packages\esp32\hardware\esp32\<version>\libraries\Network\src\NetworkUdp.h" -Pattern "int fd\(\) const"
Select-String -Path "$env:LOCALAPPDATA\Arduino15\packages\esp32\hardware\esp32\<version>\libraries\Network\src\NetworkManager.cpp" -Pattern "sys_thread_tcpip\(LWIP_CORE_LOCK_QUERY_HOLDER\)"
```

Both lines must be present. The copies in this folder also have explanatory
comments; only the equivalent functional edits are required.

```text
SHA-256 (3.3.12 installed, patched):
NetworkUdp.h       bc4a3b2af83208061559d3cb4431e24fa76384b98598c77895ea5eaab737229e
NetworkManager.cpp 61acd2de9fe8f63e685f9a82cb19cd7afd95e5f0e7ad67a97196a06f425a19d2
```

## Updates

Arduino IDE / Board Manager updates replace the core folder and remove both
patches. Reapply them after every core update. If the `NetworkUdp.h` patch is
not applied, the build fails at the `UdpX.fd()` calls in
`ESP32-UNAPI-Firmware.ino`, which is intentional: the firmware must not fall
back to the destructive `parsePacket()` behaviour for state queries. If the
`NetworkManager.cpp` patch is missing, compilation succeeds but the firmware
can panic with `sys_untimeout ... Required to lock TCPIP core functionality!`
when the first DNS lookup overlaps SNTP's startup DNS query. Re-run a boot/DNS
stress test (see ignored `instrumentation_tests/AGENTS.md`) after core updates.
