#include "uav_link.h"
#include "sdkconfig.h"
#include <errno.h>
#include <assert.h>
#include <stdlib.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "mbedtls/md.h"

#define MAX_PAYLOAD 1002 /* largest supported mission: 2 + 50*20 */
#define LINK_TIMEOUT_MS 6000
#define LINK_WEAK_MS 4500 /* >2 missed 2 s PINGs: local failsafe landing */
static const char *TAG = "UAV_LINK";
static EventGroupHandle_t wifi_events;
static uint32_t ip_generation;
static uint64_t now_ms(void) { return esp_timer_get_time() / 1000ULL; }
static uint16_t u16(const uint8_t *p) { return (uint16_t)p[0] << 8 | p[1]; }
static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static void put16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
static void put32(uint8_t *p, uint32_t v) {
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}
static void header(uint8_t *p, uint8_t type, uint32_t seq, uint32_t size) {
    put16(p, 0xbeef); p[2] = 1; p[3] = type;
    put32(p + 4, seq); put32(p + 8, size);
}
static int send_frame(int fd, uint8_t type, uint32_t seq, const void *p, size_t n) {
    uint8_t frame[12 + 66]; /* AUTH_REQ <=65, ACK=7, PONG=0 */
    if (n > sizeof(frame) - 12) return -1;
    header(frame, type, seq, n);
    if (n) memcpy(frame + 12, p, n);
    size_t sent = 0;
    uint64_t deadline = now_ms() + 300;
    while (sent < n + 12 && now_ms() < deadline) {
        int count = send(fd, frame + sent, n + 12 - sent, 0);
        if (count > 0) sent += count;
        else if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            /* A full lwIP send buffer is temporary, not a disconnected peer. */
            if (errno != EINTR) {
                fd_set writes; FD_ZERO(&writes); FD_SET(fd, &writes);
                struct timeval wait = {.tv_usec = 20000};
                int ready = select(fd + 1, NULL, &writes, NULL, &wait);
                if (ready < 0 && errno != EINTR) return -1;
            }
            continue;
        }
        else return -1;
    }
    return sent == n + 12 ? 0 : -1;
}
static int receive_exact(int fd, uint8_t *p, size_t n, uint64_t deadline) {
    size_t used = 0;
    while (used < n && now_ms() < deadline) {
        int count = recv(fd, p + used, n - used, 0);
        if (count > 0) used += count;
        else if (!count) return -1;
        else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) return -1;
    }
    return used == n ? 0 : -1;
}
static int receive_frame(int fd, uint8_t *h, uint8_t *p, size_t capacity) {
    uint64_t deadline = now_ms() + 4500;
    if (receive_exact(fd, h, 12, deadline) || u16(h) != 0xbeef || h[2] != 1 ||
        u32(h + 8) > capacity) return -1;
    return receive_exact(fd, p, u32(h + 8), deadline);
}
static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static int authenticate(int fd, uint8_t token[16]) {
    uint8_t h[12], p[66], material[48], digest[32];
    const char *key = CONFIG_UAV_KEY_HEX, *id = CONFIG_UAV_DEVICE_ID;
    size_t id_len = strlen(id);
    if (!id_len || id_len > 31 || strlen(key) != 64) return -1;
    if (receive_frame(fd, h, p, sizeof(p)) || h[3] != 1 || u32(h + 8) != 16) return -1;
    memcpy(material, p, 16);
    for (size_t i = 0; i < 32; ++i) {
        int hi = hex_digit(key[2*i]), lo = hex_digit(key[2*i+1]);
        if (hi < 0 || lo < 0) return -1;
        material[16+i] = (hi << 4) | lo;
    }
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!md || mbedtls_md(md, material, sizeof(material), digest)) return -1;
    memset(material, 0, sizeof(material));
    p[0] = 1; p[1] = id_len;
    memcpy(p + 2, id, id_len);
    memcpy(p + 2 + id_len, digest, 32);
    if (send_frame(fd, 2, 1, p, 34 + id_len) || receive_frame(fd, h, p, sizeof(p)) ||
        h[3] != 3 || u32(h + 4) != 1 || u32(h + 8) != 18 || u16(p)) return -1;
    memcpy(token, p + 2, 16);
    return 0;
}
static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg; (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "Wi-Fi disconnected; reconnecting");
        xEventGroupClearBits(wifi_events, 1);
        uav_link_alive(false);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        __atomic_add_fetch(&ip_generation, 1, __ATOMIC_RELAXED);
        xEventGroupSetBits(wifi_events, 1);
    }
}
static int connect_server(struct sockaddr_in *address) {
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *result = NULL;
    if (getaddrinfo(CONFIG_UAV_SERVER_HOST, NULL, &hints, &result)) return -1;
    memcpy(address, result->ai_addr, sizeof(*address));
    freeaddrinfo(result);
    address->sin_port = htons(CONFIG_UAV_SERVER_TCP_PORT);
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -1;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) goto fail;
    if (connect(fd, (struct sockaddr *)address, sizeof(*address)) < 0) {
        if (errno != EINPROGRESS) goto fail;
        fd_set writes; FD_ZERO(&writes); FD_SET(fd, &writes);
        struct timeval wait = {.tv_sec = 3};
        int error = 0; socklen_t size = sizeof(error);
        if (select(fd + 1, NULL, &writes, NULL, &wait) <= 0 ||
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) || error) goto fail;
    }
    if (fcntl(fd, F_SETFL, flags) < 0) goto fail;
    struct timeval timeout = {.tv_usec = 200000};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout))) goto fail;
    return fd;
