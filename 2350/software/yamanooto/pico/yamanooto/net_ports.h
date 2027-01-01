// net_ports.h - network interface of the Yamanooto: two I/O ports for the MSX.
//
// Core 0 serves the ports; core 1 runs the WiFi module (net_wifi.h). Between them
// there are two lock-free queues of packets, with one producer and one consumer
// each: a length byte (1 to 255) and the data.
//
// base + 0  read: status           write: command
// base + 1  read: received byte    write: byte to send
//
// To send: write the data and the command SEND. To receive: with HAS_BYTE = 1, read
// the length and then all the data, with no need to look at the status again.
//
// This file does not use the SDK, so that it can be tested on a PC.

#ifndef NET_PORTS_H
#define NET_PORTS_H

#include <stdbool.h>
#include <stdint.h>

#ifndef NET_IN_RAM
#define NET_IN_RAM(name) name
#endif
#ifndef NET_BARRIER
#define NET_BARRIER() __sync_synchronize()
#endif
#ifndef NET_NOW
#error "Define NET_NOW(): 32-bit clock in microseconds"
#endif

#define NET_DEFAULT_PORT     0x5Cu
#define NET_VERSION          2u     // version of the interface seen by the MSX

// Status
#define NET_HAS_BYTE         0x01u  // there is a packet or an answer to read
#define NET_HAS_ROOM         0x02u  // one more byte fits in the packet to send
#define NET_PEER             0x04u  // connected: packets are being sent
#define NET_WIFI             0x08u  // WiFi ready, with an IP address
#define NET_ERROR            0x10u  // something was lost or a command was invalid; reading clears it
#define NET_BUSY             0x20u  // command in progress: wait
// bits 6 and 7: always 0

// Commands. After CLEAR, CONNECT, DISCONNECT and ECHO, wait for BUSY = 0.
#define NET_CMD_IDENTIFY     0x01u  // answer: 'P' 'V' 'N' version
#define NET_CMD_CLEAR        0x02u  // drops the packets in both directions
#define NET_CMD_DIAGNOSTIC   0x03u  // answer: 1 byte, NET_DIAG_*
#define NET_CMD_CONNECT      0x04u  // before it, write 8 bytes of data: IP (4),
                                    // port of the peer (2) and local port (2), low
                                    // byte first. IP 255.255.255.255: looks in the
                                    // local network and keeps whoever answers
#define NET_CMD_SEND         0x05u  // sends what was written as data
#define NET_CMD_DISCONNECT   0x06u
#define NET_CMD_ECHO         0x07u  // gives the packets back without a network (test)
#define NET_CMD_MEASURES     0x08u  // answer: see net_measures()
#define NET_CMD_CLOCK        0x09u  // answer: microseconds, 4 bytes

#define NET_CMD_FIRMWARE     0x0Bu  // answer: version of the network code, 2 bytes
#define NET_CMD_IRC          0x0Cu  // joins an IRC channel; before it, write as
                                    // data: options (1), port (2, low byte first)
                                    // and server, nick and channel, with a 0
                                    // between them. DISCONNECT leaves
#define NET_CMD_IRC_STATUS   0x0Du  // answer: 21 bytes, see net_irc_status();
                                    // firmware without IRC: 255

// IRC options
#define NET_IRC_SSL          0x01u
#define NET_IRC_VERIFY       0x02u  // refuses an invalid certificate; needs SSL

// IRC state. The bit NET_PEER of the general status is the same as READY.
enum { NET_IRC_OFF, NET_IRC_CONNECTING, NET_IRC_JOINING, NET_IRC_READY,
       NET_IRC_RETRYING,            // dropped or failed: tries again by itself
       NET_IRC_ERROR };             // gave up

// Reason of the last failure. "detail" has more.
enum { NET_IRC_R_NONE, NET_IRC_R_DNS, NET_IRC_R_CONNECTION, NET_IRC_R_SSL,
       NET_IRC_R_CERTIFICATE, NET_IRC_R_DROPPED, NET_IRC_R_NO_ANSWER,
       NET_IRC_R_REFUSED,           // detail: reply of the server, such as 477
       NET_IRC_R_KICKED, NET_IRC_R_MODULE, NET_IRC_R_PARAMETER };

