#include "tcp_server.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

// Chuyển đổi float giữa Big-Endian (Network) và Host
float ntohf(float val) {
    uint32_t tmp;
    memcpy(&tmp, &val, sizeof(tmp));
    tmp = ntohl(tmp);
    float res;
    memcpy(&res, &tmp, sizeof(res));
    return res;
}

float htonf(float val) {
    uint32_t tmp;
    memcpy(&tmp, &val, sizeof(tmp));
    tmp = htonl(tmp);
    float res;
    memcpy(&res, &tmp, sizeof(res));
    return res;
}

// Đọc chính xác num_bytes từ TCP socket
int recv_exact(int sock_fd, void *buffer, size_t num_bytes) {
    size_t total = 0;
    char *ptr = (char *)buffer;
    while (total < num_bytes) {
        ssize_t n = recv(sock_fd, ptr + total, num_bytes - total, 0);
        if (n <= 0) return -1;
        total += n;
    }
    return 0;
}

// Gửi gói tin nhị phân chuẩn Header + Payload
static int send_message(int sock_fd, uint8_t msg_type, uint8_t status, const void *payload, uint32_t payload_len) {
    MessageHeader hdr;
    hdr.magic = htons(SYNC_MAGIC);
    hdr.msg_type = msg_type;
    hdr.status = status;
    hdr.payload_len = htonl(payload_len);

    if (send(sock_fd, &hdr, sizeof(MessageHeader), 0) < 0) return -1;
    if (payload_len > 0 && payload != NULL) {
        if (send(sock_fd, payload, payload_len, 0) < 0) return -1;
    }
    return 0;
}

