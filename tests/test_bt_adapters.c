/* More than one Bluetooth adapter, one hub_btstack per adapter (bt_adapters.h, bt_paths.h,
 * bt_instance.h):
 *   - an instance's paths: the default instance keeps the single-adapter paths, another one gets
 *     "-<id>" in /tmp and /data/harmony/bt/<id>/ for the files in /data/harmony
 *   - config/bt_adapters.json: ids, addresses, hci, roles; every invalid file falls back to one
 *     adapter, "default", on hci0
 *   - routing: a device's btAdapter wins over the role, an unknown one is ignored
 *   - an instance's roles, its hosts (by device, by address, an address no device has) and the
 *     BLE remote (role, or bt_remote_map.json's remote.btAdapter)
 *   - with no file everything is the default instance's, as before
 *   - the hciN to open: BT_HCI_DEV, the configured hci, never a guess for a named adapter
 *   - the status file: instance, hci, addr, manufacturer and roles only with more than one */
#define _GNU_SOURCE
#define TEST_DIR "/tmp/hng_bt_adapters_test"
#define BT_ADAPTERS_FILE TEST_DIR "/bt_adapters.json"
#define BT_INSTANCE_DEVICES_FILE TEST_DIR "/devices.json"
#define BT_INSTANCE_MAP_FILE TEST_DIR "/bt_remote_map.json"
#include "../payload/source/bt_adapters.c"
#include "../payload/source/hub_btstack/bt_paths.c"
#include "../payload/source/hub_btstack/bt_instance.c"
#include "../payload/source/hub_btstack/bt_status_json.h"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

static void write_file(const char *path, const char *text) {
    static time_t s_tick;
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fputs(text, f);
    fclose(f);
    rename(tmp, path);
    /* a rewrite of the same size within one second must still look changed */
    struct timespec ts[2];
    ts[0].tv_sec = ts[1].tv_sec = s_tick ? ++s_tick : (s_tick = time(NULL) + 10);
    ts[0].tv_nsec = ts[1].tv_nsec = 0;
    utimensat(AT_FDCWD, path, ts, 0);
}

static int parse_text(const char *text, bt_adapters_t *c, char *err, size_t err_len) {
    cJSON *root = cJSON_Parse(text);
    int rc = bt_adapters_parse(root, c, err, err_len);
    cJSON_Delete(root);
    return rc;
}

static int path_is(const char *id, const char *legacy, const char *want) {
    char out[128];
    int rc = bt_instance_path(out, sizeof(out), id, legacy);
    if (!want) return rc == -1 && out[0] == 0;
    return rc == 0 && strcmp(out, want) == 0;
}

static const char *TWO =
    "{\"adapters\":[{\"id\":\"default\",\"addr\":\"00:1a:7d:da:71:13\",\"label\":\"Internal\"},"
    "{\"id\":\"usb1\",\"addr\":\"00-1B-DC-0F-AA-01\",\"hci\":\"hci1\",\"label\":\"CSR dongle\"}],"
    "\"roles\":{\"ble_remote\":\"default\",\"hid_host\":\"usb1\",\"page\":\"usb1\"}}";

