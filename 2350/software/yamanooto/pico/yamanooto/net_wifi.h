// net_wifi.h - client of the WiFi module (ESP8266 with UNAPI firmware), on core 1.
//
// A state machine that never waits: wifi_step() is called between audio samples and
// does little each time. The module serves one request at a time and does not tell
// when a packet arrives, so the client asks all the time.
//
// Whoever includes it defines the access to the UART:
// WIFI_HW_SEND(p, n)  starts to transmit n bytes, without waiting
// WIFI_HW_SENDING()   true until the last transmission ends
// WIFI_HW_READ(&b)    takes a received byte; false if there is none

#ifndef NET_WIFI_H
#define NET_WIFI_H

#include "net_ports.h"

#define WIFI_F_STATUS        'g'
#define WIFI_F_OPEN          8u
#define WIFI_F_CLOSE         9u
#define WIFI_F_SEND          11u
#define WIFI_F_RECEIVE       12u

#define WIFI_E_NO_NETWORK    2u     // when sending, it means connection closed
#define WIFI_E_NO_CONNECTION 11u    // when sending, it means no WiFi

#define WIFI_TIMEOUT_US      1000000u// longest wait for an answer
#define WIFI_QUIET_US        300000u // silence needed to synchronise again
#define WIFI_EMPTY_US        500u   // time between questions when there are no packets
#define WIFI_STATUS_US       3000000u// check of the WiFi with the connection open
#define WIFI_RETRY_US        500000u // check of the WiFi and new attempt

enum { WIFI_QUIET, WIFI_IDLE, WIFI_PREPARING, WIFI_WAITING };

#include "net_irc.h"

typedef struct {
    uint8_t phase, function, last;
    bool started;
    bool close;                    // close everything before going on
    bool open;
    bool discard;                 // ignore the result of the request in progress
    uint8_t connection;
    uint8_t header[4], source[6];
    uint32_t received, prep_i, prep_n;
    bool prep_text;                // IRC: already past the target
    uint32_t t_request, t_byte, t_empty, t_status, t_open;
    irc_t irc;
    uint8_t tx[3 + 2 + 8 + NET_PACKET_MAX + 3];       // the longest one is PRIVMSG
} wifi_t;

static inline void NET_IN_RAM(wifi_request)(wifi_t *e, uint8_t function, uint32_t n)
{
    e->tx[0] = function;
    e->tx[1] = (uint8_t)(n >> 8);
    e->tx[2] = (uint8_t)n;
    e->function = e->last = function;
    e->received = 0u;
    e->discard = false;
    e->t_request = NET_NOW();
    e->phase = WIFI_WAITING;
    NET_BARRIER();                // the whole request in RAM before the DMA
    WIFI_HW_SEND(e->tx, function == WIFI_F_STATUS ? 1u : n + 3u);
}

static inline void NET_IN_RAM(wifi_fail)(net_t *r, wifi_t *e)
{
    ++r->module_failures;
    if (e->function == WIFI_F_OPEN || e->function == WIFI_F_CLOSE)
        e->close = true;           // nobody knows if the request was served
    else if (e->function == WIFI_F_SEND)
        ++r->send_errors;
    else if (e->function == WIFI_F_STATUS)
        r->wifi_ready = false;
    else if (e->function != WIFI_F_RECEIVE)
        irc_fail(r, &e->irc, e->function, e->discard);
    e->t_byte = NET_NOW();
    e->phase = WIFI_QUIET;
}

static inline void NET_IN_RAM(wifi_reopen)(net_t *r, wifi_t *e)
{
    e->open = false;
    e->close = true;
    r->peer_ready = false;
}

// Whole packet: checks where it came from and delivers it to the MSX.
static inline void NET_IN_RAM(wifi_deliver)(net_t *r, wifi_t *e, uint32_t n)
{
    if (n <= 6u || e->discard)
        return;
    n -= 6u;
    bool searching = (r->peer[0] & r->peer[1] & r->peer[2] & r->peer[3]) == 0xFFu;
    bool from_peer = true;
    for (int i = 0; i < 6; ++i)
        from_peer = from_peer && e->source[i] == r->peer[i];
    if (!from_peer && !searching)
        return;
    if (n > NET_PACKET_MAX || NET_QUEUE - net_used(&r->rx_queue) < n + 1u)
    {
        ++r->losses;
        return;
    }
    if (searching)
        for (int i = 0; i < 6; ++i)
        {
            r->peer[i] = e->source[i];
            if (i < 4)
                r->peer_ip[i] = e->source[i];
        }
    net_publish(&r->rx_queue, n);
}

