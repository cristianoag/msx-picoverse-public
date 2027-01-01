// net_irc.h - IRC client on core 1, with SSL done by the WiFi module.
//
// The Pico resolves the name, connects, joins the server and the channel, answers
// PING and reconnects. The MSX only sees messages, in the same packet queues as UDP.
// Included by net_wifi.h; like it, never waits and does little in each step. The
// format of the packets is in docs/network.md.

#ifndef NET_IRC_H
#define NET_IRC_H

#ifndef NET_STRING
#define NET_STRING                  // on the Pico, puts the constants in RAM
#endif

#define IRC_F_DNS            6u
#define IRC_F_OPEN           13u
#define IRC_F_CLOSE          14u
#define IRC_F_STATUS         16u
#define IRC_F_SEND           17u
#define IRC_F_RECEIVE        18u

#define IRC_READ_SIZE        256u   // bytes asked from the module each time
#define IRC_ROOM             640u   // room in the queue for what one read can give
#define IRC_LINE_MAX         512u

#define IRC_EMPTY_US         10000u  // time between questions when there is no data
#define IRC_CHECK_US         2000000u// is the connection still there?
#define IRC_JOIN_US          60000000u// to join the channel
#define IRC_PING_US          90000000u// silent server
#define IRC_LOST_US          150000000u
#define IRC_NICK_US          10000000u// nick held by the connection that dropped
#define IRC_QUIT_US          200000u // between QUIT and closing

enum { IRC_STOPPED, IRC_RETRY, IRC_RESOLVE, IRC_CONNECT, IRC_ALIVE };

// Commands of the client itself to send
#define IRC_C_PONG           0x01u
#define IRC_C_NICK           0x02u
#define IRC_C_USER           0x04u
#define IRC_C_JOIN           0x08u
#define IRC_C_PING           0x10u

typedef struct {
    uint8_t phase, connection, value;
    uint8_t to_send;                 // IRC_C_*
    uint8_t attempts;
    bool ssl, verify;
    bool was_in;
    bool close, say_quit;          // close the TCP connections; before that, QUIT
    bool quitting;                    // QUIT sent
    bool asked;
    bool bad_line;                // a piece was lost: skip to the next one
    uint16_t port, line_n;
    uint32_t t_phase, t_empty, t_check, t_heard, t_nick;
    uint8_t ip[4];
    char server[64], channel[51], nick[17], pong[64];
    char line[IRC_LINE_MAX + 1u];
} irc_t;

static const uint8_t irc_delays[5] NET_STRING = { 5, 10, 20, 40, 60 };    // seconds
static const char irc_t_nick[] NET_STRING = "NICK ";
static const char irc_t_user[] NET_STRING = "USER msx 0 * :MSX";
static const char irc_t_join[] NET_STRING = "JOIN ";
static const char irc_t_ping[] NET_STRING = "PING :msx";
static const char irc_t_pong[] NET_STRING = "PONG ";
static const char irc_t_quit[] NET_STRING = "QUIT :Quit";
static const char irc_t_privmsg[] NET_STRING = "PRIVMSG ";
static const char irc_t_part[] NET_STRING = "PART";
static const char irc_t_kick[] NET_STRING = "KICK";
static const char irc_t_error[] NET_STRING = "ERROR";

static inline void NET_IN_RAM(irc_copy)(char *d, const char *o, uint32_t size)
{
    while (size > 1u && *o)
    {
        *d++ = *o++;
        --size;
    }
    *d = 0;
}

// true if the word is the command; in the table it can have something after the space.
static inline bool NET_IN_RAM(irc_is_command)(const char *t, const char *command)
{
    while (*t && *t == *command)
    {
        ++t;
        ++command;
    }
    return !*t && (!*command || *command == ' ');
}

static inline char NET_IN_RAM(irc_fold)(char c)
{
    if (c >= 'A' && c <= ']')
        return (char)(c + 32);      // in IRC, [ \ ] are the capitals of { | }
    return c == '^' ? '~' : c;
}

static inline bool NET_IN_RAM(irc_equal)(const char *a, const char *b)
{
    while (*a && irc_fold(*a) == irc_fold(*b))
    {
        ++a;
        ++b;
    }
    return irc_fold(*a) == irc_fold(*b);
}

// Ends the word at the space; returns what comes after it.
static inline char *NET_IN_RAM(irc_cut)(char *p)
{
    while (*p && *p != ' ')
        ++p;
    if (*p)
        *p++ = 0;
    return p;
}

