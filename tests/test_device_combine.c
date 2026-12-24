/* device_combine.c: the new Combined device and the rewrite of the references (docs/API.md 3.11) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "device_combine.h"
#include "net_device.h"

static int failures = 0;
#define CHECK(cond, name)                                                                                   \
    do {                                                                                                    \
        if (cond) printf("  PASS %s\n", name);                                                              \
        else {                                                                                              \
            printf("  FAIL %s (line %d)\n", name, __LINE__);                                                \
            failures++;                                                                                     \
        }                                                                                                   \
    } while (0)

static int single(const cJSON *dev) {
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(dev, "type");
    if (cJSON_IsString(t) && strcmp(t->valuestring, "BT") == 0) return DEV_TR_BT;
    if (cJSON_GetObjectItemCaseSensitive(dev, "plugin")) return DEV_TR_PLUGIN;
    if (cJSON_IsString(t) && strcmp(t->valuestring, "HTTP") == 0) return DEV_TR_HTTP;
    return DEV_TR_IR;
}

static const char *s(const cJSON *o, const char *k) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(j) ? j->valuestring : "";
}

static const cJSON *cmd_named(const cJSON *dev, const char *name) {
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        if (strcmp(s(c, "name"), name) == 0) return c;
    }
    return NULL;
}

static const char *DEVICES =
    "{\"devices\":["
    "{\"id\":\"1\",\"name\":\"TV\",\"type\":\"Television\",\"controlPort\":1,\"inputs\":[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"}],"
    " \"powerOnSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"PowerOn\"}],"
    " \"commands\":[{\"name\":\"PowerOn\",\"id\":\"c_1\",\"keyCode\":\"A\"},{\"name\":\"VolumeUp\",\"id\":\"c_2\",\"keyCode\":\"B\"},"
    "  {\"name\":\"Wake\",\"id\":\"c_m\",\"transport\":\"macro\",\"macroSteps\":[{\"type\":\"command\",\"command\":\"PowerOn\",\"commandId\":\"c_1\"}]}]},"
    "{\"id\":\"2\",\"name\":\"Soundbar\",\"type\":\"Audio\",\"controlPort\":4,"
    " \"commands\":[{\"name\":\"PowerOn\",\"id\":\"c_1\",\"keyCode\":\"C\"},{\"name\":\"Mute\",\"id\":\"c_3\",\"keyCode\":\"D\"},"
    "  {\"name\":\"Wake\",\"transport\":\"macro\",\"macroSteps\":[{\"type\":\"command\",\"command\":\"poweron\"}]}]},"
    "{\"id\":\"3\",\"name\":\"Shield\",\"type\":\"BT\",\"bdaddr\":\"11:22:33:44:55:66\",\"btAutoReconnect\":1,"
    " \"commands\":[{\"name\":\"PowerOn\",\"keyCode\":\"HID:1\"},{\"name\":\"Home\",\"keyCode\":\"HID:2\"}]},"
    "{\"id\":\"4\",\"name\":\"Phone\",\"type\":\"BT\",\"bdaddr\":\"66:55:44:33:22:11\",\"commands\":[]},"
    "{\"id\":\"5\",\"name\":\"Lamp\",\"type\":\"HomeAssistant\",\"ha\":{\"key\":\"light.x\"},\"commands\":[]},"
    "{\"id\":\"6\",\"name\":\"Kodi\",\"type\":\"plugin:kodi\",\"plugin\":\"kodi\",\"config\":{\"host\":\"k\"},"
    " \"commands\":[{\"name\":\"Play\",\"keyCode\":\"PLUGIN:kodi:play\"}]},"
    "{\"id\":\"7\",\"name\":\"Kodi 2\",\"plugin\":\"kodi\",\"commands\":[]},"
    "{\"id\":\"8\",\"name\":\"Receiver\",\"type\":\"BT\",\"btTriggerDeviceId\":\"2\",\"btTriggerCommandName\":\"PowerOn\",\"commands\":[]}"
    "]}";

static cJSON *build(const cJSON *devs, const char *ids, cJSON **remap, char *err) {
    cJSON *src = cJSON_Parse(ids);
    cJSON *out = device_combine_build(devs, src, "9", "Living room", single, remap, err, 200);
    cJSON_Delete(src);
    return out;
}

int main(void) {
    cJSON *root = cJSON_Parse(DEVICES);
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    char err[200];
    cJSON *remap = NULL;

    printf("[-] refused\n");
    CHECK(!build(devs, "[\"1\"]", &remap, err) && strstr(err, "2 to"), "one device");
    CHECK(!build(devs, "[\"1\",\"1\"]", &remap, err) && strstr(err, "twice"), "a device twice");
    CHECK(!build(devs, "[\"1\",\"42\"]", &remap, err) && strstr(err, "no device 42"), "a missing device");
    CHECK(!build(devs, "[\"1\",\"5\"]", &remap, err) && strstr(err, "Home Assistant"), "a Home Assistant device");
    CHECK(!build(devs, "[\"3\",\"4\"]", &remap, err) && strstr(err, "both use Bluetooth"), "two Bluetooth devices");
    CHECK(!build(devs, "[\"6\",\"7\"]", &remap, err) && strstr(err, "plugin kodi"), "the same plugin twice");
    CHECK(remap == NULL, "no remap after a refusal");

    printf("[-] two infrared devices, a Bluetooth one and a plugin\n");
    cJSON *dev = build(devs, "[\"1\",\"2\",\"3\",\"6\"]", &remap, err);
    CHECK(dev != NULL, "built");
    if (!dev) {
        printf("    %s\n", err);
        return 1;
    }
    CHECK(strcmp(s(dev, "id"), "9") == 0 && strcmp(s(dev, "name"), "Living room") == 0 &&
              strcmp(s(dev, "type"), "Combined") == 0,
          "id, name, Combined");
    char *tr = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(dev, "transports"));
    CHECK(strcmp(tr, "[\"ir\",\"bt\",\"plugin\"]") == 0, "transports in order");
    free(tr);
    CHECK(cJSON_GetObjectItemCaseSensitive(dev, "controlPort")->valueint == 1, "the first device's outputs");
    CHECK(strcmp(s(dev, "bdaddr"), "11:22:33:44:55:66") == 0 &&
              cJSON_GetObjectItemCaseSensitive(dev, "btAutoReconnect"),
          "the Bluetooth settings");
    const cJSON *plugins = cJSON_GetObjectItemCaseSensitive(dev, "plugins");
    CHECK(strcmp(s(cJSON_GetObjectItemCaseSensitive(plugins, "kodi"), "host"), "k") == 0 &&
              strcmp(s(dev, "plugin"), "kodi") == 0,
          "plugins with its config, and the primary plugin");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(dev, "commands")) == 9, "all 9 commands");
    const cJSON *tv_on = cmd_named(dev, "PowerOn");
    const cJSON *sb_on = cmd_named(dev, "PowerOn (Soundbar)");
    const cJSON *bt_on = NULL;
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        if (strcmp(s(c, "name"), "PowerOn") == 0 && strcmp(s(c, "transport"), "bt") == 0) bt_on = c;
    }
    CHECK(tv_on && strcmp(s(tv_on, "transport"), "ir") == 0 && strcmp(s(tv_on, "id"), "c_1") == 0 &&
              !cJSON_GetObjectItemCaseSensitive(tv_on, "port"),
          "the first PowerOn keeps name, id and the device's outputs");
    CHECK(sb_on && strcmp(s(sb_on, "id"), "c_1") != 0 && strncmp(s(sb_on, "id"), "c_", 2) == 0 &&
              cJSON_GetObjectItemCaseSensitive(sb_on, "port")->valueint == 4,
          "the soundbar's is renamed, gets a new id and keeps its own output");
    CHECK(bt_on != NULL, "a Bluetooth PowerOn keeps its name: another transport");
    CHECK(cmd_named(dev, "Wake") && cmd_named(dev, "Wake (Soundbar)"), "macros in the same slot are renamed too");
    const cJSON *sb_wake = cmd_named(dev, "Wake (Soundbar)");
    const cJSON *step = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(sb_wake, "macroSteps"), 0);
    CHECK(strcmp(s(step, "command"), "PowerOn (Soundbar)") == 0 && strcmp(s(step, "commandId"), s(sb_on, "id")) == 0,
          "a macro step follows its own device's command (case ignored)");
    step = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cmd_named(dev, "Wake"), "macroSteps"), 0);
    CHECK(strcmp(s(step, "command"), "PowerOn") == 0 && strcmp(s(step, "commandId"), "c_1") == 0 &&
              strcmp(s(step, "transport"), "ir") == 0,
          "the TV's macro step names its transport");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(dev, "inputs")) == 1, "the inputs");

    cJSON *renamed = device_combine_renamed(remap);
    char *rn = cJSON_PrintUnformatted(renamed);
    CHECK(strstr(rn, "{\"deviceId\":\"2\",\"from\":\"PowerOn\",\"to\":\"PowerOn (Soundbar)\"}") != NULL &&
              cJSON_GetArraySize(renamed) == 2,
          "the renamed commands listed");
    free(rn);
    cJSON_Delete(renamed);

    printf("[-] references\n");
    cJSON *acts = cJSON_Parse(
        "{\"activities\":[{\"id\":\"10\",\"name\":\"Watch\",\"deviceIds\":[\"1\",\"2\",\"11\",\"3\"],"
        "\"startSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"PowerOn\"},"
        "{\"type\":\"Command\",\"deviceId\":2,\"command\":\"PowerOn\"},"
        "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Home\"},"
        "{\"type\":\"Command\",\"deviceId\":\"2\",\"command\":\"Unknown\"},"
        "{\"type\":\"Command\",\"deviceId\":\"11\",\"command\":\"PowerOn\"}],"
        "\"numpadDevice\":\"2\"}]}");
    int n = device_combine_rewrite(acts, remap, "9");
    cJSON *a = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(acts, "activities"), 0);
    char *ids = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(a, "deviceIds"));
    CHECK(strcmp(ids, "[\"9\",\"11\"]") == 0, "deviceIds: the new one once, in the first one's place");
    free(ids);
    cJSON *seq = cJSON_GetObjectItemCaseSensitive(a, "startSequence");
    CHECK(strcmp(s(cJSON_GetArrayItem(seq, 0), "deviceId"), "9") == 0 &&
              strcmp(s(cJSON_GetArrayItem(seq, 0), "command"), "PowerOn") == 0 &&
              strcmp(s(cJSON_GetArrayItem(seq, 0), "transport"), "ir") == 0,
          "a step moves, with its transport");
    CHECK(strcmp(s(cJSON_GetArrayItem(seq, 1), "deviceId"), "9") == 0 &&
              strcmp(s(cJSON_GetArrayItem(seq, 1), "command"), "PowerOn (Soundbar)") == 0 &&
              strcmp(s(cJSON_GetArrayItem(seq, 1), "commandId"), s(sb_on, "id")) == 0,
          "a numeric deviceId, and a renamed command followed by name and id");
    CHECK(strcmp(s(cJSON_GetArrayItem(seq, 2), "transport"), "bt") == 0, "a Bluetooth step names bt");
    CHECK(strcmp(s(cJSON_GetArrayItem(seq, 3), "deviceId"), "9") == 0 &&
              strcmp(s(cJSON_GetArrayItem(seq, 3), "command"), "Unknown") == 0 &&
              !cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(seq, 3), "commandId"),
          "an unknown command moves with its name");
    CHECK(strcmp(s(cJSON_GetArrayItem(seq, 4), "deviceId"), "11") == 0, "another device's step stays");
    CHECK(strcmp(s(a, "numpadDevice"), "9") == 0, "numpadDevice");
    CHECK(n == 8, "8 references counted (3 in deviceIds, 4 steps, the number pad)");

    cJSON *other = cJSON_Duplicate(cJSON_GetArrayItem(devs, 7), 1);
    device_combine_rewrite(other, remap, "9");
    CHECK(strcmp(s(other, "btTriggerDeviceId"), "9") == 0 &&
              strcmp(s(other, "btTriggerCommandName"), "PowerOn (Soundbar)") == 0,
          "another device's Bluetooth trigger, with the renamed command");
    cJSON_Delete(other);
    device_combine_rewrite(dev, remap, "9");
    CHECK(strcmp(s(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(dev, "powerOnSequence"), 0), "deviceId"), "9") == 0,
          "the new device's own power sequence");

    printf("[-] remote maps\n");
    cJSON *map = cJSON_Parse(
        "{\"activities\":{\"10\":{\"VolumeUp\":{\"action\":\"device_cmd\",\"deviceId\":\"1\",\"command\":\"VolumeUp\"},"
        "\"favorites\":[{\"label\":\"BBC\",\"deviceId\":\"2\",\"command\":\"Mute\"}]}},"
        "\"devices\":{\"1\":{\"PowerOn\":{\"action\":\"device_cmd\",\"command\":\"PowerOn\"}},"
        "\"2\":{\"PowerOn\":{\"action\":\"device_cmd\",\"command\":\"PowerOn\"},\"Mute\":{\"action\":\"device_cmd\",\"command\":\"Mute\"}},"
        "\"9\":{\"Old\":{}},\"11\":{}},"
        "\"keyboard\":{\"targets\":{\"10\":\"3\",\"12\":\"11\"}}}");
    n = device_combine_rewrite_map(map, remap, "9");
    const cJSON *pages = cJSON_GetObjectItemCaseSensitive(map, "devices");
    const cJSON *page = cJSON_GetObjectItemCaseSensitive(pages, "9");
    CHECK(!cJSON_GetObjectItemCaseSensitive(pages, "1") && !cJSON_GetObjectItemCaseSensitive(pages, "2") &&
              cJSON_GetObjectItemCaseSensitive(pages, "11"),
          "the sources' pages go, others stay");
    CHECK(page && !cJSON_GetObjectItemCaseSensitive(page, "Old") &&
              strcmp(s(cJSON_GetObjectItemCaseSensitive(page, "PowerOn"), "command"), "PowerOn") == 0 &&
              strcmp(s(cJSON_GetObjectItemCaseSensitive(page, "Mute"), "command"), "Mute") == 0,
          "one page: the first device's key wins, the others' new keys join, an old page 9 is replaced");
    const cJSON *fav = cJSON_GetArrayItem(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(map, "activities"), "10"),
                                         "favorites"),
        0);
    CHECK(strcmp(s(fav, "deviceId"), "9") == 0 && strcmp(s(fav, "commandId"), "c_3") == 0, "a favorite");
    const cJSON *tg = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(map, "keyboard"), "targets");
    CHECK(strcmp(s(tg, "10"), "9") == 0 && strcmp(s(tg, "12"), "11") == 0, "the keyboard targets keep their keys");
    CHECK(n > 0, "changes counted");

    printf("[-] web remote layouts\n");
    cJSON *lay = cJSON_Parse(
        "{\"layouts\":{\"device_2\":{\"grid\":[{\"deviceId\":\"2\",\"command\":\"Mute\"}]},\"device_1\":{\"grid\":[]},"
        "\"web_device_2\":{},\"activity_10\":{\"grid\":[null,{\"deviceId\":\"1\",\"command\":\"VolumeUp\"}]}}}");
    device_combine_rewrite_layouts(lay, remap, "9");
    const cJSON *ls = cJSON_GetObjectItemCaseSensitive(lay, "layouts");
    CHECK(cJSON_GetObjectItemCaseSensitive(ls, "device_9") &&
              cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(ls, "device_9"), "grid")) == 0 &&
              !cJSON_GetObjectItemCaseSensitive(ls, "device_1") && !cJSON_GetObjectItemCaseSensitive(ls, "device_2") &&
              cJSON_GetObjectItemCaseSensitive(ls, "web_device_9"),
          "the first device's layout becomes the new one's");
    const cJSON *btn = cJSON_GetArrayItem(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(ls, "activity_10"), "grid"), 1);
    CHECK(strcmp(s(btn, "deviceId"), "9") == 0, "an activity layout's button");

    cJSON_Delete(lay);
    cJSON_Delete(map);
    cJSON_Delete(acts);
    cJSON_Delete(dev);
    cJSON_Delete(remap);

    printf("[-] a combined source, and an HTTP device\n");
    cJSON *more = cJSON_Parse(
        "[{\"id\":\"1\",\"name\":\"AVR\",\"type\":\"Combined\",\"transports\":[\"tcp\",\"ir\"],\"tcp\":{\"netHost\":\"a\"},"
        "\"commands\":[{\"name\":\"On\",\"transport\":\"tcp\"}]},"
        "{\"id\":\"2\",\"name\":\"Hue\",\"type\":\"HTTP\",\"netHost\":\"h\",\"httpPassword\":\"x\",\"commands\":[{\"name\":\"On\"}]}]");
    cJSON *src = cJSON_Parse("[\"1\",\"2\"]");
    dev = device_combine_build(more, src, "3", "Both", single, &remap, err, sizeof(err));
    CHECK(dev && strcmp(s(cJSON_GetObjectItemCaseSensitive(dev, "http"), "netHost"), "h") == 0 &&
              strcmp(s(cJSON_GetObjectItemCaseSensitive(dev, "http"), "httpPassword"), "x") == 0 &&
              strcmp(s(cJSON_GetObjectItemCaseSensitive(dev, "tcp"), "netHost"), "a") == 0 &&
              !cJSON_GetObjectItemCaseSensitive(dev, "netHost"),
          "the HTTP connection moves into http, with its password");
    CHECK(dev && cmd_named(dev, "On") && !cmd_named(dev, "On (Hue)"), "the same name on two transports stays");
    cJSON_Delete(dev);
    cJSON_Delete(remap);
    cJSON_Delete(src);
    cJSON_Delete(more);
    cJSON_Delete(root);

    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