static void test_paths(void) {
    CHECK(path_is(NULL, "/tmp/hub_btstack.sock", "/tmp/hub_btstack.sock"), "default: the path itself");
    CHECK(path_is("default", "/data/harmony/btstack_keys.tlv", "/data/harmony/btstack_keys.tlv"), "\"default\" too");
    CHECK(path_is("usb1", "/tmp/hub_btstack.sock", "/tmp/hub_btstack-usb1.sock"), "socket: -id before the extension");
    CHECK(path_is("usb1", "/tmp/hub_btstack_status.json", "/tmp/hub_btstack_status-usb1.json"), "status file");
    CHECK(path_is("usb1", "/tmp/hub-btstack.log", "/tmp/hub-btstack-usb1.log"), "log");
    CHECK(path_is("usb1", "/tmp/bthid_input", "/tmp/bthid_input-usb1"), "no extension: -id at the end");
    CHECK(path_is("usb1", "/data/harmony/btstack_keys.tlv", "/data/harmony/bt/usb1/btstack_keys.tlv"), "link keys in bt/<id>/");
    CHECK(path_is("usb1", "/data/harmony/bthid_host_target", "/data/harmony/bt/usb1/bthid_host_target"), "default host in bt/<id>/");
    CHECK(path_is("USB1", "/tmp/hub_btstack.sock", NULL), "upper case id refused");
    CHECK(path_is("toolongid", "/tmp/hub_btstack.sock", NULL), "nine characters refused");
    CHECK(path_is("a/b", "/tmp/hub_btstack.sock", NULL), "slash refused");
    char small[12];
    CHECK(bt_instance_path(small, sizeof(small), "usb1", "/tmp/hub_btstack.sock") == -1 && small[0] == 0, "too small: -1, empty");

    CHECK(strcmp(bt_path(BT_P_CMD_SOCK), HUB_BTSTACK_SOCK) == 0, "bt_path before any instance: the default paths");
    CHECK(bt_paths_set_instance("usb1") == 0, "set instance usb1");
    CHECK(strcmp(bt_path(BT_P_CMD_SOCK), "/tmp/hub_btstack-usb1.sock") == 0, "its socket");
    CHECK(strcmp(bt_path(BT_P_TLV_DB), "/data/harmony/bt/usb1/btstack_keys.tlv") == 0, "its link keys");
    CHECK(strcmp(bt_path(BT_P_BTHID_FIFO), "/tmp/bthid_input-usb1") == 0, "its key pipe");
    CHECK(strcmp(bt_path(BT_P_CLASSIC_INPUT), "/data/harmony/bt/usb1/bt_classic_input") == 0, "its Classic HID input");
    CHECK(strcmp(bt_paths_instance(), "usb1") == 0, "its id");
    CHECK(bt_paths_set_instance("Bad!") == -1 && strcmp(bt_path(BT_P_CMD_SOCK), "/tmp/hub_btstack-usb1.sock") == 0,
          "an invalid id changes nothing");
    CHECK(bt_paths_set_instance(NULL) == 0 && strcmp(bt_path(BT_P_PID), BT_LEGACY_PID_FILE) == 0 &&
          strcmp(bt_paths_instance(), "default") == 0, "back to the default paths");
    char ext[64];
    CHECK(strcmp(bt_path_ext(ext, sizeof(ext), "/tmp/x.json", ".new"), "/tmp/x.json.new") == 0, "bt_path_ext");
}

