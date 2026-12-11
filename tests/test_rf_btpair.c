/*
 * hub_rf's side of the remote's Bluetooth Pairing screen (payload/source/rf_btpair.c): the state
 * the remote gets from hub_btstack's status file. Not pairing, pairing open, a host waiting for a
 * code, a new host paired in the window, a known host that paired again (pairing ended early with
 * it connected), no status file (Bluetooth off), and addresses.
 *
 * Build: gcc -Wall -O2 -Ipayload/source tests/test_rf_btpair.c payload/source/rf_btpair.c \
 *            payload/source/cJSON.c -lpthread -lm
 */
#include "rf_btpair.h"
#include "rf_spi.h"

#include <stdio.h>
#include <string.h>

uint8_t g_tx_seq;
remote_version_t g_remote_versions[MAX_PAIRED_REMOTES];
paired_remote_t g_paired_remotes[MAX_PAIRED_REMOTES];

int http_request_local(int port, const char *method, const char *endpoint, const char *json_body,
                       char *resp, size_t resp_len, int timeout_ms) {
    (void)port; (void)method; (void)endpoint; (void)json_body; (void)timeout_ms;
    if (resp && resp_len) resp[0] = '\0';
    return 200;
}
int rf_send_frame(rf_frame_t *frame) { (void)frame; return 0; }
int rf_send_frame_acked(rf_frame_t *frame, int timeout_ms) { (void)frame; (void)timeout_ms; return 0; }

static int failures;
#define CHECK(cond, ...) do { if (cond) { printf("  [PASS] "); } else { printf("  [FAIL] "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

#define STATUS(pairing, pin_state, pin_name, host_conn, host_addr, hosts) \
    "{\"backend\":\"btstack\",\"host\":{\"connected\":" host_conn ",\"addr\":\"" host_addr "\",\"pairing\":" pairing "}," \
    "\"pin\":{\"state\":\"" pin_state "\",\"addr\":\"00:11:22:33:44:55\",\"name\":\"" pin_name "\"},\"hosts\":[" hosts "]}"