static inline void NET_IN_RAM(irc_set_state)(net_t *r, uint8_t state, uint8_t reason, uint32_t detail)
{
    r->irc_reason = reason;
    r->irc_detail = (uint16_t)detail;
    r->peer_ready = state == NET_IRC_READY;
    NET_BARRIER();
    r->irc_state = state;
}

static inline void NET_IN_RAM(irc_show_nick)(net_t *r, const irc_t *i)
{
    for (uint32_t k = 0; k < sizeof i->nick; ++k)
        r->irc_nick[k] = (uint8_t)i->nick[k];
}

// Closes the connection and sets a new attempt, each time later.
static inline void NET_IN_RAM(irc_retry)(net_t *r, irc_t *i, uint8_t reason, uint32_t detail)
{
    i->phase = IRC_RETRY;
    i->t_phase = NET_NOW();
    i->close = true;
    irc_set_state(r, NET_IRC_RETRYING, reason, detail);
}

static inline void NET_IN_RAM(irc_give_up)(net_t *r, irc_t *i, uint8_t reason, uint32_t detail)
{
    i->phase = IRC_STOPPED;
    i->close = true;
    irc_set_state(r, NET_IRC_ERROR, reason, detail);
}

// Delivers an event to the MSX: type and up to 3 texts, with a 0 between them.
static inline void NET_IN_RAM(irc_event)(net_t *r, char type, const char *a, const char *b, const char *c)
{
    if (NET_QUEUE - net_used(&r->rx_queue) < NET_PACKET_MAX + 1u)
    {
        ++r->losses;
        return;
    }
    uint32_t e = r->rx_queue.head + 1u, n = 0u;
    const char *t[3] = { a, b, c };
    *net_at(&r->rx_queue, e + n++) = (uint8_t)type;
    for (int k = 0; k < 3 && t[k]; ++k)
    {
        if (k && n < NET_PACKET_MAX)
            *net_at(&r->rx_queue, e + n++) = 0u;
        for (const char *p = t[k]; *p && n < NET_PACKET_MAX; ++p)
            *net_at(&r->rx_queue, e + n++) = (uint8_t)*p;
    }
    net_publish(&r->rx_queue, n);
}

// ---------------------------------------------------------- lines from the server
static inline void NET_IN_RAM(irc_numeric)(net_t *r, irc_t *i, uint32_t num, char *rest)
{
    uint32_t t = NET_NOW();
    bool joining = r->irc_state == NET_IRC_JOINING;
    if (num == 1u)
    {
        irc_cut(rest);          // the server confirms the nick
        irc_copy(i->nick, rest, sizeof i->nick);
        irc_show_nick(r, i);
        i->to_send |= IRC_C_JOIN;
    }
    else if (num == 401u)
    {
        char *who = irc_cut(rest);
        irc_cut(who);
        irc_event(r, NET_IRC_ABSENT, who, 0, 0);
    }
    else if (joining && (num == 433u || num == 436u || num == 437u))
    {
        i->t_nick = t;
        if (i->was_in)
            return;                 // the peer knows us by it: wait until it is free
        uint32_t n = 0u;
        while (i->nick[n] && n < 13u)
            ++n;
        for (uint32_t k = n > 3u && n == 13u ? 10u : n, v = t; k < n + 3u; ++k, v /= 10u)
        {
            i->nick[k] = (char)('0' + v % 10u);
            i->nick[k + 1u] = 0;
        }
        i->to_send |= IRC_C_NICK;
        i->t_nick = 0u;
    }
    else if (joining && num >= 400u && num < 500u && num != 422u)
        irc_give_up(r, i, NET_IRC_R_REFUSED, num);     // 422: no message of the day
}