// First byte of the packets received in IRC mode; then texts with a 0 between them
#define NET_IRC_MESSAGE      'M'    // from whom, to whom, text
#define NET_IRC_JOINED       'E'    // who joined the channel
#define NET_IRC_LEFT         'S'    // who left the channel
#define NET_IRC_QUIT         'Q'    // who left the server, reason
#define NET_IRC_NICK         'N'    // old nick, new nick
#define NET_IRC_ABSENT       'X'    // target of a message that does not exist

// Version of the network code
#define NET_FIRMWARE_MAJOR   1u
#define NET_FIRMWARE_MINOR   2u

#define NET_DIAG_BUSDIR      0x01u  // the PIO0 -> PIO2 signal for /BUSDIR works

#define NET_QUEUE            1024u  // power of 2
#define NET_PACKET_MAX       255u
#define NET_PER_STEP         32u    // bytes moved in each step of core 1

enum { NET_MODE_IDLE, NET_MODE_ECHO, NET_MODE_UDP, NET_MODE_IRC };

typedef struct {
    uint8_t data[NET_QUEUE];
    volatile uint32_t head;      // only the producer writes it
    volatile uint32_t tail;        // only the consumer writes it
} net_queue_t;

typedef struct {
    net_queue_t tx_queue;              // core 0 -> core 1
    net_queue_t rx_queue;           // core 1 -> core 0
    volatile uint32_t clear;       // 0 idle, 1 requested, 2 done by core 1

    // Only for core 0
    uint32_t draft;              // bytes of the packet not sent yet
    uint32_t losses_seen;
    uint8_t answer[24];           // answer of a command, read before the queue
    uint8_t answer_n, answer_i;
    uint8_t diagnostic;
    bool bad_draft;
    bool error;

    // Request of core 0, valid while clear == 1
    bool new_mode;
    uint8_t asked_mode;
    uint8_t asked_peer[8];
    uint8_t irc_param_n;            // the bytes are in the draft, in the send queue

    // From core 1, read by core 0
    volatile bool active;            // the MSX used the network (this one, from core 0)
    volatile bool wifi_ready, peer_ready;
    volatile uint8_t wifi_state;   // answer of the module; 5 = has an IP address
    volatile uint8_t peer_ip[4];
    volatile uint32_t losses;       // received packets that did not fit
    volatile uint32_t module_failures, send_errors;
    volatile uint32_t audio_max_us, audio_overruns;
    volatile uint32_t audio_budget_us;
    volatile bool reset_audio;      // request of core 0
    volatile uint8_t irc_state, irc_reason;
    volatile uint16_t irc_detail;
    volatile uint8_t irc_nick[17];

    // Only for core 1
    uint8_t mode;
    uint8_t peer[8];
    uint32_t echo_i;
    uint8_t irc_param[NET_PACKET_MAX];
} net_t;

static inline uint32_t NET_IN_RAM(net_used)(const net_queue_t *f)
{
    return f->head - f->tail;
}

static inline uint8_t *NET_IN_RAM(net_at)(net_queue_t *f, uint32_t i)
{
    return &f->data[i & (NET_QUEUE - 1u)];
}

// Producer: the bytes of the packet are already at head + 1...; publishes the packet.
static inline void NET_IN_RAM(net_publish)(net_queue_t *f, uint32_t n)
{
    uint32_t e = f->head;
    *net_at(f, e) = (uint8_t)n;
    NET_BARRIER();                // the data before the index
    f->head = e + n + 1u;
}

// ----------------------------------------------------------- core 0 (MSX)
static inline void NET_IN_RAM(net_finish_clear)(net_t *r)
{
    if (r->clear == 2u)
    {
        NET_BARRIER();
        r->rx_queue.tail = r->rx_queue.head;
        NET_BARRIER();
        r->losses_seen = r->losses;
        r->clear = 0u;
    }
}

static inline void NET_IN_RAM(net_request)(net_t *r, bool new_mode, uint8_t mode)
{
    r->new_mode = new_mode;
    r->asked_mode = mode;
    r->draft = 0u;
    r->bad_draft = false;
    r->answer_n = r->answer_i = 0u;
    r->error = false;
    NET_BARRIER();
    r->clear = 1u;
}

