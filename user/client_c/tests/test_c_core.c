#include "sha256.h"
#include "uav_client.h"
#include "uav_protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg));  \
            g_failures++;                                                      \
        }                                                                      \
    } while (0)

static void test_sha256_and_accounts(void) {
    uint8_t digest[32];
    char hex[65];
    uint8_t key[32];

    /* NIST vector: "" */
    uav_sha256_once((const uint8_t *)"", 0u, digest);
    uav_hex_encode(digest, 32u, hex);
    CHECK(
        strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
        "SHA-256 empty string mismatch"
    );

    /* NIST vector: "abc" */
    uav_sha256_once((const uint8_t *)"abc", 3u, digest);
    uav_hex_encode(digest, 32u, hex);
    CHECK(
        strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
        "SHA-256 'abc' mismatch"
    );

    /* Khop server/config/accounts.txt: operator / user-demo */
    CHECK(
        uav_proto_derive_key("user-demo", UAV_DEFAULT_SALT_HEX, key) == 0,
        "derive_key operator"
    );
    uav_hex_encode(key, 32u, hex);
    CHECK(
        strcmp(hex, "b37e0d5ddd4bc81f46f9d915d4e6f874b6ad37681df093214b7b5c705c51effd") == 0,
        "operator key mismatch with server/config/accounts.txt"
    );

    /* Khop server/config/accounts.txt: uav01 / uav-demo */
    CHECK(
        uav_proto_derive_key("uav-demo", UAV_DEFAULT_SALT_HEX, key) == 0,
        "derive_key uav01"
    );
    uav_hex_encode(key, 32u, hex);
    CHECK(
        strcmp(hex, "a8c7e4367718f9fccebef091e67ee4e03c1d6b19ef1f404111e30b35384572b7") == 0,
        "uav01 key mismatch with server/config/accounts.txt"
    );

    /* Raw 64-hex key mode (empty salt_hex) */
    CHECK(
        uav_proto_derive_key(
            "b37e0d5ddd4bc81f46f9d915d4e6f874b6ad37681df093214b7b5c705c51effd",
            "",
            key
        ) == 0,
        "derive_key raw hex mode"
    );
    uav_hex_encode(key, 32u, hex);
    CHECK(
        strcmp(hex, "b37e0d5ddd4bc81f46f9d915d4e6f874b6ad37681df093214b7b5c705c51effd") == 0,
        "raw hex mode mismatch"
    );

    printf("PASS test_sha256_and_accounts\n");
}

static void test_header_12_bytes(void) {
    uint8_t raw[UAV_HEADER_SIZE];
    uav_header_t hdr;
    uint8_t bad[UAV_HEADER_SIZE];

    CHECK(uav_proto_pack_header(UAV_OP_CMD_GOTO, 42u, 12u, raw) == 0, "pack_header");
    CHECK(raw[0] == 0xBEu && raw[1] == 0xEFu, "header magic BE");
    CHECK(raw[2] == 0x01u && raw[3] == UAV_OP_CMD_GOTO, "header version/type");
    CHECK(uav_be32_read(raw + 4) == 42u, "header seq");
    CHECK(uav_be32_read(raw + 8) == 12u, "header payload_len");

    CHECK(uav_proto_unpack_header(raw, &hdr) == 0, "unpack_header");
    CHECK(hdr.magic == UAV_MAGIC && hdr.version == 1u && hdr.msg_type == UAV_OP_CMD_GOTO, "hdr fields");
    CHECK(hdr.seq == 42u && hdr.payload_len == 12u, "hdr seq/len");

    memcpy(bad, raw, sizeof(bad));
    bad[0] = 0xAAu;
    CHECK(uav_proto_unpack_header(bad, &hdr) == -UAV_ERR_BAD_MAGIC, "reject bad magic");

    memcpy(bad, raw, sizeof(bad));
    bad[2] = 0x02u;
    CHECK(uav_proto_unpack_header(bad, &hdr) == -UAV_ERR_BAD_VERSION, "reject bad version");

    memcpy(bad, raw, sizeof(bad));
    uav_be32_write(bad + 8, UAV_MAX_PAYLOAD + 1u);
    CHECK(uav_proto_unpack_header(bad, &hdr) == -UAV_ERR_PAYLOAD_BIG, "reject oversize");

    printf("PASS test_header_12_bytes\n");
}

