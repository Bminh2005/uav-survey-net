#ifndef STORAGE_H
#define STORAGE_H
#include "protocol.h"
#include <pthread.h>
#include <stdio.h>
#define Q_CAP 4096
typedef struct {
    uint32_t seq;
    uint8_t data[TELEMETRY_SIZE];
} sample_t;
typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t ready;
    pthread_t thread;
    sample_t queue[Q_CAP];
    size_t head, count;
    int stop, failed;
    unsigned long dropped;
    FILE *file;
    char path[512];
} storage_t;
int storage_start(storage_t *s, const char *path);
void storage_enqueue(storage_t *s, const sample_t *sample);
int storage_stop(storage_t *s);
#endif
