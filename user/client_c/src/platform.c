#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <process.h>
#else
  #include <arpa/inet.h>
  #include <errno.h>
  #include <fcntl.h>
  #include <netdb.h>
  #include <sys/select.h>
  #include <sys/socket.h>
  #include <time.h>
  #include <unistd.h>
#endif

int uav_net_init(void) {
#ifdef _WIN32
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? 0 : -1;
#else
    return 0;
#endif
}

void uav_net_cleanup(void) {
#ifdef _WIN32
    WSACleanup();
#endif
}

void uav_sock_close(uav_sock_t s) {
    if (s == UAV_INVALID_SOCK) {
        return;
    }
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

void uav_sock_shutdown(uav_sock_t s) {
    if (s == UAV_INVALID_SOCK) {
        return;
    }
#ifdef _WIN32
    shutdown(s, SD_BOTH);
#else
    shutdown(s, SHUT_RDWR);
#endif
}

static int set_nonblocking(uav_sock_t s, int nonblock) {
#ifdef _WIN32
    u_long mode = nonblock ? 1UL : 0UL;
    return ioctlsocket(s, FIONBIO, &mode) == 0 ? 0 : -1;
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    if (nonblock) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    return fcntl(s, F_SETFL, flags) == 0 ? 0 : -1;
#endif
}

int uav_tcp_connect_timeout(
    const char *host,
    uint16_t port,
    uint32_t timeout_ms,
    uav_sock_t *out_sock,
    char *err_buf,
    size_t err_cap
) {
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *rp = NULL;
    char port_str[16];
    int rc;

    if (!host || !out_sock) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Tham so ket noi khong hop le");
        }
        return -1;
    }
    *out_sock = UAV_INVALID_SOCK;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);

    rc = getaddrinfo(host, port_str, &hints, &res);
    if (rc != 0 || !res) {
        if (err_buf && err_cap > 0) {
            snprintf(err_buf, err_cap, "Khong phan giai duoc dia chi %s:%u", host, (unsigned)port);
        }
        return -1;
    }

    for (rp = res; rp != NULL; rp = rp->ai_next) {
        uav_sock_t s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        int connected = 0;

        if (s == UAV_INVALID_SOCK) {
            continue;
        }
        if (set_nonblocking(s, 1) != 0) {
            uav_sock_close(s);
            continue;
        }

        if (connect(s, rp->ai_addr, (int)rp->ai_addrlen) == 0) {
            connected = 1;
        } else {
            int in_progress = 0;
#ifdef _WIN32
            in_progress = (WSAGetLastError() == WSAEWOULDBLOCK);
#else
            in_progress = (errno == EINPROGRESS);
#endif
            if (in_progress) {
                fd_set wfds, efds;
                struct timeval tv;
                int sel;

                FD_ZERO(&wfds);
                FD_ZERO(&efds);
                FD_SET(s, &wfds);
                FD_SET(s, &efds);
                tv.tv_sec = (long)(timeout_ms / 1000u);
                tv.tv_usec = (long)((timeout_ms % 1000u) * 1000u);

#ifdef _WIN32
                sel = select(0, NULL, &wfds, &efds, &tv);
#else
                sel = select(s + 1, NULL, &wfds, &efds, &tv);
#endif
                if (sel > 0 && FD_ISSET(s, &wfds) && !FD_ISSET(s, &efds)) {
                    int so_err = 0;
#ifdef _WIN32
                    int optlen = (int)sizeof(so_err);
                    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&so_err, &optlen) == 0 && so_err == 0) {
                        connected = 1;
                    }
#else
                    socklen_t optlen = (socklen_t)sizeof(so_err);
                    if (getsockopt(s, SOL_SOCKET, SO_ERROR, &so_err, &optlen) == 0 && so_err == 0) {
                        connected = 1;
                    }
#endif
                } else if (sel == 0 && err_buf && err_cap > 0) {
                    snprintf(err_buf, err_cap, "Het thoi gian cho ket noi TCP toi %s:%u", host, (unsigned)port);
                }
            }
        }

        if (connected) {
            if (set_nonblocking(s, 0) != 0) {
                uav_sock_close(s);
                continue;
            }
            *out_sock = s;
            freeaddrinfo(res);
            return 0;
        }

        uav_sock_close(s);
    }

    freeaddrinfo(res);
    if (err_buf && err_cap > 0 && err_buf[0] == '\0') {
        snprintf(err_buf, err_cap, "Khong the ket noi TCP toi %s:%u", host, (unsigned)port);
    }
    return -1;
}

