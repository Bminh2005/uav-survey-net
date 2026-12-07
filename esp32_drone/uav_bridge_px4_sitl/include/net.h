#ifndef NET_H
#define NET_H
#include <sys/types.h>
#include <stdint.h>
int net_tcp_connect(const char *host, const char *port);   /* non-blocking, return fd */
int net_udp_connected(const char *host, const char *port); /* connected UDP socket */
int net_set_nonblock(int fd);
int net_wait_connected(int fd, int timeout_ms);
ssize_t net_send_all(int fd, const void *buf, size_t len);
int net_udp_bind(uint16_t local_port);
#endif