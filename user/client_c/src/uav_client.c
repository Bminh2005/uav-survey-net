#include "uav_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HISTORY_SLOTS 8

typedef struct send_node {
    uint8_t *frame;
    size_t   len;
    char     desc[192];
    struct send_node *next;
} send_node_t;

typedef struct {
    int              active;
    uint32_t         seq;
    uav_telemetry_t *samples;
    uint32_t         count;
    uint32_t         cap;
} history_slot_t;

struct uav_client {
    char     server_ip[128];
    uint16_t tcp_port;
    char     device_id[64];
    char     password[128];
    char     salt_hex[128];
    uint32_t uav_id;
    uint8_t  rate_hz;
    uint32_t connect_timeout_ms;
    uint32_t telemetry_timeout_ms;

    uav_client_callbacks_t cbs;

    uav_mutex_t state_mu;
    uav_mutex_t queue_mu;

    uav_sock_t   sock;
    uav_thread_t thread;
    int          thread_started;
    int          thread_joined;
    int          running;
    int          thread_alive;
    int          subscribed;
    uint32_t     seq;

    send_node_t   *q_head;
    send_node_t   *q_tail;
    history_slot_t history_slots[MAX_HISTORY_SLOTS];
};

static void copy_cstr(char *dst, size_t cap, const char *src) {
    size_t n;
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void emit_log(uav_client_t *c, const char *msg) {
    if (c && c->cbs.on_log && msg) {
        c->cbs.on_log(c->cbs.user_data, msg);
    }
}

static uint32_t next_seq(uav_client_t *c) {
    uint32_t s;
    uav_mutex_lock(&c->state_mu);
    c->seq = (uint32_t)(c->seq + 1u);
    if (c->seq == 0u) {
        c->seq = 1u;
    }
    s = c->seq;
    uav_mutex_unlock(&c->state_mu);
    return s;
}

static int get_running_flag(uav_client_t *c) {
    int r;
    uav_mutex_lock(&c->state_mu);
    r = c->running;
    uav_mutex_unlock(&c->state_mu);
    return r;
}

static void queue_clear(uav_client_t *c) {
    send_node_t *cur;
    uav_mutex_lock(&c->queue_mu);
    cur = c->q_head;
    c->q_head = NULL;
    c->q_tail = NULL;
    uav_mutex_unlock(&c->queue_mu);

    while (cur) {
        send_node_t *nxt = cur->next;
        free(cur->frame);
        free(cur);
        cur = nxt;
    }
}

static int queue_push_frame(
    uav_client_t *c,
    uint8_t msg_type,
    uint32_t seq,
    const uint8_t *payload,
    uint32_t payload_len,
    const char *desc
) {
    send_node_t *node;
    size_t total_len = (size_t)UAV_HEADER_SIZE + payload_len;

    node = (send_node_t *)calloc(1, sizeof(*node));
    if (!node) {
        return -1;
    }
    node->frame = (uint8_t *)malloc(total_len);
    if (!node->frame) {
        free(node);
        return -1;
    }
    if (uav_proto_pack_frame(msg_type, seq, payload, payload_len, node->frame, total_len, &node->len) != 0) {
        free(node->frame);
        free(node);
        return -1;
    }
    copy_cstr(node->desc, sizeof(node->desc), desc);

    uav_mutex_lock(&c->queue_mu);
    if (c->q_tail) {
        c->q_tail->next = node;
    } else {
        c->q_head = node;
    }
    c->q_tail = node;
    uav_mutex_unlock(&c->queue_mu);
    return 0;
}

static send_node_t *queue_pop(uav_client_t *c) {
    send_node_t *node;
    uav_mutex_lock(&c->queue_mu);
    node = c->q_head;
    if (node) {
        c->q_head = node->next;
        if (!c->q_head) {
            c->q_tail = NULL;
        }
        node->next = NULL;
    }
    uav_mutex_unlock(&c->queue_mu);
    return node;
}

static void history_clear_all(uav_client_t *c) {
    int i;
    for (i = 0; i < MAX_HISTORY_SLOTS; ++i) {
        free(c->history_slots[i].samples);
        memset(&c->history_slots[i], 0, sizeof(c->history_slots[i]));
    }
}

static history_slot_t *history_get_slot(uav_client_t *c, uint32_t seq) {
    int i;
    int free_idx = -1;
    for (i = 0; i < MAX_HISTORY_SLOTS; ++i) {
        if (c->history_slots[i].active && c->history_slots[i].seq == seq) {
            return &c->history_slots[i];
        }
        if (!c->history_slots[i].active && free_idx < 0) {
            free_idx = i;
        }
    }
    if (free_idx < 0) {
        free_idx = 0;
        free(c->history_slots[0].samples);
        memset(&c->history_slots[0], 0, sizeof(c->history_slots[0]));
    }
    c->history_slots[free_idx].active = 1;
    c->history_slots[free_idx].seq = seq;
    return &c->history_slots[free_idx];
}

static void history_free_slot(history_slot_t *slot) {
    if (!slot) {
        return;
    }
    free(slot->samples);
    memset(slot, 0, sizeof(*slot));
}

static int history_append(history_slot_t *slot, const uav_telemetry_t *items, uint16_t count) {
    if (count == 0u) {
        return 0;
    }
    if (slot->count + count > slot->cap) {
        uint32_t new_cap = slot->cap == 0u ? 64u : slot->cap * 2u;
        uav_telemetry_t *grown;
        while (new_cap < slot->count + count) {
            new_cap *= 2u;
        }
        grown = (uav_telemetry_t *)realloc(slot->samples, (size_t)new_cap * sizeof(uav_telemetry_t));
        if (!grown) {
            return -1;
        }
        slot->samples = grown;
        slot->cap = new_cap;
    }
    memcpy(slot->samples + slot->count, items, (size_t)count * sizeof(uav_telemetry_t));
    slot->count += count;
    return 0;
}

static void client_thread_fn(void *arg) {
    uav_client_t *c = (uav_client_t *)arg;
    uint8_t account_key[32];
    uav_sock_t sock = UAV_INVALID_SOCK;
    uint8_t *rx_buf = NULL;
    uint8_t *hist_chunk = NULL;
    char log_buf[320];
    char err_buf[512];
    int emit_closed = 0;
    char close_reason[512];

    copy_cstr(close_reason, sizeof(close_reason), "Da ngat ket noi.");

    if (uav_net_init() != 0) {
        if (c->cbs.on_auth_result) {
            c->cbs.on_auth_result(c->cbs.user_data, 0, "Khong khoi tao duoc Winsock/Network", "");
        }
        goto exit_no_net;
    }

    if (uav_proto_derive_key(c->password, c->salt_hex, account_key) != 0) {
        if (c->cbs.on_auth_result) {
            c->cbs.on_auth_result(c->cbs.user_data, 0, "Salt/Key khong hop le (phai la 32 ky tu hex)", "");
        }
        goto cleanup;
    }

    rx_buf = (uint8_t *)malloc(UAV_MAX_PAYLOAD);
    hist_chunk = (uint8_t *)malloc(256u * sizeof(uav_telemetry_t));
    if (!rx_buf || !hist_chunk) {
        if (c->cbs.on_auth_result) {
            c->cbs.on_auth_result(c->cbs.user_data, 0, "Khong du bo nho cap phat buffer TCP", "");
        }
        goto cleanup;
    }

    snprintf(
        log_buf,
        sizeof(log_buf),
        "[C Core] Dang ket noi TCP v1 toi %s:%u (ID='%s')...",
        c->server_ip,
        (unsigned)c->tcp_port,
        c->device_id
    );
    emit_log(c, log_buf);

    err_buf[0] = '\0';
    if (uav_tcp_connect_timeout(
            c->server_ip,
            c->tcp_port,
            c->connect_timeout_ms,
            &sock,
            err_buf,
            sizeof(err_buf)
        ) != 0) {
        emit_closed = 1;
        copy_cstr(close_reason, sizeof(close_reason), err_buf[0] ? err_buf : "Ket noi TCP that bai");
        goto cleanup;
    }

    uav_mutex_lock(&c->state_mu);
    c->sock = sock;
    if (!c->running) {
        uav_mutex_unlock(&c->state_mu);
        emit_closed = 1;
        goto cleanup;
    }
    uav_mutex_unlock(&c->state_mu);

    /* 1. Doc AUTH_CHALLENGE (0x01) */
    {
        uav_header_t ch_hdr;
        char nonce_hex[33];
        uint8_t digest[32];
        uint8_t auth_payload[96];
        size_t auth_len = 0;
        uint8_t frame[128];
        size_t frame_len = 0;
        uav_header_t res_hdr;
        uint16_t auth_status = 0;
        uint8_t token[16];
        char token_hex[33];

        if (uav_recv_frame(sock, &ch_hdr, rx_buf, UAV_MAX_PAYLOAD, err_buf, sizeof(err_buf)) != 0) {
            emit_closed = 1;
            copy_cstr(close_reason, sizeof(close_reason), err_buf);
            goto cleanup;
        }
        if (ch_hdr.msg_type != UAV_OP_AUTH_CHALLENGE || ch_hdr.payload_len != 16u) {
            snprintf(
                err_buf,
                sizeof(err_buf),
                "Ky vong AUTH_CHALLENGE (0x01, 16B), nhan msg_type=0x%02X (%uB)",
                (unsigned)ch_hdr.msg_type,
                (unsigned)ch_hdr.payload_len
            );
            if (c->cbs.on_auth_result) {
                c->cbs.on_auth_result(c->cbs.user_data, 0, err_buf, "");
            }
            goto cleanup;
        }

        uav_hex_encode(rx_buf, 16u, nonce_hex);
        nonce_hex[16] = '\0';
        snprintf(log_buf, sizeof(log_buf), "[RX <- TCP] AUTH_CHALLENGE (0x01) | nonce=%s...", nonce_hex);
        emit_log(c, log_buf);

        /* 2. Tinh digest = SHA256(nonce || SHA256(salt || password)) va gui AUTH_REQ (0x02, seq=1) */
        uav_proto_auth_digest(rx_buf, account_key, digest);
        if (uav_proto_pack_auth_req(UAV_ROLE_USER, c->device_id, digest, auth_payload, sizeof(auth_payload), &auth_len) != 0) {
            if (c->cbs.on_auth_result) {
                c->cbs.on_auth_result(c->cbs.user_data, 0, "Device ID phai la ASCII 1..31 ky tu", "");
            }
            goto cleanup;
        }
        uav_proto_pack_frame(UAV_OP_AUTH_REQ, 1u, auth_payload, (uint32_t)auth_len, frame, sizeof(frame), &frame_len);
        if (uav_send_all(sock, frame, frame_len) != 0) {
            emit_closed = 1;
            copy_cstr(close_reason, sizeof(close_reason), "Khong gui duoc AUTH_REQ qua TCP");
            goto cleanup;
        }
        snprintf(log_buf, sizeof(log_buf), "[TX -> TCP] AUTH_REQ (0x02) | role=USER | id='%s'", c->device_id);
        emit_log(c, log_buf);

        /* 3. Doc phan hoi AUTH_RES (0x03) hoac ERROR (0x7F) */
        if (uav_recv_frame(sock, &res_hdr, rx_buf, UAV_MAX_PAYLOAD, err_buf, sizeof(err_buf)) != 0) {
            emit_closed = 1;
            copy_cstr(close_reason, sizeof(close_reason), err_buf);
            goto cleanup;
        }
        if (res_hdr.msg_type == UAV_OP_ERROR) {
            uav_error_msg_t err_msg;
            if (uav_proto_unpack_error(rx_buf, res_hdr.payload_len, &err_msg) == 0) {
                snprintf(
                    err_buf,
                    sizeof(err_buf),
                    "Loi xac thuc (%s): %s",
                    uav_proto_error_label_vi(err_msg.status),
                    err_msg.message
                );
            } else {
                snprintf(err_buf, sizeof(err_buf), "Server tra ve ERROR khong hop le khi xac thuc");
            }
            if (c->cbs.on_auth_result) {
                c->cbs.on_auth_result(c->cbs.user_data, 0, err_buf, "");
            }
            goto cleanup;
        }
        if (res_hdr.msg_type != UAV_OP_AUTH_RES) {
            snprintf(err_buf, sizeof(err_buf), "Phan hoi khong phai AUTH_RES (msg_type=0x%02X)", (unsigned)res_hdr.msg_type);
            if (c->cbs.on_auth_result) {
                c->cbs.on_auth_result(c->cbs.user_data, 0, err_buf, "");
            }
            goto cleanup;
        }
        if (uav_proto_unpack_auth_res(rx_buf, res_hdr.payload_len, &auth_status, token, token_hex) != 0) {
            if (c->cbs.on_auth_result) {
                c->cbs.on_auth_result(c->cbs.user_data, 0, "AUTH_RES sai dinh dang", "");
            }
            goto cleanup;
        }
        if (auth_status != UAV_OK) {
            if (c->cbs.on_auth_result) {
                c->cbs.on_auth_result(c->cbs.user_data, 0, uav_proto_error_label_vi(auth_status), "");
            }
            goto cleanup;
        }

        snprintf(log_buf, sizeof(log_buf), "Da ket noi Server v1 (%s:%u)", c->server_ip, (unsigned)c->tcp_port);
        if (c->cbs.on_auth_result) {
            c->cbs.on_auth_result(c->cbs.user_data, 1, log_buf, token_hex);
        }

        /* 4. Tu dong SUBSCRIBE (0x22, seq=2) va GET_STATUS (0x40, seq=3) */
        {
            uint8_t sub_payload[UAV_SUBSCRIBE_SIZE];
            uint8_t sub_frame[UAV_HEADER_SIZE + UAV_SUBSCRIBE_SIZE];
            size_t sub_len = 0;
            uint8_t st_frame[UAV_HEADER_SIZE];
            size_t st_len = 0;

            if (uav_proto_pack_subscribe(c->uav_id, c->rate_hz, sub_payload) != 0) {
                emit_closed = 1;
                copy_cstr(close_reason, sizeof(close_reason), "rate_hz SUBSCRIBE khong hop le");
                goto cleanup;
            }
            uav_proto_pack_frame(UAV_OP_SUBSCRIBE, 2u, sub_payload, UAV_SUBSCRIBE_SIZE, sub_frame, sizeof(sub_frame), &sub_len);
            if (uav_send_all(sock, sub_frame, sub_len) != 0) {
                emit_closed = 1;
                copy_cstr(close_reason, sizeof(close_reason), "Khong gui duoc SUBSCRIBE");
                goto cleanup;
            }
            uav_mutex_lock(&c->state_mu);
            c->subscribed = 1;
            uav_mutex_unlock(&c->state_mu);
            snprintf(
                log_buf,
                sizeof(log_buf),
                "[TX -> TCP] SUBSCRIBE (0x22) | uav_id=%u, rate=%uHz",
                (unsigned)c->uav_id,
                (unsigned)c->rate_hz
            );
            emit_log(c, log_buf);

            uav_proto_pack_frame(UAV_OP_GET_STATUS, 3u, NULL, 0u, st_frame, sizeof(st_frame), &st_len);
            if (uav_send_all(sock, st_frame, st_len) != 0) {
                emit_closed = 1;
                copy_cstr(close_reason, sizeof(close_reason), "Khong gui duoc GET_STATUS");
                goto cleanup;
            }
        }
    }

    /* 5. Vong lap trao doi TCP chinh (giong 100% network_worker.py) */
    emit_closed = 1;
    {
        uint64_t last_telem_ms = uav_now_ms();
        int telem_timed_out = 0;

        while (get_running_flag(c)) {
            send_node_t *node;
            int sel;
            uint64_t now_ms;
            uav_header_t rx_hdr;

            while ((node = queue_pop(c)) != NULL) {
                int send_rc = uav_send_all(sock, node->frame, node->len);
                if (send_rc != 0) {
                    free(node->frame);
                    free(node);
                    copy_cstr(close_reason, sizeof(close_reason), "Loi ghi du lieu ra kenh TCP");
                    goto cleanup;
                }
                if (c->cbs.on_command_sent) {
                    c->cbs.on_command_sent(c->cbs.user_data, node->desc);
                }
                free(node->frame);
                free(node);
            }

            sel = uav_sock_wait_readable(sock, 50u);
            if (sel < 0) {
                if (get_running_flag(c)) {
                    copy_cstr(close_reason, sizeof(close_reason), "Loi ngoai le tren kenh TCP");
                }
                break;
            }

            now_ms = uav_now_ms();
            if (sel == 0) {
                int is_sub;
                uav_mutex_lock(&c->state_mu);
                is_sub = c->subscribed;
                uav_mutex_unlock(&c->state_mu);

                if (is_sub && !telem_timed_out && (now_ms - last_telem_ms) >= (uint64_t)c->telemetry_timeout_ms) {
                    telem_timed_out = 1;
                    if (c->cbs.on_telemetry_timeout) {
                        c->cbs.on_telemetry_timeout(c->cbs.user_data, 1);
                    }
                }
                continue;
            }

            if (uav_recv_frame(sock, &rx_hdr, rx_buf, UAV_MAX_PAYLOAD, err_buf, sizeof(err_buf)) != 0) {
                if (get_running_flag(c)) {
                    copy_cstr(close_reason, sizeof(close_reason), err_buf);
                }
                break;
            }

            switch (rx_hdr.msg_type) {
                case UAV_OP_BRANCH_MESSAGE:
                    if (rx_hdr.payload_len >= 2 && rx_buf[0] >= 1 && rx_buf[0] <= 2 &&
                        c->cbs.on_branch_message) {
                        if (rx_buf[1] == UAV_OP_TELEMETRY_PUSH && rx_hdr.payload_len == 54) {
                            last_telem_ms = now_ms;
                            if (telem_timed_out && c->cbs.on_telemetry_timeout)
                                c->cbs.on_telemetry_timeout(c->cbs.user_data, 0);
                            telem_timed_out = 0;
                        }
                        c->cbs.on_branch_message(c->cbs.user_data, rx_buf[0], rx_buf[1],
                                                 rx_buf + 2, rx_hdr.payload_len - 2);
                    }
                    break;
                case UAV_OP_TELEMETRY_PUSH: {
                    uav_telemetry_t telem;
                    if (rx_hdr.payload_len == UAV_TELEMETRY_SIZE &&
                        uav_proto_unpack_telemetry(rx_buf, &telem) == 0) {
                        last_telem_ms = now_ms;
                        if (telem_timed_out) {
                            telem_timed_out = 0;
                            if (c->cbs.on_telemetry_timeout) {
                                c->cbs.on_telemetry_timeout(c->cbs.user_data, 0);
                            }
                        }
                        if (c->cbs.on_telemetry) {
                            c->cbs.on_telemetry(c->cbs.user_data, &telem);
                        }
                    }
                    break;
                }
                case UAV_OP_CMD_ACK: {
                    uav_cmd_ack_t ack;
                    if (uav_proto_unpack_cmd_ack(rx_buf, rx_hdr.payload_len, &ack) == 0) {
                        if (c->cbs.on_cmd_ack) {
                            c->cbs.on_cmd_ack(c->cbs.user_data, &ack);
                        }
                    }
                    break;
                }
                case UAV_OP_PING: {
                    uint8_t pong_frame[UAV_HEADER_SIZE];
                    size_t pong_len = 0;
                    uav_proto_pack_frame(UAV_OP_PONG, rx_hdr.seq, NULL, 0u, pong_frame, sizeof(pong_frame), &pong_len);
                    if (uav_send_all(sock, pong_frame, pong_len) != 0) {
                        if (get_running_flag(c)) {
                            copy_cstr(close_reason, sizeof(close_reason), "Khong gui duoc PONG");
                        }
                        goto cleanup;
                    }
                    break;
                }
                case UAV_OP_PONG:
                    break;

                case UAV_OP_STATUS_RES: {
                    uav_status_res_t st;
                    if (uav_proto_unpack_status_res(rx_buf, rx_hdr.payload_len, &st) == 0) {
                        if (st.status == UAV_OK) {
                            last_telem_ms = now_ms;
                            if (telem_timed_out) {
                                telem_timed_out = 0;
                                if (c->cbs.on_telemetry_timeout) {
                                    c->cbs.on_telemetry_timeout(c->cbs.user_data, 0);
                                }
                            }
                        }
                        if (c->cbs.on_status) {
                            c->cbs.on_status(c->cbs.user_data, &st);
                        }
                    }
                    break;
                }
                case UAV_OP_HISTORY_RES: {
                    uint16_t h_status = 0;
                    uint16_t h_count = 0;
                    uav_telemetry_t *samples_tmp = (uav_telemetry_t *)hist_chunk;
                    if (uav_proto_unpack_history_res(rx_buf, rx_hdr.payload_len, &h_status, &h_count, samples_tmp, 256u) == 0) {
                        history_slot_t *slot = history_get_slot(c, rx_hdr.seq);
                        if (h_status != UAV_OK) {
                            history_free_slot(slot);
                            if (c->cbs.on_history) {
                                c->cbs.on_history(c->cbs.user_data, h_status, NULL, 0u);
                            }
                        } else if (h_count == 0u) {
                            if (c->cbs.on_history) {
                                c->cbs.on_history(c->cbs.user_data, UAV_OK, slot->samples, slot->count);
                            }
                            history_free_slot(slot);
                        } else {
                            if (history_append(slot, samples_tmp, h_count) != 0) {
                                history_free_slot(slot);
                                if (c->cbs.on_history) {
                                    c->cbs.on_history(c->cbs.user_data, UAV_ERR_INTERNAL, NULL, 0u);
                                }
                            }
                        }
                    }
                    break;
                }
                case UAV_OP_EVENT: {
                    uav_event_t ev;
                    if (uav_proto_unpack_event(rx_buf, rx_hdr.payload_len, &ev) == 0) {
                        if (c->cbs.on_event) {
                            c->cbs.on_event(c->cbs.user_data, &ev);
                        }
                    }
                    break;
                }
                case UAV_OP_ERROR: {
                    uav_error_msg_t err_msg;
                    if (uav_proto_unpack_error(rx_buf, rx_hdr.payload_len, &err_msg) == 0) {
                        if (c->cbs.on_error) {
                            c->cbs.on_error(c->cbs.user_data, &err_msg);
                        }
                    }
                    break;
                }
                default: {
                    snprintf(
                        log_buf,
                        sizeof(log_buf),
                        "[RX <- TCP] Khung la msg_type=0x%02X, seq=%u, len=%uB",
                        (unsigned)rx_hdr.msg_type,
                        (unsigned)rx_hdr.seq,
                        (unsigned)rx_hdr.payload_len
                    );
                    emit_log(c, log_buf);
                    break;
                }
            }
        }
    }

cleanup:
    uav_mutex_lock(&c->state_mu);
    c->running = 0;
    c->subscribed = 0;
    sock = c->sock;
    c->sock = UAV_INVALID_SOCK;
    uav_mutex_unlock(&c->state_mu);

    if (sock != UAV_INVALID_SOCK) {
        uav_sock_close(sock);
    }
    queue_clear(c);
    history_clear_all(c);
    free(rx_buf);
    free(hist_chunk);
    uav_net_cleanup();

    if (emit_closed && c->cbs.on_connection_closed) {
        c->cbs.on_connection_closed(c->cbs.user_data, close_reason);
    }

exit_no_net:
    uav_mutex_lock(&c->state_mu);
    c->running = 0;
    c->thread_alive = 0;
    uav_mutex_unlock(&c->state_mu);
}

void uav_client_get_abi_sizes(uav_abi_sizes_t *out_sizes) {
    if (!out_sizes) {
        return;
    }
    out_sizes->telemetry_size  = (uint32_t)sizeof(uav_telemetry_t);
    out_sizes->waypoint_size   = (uint32_t)sizeof(uav_waypoint_t);
    out_sizes->cmd_ack_size    = (uint32_t)sizeof(uav_cmd_ack_t);
    out_sizes->status_res_size = (uint32_t)sizeof(uav_status_res_t);
    out_sizes->event_size      = (uint32_t)sizeof(uav_event_t);
    out_sizes->error_msg_size  = (uint32_t)sizeof(uav_error_msg_t);
    out_sizes->config_size     = (uint32_t)sizeof(uav_client_config_t);
    out_sizes->callbacks_size  = (uint32_t)sizeof(uav_client_callbacks_t);
}

uav_client_t *uav_client_create(
    const uav_client_config_t *cfg,
    const uav_client_callbacks_t *cbs
) {
    uav_client_t *c;
    if (!cfg || !cbs) {
        return NULL;
    }
    c = (uav_client_t *)calloc(1, sizeof(*c));
    if (!c) {
        return NULL;
    }
    copy_cstr(c->server_ip, sizeof(c->server_ip), cfg->server_ip ? cfg->server_ip : "127.0.0.1");
    c->tcp_port = cfg->tcp_port ? cfg->tcp_port : 8080u;
    copy_cstr(c->device_id, sizeof(c->device_id), cfg->device_id ? cfg->device_id : "operator");
    copy_cstr(c->password, sizeof(c->password), cfg->password ? cfg->password : "");
    copy_cstr(c->salt_hex, sizeof(c->salt_hex), cfg->salt_hex ? cfg->salt_hex : UAV_DEFAULT_SALT_HEX);
    c->uav_id = cfg->uav_id ? cfg->uav_id : (cbs && cbs->on_branch_message ? 0u : 1u);
    c->rate_hz = cfg->rate_hz;
    c->connect_timeout_ms = cfg->connect_timeout_ms ? cfg->connect_timeout_ms : 5000u;
    c->telemetry_timeout_ms = cfg->telemetry_timeout_ms ? cfg->telemetry_timeout_ms : 3000u;
    c->cbs = *cbs;
    c->sock = UAV_INVALID_SOCK;
    c->seq = 3u;

    uav_mutex_init(&c->state_mu);
    uav_mutex_init(&c->queue_mu);
    return c;
}

int uav_client_start(uav_client_t *c) {
    if (!c) {
        return -1;
    }
    uav_mutex_lock(&c->state_mu);
    if (c->thread_started) {
        uav_mutex_unlock(&c->state_mu);
        return -1;
    }
    c->running = 1;
    c->thread_alive = 1;
    c->thread_started = 1;
    c->thread_joined = 0;
    uav_mutex_unlock(&c->state_mu);

    if (uav_thread_create(&c->thread, client_thread_fn, c) != 0) {
        uav_mutex_lock(&c->state_mu);
        c->running = 0;
        c->thread_alive = 0;
        c->thread_started = 0;
        uav_mutex_unlock(&c->state_mu);
        return -1;
    }
    return 0;
}

void uav_client_stop(uav_client_t *c) {
    if (!c) {
        return;
    }
    uav_mutex_lock(&c->state_mu);
    c->running = 0;
    if (c->sock != UAV_INVALID_SOCK) {
        uav_sock_shutdown(c->sock);
    }
    uav_mutex_unlock(&c->state_mu);
}

int uav_client_wait(uav_client_t *c, uint32_t timeout_ms) {
    uint64_t deadline;
    int alive;
    if (!c) {
        return 1;
    }
    uav_mutex_lock(&c->state_mu);
    if (!c->thread_started || c->thread_joined) {
        uav_mutex_unlock(&c->state_mu);
        return 1;
    }
    uav_mutex_unlock(&c->state_mu);

    deadline = uav_now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        uav_mutex_lock(&c->state_mu);
        alive = c->thread_alive;
        uav_mutex_unlock(&c->state_mu);
        if (!alive) {
            break;
        }
        if (timeout_ms > 0u && uav_now_ms() >= deadline) {
            return 0;
        }
        uav_sleep_ms(10u);
    }

    uav_thread_join(&c->thread);
    uav_mutex_lock(&c->state_mu);
    c->thread_joined = 1;
    uav_mutex_unlock(&c->state_mu);
    return 1;
}