static void test_parse(void) {
    bt_adapters_t c;
    char err[160];
    CHECK(parse_text(TWO, &c, err, sizeof(err)) == 0, "two adapters parse (%s)", err);
    CHECK(c.n == 2 && bt_adapters_multi(&c), "two of them");
    CHECK(strcmp(c.a[0].addr, "00:1A:7D:DA:71:13") == 0, "address in upper case");
    CHECK(strcmp(c.a[1].addr, "00:1B:DC:0F:AA:01") == 0, "'-' becomes ':'");
    CHECK(c.a[0].hci == -1 && c.a[1].hci == 1, "hci only where given");
    CHECK(strcmp(c.a[1].label, "CSR dongle") == 0, "label");
    CHECK(strcmp(bt_adapters_role_id(&c, BT_ROLE_BLE_REMOTE), "default") == 0, "ble_remote on default");
    CHECK(strcmp(bt_adapters_role_id(&c, BT_ROLE_HID_HOST), "usb1") == 0, "hid_host on usb1");
    CHECK(strcmp(bt_adapters_role_id(&c, BT_ROLE_PAGE), "usb1") == 0, "page on usb1");
    CHECK(strcmp(bt_adapters_role_id(&c, BT_ROLE_ADV), "default") == 0, "a role left out: default");

    CHECK(parse_text("{\"adapters\":[{\"id\":\"default\"}]}", &c, err, sizeof(err)) == 0 && c.n == 1 &&
          c.a[0].hci == 0 && c.a[0].hci_implicit && !bt_adapters_multi(&c),
          "default alone without addr or hci: hci0 (implicit), one adapter");
    CHECK(parse_text("{\"adapters\":[{\"id\":\"default\",\"hci\":2},{\"id\":\"b\",\"hci\":\"3\"}]}", &c, err, sizeof(err)) == 0 &&
          c.a[0].hci == 2 && c.a[1].hci == 3 && !c.a[0].hci_implicit, "hci as number and as digits");

    struct { const char *text; const char *why; } bad[] = {
        {"[]", "not an object"},
        {"{}", "no adapters"},
        {"{\"adapters\":[]}", "empty list"},
        {"{\"adapters\":[{\"id\":\"usb1\",\"hci\":1}]}", "no default adapter"},
        {"{\"adapters\":[{\"id\":\"default\"},{\"id\":\"default\",\"hci\":1}]}", "id twice"},
        {"{\"adapters\":[{\"id\":\"default\",\"addr\":\"00:11:22:33:44:55\"},{\"id\":\"b\",\"addr\":\"00:11:22:33:44:55\"}]}", "addr twice"},
        {"{\"adapters\":[{\"id\":\"default\",\"addr\":\"00:11:22:33:44\"}]}", "short address"},
        {"{\"adapters\":[{\"id\":\"default\",\"addr\":\"00:00:00:00:00:00\"}]}", "zero address"},
        {"{\"adapters\":[{\"id\":\"default\"},{\"id\":\"usb1\"}]}", "a named adapter without addr or hci"},
        {"{\"adapters\":[{\"id\":\"default\",\"hci\":1},{\"id\":\"usb1\",\"hci\":1}]}", "hci twice"},
        {"{\"adapters\":[{\"id\":\"default\"},{\"id\":\"a\",\"hci\":\"hci2\"},{\"id\":\"b\",\"hci\":2}]}", "hci twice, two forms"},
        {"{\"adapters\":[{\"id\":\"default\",\"hci\":\"hci16\"}]}", "hci16"},
        {"{\"adapters\":[{\"id\":\"default\",\"hci\":-1}]}", "negative hci"},
        {"{\"adapters\":[{\"id\":\"Default\"}]}", "id with upper case"},
        {"{\"adapters\":[{\"id\":\"default\"}],\"roles\":{\"keyboard\":\"default\"}}", "unknown role"},
        {"{\"adapters\":[{\"id\":\"default\"}],\"roles\":{\"page\":\"usb9\"}}", "role to a missing adapter"},
        {"{\"adapters\":[{\"id\":\"default\"}],\"roles\":[]}", "roles not an object"},
        {"{\"adapters\":[{\"id\":\"default\"},{\"id\":\"a\",\"hci\":1},{\"id\":\"b\",\"hci\":2},{\"id\":\"c\",\"hci\":3},{\"id\":\"d\",\"hci\":4}]}", "five adapters"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        err[0] = 0;
        int rc = parse_text(bad[i].text, &c, err, sizeof(err));
        CHECK(rc == -1 && err[0] && c.n == 1 && strcmp(c.a[0].id, "default") == 0 && c.a[0].hci == 0,
              "refused, one adapter left: %s (%s)", bad[i].why, err);
    }
    CHECK(parse_text("{\"adapters\":[{\"id\":\"default\"}],\"roles\":{\"page\":null}}", &c, err, sizeof(err)) == 0 &&
          strcmp(bt_adapters_role_id(&c, BT_ROLE_PAGE), "default") == 0, "a null role: default");
}

static void test_route(void) {
    bt_adapters_t c;
    parse_text(TWO, &c, NULL, 0);
    cJSON *dev = cJSON_Parse("{\"id\":\"7\",\"bdaddr\":\"AA:BB:CC:DD:EE:01\"}");
    CHECK(strcmp(bt_adapters_route_device(&c, dev, BT_ROLE_HID_HOST), "usb1") == 0, "no btAdapter: the role's");
    cJSON_AddStringToObject(dev, "btAdapter", "default");
    CHECK(strcmp(bt_adapters_route_device(&c, dev, BT_ROLE_HID_HOST), "default") == 0, "btAdapter wins over the role");
    cJSON_ReplaceItemInObject(dev, "btAdapter", cJSON_CreateString("gone"));
    CHECK(strcmp(bt_adapters_route_device(&c, dev, BT_ROLE_HID_HOST), "usb1") == 0, "an unknown btAdapter: the role's");
    cJSON_Delete(dev);
    CHECK(strcmp(bt_adapters_route(&c, NULL, BT_ROLE_PAGE), "usb1") == 0, "page goes to usb1");
    CHECK(strcmp(bt_adapters_route(&c, "", BT_ROLE_BLE_REMOTE), "default") == 0, "\"\": the role's");
    CHECK(bt_adapters_find(&c, NULL) == 0 && bt_adapters_find(&c, "") == 0 && bt_adapters_find(&c, "usb1") == 1 &&
          bt_adapters_find(&c, "x") == -1, "find");
    CHECK(bt_role_parse("hid_host") == BT_ROLE_HID_HOST && bt_role_parse("x") == -1 &&
          strcmp(bt_role_name(BT_ROLE_ADV), "adv") == 0 && bt_role_name(BT_ROLE_COUNT) == NULL, "role names");
}

static void test_load(void) {
    bt_adapters_t c;
    char err[160];
    unlink(BT_ADAPTERS_FILE);
    CHECK(bt_adapters_load(BT_ADAPTERS_FILE, &c, err, sizeof(err)) == 1 && c.n == 1, "no file: 1, one adapter");
    write_file(BT_ADAPTERS_FILE, "{not json");
    CHECK(bt_adapters_load(BT_ADAPTERS_FILE, &c, err, sizeof(err)) == -1 && c.n == 1 && err[0], "not JSON: -1, one adapter");
    write_file(BT_ADAPTERS_FILE, TWO);
    CHECK(bt_adapters_load(BT_ADAPTERS_FILE, &c, err, sizeof(err)) == 0 && c.n == 2, "valid file: 0, two adapters");
}

static const uint8_t HOST_USB[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01};  /* no btAdapter: hid_host, usb1 */
static const uint8_t HOST_DEF[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x02};  /* btAdapter default */
static const uint8_t HOST_NONE[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x09}; /* no device has it */

static void test_instance(void) {
    char err[192];
    /* no file: one adapter, everything the default instance's */
    unlink(BT_ADAPTERS_FILE);
    unlink(BT_INSTANCE_DEVICES_FILE);
    unlink(BT_INSTANCE_MAP_FILE);
    CHECK(bt_instance_init(NULL, err, sizeof(err)) == 0 && !err[0], "no file: init ok, nothing to say");
    CHECK(!bt_instance_multi() && strcmp(bt_instance_id(), "default") == 0, "one adapter, default");
    CHECK(bt_instance_has_role(BT_ROLE_PAGE) && bt_instance_owns_host_addr(HOST_NONE) && bt_instance_owns_ble_remote() &&
          bt_instance_owns_device(NULL), "it owns everything");
    CHECK(strcmp(bt_path(BT_P_CMD_SOCK), HUB_BTSTACK_SOCK) == 0, "and keeps the default paths");
    CHECK(bt_instance_init("usb1", err, sizeof(err)) == -1 && err[0], "usb1 without a file: refused (%s)", err);

    write_file(BT_ADAPTERS_FILE, "{broken");
    CHECK(bt_instance_init(NULL, err, sizeof(err)) == 0 && err[0] && !bt_instance_multi(),
          "a broken file: one adapter, and a line for the log (%s)", err);

    write_file(BT_ADAPTERS_FILE, TWO);
    write_file(BT_INSTANCE_DEVICES_FILE,
               "{\"devices\":[{\"id\":\"1\",\"type\":\"BT\",\"bdaddr\":\"aa:bb:cc:dd:ee:01\"},"
               "{\"id\":\"2\",\"type\":\"BT\",\"bdaddr\":\"AA:BB:CC:DD:EE:02\",\"btAdapter\":\"default\"},"
               "{\"id\":\"3\",\"type\":\"IR\"}]}");

    CHECK(bt_instance_init("usb1", err, sizeof(err)) == 0, "usb1 init (%s)", err);
    CHECK(bt_instance_multi() && strcmp(bt_instance_id(), "usb1") == 0, "usb1, two adapters");
    CHECK(strcmp(bt_path(BT_P_CMD_SOCK), "/tmp/hub_btstack-usb1.sock") == 0, "usb1's paths");
    char roles[64];
    bt_instance_roles(roles, sizeof(roles));
    CHECK(strcmp(roles, "hid_host,page") == 0, "usb1's roles: %s", roles);
    CHECK(!bt_instance_has_role(BT_ROLE_BLE_REMOTE) && !bt_instance_has_role(BT_ROLE_ADV), "not the remote, not adv");
    CHECK(bt_instance_owns_host_addr(HOST_USB), "a device without btAdapter goes with hid_host: usb1's");
    CHECK(!bt_instance_owns_host_addr(HOST_DEF), "a device with btAdapter default: not usb1's");
    CHECK(bt_instance_owns_host_addr(HOST_NONE), "an address no device has goes with hid_host: usb1's");
    CHECK(!bt_instance_owns_ble_remote(), "the BLE remote is default's");

    CHECK(bt_instance_init("default", err, sizeof(err)) == 0, "default init");
    CHECK(strcmp(bt_path(BT_P_CMD_SOCK), HUB_BTSTACK_SOCK) == 0, "the default instance keeps the default paths");
    bt_instance_roles(roles, sizeof(roles));
    CHECK(strcmp(roles, "ble_remote,adv") == 0, "default's roles: %s", roles);
    CHECK(!bt_instance_owns_host_addr(HOST_USB) && bt_instance_owns_host_addr(HOST_DEF) && !bt_instance_owns_host_addr(HOST_NONE),
          "default owns only the host that names it");
    CHECK(bt_instance_owns_ble_remote(), "and the BLE remote");

    /* the remote names usb1 in bt_remote_map.json */
    write_file(BT_INSTANCE_MAP_FILE, "{\"remote\":{\"bdaddr\":\"11:22:33:44:55:66\",\"btAdapter\":\"usb1\"}}");
    bt_instance_init("default", err, sizeof(err));
    CHECK(!bt_instance_owns_ble_remote(), "remote.btAdapter usb1: not default's any more");
    bt_instance_init("usb1", err, sizeof(err));
    CHECK(bt_instance_owns_ble_remote(), "but usb1's");

    /* devices.json changes: read again */
    write_file(BT_INSTANCE_DEVICES_FILE,
               "{\"devices\":[{\"id\":\"1\",\"type\":\"BT\",\"bdaddr\":\"AA:BB:CC:DD:EE:01\",\"btAdapter\":\"default\"}]}");
    CHECK(!bt_instance_owns_host_addr(HOST_USB), "the host moved to default: no longer usb1's");
    /* one host on two devices naming two adapters: both instances have it */
    write_file(BT_INSTANCE_DEVICES_FILE,
               "{\"devices\":[{\"id\":\"1\",\"bdaddr\":\"AA:BB:CC:DD:EE:01\",\"btAdapter\":\"default\"},"
               "{\"id\":\"2\",\"bdaddr\":\"AA:BB:CC:DD:EE:01\",\"btAdapter\":\"usb1\"}]}");
    CHECK(bt_instance_owns_host_addr(HOST_USB), "a host two devices route to two adapters: usb1 has it too");

    /* hciN */
    unsetenv("BT_HCI_DEV");
    write_file(BT_ADAPTERS_FILE,
               "{\"adapters\":[{\"id\":\"default\"},{\"id\":\"usb1\",\"hci\":\"hci1\"},"
               "{\"id\":\"usb2\",\"addr\":\"00:1B:DC:00:00:09\"}]}");
    char why[160];
    bt_instance_init("default", err, sizeof(err));
    /* with other adapters: the UART controller, else one no other adapter claims; no controller at
     * all here (CI): it waits (exit 3) instead of opening hci0 */
    CHECK(bt_instance_resolve_hci(why, sizeof(why)) == -1 && strstr(why, "no UART controller"),
          "default without addr, no controller: not opened (%s)", why);
    bt_instance_init("usb1", err, sizeof(err));
    CHECK(bt_instance_resolve_hci(why, sizeof(why)) == 1, "usb1: its hci (%s)", why);
    setenv("BT_HCI_DEV", "hci4", 1);
    CHECK(bt_instance_resolve_hci(why, sizeof(why)) == 4 && strstr(why, "BT_HCI_DEV"), "BT_HCI_DEV wins (%s)", why);
    setenv("BT_HCI_DEV", "bogus", 1);
    CHECK(bt_instance_resolve_hci(why, sizeof(why)) == 1, "a BT_HCI_DEV that is not one: the configured hci");
    unsetenv("BT_HCI_DEV");
    bt_instance_init("usb2", err, sizeof(err));
    /* no adapter on the test machine has that address (no Bluetooth at all on CI) */
    CHECK(bt_instance_resolve_hci(why, sizeof(why)) == -1 && bt_instance_hci() == -1 && strstr(why, "not found"),
          "an address no adapter has, no hci: not opened (%s)", why);
    bt_instance_list(stdout);
}

static cJSON *status_json(const bt_status_view_t *v) {
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    bt_status_write(f, v);
    fclose(f);
    cJSON *j = cJSON_Parse(buf);
    free(buf);
    return j;
}

static void test_status(void) {
    bt_status_view_t v;
    memset(&v, 0, sizeof(v));
    v.pid = 42;
    v.state = "ready";
    cJSON *j = status_json(&v);
    CHECK(j && !cJSON_GetObjectItem(j, "instance") && !cJSON_GetObjectItem(j, "roles"), "one adapter: no instance fields");
    cJSON_Delete(j);
    v.instance = "usb1";
    v.hci = 1;
    snprintf(v.local_addr, sizeof(v.local_addr), "00:1B:DC:0F:AA:01");
    v.manufacturer = 10;
    v.roles = "hid_host,page";
    j = status_json(&v);
    const cJSON *roles = j ? cJSON_GetObjectItem(j, "roles") : NULL;
    CHECK(j && cJSON_IsString(cJSON_GetObjectItem(j, "instance")) &&
          strcmp(cJSON_GetObjectItem(j, "instance")->valuestring, "usb1") == 0 &&
          cJSON_GetObjectItem(j, "hci")->valueint == 1 &&
          strcmp(cJSON_GetObjectItem(j, "addr")->valuestring, "00:1B:DC:0F:AA:01") == 0 &&
          cJSON_GetObjectItem(j, "manufacturer")->valueint == 10, "named instance: instance, hci, addr, manufacturer");
    CHECK(cJSON_GetArraySize(roles) == 2 && strcmp(cJSON_GetArrayItem(roles, 0)->valuestring, "hid_host") == 0 &&
          strcmp(cJSON_GetArrayItem(roles, 1)->valuestring, "page") == 0, "roles as a list");
    CHECK(cJSON_GetObjectItem(j, "pid")->valueint == 42 && cJSON_IsArray(cJSON_GetObjectItem(j, "hosts")), "the rest as before");
    cJSON_Delete(j);
    v.roles = "";
    j = status_json(&v);
    CHECK(j && cJSON_GetArraySize(cJSON_GetObjectItem(j, "roles")) == 0, "no roles: an empty list");
    cJSON_Delete(j);
}

int main(void) {
    mkdir(TEST_DIR, 0755);
    test_status();
    test_paths();
    test_parse();
    test_route();
    test_load();
    test_instance();
    unlink(BT_ADAPTERS_FILE);
    unlink(BT_INSTANCE_DEVICES_FILE);
    unlink(BT_INSTANCE_MAP_FILE);
    rmdir(TEST_DIR);
    if (s_fail) {
        printf("[-] test_bt_adapters: FAILED\n");
        return 1;
    }
    printf("[+] test_bt_adapters: paths, configuration, routing and ownership of each adapter's hub_btstack\n");
    return 0;
}
