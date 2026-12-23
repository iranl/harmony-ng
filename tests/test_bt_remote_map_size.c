/* hub_btstack's Bluetooth remote map (bt_remote.c, the real one, against the fake BTstack): it
 * loads bt_remote_map.json below REMOTE_MAP_FILE_MAX (remote_slots.h), the size its save, its
 * restore and GET /api/remote-mapping take. It loaded up to 500000 bytes, so a map the editor got
 * as the empty default (and saved back over the real one) still worked on the remote. */
#define TEST_DIR "/tmp/hng_bt_remote_map_size_test"
#define DAEMON_PORT 9690
#define BT_FAKE_WITH_REMOTE
#include "bt_fake_btstack.h"

#include "../payload/source/hub_btstack/bt_state.c"
#include "../payload/source/hub_btstack/bt_paths.c"
#include "../payload/source/hub_btstack/bt_instance.c"
#include "../payload/source/bt_adapters.c"
#include "../payload/source/hub_btstack/bt_hid.c"
#if __has_include("../payload/source/hub_btstack/bt_hid_queue.c")
#include "../payload/source/hub_btstack/bt_hid_queue.c"
#endif
#include "../payload/source/hub_btstack/bt_cmd.c"
#include "../payload/source/hub_btstack/bt_reply.c"
#include "../payload/source/hub_btstack/bt_pairing.c"
/* the GATT client part of bt_remote.c, which this test does not run: just enough to build it */
#define HCI_EVENT_PACKET 0x04
#define GATT_EVENT_NOTIFICATION 0xA7
#define HCI_EVENT_GATTSERVICE_META 0xEC
#define GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED 0x01
#define GATTSERVICE_SUBEVENT_HID_SERVICE_DISCONNECTED 0x02
#define GATTSERVICE_SUBEVENT_HID_REPORT 0x03
static uint8_t hci_event_packet_get_type(const uint8_t *p) { return p[0]; }
static uint16_t gatt_event_notification_get_value_length(const uint8_t *p) { (void)p; return 0; }
static const uint8_t *gatt_event_notification_get_value(const uint8_t *p) { return p; }
static uint8_t hci_event_gattservice_meta_get_subevent_code(const uint8_t *p) { (void)p; return 0; }
static uint8_t gattservice_subevent_hid_service_connected_get_status(const uint8_t *p) { (void)p; return 0; }
static const uint8_t *gattservice_subevent_hid_report_get_report(const uint8_t *p) { return p; }
static uint16_t gattservice_subevent_hid_report_get_report_len(const uint8_t *p) { (void)p; return 0; }
void bt_listen_remote_ready(void) {}
#include "../payload/source/hub_btstack/bt_remote.c"

static int s_fail;

/* A valid map of exactly size bytes */
static void write_map(long size) {
    static const char head[] = "{\"activities\":{\"-1\":{\"up\":{\"action\":\"device_cmd\",\"deviceId\":\"63\",\"command\":\"Down\"}}},\"pad\":\"";
    FILE *f = fopen(MAP_FILE, "w");
    if (!f) exit(2);
    fputs(head, f);
    for (long i = (long)strlen(head); i < size - 2; i++) fputc('x', f);
    fputs("\"}", f);
    fclose(f);
}

static void check(const char *what, long size, int want_loaded) {
    write_map(size);
    bt_remote_invalidate_map();
    int loaded = get_cached_map() != NULL;
    printf("[%s] %s (%ld bytes: %s)\n", loaded == want_loaded ? "+" : "-", what, size, loaded ? "loaded" : "not loaded");
    if (loaded != want_loaded) s_fail = 1;
}

int main(void) {
    mkdir(TEST_DIR, 0755);
    check("a map one byte under the limit is loaded", REMOTE_MAP_FILE_MAX - 1, 1);
    check("a map at the limit is not (GET /api/remote-mapping answers 500 for it)", REMOTE_MAP_FILE_MAX, 0);
    check("nor one between the limit and the old 500000", 400000, 0);
    check("nor one of 500000 bytes", 500000, 0);
    bt_remote_invalidate_map();
    unlink(MAP_FILE);
    if (s_fail) {
        printf("[-] Bluetooth remote map size: FAILED\n");
        return 1;
    }
    printf("[+] Bluetooth remote map size: all passed\n");
    return 0;
}
