/* hub_daemon's routing of Bluetooth jobs to the hub_btstack of each adapter (bt_route.c, docs/API.md
 * 6.10): no file is one adapter, roles and a device's "btAdapter" pick the instance, a host address
 * finds its device, the file is followed when it changes, the listener hears the instances, and
 * the status files of all instances become one object. Built in tests/suite.d/40-bluetooth.sh with
 * -DTEST_HARNESS=1 (HARMONY_TEST_BT_ADAPTERS names the file) and BT_ROUTE_STATUS_FILE in the build
 * directory. */
#include "bt_route.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int g_dry_run; /* bt_common.h: hub_daemon's */
static int failed;
#define CHECK(c, ...) do { if (c) printf("  ok   "); else { printf("  FAIL "); failed++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static char s_heard[BT_ADAPTERS_MAX][BT_ADAPTER_ID_MAX + 1];
static int s_heard_n = -1, s_heard_calls;

static void heard(const char *const *ids, int n) {
    s_heard_calls++;
    s_heard_n = n;
    for (int i = 0; i < n && i < BT_ADAPTERS_MAX; i++) snprintf(s_heard[i], sizeof(s_heard[i]), "%s", ids[i]);
}

static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) {
        perror(path);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}

static cJSON *parse(const char *text) {
    cJSON *j = cJSON_Parse(text);
    if (!j) {
        printf("bad test JSON: %s\n", text);
        exit(2);
    }
    return j;
}

/* the status file of instance id */
static void write_status(const char *id, const char *text) {
    char path[160];
    if (bt_instance_path(path, sizeof(path), id, BT_ROUTE_STATUS_FILE) != 0) exit(2);
    write_text(path, text);
}

static const cJSON *host_by_addr(const cJSON *st, const char *addr) {
    const cJSON *h = NULL;
    cJSON_ArrayForEach(h, cJSON_GetObjectItemCaseSensitive(st, "hosts")) {
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(h, "addr");
        if (cJSON_IsString(a) && strcmp(a->valuestring, addr) == 0) return h;
    }
    return NULL;
}