// Luồng phát Telemetry UDP 20Hz (50ms)
static void *uav_telemetry_thread(void *arg) {
    TcpServer *server = (TcpServer *)arg;
    uint32_t count = 0;
    struct timespec start_time;
    clock_gettime(CLOCK_MONOTONIC, &start_time);

    printf("[UDP] Kích hoạt luồng phát Telemetry 20Hz tới cổng %d...\n", server->udp_port);

    while (server->running) {
        usleep(50000); // 50ms = 20Hz

        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        uint32_t elapsed_ms = (uint32_t)((now.tv_sec - start_time.tv_sec) * 1000 + 
                                         (now.tv_nsec - start_time.tv_nsec) / 1000000);

        pthread_mutex_lock(&server->lock);
        SimpleDrone *d = &server->drone;

        // 1. Cập nhật vị trí di chuyển theo mục tiêu
        if (d->has_target) {
            float d_lat = d->target_lat - d->lat;
            float d_lon = d->target_lon - d->lon;
            float dist = sqrtf(d_lat * d_lat + d_lon * d_lon);

            if (dist < 0.00002f) {
                // Đã tới mục tiêu
                d->lat = d->target_lat;
                d->lon = d->target_lon;
                d->speed = 0.0f;
                d->has_target = false;
                if (d->flight_mode == FLIGHT_MODE_AUTO_RTL) {
                    d->target_alt = 0.0f; // Về tới trạm gốc thì hạ cánh
                }
            } else {
                // Di chuyển một bước nhỏ về phía mục tiêu
                float step = (dist < 0.000015f) ? dist : 0.000015f;
                d->lat += (d_lat / dist) * step;
                d->lon += (d_lon / dist) * step;
                d->speed = 1.5f;

                float yaw_deg = atan2f(d_lon, d_lat) * 180.0f / 3.14159f;
                if (yaw_deg < 0.0f) yaw_deg += 360.0f;
                d->yaw = yaw_deg;
            }
        }

        // 2. Cập nhật độ cao
        if (d->alt < d->target_alt) {
            d->alt += 0.1f;
            if (d->alt > d->target_alt) d->alt = d->target_alt;
        } else if (d->alt > d->target_alt) {
            d->alt -= 0.1f;
            if (d->alt < d->target_alt) d->alt = d->target_alt;
        }

        if (d->target_alt == 0.0f && d->alt == 0.0f && !d->has_target) {
            if (d->flight_mode != FLIGHT_MODE_IDLE) {
                d->flight_mode = FLIGHT_MODE_LANDED;
            }
        }

        // 3. Tiêu hao pin khi đang bay
        if (d->alt > 0.5f && d->battery > 5) {
            if (count % 40 == 0) d->battery--;
        }

        // Đóng gói Payload Telemetry (34 bytes)
        TelemetryPayload telem;
        telem.timestamp_ms = htonl(elapsed_ms);
        telem.latitude = htonf(d->lat);
        telem.longitude = htonf(d->lon);
        telem.altitude = htonf(d->alt);
        telem.roll = 0.0f;
        telem.pitch = 0.0f;
        telem.yaw = htonf(d->yaw);
        telem.speed = htonf(d->speed);
        telem.battery = d->battery;
        telem.flight_mode = d->flight_mode;

        float cur_lat = d->lat;
        float cur_lon = d->lon;
        float cur_alt = d->alt;
        float cur_spd = d->speed;
        uint8_t cur_bat = d->battery;
        uint8_t cur_mode = d->flight_mode;

        pthread_mutex_unlock(&server->lock);

        // Đóng gói hoàn chỉnh: Header (8B) + Payload (34B) = 42B
        uint8_t packet[sizeof(MessageHeader) + sizeof(TelemetryPayload)];
        MessageHeader *hdr = (MessageHeader *)packet;
        hdr->magic = htons(SYNC_MAGIC);
        hdr->msg_type = OP_TELEMETRY;
        hdr->status = 0;
        hdr->payload_len = htonl(sizeof(TelemetryPayload));
        memcpy(packet + sizeof(MessageHeader), &telem, sizeof(TelemetryPayload));

        // Phát UDP tới client kết nối và localhost:8081
        if (server->has_client) {
            sendto(server->udp_fd, packet, sizeof(packet), 0,
                   (struct sockaddr *)&server->client_addr, sizeof(server->client_addr));
        }

        struct sockaddr_in local_addr;
        memset(&local_addr, 0, sizeof(local_addr));
        local_addr.sin_family = AF_INET;
        local_addr.sin_port = htons(server->udp_port);
        inet_pton(AF_INET, "127.0.0.1", &local_addr.sin_addr);
        sendto(server->udp_fd, packet, sizeof(packet), 0,
               (struct sockaddr *)&local_addr, sizeof(local_addr));

        count++;
        if (count % 40 == 1) { // In log định kỳ mỗi 2 giây
            printf("[UDP 20Hz] Pos: (%+.6f, %+.6f) | Cao: %4.1fm | Spd: %3.1fm/s | Pin: %d%% | Mode: %d\n",
                   cur_lat, cur_lon, cur_alt, cur_spd, cur_bat, cur_mode);
        }
    }

    return NULL;
}

// Luồng xử lý từng Client kết nối TCP
typedef struct {
    TcpServer *server;
    int client_fd;
    struct sockaddr_in client_addr;
} ClientTask;