int uav_sock_wait_readable(uav_sock_t s, uint32_t timeout_ms) {
    fd_set rfds, efds;
    struct timeval tv;
    int sel;

    if (s == UAV_INVALID_SOCK) {
        return -1;
    }

#ifdef _WIN32
    FD_ZERO(&rfds);
    FD_ZERO(&efds);
    FD_SET(s, &rfds);
    FD_SET(s, &efds);
    tv.tv_sec = (long)(timeout_ms / 1000u);
    tv.tv_usec = (long)((timeout_ms % 1000u) * 1000u);
    sel = select(0, &rfds, NULL, &efds, &tv);
#else
    do {
        FD_ZERO(&rfds);
        FD_ZERO(&efds);
        FD_SET(s, &rfds);
        FD_SET(s, &efds);
        tv.tv_sec = (long)(timeout_ms / 1000u);
        tv.tv_usec = (long)((timeout_ms % 1000u) * 1000u);
        sel = select(s + 1, &rfds, NULL, &efds, &tv);
    } while (sel < 0 && errno == EINTR);
#endif

    if (sel < 0 || FD_ISSET(s, &efds)) {
        return -1;
    }
    if (sel == 0) {
        return 0;
    }
    return FD_ISSET(s, &rfds) ? 1 : 0;
}

int uav_sock_set_recv_timeout(uav_sock_t s, uint32_t timeout_ms) {
    if (s == UAV_INVALID_SOCK) {
        return -1;
    }
#ifdef _WIN32
    {
        DWORD ms = (DWORD)timeout_ms;
        return setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms)) == 0 ? 0 : -1;
    }
#else
    {
        struct timeval tv;
        tv.tv_sec = (time_t)(timeout_ms / 1000u);
        tv.tv_usec = (suseconds_t)((timeout_ms % 1000u) * 1000u);
        return setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 ? 0 : -1;
    }
#endif
}

int uav_tcp_listen(const char *bind_ip, uint16_t port, uav_sock_t *out_sock) {
    uav_sock_t s;
    struct sockaddr_in addr;
    int opt = 1;

    if (!out_sock) {
        return -1;
    }
    *out_sock = UAV_INVALID_SOCK;

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == UAV_INVALID_SOCK) {
        return -1;
    }