static inline void NET_IN_RAM(wifi_complete)(net_t *r, wifi_t *e, uint32_t n)
{
    uint8_t error = e->header[1];
    uint32_t t = NET_NOW();
    e->phase = WIFI_IDLE;
    switch (e->function)
    {
    case WIFI_F_STATUS:
        r->wifi_ready = error == 0u && r->wifi_state == 5u;
        e->t_status = t;
        break;
    case WIFI_F_CLOSE:
        // A new request while closing needs another close.
        if (!e->discard)
            e->close = false;
        e->open = false;
        break;
    case WIFI_F_OPEN:
        e->t_open = t;
        if (!e->discard && error == 0u && n == 1u)
        {
            e->open = true;
            r->peer_ready = true;
            e->t_empty = t - WIFI_EMPTY_US;
        }
        else
            e->close = true;
        break;
    case WIFI_F_SEND:
        if (error == 0u)
            break;
        ++r->send_errors;
        if (error == WIFI_E_NO_CONNECTION)
        {
            r->wifi_ready = false;
            e->t_status = t - WIFI_RETRY_US;
        }
        else if (error == WIFI_E_NO_NETWORK)
            wifi_reopen(r, e);
        break;
    case WIFI_F_RECEIVE:
        if (error == 0u)
            wifi_deliver(r, e, n);
        else
        {
            e->t_empty = t;
            if (error == WIFI_E_NO_CONNECTION && !e->discard)
                wifi_reopen(r, e);
        }
        break;
    default:
        irc_complete(r, &e->irc, e->function, error, n, e->discard);
        break;
    }
}

static inline void NET_IN_RAM(wifi_receive)(net_t *r, wifi_t *e)
{
    uint8_t b;
    for (uint32_t k = 0; k < NET_PER_STEP && WIFI_HW_READ(&b); ++k)
    {
        uint32_t i = e->received++;
        if (i < 4u)
        {
            e->header[i] = b;
            if (i == 0u && b != e->function)
            {
                wifi_fail(r, e);
                return;
            }
        }
        else
        {
            i -= 4u;
            if (e->function == WIFI_F_STATUS && i == 0u)
                r->wifi_state = b;
            else if (e->function == WIFI_F_OPEN && i == 0u)
                e->connection = b;
            else if (e->function == IRC_F_RECEIVE)
            {
                if (i >= 2u && !e->discard)       // 2 bytes of count before them
                    irc_byte(r, &e->irc, b);
            }
            else if (e->function == IRC_F_DNS && i < 4u)
                e->irc.ip[i] = b;
            else if ((e->function == IRC_F_OPEN && i == 0u) || (e->function == IRC_F_STATUS && i == 1u))
                e->irc.value = b;
            else if (e->function == WIFI_F_RECEIVE)
            {
                // The data goes straight to the queue, not published yet.
                if (i < 6u)
                    e->source[i] = b;
                else if (i - 6u < NET_PACKET_MAX &&
                         net_used(&r->rx_queue) + (i - 6u) + 2u <= NET_QUEUE)
                    *net_at(&r->rx_queue, r->rx_queue.head + 1u + (i - 6u)) = b;
            }
        }
        if (e->received >= 4u)
        {
            uint32_t n = ((uint32_t)e->header[2] << 8) | e->header[3];
            if (n > 6u + 256u)
            {
                wifi_fail(r, e);
                return;
            }
            if (e->received == n + 4u)
            {
                wifi_complete(r, e, n);
                return;
            }
        }
    }
    if (NET_NOW() - e->t_request > irc_timeout(e->function))
        wifi_fail(r, e);
}

