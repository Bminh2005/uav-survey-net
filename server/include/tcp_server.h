#ifndef TCP_SERVER_H
#define TCP_SERVER_H
#include <signal.h>
extern volatile sig_atomic_t server_stop_requested;
extern volatile sig_atomic_t server_reload_requested;
int server_run(const char *config_path);
#endif