static inline void NET_IN_RAM(irc_line)(net_t *r, irc_t *i)
{
    char *l = i->line;
    if (l[0] != ':')
    {
        char *data = irc_cut(l);
        if (irc_is_command(l, irc_t_error))
            irc_retry(r, i, NET_IRC_R_DROPPED, 0u);
        if (!irc_is_command(l, irc_t_ping))
            return;
        irc_copy(i->pong, data, sizeof i->pong);
        i->to_send |= IRC_C_PONG;
        return;
    }
    ++l;
    char *cmd = irc_cut(l), *rest = irc_cut(cmd);
    for (char *p = l; *p; ++p)
        if (*p == '!')
        {
            *p = 0;
            break;
        }
    if (cmd[0] >= '0' && cmd[0] <= '9')
    {
        uint32_t num = 0u;
        for (char *p = cmd; *p >= '0' && *p <= '9' && num < 1000u; ++p)
            num = num * 10u + (uint32_t)(*p - '0');
        irc_numeric(r, i, num, rest);
        return;
    }
    bool me = irc_equal(l, i->nick);
    char *text = irc_cut(rest);
    if (*rest == ':')
        ++rest;                    // JOIN, NICK and QUIT can come like this
    if (*text == ':')
        ++text;
    if (irc_is_command(cmd, irc_t_privmsg))
    {
        if (r->irc_state == NET_IRC_READY)
            irc_event(r, NET_IRC_MESSAGE, l, rest, text);
    }
    else if (irc_is_command(cmd, irc_t_join))
    {
        if (!me)
            irc_event(r, NET_IRC_JOINED, l, 0, 0);
        else if (irc_equal(rest, i->channel))
        {
            i->was_in = true;
            i->attempts = 0u;
            irc_set_state(r, NET_IRC_READY, 0u, 0u);
        }
    }
    else if (irc_is_command(cmd, irc_t_part) && !me)
        irc_event(r, NET_IRC_LEFT, l, 0, 0);
    else if (irc_is_command(cmd, irc_t_quit))
    {
        // The reason includes the first word, cut above.
        if (*text)
            for (char *p = rest; ; ++p)
                if (!*p)
                {
                    *p = ' ';
                    break;
                }
        irc_event(r, NET_IRC_QUIT, l, rest, 0);
    }
    else if (irc_is_command(cmd, irc_t_kick))
    {
        irc_cut(text);
        if (irc_equal(text, i->nick))
            irc_give_up(r, i, NET_IRC_R_KICKED, 0u);
        else
            irc_event(r, NET_IRC_LEFT, text, 0, 0);
    }
    else if (irc_is_command(cmd, irc_t_nick))
    {
        if (me)
        {
            irc_copy(i->nick, rest, sizeof i->nick);
            irc_show_nick(r, i);
        }
        else
            irc_event(r, NET_IRC_NICK, l, rest, 0);
    }
}

static inline void NET_IN_RAM(irc_byte)(net_t *r, irc_t *i, uint8_t b)
{
    if (i->phase != IRC_ALIVE)
        return;                     // the connection was already given up
    if (b == '\n')
    {
        i->line[i->line_n] = 0;
        i->line_n = 0u;
        if (!i->bad_line)
            irc_line(r, i);
        i->bad_line = false;
    }
    else if (b != 0u && b != '\r' && i->line_n < IRC_LINE_MAX)
        i->line[i->line_n++] = (char)b;
}

// ------------------------------------------------------------------- requests
// Parameters from the MSX: options (1), port (2, low byte first), and server, nick
// and channel, with a 0 between them.
static inline void NET_IN_RAM(irc_start)(net_t *r, irc_t *i)
{
    char *field[3] = { i->server, i->nick, i->channel };
    const uint32_t size[3] = { sizeof i->server, sizeof i->nick, sizeof i->channel };
    uint32_t c = 0u, k = 0u;
    bool valid = r->irc_param_n > 3u && (r->irc_param[0] & 0xFCu) == 0u;
    i->ssl = (r->irc_param[0] & NET_IRC_SSL) != 0u;
    i->verify = (r->irc_param[0] & NET_IRC_VERIFY) != 0u;
    i->port = (uint16_t)(r->irc_param[1] | (r->irc_param[2] << 8));
    for (uint32_t p = 3u; valid && p <= r->irc_param_n; ++p)
    {
        uint8_t b = p < r->irc_param_n ? r->irc_param[p] : 0u;
        if (b == 0u)
        {
            valid = k != 0u;        // empty field
            field[c][k] = 0;
            k = 0u;
            if (++c == 3u)
            {
                valid = valid && p + 1u >= r->irc_param_n;
                break;
            }
        }
        else if (b <= ' ' || b == ',' || k + 1u >= size[c])
            valid = false;
        else
            field[c][k++] = (char)b;
    }
    i->was_in = false;
    i->attempts = 0u;
    if (!valid || c != 3u || (i->verify && !i->ssl) || i->port == 0u)
    {
        i->phase = IRC_STOPPED;
        irc_set_state(r, NET_IRC_ERROR, NET_IRC_R_PARAMETER, 0u);
        return;
    }
    i->phase = IRC_RESOLVE;
    irc_show_nick(r, i);
    irc_set_state(r, NET_IRC_CONNECTING, 0u, 0u);
}

static inline uint32_t NET_IN_RAM(irc_timeout)(uint8_t function)
{
    if (function == IRC_F_OPEN)
        return 60000000u;           // the module is silent while it negotiates SSL
    if (function == IRC_F_DNS)
        return 30000000u;
    return function == IRC_F_SEND || function == IRC_F_CLOSE ? 10000000u : WIFI_TIMEOUT_US;
}

