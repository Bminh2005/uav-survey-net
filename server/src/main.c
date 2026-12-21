#define _POSIX_C_SOURCE 200809L
#include "tcp_server.h"
#include <signal.h>
#include <stdio.h>
volatile sig_atomic_t server_stop_requested;
volatile sig_atomic_t server_reload_requested;
static void on_signal(int sig) {
    if (sig == SIGHUP)
        server_reload_requested = 1;
    else
        server_stop_requested = 1;
}
int main(int argc, char **argv) {
    if (argc > 2) {
        fprintf(stderr, "Usage: %s [config/server.conf]\n", argv[0]);
        return 1;
    }
    struct sigaction sa = {0};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    return server_run(argc == 2 ? argv[1] : "config/server.conf");
}