int main(void) {
    /* Both ends drop a frame rf_is_valid_frame() refuses: the request and the status (prompt) */
    for (uint8_t t = RF_MSG_BT_PAIR_REQUEST; t <= RF_MSG_BT_PAIR_STATUS; t++) {
        rf_frame_t f;
        rf_build_frame(&f, 2, t, 1, RF_FLAG_ACK_REQ, NULL, 0);
        uint8_t raw[32] = {0};
        memcpy(raw, &f, sizeof(f) < sizeof(raw) ? sizeof(f) : sizeof(raw));
        CHECK(rf_is_valid_frame(raw, sizeof(raw)), "rf_is_valid_frame() takes message type 0x%02X", t);
    }
    char addr[18], name[32];
    const char before[2][18] = { "AA:BB:CC:DD:EE:01", "AA:BB:CC:DD:EE:02" };
    uint8_t code;

    code = rf_btpair_status_from_json(NULL, before, 2, 0, addr, sizeof(addr), name, sizeof(name));
    CHECK(code == RF_BTP_NO_BT, "no status file: Bluetooth off (got %d)", code);

    code = rf_btpair_status_from_json(STATUS("false", "none", "", "false", "", ""), before, -1, 0, addr, sizeof(addr), name, sizeof(name));
    CHECK(code == RF_BTP_OFF, "idle: not pairing (got %d)", code);

    code = rf_btpair_status_from_json(STATUS("true", "none", "", "false", "", ""), before, 2, 0, addr, sizeof(addr), name, sizeof(name));
    CHECK(code == RF_BTP_OPEN, "pairing open (got %d)", code);

    code = rf_btpair_status_from_json(STATUS("true", "waiting", "PLAYSTATION(R)3", "false", "", ""), before, 2, 0, addr, sizeof(addr), name, sizeof(name));
    CHECK(code == RF_BTP_PIN_WAIT && strcmp(name, "PLAYSTATION(R)3") == 0 && strcmp(addr, "00:11:22:33:44:55") == 0,
          "a host waits for its code, with its name and address (got %d '%s' %s)", code, name, addr);

    code = rf_btpair_status_from_json(STATUS("false", "none", "", "true", "00:11:22:33:44:55",
                                             "{\"addr\":\"AA:BB:CC:DD:EE:01\",\"name\":\"PC\"},{\"addr\":\"00:11:22:33:44:55\",\"name\":\"PS3\"}"),
                                      before, 2, 1, addr, sizeof(addr), name, sizeof(name));
    CHECK(code == RF_BTP_PAIRED && strcmp(addr, "00:11:22:33:44:55") == 0 && strcmp(name, "PS3") == 0,
          "a new host in the window: paired (got %d %s '%s')", code, addr, name);

    code = rf_btpair_status_from_json(STATUS("false", "none", "", "false", "",
                                             "{\"addr\":\"aa:bb:cc:dd:ee:01\",\"name\":\"PC\"}"),
                                      before, 2, 0, addr, sizeof(addr), name, sizeof(name));
    CHECK(code == RF_BTP_OFF, "only known hosts (any case), ran out: ended, not paired (got %d)", code);

    code = rf_btpair_status_from_json(STATUS("false", "none", "", "true", "AA:BB:CC:DD:EE:02",
                                             "{\"addr\":\"AA:BB:CC:DD:EE:02\",\"name\":\"TV\"}"),
                                      before, 2, 1, addr, sizeof(addr), name, sizeof(name));
    CHECK(code == RF_BTP_PAIRED && strcmp(addr, "AA:BB:CC:DD:EE:02") == 0,
          "a known host paired again: ended early with it connected (got %d %s)", code, addr);

    code = rf_btpair_status_from_json(STATUS("false", "none", "", "true", "AA:BB:CC:DD:EE:02", ""), before, -1, 1,
                                      addr, sizeof(addr), name, sizeof(name));
    CHECK(code == RF_BTP_OFF, "no pairing started from a remote: never paired (got %d)", code);

    uint8_t b[6] = {0};
    CHECK(rf_btpair_parse_addr("00:11:22:33:44:55", b) && b[0] == 0x00 && b[2] == 0x22 && b[5] == 0x55, "address parsed");
    CHECK(!rf_btpair_parse_addr("", b) && !rf_btpair_parse_addr("PS3", b), "not an address");

    /* BD Remote bridge (RF_BTP_PROFILE_BDR) */
#define BDR(addr, conn, pairing) "{\"bd_remote\":{\"addr\":\"" addr "\",\"connected\":" conn ",\"pairing\":" pairing "},\"hosts\":[]}"
    const char *R = "00:66:77:88:99:AA";
    code = rf_btpair_bdr_status(NULL, "", 1, 0, addr, sizeof(addr));
    CHECK(code == RF_BTP_NO_BT, "BD Remote: no status file: Bluetooth off (got %d)", code);
    code = rf_btpair_bdr_status(BDR("", "false", "true"), "", 1, 0, addr, sizeof(addr));
    CHECK(code == RF_BTP_OPEN, "BD Remote: searching (got %d)", code);
    code = rf_btpair_bdr_status("{\"hosts\":[]}", "", 1, 1, addr, sizeof(addr));
    CHECK(code == RF_BTP_OPEN, "BD Remote: right after the request, still starting (got %d)", code);
    code = rf_btpair_bdr_status(BDR("00:66:77:88:99:AA", "true", "false"), "", 1, 0, addr, sizeof(addr));
    CHECK(code == RF_BTP_PAIRED && strcmp(addr, R) == 0, "BD Remote: a new remote registered (got %d %s)", code, addr);
    code = rf_btpair_bdr_status(BDR("00:66:77:88:99:AA", "false", "false"), "00:66:77:88:99:AA", 1, 0, addr, sizeof(addr));
    CHECK(code == RF_BTP_OFF && !addr[0], "BD Remote: search found none, old remote kept (got %d)", code);
    code = rf_btpair_bdr_status(BDR("00:66:77:88:99:AA", "true", "false"), "00:66:77:88:99:AA", 1, 0, addr, sizeof(addr));
    CHECK(code == RF_BTP_PAIRED, "BD Remote: the same remote registered again, connected (got %d)", code);
    code = rf_btpair_bdr_status(BDR("00:66:77:88:99:AA", "false", "false"), "", 0, 0, addr, sizeof(addr));
    CHECK(code == RF_BTP_PAIRED, "BD Remote: no search started: the registered remote (got %d)", code);
    code = rf_btpair_bdr_status("{\"hosts\":[]}", "", 0, 0, addr, sizeof(addr));
    CHECK(code == RF_BTP_OFF, "BD Remote: none registered (got %d)", code);

    printf(failures ? "FAILED: %d\n" : "OK\n", failures);
    return failures ? 1 : 0;
}