static inline void NET_IN_RAM(net_answer16)(net_t *r, uint32_t v)
{
    if (v > 0xFFFFu)
        v = 0xFFFFu;
    r->answer[r->answer_n++] = (uint8_t)v;
    r->answer[r->answer_n++] = (uint8_t)(v >> 8);
}

// 17 bytes: state of the module (1), IP of the peer (4) and, in 2 bytes each: longest
// time and budget of an audio block in us, late blocks, failures of the module,
// received packets lost and send errors. Clears the audio measures.
static inline void NET_IN_RAM(net_measures)(net_t *r)
{
    r->answer[r->answer_n++] = r->wifi_state;
    for (int i = 0; i < 4; ++i)
        r->answer[r->answer_n++] = r->peer_ip[i];
    net_answer16(r, r->audio_max_us);
    net_answer16(r, r->audio_budget_us);
    net_answer16(r, r->audio_overruns);
    net_answer16(r, r->module_failures);
    net_answer16(r, r->losses);
    net_answer16(r, r->send_errors);
    r->reset_audio = true;
}

// 21 bytes: state, reason, detail (2) and the nick in use, filled with 0.
static inline void NET_IN_RAM(net_irc_status)(net_t *r)
{
    r->answer[r->answer_n++] = r->irc_state;
    NET_BARRIER();
    r->answer[r->answer_n++] = r->irc_reason;
    net_answer16(r, r->irc_detail);
    for (uint32_t i = 0; i < 17u; ++i)
        r->answer[r->answer_n++] = r->irc_nick[i];
}

static inline void NET_IN_RAM(net_command)(net_t *r, uint8_t v)
{
    uint32_t n = r->draft;
    switch (v)
    {
    case NET_CMD_SEND:
        if (n == 0u || r->bad_draft)
            r->error = true;
        else
            net_publish(&r->tx_queue, n);
        r->draft = 0u;
        r->bad_draft = false;
        return;
    case NET_CMD_CONNECT:
        if (n != 8u || r->bad_draft)
        {
            r->draft = 0u;
            r->bad_draft = false;
            r->error = true;
            return;
        }
        for (uint32_t i = 0; i < 8u; ++i)
            r->asked_peer[i] = *net_at(&r->tx_queue, r->tx_queue.head + 1u + i);
        r->active = true;
        net_request(r, true, NET_MODE_UDP);
        return;
    case NET_CMD_IRC:
        if (n == 0u || r->bad_draft)
        {
            r->draft = 0u;
            r->bad_draft = false;
            r->error = true;
            return;
        }
        r->irc_param_n = (uint8_t)n;
        r->active = true;
        net_request(r, true, NET_MODE_IRC);
        return;
    case NET_CMD_DISCONNECT:
        net_request(r, true, NET_MODE_IDLE);
        return;
    case NET_CMD_ECHO:
        net_request(r, true, NET_MODE_ECHO);
        return;
    case NET_CMD_CLEAR:
        net_request(r, false, 0u);
        return;
    default:
        break;
    }

    // Commands with an answer
    r->answer_n = r->answer_i = 0u;
    if (v == NET_CMD_IDENTIFY)
    {
        r->answer[0] = 'P';
        r->answer[1] = 'V';
        r->answer[2] = 'N';
        r->answer[3] = NET_VERSION;
        r->answer_n = 4u;
        r->active = true;            // the WiFi module is only used from here on
    }
    else if (v == NET_CMD_DIAGNOSTIC)
    {
        r->answer[0] = r->diagnostic;
        r->answer_n = 1u;
    }
    else if (v == NET_CMD_FIRMWARE)
    {
        r->answer[0] = NET_FIRMWARE_MAJOR;
        r->answer[1] = NET_FIRMWARE_MINOR;
        r->answer_n = 2u;
    }
    else if (v == NET_CMD_MEASURES)
        net_measures(r);
    else if (v == NET_CMD_IRC_STATUS)
        net_irc_status(r);
    else if (v == NET_CMD_CLOCK)
    {
        uint32_t t = NET_NOW();
        net_answer16(r, t & 0xFFFFu);
        net_answer16(r, t >> 16);
    }
    else
        r->error = true;
}

