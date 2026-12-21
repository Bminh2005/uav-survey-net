#define _GNU_SOURCE
#include "tcp_server.h"
#include "config.h"
#include "protocol.h"
#include "storage.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CLIENT_MAX 128
#define UAV_MAX (ACCOUNT_MAX + 2)
#define RING_CAP 4096
#define OUT_MAX (1024u * 1024u)
#define IN_CAP (HEADER_SIZE + MAX_PAYLOAD)
#define PENDING_MAX 256

typedef struct {
    int fd, dead, role, failures, subscribed, rate, branch, subscription;
    int user_failsafe_sent, pong_failsafe_sent;
    uint8_t nonce[16], token[16], *in, *out;
    size_t inlen, outlen;
    uint64_t accepted, last_pong, next_ping;
    uint64_t last_push[UAV_MAX];
    uint32_t ping_seq, acked_ping;
    struct in_addr ip;
    char id[32];
} client_t;
typedef struct {
    int used, owner, branch;
    uint32_t wire_seq, user_seq;
    uint8_t type;
    uint64_t expires;
} pending_t;
typedef struct {
    int client, controller, have_seq, have_sample, storage_started;
    char id[32];
    uint32_t last_udp;
    uint8_t last_flags;
    uint64_t last_telem, control_lost_at;
    sample_t ring[RING_CAP];
    size_t ring_head, ring_count;
    storage_t storage;
} drone_t;

typedef struct {
    int ep, listen_fd, udp_fd;
    uint32_t next_seq;
    unsigned long lost, bad_udp;
    uint64_t last_user_seen;
    drone_t drones[UAV_MAX];
    int drone_count;
    config_t cfg;
    account_t accounts[ACCOUNT_MAX];
    size_t account_count;
    client_t clients[CLIENT_MAX];
    pending_t pending[PENDING_MAX];
} server_t;

