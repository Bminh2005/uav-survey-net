#ifndef TCP_SERVER_H
#define TCP_SERVER_H

#include <stdint.h>
#include <stdbool.h>
#include <netinet/in.h>
#include <pthread.h>
#include "protocol_defs.h"

#define DEFAULT_TCP_PORT 8080
#define DEFAULT_UDP_PORT 8081

// Trạng thái đơn giản của UAV mô phỏng
typedef struct {
    float lat;
    float lon;
    float alt;
    float speed;
    float yaw;
    uint8_t battery;
    uint8_t flight_mode;

    // Tọa độ mục tiêu bay
    float target_lat;
    float target_lon;
    float target_alt;
    bool has_target;
} SimpleDrone;

// Cấu trúc máy chủ trung tâm
typedef struct {
    int tcp_port;
    int udp_port;
    int tcp_listen_fd;
    int udp_fd;
    volatile bool running;

    struct sockaddr_in client_addr;
    bool has_client;

    SimpleDrone drone;
    pthread_mutex_t lock;
    pthread_t udp_thread;
} TcpServer;

// Khởi tạo, chạy và dừng máy chủ
bool tcp_server_init(TcpServer *server, int tcp_port, int udp_port);
void tcp_server_run(TcpServer *server);
void tcp_server_stop(TcpServer *server);

// Hàm tiện ích
int recv_exact(int sock_fd, void *buffer, size_t num_bytes);
float ntohf(float val);
float htonf(float val);

#endif // TCP_SERVER_H
