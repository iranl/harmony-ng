/* The remote plugin gateway (remote_plugin_gateway.c): each service with and without its
 * permission, an app the Hub does not know, an unknown service, the fields that reach
 * hub_cmd_execute, MQTT topics (the Hub's own always refused), the rate limit, storage and its
 * limit, the caller's own slot for rf.*, event subscriptions, and an answer too large for the
 * radio. The Hub around it is stubbed below; handle() runs without the worker thread. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_storage_dir[128];
#define GW_STORAGE_DIR g_storage_dir

#include "../payload/source/remote_plugin_gateway.c"
#include "../payload/source/hub_mqtt_topics.h"

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

/* ---------------------------------------------------------------- stubs */

char g_mqtt_base_topic[128] = "harmony/hub"; /* the default (hub_mqtt.c) */
int g_dry_run; /* mqtt_client.c (its subscription list is real) */
static cJSON *s_entry;          /* the Hub's record of the app, NULL: unknown */
static char s_sent[8192];       /* the last answer sent to the app */
static int s_sent_slot;
static cJSON *s_last_req;       /* the last request given to hub_cmd_execute */
static char s_published[256];
static cJSON *s_bt_in;

bool remote_plugins_slot_key(int slot, char *out, size_t sz) {
    snprintf(out, sz, "unit%d", slot);
    return true;
}

cJSON *remote_plugins_record_entry(const char *key, const char *id) {
    (void)key; (void)id;
    return s_entry ? cJSON_Duplicate(s_entry, 1) : NULL;
}

int remote_plugins_send_to_app(int slot, const char *id, const char *msg) {
    (void)id;
    s_sent_slot = slot;
    snprintf(s_sent, sizeof(s_sent), "%s", msg);
    return 0;
}

cJSON *hub_cmd_execute(const cJSON *req, int role) {
    (void)role;
    cJSON_Delete(s_last_req);
    s_last_req = cJSON_Duplicate(req, 1);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "type", "ack");
    cJSON_AddBoolToObject(r, "ok", 1);
    cJSON_AddNumberToObject(r, "code", 200);
    cJSON_AddStringToObject(r, "state", "starting");
    const cJSON *big = cJSON_GetObjectItemCaseSensitive(req, "deviceId");
    if (cJSON_IsString(big) && strcmp(big->valuestring, "huge") == 0) {
        char *pad = malloc(5000);
        memset(pad, 'x', 4999);
        pad[4999] = '\0';
        cJSON_AddStringToObject(r, "pad", pad);
        free(pad);
    }
    return r;
}

static cJSON *s_devices;
const cJSON *config_store_devices_acquire(cfg_snap_t **snap) { *snap = NULL; return s_devices; }
const cJSON *config_store_activities_acquire(cfg_snap_t **snap) { *snap = NULL; return NULL; }
void config_store_release(cfg_snap_t **snap) { *snap = NULL; }

/* bt_route.c: no hub_btstack status here */
cJSON *bt_route_status_merged(int *missing) {
    if (missing) *missing = 1;
    return NULL;
}

int bt_pairing_request(const cJSON *in, cJSON **out) {
    cJSON_Delete(s_bt_in);
    s_bt_in = cJSON_Duplicate(in, 1);
    *out = cJSON_CreateObject();
    cJSON_AddBoolToObject(*out, "ok", 1);
    cJSON_AddBoolToObject(*out, "pairing", cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(in, "enable")));
    return 200;
}

int bt_pairing_pin_request(const cJSON *in, cJSON **out) {
    (void)in;
    *out = cJSON_CreateObject();
    cJSON_AddBoolToObject(*out, "ok", 0);
    cJSON_AddStringToObject(*out, "error", "No PIN request is waiting");
    return 409;
}

int hub_mqtt_publish_plain(const char *topic, const char *payload) {
    snprintf(s_published, sizeof(s_published), "%s=%s", topic, payload);
    return 0;
}

int hub_events_subscribe(hub_event_sink_fn fn, void *user) { (void)fn; (void)user; return 0; }

const char *hub_event_type_name(hub_event_type_t type) {
    static const char *const n[HUB_EV_COUNT] = { [HUB_EV_ACTIVITY_STATE] = "activity_state",
                                                 [HUB_EV_ACTIVITY_PROGRESS] = "activity_progress",
                                                 [HUB_EV_BT_STATUS] = "bt_status",
                                                 [HUB_EV_RF_STATUS] = "rf_status",
                                                 [HUB_EV_IR_RECEIVED] = "ir_received",
                                                 [HUB_EV_SLEEP_TIMER] = "sleep_timer",
                                                 [HUB_EV_HA_BRIDGE] = "ha_bridge",
                                                 [HUB_EV_DEVICE_STATE] = "device_state" };
    return (type < HUB_EV_COUNT && n[type]) ? n[type] : "other";
}