static void *client_thread(void *arg) {
    ClientTask *task = (ClientTask *)arg;
    TcpServer *server = task->server;
    int client_fd = task->client_fd;

    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &task->client_addr.sin_addr, ip, sizeof(ip));
    int port = ntohs(task->client_addr.sin_port);
    printf("\n[TCP] Client đã kết nối từ %s:%d\n", ip, port);

    // Lưu thông tin địa chỉ UDP của client
    pthread_mutex_lock(&server->lock);
    server->client_addr = task->client_addr;
    server->client_addr.sin_port = htons(server->udp_port);
    server->has_client = true;
    pthread_mutex_unlock(&server->lock);

    free(task);

    uint8_t payload[1024];

    while (server->running) {
        MessageHeader hdr;
        if (recv_exact(client_fd, &hdr, sizeof(MessageHeader)) != 0) break;

        uint16_t magic = ntohs(hdr.magic);
        uint8_t msg_type = hdr.msg_type;
        uint32_t plen = ntohl(hdr.payload_len);

        if (magic != SYNC_MAGIC) {
            printf("[TCP] Gói tin sai Magic (0x%04X != 0x%04X)!\n", magic, SYNC_MAGIC);
            break;
        }

        if (plen > 0) {
            if (plen > sizeof(payload)) break;
            if (recv_exact(client_fd, payload, plen) != 0) break;
        }

        // 1. Xác thực AUTH_REQ (0x01)
        if (msg_type == OP_AUTH_REQ) {
            AuthReqPayload *req = (AuthReqPayload *)payload;
            char dev[17] = {0};
            strncpy(dev, req->device_id, 16);
            printf("[TCP] Xác thực thành công cho thiết bị: '%s'\n", dev);

            AuthResPayload res;
            memset(&res, 0, sizeof(res));
            res.status_code = 0;
            strncpy(res.session_token, "TOK_UAV_OK", sizeof(res.session_token));
            send_message(client_fd, OP_AUTH_RES, 0, &res, sizeof(res));
        }
        // 2. Lệnh nạp danh sách tọa độ CMD_WAYPOINT (0x04)
        else if (msg_type == OP_CMD_WAYPOINT) {
            if (plen >= 2) {
                uint16_t count = ntohs(*(uint16_t *)payload);
                printf("[TCP] Nhận lệnh CMD_WAYPOINT gồm %u điểm:\n", count);
                WaypointItem *wps = (WaypointItem *)(payload + 2);
                for (uint16_t i = 0; i < count && i < MAX_WAYPOINTS; i++) {
                    float lat = ntohf(wps[i].latitude);
                    float lon = ntohf(wps[i].longitude);
                    float alt = ntohf(wps[i].altitude);
                    float spd = ntohf(wps[i].speed);
                    printf("  + Điểm %u: Lat=%.6f, Lon=%.6f, Cao=%.1fm, Tốc độ=%.1fm/s\n",
                           i + 1, lat, lon, alt, spd);

                    if (i == 0) { // Lấy điểm đầu tiên làm mục tiêu bay
                        pthread_mutex_lock(&server->lock);
                        server->drone.target_lat = lat;
                        server->drone.target_lon = lon;
                        server->drone.target_alt = (alt < 1.0f) ? 15.0f : alt;
                        server->drone.has_target = true;
                        server->drone.flight_mode = FLIGHT_MODE_MISSION;
                        pthread_mutex_unlock(&server->lock);
                    }
                }
                send_message(client_fd, OP_PONG, 0, NULL, 0);
            }
        }
        // 3. Lệnh can thiệp tức thời CMD_ACTION (0x05)
        else if (msg_type == OP_CMD_ACTION) {
            if (plen >= sizeof(CmdActionPayload)) {
                CmdActionPayload *act = (CmdActionPayload *)payload;
                pthread_mutex_lock(&server->lock);
                if (act->action_type == ACTION_TAKEOFF) {
                    server->drone.target_alt = 15.0f;
                    server->drone.flight_mode = FLIGHT_MODE_MISSION;
                    printf("[TCP] Lệnh TAKEOFF -> Cất cánh lên 15m!\n");
                } else if (act->action_type == ACTION_LAND) {
                    server->drone.target_alt = 0.0f;
                    server->drone.has_target = false;
                    printf("[TCP] Lệnh LAND -> Đang hạ cánh!\n");
                } else if (act->action_type == ACTION_RTL) {
                    server->drone.target_lat = 0.0f;
                    server->drone.target_lon = 0.0f;
                    server->drone.target_alt = 15.0f;
                    server->drone.has_target = true;
                    server->drone.flight_mode = FLIGHT_MODE_AUTO_RTL;
                    printf("[TCP] Lệnh RTL -> Quay về trạm gốc (0, 0)!\n");
                }
                pthread_mutex_unlock(&server->lock);
            }
        }
        // 4. Nhịp tim PING (0x0A)
        else if (msg_type == OP_PING) {
            send_message(client_fd, OP_PONG, 0, NULL, 0);
        }
    }

    printf("[TCP] Đã ngắt kết nối với %s:%d\n", ip, port);
    close(client_fd);
    return NULL;
}