// Next request of IRC.
static inline void NET_IN_RAM(wifi_decide_irc)(net_t *r, wifi_t *e)
{
    irc_t *i = &e->irc;
    uint8_t *d = &e->tx[3];
    uint32_t t = NET_NOW();
    if (i->phase == IRC_RETRY)
    {
        if (t - i->t_phase < irc_delays[i->attempts] * 1000000u)
            return;
        if (i->attempts < sizeof irc_delays - 1u)
            ++i->attempts;
        i->phase = IRC_RESOLVE;
        irc_set_state(r, NET_IRC_CONNECTING, r->irc_reason, r->irc_detail);
    }
    if (i->phase == IRC_RESOLVE)
    {
        if (r->wifi_ready)
            wifi_request(e, IRC_F_DNS, irc_put(d, 0u, i->server));
        return;
    }
    if (i->phase == IRC_CONNECT)
    {
        for (uint32_t k = 0; k < 4u; ++k)
            d[k] = i->ip[k];
        d[4] = (uint8_t)i->port;
        d[5] = (uint8_t)(i->port >> 8);
        d[6] = d[7] = 0xFFu;        // any local port
        d[8] = d[9] = 0u;
        d[10] = i->ssl ? (i->verify ? 12u : 4u) : 0u;
        uint32_t n = 11u;
        if (i->ssl)
        {
            n = irc_put(d, n, i->server);
            d[n++] = 0u;
        }
        wifi_request(e, IRC_F_OPEN, n);
        return;
    }
    if (i->phase != IRC_ALIVE)
        return;

    bool ready = r->irc_state == NET_IRC_READY;
    if (!ready && t - i->t_phase >= IRC_JOIN_US)
    {
        irc_retry(r, i, NET_IRC_R_NO_ANSWER, 0u);
        return;
    }
    if (t - i->t_heard >= IRC_LOST_US)
    {
        irc_retry(r, i, NET_IRC_R_DROPPED, 0u);
        return;
    }
    if (t - i->t_heard >= IRC_PING_US && !i->asked)
    {
        i->asked = true;
        i->to_send |= IRC_C_PING;
    }
    if (i->t_nick != 0u && !ready && t - i->t_nick >= IRC_NICK_US)
    {
        i->t_nick = 0u;
        i->to_send |= IRC_C_NICK;
    }

    bool can_read = t - i->t_empty >= IRC_EMPTY_US &&
                    NET_QUEUE - net_used(&r->rx_queue) >= IRC_ROOM;
    if (i->to_send)
        wifi_request(e, IRC_F_SEND, irc_build(i, d));
    else if (t - i->t_check >= IRC_CHECK_US)
    {
        d[0] = i->connection;
        wifi_request(e, IRC_F_STATUS, 1u);
    }
    else if (ready && net_used(&r->tx_queue) != 0u && (e->last != IRC_F_SEND || !can_read))
    {
        e->prep_i = e->prep_n = 0u;
        e->phase = WIFI_PREPARING;
    }
    else if (can_read)
    {
        d[0] = i->connection;
        d[1] = (uint8_t)IRC_READ_SIZE;
        d[2] = (uint8_t)(IRC_READ_SIZE >> 8);
        wifi_request(e, IRC_F_RECEIVE, 3u);
    }
}

// Turns the packet "target, 0, text" into PRIVMSG. Empty target: the channel.
static inline void NET_IN_RAM(wifi_prepare_irc)(net_t *r, wifi_t *e)
{
    NET_BARRIER();
    irc_t *c = &e->irc;
    uint8_t *d = &e->tx[3];
    uint32_t s = r->tx_queue.tail;
    uint32_t n = *net_at(&r->tx_queue, s), i = e->prep_i, o = e->prep_n;
    if (i == 0u && o == 0u)
    {
        d[0] = c->connection;
        d[1] = 1u;
        o = irc_put(d, 2u, irc_t_privmsg);
        if (*net_at(&r->tx_queue, s + 1u) == 0u)
            o = irc_put(d, o, c->channel);
        e->prep_text = false;
    }
    bool bad = false;
    for (uint32_t end = i + NET_PER_STEP; i < n && i < end; ++i)
    {
        uint8_t b = *net_at(&r->tx_queue, s + 1u + i);
        if (!e->prep_text && b == 0u)
        {
            e->prep_text = true;
            d[o++] = ' ';
            d[o++] = ':';
        }
        else if (!e->prep_text && (b <= ' ' || b == ','))
            bad = true;
        else
            d[o++] = b == 0u || b == '\r' || b == '\n' ? ' ' : b;    // only one command in each packet
    }
    e->prep_i = i;
    e->prep_n = o;
    if (i < n && !bad)
        return;
    bad = bad || !e->prep_text || d[o - 1u] == ':';
    NET_BARRIER();
    r->tx_queue.tail = s + n + 1u;
    if (bad)
    {
        ++r->send_errors;
        e->phase = WIFI_IDLE;
        return;
    }
    d[o++] = '\r';
    d[o++] = '\n';
    wifi_request(e, IRC_F_SEND, o);
}