int uav_client_is_running(uav_client_t *c) {
    int res;
    if (!c) {
        return 0;
    }
    uav_mutex_lock(&c->state_mu);
    res = c->thread_alive ? 1 : 0;
    uav_mutex_unlock(&c->state_mu);
    return res;
}

void uav_client_destroy(uav_client_t *c) {
    if (!c) {
        return;
    }
    uav_client_stop(c);
    uav_mutex_lock(&c->state_mu);
    if (c->thread_started && !c->thread_joined) {
        uav_mutex_unlock(&c->state_mu);
        uav_thread_join(&c->thread);
        uav_mutex_lock(&c->state_mu);
        c->thread_joined = 1;
    }
    uav_mutex_unlock(&c->state_mu);

    queue_clear(c);
    history_clear_all(c);
    uav_mutex_destroy(&c->queue_mu);
    uav_mutex_destroy(&c->state_mu);
    free(c);
}

/* ================================================================== */
/* Public thread-safe command APIs                                    */
/* ================================================================== */

uint32_t uav_client_send_targeted(uav_client_t *c, uint8_t targets, uint8_t type,
                                  const uint8_t *payload, uint32_t size) {
    uint8_t routed[2 + 2 + UAV_MAX_WAYPOINTS * UAV_WAYPOINT_SIZE];
    char desc[192];
    uint32_t seq;
    if (!c || targets < 1 || targets > 3 ||
        !((type >= UAV_OP_CMD_TAKEOFF && type <= UAV_OP_CMD_SET_MODE) || type == UAV_OP_CMD_CALIB) ||
        size > sizeof(routed) - 2 || (size && !payload))
        return 0;
    routed[0] = targets;
    routed[1] = type;
    if (size) memcpy(routed + 2, payload, size);
    seq = next_seq(c);
    snprintf(desc, sizeof(desc), "[TX -> TCP] %s | seq=%u | targets=%s",
             uav_proto_opcode_name(type), (unsigned)seq,
             targets == 1 ? "REAL" : targets == 2 ? "SIM" : "REAL+SIM");
    return queue_push_frame(c, UAV_OP_ROUTED_COMMAND, seq, routed, size + 2, desc) == 0 ? seq : 0;
}

