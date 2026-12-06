#define _GNU_SOURCE
#include "tcp_server.h"
#include "config.h"
#include "protocol.h"
#include "storage.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CLIENT_MAX 128
#define RING_CAP 4096
#define OUT_MAX (1024u * 1024u)
#define IN_CAP (HEADER_SIZE + MAX_PAYLOAD)
#define PENDING_MAX 256

typedef struct {
    int fd, dead, role, failures, subscribed, rate;
    unsigned generation;
    uint8_t nonce[16], token[16], *in, *out;
    size_t inlen, outlen, outpos;
    uint64_t accepted, last_pong, next_ping, last_push;
    uint32_t ping_seq, acked_ping;
    struct in_addr ip;
    char id[32];
} client_t;
typedef struct {
    int used, owner;
    unsigned generation;
    uint32_t wire_seq, user_seq;
    uint8_t type;
    uint64_t expires;
} pending_t;
typedef struct {
    int ep, listen_fd, udp_fd, uav;
    unsigned generation;
    uint32_t next_seq, last_udp;
    int have_seq, have_sample, have_home, low, rtl_requested;
    uint8_t last_flags;
    int32_t home_lat, home_lon;
    uint64_t last_telem;
    unsigned long lost, bad_udp;
    config_t cfg;
    account_t accounts[ACCOUNT_MAX];
    size_t account_count;
    client_t clients[CLIENT_MAX];
    pending_t pending[PENDING_MAX];
    sample_t ring[RING_CAP];
    size_t ring_head, ring_count;
    storage_t storage;
} server_t;

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
static uint64_t wall_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
/** @brief Update level-triggered readiness without blocking the event loop. */
static int interest(server_t *s, client_t *c) {
    struct epoll_event ev = {.events = EPOLLIN | EPOLLRDHUP};
    ev.data.fd = c->fd;
    if (c->outlen > c->outpos)
        ev.events |= EPOLLOUT;
    if (epoll_ctl(s->ep, EPOLL_CTL_MOD, c->fd, &ev) < 0) {
        c->dead = 1;
        return -1;
    }
    return 0;
}
/** Queue a frame; only the event-loop thread owns client buffers. */
static int enqueue(server_t *s, client_t *c, uint8_t type, uint32_t seq, const uint8_t *p,
                   uint32_t len) {
    if (c->dead)
        return -1;
    size_t pending = c->outlen - c->outpos, need = HEADER_SIZE + len;
    if (need > OUT_MAX - pending) {
        if (type == TELEMETRY_PUSH) {
            c->subscribed = 0;
            fprintf(stderr, "SLOW_CLIENT id=%s unsubscribed\n", c->id);
            return -1;
        }
        c->dead = 1;
        return -1;
    }
    if (c->outpos)
        memmove(c->out, c->out + c->outpos, pending);
    c->outpos = 0;
    c->outlen = pending;
    uint8_t *next = realloc(c->out, pending + need);
    if (!next) {
        c->dead = 1;
        return -1;
    }
    c->out = next;
    frame_pack(c->out + pending, type, seq, len);
    if (len)
        memcpy(c->out + pending + HEADER_SIZE, p, len);
    c->outlen += need;
    return interest(s, c);
}
static void error_reply(server_t *s, client_t *c, uint32_t seq, int code, const char *msg) {
    uint8_t p[258];
    size_t n = strlen(msg);
    if (n > 255)
        n = 255;
    put_u16(p, (uint16_t)code);
    p[2] = (uint8_t)n;
    memcpy(p + 3, msg, n);
    enqueue(s, c, ERROR_MSG, seq, p, (uint32_t)n + 3);
}
static void event_users(server_t *s, uint16_t code, const char *msg) {
    uint8_t p[266];
    size_t n = strlen(msg);
    if (n > 255)
        n = 255;
    put_u16(p, code);
    put_u64(p + 2, wall_ms());
    p[10] = (uint8_t)n;
    memcpy(p + 11, msg, n);
    fprintf(stderr, "[event %u] %s\n", code, msg);
    for (int i = 0; i < CLIENT_MAX; i++)
        if (s->clients[i].fd >= 0 && s->clients[i].role == 2)
            enqueue(s, &s->clients[i], EVENT, 0, p, (uint32_t)n + 11);
}
static void ack_user(server_t *s, pending_t *r, const uint8_t *ack, int status) {
    if (r->owner >= 0) {
        client_t *c = &s->clients[r->owner];
        if (c->fd >= 0 && c->generation == r->generation) {
            uint8_t p[7];
            if (ack)
                memcpy(p, ack, 7);
            else {
                put_u16(p, (uint16_t)status);
                p[2] = r->type;
            }
            put_u32(p + 3, r->user_seq);
            enqueue(s, c, CMD_ACK, r->user_seq, p, 7);
        }
    }
    r->used = 0;
}
static void disconnect_client(server_t *s, int idx) {
    client_t *c = &s->clients[idx];
    if (c->fd < 0)
        return;
    epoll_ctl(s->ep, EPOLL_CTL_DEL, c->fd, NULL);
    close(c->fd);
    free(c->in);
    free(c->out);
    c->fd = -1;
    c->in = NULL;
    c->out = NULL;
    if (idx == s->uav) {
        s->uav = -1;
        s->have_seq = 0;
        s->have_home = 0;
        s->rtl_requested = 0;
        event_users(s, 1, "UAV_OFFLINE");
        for (int i = 0; i < PENDING_MAX; i++)
            if (s->pending[i].used)
                ack_user(s, &s->pending[i], NULL, ERR_UAV_OFFLINE);
    }
    for (int i = 0; i < PENDING_MAX; i++)
        if (s->pending[i].used && s->pending[i].owner == idx)
            s->pending[i].owner = -1;
}
static int command_valid(uint8_t type, const uint8_t *p, uint32_t n) {
    if (type == CMD_TAKEOFF || type == CMD_LAND || type == CMD_RTL || type == CMD_ARM)
        return n ? ERR_BAD_FRAME : OK;
    if (type == CMD_SET_MODE)
        return n == 1 && p[0] <= 2 ? OK : ERR_BAD_FRAME;
    if (type == CMD_GOTO || type == CMD_WAYPOINT) {
        uint32_t count = 1, offset = 0, step = 12;
        if (type == CMD_WAYPOINT) {
            if (n < 2)
                return ERR_BAD_FRAME;
            count = get_u16(p);
            offset = 2;
            step = 20;
            if (!count || count > MAX_WAYPOINTS_V1)
                return ERR_WAYPOINT_COUNT;
        }
        if (n != offset + count * step)
            return ERR_BAD_FRAME;
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t *v = p + offset + i * step;
            int32_t lat = (int32_t)get_u32(v), lon = (int32_t)get_u32(v + 4),
                    alt = (int32_t)get_u32(v + 8);
            if (lat < -900000000 || lat > 900000000 || lon < -1800000000 || lon > 1800000000 ||
                alt < 0 || alt > 1000000)
                return ERR_INVALID_COORD;
            if (step == 20 && (get_u16(v + 14) > 5 || get_u32(v + 16) == 0))
                return ERR_BAD_FRAME;
        }
        return OK;
    }
    return ERR_UNKNOWN_TYPE;
}
/** @brief Remap User sequences so concurrent clients cannot receive each other's ACK. */
static int forward_command(server_t *s, int owner, uint8_t type, uint32_t seq, const uint8_t *p,
                           uint32_t n) {
    if (s->uav < 0 || s->clients[s->uav].dead)
        return ERR_UAV_OFFLINE;
    if (s->have_sample && (s->last_flags & 4) && type != CMD_RTL) {
        sample_t *last = &s->ring[(s->ring_head + s->ring_count - 1) % RING_CAP];
        int landed = last->data[32] == 6 && get_u32(last->data + 16) == 0;
        if (!(landed && type == CMD_ARM))
            return ERR_BUSY;
    }
    pending_t *r = NULL;
    for (int i = 0; i < PENDING_MAX; i++)
        if (!s->pending[i].used) {
            r = &s->pending[i];
            break;
        }
    if (!r)
        return ERR_BUSY;
    uint32_t wire = ++s->next_seq;
    if (!wire)
        wire = ++s->next_seq;
    *r = (pending_t){.used = 1,
                     .owner = owner,
                     .wire_seq = wire,
                     .user_seq = seq,
                     .type = type,
                     .expires = now_ms() + (uint64_t)s->cfg.command_ms};
    if (owner >= 0)
        r->generation = s->clients[owner].generation;
    if (enqueue(s, &s->clients[s->uav], type, wire, p, n)) {
        r->used = 0;
        return ERR_UAV_OFFLINE;
    }
    return OK;
}
/** @brief Verify a per-connection challenge and assign a random session token. */
static void authenticate(server_t *s, client_t *c, uint32_t seq, const uint8_t *p, uint32_t n) {
    if (n < 34 || p[1] == 0 || p[1] > 31 || n != (uint32_t)34 + p[1] || (p[0] != 1 && p[0] != 2) ||
        memchr(p + 2, 0, p[1])) {
        error_reply(s, c, seq, ERR_BAD_FRAME, "AUTH payload");
        return;
    }
    char id[32] = {0};
    memcpy(id, p + 2, p[1]);
    account_t *account = NULL;
    for (size_t i = 0; i < s->account_count; i++)
        if (s->accounts[i].role == p[0] && !strcmp(s->accounts[i].id, id))
            account = &s->accounts[i];
    uint8_t material[48] = {0}, expected[32];
    memcpy(material, c->nonce, 16);
    if (account)
        memcpy(material + 16, account->hash, 32);
    sha256(material, 48, expected);
    unsigned diff = 0;
    for (int i = 0; i < 32; i++)
        diff |= expected[i] ^ p[2 + p[1] + i];
    uint8_t response[18] = {0};
    if (!account || diff || (p[0] == 1 && s->uav >= 0)) {
        put_u16(response, ERR_AUTH);
        enqueue(s, c, AUTH_RES, seq, response, 2);
        if (++c->failures >= 3)
            c->dead = 1;
        return;
    }
    if (random_bytes(c->token, 16)) {
        c->dead = 1;
        return;
    }
    c->role = p[0];
    strcpy(c->id, id);
    c->last_pong = now_ms();
    c->next_ping = c->last_pong + (uint64_t)s->cfg.ping_ms;
    memcpy(response + 2, c->token, 16);
    enqueue(s, c, AUTH_RES, seq, response, 18);
    if (c->role == 1) {
        s->uav = (int)(c - s->clients);
        s->have_seq = 0;
        s->have_sample = 0;
        s->have_home = 0;
        s->low = 0;
        s->rtl_requested = 0;
        event_users(s, 2, "UAV_ONLINE");
    }
    fprintf(stderr, "[auth] role=%d id=%s\n", c->role, c->id);
}
static void handle_message(server_t *s, client_t *c, uint8_t type, uint32_t seq, const uint8_t *p,
                           uint32_t n) {
    if (!c->role) {
        if (type == AUTH_REQ)
            authenticate(s, c, seq, p, n);
        else
            error_reply(s, c, seq, ERR_NOT_AUTH, "authenticate first");
        return;
    }
    if (type == PING || type == PONG) {
        if (n) {
            error_reply(s, c, seq, ERR_BAD_FRAME, "heartbeat payload");
            return;
        }
        if (type == PING)
            enqueue(s, c, PONG, seq, NULL, 0);
        else if (seq && seq == c->ping_seq && seq != c->acked_ping) {
            c->acked_ping = seq;
            c->last_pong = now_ms();
        }
        return;
    }
    if (c->role == 1) {
        if (type != CMD_ACK) {
            error_reply(s, c, seq, ERR_UNAUTHORIZED, "UAV may only ACK/PONG");
            return;
        }
        if (n != 7) {
            error_reply(s, c, seq, ERR_BAD_FRAME, "ACK payload");
            return;
        }
        for (int i = 0; i < PENDING_MAX; i++) {
            pending_t *r = &s->pending[i];
            if (r->used && r->wire_seq == get_u32(p + 3) && seq == r->wire_seq && r->type == p[2]) {
                ack_user(s, r, p, 0);
                return;
            }
        }
        error_reply(s, c, seq, ERR_BAD_FRAME, "unknown ACK sequence");
        return;
    }
    if (type >= CMD_TAKEOFF && type <= CMD_SET_MODE) {
        int rc = command_valid(type, p, n);
        if (!rc)
            rc = forward_command(s, (int)(c - s->clients), type, seq, p, n);
        if (rc)
            error_reply(s, c, seq, rc, "command rejected");
        return;
    }
    if (type == CMD_ACK || type == TELEMETRY) {
        error_reply(s, c, seq, ERR_UNAUTHORIZED, "USER role");
        return;
    }
    if (type == SUBSCRIBE) {
        if (n != 5 || get_u32(p) != 1 || p[4] > 20) {
            error_reply(s, c, seq, ERR_BAD_FRAME, "uav_id=1 rate=0..20");
            return;
        }
        c->subscribed = 1;
        c->rate = p[4];
        c->last_push = 0;
        return;
    }
    if (type == UNSUBSCRIBE) {
        if (n)
            error_reply(s, c, seq, ERR_BAD_FRAME, "empty payload required");
        else
            c->subscribed = 0;
        return;
    }
    if (type == GET_STATUS) {
        if (n) {
            error_reply(s, c, seq, ERR_BAD_FRAME, "empty payload required");
            return;
        }
        uint8_t response[55] = {0};
        put_u16(response, s->uav >= 0 && s->have_sample ? OK : ERR_UAV_OFFLINE);
        if (s->have_sample) {
            size_t i = (s->ring_head + s->ring_count - 1) % RING_CAP;
            memcpy(response + 2, s->ring[i].data, 52);
            response[54] = s->ring[i].data[32];
        }
        enqueue(s, c, STATUS_RES, seq, response, 55);
        return;
    }
    if (type == GET_HISTORY) {
        if (n != 20 || get_u64(p) > get_u64(p + 8) || get_u32(p + 16) == 0) {
            error_reply(s, c, seq, ERR_BAD_FRAME, "history range/count");
            return;
        }
        uint8_t response[4 + 52 * 64] = {0};
        uint16_t count = 0;
        uint32_t remaining = get_u32(p + 16);
        if (remaining > RING_CAP)
            remaining = RING_CAP;
        for (size_t i = 0; i < s->ring_count && remaining; i++) {
            sample_t *sample = &s->ring[(s->ring_head + i) % RING_CAP];
            uint64_t stamp = get_u64(sample->data);
            if (stamp < get_u64(p) || stamp > get_u64(p + 8))
                continue;
            memcpy(response + 4 + 52 * count, sample->data, 52);
            count++;
            remaining--;
            if (count == 64) {
                put_u16(response + 2, count);
                enqueue(s, c, HISTORY_RES, seq, response, 4 + 52 * count);
                count = 0;
            }
        }
        if (count) {
            put_u16(response + 2, count);
            enqueue(s, c, HISTORY_RES, seq, response, 4 + 52 * count);
        }
        put_u16(response + 2, 0);
        enqueue(s, c, HISTORY_RES, seq, response, 4);
        return;
    }
    error_reply(s, c, seq, ERR_UNKNOWN_TYPE, "unknown opcode");
}
/** @brief Receive once, then extract every complete length-prefixed frame. */
static void read_client(server_t *s, client_t *c) {
    ssize_t n = recv(c->fd, c->in + c->inlen, IN_CAP - c->inlen, 0);
    if (n < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            c->dead = 1;
        return;
    }
    if (!n) {
        c->dead = 1;
        return;
    }
    c->inlen += (size_t)n;
    size_t offset = 0;
    while (!c->dead && c->inlen - offset >= HEADER_SIZE) {
        uint8_t *h = c->in + offset;
        int rc = frame_validate(h);
        if (rc) {
            fprintf(stderr, "[frame] fd=%d error=%d\n", c->fd, rc);
            c->dead = 1;
            break;
        }
        uint32_t len = get_u32(h + 8);
        if (c->inlen - offset < HEADER_SIZE + len)
            break;
        handle_message(s, c, h[3], get_u32(h + 4), h + 12, len);
        offset += HEADER_SIZE + len;
    }
    memmove(c->in, c->in + offset, c->inlen - offset);
    c->inlen -= offset;
    if (c->inlen == IN_CAP)
        c->dead = 1;
}
/** @brief Advance partial writes only on EPOLLOUT; retain unsent bytes. */
static void write_client(server_t *s, client_t *c) {
    if (c->outpos == c->outlen)
        return;
    ssize_t n = send(c->fd, c->out + c->outpos, c->outlen - c->outpos, MSG_NOSIGNAL);
    if (n < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            c->dead = 1;
        return;
    }
    if (!n) {
        c->dead = 1;
        return;
    }
    c->outpos += (size_t)n;
    if (c->outpos == c->outlen) {
        free(c->out);
        c->out = NULL;
        c->outpos = c->outlen = 0;
    }
    interest(s, c);
}
static void accept_clients(server_t *s) {
    for (int budget = 0; budget < CLIENT_MAX; budget++) {
        struct sockaddr_in addr;
        socklen_t len = sizeof(addr);
        int fd =
            accept4(s->listen_fd, (struct sockaddr *)&addr, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR)
                continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                perror("accept");
            break;
        }
        int i;
        for (i = 0; i < CLIENT_MAX; i++)
            if (s->clients[i].fd < 0)
                break;
        if (i == CLIENT_MAX) {
            close(fd);
            continue;
        }
        int send_buffer = 65536;
        if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &send_buffer, sizeof(send_buffer))) {
            close(fd);
            continue;
        }
        client_t *c = &s->clients[i];
        memset(c, 0, sizeof(*c));
        c->fd = fd;
        c->generation = ++s->generation;
        c->accepted = now_ms();
        c->ip = addr.sin_addr;
        c->in = malloc(IN_CAP);
        if (!c->in || random_bytes(c->nonce, 16)) {
            c->dead = 1;
            continue;
        }
        struct epoll_event ev = {.events = EPOLLIN | EPOLLRDHUP};
        ev.data.fd = fd;
        if (epoll_ctl(s->ep, EPOLL_CTL_ADD, fd, &ev) < 0) {
            c->dead = 1;
            continue;
        }
        enqueue(s, c, AUTH_CHALLENGE, 0, c->nonce, 16);
    }
}
static int telemetry_valid(const uint8_t *p) {
    int32_t lat = (int32_t)get_u32(p + 8), lon = (int32_t)get_u32(p + 12),
            alt = (int32_t)get_u32(p + 16);
    return lat >= -900000000 && lat <= 900000000 && lon >= -1800000000 && lon <= 1800000000 &&
           alt >= 0 && alt <= 1000000 && p[32] <= 6 && get_u16(p + 38) <= 10000;
}
/** @brief Validate session-bound datagrams, retain history, fan out and queue storage. */
static void receive_udp(server_t *s) {
    for (int budget = 0; budget < 64; budget++) {
        uint8_t packet[12 + 16 + 52];
        struct sockaddr_in src;
        socklen_t slen = sizeof(src);
        ssize_t n =
            recvfrom(s->udp_fd, packet, sizeof(packet), MSG_TRUNC, (struct sockaddr *)&src, &slen);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                perror("recvfrom");
            break;
        }
        if (n != (ssize_t)sizeof(packet) || frame_validate(packet) || packet[3] != TELEMETRY ||
            get_u32(packet + 8) != 68 || s->uav < 0) {
            s->bad_udp++;
            continue;
        }
        client_t *uav = &s->clients[s->uav];
        uint8_t *p = packet + 28;
        if (uav->dead || src.sin_addr.s_addr != uav->ip.s_addr ||
            memcmp(packet + 12, uav->token, 16) || !telemetry_valid(p)) {
            s->bad_udp++;
            continue;
        }
        uint32_t seq = get_u32(packet + 4), delta = seq - s->last_udp;
        if (s->have_seq && (delta == 0 || delta >= 0x80000000u)) {
            s->bad_udp++;
            continue;
        }
        if (s->have_seq && delta > 1) {
            s->lost += delta - 1;
            fprintf(stderr, "[udp] lost=%u total=%lu\n", delta - 1, s->lost);
        }
        s->last_udp = seq;
        s->have_seq = 1;
        s->have_sample = 1;
        s->last_telem = now_ms();
        s->last_flags = p[33];
        sample_t sample = {.seq = seq};
        memcpy(sample.data, p, 52);
        if (s->ring_count == RING_CAP) {
            s->ring_head = (s->ring_head + 1) % RING_CAP;
            s->ring_count--;
        }
        s->ring[(s->ring_head + s->ring_count) % RING_CAP] = sample;
        s->ring_count++;
        storage_enqueue(&s->storage, &sample);
        for (int i = 0; i < CLIENT_MAX; i++) {
            client_t *c = &s->clients[i];
            if (c->fd >= 0 && c->role == 2 && c->subscribed &&
                (!c->rate || !c->last_push ||
                 s->last_telem - c->last_push >= 1000u / (unsigned)c->rate)) {
                enqueue(s, c, TELEMETRY_PUSH, seq, p, 52);
                c->last_push = s->last_telem;
            }
        }
        int low = get_u16(p + 30) < s->cfg.batt_mv;
        if (low && !s->low)
            event_users(s, 3, "LOW_BATTERY");
        s->low = low;
        if (p[33] & 4) {
            if (!s->rtl_requested)
                event_users(s, 4, "RTL_ACTIVE");
            s->rtl_requested = 1;
        }
        if (!(p[33] & 1)) {
            s->have_home = 0;
            s->rtl_requested = 0;
        } else if (!s->have_home && (p[33] & 2)) {
            s->home_lat = (int32_t)get_u32(p + 8);
            s->home_lon = (int32_t)get_u32(p + 12);
            s->have_home = 1;
        }
        double lat = (double)(int32_t)get_u32(p + 8) / 1e7,
               lon = (double)(int32_t)get_u32(p + 12) / 1e7;
        double dx = (lat - (double)s->home_lat / 1e7) * 111320.0,
               dy = (lon - (double)s->home_lon / 1e7) * 111320.0 * cos(lat * 0.0174532925199433);
        if ((p[33] & 1) && !s->rtl_requested &&
            (low || (s->have_home && hypot(dx, dy) > s->cfg.radius_m))) {
            if (!forward_command(s, -1, CMD_RTL, 0, NULL, 0)) {
                s->rtl_requested = 1;
                event_users(s, 4, low ? "RTL_LOW_BATTERY" : "RTL_GEOFENCE");
            }
        }
    }
}
/** @brief Apply monotonic deadlines and return milliseconds to the next timer. */
static uint64_t timers(server_t *s) {
    uint64_t now = now_ms(), next = now + 1000;
    for (int i = 0; i < CLIENT_MAX; i++) {
        client_t *c = &s->clients[i];
        if (c->fd < 0 || c->dead)
            continue;
        if (!c->role) {
            uint64_t deadline = c->accepted + (uint64_t)s->cfg.auth_ms;
            if (now >= deadline)
                c->dead = 1;
            else if (deadline < next)
                next = deadline;
            continue;
        }
        uint64_t expiry = c->last_pong + (uint64_t)s->cfg.timeout_ms;
        if (now >= expiry) {
            fprintf(stderr, "[heartbeat] timeout %s\n", c->id);
            c->dead = 1;
            continue;
        }
        if (expiry < next)
            next = expiry;
        if (now >= c->next_ping) {
            c->ping_seq = ++s->next_seq;
            enqueue(s, c, PING, c->ping_seq, NULL, 0);
            c->next_ping = now + (uint64_t)s->cfg.ping_ms;
        }
        if (c->next_ping < next)
            next = c->next_ping;
    }
    for (int i = 0; i < PENDING_MAX; i++)
        if (s->pending[i].used) {
            if (now >= s->pending[i].expires)
                ack_user(s, &s->pending[i], NULL, ERR_BUSY);
            else if (s->pending[i].expires < next)
                next = s->pending[i].expires;
        }
    if (s->uav >= 0 && s->have_sample && now - s->last_telem >= (uint64_t)s->cfg.timeout_ms) {
        s->have_sample = 0;
        event_users(s, 5, "TELEMETRY_STALE");
    }
    return next > now ? next - now : 0;
}
static int bind_socket(int type, int port) {
    int fd = socket(AF_INET, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    if (type == SOCK_STREAM && setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one))) {
        close(fd);
        return -1;
    }
    struct sockaddr_in addr = {.sin_family = AF_INET,
                               .sin_port = htons((uint16_t)port),
                               .sin_addr = {.s_addr = INADDR_ANY}};
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) ||
        (type == SOCK_STREAM && listen(fd, 128))) {
        close(fd);
        return -1;
    }
    return fd;
}
/** @brief Own all network state in one thread; drain and join storage on shutdown. */
int server_run(const char *path) {
    server_t *s = calloc(1, sizeof(*s));
    if (!s)
        return 1;
    s->ep = s->listen_fd = s->udp_fd = s->uav = -1;
    int result = 1, storage_started = 0;
    for (int i = 0; i < CLIENT_MAX; i++)
        s->clients[i].fd = -1;
    if (config_load(path, &s->cfg) ||
        accounts_load(s->cfg.accounts, s->accounts, &s->account_count)) {
        fprintf(stderr, "Invalid config/accounts: %s (paths relative to working directory)\n",
                path);
        goto cleanup;
    }
    if (storage_start(&s->storage, s->cfg.log)) {
        perror("storage");
        goto cleanup;
    }
    storage_started = 1;
    s->listen_fd = bind_socket(SOCK_STREAM, s->cfg.tcp_port);
    s->udp_fd = bind_socket(SOCK_DGRAM, s->cfg.udp_port);
    s->ep = epoll_create1(EPOLL_CLOEXEC);
    if (s->listen_fd < 0 || s->udp_fd < 0 || s->ep < 0) {
        perror("server sockets");
        goto cleanup;
    }
    struct epoll_event ev = {.events = EPOLLIN};
    ev.data.fd = s->listen_fd;
    if (epoll_ctl(s->ep, EPOLL_CTL_ADD, s->listen_fd, &ev))
        goto cleanup;
    ev.data.fd = s->udp_fd;
    if (epoll_ctl(s->ep, EPOLL_CTL_ADD, s->udp_fd, &ev))
        goto cleanup;
    fprintf(stderr, "[server] TCP=%d UDP=%d epoll + storage thread\n", s->cfg.tcp_port,
            s->cfg.udp_port);
    result = 0;
    while (!server_stop_requested) {
        if (server_reload_requested) {
            server_reload_requested = 0;
            config_t cfg;
            if (config_load(path, &cfg))
                fprintf(stderr, "[reload] rejected invalid configuration\n");
            else {
                if (cfg.tcp_port != s->cfg.tcp_port || cfg.udp_port != s->cfg.udp_port ||
                    strcmp(cfg.log, s->cfg.log) || strcmp(cfg.accounts, s->cfg.accounts))
                    fprintf(stderr, "[reload] ports/log/accounts require restart; timer/safety "
                                    "settings reloaded\n");
                s->cfg.ping_ms = cfg.ping_ms;
                s->cfg.timeout_ms = cfg.timeout_ms;
                s->cfg.auth_ms = cfg.auth_ms;
                s->cfg.command_ms = cfg.command_ms;
                s->cfg.batt_mv = cfg.batt_mv;
                s->cfg.radius_m = cfg.radius_m;
            }
        }
        uint64_t delay = timers(s);
        /* Defer frees until after each event batch, avoiding stale events on fd reuse. */
        for (int i = 0; i < CLIENT_MAX; i++)
            if (s->clients[i].fd >= 0 && s->clients[i].dead)
                disconnect_client(s, i);
        struct epoll_event events[64];
        int n = epoll_wait(s->ep, events, 64, (int)delay);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("epoll_wait");
            result = 1;
            break;
        }
        for (int i = 0; i < n; i++) {
            int fd = events[i].data.fd;
            if (fd == s->listen_fd) {
                accept_clients(s);
                continue;
            }
            if (fd == s->udp_fd) {
                receive_udp(s);
                continue;
            }
            for (int j = 0; j < CLIENT_MAX; j++) {
                client_t *c = &s->clients[j];
                if (c->fd != fd || c->dead)
                    continue;
                if (events[i].events & EPOLLIN)
                    read_client(s, c);
                if (!c->dead && (events[i].events & EPOLLOUT))
                    write_client(s, c);
                if (events[i].events & (EPOLLERR | EPOLLHUP | EPOLLRDHUP))
                    c->dead = 1;
                break;
            }
        }
        for (int i = 0; i < CLIENT_MAX; i++)
            if (s->clients[i].fd >= 0 && s->clients[i].dead)
                disconnect_client(s, i);
    }
cleanup:
    for (int i = 0; i < CLIENT_MAX; i++)
        if (s->clients[i].fd >= 0)
            disconnect_client(s, i);
    if (s->listen_fd >= 0)
        close(s->listen_fd);
    if (s->udp_fd >= 0)
        close(s->udp_fd);
    if (s->ep >= 0)
        close(s->ep);
    if (storage_started && storage_stop(&s->storage))
        result = 1;
    fprintf(stderr, "[server] stopped lost=%lu bad_udp=%lu\n", s->lost, s->bad_udp);
    free(s);
    return result;
}
