#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>

#include "config.h"
#include "protocol.h"
#include "net.h"
#include "sha256_util.h"
#include "mav_bridge.h"

typedef struct
{
    int fd;
    uint8_t in[IN_CAP];
    size_t inlen;
} conn_t;

static conn_t g_srv;
static frame_hdr_t g_goto_request;
static uint64_t g_goto_deadline;
static int g_udp_srv = -1;
static int g_epfd = -1;
static int g_timerfd = -1;
static uint32_t g_tx_seq = 0;
static uint64_t g_last_ping_ms = 0;
static const char *g_device_id;
static const char *g_secret;
static const char *g_salt_hex;
static uint8_t g_token[SESSION_TOKEN_LEN];

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL;
}

static int epoll_add(int fd, uint32_t mask)
{
    struct epoll_event ev = {.events = mask, .data.fd = fd};
    return epoll_ctl(g_epfd, EPOLL_CTL_ADD, fd, &ev);
}

static int send_frame_tcp(uint8_t mt, uint32_t seq, const uint8_t *pl, uint32_t plen)
{
    uint8_t buf[FRAME_HDR_LEN + 2048];
    if (plen > sizeof(buf) - FRAME_HDR_LEN)
        return -1;
    frame_pack(buf, mt, seq, plen);
    if (plen)
        memcpy(buf + FRAME_HDR_LEN, pl, plen);
    return (int)net_send_all(g_srv.fd, buf, FRAME_HDR_LEN + plen);
}

static int send_frame_udp(uint8_t mt, const uint8_t *pl, uint32_t plen)
{
    uint8_t buf[FRAME_HDR_LEN + 1024];
    if (plen > sizeof(buf) - FRAME_HDR_LEN - SESSION_TOKEN_LEN)
        return -1;
    frame_pack(buf, mt, ++g_tx_seq, SESSION_TOKEN_LEN + plen);
    memcpy(buf + FRAME_HDR_LEN, g_token, SESSION_TOKEN_LEN);
    if (plen)
        memcpy(buf + FRAME_HDR_LEN + SESSION_TOKEN_LEN, pl, plen);
    return (int)send(g_udp_srv, buf, FRAME_HDR_LEN + SESSION_TOKEN_LEN + plen, MSG_NOSIGNAL);
}

/* -------- Auth (blocking, trước event loop) -------- */
static int recv_all_blocking(int fd, void *buf, size_t n, int tmo_ms)
{
    uint8_t *p = buf;
    size_t got = 0;
    while (got < n)
    {
        struct pollfd pf = {.fd = fd, .events = POLLIN};
        if (poll(&pf, 1, tmo_ms) <= 0)
            return -1;
        ssize_t r = recv(fd, p + got, n - got, 0);
        if (r < 0)
        {
            if (errno == EAGAIN || errno == EINTR)
                continue;
            return -1;
        }
        if (r == 0)
            return -1;
        got += (size_t)r;
    }
    return 0;
}