uint32_t uav_client_send_arm(uav_client_t *c) {
    uint32_t seq;
    char desc[192];
    if (!c) return 0u;
    seq = next_seq(c);
    snprintf(desc, sizeof(desc), "[TX -> TCP] CMD_ARM/DISARM (0x14) | seq=%u", (unsigned)seq);
    return queue_push_frame(c, UAV_OP_CMD_ARM, seq, NULL, 0u, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_takeoff(uav_client_t *c) {
    uint32_t seq;
    char desc[192];
    if (!c) return 0u;
    seq = next_seq(c);
    snprintf(desc, sizeof(desc), "[TX -> TCP] CMD_TAKEOFF (0x10) | seq=%u", (unsigned)seq);
    return queue_push_frame(c, UAV_OP_CMD_TAKEOFF, seq, NULL, 0u, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_land(uav_client_t *c) {
    uint32_t seq;
    char desc[192];
    if (!c) return 0u;
    seq = next_seq(c);
    snprintf(desc, sizeof(desc), "[TX -> TCP] CMD_LAND (0x11) | seq=%u", (unsigned)seq);
    return queue_push_frame(c, UAV_OP_CMD_LAND, seq, NULL, 0u, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_rtl(uav_client_t *c) {
    uint32_t seq;
    char desc[192];
    if (!c) return 0u;
    seq = next_seq(c);
    snprintf(desc, sizeof(desc), "[TX -> TCP] CMD_RTL (0x12) | seq=%u", (unsigned)seq);
    return queue_push_frame(c, UAV_OP_CMD_RTL, seq, NULL, 0u, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_goto(
    uav_client_t *c,
    int32_t lat_e7,
    int32_t lon_e7,
    int32_t alt_cm
) {
    uint8_t payload[UAV_CMD_GOTO_SIZE];
    uint32_t seq;
    char desc[192];
    if (!c || uav_proto_pack_goto(lat_e7, lon_e7, alt_cm, payload) != 0) {
        return 0u;
    }
    seq = next_seq(c);
    snprintf(
        desc,
        sizeof(desc),
        "[TX -> TCP] CMD_GOTO (0x13) | seq=%u | lat_e7=%d, lon_e7=%d, alt=%dcm",
        (unsigned)seq,
        (int)lat_e7,
        (int)lon_e7,
        (int)alt_cm
    );
    return queue_push_frame(c, UAV_OP_CMD_GOTO, seq, payload, UAV_CMD_GOTO_SIZE, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_waypoints(
    uav_client_t *c,
    const uav_waypoint_t *items,
    uint16_t count
) {
    uint8_t payload[2u + UAV_MAX_WAYPOINTS * UAV_WAYPOINT_SIZE];
    size_t payload_len = 0;
    uint32_t seq;
    char desc[192];

    if (!c || uav_proto_pack_waypoints(items, count, payload, sizeof(payload), &payload_len) != 0) {
        return 0u;
    }
    seq = next_seq(c);
    snprintf(
        desc,
        sizeof(desc),
        "[TX -> TCP] CMD_WAYPOINT (0x15) | seq=%u | So diem: %u (%uB)",
        (unsigned)seq,
        (unsigned)count,
        (unsigned)payload_len
    );
    return queue_push_frame(c, UAV_OP_CMD_WAYPOINT, seq, payload, (uint32_t)payload_len, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_set_mode(uav_client_t *c, uint8_t mode) {
    uint8_t payload[1];
    uint32_t seq;
    char desc[192];
    const char *mname = (mode == 0u) ? "AUTO" : (mode == 1u ? "HOLD" : "MANUAL");

    if (!c || uav_proto_pack_set_mode(mode, payload) != 0) {
        return 0u;
    }
    seq = next_seq(c);
    snprintf(desc, sizeof(desc), "[TX -> TCP] CMD_SET_MODE (0x16) | seq=%u | mode=%s", (unsigned)seq, mname);
    return queue_push_frame(c, UAV_OP_CMD_SET_MODE, seq, payload, 1u, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_subscribe(uav_client_t *c, uint32_t uav_id, uint8_t rate_hz) {
    uint8_t payload[UAV_SUBSCRIBE_SIZE];
    uint32_t seq;
    char desc[192];

    if (!c || uav_proto_pack_subscribe(uav_id, rate_hz, payload) != 0) {
        return 0u;
    }
    seq = next_seq(c);
    uav_mutex_lock(&c->state_mu);
    c->subscribed = 1;
    uav_mutex_unlock(&c->state_mu);

    snprintf(
        desc,
        sizeof(desc),
        "[TX -> TCP] SUBSCRIBE (0x22) | seq=%u | uav_id=%u, rate=%uHz",
        (unsigned)seq,
        (unsigned)uav_id,
        (unsigned)rate_hz
    );
    return queue_push_frame(c, UAV_OP_SUBSCRIBE, seq, payload, UAV_SUBSCRIBE_SIZE, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_unsubscribe(uav_client_t *c) {
    uint32_t seq;
    char desc[192];
    if (!c) return 0u;
    seq = next_seq(c);
    uav_mutex_lock(&c->state_mu);
    c->subscribed = 0;
    uav_mutex_unlock(&c->state_mu);

    snprintf(desc, sizeof(desc), "[TX -> TCP] UNSUBSCRIBE (0x23) | seq=%u", (unsigned)seq);
    return queue_push_frame(c, UAV_OP_UNSUBSCRIBE, seq, NULL, 0u, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_get_status(uav_client_t *c) {
    uint32_t seq;
    char desc[192];
    if (!c) return 0u;
    seq = next_seq(c);
    snprintf(desc, sizeof(desc), "[TX -> TCP] GET_STATUS (0x40) | seq=%u", (unsigned)seq);
    return queue_push_frame(c, UAV_OP_GET_STATUS, seq, NULL, 0u, desc) == 0 ? seq : 0u;
}

uint32_t uav_client_send_get_history(
    uav_client_t *c,
    uint64_t from_ms,
    uint64_t to_ms,
    uint32_t max_samples
) {
    uint8_t payload[UAV_GET_HISTORY_SIZE];
    uint32_t seq;
    char desc[192];
    if (!c || uav_proto_pack_get_history(from_ms, to_ms, max_samples, payload) != 0) {
        return 0u;
    }
    seq = next_seq(c);
    snprintf(
        desc,
        sizeof(desc),
        "[TX -> TCP] GET_HISTORY (0x42) | seq=%u | range=[%llu..%llu], max=%u",
        (unsigned)seq,
        (unsigned long long)from_ms,
        (unsigned long long)to_ms,
        (unsigned)max_samples
    );
    return queue_push_frame(c, UAV_OP_GET_HISTORY, seq, payload, UAV_GET_HISTORY_SIZE, desc) == 0 ? seq : 0u;
}