static const char *str_of(const cJSON *o, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

int main(void) {
    const char *cfg = getenv("HARMONY_TEST_BT_ADAPTERS");
    if (!cfg || !cfg[0]) {
        printf("HARMONY_TEST_BT_ADAPTERS is not set\n");
        return 2;
    }
    unlink(cfg);
    char dir[160];
    snprintf(dir, sizeof(dir), "%s", BT_ROUTE_STATUS_FILE);
    *strrchr(dir, '/') = '\0';
    mkdir(dir, 0755);
    char p_default[160], p_usb1[160];
    bt_instance_path(p_default, sizeof(p_default), "default", BT_ROUTE_STATUS_FILE);
    bt_instance_path(p_usb1, sizeof(p_usb1), "usb1", BT_ROUTE_STATUS_FILE);
    unlink(p_default);
    unlink(p_usb1);

    printf("[-] no bt_adapters.json: one adapter, everything to \"default\"\n");
    bt_route_set_instances_listener(heard);
    bt_route_reload();
    bt_inst_id_t inst;
    CHECK(!bt_route_multi(), "not multi");
    bt_route_role(BT_ROLE_PAGE, inst);
    CHECK(strcmp(inst, "default") == 0, "page role: %s", inst);
    cJSON *dev = parse("{\"id\":\"1\",\"btAdapter\":\"usb1\"}");
    bt_route_device(dev, BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "default") == 0, "a device naming an adapter that is not configured: %s", inst);
    bt_inst_id_t ids[BT_ADAPTERS_MAX];
    CHECK(bt_route_instances(ids) == 1 && strcmp(ids[0], "default") == 0, "one instance");
    CHECK(s_heard_calls == 1 && s_heard_n == 0, "the listener hears no other instance (%d calls, %d ids)", s_heard_calls, s_heard_n);
    CHECK(strcmp(bt_route_file(), cfg) == 0, "the test file is the one in use");

    printf("[-] two adapters: roles, a device's btAdapter, a host address\n");
    write_text(cfg, "{\"adapters\":[{\"id\":\"default\",\"hci\":\"hci0\",\"label\":\"Internal\"},"
                    "{\"id\":\"usb1\",\"addr\":\"00:1b:dc:00:00:01\",\"label\":\"CSR dongle\"}],"
                    "\"roles\":{\"hid_host\":\"usb1\",\"page\":\"usb1\"}}");
    bt_route_reload();
    CHECK(bt_route_multi(), "multi");
    CHECK(s_heard_n == 1 && strcmp(s_heard[0], "usb1") == 0, "the listener hears usb1 (%d ids)", s_heard_n);
    bt_route_role(BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "usb1") == 0, "hid_host: %s", inst);
    bt_route_role(BT_ROLE_BLE_REMOTE, inst);
    CHECK(strcmp(inst, "default") == 0, "ble_remote, not in roles: %s", inst);
    bt_route_device(dev, BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "usb1") == 0, "device with btAdapter usb1: %s", inst);
    cJSON *dev_def = parse("{\"id\":\"2\",\"btAdapter\":\"default\"}");
    bt_route_device(dev_def, BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "default") == 0, "device with btAdapter default, against the role: %s", inst);
    cJSON *dev_bad = parse("{\"id\":\"3\",\"btAdapter\":\"usb9\"}");
    bt_route_device(dev_bad, BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "usb1") == 0, "device naming an unknown adapter goes by the role: %s", inst);
    bt_route_device(NULL, BT_ROLE_PAGE, inst);
    CHECK(strcmp(inst, "usb1") == 0, "no device: the role's: %s", inst);
    cJSON *devices = parse("{\"devices\":[{\"id\":\"5\",\"bdaddr\":\"AA:BB:CC:DD:EE:01\",\"btAdapter\":\"default\"},"
                           "{\"id\":\"6\",\"bdaddr\":\"AA:BB:CC:DD:EE:02\"}]}");
    bt_route_addr(devices, "aa:bb:cc:dd:ee:01", BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "default") == 0, "host of a device with btAdapter (address in lower case): %s", inst);
    bt_route_addr(devices, "AA:BB:CC:DD:EE:02", BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "usb1") == 0, "host of a device without one: the role's: %s", inst);
    bt_route_addr(devices, "AA:BB:CC:DD:EE:99", BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "usb1") == 0, "a host no device names: the role's: %s", inst);
    bt_route_addr(NULL, NULL, BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "usb1") == 0, "no list, no address: %s", inst);
    int n = bt_route_instances(ids);
    CHECK(n == 2 && strcmp(ids[0], "default") == 0 && strcmp(ids[1], "usb1") == 0, "two instances, default first");

    printf("[-] the merged status of both instances\n");
    char st_default[512], st_usb1[512];
    snprintf(st_default, sizeof(st_default),
             "{\"pid\":%d,\"state\":\"listening\",\"instance\":\"default\",\"hci\":0,"
             "\"host\":{\"pairing\":false},\"hosts\":[{\"addr\":\"AA:BB:CC:DD:EE:01\",\"connected\":true},"
             "{\"addr\":\"AA:BB:CC:DD:EE:03\",\"connected\":false}]}", (int)getpid());
    snprintf(st_usb1, sizeof(st_usb1),
             "{\"pid\":0,\"state\":\"pairing\",\"instance\":\"usb1\",\"hci\":1,\"manufacturer\":10,\"addr\":\"00:1B:DC:00:00:01\","
             "\"host\":{\"pairing\":true},\"pin\":{\"state\":\"waiting\"},"
             "\"hosts\":[{\"addr\":\"AA:BB:CC:DD:EE:02\",\"connected\":false},{\"addr\":\"aa:bb:cc:dd:ee:03\"}]}");
    write_status("default", st_default);
    write_status("usb1", st_usb1);
    int missing = -1;
    cJSON *m = bt_route_status_merged(&missing);
    CHECK(m != NULL && missing == 0, "merged");
    CHECK(strcmp(str_of(m, "instance"), "usb1") == 0, "the top level is the hid_host instance's (%s)", str_of(m, "instance"));
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(m, "hosts")) == 3, "three hosts: one paired with both counted once");
    CHECK(strcmp(str_of(host_by_addr(m, "AA:BB:CC:DD:EE:01"), "adapter"), "default") == 0, "host 01 on default");
    CHECK(strcmp(str_of(host_by_addr(m, "AA:BB:CC:DD:EE:02"), "adapter"), "usb1") == 0, "host 02 on usb1");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(host_by_addr(m, "AA:BB:CC:DD:EE:01"), "connected")), "host 01 keeps connected");
    CHECK(strcmp(str_of(cJSON_GetObjectItemCaseSensitive(m, "pin"), "state"), "waiting") == 0, "pin waiting");
    const cJSON *ads = cJSON_GetObjectItemCaseSensitive(m, "adapters");
    CHECK(cJSON_GetArraySize(ads) == 2, "two adapters");
    const cJSON *a0 = cJSON_GetArrayItem(ads, 0), *a1 = cJSON_GetArrayItem(ads, 1);
    CHECK(strcmp(str_of(a0, "id"), "default") == 0 && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(a0, "running")),
          "default runs (its pid is alive)");
    CHECK(strcmp(str_of(a1, "id"), "usb1") == 0 && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(a1, "running")),
          "usb1 does not (no pid)");
    CHECK(strcmp(str_of(a1, "addr"), "00:1B:DC:00:00:01") == 0 && strcmp(str_of(a1, "label"), "CSR dongle") == 0,
          "configured address and label");
    CHECK(cJSON_GetObjectItemCaseSensitive(a1, "manufacturer") && cJSON_GetObjectItemCaseSensitive(a1, "hci"), "its manufacturer and hci");
    CHECK(strcmp(str_of(a1, "local_addr"), "00:1B:DC:00:00:01") == 0, "the controller's address as local_addr");
    cJSON_Delete(m);

    printf("[-] a host paired with both adapters, connected on the other one\n");
    char st_default2[512];
    snprintf(st_default2, sizeof(st_default2),
             "{\"pid\":%d,\"state\":\"listening\",\"instance\":\"default\",\"hci\":0,"
             "\"host\":{\"pairing\":false},\"hosts\":[{\"addr\":\"AA:BB:CC:DD:EE:01\",\"connected\":true},"
             "{\"addr\":\"AA:BB:CC:DD:EE:03\",\"connected\":true}]}", (int)getpid());
    write_status("default", st_default2);
    m = bt_route_status_merged(&missing);
    const cJSON *h03 = host_by_addr(m, "aa:bb:cc:dd:ee:03");
    if (!h03) h03 = host_by_addr(m, "AA:BB:CC:DD:EE:03");
    CHECK(m && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(m, "hosts")) == 3, "still three hosts");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(h03, "connected")) && strcmp(str_of(h03, "adapter"), "default") == 0,
          "host 03 shows connected, on default (%s)", str_of(h03, "adapter"));
    cJSON_Delete(m);

    printf("[-] ble_remote on default, hid_host on usb1: the BLE remote and the Classic input are not lost\n");
    write_status("default", "{\"instance\":\"default\",\"state\":\"ready\",\"target\":\"11:22:33:44:55:66\",\"last_button\":\"Up\","
                            "\"last_seen\":7,\"remote\":{\"connected\":true,\"addr\":\"11:22:33:44:55:66\"},"
                            "\"classic_input\":{\"addr\":\"AA:BB:CC:DD:EE:07\",\"connected\":true,\"pairing\":false},\"hosts\":[]}");
    write_status("usb1", "{\"instance\":\"usb1\",\"state\":\"standby\",\"target\":\"\",\"last_button\":\"\",\"last_seen\":0,"
                         "\"remote\":{\"connected\":false,\"addr\":\"\"},"
                         "\"classic_input\":{\"addr\":\"AA:BB:CC:DD:EE:08\",\"connected\":false,\"pairing\":false},\"hosts\":[]}");
    m = bt_route_status_merged(&missing);
    const cJSON *rem = cJSON_GetObjectItemCaseSensitive(m, "remote");
    CHECK(strcmp(str_of(m, "instance"), "usb1") == 0 && strcmp(str_of(rem, "addr"), "11:22:33:44:55:66") == 0 &&
          cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(rem, "connected")), "remote is the ble_remote instance's");
    CHECK(strcmp(str_of(m, "state"), "ready") == 0 && strcmp(str_of(m, "target"), "11:22:33:44:55:66") == 0 &&
          strcmp(str_of(m, "last_button"), "Up") == 0, "and its state, target and last_button");
    CHECK(strcmp(str_of(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(m, "adapters"), 1), "state"), "standby") == 0,
          "adapters[] keeps usb1's own state");
    CHECK(strcmp(str_of(cJSON_GetObjectItemCaseSensitive(m, "classic_input"), "addr"), "AA:BB:CC:DD:EE:07") == 0,
          "classic_input: the connected one");
    cJSON_Delete(m);
    write_status("default", st_default);

    printf("[-] only one instance has a file\n");
    unlink(p_usb1);
    m = bt_route_status_merged(&missing);
    CHECK(m && strcmp(str_of(m, "instance"), "default") == 0, "the top level falls back to the instance that has one");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(m, "hosts")) == 2, "its two hosts");
    cJSON_Delete(m);
    unlink(p_default);
    m = bt_route_status_merged(&missing);
    CHECK(!m && missing == 1, "no file at all: NULL, missing");
    write_text(p_default, "not json");
    m = bt_route_status_merged(&missing);
    CHECK(!m && missing == 0, "a file that does not parse: NULL, not missing");

    printf("[-] the file is followed when it changes; an invalid one is one adapter\n");
    sleep(1); /* the next look is at least a second later, and the time stamp differs */
    write_text(cfg, "{\"adapters\":[{\"id\":\"default\",\"hci\":0},{\"id\":\"usb2\",\"hci\":2}],"
                    "\"roles\":{\"hid_host\":\"usb2\"}}");
    sleep(1);
    bt_route_role(BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "usb2") == 0, "the new file's hid_host: %s", inst);
    CHECK(s_heard_n == 1 && strcmp(s_heard[0], "usb2") == 0, "the listener hears usb2");
    sleep(1);
    write_text(cfg, "{\"adapters\":[{\"id\":\"BAD id\"}]}");
    sleep(1);
    CHECK(!bt_route_multi(), "invalid file: one adapter");
    bt_route_role(BT_ROLE_HID_HOST, inst);
    CHECK(strcmp(inst, "default") == 0, "everything to default: %s", inst);
    sleep(1);
    unlink(cfg);
    write_text(p_default, st_default);
    m = bt_route_status_merged(&missing);
    CHECK(m && !cJSON_GetObjectItemCaseSensitive(m, "adapters") && !cJSON_GetObjectItemCaseSensitive(host_by_addr(m, "AA:BB:CC:DD:EE:01"), "adapter"),
          "one adapter: the file as it is, no adapters and no host tags");
    cJSON_Delete(m);
    unlink(p_default);

    cJSON_Delete(dev);
    cJSON_Delete(dev_def);
    cJSON_Delete(dev_bad);
    cJSON_Delete(devices);
    if (failed) {
        printf("[!] test_bt_route: %d check(s) failed\n", failed);
        return 1;
    }
    printf("[+] test_bt_route: roles, device and host routing, followed file, merged status\n");
    return 0;
}