char *read_file_text_alloc(const char *path, size_t max_sz, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = malloc(max_sz + 1);
    size_t n = fread(buf, 1, max_sz, f);
    fclose(f);
    buf[n] = '\0';
    if (out_len) *out_len = n;
    return buf;
}

/* ---------------------------------------------------------------- helpers */

static void app(bool accepted, const char *perms) {
    cJSON_Delete(s_entry);
    s_entry = cJSON_CreateObject();
    cJSON_AddStringToObject(s_entry, "type", "app");
    cJSON_AddBoolToObject(s_entry, "accepted", accepted);
    cJSON *p = cJSON_AddArrayToObject(s_entry, "permissions");
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", perms);
    for (char *t = strtok(buf, ","); t; t = strtok(NULL, ",")) cJSON_AddItemToArray(p, cJSON_CreateString(t));
    memset(s_buckets, 0, sizeof(s_buckets)); /* a fresh rate limit for each case */
}

static void unknown_app(void) {
    cJSON_Delete(s_entry);
    s_entry = NULL;
    memset(s_buckets, 0, sizeof(s_buckets));
}

/* Runs a request; returns the answer's code (200 when ok) */
static int call(const char *msg) {
    s_sent[0] = '\0';
    handle(2, "demo", msg);
    cJSON *a = cJSON_Parse(s_sent);
    int code = -1;
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(a, "ok"))) code = 200;
    else if (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(a, "code"))) code = cJSON_GetObjectItemCaseSensitive(a, "code")->valueint;
    cJSON_Delete(a);
    return code;
}

static const char *req_str(const char *k) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(s_last_req, k);
    return cJSON_IsString(j) ? j->valuestring : NULL;
}

/* ---------------------------------------------------------------- cases */

static void test_unknown_app(void) {
    unknown_app();
    CHECK(call("{\"id\":1,\"call\":\"hub.info\"}") == 200);
    CHECK(strstr(s_sent, "\"id\":1") && strstr(s_sent, "\"known\":false"));
    CHECK(call("{\"id\":2,\"call\":\"activity.start\",\"args\":{\"activity\":\"1\"}}") == 403);
    CHECK(strstr(s_sent, "install the app through the Hub"));
    CHECK(call("{\"id\":3,\"call\":\"no.such\"}") == 404);
    s_sent[0] = '\0';
    handle(2, "demo", "{\"id\":4}"); /* no call: not a request, no answer */
    CHECK(s_sent[0] == '\0');
}

static void test_permissions(void) {
    app(false, "activity");
    CHECK(call("{\"id\":1,\"call\":\"activity.start\",\"args\":{\"activity\":\"1\"}}") == 403);
    app(true, "devices.read");
    CHECK(call("{\"id\":1,\"call\":\"activity.start\",\"args\":{\"activity\":\"1\"}}") == 403);
    CHECK(strstr(s_sent, "needs the permission activity"));
    app(true, "activity");
    CHECK(call("{\"id\":1,\"call\":\"activity.start\",\"args\":{\"activity\":\"7\",\"_ackAction\":\"x\",\"msgId\":9}}") == 200);
    CHECK(req_str("action") && strcmp(req_str("action"), "start_activity") == 0);
    CHECK(req_str("activity") && strcmp(req_str("activity"), "7") == 0);
    CHECK(!cJSON_GetObjectItemCaseSensitive(s_last_req, "_ackAction"));
    CHECK(!cJSON_GetObjectItemCaseSensitive(s_last_req, "msgId"));
    CHECK(strstr(s_sent, "\"result\":{\"state\":\"starting\"}"));
    CHECK(call("{\"id\":1,\"call\":\"activity.start\",\"args\":{}}") == 400);
    /* a theme record never grants anything */
    app(true, "activity");
    cJSON_ReplaceItemInObjectCaseSensitive(s_entry, "type", cJSON_CreateString("theme"));
    CHECK(call("{\"id\":1,\"call\":\"activity.stop\"}") == 403);
    /* hub.services marks what this app may call */
    app(true, "bt");
    CHECK(call("{\"id\":1,\"call\":\"hub.services\"}") == 200);
    CHECK(strstr(s_sent, "{\"name\":\"bt.key\",\"version\":1,\"allowed\":true}"));
    CHECK(strstr(s_sent, "{\"name\":\"ir.raw\",\"version\":1,\"allowed\":false}"));
}