#ifdef _WIN32
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
#else
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (!bind_ip || bind_ip[0] == '\0' || strcmp(bind_ip, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (inet_pton(AF_INET, bind_ip, &addr.sin_addr) != 1) {
        uav_sock_close(s);
        return -1;
    }

    if (bind(s, (struct sockaddr *)&addr, (int)sizeof(addr)) != 0 || listen(s, 16) != 0) {
        uav_sock_close(s);
        return -1;
    }

    *out_sock = s;
    return 0;
}

uav_sock_t uav_tcp_accept(uav_sock_t listen_sock) {
    if (listen_sock == UAV_INVALID_SOCK) {
        return UAV_INVALID_SOCK;
    }
    return accept(listen_sock, NULL, NULL);
}

int uav_sock_send_bytes(uav_sock_t s, const uint8_t *buf, size_t len) {
#ifdef _WIN32
    int n = send(s, (const char *)buf, (int)len, 0);
    return n;
#else
    ssize_t n;
    do {
        n = send(s, buf, len, MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    return (n < 0) ? -1 : (int)n;
#endif
}

int uav_sock_recv_bytes(uav_sock_t s, uint8_t *buf, size_t len) {
#ifdef _WIN32
    int n = recv(s, (char *)buf, (int)len, 0);
    return n;
#else
    ssize_t n;
    do {
        n = recv(s, buf, len, 0);
    } while (n < 0 && errno == EINTR);
    return (n < 0) ? -1 : (int)n;
#endif
}

int uav_mutex_init(uav_mutex_t *m) {
#ifdef _WIN32
    InitializeCriticalSection(m);
    return 0;
#else
    return pthread_mutex_init(m, NULL) == 0 ? 0 : -1;
#endif
}

void uav_mutex_lock(uav_mutex_t *m) {
#ifdef _WIN32
    EnterCriticalSection(m);
#else
    pthread_mutex_lock(m);
#endif
}

void uav_mutex_unlock(uav_mutex_t *m) {
#ifdef _WIN32
    LeaveCriticalSection(m);
#else
    pthread_mutex_unlock(m);
#endif
}

void uav_mutex_destroy(uav_mutex_t *m) {
#ifdef _WIN32
    DeleteCriticalSection(m);
#else
    pthread_mutex_destroy(m);
#endif
}

typedef struct {
    uav_thread_fn fn;
    void *arg;
} thread_trampoline_ctx_t;

#ifdef _WIN32
static unsigned __stdcall win_thread_entry(void *raw) {
    thread_trampoline_ctx_t *ctx = (thread_trampoline_ctx_t *)raw;
    uav_thread_fn fn = ctx->fn;
    void *arg = ctx->arg;
    free(ctx);
    fn(arg);
    return 0;
}
#else
static void *posix_thread_entry(void *raw) {
    thread_trampoline_ctx_t *ctx = (thread_trampoline_ctx_t *)raw;
    uav_thread_fn fn = ctx->fn;
    void *arg = ctx->arg;
    free(ctx);
    fn(arg);
    return NULL;
}
#endif

int uav_thread_create(uav_thread_t *th, uav_thread_fn fn, void *arg) {
    thread_trampoline_ctx_t *ctx;
    if (!th || !fn) {
        return -1;
    }
    ctx = (thread_trampoline_ctx_t *)malloc(sizeof(*ctx));
    if (!ctx) {
        return -1;
    }
    ctx->fn = fn;
    ctx->arg = arg;

#ifdef _WIN32
    uintptr_t h = _beginthreadex(NULL, 0, win_thread_entry, ctx, 0, NULL);
    if (h == 0) {
        free(ctx);
        return -1;
    }
    th->handle = (HANDLE)h;
    return 0;
#else
    if (pthread_create(&th->handle, NULL, posix_thread_entry, ctx) != 0) {
        free(ctx);
        return -1;
    }
    return 0;
#endif
}

int uav_thread_spawn_detached(uav_thread_fn fn, void *arg) {
    thread_trampoline_ctx_t *ctx;
    if (!fn) {
        return -1;
    }
    ctx = (thread_trampoline_ctx_t *)malloc(sizeof(*ctx));
    if (!ctx) {
        return -1;
    }
    ctx->fn = fn;
    ctx->arg = arg;

#ifdef _WIN32
    {
        uintptr_t h = _beginthreadex(NULL, 0, win_thread_entry, ctx, 0, NULL);
        if (h == 0) {
            free(ctx);
            return -1;
        }
        CloseHandle((HANDLE)h);
        return 0;
    }
#else
    {
        pthread_t th;
        if (pthread_create(&th, NULL, posix_thread_entry, ctx) != 0) {
            free(ctx);
            return -1;
        }
        pthread_detach(th);
        return 0;
    }
#endif
}

void uav_thread_join(uav_thread_t *th) {
    if (!th) {
        return;
    }
#ifdef _WIN32
    if (th->handle != NULL) {
        WaitForSingleObject(th->handle, INFINITE);
        CloseHandle(th->handle);
        th->handle = NULL;
    }
#else
    pthread_join(th->handle, NULL);
#endif
}

uint64_t uav_now_ms(void) {
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
#endif
}

void uav_sleep_ms(uint32_t ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    nanosleep(&ts, NULL);
#endif
}
