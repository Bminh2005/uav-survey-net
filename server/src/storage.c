#define _POSIX_C_SOURCE 200809L
#include "storage.h"
#include <inttypes.h>
#include <string.h>
#include <time.h>
static const char *columns =
    "seq,timestamp_ms,lat_e7,lon_e7,alt_cm,roll_cdeg,pitch_cdeg,yaw_cdeg,heading_cdeg,gs_cm_s,batt_"
    "mv,mode,flags,sats,rssi,temp_cdeg,hum_cpct,press_x10,pm25,wind_cm_s\n";
static int open_log(storage_t *s) {
    s->file = fopen(s->path, "a");
    if (!s->file)
        return -1;
    if (fseek(s->file, 0, SEEK_END) || ftell(s->file) < 0)
        return -1;
    if (ftell(s->file) == 0 && fputs(columns, s->file) == EOF)
        return -1;
    return 0;
}
static int write_sample(storage_t *s, const sample_t *t) {
    const uint8_t *p = t->data;
    if (fprintf(s->file,
                "%" PRIu32 ",%" PRIu64 ",%" PRId32 ",%" PRId32 ",%" PRId32
                ",%d,%d,%u,%u,%u,%u,%u,%u,%u,%d,%d,%u,%u,%u,%u\n",
                t->seq, get_u64(p), (int32_t)get_u32(p + 8), (int32_t)get_u32(p + 12),
                (int32_t)get_u32(p + 16), (int16_t)get_u16(p + 20), (int16_t)get_u16(p + 22),
                get_u16(p + 24), get_u16(p + 26), get_u16(p + 28), get_u16(p + 30), p[32], p[33],
                p[34], (int8_t)p[35], (int16_t)get_u16(p + 36), get_u16(p + 38), get_u16(p + 40),
                get_u16(p + 42), get_u16(p + 44)) < 0)
        return -1;
    long size = ftell(s->file);
    if (size < 0)
        return -1;
    if (size >= 64L * 1024 * 1024) {
        if (fclose(s->file)) {
            s->file = NULL;
            return -1;
        }
        s->file = NULL;
        char rotated[520];
        snprintf(rotated, sizeof(rotated), "%s.1", s->path);
        if (rename(s->path, rotated) || open_log(s))
            return -1;
    }
    return 0;
}
static void *storage_worker(void *arg) {
    storage_t *s = arg;
    for (;;) {
        sample_t sample;
        int have = 0;
        pthread_mutex_lock(&s->mutex);
        if (!s->count && !s->stop) {
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_sec++;
            pthread_cond_timedwait(&s->ready, &s->mutex, &until);
        }
        if (s->count) {
            sample = s->queue[s->head];
            s->head = (s->head + 1) % Q_CAP;
            s->count--;
            have = 1;
        }
        int done = s->stop && !have;
        pthread_mutex_unlock(&s->mutex);
        if (have && !s->failed && write_sample(s, &sample)) {
            perror("storage write");
            s->failed = 1;
        }
        if (s->file && fflush(s->file))
            s->failed = 1;
        if (done)
            break;
    }
    return NULL;
}
int storage_start(storage_t *s, const char *path) {
    memset(s, 0, sizeof(*s));
    snprintf(s->path, sizeof(s->path), "%s", path);
    if (open_log(s)) {
        if (s->file)
            fclose(s->file);
        return -1;
    }
    if (pthread_mutex_init(&s->mutex, NULL)) {
        fclose(s->file);
        return -1;
    }
    if (pthread_cond_init(&s->ready, NULL)) {
        pthread_mutex_destroy(&s->mutex);
        fclose(s->file);
        return -1;
    }
    if (pthread_create(&s->thread, NULL, storage_worker, s)) {
        pthread_cond_destroy(&s->ready);
        pthread_mutex_destroy(&s->mutex);
        fclose(s->file);
        return -1;
    }
    return 0;
}
void storage_enqueue(storage_t *s, const sample_t *sample) {
    pthread_mutex_lock(&s->mutex);
    if (s->count == Q_CAP) {
        s->head = (s->head + 1) % Q_CAP;
        s->count--;
        s->dropped++;
    }
    s->queue[(s->head + s->count) % Q_CAP] = *sample;
    s->count++;
    pthread_cond_signal(&s->ready);
    pthread_mutex_unlock(&s->mutex);
}
int storage_stop(storage_t *s) {
    pthread_mutex_lock(&s->mutex);
    s->stop = 1;
    pthread_cond_signal(&s->ready);
    pthread_mutex_unlock(&s->mutex);
    pthread_join(s->thread, NULL);
    if (s->file && fclose(s->file))
        s->failed = 1;
    pthread_cond_destroy(&s->ready);
    pthread_mutex_destroy(&s->mutex);
    fprintf(stderr, "[storage] dropped=%lu failed=%d\n", s->dropped, s->failed);
    return s->failed ? -1 : 0;
}