static void test_devices_and_bt(void) {
    s_devices = cJSON_Parse("{\"devices\":[{\"id\":5,\"name\":\"TV\",\"commands\":[{\"name\":\"PowerOn\"}],\"ip\":\"10.0.0.2\"}]}");
    app(true, "devices.read,devices,bt.pair");
    CHECK(call("{\"id\":1,\"call\":\"devices.list\"}") == 200);
    CHECK(strstr(s_sent, "{\"id\":\"5\",\"name\":\"TV\"}") && !strstr(s_sent, "10.0.0.2") && !strstr(s_sent, "PowerOn"));
    CHECK(call("{\"id\":1,\"call\":\"devices.list\",\"args\":{\"device\":\"5\"}}") == 200);
    CHECK(strstr(s_sent, "\"commands\":[\"PowerOn\"]"));
    CHECK(call("{\"id\":1,\"call\":\"devices.list\",\"args\":{\"device\":\"9\"}}") == 404);
    CHECK(call("{\"id\":1,\"call\":\"devices.command\",\"args\":{\"deviceId\":\"5\",\"command\":\"PowerOn\",\"transport\":\"ip\"}}") == 200);
    CHECK(!cJSON_GetObjectItemCaseSensitive(s_last_req, "transport"));
    CHECK(call("{\"id\":1,\"call\":\"devices.command\",\"args\":{\"deviceId\":\"5\",\"command\":\"Level\",\"by\":-5}}") == 200);
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(s_last_req, "by")) == -5);
    CHECK(call("{\"id\":1,\"call\":\"devices.command\",\"args\":{\"deviceId\":\"huge\",\"command\":\"x\"}}") == 413);
    CHECK(call("{\"id\":1,\"call\":\"bt.pair.start\",\"args\":{\"deviceId\":\"5\",\"enable\":false}}") == 200);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s_bt_in, "enable")));
    CHECK(call("{\"id\":1,\"call\":\"bt.pair.pin\",\"args\":{\"pin\":\"1234\"}}") == 409);
    CHECK(strstr(s_sent, "No PIN request is waiting"));
    cJSON_Delete(s_devices);
    s_devices = NULL;
}

static void test_rf_own_slot(void) {
    app(true, "rf.sleep");
    CHECK(call("{\"id\":1,\"call\":\"rf.sleep\",\"args\":{\"slot\":5}}") == 200);
    const cJSON *slot = cJSON_GetObjectItemCaseSensitive(s_last_req, "slot");
    CHECK(cJSON_IsNumber(slot) && slot->valueint == 2);
}

static void test_mqtt(void) {
    /* the topics the Hub takes commands on, registered as hub_mqtt.c registers them */
    hub_mqtt_subscribe_own_topics(g_mqtt_base_topic, "homeassistant", NULL, NULL, NULL);
    app(true, "mqtt");
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"harmony/hub/remote_plugins/demo/score\",\"payload\":\"7\"}}") == 200);
    CHECK(strcmp(s_published, "harmony/hub/remote_plugins/demo/score=7") == 0);
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"harmony/hub/remote_plugins/other/x\"}}") == 403);
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"home/lamp\"}}") == 403);
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"home/#\"}}") == 403);
    app(true, "mqtt,mqtt.any");
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"home/lamp\",\"payload\":\"on\"}}") == 200);
    s_published[0] = '\0';
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"harmony/hub/cmd\",\"payload\":\"{}\"}}") == 403);
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"harmony/hub\"}}") == 403);
    /* outside the base, yet the Hub's: any IR code, and its discovery announcement */
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"harmony/ir/pronto\",\"payload\":\"0000 006D\"}}") == 403);
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"homeassistant/status\",\"payload\":\"online\"}}") == 403);
    CHECK(s_published[0] == '\0');
    /* another tree that only starts with the base's letters is not the Hub's */
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"harmony/hubx/a\"}}") == 200);
    CHECK(call("{\"id\":1,\"call\":\"mqtt.publish\",\"args\":{\"topic\":\"homeassistant/light/x/set\"}}") == 200);
}

static void test_rate_limit(void) {
    app(true, "");
    int ok = 0, limited = 0;
    for (int i = 0; i < GW_BURST + 3; i++) {
        int c = call("{\"id\":1,\"call\":\"hub.info\"}");
        if (c == 200) ok++;
        if (c == 429) limited++;
    }
    CHECK(ok == GW_BURST);
    CHECK(limited == 3);
}