static uint64_t time_ms(clockid_t clock) {
    struct timespec t;
    clock_gettime(clock, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
/** @brief Update level-triggered readiness without blocking the event loop. */
static int interest(server_t *s, client_t *c, int operation) {
    struct epoll_event ev = {.events = EPOLLIN | EPOLLRDHUP};
    ev.data.ptr = c;
    if (c->outlen > 0)
        ev.events |= EPOLLOUT;
    if (epoll_ctl(s->ep, operation, c->fd, &ev) < 0) {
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
    size_t pending = c->outlen, need = HEADER_SIZE + len;
    if (need > OUT_MAX - pending) {
        if (type == TELEMETRY_PUSH) {
            c->subscribed = 0;
            fprintf(stderr, "SLOW_CLIENT id=%s unsubscribed\n", c->id);
            return -1;
        }
        c->dead = 1;
        return -1;
    }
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
    return interest(s, c, EPOLL_CTL_MOD);
}
static void error_reply(server_t *s, client_t *c, uint32_t seq, int code, const char *msg) {
    uint8_t p[258];
    size_t n = strnlen(msg, 255);
    put_u16(p, (uint16_t)code);
    p[2] = (uint8_t)n;
    memcpy(p + 3, msg, n);
    enqueue(s, c, ERROR_MSG, seq, p, (uint32_t)n + 3);
}
/* Dual-stream clients opt in with SUBSCRIBE uav_id=0. MCU frames stay v1. */
static void branch_reply(server_t *s, client_t *c, int branch, uint8_t type,
                         uint32_t seq, const uint8_t *p, uint32_t n) {
    if (c->subscription >= 0 && c->subscription != branch) return;
    if (c->subscription < 0 || branch >= 2) {
        uint8_t tagged[2 + 4 + 52 * 64];
        if (n > sizeof(tagged) - 2) { c->dead = 1; return; }
        tagged[0] = (uint8_t)(branch + 1);
        tagged[1] = type;
        if (n) memcpy(tagged + 2, p, n);
        enqueue(s, c, BRANCH_MESSAGE, seq, tagged, n + 2);
    } else if (c->subscription == branch)
        enqueue(s, c, type, seq, p, n);
}
static void event_users(server_t *s, int branch, uint16_t code, const char *msg) {
    uint8_t p[266];
    size_t n = strnlen(msg, 255);
    put_u16(p, code);
    put_u64(p + 2, time_ms(CLOCK_REALTIME));
    p[10] = (uint8_t)n;
    memcpy(p + 11, msg, n);
    fprintf(stderr, "[event %u %s] %s\n", code, s->drones[branch].id, msg);
    for (int i = 0; i < CLIENT_MAX; i++)
        if (s->clients[i].fd >= 0 && s->clients[i].role == 2)
            branch_reply(s, &s->clients[i], branch, EVENT, 0, p, (uint32_t)n + 11);
}
static void ack_user(server_t *s, pending_t *r, const uint8_t *ack, int status) {
    if (r->owner >= 0 && s->clients[r->owner].fd >= 0) {
        uint8_t p[7];
        put_u16(p, ack ? get_u16(ack) : (uint16_t)status);
        p[2] = r->type;
        put_u32(p + 3, r->user_seq);
        branch_reply(s, &s->clients[r->owner], r->branch, CMD_ACK, r->user_seq, p, 7);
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
    if (c->role == 1) {
        drone_t *d = &s->drones[c->branch];
        d->client = -1;
        d->controller = -1;
        d->control_lost_at = 0;
        d->have_seq = d->have_sample = 0;
        event_users(s, c->branch, 1, "UAV_OFFLINE");
        for (int i = 0; i < PENDING_MAX; i++)
            if (s->pending[i].used && s->pending[i].branch == c->branch)
                ack_user(s, &s->pending[i], NULL, ERR_UAV_OFFLINE);
    }
    if (c->role == 2) {
        for (int branch = 0; branch < s->drone_count; branch++) {
            drone_t *d = &s->drones[branch];
            if (d->controller == idx) {
                d->controller = -1;
                d->control_lost_at = time_ms(CLOCK_MONOTONIC);
                fprintf(stderr, "[control] %s released by disconnected USER %s\n", s->drones[branch].id, c->id);
            }
        }
    }
    for (int i = 0; i < PENDING_MAX; i++)
        if (s->pending[i].used && s->pending[i].owner == idx)
            s->pending[i].owner = -1;
}
static int command_valid(uint8_t type, const uint8_t *p, uint32_t n) {
    if (type == CMD_TAKEOFF || type == CMD_LAND || type == CMD_RTL || type == CMD_ARM || type == CMD_CALIB)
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
static int forward_command(server_t *s, int branch, int owner, uint8_t type, uint32_t seq, const uint8_t *p,
                           uint32_t n) {
    drone_t *d = &s->drones[branch];
    if (type == CMD_CALIB && branch == 1) return ERR_UNKNOWN_TYPE;
    if (d->client < 0 || s->clients[d->client].dead)
        return ERR_UAV_OFFLINE;
    if (owner >= 0 && d->controller >= 0 && d->controller != owner)
        return ERR_UNAUTHORIZED;
    if (owner >= 0 && d->have_sample && (d->last_flags & 4) && type != CMD_RTL) {
        sample_t *last = &d->ring[(d->ring_head + d->ring_count - 1) % RING_CAP];
        int landed = last->data[32] == 6 && get_u32(last->data + 16) == 0;
        if (!(landed && type == CMD_ARM))
            return ERR_BUSY;
    }
    int slot = 0;
    while (slot < PENDING_MAX && s->pending[slot].used) slot++;
    if (slot == PENDING_MAX) return ERR_BUSY;
    pending_t *r = &s->pending[slot];
    uint32_t wire = ++s->next_seq;
    if (!wire)
        wire = ++s->next_seq;
    *r = (pending_t){.used = 1,
                     .owner = owner,
                     .branch = branch,
                     .wire_seq = wire,
                     .user_seq = seq,
                     .type = type,
                     .expires = time_ms(CLOCK_MONOTONIC) + (uint64_t)s->cfg.command_ms};
    if (enqueue(s, &s->clients[d->client], type, wire, p, n)) {
        r->used = 0;
        return ERR_UAV_OFFLINE;
    }
    if (owner >= 0 && d->controller < 0) {
        d->controller = owner;
        d->control_lost_at = 0;
        s->clients[d->client].user_failsafe_sent = 0;
        fprintf(stderr, "[control] %s acquired by USER %s fd=%d\n", s->drones[branch].id,
                s->clients[owner].id, s->clients[owner].fd);
    }
    return OK;
}
/* Server-initiated failsafe: owner=-1, no USER receives the ACK. */
static int failsafe_send_land(server_t *s, client_t *c) {
    if (!c || c->fd < 0 || c->dead || c->role != 1)
        return -1;
    return forward_command(s, c->branch, -1, CMD_LAND, 0, NULL, 0);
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
    if (sha256(material, sizeof(material), expected)) {
        c->dead = 1;
        return;
    }
    int diff = CRYPTO_memcmp(expected, p + 2 + p[1], sizeof(expected));
    uint8_t response[18] = {0};
    int branch = -1;
    for (int i = 0; i < s->drone_count; i++)
        if (!strcmp(id, s->drones[i].id)) branch = i;
    if (!account || diff || (p[0] == 1 &&
        (branch < 0 || s->drones[branch].client >= 0))) {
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
    c->last_pong = time_ms(CLOCK_MONOTONIC);
    c->next_ping = c->last_pong + (uint64_t)s->cfg.ping_ms;
    memcpy(response + 2, c->token, 16);
    enqueue(s, c, AUTH_RES, seq, response, 18);
    if (c->role == 1) {
        c->branch = branch;
        drone_t *d = &s->drones[branch];
        d->client = (int)(c - s->clients);
        d->have_seq = d->have_sample = 0;
        d->last_flags = 0;
        event_users(s, branch, 2, "UAV_ONLINE");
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
        if (n)
            goto bad_payload;
        if (type == PING)
            enqueue(s, c, PONG, seq, NULL, 0);
        else if (seq && seq == c->ping_seq && seq != c->acked_ping) {
            c->acked_ping = seq;
            c->last_pong = time_ms(CLOCK_MONOTONIC);
            c->pong_failsafe_sent = 0;
        }
        return;
    }
    if (c->role == 1) {
        if (type != CMD_ACK) {
            error_reply(s, c, seq, ERR_UNAUTHORIZED, "UAV may only ACK/PONG");
            return;
        }
        if (n != 7)
            goto bad_payload;
        for (int i = 0; i < PENDING_MAX; i++) {
            pending_t *r = &s->pending[i];
            if (r->used && r->branch == c->branch && r->wire_seq == get_u32(p + 3) && seq == r->wire_seq && r->type == p[2]) {
                ack_user(s, r, p, 0);
                return;
            }
        }
        error_reply(s, c, seq, ERR_BAD_FRAME, "unknown ACK sequence");
        return;
    }
    if (type == LIST_UAVS) {
        if (n) goto bad_payload;
        uint8_t response[1 + UAV_MAX * 33];
        unsigned count = 0; size_t length = 1;
        for (int i = 0; i < s->drone_count; i++) {
            size_t size = strlen(s->drones[i].id);
            if (!size) continue;
            response[length++] = (uint8_t)(i + 1);
            response[length++] = (uint8_t)size;
            memcpy(response + length, s->drones[i].id, size); length += size; count++;
        }
        response[0] = (uint8_t)count;
        enqueue(s, c, LIST_UAVS, seq, response, (uint32_t)length);
        return;
    }
    if (type == UAV_COMMAND) {
        if (n < 2 || !p[0] || p[0] > 31 || n < (uint32_t)p[0] + 2) goto bad_payload;
        int branch = -1;
        for (int i = 0; i < s->drone_count; i++)
            if (strlen(s->drones[i].id) == p[0] && !memcmp(s->drones[i].id, p + 1, p[0])) branch = i;
        uint32_t offset = (uint32_t)p[0] + 1;
        uint8_t command = p[offset++];
        int rc = command_valid(command, p + offset, n - offset);
        if (!rc) rc = branch < 0 ? ERR_UAV_OFFLINE :
            forward_command(s, branch, (int)(c - s->clients), command, seq, p + offset, n - offset);
        if (rc) {
            if (branch < 0) error_reply(s, c, seq, rc, "unknown UAV ID");
            else {
                pending_t failed = {.owner = (int)(c - s->clients), .branch = branch, .user_seq = seq, .type = command};
                ack_user(s, &failed, NULL, rc);
            }
        }
        return;
    }
    /* Each command selects one destination, never inferred from subscriptions or availability. */
    unsigned targets = 2; /* Legacy/unwrapped commands are simulation-only. */
    if (type == ROUTED_COMMAND) {
        if (n < 2 || p[0] < 1 || p[0] > 2 ||
            !((p[1] >= CMD_TAKEOFF && p[1] <= CMD_SET_MODE) || p[1] == CMD_CALIB))
            goto bad_payload;
        targets = p[0];
        type = p[1];
        p += 2;
        n -= 2;
    }
    if (type == CMD_CALIB && targets != 1) {
        error_reply(s, c, seq, ERR_BAD_FRAME, "calibration targets real UAV only");
        return;
    }
    if ((type >= CMD_TAKEOFF && type <= CMD_SET_MODE) || type == CMD_CALIB) {
        int rc = command_valid(type, p, n);
        if (rc) { error_reply(s, c, seq, rc, "command rejected"); return; }
        /* Strip the User envelope: real ESP32 receives its unchanged v1 command. */
        for (int branch = 0; branch < 2; branch++) {
            if (!(targets & (1u << branch))) continue;
            rc = forward_command(s, branch, (int)(c - s->clients), type, seq, p, n);
            if (rc) {
                pending_t failed = {.owner = (int)(c - s->clients), .branch = branch,
                                    .user_seq = seq, .type = type};
                ack_user(s, &failed, NULL, rc);
            }
        }
        return;
    }
    if (type == CMD_ACK || type == TELEMETRY) {
        error_reply(s, c, seq, ERR_UNAUTHORIZED, "USER role");
        return;
    }
    if (type == SUBSCRIBE) {
        if (n != 5 || get_u32(p) > (uint32_t)s->drone_count || p[4] > 20 ||
            (get_u32(p) && !s->drones[get_u32(p) - 1].id[0]))
            goto bad_payload;
        c->subscribed = 1;
        c->rate = p[4];
        c->subscription = (int)get_u32(p) - 1;
        memset(c->last_push, 0, sizeof(c->last_push));
        return;
    }
    if (type == UNSUBSCRIBE) {
        if (n)
            goto bad_payload;
        c->subscribed = 0;
        return;
    }
    if (type == GET_STATUS || type == GET_HISTORY) {
        if (type == GET_STATUS ? n != 0 :
            (n != 20 || get_u64(p) > get_u64(p + 8) || get_u32(p + 16) == 0))
            goto bad_payload;
        for (int branch = 0; branch < s->drone_count; branch++) {
            drone_t *d = &s->drones[branch];
            uint8_t response[4 + 52 * 64] = {0};
            if (!d->id[0]) continue;
            if (type == GET_STATUS) {
                put_u16(response, d->client >= 0 && d->have_sample ? OK : ERR_UAV_OFFLINE);
                if (d->have_sample) {
                    sample_t *last = &d->ring[(d->ring_head + d->ring_count - 1) % RING_CAP];
                    memcpy(response + 2, last->data, 52);
                    response[54] = last->data[32];
                }
                branch_reply(s, c, branch, STATUS_RES, seq, response, 55);
                continue;
            }
            uint32_t remaining = get_u32(p + 16);
            if (remaining > RING_CAP) remaining = RING_CAP;
            size_t i = 0;
            uint16_t count;
            do {
                count = 0;
                while (i < d->ring_count && remaining && count < 64) {
                    sample_t *sample = &d->ring[(d->ring_head + i++) % RING_CAP];
                    uint64_t stamp = get_u64(sample->data);
                    if (stamp < get_u64(p) || stamp > get_u64(p + 8)) continue;
                    memcpy(response + 4 + 52 * count++, sample->data, 52);
                    remaining--;
                }
                put_u16(response + 2, count);
                branch_reply(s, c, branch, HISTORY_RES, seq, response, 4 + 52 * count);
            } while (count);
        }
        return;
    }
    error_reply(s, c, seq, ERR_UNKNOWN_TYPE, "unknown opcode");
    return;
bad_payload:
    error_reply(s, c, seq, ERR_BAD_FRAME, "invalid payload");
}
/** @brief Receive once, then extract every complete length-prefixed frame. */
static void read_client(server_t *s, client_t *c) {
    ssize_t n = recv(c->fd, c->in + c->inlen, IN_CAP - c->inlen, 0);
    if (n <= 0) {
        if (!n || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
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
    if (!c->outlen)
        return;
    ssize_t n = send(c->fd, c->out, c->outlen, MSG_NOSIGNAL);
    if (n <= 0) {
        if (!n || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            c->dead = 1;
        return;
    }
    c->outlen -= (size_t)n;
    memmove(c->out, c->out + n, c->outlen);
    if (!c->outlen) {
        free(c->out);
        c->out = NULL;
    }
    interest(s, c, EPOLL_CTL_MOD);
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
        c->accepted = time_ms(CLOCK_MONOTONIC);
        c->ip = addr.sin_addr;
        c->in = malloc(IN_CAP);
        if (!c->in || random_bytes(c->nonce, 16) || interest(s, c, EPOLL_CTL_ADD)) {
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
            get_u32(packet + 8) != 68) {
            s->bad_udp++;
            continue;
        }
        int branch;
        client_t *uav = NULL;
        for (branch = 0; branch < s->drone_count; branch++) {
            int idx = s->drones[branch].client;
            if (idx >= 0 && !s->clients[idx].dead &&
                src.sin_addr.s_addr == s->clients[idx].ip.s_addr &&
                !memcmp(packet + 12, s->clients[idx].token, 16)) {
                uav = &s->clients[idx]; break;
            }
        }
        uint8_t *p = packet + 28;
        if (!uav || !telemetry_valid(p)) { s->bad_udp++; continue; }
        drone_t *d = &s->drones[branch];
        uint32_t seq = get_u32(packet + 4), delta = seq - d->last_udp;
        if (d->have_seq && (delta == 0 || delta >= 0x80000000u)) {
            s->bad_udp++;
            continue;
        }
        if (d->have_seq && delta > 1) {
            s->lost += delta - 1;
            fprintf(stderr, "[udp] lost=%u total=%lu\n", delta - 1, s->lost);
        }
        d->last_udp = seq;
        d->have_seq = 1;
        d->have_sample = 1;
        d->last_telem = time_ms(CLOCK_MONOTONIC);
        sample_t sample = {.seq = seq};
        memcpy(sample.data, p, 52);
        if (d->ring_count == RING_CAP) {
            d->ring_head = (d->ring_head + 1) % RING_CAP;
            d->ring_count--;
        }
        d->ring[(d->ring_head + d->ring_count) % RING_CAP] = sample;
        d->ring_count++;
        storage_enqueue(&d->storage, &sample);
        for (int i = 0; i < CLIENT_MAX; i++) {
            client_t *c = &s->clients[i];
            if (c->fd >= 0 && c->role == 2 && c->subscribed &&
                (!c->rate || !c->last_push[branch] ||
                 d->last_telem - c->last_push[branch] >= 1000u / (unsigned)c->rate)) {
                branch_reply(s, c, branch, TELEMETRY_PUSH, seq, p, 52);
                c->last_push[branch] = d->last_telem;
            }
        }
        /* Report flags supplied by the UAV; the server does not fly the drone. */
        if ((p[33] & 8) && !(d->last_flags & 8))
            event_users(s, branch, 3, "LOW_BATTERY");
        if ((p[33] & 4) && !(d->last_flags & 4))
            event_users(s, branch, 4, "RTL_ACTIVE");
        d->last_flags = p[33];
    }
}
/** @brief Apply monotonic deadlines and return milliseconds to the next timer. */
static uint64_t timers(server_t *s) {
    uint64_t now = time_ms(CLOCK_MONOTONIC), next = now + 1000;
    int active_users = 0;
    for (int i = 0; i < CLIENT_MAX; i++) {
        client_t *c = &s->clients[i];
        if (c->fd < 0 || c->dead)
            continue;
        uint64_t expiry = c->role ? c->last_pong + (uint64_t)s->cfg.timeout_ms
                                  : c->accepted + (uint64_t)s->cfg.auth_ms;
        if (now >= expiry) {
            if (c->role) fprintf(stderr, "[heartbeat] timeout %s\n", c->id);
            c->dead = 1;
            continue;
        }
        if (expiry < next) next = expiry;
        if (c->role == 2) active_users++;
        if (!c->role) continue;
        if (now >= c->next_ping) {
            c->ping_seq = ++s->next_seq;
            enqueue(s, c, PING, c->ping_seq, NULL, 0);
            c->next_ping = now + (uint64_t)s->cfg.ping_ms;
        }
        if (c->next_ping < next) next = c->next_ping;
        if (c->role == 1) {
            uint64_t deadline = c->last_pong + (uint64_t)s->cfg.pong_loss_ms;
            if (now >= deadline) {
                if (!c->pong_failsafe_sent && !c->user_failsafe_sent &&
                    failsafe_send_land(s, c) == OK) {
                    c->pong_failsafe_sent = 1;
                    fprintf(stderr, "[failsafe] no PONG for %llu ms -> LAND %s\n",
                            (unsigned long long)(now - c->last_pong), c->id);
                }
            } else if (deadline < next) next = deadline;
        }
    }
    if (active_users > 0) {
        s->last_user_seen = now;
        for (int i = 0; i < CLIENT_MAX; i++) {
            client_t *c = &s->clients[i];
            if (c->fd >= 0 && !c->dead && c->role == 1)
                c->user_failsafe_sent = 0;
        }
    } else {
        uint64_t deadline = s->last_user_seen + (uint64_t)s->cfg.user_loss_ms;
        if (now >= deadline) {
            for (int i = 0; i < CLIENT_MAX; i++) {
                client_t *c = &s->clients[i];
                if (c->fd >= 0 && !c->dead && c->role == 1 &&
                    !c->user_failsafe_sent && !c->pong_failsafe_sent &&
                    failsafe_send_land(s, c) == OK) {
                    c->user_failsafe_sent = 1;
                    fprintf(stderr, "[failsafe] no USER for %llu ms -> LAND %s\n",
                            (unsigned long long)(now - s->last_user_seen), c->id);
                }
            }
        } else if (deadline < next) next = deadline;
    }
    for (int i = 0; i < PENDING_MAX; i++)
        if (s->pending[i].used) {
            if (now >= s->pending[i].expires)
                ack_user(s, &s->pending[i], NULL, ERR_BUSY);
            else if (s->pending[i].expires < next)
                next = s->pending[i].expires;
        }
    for (int branch = 0; branch < s->drone_count; branch++) {
        drone_t *d = &s->drones[branch];
        /* A connected spectator must not mask the loss of the controller. */
        if (d->controller < 0 && d->control_lost_at && d->client >= 0) {
            uint64_t deadline = d->control_lost_at + (uint64_t)s->cfg.user_loss_ms;
            if (now >= deadline) {
                client_t *c = &s->clients[d->client];
                if (c->user_failsafe_sent || c->pong_failsafe_sent)
                    d->control_lost_at = 0;
                else if (failsafe_send_land(s, c) == OK) {
                    c->user_failsafe_sent = 1;
                    d->control_lost_at = 0;
                    fprintf(stderr, "[failsafe] controller lost -> LAND %s\n", c->id);
                }
            } else if (deadline < next) next = deadline;
        }
        if (d->client >= 0 && d->have_sample && now - d->last_telem >= (uint64_t)s->cfg.timeout_ms) {
            d->have_sample = 0;
            event_users(s, branch, 5, "TELEMETRY_STALE");
        }
    }
    return next > now ? next - now : 0;
}
static int bind_socket(int type, int port) {
    int fd = socket(AF_INET, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    if (type == SOCK_STREAM && setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)))
        goto fail;
    struct sockaddr_in addr = {.sin_family = AF_INET,
                               .sin_port = htons((uint16_t)port),
                               .sin_addr = {.s_addr = INADDR_ANY}};
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) ||
        (type == SOCK_STREAM && listen(fd, 128)))
        goto fail;
    return fd;
fail:
    close(fd);
    return -1;
}
/** @brief Own all network state in one thread; drain and join storage on shutdown. */
int server_run(const char *path) {
    server_t *s = calloc(1, sizeof(*s));
    if (!s)
        return 1;
    s->ep = s->listen_fd = s->udp_fd = -1;
    s->drones[0].client = s->drones[1].client = -1;
    s->drones[0].controller = s->drones[1].controller = -1;
    int result = 1;
    for (int i = 0; i < CLIENT_MAX; i++)
        s->clients[i].fd = -1;
    if (config_load(path, &s->cfg) ||
        accounts_load(s->cfg.accounts, s->accounts, &s->account_count)) {
        fprintf(stderr, "Invalid config/accounts: %s (paths relative to working directory)\n",
                path);
        goto cleanup;
    }
    s->drone_count = 2; /* IDs 1/2 remain reserved for legacy real/simulation clients. */
    for (int i = 0; i < UAV_MAX; i++)
        s->drones[i].client = s->drones[i].controller = -1;
    for (size_t i = 0; i < s->account_count; i++) {
        account_t *a = &s->accounts[i];
        if (a->role != 1) continue;
        int branch = !strcmp(a->id, s->cfg.real_uav) ? 0 : !strcmp(a->id, s->cfg.sim_uav) ? 1 : s->drone_count++;
        drone_t *d = &s->drones[branch];
        strcpy(d->id, a->id);
        char log[512];
        int length;
        if (branch < 2) length = snprintf(log, sizeof(log), "%s%s", s->cfg.log, branch ? ".sim" : "");
        else {
            char hex[63]; size_t j;
            for (j = 0; a->id[j]; j++) snprintf(hex + 2*j, 3, "%02x", (unsigned char)a->id[j]);
            hex[2*j] = 0;
            length = snprintf(log, sizeof(log), "%s.uav-%s.csv", s->cfg.log, hex);
        }
        if (length < 0 || length >= (int)sizeof(log)) goto cleanup;
        if (storage_start(&d->storage, log)) { perror("storage"); goto cleanup; }
        d->storage_started = 1;
        fprintf(stderr, "[uav] route=%d id=%s csv=%s\n", branch + 1, d->id, log);
    }
    s->listen_fd = bind_socket(SOCK_STREAM, s->cfg.tcp_port);
    s->udp_fd = bind_socket(SOCK_DGRAM, s->cfg.udp_port);
    s->ep = epoll_create1(EPOLL_CLOEXEC);
    if (s->listen_fd < 0 || s->udp_fd < 0 || s->ep < 0) {
        perror("server sockets");
        goto cleanup;
    }
    struct epoll_event ev = {.events = EPOLLIN};
    ev.data.ptr = NULL;
    if (epoll_ctl(s->ep, EPOLL_CTL_ADD, s->listen_fd, &ev))
        goto cleanup;
    ev.data.ptr = s;
    if (epoll_ctl(s->ep, EPOLL_CTL_ADD, s->udp_fd, &ev))
        goto cleanup;
    fprintf(stderr, "[server] TCP=%d UDP=%d epoll + storage thread\n", s->cfg.tcp_port,
            s->cfg.udp_port);
    s->last_user_seen = time_ms(CLOCK_MONOTONIC);
    result = 0;
    while (!server_stop_requested) {
        if (server_reload_requested) {
            server_reload_requested = 0;
            config_t cfg;
            if (config_load(path, &cfg))
                fprintf(stderr, "[reload] rejected invalid configuration\n");
            else {
                if (cfg.tcp_port != s->cfg.tcp_port || cfg.udp_port != s->cfg.udp_port ||
                    strcmp(cfg.log, s->cfg.log) || strcmp(cfg.accounts, s->cfg.accounts) ||
                    strcmp(cfg.real_uav, s->cfg.real_uav) || strcmp(cfg.sim_uav, s->cfg.sim_uav))
                    fprintf(stderr, "[reload] ports/log/accounts require restart; timer "
                                    "settings reloaded\n");
                s->cfg.ping_ms = cfg.ping_ms;
                s->cfg.timeout_ms = cfg.timeout_ms;
                s->cfg.auth_ms = cfg.auth_ms;
                s->cfg.command_ms = cfg.command_ms;
                s->cfg.user_loss_ms = cfg.user_loss_ms;
                s->cfg.pong_loss_ms = cfg.pong_loss_ms;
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
            void *source = events[i].data.ptr;
            if (!source) { accept_clients(s); continue; }
            if (source == s) { receive_udp(s); continue; }
            client_t *c = source;
            if (c->dead) continue;
            if (events[i].events & EPOLLIN) read_client(s, c);
            if (!c->dead && (events[i].events & EPOLLOUT)) write_client(s, c);
            if (events[i].events & (EPOLLERR | EPOLLHUP | EPOLLRDHUP)) c->dead = 1;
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
    for (int branch = 0; branch < s->drone_count; branch++)
        if (s->drones[branch].storage_started && storage_stop(&s->drones[branch].storage)) result = 1;
    fprintf(stderr, "[server] stopped lost=%lu bad_udp=%lu\n", s->lost, s->bad_udp);
    free(s);
    return result;
}