// The module did not answer, or gave a wrong answer.
static inline void NET_IN_RAM(irc_fail)(net_t *r, irc_t *i, uint8_t function, bool discard)
{
    if (function == IRC_F_RECEIVE)
        i->bad_line = true;       // the read data already left the module
    else if (function == IRC_F_SEND)
        ++r->send_errors;
    else if ((function == IRC_F_DNS || function == IRC_F_OPEN) && !discard)
        irc_retry(r, i, NET_IRC_R_MODULE, 0u);
    if (function == IRC_F_OPEN)
        i->close = true;
}

static inline void NET_IN_RAM(irc_complete)(net_t *r, irc_t *i, uint8_t function, uint8_t error, uint32_t n, bool discard)
{
    uint32_t t = NET_NOW();
    if (function == IRC_F_CLOSE)
    {
        i->close = i->quitting = i->say_quit = false;
        return;
    }
    if (discard)
    {
        if (function == IRC_F_OPEN)
            i->close = true;       // it may have opened
        return;
    }
    if (i->quitting)
        return;
    switch (function)
    {
    case IRC_F_DNS:
        if (error == 0u && n == 4u)
            i->phase = IRC_CONNECT;
        else
            irc_retry(r, i, NET_IRC_R_DNS, error);
        break;
    case IRC_F_OPEN:
        if (error == 0u && n == 1u)
        {
            i->connection = i->value;
            i->phase = IRC_ALIVE;
            i->t_phase = i->t_heard = i->t_check = t;
            i->t_empty = t - IRC_EMPTY_US;
            i->t_nick = 0u;
            i->line_n = 0u;
            i->bad_line = i->asked = false;
            i->to_send = IRC_C_NICK | IRC_C_USER;
            irc_set_state(r, NET_IRC_JOINING, r->irc_reason, r->irc_detail);
        }
        else if (n == 1u && i->ssl && i->value >= 10u)
        {
            // 10 and 11: certificate invalid or of another server. 19: another SSL error,
            // which includes a certificate of an unknown authority.
            if (i->value < 19u)
                irc_give_up(r, i, NET_IRC_R_CERTIFICATE, i->value);
            else
                irc_retry(r, i, NET_IRC_R_SSL, i->value);
        }
        else
            irc_retry(r, i, NET_IRC_R_CONNECTION, error);
        break;
    case IRC_F_SEND:
        if (error != 0u)
        {
            ++r->send_errors;
            irc_retry(r, i, NET_IRC_R_DROPPED, error);
        }
        break;
    case IRC_F_STATUS:
        i->t_check = t;
        if ((error != 0u || i->value != 4u) && i->phase == IRC_ALIVE)
            irc_retry(r, i, NET_IRC_R_DROPPED, error);
        break;
    case IRC_F_RECEIVE:
        if (i->phase != IRC_ALIVE)
            break;                  // a line ended the connection
        if (error != 0u)
            irc_retry(r, i, NET_IRC_R_DROPPED, error);
        else if (n > 2u)
        {
            i->t_heard = t;
            i->asked = false;
        }
        else
            i->t_empty = t;
        break;
    }
}

static inline uint32_t NET_IN_RAM(irc_put)(uint8_t *tx, uint32_t n, const char *t)
{
    while (*t)
        tx[n++] = (uint8_t)*t++;
    return n;
}

// Builds a command of the client itself; returns the size of the data of the request.
static inline uint32_t NET_IN_RAM(irc_build)(irc_t *i, uint8_t *d)
{
    const char *a, *b = "";
    uint8_t c = i->to_send & (uint8_t)-i->to_send;        // one at a time, in this order
    if (i->say_quit) { a = irc_t_quit; c = 0u; }
    else if (c == IRC_C_PONG) { a = irc_t_pong; b = i->pong; }
    else if (c == IRC_C_NICK) { a = irc_t_nick; b = i->nick; }
    else if (c == IRC_C_USER) a = irc_t_user;
    else if (c == IRC_C_JOIN) { a = irc_t_join; b = i->channel; }
    else a = irc_t_ping;
    i->to_send &= (uint8_t)~c;
    d[0] = i->connection;
    d[1] = 1u;                      // send at once
    uint32_t n = irc_put(d, irc_put(d, 2u, a), b);
    d[n++] = '\r';
    d[n++] = '\n';
    return n;
}

#endif // NET_IRC_H
