/* hub_btstack's is_bt_device_id() (bt_remote.c, the real one, against the fake BTstack): its
 * per-id answers follow config/devices.json. A device saved as Bluetooth, then converted to a
 * combined device, is no longer taken for a Bluetooth device as a whole (its keys go to
 * hub_daemon, which sends each over its command's own transport), without a hub_btstack restart. */
#define TEST_DIR "/tmp/hng_bt_device_id_test"
#define DEVICES_FILE TEST_DIR "/devices.json"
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
/* bt_listen.c is not linked: bt_remote.c calls it when the remote is ready (kept at -O0) */
void bt_listen_remote_ready(void) {}
#include "../payload/source/hub_btstack/bt_remote.c"


#include <sys/stat.h>

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

static void write_devices(const char *json) {
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.tmp", DEVICES_FILE);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fputs(json, f);
    fclose(f);
    rename(tmp, DEVICES_FILE); /* as config_store saves it: a new file */
}

int main(void) {
    mkdir(TEST_DIR, 0755);
    write_devices("{\"devices\":[{\"id\":\"5\",\"name\":\"Shield\",\"type\":\"BT\",\"commands\":[]},"
                  "{\"id\":\"6\",\"name\":\"TV\",\"type\":\"IR\",\"commands\":[]}]}");
    CHECK(is_bt_device_id("5") == 1, "a BT device is a Bluetooth device");
    CHECK(is_bt_device_id("6") == 0, "an IR device is not");
    write_devices("{\"devices\":[{\"id\":\"5\",\"name\":\"Shield\",\"type\":\"Combined\",\"transports\":[\"bt\",\"plugin\"],"
                  "\"commands\":[]},{\"id\":\"6\",\"name\":\"TV\",\"type\":\"BT\",\"commands\":[]}]}");
    CHECK(is_bt_device_id("5") == 0, "converted to combined: no longer a Bluetooth device, without a restart");
    CHECK(is_bt_device_id("6") == 1, "turned into a BT device: seen at once");
    CHECK(is_bt_device_id("bt") == 1, "the bt target names stay Bluetooth");
    unlink(DEVICES_FILE);
    rmdir(TEST_DIR);
    if (s_fail) {
        printf("BT device id cache: FAILED\n");
        return 1;
    }
    printf("all BT device id cache checks passed\n");
    return 0;
}
