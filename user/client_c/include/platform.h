#ifndef UAV_PLATFORM_H
#define UAV_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
  #ifdef UAV_CORE_EXPORTS
    #define UAV_API __declspec(dllexport)
  #else
    #define UAV_API
  #endif
#else
  #define UAV_API __attribute__((visibility("default")))
#endif

#ifdef _WIN32
  #ifndef _WIN32_WINNT
    #define _WIN32_WINNT 0x0600
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>

  typedef SOCKET uav_sock_t;
  #define UAV_INVALID_SOCK INVALID_SOCKET
  typedef CRITICAL_SECTION uav_mutex_t;
  typedef struct {
      HANDLE handle;
  } uav_thread_t;
#else
  #include <pthread.h>

  typedef int uav_sock_t;
  #define UAV_INVALID_SOCK (-1)
  typedef pthread_mutex_t uav_mutex_t;
  typedef struct {
      pthread_t handle;
  } uav_thread_t;
#endif

typedef void (*uav_thread_fn)(void *arg);

int      uav_net_init(void);
void     uav_net_cleanup(void);
void     uav_sock_close(uav_sock_t s);
void     uav_sock_shutdown(uav_sock_t s);
int      uav_tcp_connect_timeout(
             const char *host,
             uint16_t port,
             uint32_t timeout_ms,
             uav_sock_t *out_sock,
             char *err_buf,
             size_t err_cap);
int      uav_sock_wait_readable(uav_sock_t s, uint32_t timeout_ms);
int      uav_sock_set_recv_timeout(uav_sock_t s, uint32_t timeout_ms);
int      uav_tcp_listen(const char *bind_ip, uint16_t port, uav_sock_t *out_sock);
uav_sock_t uav_tcp_accept(uav_sock_t listen_sock);
int      uav_sock_send_bytes(uav_sock_t s, const uint8_t *buf, size_t len);
int      uav_sock_recv_bytes(uav_sock_t s, uint8_t *buf, size_t len);

int      uav_mutex_init(uav_mutex_t *m);
void     uav_mutex_lock(uav_mutex_t *m);
void     uav_mutex_unlock(uav_mutex_t *m);
void     uav_mutex_destroy(uav_mutex_t *m);

int      uav_thread_create(uav_thread_t *th, uav_thread_fn fn, void *arg);
int      uav_thread_spawn_detached(uav_thread_fn fn, void *arg);
void     uav_thread_join(uav_thread_t *th);

uint64_t uav_now_ms(void);
void     uav_sleep_ms(uint32_t ms);

#endif /* UAV_PLATFORM_H */