static void test_storage(void) {
    app(true, "storage");
    CHECK(call("{\"id\":1,\"call\":\"storage.set\",\"args\":{\"key\":\"best\",\"value\":42}}") == 200);
    CHECK(call("{\"id\":1,\"call\":\"storage.get\",\"args\":{\"key\":\"best\"}}") == 200);
    CHECK(strstr(s_sent, "\"value\":42"));
    CHECK(call("{\"id\":1,\"call\":\"storage.get\",\"args\":{\"key\":\"none\"}}") == 200);
    CHECK(strstr(s_sent, "\"value\":null"));
    CHECK(call("{\"id\":1,\"call\":\"storage.delete\",\"args\":{\"key\":\"best\"}}") == 200);
    CHECK(call("{\"id\":1,\"call\":\"storage.get\"}") == 200);
    CHECK(strstr(s_sent, "\"values\":{}"));
    char big[GW_STORAGE_MAX + 200];
    char *pad = malloc(GW_STORAGE_MAX);
    memset(pad, 'y', GW_STORAGE_MAX - 1);
    pad[GW_STORAGE_MAX - 1] = '\0';
    snprintf(big, sizeof(big), "{\"id\":1,\"call\":\"storage.set\",\"args\":{\"key\":\"k\",\"value\":\"%s\"}}", pad);
    free(pad);
    memset(s_buckets, 0, sizeof(s_buckets));
    CHECK(call(big) == 413);
    CHECK(call("{\"id\":1,\"call\":\"storage.set\",\"args\":{\"key\":\"k\"}}") == 400);
    /* the app removed from that remote: its storage goes, another remote's stays */
    memset(s_buckets, 0, sizeof(s_buckets));
    CHECK(call("{\"id\":1,\"call\":\"storage.set\",\"args\":{\"key\":\"best\",\"value\":7}}") == 200);
    remote_plugin_gateway_storage_drop("unit3", "demo");
    CHECK(call("{\"id\":1,\"call\":\"storage.get\",\"args\":{\"key\":\"best\"}}") == 200 && strstr(s_sent, "\"value\":7"));
    remote_plugin_gateway_storage_drop("unit2", "demo");
    CHECK(call("{\"id\":1,\"call\":\"storage.get\",\"args\":{\"key\":\"best\"}}") == 200 && strstr(s_sent, "\"value\":null"));
}

static void test_events(void) {
    /* each event needs the permission that gates the same data as a call */
    app(true, "events");
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[\"ir_received\"]}}") == 400);
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[\"activity_state\"]}}") == 403);
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[\"bt_status\"]}}") == 403);
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[\"device_state\"]}}") == 403);
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[\"sleep_timer\",\"rf_status\"]}}") == 200);
    app(true, "events,devices.read,bt");
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[\"device_state\",\"bt_status\"]}}") == 200);
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[\"activity_progress\"]}}") == 403);
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[]}}") == 200);
    app(true, "events,activity.read");
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[\"activity_state\"]}}") == 200);
    hub_event_t ev = { .type = HUB_EV_ACTIVITY_STATE, .seq = 1, .payload = cJSON_Parse("{\"activity\":\"7\"}") };
    s_started = true; /* no worker in the test: the sink only queues */
    event_sink(&ev, NULL);
    hub_event_t other = { .type = HUB_EV_BT_STATUS, .seq = 2, .payload = NULL };
    event_sink(&other, NULL);
    int slot = 0;
    char plugin[RF_PLUGIN_ID_MAX + 1], *msg = NULL;
    CHECK(next_event(&slot, plugin, &msg));
    CHECK(slot == 2 && strcmp(plugin, "demo") == 0 && msg && strstr(msg, "\"event\":\"activity_state\""));
    free(msg);
    msg = NULL;
    CHECK(!next_event(&slot, plugin, &msg)); /* bt_status: not subscribed */
    event_sink(&ev, NULL);
    remote_plugin_gateway_app_ended(2, "demo");
    CHECK(!next_event(&slot, plugin, &msg));
    cJSON_Delete(ev.payload);
    /* without the permission, no subscription */
    app(true, "");
    CHECK(call("{\"id\":1,\"call\":\"events.subscribe\",\"args\":{\"events\":[\"activity_state\"]}}") == 403);
}

int main(void) {
    const char *tmp = getenv("TMPDIR");
    snprintf(g_storage_dir, sizeof(g_storage_dir), "%s/test_gw_%d", tmp && tmp[0] ? tmp : "/tmp", (int)getpid());
    mkdir(g_storage_dir, 0700);
    test_unknown_app();
    test_permissions();
    test_devices_and_bt();
    test_rf_own_slot();
    test_mqtt();
    test_rate_limit();
    test_storage();
    test_events();
    char cmd[200];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_storage_dir);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", g_storage_dir);
    cJSON_Delete(s_entry);
    cJSON_Delete(s_last_req);
    cJSON_Delete(s_bt_in);
    if (failures) {
        fprintf(stderr, "test_remote_plugin_gateway: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_remote_plugin_gateway: all passed\n");
    return 0;
}