static void test_telemetry_52_bytes(void) {
    uav_telemetry_t t_in, t_out;
    uint8_t wire[UAV_TELEMETRY_SIZE];

    memset(&t_in, 0, sizeof(t_in));
    t_in.timestamp_ms      = 1700000000123ULL;
    t_in.lat_e7            = 210285110;
    t_in.lon_e7            = 1058048170;
    t_in.alt_cm            = 1250;
    t_in.roll_cdeg         = -325;
    t_in.pitch_cdeg        = 410;
    t_in.yaw_cdeg          = 18050;
    t_in.heading_cdeg      = 18100;
    t_in.ground_speed_cm_s = 345;
    t_in.battery_mv        = 11550;
    t_in.flight_mode       = UAV_MODE_AUTO;
    t_in.flags             = UAV_FLAG_ARMED | UAV_FLAG_GPS_FIX;
    t_in.satellites        = 14;
    t_in.rssi              = -62;
    t_in.temp_cdeg         = 2745;
    t_in.humidity_cpct     = 6520;
    t_in.pressure_x10hpa   = 10128;
    t_in.pm25_ugm3         = 24;
    t_in.wind_cm_s         = 180;
    memcpy(t_in.reserved, "123456", 6u);

    CHECK(uav_proto_pack_telemetry(&t_in, wire) == 0, "pack_telemetry");
    CHECK(uav_be64_read(wire + 0) == 1700000000123ULL, "offset 0 timestamp_ms");
    CHECK((int32_t)uav_be32_read(wire + 8) == 210285110, "offset 8 lat_e7");
    CHECK((int32_t)uav_be32_read(wire + 12) == 1058048170, "offset 12 lon_e7");
    CHECK((int32_t)uav_be32_read(wire + 16) == 1250, "offset 16 alt_cm");
    CHECK(uav_be16_read(wire + 30) == 11550u, "offset 30 battery_mv");
    CHECK(wire[32] == UAV_MODE_AUTO && wire[33] == (UAV_FLAG_ARMED | UAV_FLAG_GPS_FIX), "offset 32..33");
    CHECK(wire[34] == 14u && (int8_t)wire[35] == -62, "offset 34..35");
    CHECK(uav_be16_read(wire + 42) == 24u && uav_be16_read(wire + 44) == 180u, "offset 42..45");
    CHECK(memcmp(wire + 46, "123456", 6u) == 0, "offset 46..51 reserved");

    CHECK(uav_proto_unpack_telemetry(wire, &t_out) == 0, "unpack_telemetry");
    CHECK(memcmp(&t_in, &t_out, sizeof(uav_telemetry_t)) == 0, "telemetry struct roundtrip");

    CHECK(uav_proto_battery_percent(12600u) == 100, "3S 100%");
    CHECK(uav_proto_battery_percent(11550u) == 50, "3S 50%");
    CHECK(uav_proto_battery_percent(4200u) == 100, "1S 100%");
    CHECK(uav_proto_battery_percent(3750u) == 50, "1S 50%");

    printf("PASS test_telemetry_52_bytes\n");
}