fail:
    close(fd);
    return -1;
}
static int session_error(const char *reason) {
    ESP_LOGW(TAG, "Session ended: %s (errno=%d)", reason, errno);
    return -1;
}
/* Network-only samples do not implement hardware calibration. */
__attribute__((weak)) bool uav_calibration_result(uint16_t *status) {
    (void)status;
    return false;
}
__attribute__((weak)) void uav_link_connected(void) {}
__attribute__((weak)) void uav_status_led_blink(unsigned count) { (void)count; }
__attribute__((weak)) void uav_link_weak_heartbeat(void) {}
static int send_ack(int tcp, uint8_t type, uint32_t seq, uint16_t status) {
    uint8_t ack[7];
    put16(ack, status); ack[2] = type; put32(ack + 3, seq);
    return send_frame(tcp, 0x17, seq, ack, sizeof(ack));
}
static int session(int tcp, int udp, struct sockaddr_in address, const uint8_t token[16], uint32_t generation) {
    uint8_t rx[12 + MAX_PAYLOAD], packet[80];
    size_t used = 0;
    uint32_t telem_seq = 0;
    uint64_t last_ping = now_ms(), next_sample = 0;
    uint64_t partial_since = 0;
    uint64_t last_udp_warning = 0;
    unsigned udp_dropped = 0;
    bool calibration_pending = false;
    uint32_t calibration_seq = 0;
    bool weak_notified = false;
    address.sin_port = htons(CONFIG_UAV_SERVER_UDP_PORT);
    while ((xEventGroupGetBits(wifi_events) & 1) &&
           generation == __atomic_load_n(&ip_generation, __ATOMIC_RELAXED) &&
           now_ms() - last_ping < LINK_TIMEOUT_MS) {
        uav_link_alive(true);
        uint64_t now = now_ms();
        uint32_t wait_ms = 20;
        if (now < next_sample) {
            uint64_t remaining = next_sample - now;
            if (remaining < wait_ms) wait_ms = (uint32_t)remaining;
        } else {
            wait_ms = 0; /* telemetry sample is due */
        }
        fd_set reads; FD_ZERO(&reads); FD_SET(tcp, &reads);
        struct timeval wait = {.tv_usec = wait_ms * 1000};
        int ready = select(tcp + 1, &reads, NULL, NULL, &wait);
        if (ready < 0) { if (errno == EINTR) continue; return session_error("TCP select"); }
        if (ready) {
            int count = recv(tcp, rx + used, sizeof(rx) - used, 0);
            if (count < 0) {
                if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
                return session_error("TCP receive");
            }
            if (!count) return session_error("server closed TCP");
            if (!used) partial_since = now_ms();
            used += count;
            while (used >= 12) {
                uint32_t n = u32(rx + 8), seq = u32(rx + 4);
                if (u16(rx) != 0xbeef || rx[2] != 1 || n > MAX_PAYLOAD)
                    return session_error("invalid TCP frame");
                if (used < 12 + n) break;
                uint8_t type = rx[3];
                if (type == 0x30 && !n) {
                    if (send_frame(tcp, 0x31, seq, NULL, 0)) return session_error("send PONG");
                    last_ping = now_ms();
                } else if ((type >= 0x10 && type <= 0x16) || type == 0x18) {
                    uint16_t status = type == 0x18 && calibration_pending ? 12 : uav_command(type, rx + 12, n);
                    if (type == 0x18 && status == UAV_COMMAND_PENDING) {
                        calibration_pending = true;
                        calibration_seq = seq;
                    } else if (send_ack(tcp, type, seq, status)) return session_error("send ACK");
                } else {
                    /* This connection must only receive server heartbeats/commands. */
                    ESP_LOGW(TAG, "Unexpected server opcode=0x%02x length=%lu", type, (unsigned long)n);
                    return session_error("unexpected TCP message");
                }
                used -= 12 + n;
                memmove(rx, rx + 12 + n, used);
                partial_since = used ? now_ms() : 0;
            }
        }
        if (used && now_ms() - partial_since > 4500) return session_error("partial TCP frame timeout");
        uint64_t hb_now = now_ms();
        if (!weak_notified && hb_now - last_ping >= LINK_WEAK_MS) {
            weak_notified = true;
            uav_link_weak_heartbeat();
        } else if (weak_notified && hb_now - last_ping < LINK_WEAK_MS) {
            weak_notified = false;
        }
        uint16_t calibration_status;
        /* Consume stale results too, if a previous TCP session ended mid-calib. */
        if (uav_calibration_result(&calibration_status) && calibration_pending) {
            if (send_ack(tcp, 0x18, calibration_seq, calibration_status)) return session_error("send calibration ACK");
            calibration_pending = false;
        }
        uint64_t tx_now = now_ms();
        if (tx_now >= next_sample) {
            header(packet, 0x20, ++telem_seq, 68);
            memcpy(packet + 12, token, 16);
            uav_telemetry(packet + 28);
            if (sendto(udp, packet, sizeof(packet), 0, (struct sockaddr *)&address, sizeof(address)) != sizeof(packet)) {
                /* Telemetry is best-effort. Losing one UDP sample must not tear
                 * down authenticated control/heartbeat TCP (e.g. lwIP ENOMEM). */
                udp_dropped++;
                if (udp_dropped == 1 || now_ms() - last_udp_warning >= 5000) {
                    ESP_LOGW(TAG, "UDP telemetry send failed errno=%d dropped=%u; TCP retained", errno, udp_dropped);
                    last_udp_warning = now_ms();
                }
            }
            next_sample += 50;
            if (next_sample <= tx_now) next_sample = tx_now + 50;
        }
    }
    if (!(xEventGroupGetBits(wifi_events) & 1))
        return session_error("Wi-Fi unavailable");
    if (generation != __atomic_load_n(&ip_generation, __ATOMIC_RELAXED))
        return session_error("Wi-Fi IP changed");
    return session_error("server heartbeat timeout");
}
static void network_task(void *arg) {
    (void)arg;
    unsigned backoff_ms = 1000;
    while (1) {
        xEventGroupWaitBits(wifi_events, 1, pdFALSE, pdTRUE, portMAX_DELAY);
        uint32_t generation = __atomic_load_n(&ip_generation, __ATOMIC_RELAXED);
        struct sockaddr_in address;
        uint8_t token[16];
        int tcp = connect_server(&address), udp = -1;
        if (tcp >= 0 && !authenticate(tcp, token)) {
            uav_status_led_blink(2);
            uav_link_connected();
            udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (udp >= 0) {
                /* Do not let telemetry congestion stall TCP heartbeat/ACK. */
                int flags = fcntl(udp, F_GETFL, 0);
                if (flags >= 0 && !fcntl(udp, F_SETFL, flags | O_NONBLOCK)) {
                    ESP_LOGI(TAG, "Authenticated as %s; telemetry 20 Hz", CONFIG_UAV_DEVICE_ID);
                    uint64_t started = now_ms();
                    session(tcp, udp, address, token, generation);
                    if (now_ms() - started >= LINK_TIMEOUT_MS) backoff_ms = 1000;
                }
            }
        }
        uav_link_alive(false);
        if (tcp >= 0) close(tcp);
        if (udp >= 0) close(udp);
        memset(token, 0, sizeof(token));
        ESP_LOGW(TAG, "Disconnected; retry in %u ms", backoff_ms);
        vTaskDelay(pdMS_TO_TICKS(backoff_ms));
        if (backoff_ms < 8000) backoff_ms *= 2;
    }
}
void uav_link_start(void) {
    wifi_events = xEventGroupCreate();
    if (!wifi_events) abort();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    if (!esp_netif_create_default_wifi_sta()) abort();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));
    wifi_config_t config = {0};
    size_t ssid_len = strlen(CONFIG_UAV_WIFI_SSID), pass_len = strlen(CONFIG_UAV_WIFI_PASSWORD);
    if (!ssid_len || ssid_len > sizeof(config.sta.ssid) || pass_len >= sizeof(config.sta.password)) abort();
    memcpy(config.sta.ssid, CONFIG_UAV_WIFI_SSID, ssid_len);
    memcpy(config.sta.password, CONFIG_UAV_WIFI_PASSWORD, pass_len);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();
    if (xTaskCreate(network_task, "uav_v1", 6144, NULL, 4, NULL) != pdPASS) abort();
}