// Khởi tạo máy chủ
bool tcp_server_init(TcpServer *server, int tcp_port, int udp_port) {
    if (!server) return false;
    memset(server, 0, sizeof(TcpServer));

    server->tcp_port = (tcp_port > 0) ? tcp_port : DEFAULT_TCP_PORT;
    server->udp_port = (udp_port > 0) ? udp_port : DEFAULT_UDP_PORT;

    pthread_mutex_init(&server->lock, NULL);

    // Trạng thái ban đầu của drone
    server->drone.lat = 0.0f;
    server->drone.lon = 0.0f;
    server->drone.alt = 0.0f;
    server->drone.battery = 100;
    server->drone.flight_mode = FLIGHT_MODE_IDLE;

    // 1. Tạo socket TCP
    server->tcp_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server->tcp_listen_fd < 0) return false;

    int opt = 1;
    setsockopt(server->tcp_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in srv_addr;
    memset(&srv_addr, 0, sizeof(srv_addr));
    srv_addr.sin_family = AF_INET;
    srv_addr.sin_addr.s_addr = INADDR_ANY;
    srv_addr.sin_port = htons(server->tcp_port);

    if (bind(server->tcp_listen_fd, (struct sockaddr *)&srv_addr, sizeof(srv_addr)) < 0) {
        close(server->tcp_listen_fd);
        return false;
    }
    if (listen(server->tcp_listen_fd, 5) < 0) {
        close(server->tcp_listen_fd);
        return false;
    }

    // 2. Tạo socket UDP
    server->udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (server->udp_fd < 0) {
        close(server->tcp_listen_fd);
        return false;
    }

    server->running = true;

    // 3. Khởi tạo luồng phát Telemetry 20Hz
    pthread_create(&server->udp_thread, NULL, uav_telemetry_thread, server);

    return true;
}

// Chạy vòng lặp lắng nghe kết nối TCP
void tcp_server_run(TcpServer *server) {
    if (!server || !server->running) return;

    printf("==================================================\n");
    printf("  🚁 UAV SURVEY NET - SERVER C/C++\n");
    printf(" * Cổng TCP Lệnh:      %d\n", server->tcp_port);
    printf(" * Cổng UDP Telemetry: %d (20Hz)\n", server->udp_port);
    printf("==================================================\n");

    while (server->running) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);
        int client_fd = accept(server->tcp_listen_fd, (struct sockaddr *)&client_addr, &addr_len);
        if (client_fd < 0) {
            if (!server->running) break;
            continue;
        }

        ClientTask *task = (ClientTask *)malloc(sizeof(ClientTask));
        if (task) {
            task->server = server;
            task->client_fd = client_fd;
            task->client_addr = client_addr;

            pthread_t tid;
            if (pthread_create(&tid, NULL, client_thread, task) == 0) {
                pthread_detach(tid);
            } else {
                close(client_fd);
                free(task);
            }
        } else {
            close(client_fd);
        }
    }
}

// Dừng máy chủ
void tcp_server_stop(TcpServer *server) {
    if (!server) return;
    server->running = false;

    if (server->tcp_listen_fd >= 0) {
        close(server->tcp_listen_fd);
        server->tcp_listen_fd = -1;
    }
    if (server->udp_fd >= 0) {
        close(server->udp_fd);
        server->udp_fd = -1;
    }

    pthread_join(server->udp_thread, NULL);
    pthread_mutex_destroy(&server->lock);
    printf("[SERVER] Đã dừng máy chủ.\n");
}