// Chooses the next request.
static inline void NET_IN_RAM(wifi_decide)(net_t *r, wifi_t *e)
{
    uint8_t *d = &e->tx[3], b;
    uint32_t t = NET_NOW();
    while (WIFI_HW_READ(&b)) { }      // leftovers, such as the "Ready" notice of the module

    if (e->close)
    {
        d[0] = 0u;                  // all the transient connections
        wifi_request(e, WIFI_F_CLOSE, 1u);
        return;
    }
    if (e->irc.close)
    {
        if (e->irc.say_quit && !e->irc.quitting)
        {
            e->irc.quitting = true;
            e->irc.t_empty = t;
            wifi_request(e, IRC_F_SEND, irc_build(&e->irc, d));
        }
        else if (!e->irc.quitting || t - e->irc.t_empty >= IRC_QUIT_US)
        {
            d[0] = 0u;              // also frees what was left from before a reset
            wifi_request(e, IRC_F_CLOSE, 1u);
        }
        return;
    }
    bool open = e->open || e->irc.phase == IRC_ALIVE;
    if (t - e->t_status >= (open && r->wifi_ready ? WIFI_STATUS_US : WIFI_RETRY_US) &&
        !(e->last == WIFI_F_STATUS && open))
    {
        wifi_request(e, WIFI_F_STATUS, 0u);
        return;
    }
    if (r->mode == NET_MODE_IRC)
        wifi_decide_irc(r, e);
    if (r->mode != NET_MODE_UDP)
        return;
    if (!e->open)
    {
        if (r->wifi_ready && t - e->t_open >= WIFI_RETRY_US)
        {
            d[0] = r->peer[6];
            d[1] = r->peer[7];
            d[2] = 1u;              // transient
            wifi_request(e, WIFI_F_OPEN, 3u);
        }
        return;
    }

    // Sending first, but in turns with receiving when both have work.
    bool has_data = net_used(&r->tx_queue) != 0u;
    bool can_ask = t - e->t_empty >= WIFI_EMPTY_US;
    if (has_data && (e->last != WIFI_F_SEND || !can_ask))
    {
        e->prep_i = 0u;
        e->phase = WIFI_PREPARING;
    }
    else if (can_ask)
    {
        d[0] = e->connection;
        d[1] = 0x00u;               // up to 256 bytes, to notice the ones that are too big
        d[2] = 0x01u;
        wifi_request(e, WIFI_F_RECEIVE, 3u);
    }
}

static inline void NET_IN_RAM(wifi_prepare)(net_t *r, wifi_t *e)
{
    NET_BARRIER();
    uint32_t s = r->tx_queue.tail;
    uint32_t n = *net_at(&r->tx_queue, s);
    uint32_t i = e->prep_i, end = i + NET_PER_STEP;
    if (end > n)
        end = n;
    for (; i < end; ++i)
        e->tx[10u + i] = *net_at(&r->tx_queue, s + 1u + i);
    e->prep_i = i;
    if (i < n)
        return;
    NET_BARRIER();
    r->tx_queue.tail = s + n + 1u;
    e->tx[3] = e->connection;
    for (int k = 0; k < 6; ++k)
        e->tx[4 + k] = r->peer[k];
    wifi_request(e, WIFI_F_SEND, n + 7u);
}

static inline void NET_IN_RAM(wifi_step)(net_t *r, wifi_t *e)
{
    if (!e->started)
    {
        e->started = true;
        e->close = true;           // the module does not restart with the Pico
        e->phase = WIFI_QUIET;
        e->t_byte = NET_NOW();
        e->t_status = e->t_open = e->t_byte - WIFI_RETRY_US;
    }
    if (WIFI_HW_SENDING())
        return;
    if (e->phase == WIFI_WAITING)
        wifi_receive(r, e);
    else if (e->phase == WIFI_PREPARING)
    {
        if (r->mode == NET_MODE_IRC)
            wifi_prepare_irc(r, e);
        else
            wifi_prepare(r, e);
    }
    else if (e->phase == WIFI_IDLE)
        wifi_decide(r, e);
    else
    {
        uint8_t b;
        for (uint32_t k = 0; k < NET_PER_STEP && WIFI_HW_READ(&b); ++k)
            e->t_byte = NET_NOW();
        if (NET_NOW() - e->t_byte >= WIFI_QUIET_US)
            e->phase = WIFI_IDLE;
    }
}

// Step of core 1: requests of the MSX, local echo or WiFi module.
static inline void NET_IN_RAM(net_service)(net_t *r, wifi_t *e)
{
    bool changed;
    bool idle = net_service_requests(r, &changed);
    if (changed)
    {
        if (r->new_mode || r->mode != NET_MODE_IRC)
            e->discard = true;    // in IRC, CLEAR does not stop the connection
        if (r->new_mode)
        {
            e->close = true;
            e->open = false;
            if (e->irc.phase == IRC_ALIVE)
                e->irc.say_quit = e->irc.close = true;
            e->irc.phase = IRC_STOPPED;
            e->irc.to_send = 0u;
            if (r->mode == NET_MODE_IRC)
            {
                e->irc.close = true;
                irc_start(r, &e->irc);
            }
        }
        if (e->phase == WIFI_PREPARING)
            e->phase = WIFI_IDLE;   // the packet was dropped
    }
    if (!idle)
        return;
    if (r->mode == NET_MODE_ECHO)
        net_service_echo(r);
    if (r->active)
        wifi_step(r, e);
}

#endif // NET_WIFI_H