static void test_payloads_roundtrip(void) {
    /* AUTH_REQ & AUTH_RES */
    {
        uint8_t digest[32];
        uint8_t buf[128];
        size_t len = 0;
        uint8_t res_ok[18];
        uint16_t st = 99;
        uint8_t tok[16];
        char tok_hex[33];

        memset(digest, 0xAB, sizeof(digest));
        CHECK(uav_proto_pack_auth_req(UAV_ROLE_USER, "operator", digest, buf, sizeof(buf), &len) == 0, "pack_auth_req");
        CHECK(len == 34u + 8u && buf[0] == 2u && buf[1] == 8u, "auth_req header fields");
        CHECK(memcmp(buf + 2, "operator", 8u) == 0, "auth_req id");
        CHECK(memcmp(buf + 10, digest, 32u) == 0, "auth_req digest");

        uav_be16_write(res_ok, 0u);
        for (int i = 0; i < 16; ++i) res_ok[2 + i] = (uint8_t)i;
        CHECK(uav_proto_unpack_auth_res(res_ok, 18u, &st, tok, tok_hex) == 0, "unpack_auth_res OK");
        CHECK(st == 0u && strcmp(tok_hex, "000102030405060708090a0b0c0d0e0f") == 0, "auth_res token_hex");
    }

    /* CMD_GOTO + bounds */
    {
        uint8_t g[UAV_CMD_GOTO_SIZE];
        CHECK(uav_proto_pack_goto(210000000, 1050000000, 150, g) == 0, "pack_goto valid");
        CHECK((int32_t)uav_be32_read(g) == 210000000 && (int32_t)uav_be32_read(g + 8) == 150, "goto wire");
        CHECK(uav_proto_pack_goto(900000001, 0, 10, g) != 0, "goto lat out of range");
        CHECK(uav_proto_pack_goto(0, 0, -1, g) != 0, "goto alt < 0");
    }

    /* CMD_WAYPOINT */
    {
        uav_waypoint_t wps[2];
        uint8_t wbuf[2 + 2 * UAV_WAYPOINT_SIZE];
        size_t wlen = 0;

        memset(wps, 0, sizeof(wps));
        wps[0].lat_e7 = 210285110; wps[0].lon_e7 = 1058048170; wps[0].alt_cm = 100;
        wps[0].hold_ms = 500; wps[0].action = 1; wps[0].radius_cm = 20;
        wps[1].lat_e7 = 210285200; wps[1].lon_e7 = 1058048300; wps[1].alt_cm = 120;
        wps[1].hold_ms = 0; wps[1].action = 0; wps[1].radius_cm = 50;

        CHECK(uav_proto_pack_waypoints(wps, 2u, wbuf, sizeof(wbuf), &wlen) == 0, "pack_waypoints");
        CHECK(wlen == 42u && uav_be16_read(wbuf) == 2u, "waypoints count");
        CHECK(uav_be16_read(wbuf + 2 + 12) == 500u && uav_be32_read(wbuf + 2 + 16) == 20u, "wp0 fields");
    }

    /* CMD_ACK, STATUS_RES, HISTORY_RES, EVENT, ERROR */
    {
        uint8_t ack_raw[UAV_CMD_ACK_SIZE] = {0, 0, UAV_OP_CMD_GOTO, 0, 0, 0, 9};
        uav_cmd_ack_t ack;
        CHECK(uav_proto_unpack_cmd_ack(ack_raw, sizeof(ack_raw), &ack) == 0, "unpack_cmd_ack");
        CHECK(ack.status == 0u && ack.cmd_type == UAV_OP_CMD_GOTO && ack.cmd_seq == 9u, "ack fields");

        uint8_t err_raw[3 + 5] = {0, UAV_ERR_UAV_OFFLINE, 5, 'o', 'f', 'f', 'l', 'n'};
        uav_error_msg_t err;
        CHECK(uav_proto_unpack_error(err_raw, sizeof(err_raw), &err) == 0, "unpack_error");
        CHECK(err.status == UAV_ERR_UAV_OFFLINE && strcmp(err.message, "offln") == 0, "error fields");

        uint8_t ev_raw[11 + 3];
        uav_event_t ev;
        uav_be16_write(ev_raw, UAV_EVENT_LOW_BATTERY);
        uav_be64_write(ev_raw + 2, 999999ULL);
        ev_raw[10] = 3u;
        memcpy(ev_raw + 11, "bat", 3u);
        CHECK(uav_proto_unpack_event(ev_raw, sizeof(ev_raw), &ev) == 0, "unpack_event");
        CHECK(ev.event_code == UAV_EVENT_LOW_BATTERY && ev.timestamp_ms == 999999ULL && strcmp(ev.message, "bat") == 0, "event fields");

        uint8_t h_raw[4 + UAV_TELEMETRY_SIZE];
        uav_telemetry_t sample_in, sample_out;
        uint16_t h_st = 99, h_cnt = 99;
        memset(&sample_in, 0, sizeof(sample_in));
        sample_in.alt_cm = 777;
        uav_be16_write(h_raw, UAV_OK);
        uav_be16_write(h_raw + 2, 1u);
        uav_proto_pack_telemetry(&sample_in, h_raw + 4);
        CHECK(uav_proto_unpack_history_res(h_raw, sizeof(h_raw), &h_st, &h_cnt, &sample_out, 1u) == 0, "unpack_history_res");
        CHECK(h_st == UAV_OK && h_cnt == 1u && sample_out.alt_cm == 777, "history sample");
    }

    printf("PASS test_payloads_roundtrip\n");
}

int main(void) {
    uav_abi_sizes_t sz;
    uav_client_get_abi_sizes(&sz);
    printf(
        "ABI sizes: telemetry=%u, waypoint=%u, cmd_ack=%u, status_res=%u, event=%u, error=%u, config=%u, cbs=%u\n",
        (unsigned)sz.telemetry_size,
        (unsigned)sz.waypoint_size,
        (unsigned)sz.cmd_ack_size,
        (unsigned)sz.status_res_size,
        (unsigned)sz.event_size,
        (unsigned)sz.error_msg_size,
        (unsigned)sz.config_size,
        (unsigned)sz.callbacks_size
    );

    test_sha256_and_accounts();
    test_header_12_bytes();
    test_telemetry_52_bytes();
    test_payloads_roundtrip();

    if (g_failures > 0) {
        fprintf(stderr, "TOTAL FAILURES: %d\n", g_failures);
        return 1;
    }
    printf("ALL C CORE UNIT TESTS PASSED!\n");
    return 0;
}
