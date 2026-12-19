# ESP32 UNAPI Firmware Documentation

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/R6R2BRGX6)

Copyright (c) 2019 - 2026 Oduvaldo Pavan Junior ( ducasp@ gmail.com ) All rights reserved.

## Table of Contents

1. [Introduction / Design Choices - Goals](#goals)
   1. [Introduction](#intro)
   2. [Design Choices - Goals](#dcgoals)
2. [Protocol](#protocol)
3. [Configurations / Behavior Modifiers](#config)
4. [Commands](#commands)
   1. [Custom Commands](#ccommands)
      1. [Reset](#creset)
      2. [Warm Reset](#cwreset)
      3. [Query](#cquery)
      4. [Get Version](#cgetver)
      5. [Get Board](#cgetboard)
      6. [File Board (ESP32 only)](#cfileboard)
      7. [Set Baud Rate (ESP32 only)](#csetbaud)
      8. [Retry Transmission](#cretry)
      9. [Scan Available Access Points](#cscans)
      10. [Scan Available Access Points Results](#cscanr)
      11. [Connect to Access Point](#cconnectap)
      12. [Get Access Point Status](#cgetapsts)
      13. [Update Firmware Over the Air](#cotafwupdt)
      14. [Update Certificates Over the Air](#cotacertupdt)
      15. [Start Local Firmware Update](#clocalfwupdt)
      16. [Start Local Certificate Update](#clocalcertupdt)
      17. [Write Block](#clocalwriteblock)
      18. [Finish Local Update](#clocalfinish)
      19. [Initialize Certificates](#cinitcerts)
      20. [Disable Nagle Algorithm](#cnagledis)
      21. [Enable Nagle Algorithm](#cnagleen)
      22. [Set Radio Off Time-Out](#cradiotimeout)
      23. [Get Settings](#cgetset)
      24. [Get Auto Clock Settings](#cgetaclkset)
      25. [Set Auto Clock Settings](#csetaclkset)
      26. [Get Date and Time](#cgetdate)
      27. [Hold Connection](#choldconn)
      28. [Release Connection](#creleaseconn)
      29. [Turn Wi-Fi Off / Disable Radio](#cturnwifioff)
      30. [Turn RS232 Off](#cturnrs232off)
      31. [Clear AP from memory](#cclearap)
      32. [Device Health](#cdevhealth)
    2. [UNAPI Commands](#ucommands)
      1. [TCPIP_GET_CAPAB](#cugetcapab)
      2. [TCPIP_GET_IPINFO](#cugetipinfo)
      3. [TCPIP_NET_STATE](#cunetstate)
      4. [TCPIP_SEND_ECHO](#cusendecho)
      5. [TCPIP_RCV_ECHO](#curcvecho)
      6. [TCPIP_DNS_Q](#cudnsq)
      7. [TCPIP_DNS_Q_NEW](#cudnsqnew)
      8. [TCPIP_DNS_S](#cudnss)
      9. [TCPIP_UDP_OPEN](#cuudpopen)
      10. [TCPIP_UDP_CLOSE](#cuudpclose)
      11. [TCPIP_UDP_STATE](#cuudpstate)
      12. [TCPIP_UDP_SEND](#cuudpsend)
      13. [TCPIP_UDP_RCV](#cuudprcv)
      14. [TCPIP_TCP_OPEN](#cutcpopen)
      15. [TCPIP_TCP_CLOSE](#cutcpclose)
      16. [TCPIP_TCP_ABORT](#cutcpabort)
      17. [TCPIP_TCP_STATE](#cutcpstate)
      18. [TCPIP_TCP_SEND](#cutcpsend)
      19. [TCPIP_TCP_RCV](#cutcprcv)
      20. [TCPIP_TCP_DISCARD or TCPIP_TCP_FLUSH](#cutcpdiscard)
      21. [TCPIP_RAW_OPEN](#curawopen)
      22. [TCPIP_RAW_CLOSE](#curawclose)
      23. [TCPIP_RAW_STATE](#curawstate)
      24. [TCPIP_RAW_SEND](#curawsend)
      25. [TCPIP_RAW_RCV](#curawrcv)
      26. [TCPIP_CONFIG_AUTOIP](#cucfgautoip)
      27. [TCPIP_CONFIG_IP](#cucfgip)
      28. [TCPIP_CONFIG_TTL](#cucfgttl)
      29. [TCPIP_CONFIG_PING](#cucfgping)
       30. [TCPIP_WAIT](#cuwait)
     3. [SSH Commands](#usshcommands)
        1. [SSH_GET_CAPAB](#cusshgetcapab)
        2. [SSH_OPEN](#cusshopen)
        3. [SSH_CLOSE](#cusshclose)
        4. [SSH_STATE](#cusshstate)
        5. [SSH_SEND](#cusshsend)
        6. [SSH_RCV](#cusshrcv)
        7. [SSH_TERM_TYPE](#cusshtermtype)
        8. [SSH_WIN_SIZE](#cusshwinsize)
        9. [SSH_AUTH_GET_CHALLENGE](#cusshauthgetchallenge)
        10. [SSH_AUTH_RESPOND](#cusshauthrespond)
        11. [SSH_ADD_KNOWN_HOST](#cusshaddknownhost)
        12. [SSH_KEY_GEN](#cusshkeygen)
        13. [SSH_KEY_EXPORT](#cusshkeyexport)
        14. [SSH_KEY_IMPORT](#cusshkeyimport)
        15. [SSH_KEY_INFO](#cusshkeyinfo)
        16. [SSH_SCP_OPEN](#cusshscpopen)
        17. [SSH_SCP_READ](#cusshscpread)
        18. [SSH_SCP_WRITE](#cusshscpwrite)
        19. [SSH_SCP_CLOSE](#cusshscpclose)
     4. [Vendor Commands](#uvendorcommands)
        1. [UDP_STATEX](#cuudpstatex)
        2. [TELEMETRY](#cutelemetry)


## <a name="goals"></a> Introduction / Design Choices - Goals

### <a name="intro"></a> Introduction

ESP8266 and modules using it, like ESP-01, are a quite affordable way to connect to Wi-Fi. Usually they have quite a few GPIO pins that can be used in many different interfaces, but the most common ESP-01 module do not expose a lot of those pins. That ESP-01 module is what provides network capabilities to the SM-X MSX system designed by Victor Trucco ([Get in touch with the new SM-X | MSX Resource Center](https://www.msx.org/news/hardware/en/get-in-touch-with-the-new-smx)). Victor designed the hardware of SM-X and I was one of a few fortunate fellows that were able to get an early prototype version of it. As he has plenty of projects on his table, and still was pretty much busy debugging possible hardware / interface issues with SM-X, he did not have time to create an interface to use the ESP8266 / ESP-01 module. For some reason, after helping him to understand an issue with the prototype firmware where I/O only interfaces were not working fine, I just had the idea of getting the Network interface working. 

As a concept, Victor told me about Luis Fernando Luca Zanoto Wi-Fi cartridge that also used an ESP-01 ([wifi card | MSX Resource Center ](https://www.msx.org/forum/msx-talk/hardware/wifi-card?page=1)) module, and I've first designed the VHDL module that would bridge the ESP8266 serial TX/RX lines to the MSX, it would be kind of similar to the way that Wi-Fi cartridge worked, but I've made a few changes to it as I've progressed through the development. If you are curious, that VHDL interface code can be found at [src/SM-X · master · Victor Trucco / SM-X · GitLab](https://gitlab.com/victor.trucco/sm-x/-/tree/master/src/SM-X), wifi.vhd describes the "cartridge" that will connect to the MSX bus and react to I/O commands, it also uses a UART and a FIFO, customized for this usage ( UART.vhd and fifo.vhd ), those were provided to me by Victor and I've changed the original fifo.vhd to work like a real fifo (it's original behavior was a little strange, it was not really a circular buffer).

The original idea was to, basically, use ESP8266 AT Firmware and perhaps software made for that Wi-Fi Cartridge... Can't say how bad that idea was... The AT firmware has a protocol that is not tokenized / machine efficient, so, parsing it's responses and assembling commands is a nightmare for a z80, let's say it is not really efficient for those tasks, more specifically given that the AT Firmware that is officially available for ESP-01 due to its small size of flash memory doesn't allow you to say it to stop receiving data until you clear your buffer, it is all unsolicited, non-stop, which in turn required an "artificial" way of slowing down it through the serial port speed. This is not optimal, at all, as even though an MSX using a z80 at 3.58MHz can sometimes get data really fast, some other time it would take some time on an proccess like writing to disk, which would cause data to be overrun due to the unsolicited nature of the AT firmware... Making the matter worse, there was not much software available for the Zanoto Wi-Fi cartridge, so, after spending quite some time on a telnet client using the AT firmware directly and on an UNAPI driver that was talking with the ESP using AT commands and getting less than optimal results (had to limit speed to 33600bps to avoid losing characters, resulting in up to 3.3KB/s transfer, the current design will allow you to achieve 15KB/s at 3.58MHz and much faster speeds at turbo speeds).

So, that was a turning point... One of many... Just to enumerate a few:

1. First I've said that having UNAPI on that thing would not be done by me... I knew from the very start that Konamiman (Nestor Soriano) [MSX-UNAPI-specification/TCP-IP UNAPI specification](https://github.com/Konamiman/MSX-UNAPI-specification/blob/master/docs/TCP-IP%20UNAPI%20specification.md) was the best way to do it... There is plenty of software available for UNAPI compatible adapters... But that would require z80 assembly knowledge (which I didn't have much by that time, most stuff I did was using SDCC / C Language) and to be honest, the first time I've seen the source code of the UNAPI driver for Denyonet it was totally out of the world for me, working through Hooks, slots, etc... Didn't thought I would be able to get something working, even using the Denyonet code as reference...

2. Then I've just tried and after a few months I had a working UNAPI driver (not perfect, but working to a good extent) using ESPRESSIF AT Firmware. At that point I've said that going beyond 3KBps wouldn't be doable, AT firmware and z80 having to parse the unsolicited responses wouldn't allow any better (and probably that is true, unless you use the ESP directly instead of using an API like UNAPI, then you probably can hit something like 5 to 6KBps)... Again, ESPRESSIF documentation at that time on doing ESP8266 custom firmwares was not the best, but I've figured out that the excellent [esp8266/Arduino: ESP8266 core for Arduino](https://github.com/esp8266/Arduino) was perfect for what I've wanted... 

3. And then I've just done a quite stable solution with a custom ESP8266 firmware, and Nestor Soriano (Konamiman) extended the UNAPI specification to allow for TLS/SSL (https uses it). You can guess that it is impossible to do TLS/SSL on a puny 8 bit processor running at 3.58MHz, but ESP8266 has a powerful cpu core that can handle that with ease (just limited to a single connection due to RAM constraints). At first, working a little with BearSSL I thought that it would be troublesome to have it working, but could get it working fine and even added https capability to Konamiman HGET utility, which he merged back into his original version!

4. And then it came to have a ROM version of the driver... Making a RAM version was a lot easier, it is sitting on a 16KB segment of RAM memory that is owned by the driver alone, so I can use RAM to make a lot of stuff... When your driver is running in a ROM, it will boot automatically and you can do cool stuff like setting the MSX clock automatically on boot and not needing to load anything using MSX-DOS. But you are left with 16 bytes of RAM memory that is allocated for your slot (as long as it is not expanded or if it is, the other slots do not have devices using their 4 bytes of RAM) which surely was not enough... But hey, that is not firmware related... 

So, this is basically the story behind this development. And now this has been ported over to ESP32, as those modules are easier to source and allow you to have extra features in the future.
I would like to express my gratitude towards really nice people that helped make this true:

- First, Victor Trucco, who helped me whenever I had questions about VHDL, as well gave me a great insight on how to proceed quite a few times, and also for finally trusting in what I've done to use as the official solution for all SM-X devices he produced!

- Now, Nestor Soriano (Konamiman), this guy is really, really busy and did a lot of relevant stuff for the MSX scene... Not only the UNAPI specification and quite a few of the implementations for it, but also NEXTOR that is the evolution of MSX-DOS among many other relevant stuff. You could imagine that someone that has a vast knowledge would not like to help answering basic questions (as I've never done anything either Network related or that used MSX low level stuff), but he was always really kind and helped me whenever I had a question about UNAPI or Network stuff.

- Last, but not least (so, list is in order of when each one jumped in to assist) KdL, that is best know for the great OCM / Zemmix Neo firmware that expanded those machines to an extent the original project never dreamt of... There is no good adjective to his attention to detail and testing capabilities... His input (some times reporting problems, suggesting features, other times helping with code as well) is really valuable and without him, it wouldn't be nearly as good as it is today (i.e.: automatic clock setting was something he suggested me quite a few times, he has helped with some parts of the UNAPI rom Driver as well)

### <a name="dcgoals"></a> Design Choices - Goals

Well, this custom ESP32 firmware was designed upon a few baselines:

- Implement most features that are part of TCP-IP Unapi specification. SEND ECHO and RCV ECHO was left out as ESP32 API's do not implement ping in a way that would work with those commands and I personally don't think it is worth the trouble of implementing the code to have it... The only software that uses those calls, as far as I know, is ping, and that is something of limited use. All RAW connection functionality also was left out, as Espressif and Arduino IDE API's are geared towards UDP and TCP protocols, not for raw use of the network. Currently, the only TCP-IP UNAPI application that doesn't work with this implementation, to my knowledge, is PING.
- Move all TCP-IP UNAPI functionality, including parameters parsing and checking, to the firmware. So, basically the firmware is mostly a TCP-IP UNAPI implementation over a different interface, causing the driver to use extremely low CPU resources just to move data to the ESP and receive the response that is alligned so it can be copied directly to the registers as response.
- No unsolicited events/messages: firmware is slave to command requests and only send data in response to those. This makes a lot, lot easier to work with it on the driver.
- As simple as possible protocol: again, z80 at 3.58MHz can limit quite a few possibilities... I.e.: CRC calculation, even using tables, is not very performatic. Checksum is not really reliable even though it is a lot faster... But in the end, when you are trying to squeeze out as much performance as possible, it still adds some overhead. Since the serial communication between ESP and the FPGA is a short trace route, even at 859372bps communications are really, really reliable, occasionally a byte or two might get lost, but the driver is able to detect this discrepancy and request data to be re-sent.
- A little bit over 2KB of serial input buffer. This is probably overkill as I doubt a MSX can cause a buffer overrun on an ESP, but hey, better be safe than sorry.
- Up to 4 simultaneous connections, TCP or UDP.
- Allow 1 active TCP connection only when using SSL, as it nearly sucks all RAM available for a program running on an ESP. Two connections could be possible depending upon the other end configuring less usage of buffers, but this is not reliable.
- It should be possible to update the custom firmware or SSL certificates either through the serial connection (computer reads file contents and send it to the device to update it) or OTA (over the air, connects to a server hosting the update file and update directly from the server).
- As some SM-X devices are prone to get audio noise as a result of interference from the ESP-01 lines (most likely the power line, as interference occurs even when there is no data being sent to/from the ESP), have means to disable radio fully (so power spikes don't occur and thus noise is not generated) or to have it disabled automatically after a pre-set period of time occurs without any connection being active.
- Certificates are installed on a SPIFFS partition to work with Bear SSL. Currently a 256KB partition is enough for this.
- Firmware exposed commands are always SYNCHRONOUS, that means, for every command you send you need to wait for the command response before sending a new command. This is not an issue as all TCP-IP UNAPI commands are synchronous, and the ones that are not have a second command to check status and get results, this simplifies the design of both the driver on the computer as well as of the firmware.
- Extra commands that are not part of the TCP-IP UNAPI specification should be implemented to allow for firmware updates, easy detection of device being plugged in, easy time and date retrieval from network, configuration of the device behavior, scanning and connecting to Access Points.

## <a name="protocol"></a> Protocol

The idea is mostly to not have a protocol... Basically, the first byte is an indication of which command to be executed, where TCP-IP UNAPI commands have the values ranging from 1 to 29 matching the values defined by TCP-IP UNAPI specification for each command. Custom commands can use any character starting from '?' that has a value of 63. This is the only thing that is standardized for the protocol. Each command then will treat the remaining bytes as needed, to avoid overhead of unnecessary data being sent for the command execution or the overhead of unnecessary data being replied as result of the command execution. This leads to having a larger driver code, but that will execute a lot faster for simples commands, and having the hability to better suit the command format and response format so it can align better with what the driver needs to put in each z80 register as result.  Commands sent to ESP will mostly use one of those formats:

- Quick Commands: Those commands do not need any parameters, so they are composed of just one byte the command byte. Examples are RESET, RETRY_TX, GET VER.

- Regular Commands: Those commands need to send parameters. So they are composed of a three bytes header and the parameter data:

| CMD_BYTE | DATA_SIZE_MSB | DATA_SIZE_LSB | DATA BYTES |
| -------- | ------------- | ------------- | ---------- |

A command reception is expected that no more than 250ms occur between bytes. After 250ms occur while receiving a command since the last byte was received, firmware will discard the data received so far and get back to idle state waiting a new command.

Command responses format vary wildly, an as such, it is better to refer to each command documentation. Most commands will have a response like this if response data is expected for that command:

| CMD_BYTE | ERROR_CODE | RESP_SIZE_MSB | RESP_SIZE_LSB | RESPONSE BYTES |
| -------- | ---------- | ------------- | ------------- | -------------- |

If no response data is expected for that command:

| CMD_BYTE | ERROR_CODE |
| -------- | ---------- |

## <a name="config"></a> Configurations / Behavior Modifiers

This firmware uses ESP32 Arduino IDE EEPROM functionality, that uses part of the flash memory that is not affected during firmware or file system updates to store a few bytes of data. 64 bytes of flash memory are reserved for this firmware, that are used as follow (offsets are the actual structure layout, including compiler padding):

| EEPROM Address(es) | Description                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | Default Value                    |
| ------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | -------------------------------- |
| 0 to 7             | Configuration File Name: this is mostly to indicate whether the EEPROM has already been initialized or not, if not containing the expected string (that is not zero terminated), firmware will consider it will need to initialize EEPROM and device configuration to default values.                                                                                                                                                                                                      | "ESPUNAPI"                       |
| 8                  | Structure Version: this identifies which structure of data has been saved to the EEPROM, if an older version if found, a newer one with the extra configurations is generated, using the default values.                                                                                                                                                                                                                                                                                   | 4                                |
| 9                  | Nagle Algorithm: tells whether Nagle Algorithm is off (0) or on (1).                                                                                                                                                                                                                                                                                                                                                                                                                       | 0                                |
| 10                 | Always On: tells whether Wi-Fi radio is always on (1) or if it will be automatically disabled after a given period (0).                                                                                                                                                                                                                                                                                                                                                                    | 0                                |
| 11                 | Unused (compiler padding)                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | ?                                |
| 12-15              | Radio Off Timer: 32 bits unsigned integer containing the time in seconds that need to elapse with the device idle and without open connections before turning off the Wi-Fi radio automatically. Only taken into consideration if Always On is set to 0.                                                                                                                                                                                                                                   | 120                              |
| 16                 | Auto Clock: this is a byte that the ROM version of the driver uses to determine a few of its behavior. Current possible values are: (0) Normal Operation but do not set clock automatically, (1) Will wait up to 10s for SNTP server response during computer boot and if a response is received will to update the system time and date with SNTP information, (2) Same as 1 but will turn off the Wi-Fi radio as soon as clock is set and (3) Will disable Wi-Fi radio and UNAPI Driver. | 0                                |
| 17-19              | Unused (compiler padding)                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | ?                                |
| 20-23              | GMT Setting: 32 bits integer that allows to add a GMT offset from -12 to +12 hours to the time and date response from the SNTP server. Only full hour adjustment is supported.                                                                                                                                                                                                                                                                                                             | -3 (Brazil - Brasilia time zone) |
| 24                 | UART Baud Rate (index, see ESP32BOARDS.h)                                                                                                                                                                                                                                                                                                                                                                                                                                                  | ESP32BAUDRATE                    |
| 25                 | File Hunter Auto Update: this sets whether firmware and certificates can be automatically updated without user interference. Reserved for future used                                                                                                                                                                                                                                                                                                                                      | 0                                |
| 26                 | IP Automatic: 1 = local IP address, subnet mask and gateway are automatically retrieved (DHCP), 0 = manually configured                                                                                                                                                                                                                                                                                                                                                                     | 1                                |
| 27                 | DNS Automatic: 1 = DNS servers are automatically retrieved, 0 = manually configured                                                                                                                                                                                                                                                                                                                                                                                                         | 1                                |
| 28-31              | Manual Local IP Address                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | 0.0.0.0                          |
| 32-35              | Manual Gateway Address                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | 0.0.0.0                          |
| 36-39              | Manual Subnet Mask                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | 0.0.0.0                          |
| 40-43              | Manual Primary DNS Server                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | 0.0.0.0                          |
| 44-47              | Manual Secondary DNS Server                                                                                                                                                                                                                                                                                                                                                                                                                                                                | 0.0.0.0                          |
| 48-63              | Unused                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | ?                                |

**Note:** The network stack does not persist static IP addresses or DNS servers on its own (only the Wi-Fi credentials are persisted), so the automatic/manual flags and the manually configured addresses are saved in the configuration structure and re-applied at boot.

## <a name="commands"></a> Commands

### <a name="ccommands"></a> Custom Commands

#### <a name="creset"></a> Reset

This command will cause a full reset to the device, as the device was being powered off.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'R'   |

*Response Structure:*

| Position | Function    | Value |
|:--------:| ----------- | ----- |
| 0        | CMD_BYTE    | 'R'   |
| 1        | Fixed Value | '0'   |

#### <a name="cwreset"></a> Warm Reset

This command will cause a quick reset of the device, closing any pending connections and restoring settings.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'W'   |

*Response Structure:*

| Position | Function | Value   |
|:--------:| -------- | ------- |
| 0-4      | Response | "Ready" |

#### <a name="cquery"></a> Query

This command is a simple way to check if the firmware is operational or not. It can serve for purpouses like checking if the device is connected or if the firmware flashing after a reboot has already finished, as the device will only reply once the firmware is operational.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | '?'   |

*Response Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0-2      | Response | "Ok"  |

#### <a name="cgetver"></a> Get Version

This command will return the firmware version.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'V'   |

*Response Structure:*

| Position | Function      | Value |
|:--------:| ------------- | ----- |
| 0        | CMD_BYTE      | 'V'   |
| 1        | Version Major | 1     |
| 2        | Version Minor | 3     |

#### <a name="cgetboard"></a> Get Board

This command will return the board identification string, that identifies the module type and the flash memory size the firmware was built for.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'b'   |

*Response Structure:*

| Position | Function      | Value                                                             |
|:--------:| ------------- | ----------------------------------------------------------------- |
| 0        | CMD_BYTE      | 'b'                                                               |
| 1        | Error Code    | 0 - always Ok                                                     |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response       |
| 4 - X    | Board ID      | Board identification string, NULL (0) terminated, i.e. "UN32C616" |

#### <a name="cfileboard"></a> File Board (ESP32 only)

This command checks a firmware type string against the firmware type compiled into
the device. It unlocks the local firmware update commands only when the string
matches. It is intended as a safety check before `START_RS232_UPDATE`.

*Input Parameters:*

| Position | Function     | Value                                                    |
|:--------:| ------------ | -------------------------------------------------------- |
| 0 - X    | Firmware Type| Zero-terminated string, for example "UN32C616"           |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'B'                                                                 |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Firmware type string                                                |

*Response Structure:*

| Position | Function   | Value                                                          |
|:--------:| ---------- | -------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'B'                                                            |
| 1        | Error Code | 0 - Ok, firmware type matches<br/>4 - Invalid parameters or type mismatch |

#### <a name="csetbaud"></a> Set Baud Rate (ESP32 only)

This command sets the serial baud rate and saves it to the configuration. The new
rate is applied immediately after the response. The host must switch to the new
rate before sending another command.

*Input Parameters:*

| Position | Function   | Value                                  |
|:--------:| ---------- | -------------------------------------- |
| 0        | Baud Index | 0 - 9600<br/>1 - 19200<br/>2 - 57600<br/>3 - 115200<br/>4 - 230400<br/>5 - 460800<br/>6 - 921600<br/>7 - 859372 |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'd'                                                                 |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3        | INPUT_PARAMS      | Baud index                                                          |

*Response Structure:*

| Position | Function   | Value                                                          |
|:--------:| ---------- | -------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'd'                                                            |
| 1        | Error Code | 0 - Ok, new rate saved<br/>4 - Invalid parameters              |

#### <a name="cretry"></a> Retry Transmission

This command will cause the latest command response to be re-sent.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
| -------- | -------- | ----- |
| 0        | CMD_BYTE | 'r'   |

*Response Structure:* depends on the latest command executed

#### <a name="cscans"></a> Scan Available Access Points

This command will cause the device to start a scan for available Access Points in the range of the device radio. This is a function that takes quite some time to finish, so you need to query for Scan Results after starting the Scan with this command.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 'S'   |

*Response Structure:*

| Position | Function   | Value         |
|:--------:| ---------- | ------------- |
| 0        | CMD_BYTE   | 'S'           |
| 1        | Error Code | 0 - always Ok |

#### <a name="cscanr"></a> Scan Available Access Points Results

This command will return the results of the latest scan for available Access Points, or, the progress of the current scan if it did not finish.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 's'   |

*Response Structure when not finished or no Access Point has been found:*

| Position | Function   | Value                                                                                       |
|:--------:| ---------- | ------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE   | 's'                                                                                         |
| 1        | Error Code | 2 - Scan finished and no Network in range<br/>3 - Scan still in progress, check again later |

*Response Structure when finished:*

| Position | Function                      | Value                 |
|:--------:| ----------------------------- | --------------------- |
| 0        | CMD_BYTE                      | 's'                   |
| 1        | Error Code                    | 0 - Ok                |
| 2        | Number of Access Points Found | 1 to 255              |
| 3 - XXX  | Access Point Information List | See description below |

*Access Point Information List*:

The list has a variable size and it is always comprised of:

| Position | Function   | Value                                                                                             |
|:--------:| ---------- | ------------------------------------------------------------------------------------------------- |
| 0 - X    | AP Name    | A variable number of characters describing the Access Point Name, NULL character (0) is not valid |
| X+1      | Separator  | 0 - Null character, indicating the end of the AP Name                                             |
| X+2      | Encryption | 'O' - Means open, no password needed<br/>'E' - Means encrypted, password needed                   |
| X+3 - Y  | AP Name    | ....                                                                                              |

#### <a name="cconnectap"></a> Connect to Access Point

This command will connect to a given Access Point using a password if provided. **NOTE:** this command may take up to 10 seconds to send a response!

*Input Parameters:* 

The connection parameters, as follow:

| Position | Function  | Value                                                                                             |
|:--------:| --------- | ------------------------------------------------------------------------------------------------- |
| 0 - X    | AP Name   | A variable number of characters describing the Access Point Name, NULL character (0) is not valid |
| X+1      | Separator | 0 - Null character, indicating the end of the AP Name                                             |
| X+2 - Y  | Password  | Optional parameter - if provided, will be used as the AP password.                                |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'A'                                                                 |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function   | Value                                                                                                                                                                                               |
|:--------:| ---------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'A'                                                                                                                                                                                                 |
| 1        | Error Code | 0 - Ok, connected to the AP<br/>2 - Could not connect to the AP<br/>4 - Invalid parameters: most likely too short AP Name (less than 2 characters) or AP Name doesn't have the separator at the end |

#### <a name="cgetapsts"></a> Get Access Point Status

This command will retrieve the current connection status and the Access Point name if connected or trying to connect to one.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'g'   |

*Response Structure:*

| Position | Function      | Value                                                                                                                           |
|:--------:| ------------- | ------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 'g'                                                                                                                             |
| 1        | Error Code    | 0 - Ok                                                                                                                          |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response                                                                     |
| 4        | Status        | 0 - Idle<br/>1 - Connecting<br/>2 - Wrong Password<br/>3 - AP Not Found<br/>4 - Connection Failure<br/>5 - Connected and got IP |
| 5 - X    | AP Name       | Name of the Access point, a NULL (0) terminated string                                                                          |

#### <a name="cotafwupdt"></a> Update Firmware Over the Air

This command will connect to a given server (local or remote) to retrieve the firmware file and update it Over the Air. **NOTE:** this command may take considerable time to send the response depending upon connection speed and network traffic! A Reset command should be issued after a succesful update, and that reset will also take considerable time while it flashes the new firmware to the memory. I recommend no less than 20 seconds time-out for the command response and no less than 50 seconds time-out for the module to respond to commands after the Reset command.

*Input Parameters:* 

The OTA connection parameters, as follow:

| Position | Function           | Value                                                                                            |
|:--------:| ------------------ | ------------------------------------------------------------------------------------------------ |
| 0 - 1    | Port               | Port to be used to connect to the OTA server, LSB in position 0 and MSB in position 1            |
| 2 - X    | Server IP or URL   | Up to 255 bytes long names are accepted (IP addresses won't reach that limit) for DNS resolution |
| X+1      | Separator          | 0 - Null character, indicating the end of Server IP / URL                                        |
| X+2 - Y  | File Path and Name | Path and name of the file to get from the OTA server for this firmware update                    |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'U'                                                                 |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function   | Value                                                                                                                                                                                                                                                                                          |
|:--------:| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'U'                                                                                                                                                                                                                                                                                            |
| 1        | Error Code | 0 - Ok, file was saved and update will occur on next reset<br/>2 - Could not connect to the AP<br/>3 - Could not retrieve the file using the given input parameters<br/>4 - Invalid parameters: too large URL/IP or no terminator on the URL/IP, not enough input data, missing File Path/Name |

#### <a name="cotacertupdt"></a> Update Certificates Over the Air

This command will connect to a given server (local or remote) to retrieve the certificates file and update it Over the Air. **NOTE:** this command may take considerable time to send the response depending upon connection speed and network traffic! A Reset command should be issued after a succesful update, and that reset will also take considerable time while it flashes the new file system with the new certificates to the memory. I recommend no less than 20 seconds time-out for the command response and no less than 50 seconds time-out for the module to respond to commands after the Reset command. Also, notice that if Initialize Certificates command is not sent after the module finish flashing the data, this initialization procedure will be done during the first SSL connection attempt, which most likely will cause that connection to time-out or take really long time to connect, I strongly recommend using the Initialize Certificates command after a succesful certificate update/module is responding to commands after the reset.

*Input Parameters:* 

The OTA connection parameters, as follow:

| Position | Function           | Value                                                                                            |
|:--------:| ------------------ | ------------------------------------------------------------------------------------------------ |
| 0 - 1    | Port               | Port to be used to connect to the OTA server, LSB in position 0 and MSB in position 1            |
| 2 - X    | Server IP or URL   | Up to 255 bytes long names are accepted (IP addresses won't reach that limit) for DNS resolution |
| X+1      | Separator          | 0 - Null character, indicating the end of Server IP / URL                                        |
| X+2 - Y  | File Path and Name | Path and name of the file to get from the OTA server for this certificate update                 |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'u'                                                                 |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function   | Value                                                                                                                                                                                                                                                                                          |
|:--------:| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'u'                                                                                                                                                                                                                                                                                            |
| 1        | Error Code | 0 - Ok, file was saved and update will occur on next reset<br/>2 - Could not connect to the AP<br/>3 - Could not retrieve the file using the given input parameters<br/>4 - Invalid parameters: too large URL/IP or no terminator on the URL/IP, not enough input data, missing File Path/Name |

#### <a name="clocalfwupdt"></a> Start Local Firmware Update

This command will request the firmware to start the procedures for local firmware update, whose firmware file will be transmitted through commands. This command will evaluate if the firmware file appears correct and allow the procedure to start or not.

*Input Parameters:* 

The firmware file parameters, as follow:

| Position | Function    | Value                                                                                              |
|:--------:| ----------- | -------------------------------------------------------------------------------------------------- |
| 0 - 7    | File Size   | Size of the file, expressed in a 32 bits unsigned integer, LSB at position 0 and MSB at position 7 |
| 8 - 11   | File Header | The first 4 bytes read from the file                                                               |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'Z'                                                                 |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function   | Value                                                                                                                                                                                             |
|:--------:| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'Z'                                                                                                                                                                                               |
| 1        | Error Code | 0 - Ok, file is accepted and can continue transmission of firmware file using Write Block command<br/>4 - Invalid parameters: file is too large or its header is not valid, not enough input data |

#### <a name="clocalcertupdt"></a> Start Local Certificates Update

This command will request the firmware to start the procedures for local certificates update, whose certificates file will be transmitted through commands. This command will evaluate if the certificate file appears correct and allow the procedure to start or not.

*Input Parameters:* 

The certificates file parameters, as follow:

| Position | Function    | Value                                                                                             |
|:--------:| ----------- | ------------------------------------------------------------------------------------------------- |
| 0 - 7    | File Size   | Size of the file, expressed in a 32 bits unsigned integer, LSB at position 0 and MSB at postion 7 |
| 8 - 11   | File Header | The first 4 bytes read from the file                                                              |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'Y'                                                                 |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function   | Value                                                                                                                                                                                                        |
|:--------:| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 0        | CMD_BYTE   | 'Y'                                                                                                                                                                                                          |
| 1        | Error Code | 0 - Ok, file is accepted and can continue transmission of certificates file using Write Block command<br/>3 - File is too large or its header is not valid<br/>4 - Invalid parameters: not enough input data |

#### <a name="clocalwriteblock"></a> Write Block

This command will send a block of data from the firmware or certificates update file to be written to the flash memory. **NOTE:** recommendation is to use 256 bytes blocks, starting from the position 0 of the file (so, the file header is sent as well in the first block sent). As this is a flash memory operation, once firmware gathers enough data to write on a block of flash memory, recommended command response time-out is of at least 10 seconds.

*Input Parameters:* 

The current file block to be written, as follow:

| Position | Function        | Value                            |
|:--------:| --------------- | -------------------------------- |
| 0 - FF   | File Block Data | Data from the current file block |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'z'                                                                 |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function   | Value                                                                                                                                                                                                                                           |
|:--------:| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'z'                                                                                                                                                                                                                                             |
| 1        | Error Code | 0 - Ok, file is accepted and can continue transmission of firmware file using Write Block command<br/>3 - Failure writing block to flash<br/>4 - Invalid parameters: not enough input data or a firmware or certificates update was not started |

#### <a name="clocalfinish"></a> Finish Local Update

This command tells that all firmware or certificate file blocks have been sent. Firmware will then check consistency of the file, and if it considers the file ok, will reboot automatically to move the received data to the firmware block or  to the file system block. **NOTE:** As this is a flash memory operation, and involves file hash checking of the whole received data, recommended command response time-out is of at least 30 seconds. The automatic reset will take considerable time while it flashes the new file system with the new certificates or the new firmware to the memory. I recommend no less than 50 seconds time-out for the module to respond to commands after Finish Local Update command returns Ok.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 'E'   |

*Response Structure:*

| Position | Function   | Value                                                                                                                                                                                                                                                |
|:--------:| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'E'                                                                                                                                                                                                                                                  |
| 1        | Error Code | 0 - Ok, transfer was succesful and will reboot to make effective the new firmware or file system<br/>3 - Failure: file consistency check failed, file might be corrupted<br/>4 - Invalid parameters: firmware or certificates update was not started |

#### <a name="cinitcerts"></a> Initialize Certificates

This command will make an index of all certificates included on the new file system. If this command is not sent after a file system / certificates update, that index creation will take place automatically during the request of the first SSL connection, which will cause that command to take too much time to return. Thus, it is recommended that this command is always executed after Certificates update, be it local or OTA. **NOTE:** the indexation procedure takes some time, recommended command response time-out is of at least 60 seconds.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'I'   |

*Response Structure:*

| Position | Function   | Value                                                                                                                                                                          |
|:--------:| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 0        | CMD_BYTE   | 'I'                                                                                                                                                                            |
| 1        | Error Code | 0 - Ok, either index creation was already done or it was succesful<br/>3 - Failure: index creation failed, perhaps the certificates and index did not fit the file system size |

#### <a name="cnagledis"></a> Disable Nagle Algorithm

Nagle Algorithm might cause performance issues on some applications. This algorithm will delay sending data over a connection until the transmission window size has been hit or a time-out (usually a couple hundred milliseconds) occurred. This can cause poor performance on block driven protocols that require an ACKnowledge to be sent back, as this ACKnowledge is small, it is usually delayed, thus, restraining the number of packets that can be send over the time. This is specifically detrimental to performance if the other side has "Delayed ACK", where your protocol ACK will wait couple hundred milliseconds to be sent, and the other end ACK to your TCP packet containing your ACK also will be delayed, hurting performance really bad. On the other hand, it might be useful to avoid network congestion when many small packets would be sent consecutivelly, as an example, a Telnet client sending key strokes, each key stroke will use a single TCP packet, so there is a 40 bytes overhead (TCP Header) to send a single byte, while Nagle can just pack a lot of keystrokes on one packet (causes lag, but lowers the network traffic). **NOTE:** The setting won't be applied to any connection that is currently opened, it will apply to any connection made after it. This setting is saved and respected even after a Reset or Power Cycle.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 'N'   |

*Response Structure:*

| Position | Function   | Value         |
|:--------:| ---------- | ------------- |
| 0        | CMD_BYTE   | 'N'           |
| 1        | Error Code | 0 - always Ok |

#### <a name="cnagleen"></a> Enable Nagle Algorithm

Nagle Algorithm might cause performance issues on some applications. This algorithm will delay sending data over a connection until the transmission window size has been hit or a time-out (usually a couple hundred milliseconds) occurred. This can cause poor performance on block driven protocols that require an ACKnowledge to be sent back, as this ACKnowledge is small, it is usually delayed, thus, restraining the number of packets that can be send over the time. This is specifically detrimental to performance if the other side has "Delayed ACK", where your protocol ACK will wait couple hundred milliseconds to be sent, and the other end ACK to your TCP packet containing your ACK also will be delayed, hurting performance really bad. On the other hand, it might be useful to avoid network congestion when many small packets would be sent consecutivelly, as an example, a Telnet client sending key strokes, each key stroke will use a single TCP packet, so there is a 40 bytes overhead (TCP Header) to send a single byte, while Nagle can just pack a lot of keystrokes on one packet (causes lag, but lowers the network traffic). **NOTE:** The setting won't be applied to any connection that is currently opened, it will apply to any connection made after it. This setting is saved and respected even after a Reset or Power Cycle.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 'D'   |

*Response Structure:*

| Position | Function   | Value         |
|:--------:| ---------- | ------------- |
| 0        | CMD_BYTE   | 'D'           |
| 1        | Error Code | 0 - always Ok |

#### <a name="cradiotimeout"></a> Set Radio Off Time-Out

This command will set a new Time-Out for the automatic Radio Off feature.

*Input Parameters:* 

The firmware file parameters, as follow:

| Position | Function     | Value                                                                                                                                                                                                    |
|:--------:| ------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0 - 1    | New Time-Out | Time-out in second, expressed in a 16 bits unsigned integer, LSB at position 0 and MSB at position 1. If lower than 30, firmware will use 30 seconds. If higher than 600, firmware will use 600 seconds. |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'T'                                                                 |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function   | Value                                                                        |
|:--------:| ---------- | ---------------------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'T'                                                                          |
| 1        | Error Code | 0 - Ok, new time-out saved<br/>4 - Invalid parameters: not enough input data |

#### <a name="cgetset"></a> Get Settings

This command will retrieve the current Nagle and Radio Time-Out settings.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'Q'   |

*Response Structure:*

| Position | Function       | Value                                                       |
|:--------:| -------------- | ----------------------------------------------------------- |
| 0        | CMD_BYTE       | 'Q'                                                         |
| 1 - 2    | Response Size  | 16 bits value (MSB LSB) indicating the size of the response |
| 3-X      | Nagle Setting  | "ON" or "OFF"                                               |
| X+1      | Separator      | ':'                                                         |
| X+2 - Y  | Radio Time-Out | Radio Time-Out as a string, i.e.: "30" or "150"             |

#### <a name="cgetaclkset"></a> Get Auto Clock Settings

This command will retrieve the current Auto Clock setting and the GMT Offset Adjust. **NOTE:** Automatic Clock adjusting is a feature of a device driver, this setting is just to help the device driver to store and retrieve that setting, ESP is not able to do this operation.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'c'   |

*Response Structure:*

| Position | Function           | Value                                                                                                                                                                        |
|:--------:| ------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE           | 'c'                                                                                                                                                                          |
| 1        | Error Code         | 0 - Ok                                                                                                                                                                       |
| 2 - 3    | Response Size      | 16 bits value (MSB LSB) indicating the size of the response                                                                                                                  |
| 4        | Auto Clock Setting | 0 - Normal Operation, No Auto Clock<br/>1 - Normal Operation, Try to Auto Set the Clock<br/>2 - Same as 1, but turn off radio after doing it<br/>3 - Disable Radio and UNAPI |
| 5        | GMT Offset Adjust  | Signed byte indicating GMT Offset in hours                                                                                                                                   |

#### <a name="csetaclkset"></a> Set Auto Clock Settings

This command will save the current Auto Clock setting and the GMT Offset Adjust. **NOTE:** Automatic Clock adjusting is a feature of a device driver, this setting is just to help the device driver to store and retrieve that setting, ESP is not able to do this operation.

*Input Parameters:* 

The Auto Clock settings, as follow:

| Position | Function           | Value                                                                                                                                                                        |
|:--------:| ------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | Auto Clock Setting | 0 - Normal Operation, No Auto Clock<br/>1 - Normal Operation, Try to Auto Set the Clock<br/>2 - Same as 1, but turn off radio after doing it<br/>3 - Disable Radio and UNAPI |
| 1        | GMT Offset Adjust  | Signed byte indicating GMT Offset in hours, only 0 to 12 and -1 to -12 are accepted                                                                                          |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 'C'                                                                 |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function   | Value                                                                                               |
|:--------:| ---------- | --------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE   | 'C'                                                                                                 |
| 1        | Error Code | 0 - Ok, new settings saved<br/>4 - Invalid parameters: not enough input data or values out of range |

#### <a name="cgetdate"></a> Get Date and Time

This command will retrieve the current date and time through SNTP. **NOTE:** Values are adjusted with Auto Clock GMT Offset Adjust setting.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'G'   |

*Response Structure when SNTP connection was possible:*

| Position | Function      | Value                                                                                |
|:--------:| ------------- | ------------------------------------------------------------------------------------ |
| 0        | CMD_BYTE      | 'G'                                                                                  |
| 1        | Error Code    | 0 - Ok                                                                               |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response                          |
| 4        | Seconds       | Current seconds                                                                      |
| 5        | Minutes       | Current minutes                                                                      |
| 6        | Hours         | Current hours                                                                        |
| 7        | Day           | Current Month day                                                                    |
| 8        | Month         | Current Month                                                                        |
| 9-10     | Year          | Year in an unsigned 16 bits integer format, LSB at position 9 and MSB at position 10 |

*Response Structure when SNTP connection was not possible:*

| Position | Function   | Value                                                  |
|:--------:| ---------- | ------------------------------------------------------ |
| 0        | CMD_BYTE   | 'G'                                                    |
| 1        | Error Code | 2 - No network connection or SNTP server not available |

#### <a name="choldconn"></a> Hold Connection

This command requests that the radio connection is held on regardless of time-out periods.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 'H'   |

*Response Structure:*

| Position | Function   | Value         |
|:--------:| ---------- | ------------- |
| 0        | CMD_BYTE   | 'H'           |
| 1        | Error Code | 0 - always Ok |

#### <a name="creleaseconn"></a> Release Connection

This command requests that the radio connection hold is released, re-enabling time-out periods to automatically disable the radio.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 'h'   |

*Response Structure:*

| Position | Function   | Value         |
|:--------:| ---------- | ------------- |
| 0        | CMD_BYTE   | 'h'           |
| 1        | Error Code | 0 - always Ok |

#### <a name="cturnwifioff"></a> Turn Wi-Fi Off / Disable Radio

This command requests that Wi-Fi is disabled. The radio is not turned off while a
connection is active or a command is being received. Most commands, except
Release Connection, Reset and Query, will turn it back on.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 'O'   |

*Response Structure:*

| Position | Function   | Value         |
|:--------:| ---------- | ------------- |
| 0        | CMD_BYTE   | 'O'           |
| 1        | Error Code | 0 - always Ok |

#### <a name="cturnrs232off"></a> Turn RS232 Off

This command requests that RS232 is fully disabled. Since no commands will be received anymore, the only way to revert from this is power-cycling the device or a physical reset.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 'o'   |

*Response Structure:*

| Position | Function   | Value         |
|:--------:| ---------- | ------------- |
| 0        | CMD_BYTE   | 'o'           |
| 1        | Error Code | 0 - always Ok |

#### <a name="cclearap"></a> Clear AP from memory

This command requests that the current AP is forgotten. Wi-Fi connection, if any, will be lost.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:| -------- | ----- |
| 0        | CMD_BYTE | 'a'   |

*Response Structure:*

| Position | Function   | Value         |
|:--------:| ---------- | ------------- |
| 0        | CMD_BYTE   | 'a'           |
| 1        | Error Code | 0 - always Ok |

#### <a name="cdevhealth"></a> Device Health

This command outputs debugging information about the device's memory and filesystem status. It is intended for diagnostic purposes only. The response is free-form human-readable text, not a structured binary response.

*Input Parameters:* none

*Command Structure:*

| Position | Function | Value |
|:--------:|:-------- |:----- |
| 0        | CMD_BYTE | 'w'   |

*Response:*

Free-form text lines are written directly to the serial port. The output consists of:

```
Free_Heap: <bytes> | Max_Block: <bytes>
FFAT - Free space: <bytes> Total FFAspace:<bytes>
FILE: <filename>    SIZE: <bytes>
...
```

Where:
- `Free_Heap`: Total free heap memory available for 8-bit allocations (in bytes)
- `Max_Block`: Largest contiguous free heap block (in bytes) — higher is better for avoiding allocation failures
- `FFAT - Free space`: Free space on the FFAT filesystem (in bytes)
- `Total FFAspace`: Total capacity of the FFAT filesystem (in bytes)
- `FILE` entries: Each file on the root of the filesystem, listed with its name and size in bytes

### <a name="ucommands"></a> TCP/IP UNAPI Commands

The intent of this document is not to explain each command functionality. It is only to tell how the input parameters from UNAPI Commands should be ordered and how the output result will be ordered on the command response. For more details on how each UNAPI command work read the [MSX-UNAPI-specification/TCP-IP UNAPI specification](https://github.com/Konamiman/MSX-UNAPI-specification/blob/master/docs/TCP-IP%20UNAPI%20specification.md).

#### <a name="cugetcapab"></a> TCPIP_GET_CAPAB

This command will retrieve information about the TCP/IP capabilities and features offered by the device.

*Input Parameters:* 

Information to be retrieved:

| Position | Function                               | Value                                                                                                                                                                                       |
|:--------:| -------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | Index of information block to retrieve | 1 - Capabilities and features flags, link level protocol<br/>2 - Connection pool size and status<br/>3 - Maximum datagram size allowed<br/>4 - Second set of capabilities and feature flags |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 1                                                                   |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure for Index 1:*

| Position | Function                 | Value                                                                           |
|:--------:| ------------------------ | ------------------------------------------------------------------------------- |
| 0        | CMD_BYTE                 | 1                                                                               |
| 1        | Error Code               | 0 - Ok<br/>4 - Invalid parameters: not enough input data or values out of range |
| 2 - 3    | Response Size            | 16 bits value (MSB LSB) indicating the size of the response                     |
|          |                          | This part of response only exists if error code is 0                            |
| 4 - 5    | Capabilities Flags       | 16 bits value (LSB MSB)                                                         |
| 6 - 7    | Feature Flags            | 16 bits value (LSB MSB)                                                         |
| 8        | Link Level Protocol used | 1 byte value                                                                    |

*Response Structure for Index 2:*

| Position | Function                                | Value                                                                           |
|:--------:| --------------------------------------- | ------------------------------------------------------------------------------- |
| 0        | CMD_BYTE                                | 1                                                                               |
| 1        | Error Code                              | 0 - Ok<br/>4 - Invalid parameters: not enough input data or values out of range |
| 2 - 3    | Response Size                           | 16 bits value (MSB LSB) indicating the size of the response                     |
|          |                                         | This part of response only exists if error code is 0                            |
| 4        | Maximum Simultaneous TCP Connections    | 1 byte value                                                                    |
| 5        | Maximum Simultaneous UDP Connections    | 1 byte value                                                                    |
| 6        | Free TCP Connections Available          | 1 byte value                                                                    |
| 7        | Free UDP Connections Available          | 1 byte value                                                                    |
| 8        | Maximum Simultaneous raw IP Connections | 1 byte value                                                                    |
| 9        | Free raw IP Connections Available       | 1 byte value                                                                    |

*Response Structure for Index 3:*

| Position | Function                       | Value                                                                           |
|:--------:| ------------------------------ | ------------------------------------------------------------------------------- |
| 0        | CMD_BYTE                       | 1                                                                               |
| 1        | Error Code                     | 0 - Ok<br/>4 - Invalid parameters: not enough input data or values out of range |
| 2 - 3    | Response Size                  | 16 bits value (MSB LSB) indicating the size of the response                     |
|          |                                | This part of response only exists if error code is 0                            |
| 4 - 5    | Maximum incoming datagram size | 16 bits value (LSB MSB)                                                         |
| 6 - 7    | Maximum outgoing datagram size | 16 bits value (LSB MSB)                                                         |

*Response Structure for Index 4:*

| Position | Function                         | Value                                                                           |
|:--------:| -------------------------------- | ------------------------------------------------------------------------------- |
| 0        | CMD_BYTE                         | 1                                                                               |
| 1        | Error Code                       | 0 - Ok<br/>4 - Invalid parameters: not enough input data or values out of range |
| 2 - 3    | Response Size                    | 16 bits value (MSB LSB) indicating the size of the response                     |
|          |                                  | This part of response only exists if error code is 0                            |
| 4 - 5    | Second Set of Capabilities Flags | 16 bits value (LSB MSB)                                                         |
| 6 - 7    | Second Set of Feature Flags      | 16 bits value (LSB MSB)                                                         |
| 8        | Reserved                         | Always 0                                                                        |

The response size for index 4 is 5 bytes.

#### <a name="cugetipinfo"></a> TCPIP_GET_IPINFO

This command will retrieve information about the IP related to requested index.

*Input Parameters:* 

Information to be retrieved:

| Position | Function                     | Value                                                                                                                              |
|:--------:| ---------------------------- | ---------------------------------------------------------------------------------------------------------------------------------- |
| 0        | Index of address to retrieve | 1 - Local IP Address<br/>2 - Peer IP Address<br/>3 - Subnet Mask<br/>4 - Default Gateway<br/>5 - Primary DNS<br/>6 - Secondary DNS |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 2                                                                   |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                           |
|:--------:| ------------- | ------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 2                                                                               |
| 1        | Error Code    | 0 - Ok<br/>4 - Invalid parameters: not enough input data or values out of range |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response                     |
|          |               | This part of response only exists if error code is 0                            |
| 4 - 7    | IP Address    | Requested IP Address                                                            |

#### <a name="cunetstate"></a> TCPIP_NET_STATE

This command will retrieve state of network availability.

*Input Parameters:* none

*Command Structure:*

| Position | Function          | Value                                                                       |
|:--------:| ----------------- | --------------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 3                                                                           |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters: 0x0000 |

*Response Structure:*

| Position | Function              | Value                                                       |
|:--------:| --------------------- | ----------------------------------------------------------- |
| 0        | CMD_BYTE              | 3                                                           |
| 1        | Error Code            | 0 - Ok<br/>4 - Invalid parameters: input data received      |
| 2 - 3    | Response Size         | 16 bits value (MSB LSB) indicating the size of the response |
|          |                       | This part of response only exists if error code is 0        |
| 4        | Current network state | 1 byte value                                                |

#### <a name="cusendecho"></a> TCPIP_SEND_ECHO

**This command is not implemented**

#### <a name="curcvecho"></a> TCPIP_RCV_ECHO

**This command is not implemented**

#### <a name="cudnsq"></a> TCPIP_DNS_Q

This command is deprecated and exists only for compatibility with older drivers. Consider using TCPIP_DNS_Q_NEW instead, that lowers the burden on computer CPU as well allowing to not need the driver to have to use RAM to convert IP data. This command expects that any error handling was already made at the driver level, so it receives only the string containing either the IP address to convert to numeric format or the host name to be resolved. **NOTE:** this is a blocking operation, even though UNAPI 1.1 and older requests it to not be. So the command itself will return only after DNS resolves an address or return an error. Recomendation is to have at least 15 seconds of time-out for this command to send a response.

*Input Parameters:* 

Host name or IP address to be resolved:

| Position | Function                                        | Value                  |
|:--------:| ----------------------------------------------- | ---------------------- |
| 0 - X    | Host name or IP address, zero terminated string | Zero terminated string |

*Command Structure:*

| Position | Function          | Value                                                                                              |
|:--------:| ----------------- | -------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 6                                                                                                  |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters, including the zero terminator |

*Response Structure:*

| Position | Function            | Value                                                       |
|:--------:| ------------------- | ----------------------------------------------------------- |
| 0        | CMD_BYTE            | 6                                                           |
| 1        | Error Code          | 0 - Ok<br/>8 - Could not resolve into an IP address         |
| 2 - 3    | Response Size       | 16 bits value (MSB LSB) indicating the size of the response |
|          |                     | This part of response only exists if error code is 0        |
| 4 - 7    | Resolved IP Address | IP Address                                                  |

#### <a name="cudnsqnew"></a> TCPIP_DNS_Q_NEW

This command make a host name resolution on the string received. **NOTE:** this is a blocking operation, even though UNAPI 1.1 and older requests it to not be. So the command itself will return only after DNS resolves an address or return an error. Recomendation is to have at least 15 seconds of time-out for this command to send a response.

*Input Parameters:* 

Host name or IP address to be resolved:

| Position | Function                                        | Value                  |
|:--------:| ----------------------------------------------- | ---------------------- |
| 0        | Flags                                           | Byte                   |
| 1 - X    | Host name or IP address, zero terminated string | Zero terminated string |

*Command Structure:*

| Position | Function          | Value                                                                                              |
|:--------:| ----------------- | -------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 206                                                                                                |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters, including the zero terminator |

*Response Structure:*

| Position | Function            | Value                                                                                                                                                                               |
|:--------:| ------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE            | 206                                                                                                                                                                                 |
| 1        | Error Code          | 0 - Ok<br/>4 - Invalid parameter: invalid flag value, not enough input data<br/>6 - Flag indicated it was an IP address, but it wasn't<br/>8 - Could not resolve into an IP address |
| 2 - 3    | Response Size       | 16 bits value (MSB LSB) indicating the size of the response                                                                                                                         |
|          |                     | This part of response only exists if error code is 0                                                                                                                                |
| 4 - 7    | Resolved IP Address | IP Address                                                                                                                                                                          |

#### <a name="cudnss"></a> TCPIP_DNS_S

**This command is not implemented**
Driver must implement a compatibility for UNAPI 1.1 applications though, recommendation is to save the result of the last TCPIP_DNS_Q or TCPIP_DNS_Q_NEW call as well as the IP address resolved by it (if any).

#### <a name="cuudpopen"></a> TCPIP_UDP_OPEN

This command will open a new UDP connection.

*Input Parameters:* 

Connection parameters:

| Position | Function            | Value                   |
|:--------:| ------------------- | ----------------------- |
| 0 - 1    | Local Port Number   | 16 bits value (LSB MSB) |
| 2        | Connection Lifetime | 1 byte value            |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 8                                                                   |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function          | Value                                                                                                                                                                                                                                                   |
|:--------:| ----------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 8                                                                                                                                                                                                                                                       |
| 1        | Error Code        | 0 - Ok<br/>2 - Not connected to the network<br/>4 - Invalid parameters: not enough input data or values out of range<br/>9 - No free connections available, close one and try again<br/>10 - Connection couldn't be created, probably it already exists |
| 2 - 3    | Response Size     | 16 bits value (MSB LSB) indicating the size of the response                                                                                                                                                                                             |
|          |                   | This part of response only exists if error code is 0                                                                                                                                                                                                    |
| 4        | Connection Number | 1 byte value                                                                                                                                                                                                                                            |

#### <a name="cuudpclose"></a> TCPIP_UDP_CLOSE

This command will close an existing UDP connection or all transient UDP connections.

*Input Parameters:* 

Connection parameters:

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | Connection Number | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 9                                                                   |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                                                                                              |
|:--------:| ------------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 9                                                                                                                                                  |
| 1        | Error Code    | 0 - Ok<br/>4 - Invalid parameters: not enough input data or values out of range<br/>11 - Connection number is not open or is not an UDP connection |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                                                         |

#### <a name="cuudpstate"></a> TCPIP_UDP_STATE

This command will get the state of an existing UDP connection.

*Input Parameters:* 

Connection parameters:

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | Connection Number | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 10                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function                            | Value                                                                                                                       |
|:--------:| ----------------------------------- | --------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE                            | 10                                                                                                                          |
| 1        | Error Code                          | 0 - Ok<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not an UDP connection |
| 2 - 3    | Response Size                       | 16 bits value (MSB LSB) indicating the size of the response                                                                 |
|          |                                     | This part of response only exists if error code is 0                                                                        |
| 4 - 5    | Local Port Number                   | 16 bits value (LSB MSB)                                                                                                     |
| 6        | Number of pending input datagrams   | 1 byte value                                                                                                                |
| 7 - 8    | Size of the oldest pending datagram | 16 bits value (LSB MSB)                                                                                                     |

#### <a name="cuudpsend"></a> TCPIP_UDP_SEND

This command will send a datagram over an existing UDP connection.

*Input Parameters:* 

Connection parameters:

| Position | Function               | Value                   |
|:--------:| ---------------------- | ----------------------- |
| 0        | Connection Number      | 1 byte value            |
| 1 - 4    | Destination IP Address | 4 bytes                 |
| 5 - 6    | Destination Port       | 16 bits value (LSB MSB) |
| 7 - X    | Data to be sent        | (X-6) bytes of data     |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 11                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                                                                                                            |
|:--------:| ------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 11                                                                                                                                                               |
| 1        | Error Code    | 0 - Ok<br/>2 - Not connected to the network<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not an UDP connection |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                                                                       |

#### <a name="cuudprcv"></a> TCPIP_UDP_RCV

This command will get the data received from a datagram on an existing UDP connection.

*Input Parameters:* 

Connection parameters:

| Position | Function                      | Value                   |
|:--------:| ----------------------------- | ----------------------- |
| 0        | Connection Number             | 1 byte value            |
| 1 - 2    | Maximum data size to retrieve | 16 bits value (LSB MSB) |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 12                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function          | Value                                                                                                                                                             |
|:--------:| ----------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 12                                                                                                                                                                |
| 1        | Error Code        | 0 - Ok<br/>3 - No data available to retrieve<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not an UDP connection |
| 2 - 3    | Response Size     | 16 bits value (MSB LSB) indicating the size of the response                                                                                                       |
|          |                   | This part of response only exists if error code is 0                                                                                                              |
| 4 - 7    | Source IP Address | IP Address                                                                                                                                                        |
| 8 - 9    | Source Port       | 16 bits value (LSB MSB)                                                                                                                                           |
| 10 - X   | Received Data     | Data retrieved                                                                                                                                                    |

#### <a name="cutcpopen"></a> TCPIP_TCP_OPEN

This command will open a new TCP connection.

*Input Parameters:* 

Connection parameters:

| Position | Function                                        | Value                        |
|:--------:| ----------------------------------------------- | ---------------------------- |
| 0 - 3    | Remote IP                                       | IP Address                   |
| 4 - 5    | Remote Port Number                              | 16 bits value (LSB MSB)      |
| 6 - 7    | Local Port Number                               | 16 bits value (LSB MSB)      |
| 8        | Connection Flags                                | 1 byte value                 |
|          |                                                 | Optional for SSL Connections |
| 9 - X    | Server host name for SSL certificate validation | NULL (0) terminated string   |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 13                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure when Error Code = 11:*

| Position | Function      | Value                                                                      |
|:--------:| ------------- | -------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 13                                                                         |
| 1        | Error Code    | 11 - Connection failed                                                     |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0001 |
| 4        | Close Reason  | 1 byte value                                                               |

*Response Structure for other error code values:*

| Position | Function          | Value                                                                                                                                                                                                                                                                                |
|:--------:| ----------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 0        | CMD_BYTE          | 13                                                                                                                                                                                                                                                                                   |
| 1        | Error Code        | 0 - Ok<br/>2 - Not connected to the network<br/>4 - Invalid parameters: not enough input data or values out of range or invalid flags combination<br/>9 - No free connections available, close one and try again<br/>10 - Connection couldn't be created, probably it already exists |
| 2 - 3    | Response Size     | 16 bits value (MSB LSB) indicating the size of the response                                                                                                                                                                                                                          |
|          |                   | This part of response only exists if error code is 0                                                                                                                                                                                                                                 |
| 4        | Connection Number | 1 byte value                                                                                                                                                                                                                                                                         |

**ESP32 implementation note:** TLS and SSH connections share the four-connection
pool. A TLS `TCPIP_TCP_OPEN` is admitted only with at least 106 KiB free heap and an
80 KiB largest free block. Validated TLS checks this after reserving and loading the
resident CA cache (58,480 bytes in the standard certificate set, kept until reset);
insecure TLS skips the CA cache. Otherwise the command returns error 9 (`No free
connections available`). A fresh reset can hold up to four TLS connections when each
handshake working set is released before opening the next one. Mixed TLS/SSH capacity
depends on the secured or insecure TLS mode, the resident CA cache and heap layout.

#### <a name="cutcpclose"></a> TCPIP_TCP_CLOSE

This command will close an existing TCP connection or all transient TCP connections.

*Input Parameters:* 

Connection parameters:

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | Connection Number | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 14                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                                                                                             |
|:--------:| ------------- | ------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 14                                                                                                                                                |
| 1        | Error Code    | 0 - Ok<br/>4 - Invalid parameters: not enough input data or values out of range<br/>11 - Connection number is not open or is not a TCP connection |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                                                        |

#### <a name="cutcpabort"></a> TCPIP_TCP_ABORT

This command will abort an existing TCP connection or all transient TCP connections. **NOTE:** for this implementation, there is no difference between ABORT and CLOSE.

*Input Parameters:* 

Connection parameters:

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | Connection Number | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 15                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                                                                                             |
|:--------:| ------------- | ------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 15                                                                                                                                                |
| 1        | Error Code    | 0 - Ok<br/>4 - Invalid parameters: not enough input data or values out of range<br/>11 - Connection number is not open or is not a TCP connection |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                                                        |

#### <a name="cutcpstate"></a> TCPIP_TCP_STATE

This command will get the state of an existing TCP connection.

*Input Parameters:* 

Connection parameters:

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | Connection Number | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 16                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function                                   | Value                                                                                                                      |
|:--------:| ------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE                                   | 16                                                                                                                         |
| 1        | Error Code                                 | 0 - Ok<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not a TCP connection |
| 2 - 3    | Response Size                              | 16 bits value (MSB LSB) indicating the size of the response                                                                |
|          |                                            | This part of response only exists if error code is 0                                                                       |
| 4        | Connection flags or Close reason           | 1 byte value                                                                                                               |
| 5        | Connection state                           | 1 byte value                                                                                                               |
| 6 - 7    | Total available incoming bytes             | 16 bits value (LSB MSB)                                                                                                    |
| 8 - 9    | Total available urgent bytes               | 16 bits value (LSB MSB)                                                                                                    |
| 10 - 11  | Total available space in the output buffer | 16 bits value (LSB MSB)                                                                                                    |
| 12 - 19  | Information block                          | 8 bytes to be stored on the information block                                                                              |

#### <a name="cutcpsend"></a> TCPIP_TCP_SEND

This command will send data over an existing TCP connection.

*Input Parameters:* 

Connection parameters:

| Position | Function          | Value               |
|:--------:| ----------------- | ------------------- |
| 0        | Connection Number | 1 byte value        |
| 1        | Connection Flags  | 1 byte value        |
| 2 - X    | Data to be sent   | (X-1) bytes of data |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 17                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                                                                                                            |
|:--------:| ------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 17                                                                                                                                                               |
| 1        | Error Code    | 0 - Ok<br/>2 - Not connected to the network<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not an TCP connection |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                                                                       |

#### <a name="cutcprcv"></a> TCPIP_TCP_RCV

This command will get the data received from an existing TCP connection.

*Input Parameters:* 

Connection parameters:

| Position | Function                      | Value                   |
|:--------:| ----------------------------- | ----------------------- |
| 0        | Connection Number             | 1 byte value            |
| 1 - 2    | Maximum data size to retrieve | 16 bits value (LSB MSB) |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 18                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function              | Value                                                                                                                       |
|:--------:| --------------------- | --------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE              | 18                                                                                                                          |
| 1        | Error Code            | 0 - Ok<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not an TCP connection |
| 2 - 3    | Response Size         | 16 bits value (MSB LSB) indicating the size of the response                                                                 |
|          |                       | This part of response only exists if error code is 0                                                                        |
| 4 - 5    | Urgent Bytes Recieved | 16 bits value (LSB MSB), this implementation do not support urgent bytes so it is always 0                                  |
| 6 - X    | Received Data         | Data retrieved                                                                                                              |

#### <a name="cutcpdiscard"></a> TCPIP_TCP_DISCARD or TCPIP_TCP_FLUSH

**This command is not implemented**

#### <a name="curawopen"></a> TCPIP_RAW_OPEN

**This command is not implemented**

#### <a name="curawclose"></a> TCPIP_RAW_CLOSE

**This command is not implemented**

#### <a name="curawstate"></a> TCPIP_RAW_STATE

**This command is not implemented**

#### <a name="curawsend"></a> TCPIP_RAW_SEND

**This command is not implemented**

#### <a name="curawrcv"></a> TCPIP_RAW_RCV

**This command is not implemented**

#### <a name="cucfgautoip"></a> TCPIP_CONFIG_AUTOIP

This command will allow to check or set the automatic IP retrieval options.

The configuration byte has the following meaning: bit 0 = automatically retrieve the local IP address, subnet mask and default gateway; bit 1 = automatically retrieve the DNS servers addresses. Bits 2-7 are unused and must be zero.

Configuration value 2 (IP addresses manual + DNS servers automatic) is **not supported**: DNS servers can only be obtained automatically when the IP addresses are also obtained automatically (DHCP), as the network stack offers no way to run a DHCP client only for the DNS options while keeping a static IP. Trying to set it returns error code 4 (invalid parameters). The configuration byte is only validated when the action is "set"; Get ignores it. Get never returns 2, and a value of 2 stored by an intermediate build is normalized to 3 at boot.

Notes:
- Switching the IP group from manual to automatic restarts DHCP, so new addresses are obtained.
- Switching the IP group from automatic to manual freezes the currently obtained addresses as the manual configuration.
- Switching the DNS group from automatic to manual adopts the currently in use DNS servers as the manual ones. Switching from manual to automatic makes the DHCP client provide them again: if the IP group is already automatic, the firmware performs a quick Wi-Fi reconnection to obtain a new lease immediately (open connections are closed); otherwise the DHCP cycle started by the IP group transition obtains them.
- While the IP group is automatic, a DHCP lease renewal may replace manually configured DNS servers; the firmware re-applies them whenever the Wi-Fi connection is (re)established.
- The automatic/manual flags and the manual addresses are saved to the EEPROM configuration and restored at boot.

*Input Parameters:* 

Connection parameters:

| Position | Function             | Value        |
|:--------:| -------------------- | ------------ |
| 0        | Action to perform    | 1 byte value |
| 1        | Configuration to set | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 25                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function                              | Value                                                                      |
|:--------:| ------------------------------------- | -------------------------------------------------------------------------- |
| 0        | CMD_BYTE                              | 25                                                                         |
| 1        | Error Code                            | 0 - Ok<br/>4 - Invalid parameters: not enough input data or invalid values |
| 2 - 3    | Response Size                         | 16 bits value (MSB LSB) indicating the size of the response                |
|          |                                       | This part of response only exists if error code is 0                       |
| 4        | Configuration after command execution | 1 byte value                                                               |

#### <a name="cucfgip"></a> TCPIP_CONFIG_IP

This command will configure manually a given IP address.

Notes:
- The supplied values are always stored in the EEPROM configuration, even when the corresponding group is currently configured for automatic retrieval. They are applied as soon as the group is switched to manual, which makes the command order independent (tools like tcpip.c send the addresses before setting the automatic/manual flag).
- Changing the DNS servers does not alter the DHCP state of the IP address group.
- Peer IP address (index 2) is not supported and returns error code 4 (invalid parameters).
- The manually configured addresses persist across reboots.

*Input Parameters:* 

Connection parameters:

| Position | Function                   | Value        |
|:--------:| -------------------------- | ------------ |
| 0        | Index of IP address to set | 1 byte value |
| 1 - 4    | IP value                   | IP Address   |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 26                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                      |
|:--------:| ------------- | -------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 26                                                                         |
| 1        | Error Code    | 0 - Ok<br/>4 - Invalid parameters: not enough input data or invalid values |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000 |

#### <a name="cucfgttl"></a> TCPIP_CONFIG_TTL

**This command is not implemented**

#### <a name="cucfgping"></a> TCPIP_CONFIG_PING

**This command is not implemented**

#### <a name="cuwait"></a> TCPIP_WAIT

**This command is not implemented**

### <a name="usshcommands"></a> SSH Commands

The following commands implement SSH client functionality. They allow the MSX application to connect to remote SSH servers and exchange data over an encrypted channel.
Since the firmware is hosting different UNAPIs, the functions sent for the firmware are the SSH UNAPI defined functions with the 8th bit set. Example: SSH_GET_CAPAB is
0x01 thus the command sent should be 0x81. SSH_OPEN is 0x02, thus the command sent should be 0x82.

#### <a name="cusshgetcapab"></a> SSH_GET_CAPAB

This command will retrieve information about the SSH capabilities and features offered by the device.

*Input Parameters:* 

Information to be retrieved:

| Position | Function                               | Value                                                                                                                                                                                       |
|:--------:| -------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | Index of information block to retrieve | 1 - Capabilities index block 1 |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 81                                                                  |
| 1-2      | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3-X      | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure for Index 1:*

| Position | Function                          | Value                                                                           |
|:--------:| --------------------------------- | ------------------------------------------------------------------------------- |
| 0        | CMD_BYTE                          | 81                                                                              |
| 1        | Error Code                        | 0 - Ok<br/>4 - Invalid parameters: not enough input data or values out of range |
| 2 - 3    | Response Size                     | 16 bits value (MSB LSB) indicating the size of the response                     |
|          |                                   | This part of response only exists if error code is 0                            |
| 4 - 5    | Capabilities Flags                | 16 bits value (LSB MSB).                                                        |
| 6        | Max. Connections                  | 1 byte value                                                                    |
| 7        | Free Connections                  | 1 byte value                                                                    |
| 8 - 9    | Max data per SSH data transfer function (SSH_SEND, SSH_RCV, SSH_SCP_READ, SSH_SCP_WRITE, SSH_KEY_EXPORT, SSH_KEY_IMPORT) | 16 bits value (LSB MSB) |

Capability flags:
- Bit 0: PTY subsystem
- Bit 1: SFTP subsystem (not implemented)
- Bit 2: SCP subsystem
- Bit 3: RAW subsystem
- Bit 8: Built-in TCP/IP
- Bit 9: Connection pool shared with built-in TCP/IP
- Bit 10: Public key authentication
- Bit 11: Always 0 (keyboard-interactive removed from this implementation)
- Bit 12: Always 0 (reserved)
- Bit 13: Host key verification
- Bit 14: Key import/export
- Bit 15: Always 0 (reserved)

#### <a name="cusshopen"></a> SSH_OPEN

This command will open a new SSH client connection and authenticate to the remote server.

*Input Parameters:*

| Position | Function             | Value                                                       |
|:--------:| -------------------- | ----------------------------------------------------------- |
| 0 - 3    | Remote IP Address    | IP Address                                                  |
| 4 - 5    | Remote Port          | 16 bits value (LSB MSB)                                     |
| 6        | Subsystem            | 1 byte value (subsystem)                                    |
| 7        | Flags                | 1 byte value                                                |
| 8 - X    | Username             | Zero terminated string                                      |
| X+1 - Y  | Authentication Data  | For password auth: zero terminated password.<br/>For public key auth: no data follows (implementation uses stored key pair). |

Subsystem values:

| Value | Description |
|:-----:| ----------- |
| 0     | PTY |
| 1     | SFTP (not implemented) |
| 2     | SCP |
| 4     | RAW |
| 3, 5-255 | Reserved |

For subsystem 2 (SCP), `SSH_OPEN` only establishes the TCP connection, performs the SSH handshake and authenticates. File transfer operations use `SSH_SCP_OPEN`, `SSH_SCP_READ`, `SSH_SCP_WRITE` and `SSH_SCP_CLOSE`. The connection stays open between files while in the Connected state; use `SSH_CLOSE` to end it. `SSH_SEND` and `SSH_RCV` return error 12 on SCP connections.

Flags byte:
- Bit 0: Authentication method (0 = password, 1 = public key)
- Bit 1: Anonymous Authentication. Cannot be combined with bit 0.
- Bit 2: Keyboard-Interactive Authentication. Not supported; returns error 1.
- Bit 3: Reserved; ignored.
- Bit 4: Host key verification. When set, the remote server's host key is checked against the known hosts list. If unknown, error 132 is returned with the SHA-256 fingerprint.
- Bits 5-7: Unused, must be zero

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 82                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - Z    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function          | Value                                                                                                                                                                                                                                                                                 |
|:--------:| ----------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 82                                                                                                                                                                                                                                                                                    |
| 1        | Error Code        | 0 - Ok<br/>1 - Not implemented (SSH client not supported)<br/>2 - Not connected to the network<br/>4 - Invalid parameters: not enough input data or invalid values<br/>9 - No free connections available, close one and try again<br/>11 - Connection could not be established<br/>127 - Not enough memory to create a new session<br/>128 - The key used as password is invalid format<br/>129 - The key or password used to authenticate session was not accepted<br/>130 - An error occurred while requesting a shell for PTY<br/>132 - Remote server's host key is unknown (host key verification enabled, see response data for fingerprint)<br/>133 - No key pair has been loaded or generated (public key auth requested)<br/>135 - Another connection is pending host key approval, close or approve the pending connection first |
| 2 - 3    | Response Size     | 16 bits value (MSB LSB) indicating the size of the response                                                                                                                                                                                                                          |
|          |                   | This part of response only exists if error code is 0 or 132                                                                                                                                                                                                                          |
| 4        | Connection Number | 1 byte value (only present if error code is 0 or 132)                                                                                                                                                                                                                                |
| 5 - 47   | Host FingerPrint  | Base64 encoded SHA-256 of the remote server's public key, padding removed (43 characters, only present if error code is 132)                                                                                                                                                        |
| 48       | Terminator        | 0x00 (only present if error code is 132)                                                                                                                                                                                                                                             |

When error code is 132, the response size is 45: connection number, 43 fingerprint characters, and the terminating NUL.

**ESP32 implementation note:** TLS and SSH connections share the same four-slot pool.
`SSH_OPEN` requires at least 120 KiB free heap and a 56 KiB largest free block,
otherwise it returns error 127 (`SSH_ERR_NO_RSS`). A validated TLS CA cache
(58,480 bytes) remains resident until reset and reduces the headroom available to
later SSH sessions; insecure TLS does not load it. Mixed capacity therefore depends
on the active TLS mode and heap fragmentation rather than a fixed SSH/TLS count.

#### <a name="cusshclose"></a> SSH_CLOSE

This command will close an existing SSH connection.

*Input Parameters:*

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | Connection Number | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 83                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                                                          |
|:--------:| ------------- | -------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 83                                                                                                             |
| 1        | Error Code    | 0 - Ok<br/>1 - Not implemented<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not an SSH connection |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                     |

#### <a name="cusshstate"></a> SSH_STATE

This command will retrieve the state of an existing SSH connection.

*Input Parameters:*

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | Connection Number | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 84                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function                        | Value                                                                                                                      |
|:--------:| ------------------------------- | -------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE                        | 84                                                                                                                         |
| 1        | Error Code                      | 0 - Ok<br/>1 - Not implemented<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not an SSH connection |
| 2 - 3    | Response Size                   | 16 bits value (MSB LSB) indicating the size of the response                                                                |
|          |                                 | This part of response only exists if error code is 0                                                                       |
| 4        | Connection state                | 1 byte value (0=Closed, 1=Connecting, 2=Authenticating, 3=Connected, 4=Error, 5=AuthChallenge, 6=HostUnknown)               |
| 5 - 6    | Total available incoming bytes  | 16 bits value (LSB MSB)                                                                                                    |

State 5 (AuthChallenge) is defined by the specification but is not produced by this implementation. For SCP connections the available-bytes field is always 0.

#### <a name="cusshsend"></a> SSH_SEND

This command will send data (stdin) over an existing SSH connection.

**Note:** The implementation will use the lowest value between the maximum data per call (returned by SSH_GET_CAPAB) and the data length provided in the input parameters.

*Input Parameters:*

| Position | Function          | Value               |
|:--------:| ----------------- | ------------------- |
| 0        | Connection Number | 1 byte value        |
| 1 - X    | Data to be sent   | (X) bytes of data   |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 85                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - Z    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                                                                                                                    |
|:--------:| ------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 0        | CMD_BYTE      | 85                                                                                                                                                                       |
| 1        | Error Code    | 0 - Ok<br/>1 - Not implemented<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not an SSH connection<br/>12 - Invalid connection state (not Connected, or SCP connection)<br/>13 - Insufficient buffer space |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                                                                               |

#### <a name="cusshrcv"></a> SSH_RCV

This command will retrieve data (stdout/stderr) received from an existing SSH connection.

**Note:** The implementation will use the lowest value between the maximum data per call (returned by SSH_GET_CAPAB) and the maximum data size to retrieve provided in the input parameters.

*Input Parameters:*

| Position | Function                      | Value                   |
|:--------:| ----------------------------- | ----------------------- |
| 0        | Connection Number             | 1 byte value            |
| 1 - 2    | Maximum data size to retrieve | 16 bits value (LSB MSB) |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 86                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                                                                                                                          |
|:--------:| ------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 0        | CMD_BYTE      | 86                                                                                                                                                                             |
| 1        | Error Code    | 0 - Ok<br/>1 - Not implemented<br/>3 - No data available<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not an SSH connection<br/>12 - Invalid connection state (not Connected, or SCP connection) |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response                                                                                                                    |
|          |               | This part of response only exists if error code and response size are 0                                                                                                        |
| 4 - X    | Received Data | Data retrieved                                                                                                                                                                 |

#### <a name="cusshtermtype"></a> SSH_TERM_TYPE

This command will retrieve or set the terminal type to be reported to the remote SSH server.
**NOTE** This setting does not affect currently open sessions

*Input Parameters for GET (GET/SET = 0):*

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | GET               | 0            |

*Input Parameters for SET (GET/SET = 1):*

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | SET               | 1            |
| 1        | Terminal Type     | 1 byte value |

Terminal Type values:

| Value | Description |
|:-----:| ----------- |
| 0     | VT-52       |
| 1     | ANSI (16 colors) |
| 2     | xterm       |
| 3–255 | Reserved for future terminal types |

Default terminal type (when not explicitly set) is VT-52 (0).

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 87                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure for GET (error = 0):*

| Position | Function      | Value                                                                                       |
|:--------:| ------------- | ------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 87                                                                                          |
| 1        | Error Code    | 0 - Ok                                                                                      |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0001                  |
| 4        | Terminal Type | 1 byte value (0=VT-52, 1=ANSI, 2=xterm, 3-255=reserved)                                     |

*Response Structure for SET or GET with error:*

| Position | Function      | Value                                                                                                                  |
|:--------:| ------------- | ---------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 87                                                                                                                     |
| 1        | Error Code    | 0 - Ok (SET)<br/>1 - Not implemented<br/>4 - Invalid parameters: not enough input data or invalid GET/SET or type value |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                             |

#### <a name="cusshwinsize"></a> SSH_WIN_SIZE

This command will retrieve or set the terminal window size (rows and columns) to be reported to the remote SSH server.
**NOTE** This setting does not affect currently open sessions

*Input Parameters for GET (GET/SET = 0):*

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | GET/SET           | 0            |

*Input Parameters for SET (GET/SET = 1):*

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | GET/SET           | 1            |
| 1        | Rows              | 1 byte value |
| 2        | Columns           | 1 byte value |

Default window size (when not explicitly set) is 24 rows × 40 columns.

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 88                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure for GET (error = 0):*

| Position | Function      | Value                                                                                          |
|:--------:| ------------- | ---------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 88                                                                                             |
| 1        | Error Code    | 0 - Ok                                                                                         |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0002                     |
| 4        | Rows          | 1 byte value                                                                                   |
| 5        | Columns       | 1 byte value                                                                                   |

*Response Structure for SET or GET with error:*

| Position | Function      | Value                                                                                                                  |
|:--------:| ------------- | ---------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 88                                                                                                                     |
| 1        | Error Code    | 0 - Ok (SET)<br/>1 - Not implemented<br/>4 - Invalid parameters: not enough input data or invalid GET/SET or rows/cols values |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                             |

#### <a name="cusshauthgetchallenge"></a> SSH_AUTH_GET_CHALLENGE

**This command is not supported by this implementation. It returns error code 1 (Not implemented).**

#### <a name="cusshauthrespond"></a> SSH_AUTH_RESPOND

**This command is not supported by this implementation. It returns error code 1 (Not implemented).**

#### <a name="cusshaddknownhost"></a> SSH_ADD_KNOWN_HOST

This command accepts the remote server's host key that was found unknown during a prior SSH_OPEN call with flag bit 4 set, persists the host key to the known hosts list, and resumes the connection (authentication, channel open, and subsystem setup).

*Input Parameters:*

| Position | Function          | Value                                                       |
|:--------:| ----------------- | ----------------------------------------------------------- |
| 0        | Connection Number | 1 byte value (returned by SSH_OPEN when error 132 was produced) |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 8B                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure:*

| Position | Function      | Value                                                                                                                                                                 |
|:--------:| ------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 8B                                                                                                                                                                    |
| 1        | Error Code    | 0 - Ok<br/>1 - Not implemented<br/>3 - Host key could not be persisted<br/>4 - Invalid parameters<br/>9 - No free connections<br/>11 - Connection number is not open or is not in HostUnknown state<br/>128 - Invalid key format<br/>129 - Authentication failed<br/>130 - PTY request error |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0000                                                                                            |

#### <a name="cusshkeygen"></a> SSH_KEY_GEN

This command generates a new ECDSA P-256 key pair and stores it persistently on the device.

*Input Parameters:* none

*Command Structure:*

| Position | Function          | Value |
|:--------:| ----------------- | ----- |
| 0        | CMD_BYTE          | 8C    |
| 1 - 2    | INPUT_PARAMS_SIZE | 0x0000 |

*Response Structure:*

| Position | Function      | Value                                                                                                                |
|:--------:| ------------- | -------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 8C                                                                                                                   |
| 1        | Error Code    | 0 - Ok<br/>1 - Not implemented<br/>127 - Not enough memory to generate key pair                                      |

#### <a name="cusshkeyexport"></a> SSH_KEY_EXPORT

This command exports the current key pair (or a selected portion). The private key is exported exactly as stored (PEM format). The public key is exported in OpenSSH Base64 format. Because the key data may exceed the maximum data per call, the export is chunked — call repeatedly until the last block flag (H bit 0) is 1.

*Input Parameters:*

| Position | Function                | Value                                                                                 |
|:--------:| ----------------------- | ------------------------------------------------------------------------------------- |
| 0        | B (what to export)      | 0 = Private key only<br/>1 = Public key only<br/>2 = Both (private + null + public)   |
| 1 - 2    | HL (max data per chunk) | 16 bits value (LSB MSB). Clamped to device maximum (2048).                            |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 8D                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB)                                             |
| 3 - 5    | INPUT_PARAMS      | B (1 byte) + HL (2 bytes LSB MSB)                                   |

*Response Structure (error = 0):*

| Position | Function                      | Value                                                              |
|:--------:| ----------------------------- | ------------------------------------------------------------------ |
| 0        | CMD_BYTE                      | 8D                                                                 |
| 1        | Error Code                    | 0 - Ok<br/>4 - Invalid parameters<br/>127 - Not enough memory<br/>133 - No key pair loaded |
| 2 - 3    | Response Size                 | 16 bits value (MSB LSB)                                            |
| 4 - 5    | BC (bytes written this chunk) | 16 bits value (LSB MSB)                                            |
| 6        | H flags                       | bit 0: 1 = last block, export complete                             |
| 7 - X    | Key data                      | Chunk of key data                                                  |

For B=2 (both), the data consists of: private key PEM text, a null byte separator, then public key OpenSSH Base64 text, null terminated.

#### <a name="cusshkeyimport"></a> SSH_KEY_IMPORT

This command imports a private key file into the device. The implementation validates the private key, extracts the public key from it, and stores both persistently.

Since the private key file may exceed the maximum data per call, it is sent in one or more chunks. When the last block flag (C bit 0) is 0, the implementation accumulates the data and waits for the next chunk. When C bit 0 is 1, the implementation finalizes the import: it validates the complete private key and stores the key pair, replacing any previously stored key.

The input data is the raw content of a private key file in a format supported by the implementation, for example PEM format (such as "BEGIN EC PRIVATE KEY", "BEGIN RSA PRIVATE KEY", or "BEGIN OPENSSH PRIVATE KEY"). It is up to each implementation to document what key types, formats, and sizes it accepts.

*Input Parameters:*

| Position | Function                      | Value                                                                                 |
|:--------:| ----------------------------- | ------------------------------------------------------------------------------------- |
| 0        | C flags                       | bit 0: 1 = last block (final chunk)<br/>bits 1-7: reserved, must be zero             |
| 1 - 2    | HL (data length of this chunk)| 16 bits value (LSB MSB). Clamped to device maximum (2048).                            |
| 3 - X    | Private key file data         | Content of a private key file in a supported format (e.g. PEM text).                  |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 8E                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB)                                             |
| 3 - X    | INPUT_PARAMS      | C flags (1 byte) + HL data length (2 bytes LSB MSB) + private key data |

*Response Structure:*

| Position | Function      | Value                                                                                                                |
|:--------:| ------------- | -------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 8E                                                                                                                   |
| 1        | Error Code    | 0 - Ok<br/>1 - Not implemented<br/>4 - Invalid parameters<br/>13 - Insufficient buffer to accumulate key data<br/>134 - Key data is invalid, corrupt, or in an unsupported format |
| 2 - 3    | Response Size | 16 bits value (MSB LSB): always 0x0000                                                                               |

#### <a name="cusshkeyinfo"></a> SSH_KEY_INFO

This command returns information about the currently stored key pair, and optionally the public key fingerprint. The fingerprint is an unpadded Base64 encoded SHA-256 hash of the public key (identical format to the host key fingerprint returned by SSH_OPEN with flag bit 4 set).

*Input Parameters:*

| Position | Function           | Value                                                                                 |
|:--------:| ------------------ | ------------------------------------------------------------------------------------- |
| 0        | Flags              | bit 0: 1 = include fingerprint string in response (caller provided buffer for it)     |
|          |                    | bits 1-7: reserved, must be zero                                                      |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 8F                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB)                                             |
| 3        | INPUT_PARAMS      | Flags byte                                                          |

*Response Structure (error = 0, query only):*

| Position | Function      | Value                                                                                                                |
|:--------:| ------------- | -------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 8F                                                                                                                   |
| 1        | Error Code    | 0 - Ok                                                                                                               |
| 2 - 3    | Response Size | 0x0001                                                                                                               |
| 4        | B flags       | bit 0: 1 = key pair is currently stored                                                                              |

*Response Structure (error = 0, with fingerprint):*

| Position | Function      | Value                                                                                                                |
|:--------:| ------------- | -------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 8F                                                                                                                   |
| 1        | Error Code    | 0 - Ok                                                                                                               |
| 2 - 3    | Response Size | variable                                                                                                             |
| 4        | B flags       | bit 0: 1 = key pair is currently stored                                                                              |
| 5 - X    | Fingerprint   | Unpadded Base64 SHA-256 public key fingerprint, null-terminated string                                                |

#### <a name="cusshscpopen"></a> SSH_SCP_OPEN

Opens one remote file for legacy SCP transfer (`scp -t <path>` for send, `scp -f <path>` for receive) over an SSH connection opened with subsystem 2 (SCP). Only one file can be open per connection at a time. The path is passed unchanged to the remote host's SCP command and must be a zero-terminated string; its syntax is host-specific (for example `/home/user/file` on Unix-like systems or `C:/Temp/file` on Windows). Wildcard expansion, recursive transfers, directory listing, attribute queries, seek and resume are not supported.

The implementation quotes the path for the remote shell automatically: simple paths are passed unquoted, paths with spaces or harmless punctuation are wrapped in double quotes, and paths containing other shell metacharacters or control characters fall back to POSIX single-quote escaping. This covers normal Linux, macOS, Windows `cmd.exe` and PowerShell paths without configuration; `cmd.exe` still treats single quotes literally for paths that require the POSIX quoting fallback. On send, the basename sent in the SCP C record is taken after the last `/` or `\`, so both Unix-style and Windows backslash paths work.

*Input Parameters:*

| Position | Function            | Value                                                                 |
|:--------:| ------------------- | --------------------------------------------------------------------- |
| 0        | Connection Number   | 1 byte value                                                          |
| 1        | Transfer Flags      | bit 0: 0 = send local file to remote host, 1 = receive remote file<br/>bits 1-7: reserved, must be zero |
| 2 - 9    | File Size           | 64-bit unsigned value, least significant byte first. Send: exact number of bytes the client will write. Receive: ignored (use 0). |
| 10 - 11  | Unix Permission Mode| 16-bit value, least significant byte first. Send: requested remote file mode; 0 selects the implementation default (0644). Receive: ignored (use 0). |
| 12 - X   | Remote Path         | Zero-terminated string. Text before the NUL is passed to the remote SCP command. |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 90                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure (error = 0):*

| Position | Function        | Value                                                                                  |
|:--------:| --------------- | -------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE        | 90                                                                                     |
| 1        | Error Code      | 0 - Ok                                                                                 |
| 2 - 3    | Response Size   | 16 bits value (MSB LSB): always 0x000A (10 bytes)                                      |
| 4 - 11   | File Size       | 64-bit unsigned value, least significant byte first. Receive: size reported by remote host. Send: echoes the declared size. |
| 12 - 13  | Unix Permission Mode | 16-bit value, least significant byte first. Receive: mode reported by remote host. Send: mode used for the transfer. |

*Response Structure (error != 0):*

| Position | Function      | Value                                                                                 |
|:--------:| ------------- | ------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 90                                                                                    |
| 1        | Error Code    | 1 - SCP subsystem not implemented<br/>4 - Invalid parameters: reserved flags, empty path, missing parameter block<br/>11 - Connection number is not open or is not an SSH connection<br/>12 - Connection is not in the Connected state, not an SCP connection, or an SCP file is already open<br/>127 - Not enough memory to open the file transfer<br/>136 - Remote file not found (receive)<br/>137 - Remote access denied<br/>138 - Remote SCP operation failed |
| 2 - 3    | Response Size | 16 bits value (MSB LSB): always 0x0000                                               |

For a send operation the remote file is not written until the connection is closed with `SSH_SCP_CLOSE`; the client must write exactly the declared file size with `SSH_SCP_WRITE`. For a receive operation the file size and mode reported by the remote host are returned in this response.

#### <a name="cusshscpread"></a> SSH_SCP_READ

Reads the next chunk of the receive file opened with `SSH_SCP_OPEN`. Invalid unless a receive file is open on the connection. The implementation uses the lower of the requested maximum size and 2048 bytes (the maximum data per call returned by `SSH_GET_CAPAB`). A call may return fewer bytes than requested.

*Input Parameters:*

| Position | Function                      | Value                   |
|:--------:| ----------------------------- | ----------------------- |
| 0        | Connection Number             | 1 byte value            |
| 1 - 2    | Maximum data size to retrieve | 16 bits value (LSB MSB) |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 91                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure (error = 0):*

| Position | Function      | Value                                                                                          |
|:--------:| ------------- | ---------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 91                                                                                             |
| 1        | Error Code    | 0 - Ok                                                                                         |
| 2 - 3    | Response Size | Number of bytes read (BC), 16 bits value (MSB LSB). Size 0 means end of file has been reached. |
| 4 - X    | Received Data | Data retrieved (present when response size > 0)                                                |

*Response Structure (error != 0):*

| Position | Function      | Value                                                                                 |
|:--------:| ------------- | ------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 91                                                                                    |
| 1        | Error Code    | 1 - SCP subsystem not implemented<br/>3 - No data available yet (client may retry)<br/>4 - Invalid parameters: missing input<br/>11 - Connection number is not open or is not an SSH connection<br/>12 - Connection is not in the Connected state, no SCP file is open, or the open file is a send file<br/>138 - Remote file transfer or SCP protocol failed |
| 2 - 3    | Response Size | 16 bits value (MSB LSB): always 0x0000                                               |

#### <a name="cusshscpwrite"></a> SSH_SCP_WRITE

Writes data sequentially to the send file opened with `SSH_SCP_OPEN`. Invalid unless a send file is open on the connection. The implementation uses the lower of the supplied data length and 2048 bytes (the maximum data per call returned by `SSH_GET_CAPAB`). The call may accept fewer bytes than supplied; the response reports how many bytes were written (BC), and the client advances the source buffer by BC and retries the remainder. The total written must not exceed the file size declared in `SSH_SCP_OPEN`; a write that would exceed it returns error 15 and writes no data. A write with zero data length returns error 0 and BC = 0.

*Input Parameters:*

| Position | Function          | Value                                  |
|:--------:| ----------------- | -------------------------------------- |
| 0        | Connection Number | 1 byte value                           |
| 1 - X    | Data to be written | (X) bytes of data; length is the number of bytes to write |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 92                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3 - X    | INPUT_PARAMS      | Input parameters                                                    |

*Response Structure (error = 0):*

| Position | Function      | Value                                                                  |
|:--------:| ------------- | ---------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 92                                                                     |
| 1        | Error Code    | 0 - Ok                                                                 |
| 2 - 3    | Response Size | 16 bits value (MSB LSB): always 0x0002 (2 bytes)                       |
| 4 - 5    | Bytes Written | BC, 16 bits value (LSB MSB)                                            |

*Response Structure (error != 0):*

| Position | Function      | Value                                                                                 |
|:--------:| ------------- | ------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 92                                                                                    |
| 1        | Error Code    | 1 - SCP subsystem not implemented<br/>3 - No data accepted yet (client may retry)<br/>4 - Invalid parameters: missing input<br/>11 - Connection number is not open or is not an SSH connection<br/>12 - Connection is not in the Connected state, no SCP file is open, or the open file is a receive file<br/>13 - Buffer cannot accept data now (client may retry)<br/>15 - Write would exceed the declared file size<br/>138 - Remote file transfer or SCP protocol failed |
| 2 - 3    | Response Size | 16 bits value (MSB LSB): always 0x0000                                               |

#### <a name="cusshscpclose"></a> SSH_SCP_CLOSE

Finishes the current SCP file transfer and releases the file state. Invalid unless a file is open on the connection. For a send operation the client must have written exactly the declared number of bytes; if fewer were written the transfer is aborted and error 138 is returned. For a receive operation, closing before all declared bytes have been read aborts the transfer and returns error 138.

Whether this command succeeds or fails, no SCP file remains open on the connection. The SSH connection stays open in the Connected state and can be used for another `SSH_SCP_OPEN` or closed with `SSH_CLOSE`.

*Input Parameters:*

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | Connection Number | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 93                                                                  |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3        | INPUT_PARAMS      | Connection number                                                   |

*Response Structure:*

| Position | Function      | Value                                                                                 |
|:--------:| ------------- | ------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 93                                                                                    |
| 1        | Error Code    | 0 - Ok: transfer completed and file closed<br/>1 - SCP subsystem not implemented<br/>4 - Invalid parameters: missing input<br/>11 - Connection number is not open or is not an SSH connection<br/>12 - No SCP file is open on the connection<br/>138 - Transfer was incomplete or the remote SCP operation failed |
| 2 - 3    | Response Size | 16 bits value (MSB LSB): always 0x0000                                               |

### <a name="uvendorcommands"></a> Vendor Commands

#### <a name="cuudpstatex"></a> UDP_STATEX

This is a vendor private command, not part of the TCP-IP UNAPI specification. It performs
a non destructive peek of the oldest pending datagram of a UDP connection: no datagram is
consumed, reordered or altered, and the next TCPIP_UDP_RCV will return exactly the datagram
described here. It can be polled as often as desired.

*Input Parameters:*

| Position | Function          | Value        |
|:--------:| ----------------- | ------------ |
| 0        | Connection Number | 1 byte value |

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 210                                                                 |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB) indicating the size of the input parameters |
| 3        | INPUT_PARAMS      | Connection Number                                                   |

*Response Structure:*

| Position | Function      | Value                                                                                                                                   |
|:--------:| ------------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 210                                                                                                                                     |
| 1        | Error Code    | 0 - Ok<br/>4 - Invalid parameters: not enough input data<br/>11 - Connection number is not open or is not a UDP connection               |
| 2 - 3    | Response Size | 16 bits value (MSB LSB) indicating the size of the response: always 0x0009                                                               |
|          |               | This part of response only exists if error code is 0                                                                                     |
| 4        | Datagram Count| 0 - No datagram pending<br/>1 - At least one datagram pending. The exact number of queued datagrams is not exposed by the ESP32 network stack, so 1 means "data available" |
| 5 - 6    | Oldest Datagram Size | 16 bits value (LSB MSB) indicating the size of the oldest pending datagram, data bytes only                          |
| 7 - 10   | Sender IP Address | IP Address (same byte order as TCPIP_UDP_RCV)                                                                                        |
| 11 - 12  | Sender Port   | 16 bits value (LSB MSB)                                                                                                                  |

When the datagram count is 0, the size and sender are returned as zero.

#### <a name="cutelemetry"></a> TELEMETRY (ESP32 only, build-time optional)

This is a vendor private command for diagnostic use. It returns a fixed-size snapshot
of heap allocator counters, connection-pool state and runtime flags. The command and
its implementation are compiled only when `ENABLE_TELEMETRY` is defined in
`UNAPIESP.h`; comment that define out to build without it.

*Input Parameters:* none

*Command Structure:*

| Position | Function          | Value                                                               |
|:--------:| ----------------- | ------------------------------------------------------------------- |
| 0        | CMD_BYTE          | 211                                                                 |
| 1 - 2    | INPUT_PARAMS_SIZE | 16 bits value (MSB LSB), must be 0x0000                             |

*Response Structure:*

| Position | Function      | Value                                                                                                       |
|:--------:| ------------- | ----------------------------------------------------------------------------------------------------------- |
| 0        | CMD_BYTE      | 211                                                                                                         |
| 1        | Error Code    | 0 - Ok<br/>4 - Invalid parameters (input size not zero)                                                     |
| 2 - 3    | Response Size | 16 bits value (MSB LSB), always 0x003C (60 bytes) when error code is 0                                     |
| 4 - 63   | Payload       | 60-byte payload described below                                                                             |

All multi-byte payload fields are little-endian.

| Payload offset | Size | Field                                                                                                  |
|---------------:|-----:|--------------------------------------------------------------------------------------------------------|
| 0              | 1    | Schema version, currently 1                                                                            |
| 1              | 1    | Flags: bit0 CA cache loaded, bit1 CA cache is bundle, bit2 `http_connected`, bit3 `bHTTPTransfer`, bit4 Wi-Fi on, bit5 SNTP OK, bits6-7 reserved |
| 2              | 1    | `WiFi.status()` value                                                                                   |
| 3              | 1    | `esp_reset_reason()` value                                                                              |
| 4              | 4    | Uptime in milliseconds                                                                                  |
| 8              | 4    | Total free heap, `MALLOC_CAP_8BIT`                                                                      |
| 12             | 4    | Largest free heap block, `MALLOC_CAP_8BIT`                                                              |
| 16             | 4    | Lifetime minimum free heap reported by `heap_caps_get_info`                                             |
| 20             | 4    | Total allocated bytes reported by `heap_caps_get_info`                                                  |
| 24             | 4    | Allocated block count                                                                                   |
| 28             | 4    | Free block count                                                                                        |
| 32             | 4    | Total block count                                                                                       |
| 36             | 4    | Resident CA cache size in bytes, 0 when not loaded                                                      |
| 40             | 4    | Loop-task stack high-water mark in bytes (`uxTaskGetStackHighWaterMark`)                                |
| 44 - 47        | 4    | Connection state bytes for slots 1-4 (`btConnections`)                                                  |
| 48 - 51        | 4    | Slot flags for slots 1-4: bit0 non-closed, bit1 client object, bit2 server object, bit3 SSH session, bit4 SSH channel, bit5 SSH pending approval, bit6 SSH pending hash, bit7 transient |
| 52             | 4    | Total free heap, `MALLOC_CAP_DMA`                                                                       |
| 56             | 4    | Largest free block, `MALLOC_CAP_DMA`                                                                    |