static int do_auth(int fd)
{
    uint8_t hdr[FRAME_HDR_LEN];
    frame_hdr_t h;

    if (recv_all_blocking(fd, hdr, sizeof(hdr), 5000) < 0)
        return -1;
    if (frame_unpack(hdr, sizeof(hdr), &h) < 0)
        return -2;
    if (h.msg_type != MT_AUTH_CHALLENGE || h.payload_len != NONCE_LEN)
        return -3;

    uint8_t nonce[NONCE_LEN];
    if (recv_all_blocking(fd, nonce, sizeof(nonce), 5000) < 0)
        return -4;

    uint8_t salt[16], key[DIGEST_LEN], digest[DIGEST_LEN];
    if (strlen(g_salt_hex) != 32 || strspn(g_salt_hex, "0123456789abcdefABCDEF") != 32)
        return -5;
    for (size_t i = 0; i < sizeof(salt); i++)
        if (sscanf(g_salt_hex + 2*i, "%2hhx", &salt[i]) != 1)
            return -5;
    sha256_concat(salt, sizeof(salt), g_secret, strlen(g_secret), key);
    sha256_concat(nonce, NONCE_LEN, key, sizeof(key), digest);

    uint8_t pl[2 + 255 + DIGEST_LEN];
    size_t idl = strlen(g_device_id);
    if (!idl || idl > 31)
        return -5;
    pl[0] = ROLE_UAV;
    pl[1] = (uint8_t)idl;
    memcpy(pl + 2, g_device_id, idl);
    memcpy(pl + 2 + idl, digest, DIGEST_LEN);
    uint32_t plen = (uint32_t)(2 + idl + DIGEST_LEN);

    uint8_t out[FRAME_HDR_LEN + sizeof(pl)];
    frame_pack(out, MT_AUTH_REQ, ++g_tx_seq, plen);
    memcpy(out + FRAME_HDR_LEN, pl, plen);
    if (net_send_all(fd, out, FRAME_HDR_LEN + plen) < 0)
        return -6;

    if (recv_all_blocking(fd, hdr, sizeof(hdr), 5000) < 0)
        return -7;
    if (frame_unpack(hdr, sizeof(hdr), &h) < 0)
        return -8;
    if (h.msg_type != MT_AUTH_RES || h.seq != g_tx_seq)
        return -9;

    uint8_t resp[2 + SESSION_TOKEN_LEN];
    if (h.payload_len < 2 || h.payload_len > sizeof(resp))
        return -10;
    if (recv_all_blocking(fd, resp, h.payload_len, 5000) < 0)
        return -11;

    uint16_t status = get_u16(resp, 0);
    if (status != 0)
    {
        fprintf(stderr, "[auth] server từ chối, status=%u\n", status);
        return -12;
    }
    if (h.payload_len != sizeof(resp))
        return -13;
    memcpy(g_token, resp + 2, sizeof(g_token));
    fprintf(stderr, "[auth] OK id=%s\n", g_device_id);
    return 0;
}

/* -------- Xử lý lệnh từ server -------- */
static void send_cmd_ack(const frame_hdr_t *req, uint16_t status)
{
    uint8_t pl[7];
    put_u16(pl, 0, status);
    pl[2] = req->msg_type;
    put_u32(pl, 3, req->seq);
    send_frame_tcp(MT_CMD_ACK, req->seq, pl, sizeof(pl));
}

static void handle_msg(const frame_hdr_t *h, const uint8_t *p)
{
    switch (h->msg_type)
    {
    case MT_PING:
        if (h->payload_len != 0)
            break;
        g_last_ping_ms = now_ms();
        send_frame_tcp(MT_PONG, h->seq, NULL, 0);
        break;

    case MT_CMD_TAKEOFF:
    {
        if (!(mav_get_state()->flags & 1) || !mav_is_landed()) { send_cmd_ack(h, 12); break; }
        /* Match CONFIG_UAV_TAKEOFF_CM=50 in current ESP32 firmware. */
        mav_send_takeoff(50);
        send_cmd_ack(h, 0);
        break;
    }
    case MT_CMD_LAND:
        mav_send_land();
        send_cmd_ack(h, 0);
        break;

    case MT_CMD_RTL:
        mav_send_rtl();
        send_cmd_ack(h, 0);
        break;

    case MT_CMD_ARM:
        if (!mav_is_landed()) { send_cmd_ack(h, 12); break; }
        mav_send_hold_mode(); /* đảm bảo không ở MISSION mode */
        mav_send_heartbeat(); /* refresh gcs_connection_lost ngay trước arm */
        mav_send_arm(!(mav_get_state()->flags & 1)); /* ESP32 ARM toggles. */
        send_cmd_ack(h, 0);
        break;
    case MT_CMD_GOTO:
        if (h->payload_len != 12) { send_cmd_ack(h, 7); break; }
        if (g_goto_deadline) { send_cmd_ack(h, 12); break; }
        {
            int rc = mav_send_goto(get_i32(p, 0), get_i32(p, 4), get_i32(p, 8));
            if (rc) send_cmd_ack(h, (uint16_t)rc);
            else { g_goto_request = *h; g_goto_deadline = now_ms() + 2000; }
        }
        break;

    case MT_CMD_SET_MODE:
        if (h->payload_len >= 1)
        {
            mav_send_set_mode(p[0]);
            send_cmd_ack(h, 0);
        }
        else
            send_cmd_ack(h, 1);
        break;

    case MT_CMD_WAYPOINT:
    {
        if (h->payload_len < 2)
        {
            send_cmd_ack(h, 1);
            break;
        }
        uint16_t count = get_u16(p, 0);
        if (count == 0 || count > MAX_WAYPOINTS ||
            h->payload_len < 2u + (uint32_t)count * 20u)
        {
            send_cmd_ack(h, 1);
            break;
        }
        waypoint_t wps[MAX_WAYPOINTS];
        const uint8_t *wp = p + 2;
        for (uint16_t i = 0; i < count; i++, wp += 20)
        {
            wps[i].lat_e7 = get_i32(wp, 0);
            wps[i].lon_e7 = get_i32(wp, 4);
            wps[i].alt_cm = get_i32(wp, 8);
            wps[i].hold_ms = get_u16(wp, 12);
            wps[i].action = get_u16(wp, 14);
            wps[i].radius_cm = get_i32(wp, 16);
        }
        mav_mission_upload(wps, count);
        send_cmd_ack(h, 0);
        break;
    }

    default:
        fprintf(stderr, "[srv] msg_type không hỗ trợ: 0x%02x\n", h->msg_type);
        break;
    }
}