static inline void NET_IN_RAM(net_write)(net_t *r, bool is_data, uint8_t v)
{
    net_finish_clear(r);
    if (r->clear != 0u)
        r->error = true;             // the MSX did not wait for BUSY = 0
    else if (!is_data)
        net_command(r, v);
    else if (r->draft < NET_PACKET_MAX &&
             net_used(&r->tx_queue) + r->draft + 2u <= NET_QUEUE)
    {
        *net_at(&r->tx_queue, r->tx_queue.head + 1u + r->draft) = v;
        ++r->draft;
    }
    else
    {
        r->bad_draft = true;    // did not fit: the whole packet is dropped
        r->error = true;
    }
}

static inline uint8_t NET_IN_RAM(net_read)(net_t *r, bool is_data)
{
    net_finish_clear(r);
    if (is_data)
    {
        if (r->answer_i < r->answer_n)
            return r->answer[r->answer_i++];
        uint32_t s = r->rx_queue.tail;
        if (r->clear == 0u && s != r->rx_queue.head)
        {
            NET_BARRIER();
            uint8_t b = *net_at(&r->rx_queue, s);
            NET_BARRIER();        // frees the place only after reading it
            r->rx_queue.tail = s + 1u;
            return b;
        }
        r->error = true;             // read with no byte available
        return 0xFFu;
    }

    uint8_t e = 0u;
    if (r->wifi_ready)
        e |= NET_WIFI;
    if (r->answer_i < r->answer_n)
        e |= NET_HAS_BYTE;
    if (r->clear != 0u)
        e |= NET_BUSY;
    else
    {
        uint32_t p = r->losses;
        if (p != r->losses_seen)
        {
            r->losses_seen = p;
            r->error = true;
        }
        if (net_used(&r->rx_queue) != 0u)
            e |= NET_HAS_BYTE;
        if (r->draft < NET_PACKET_MAX &&
            net_used(&r->tx_queue) + r->draft + 2u <= NET_QUEUE)
            e |= NET_HAS_ROOM;
        if (r->peer_ready)
            e |= NET_PEER;
    }
    if (r->error)
    {
        e |= NET_ERROR;
        r->error = false;
    }
    return e;
}

// -------------------------------------------------------- core 1 (service)
// Serves CLEAR and changes of mode. Returns false if there is nothing else to do now;
// *changed tells that what was in progress must be dropped.
static inline bool NET_IN_RAM(net_service_requests)(net_t *r, bool *changed)
{
    *changed = false;
    if (r->clear == 1u)
    {
        NET_BARRIER();
        if (r->new_mode)
        {
            r->mode = r->asked_mode;
            for (int i = 0; i < 8; ++i)
                r->peer[i] = r->asked_peer[i];
            for (int i = 0; i < 4; ++i)
                r->peer_ip[i] = r->mode == NET_MODE_UDP ? r->peer[i] : 0u;
            r->peer_ready = r->mode == NET_MODE_ECHO;
            r->irc_state = NET_IRC_OFF;
            if (r->mode == NET_MODE_IRC)
                for (uint32_t i = 0; i < r->irc_param_n; ++i)
                    r->irc_param[i] = *net_at(&r->tx_queue, r->tx_queue.head + 1u + i);
        }
        r->tx_queue.tail = r->tx_queue.head;
        r->echo_i = 0u;
        *changed = true;
        NET_BARRIER();
        r->clear = 2u;
    }
    return r->clear == 0u;
}

// Local echo, in short steps.
static inline void NET_IN_RAM(net_service_echo)(net_t *r)
{
    uint32_t s = r->tx_queue.tail;
    if (s == r->tx_queue.head)
        return;
    NET_BARRIER();
    uint32_t n = *net_at(&r->tx_queue, s);
    if (NET_QUEUE - net_used(&r->rx_queue) < n + 1u)
        return;                     // waits for the MSX to read
    uint32_t e = r->rx_queue.head;
    uint32_t i = r->echo_i, end = i + NET_PER_STEP;
    if (end > n)
        end = n;
    for (; i < end; ++i)
        *net_at(&r->rx_queue, e + 1u + i) = *net_at(&r->tx_queue, s + 1u + i);
    r->echo_i = i;
    if (i == n)
    {
        net_publish(&r->rx_queue, n);
        r->tx_queue.tail = s + n + 1u;
        r->echo_i = 0u;
    }
}

#endif // NET_PORTS_H
