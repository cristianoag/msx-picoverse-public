# Network for MSX games (Yamanooto, PicoVerse 2350)

A game can use the WiFi module of the cartridge through two I/O ports. There is no BIOS and no UNAPI for it to look for: the Pico does the work, and the MSX only moves bytes. It offers

- **UDP** with one peer, in the local network or outside;
- **IRC, with SSL**: the Pico joins a channel, answers `PING` and reconnects, and the MSX only sees messages.

The WiFi network and password must already be set in the module, which needs the ESP8266 UNAPI firmware. The module is only used after a game sends the command 1, so other games do not touch it.

Code: `net_ports.h` (ports and queues, core 0), `net_wifi.h` (WiFi module, core 1) and `net_irc.h` (IRC, core 1), in `pico/yamanooto`. They never wait, and work in short steps between audio samples.

Complete example: [Net Tic-Tac-Toe](https://github.com/djogopatrao/MSXgl/tree/main/projects/nettac).

## Ports

| Port | Read | Write |
|---|---|---|
| `5Ch` | status | command |
| `5Dh` | received data | data to send |

The first byte of the `offset` field in the config record (the one after the ROM size) changes the first port, which must be even. 0, which the tool writes, is `5Ch`; `FFh` turns the ports off.

| Status bit | Meaning |
|---|---|
| 0 | there is a byte to read |
| 1 | one more byte fits in the packet to send |
| 2 | connected to a peer, or IRC ready |
| 3 | WiFi ready, with an IP address |
| 4 | there was an error (reading clears it) |
| 5 | command in progress |

| Command | Effect |
|---|---|
| 1 | identify: answers `P`, `V`, `N` and the version of the interface (2) |
| 2 | drop the packets in both directions |
| 3 | diagnostic: 1 byte, bit 0 = /BUSDIR works |
| 4 | connect; before it, write 8 bytes: IP (4), port of the peer (2) and local port (2), low byte first. IP 255.255.255.255 looks in the local network and keeps whoever answers |
| 5 | send what was written to `5Dh`, as a packet of 1 to 255 bytes |
| 6 | disconnect; also leaves IRC |
| 7 | local echo, without a network (test) |
| 8 | measures: 17 bytes, see `net_measures()` |
| 9 | clock in microseconds: 4 bytes |
| 11 | version of the network code: 2 bytes |
| 12 | join an IRC channel |
| 13 | state of IRC |

After the commands 2, 4, 6, 7 and 12, wait until bit 5 is 0. Each received packet comes with its length in the first byte. UDP can lose packets: the game has to accept that.

The Pico does not restart with the MSX: a game should send the command 6 when it starts, and wait for bit 5.

## IRC

There is one connection at a time: IRC or UDP.

**Join.** Write up to 255 bytes and send the command 12:

- options: 1 = SSL; 3 = SSL that refuses an invalid certificate; 0 = not encrypted;
- port, 2 bytes, low byte first (6697 with SSL in most servers);
- server (up to 63 characters), nick (up to 16) and channel (up to 50), with a 0 byte between them.

It is only unencrypted if the game asks: an SSL failure never falls back to an open connection.

**State.** The command 13 answers 21 bytes: state, reason of the last failure, detail (2) and the nick in use, filled with 0.

| State | | Reason | |
|---|---|---|---|
| 0 | off | 1 | server name not found |
| 1 | connecting | 2 | no connection |
| 2 | joining the channel | 3 | SSL error, or certificate of an unknown authority |
| 3 | ready | 4 | certificate invalid, or of another server |
| 4 | dropped; tries again in 5 to 60 s | 5 | the connection dropped |
| 5 | gave up | 6 | no answer from the server in 60 s |
| | | 7 | refused by the server; the detail tells why (477: needs an account) |
| | | 8, 9, 10 | kicked; module failure; invalid parameter |

**Talk.** A packet with target, 0 byte and text. An empty target is the channel. IRC does not tell if the other side got it.

**Listen.** The first byte of the packet is the type; the texts come next, with a 0 between them. What passes 255 bytes is cut.

| Type | Texts |
|---|---|
| `M` | who spoke, target (the channel or your nick), message |
| `E`, `S` | who joined the channel; who left it |
| `Q` | who left the server, reason |
| `N` | old nick, new nick |
| `X` | target of a message that does not exist |

The first time, a nick in use is changed to a similar one: read the state. After a drop the Pico insists on the same nick, which the server can hold for some minutes.

SSL only protects the way to the server, and other users can see the internet address of whoever joins.