static int process_frames(void)
{
    size_t off = 0;
    while (g_srv.inlen - off >= FRAME_HDR_LEN)
    {
        frame_hdr_t h;
        if (frame_unpack(g_srv.in + off, g_srv.inlen - off, &h) != 0)
            return -1;
        if (g_srv.inlen - off < FRAME_HDR_LEN + h.payload_len)
            break;
        handle_msg(&h, g_srv.in + off + FRAME_HDR_LEN);
        off += FRAME_HDR_LEN + h.payload_len;
    }
    memmove(g_srv.in, g_srv.in + off, g_srv.inlen - off);
    g_srv.inlen -= off;
    return g_srv.inlen == IN_CAP ? -1 : 0;
}

static int on_server_readable(void)
{
    ssize_t n = recv(g_srv.fd, g_srv.in + g_srv.inlen, IN_CAP - g_srv.inlen, 0);
    if (n < 0)
        return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
    if (n == 0)
        return -1;
    g_srv.inlen += (size_t)n;
    return process_frames();
}

static void local_rtl(const char *why)
{
    if (mav_get_state()->flags & 1) {
        fprintf(stderr, "[failsafe] %s → RTL cục bộ\n", why);
        mav_send_rtl();
    } else {
        fprintf(stderr, "[failsafe] %s (đang DISARM, không gửi RTL)\n", why);
    }
}

static void on_timer(void)
{
    uint64_t expir;
    (void)!read(g_timerfd, &expir, sizeof(expir));

    static uint64_t last_hb_ms = 0;
    uint64_t now = now_ms();

    /* Heartbeat MAVLink 1 Hz → PX4 KHÔNG còn gcs_connection_lost */
    if (now - last_hb_ms >= 1000)
    {
        mav_send_heartbeat();
        last_hb_ms = now;
    }

    if (g_goto_deadline) {
        int result = mav_goto_result();
        if (result >= 0 || now >= g_goto_deadline) {
            send_cmd_ack(&g_goto_request, result >= 0 ? (uint16_t)result : 12);
            g_goto_deadline = 0;
        }
    }
    uint8_t tele[TELEMETRY_PAYLOAD_LEN];
    mav_build_telemetry_payload(tele);
    send_frame_udp(MT_TELEMETRY, tele, TELEMETRY_PAYLOAD_LEN);
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);

    g_device_id = (argc > 1) ? argv[1] : "uav01-sim";
    g_secret = (argc > 2) ? argv[2] : "sim-demo";
    const char *srv_host = (argc > 3) ? argv[3] : "127.0.0.1";
    const char *srv_tcp = (argc > 4) ? argv[4] : "8080";
    const char *srv_udp = (argc > 5) ? argv[5] : "8081";
    const char *px4_host = (argc > 6) ? argv[6] : "127.0.0.1";
    const char *px4_bind_port = (argc > 7) ? argv[7] : "14540";
    g_salt_hex = (argc > 8) ? argv[8] : "00112233445566778899aabbccddeeff";
    char px4_remote_default[16];
    snprintf(px4_remote_default, sizeof(px4_remote_default), "%d", atoi(px4_bind_port) + 40);
    const char *px4_remote_port = (argc > 9) ? argv[9] : px4_remote_default;

    fprintf(stderr, "uav_bridge id=%s srv=%s:%s(udp %s) px4=%s bind:%s remote:%s\n",
            g_device_id, srv_host, srv_tcp, srv_udp, px4_host,
            px4_bind_port, px4_remote_port);

    /* 1) TCP connect + auth (blocking) */
    g_srv.fd = net_tcp_connect(srv_host, srv_tcp);
    if (g_srv.fd < 0)
    {
        perror("tcp_connect");
        return 1;
    }
    if (net_wait_connected(g_srv.fd, 5000) < 0)
    {
        perror("tcp connect");
        return 1;
    }
    if (do_auth(g_srv.fd) < 0)
    {
        fprintf(stderr, "auth failed\n");
        return 1;
    }

    /* 2) UDP to server (telemetry) */
    g_udp_srv = net_udp_connected(srv_host, srv_udp);
    if (g_udp_srv < 0)
    {
        perror("udp_connect");
        return 1;
    }

    /* 3) MAVLink socket tới PX4 */
    if (mav_init(px4_host, px4_bind_port, px4_remote_port) < 0)
    {
        perror("mav_init");
        return 1;
    }

    /* 4) Non-blocking */
    net_set_nonblock(g_srv.fd);
    net_set_nonblock(g_udp_srv);
    net_set_nonblock(mav_fd());

    /* 5) Timer 20 Hz */
    g_timerfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    struct itimerspec its = {
        .it_interval = {.tv_sec = 0, .tv_nsec = (long)TELEMETRY_PERIOD_MS * 1000000L},
        .it_value = {.tv_sec = 0, .tv_nsec = (long)TELEMETRY_PERIOD_MS * 1000000L},
    };
    timerfd_settime(g_timerfd, 0, &its, NULL);

    /* 6) epoll */
    g_epfd = epoll_create1(EPOLL_CLOEXEC);
    epoll_add(g_srv.fd, EPOLLIN);
    epoll_add(mav_fd(), EPOLLIN);
    epoll_add(g_timerfd, EPOLLIN);

    g_last_ping_ms = now_ms();
    /* PX4 onboard UDP link only learns the partner after receiving a packet. */
    mav_send_heartbeat();
    fprintf(stderr, "[main] UAV bridge up\n");

    /* 7) Event loop */
    struct epoll_event evs[8];
    for (;;)
    {
        int n = epoll_wait(g_epfd, evs, 8, 500);
        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            perror("epoll_wait");
            break;
        }
        for (int i = 0; i < n; i++)
        {
            int fd = evs[i].data.fd;
            if (fd == g_srv.fd)
            {
                if (on_server_readable() < 0)
                {
                    fprintf(stderr, "[srv] closed/bad\n");
                    local_rtl("mất kết nối server");
                    goto out;
                }
            }
            else if (fd == mav_fd())
            {
                mav_poll();
            }
            else if (fd == g_timerfd)
            {
                on_timer();
            }
        }
        /* Watchdog: server im lặng quá lâu → RTL (failsafe) */
        if (now_ms() - g_last_ping_ms > WATCHDOG_TIMEOUT_MS)
        {
            local_rtl("watchdog: mất PING từ server");
            g_last_ping_ms = now_ms(); /* tránh spam RTL mỗi 500 ms */
        }
    }
out:
    close(g_srv.fd);
    close(g_udp_srv);
    close(mav_fd());
    close(g_epfd);
    close(g_timerfd);
    return 0;
}
