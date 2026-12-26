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

static cJSON *build_with(const cJSON *devs, const char *ids, const cJSON *acts, cJSON **remap, cJSON **inputs,
                         char *err) {
    cJSON *src = cJSON_Parse(ids);
    cJSON *in = NULL;
    cJSON *out = device_combine_build(devs, src, acts, "9", "Living room", single, remap, inputs ? inputs : &in, err, 200);
    cJSON_Delete(in);
    cJSON_Delete(src);
    return out;
}

static cJSON *build(const cJSON *devs, const char *ids, cJSON **remap, char *err) {
    return build_with(devs, ids, NULL, remap, NULL, err);
}

static int utf8_valid(const char *p) {
    const unsigned char *u = (const unsigned char *)p;
    while (*u) {
        int n = *u < 0x80 ? 0 : (*u & 0xE0) == 0xC0 ? 1 : (*u & 0xF0) == 0xE0 ? 2 : (*u & 0xF8) == 0xF0 ? 3 : -1;
        if (n < 0) return 0;
        u++;
        for (int k = 0; k < n; k++, u++)
            if ((*u & 0xC0) != 0x80) return 0;
    }
    return 1;
}

static char *seq_commands(const cJSON *dev, const char *key) {
    char buf[512] = "";
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(dev, key)) {
        strncat(buf, s(st, "command"), sizeof(buf) - strlen(buf) - 2);
        strncat(buf, "|", sizeof(buf) - strlen(buf) - 1);
    }
    return strdup(buf);
}

/* The review of #1116: power, inputs, renamed commands, names, plugins, the number pad */
static void review_cases(void) {
    char err[200];
    cJSON *remap = NULL, *inputs = NULL;
    printf("[-] both devices are powered\n");
    cJSON *devs = cJSON_Parse(
        "[{\"id\":\"1\",\"name\":\"TV\",\"commands\":[{\"name\":\"PowerOn\"},{\"name\":\"PowerOff\"},"
        "  {\"name\":\"InputHdmi1\"},{\"name\":\"InputHdmi2\"},{\"name\":\"Number1\"}],"
        " \"powerOnDelay\":2000,\"inputs\":[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"},{\"name\":\"HDMI 2\",\"command\":\"InputHdmi2\"}]},"
        "{\"id\":\"3\",\"name\":\"Lautsprecher im Wohnzimmer \xc3\xbc" "brig\",\"powerOnDelay\":5000,"
        " \"commands\":[{\"name\":\"PowerToggle\"},{\"name\":\"Mute\"},{\"name\":\"InputHdmi1\"},{\"name\":\"Number1\"},"
        "  {\"name\":\"A command name that is much longer than sixty-three bytes, kept as it is anyway\"}],"
        " \"inputs\":[{\"name\":\"Console\",\"command\":\"InputHdmi1\"},{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"}]},"
        "{\"id\":\"4\",\"name\":\"Amp\",\"isPowerAlwaysOn\":true,\"commands\":[{\"name\":\"Mute\"}]},"
        "{\"id\":\"6\",\"name\":\"Kodi\",\"plugin\":\"kodi\",\"commands\":[{\"name\":\"Play\"}]},"
        "{\"id\":\"7\",\"name\":\"Sonos\",\"plugin\":\"sonos\",\"commands\":[{\"name\":\"Pause\",\"keyCode\":\"pause\"}]},"
        "{\"id\":\"8\",\"name\":\"Hue\",\"type\":\"HTTP\",\"commands\":[]},"
        "{\"id\":\"9a\",\"name\":\"Shelly\",\"type\":\"HTTP\",\"commands\":[]}]");
    cJSON *dev = build_with(devs, "[\"1\",\"3\",\"4\"]", NULL, &remap, &inputs, err);
    CHECK(dev != NULL, "built");
    if (!dev) {
        printf("    %s\n", err);
        return;
    }
    device_combine_rewrite(dev, remap, "9");
    char *on = seq_commands(dev, "powerOnSequence"), *off = seq_commands(dev, "powerOffSequence");
    char want_on[160], want_off[160];
    snprintf(want_on, sizeof(want_on), "PowerOn|PowerToggle|");
    snprintf(want_off, sizeof(want_off), "PowerOff|PowerToggle|");
    CHECK(cJSON_GetObjectItemCaseSensitive(
              cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(dev, "powerOnSequence"), 0), "delay")->valueint == 500,
          "the wait the engine has after a power command");
    CHECK(strcmp(on, want_on) == 0 && strcmp(off, want_off) == 0, "each device's power command in the sequences");
    free(on);
    free(off);
    CHECK(!cJSON_GetObjectItemCaseSensitive(dev, "isPowerAlwaysOn"), "not always on: two devices are not");
    CHECK(cJSON_GetObjectItemCaseSensitive(dev, "powerOnDelay")->valueint == 5000, "the longest warm-up");
    const cJSON *mute2 = NULL, *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        CHECK(utf8_valid(s(c, "name")), s(c, "name"));
        if (strncmp(s(c, "name"), "Mute (", 6) == 0) mute2 = c;
    }
    CHECK(mute2 && strcmp(s(mute2, "commandClass"), "fire_once") == 0, "a renamed Mute is still sent once");
    CHECK(cmd_named(dev, "A command name that is much longer than sixty-three bytes, kept as it is anyway") != NULL,
          "a long name without a clash stays whole");
    const cJSON *ins = cJSON_GetObjectItemCaseSensitive(dev, "inputs");
    CHECK(cJSON_GetArraySize(ins) == 4, "every input");
    const cJSON *console = cJSON_GetArrayItem(ins, 2);
    CHECK(strcmp(s(console, "name"), "Console") == 0 && strncmp(s(console, "command"), "InputHdmi1 (", 12) == 0,
          "an input follows its own device's renamed command");
    CHECK(strncmp(s(cJSON_GetArrayItem(ins, 3), "name"), "HDMI 1 (", 8) == 0, "an input name the TV has is renamed");

    printf("[-] the input targets move\n");
    cJSON *act = cJSON_Parse("{\"name\":\"Game\",\"inputTargets\":{\"1\":\"HDMI 2\",\"3\":\"Console\"},"
                             "\"startSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"PowerOn\"},"
                             "{\"type\":\"Switched\"}]}");
    int moved = device_combine_move_inputs(act, inputs, "9");
    char *tg = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(act, "inputTargets"));
    CHECK(moved == 2 && strcmp(tg, "{\"9\":\"HDMI 2\"}") == 0, "one target on the new device");
    free(tg);
    const cJSON *st = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(act, "startSequence"), 1);
    CHECK(strcmp(s(st, "deviceId"), "9") == 0 && strcmp(s(st, "command"), s(console, "command")) == 0,
          "the other device's input is a start step before Switched");
    cJSON_Delete(act);

    act = cJSON_Parse("{\"inputTargets\":{\"1\":\"HDMI 2\",\"3\":\"Old name\"}}");
    CHECK(device_combine_move_inputs(act, inputs, "9") == 2, "a target of an input that is gone");
    tg = cJSON_PrintUnformatted(act);
    CHECK(strcmp(tg, "{\"inputTargets\":{\"9\":\"HDMI 2\"}}") == 0, "is dropped");
    free(tg);
    cJSON_Delete(act);

    printf("[-] the inputs that conditions and verified steps name\n");
    act = cJSON_Parse("{\"startSequence\":[{\"type\":\"If\",\"when\":{\"any\":[{\"deviceId\":\"3\",\"is\":\"input\",\"value\":\"HDMI 1\"},"
                      "{\"not\":{\"deviceId\":\"1\",\"is\":\"input\",\"value\":\"HDMI 1\"}},{\"deviceId\":\"3\",\"is\":\"on\"}]},"
                      "\"then\":[{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"InputHdmi1\",\"complete\":\"verified\","
                      "\"verify\":{\"condition\":\"input=HDMI 1\"}},{\"type\":\"Command\",\"deviceId\":\"8\",\"command\":\"X\","
                      "\"verify\":{\"condition\":\"input=HDMI 1\"}}],\"else\":[]}]}");
    CHECK(device_combine_rename_inputs(act, inputs) == 2, "a condition and a verify of the renamed input change");
    device_combine_rewrite(act, remap, "9");
    {
        const char *nm = s(cJSON_GetArrayItem(ins, 3), "name");
        const cJSON *cs = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(act, "startSequence"), 0);
        const cJSON *any = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cs, "when"), "any");
        const cJSON *then = cJSON_GetObjectItemCaseSensitive(cs, "then");
        const cJSON *l0 = cJSON_GetArrayItem(any, 0), *l1 = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(any, 1), "not");
        char want[80];
        snprintf(want, sizeof(want), "input=%s", nm);
        CHECK(strcmp(s(l0, "deviceId"), "9") == 0 && strcmp(s(l0, "value"), nm) == 0, "the condition names the new input");
        CHECK(strcmp(s(l1, "deviceId"), "9") == 0 && strcmp(s(l1, "value"), "HDMI 1") == 0, "the first device's name stays");
        CHECK(strcmp(s(cJSON_GetArrayItem(then, 0), "deviceId"), "9") == 0 &&
              strcmp(s(cJSON_GetArrayItem(then, 0), "command"), s(console, "command")) == 0, "a step in a branch moves");
        CHECK(strcmp(s(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(then, 0), "verify"), "condition"), want) == 0,
              "its verify names the new input");
        CHECK(strcmp(s(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(then, 1), "verify"), "condition"),
                     "input=HDMI 1") == 0, "another device's stays");
    }
    cJSON_Delete(act);

    printf("[-] an activity that powers one of the devices itself\n");
    double wait = 0;
    act = cJSON_Parse("{\"deviceIds\":[\"1\",3,\"4\"],\"startSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\","
                      "\"command\":\"poweron\",\"delay\":8000},{\"type\":\"Delay\",\"delay\":100},{\"type\":\"Command\","
                      "\"deviceId\":\"4\",\"command\":\"PowerOn\"}],\"stopSequence\":[{\"type\":\"Command\",\"deviceId\":\"3\","
                      "\"command\":\"PowerToggle\"},{\"type\":\"Switched\"}]}");
    CHECK(device_combine_power_steps(act, devs, remap, &wait) == 2, "its power steps go: the new device powers all");
    device_combine_rewrite(act, remap, "9");
    char *start = seq_commands(act, "startSequence"), *stop = seq_commands(act, "stopSequence");
    CHECK(strcmp(start, "|PowerOn|") == 0, "the Delay step and another device's PowerOn stay");
    CHECK(strcmp(stop, "|") == 0, "the Switched step stays");
    CHECK(wait == 8000, "the wait after the power step is for the warm-up");
    free(start);
    free(stop);
    cJSON_Delete(act);
    act = cJSON_Parse("{\"deviceIds\":[\"1\",\"3\"],\"startSequence\":[{\"type\":\"Command\",\"deviceId\":\"3\","
                      "\"command\":\"Mute\"}]}");
    CHECK(device_combine_power_steps(act, devs, remap, &wait) == 0, "no power step of its own: nothing changes");
    cJSON_Delete(act);
    act = cJSON_Parse("{\"startSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"PowerOn\"}]}");
    CHECK(device_combine_power_steps(act, devs, remap, &wait) == 1, "a device that only its power step names");
    device_combine_rewrite(act, remap, "9");
    char *used = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(act, "deviceIds"));
    CHECK(used && strcmp(used, "[\"9\"]") == 0, "stays in the activity");
    free(used);
    cJSON_Delete(act);
    act = cJSON_Parse("{\"deviceIds\":[\"7\"],\"stopSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\","
                      "\"command\":\"PowerOff\"}]}");
    CHECK(device_combine_power_steps(act, devs, remap, &wait) == 0, "a stop step for a device it does not use stays");
    cJSON_Delete(act);
    act = cJSON_Parse("{\"id\":-1,\"startSequence\":[{\"type\":\"Command\",\"deviceId\":\"3\","
                      "\"command\":\"PowerToggle\"}]}");
    CHECK(device_combine_power_steps(act, devs, remap, &wait) == 0, "the Power Off activity stays as it is");
    cJSON_Delete(act);

    act = cJSON_Parse("{\"startSequence\":[{\"type\":\"If\",\"then\":[{\"deviceId\":\"3\",\"command\":\"Mute\"}]}],"
                      "\"stopSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"PowerToggle\"}]}");
    cJSON *branch = cJSON_Parse("[{\"id\":\"1\",\"commands\":[{\"name\":\"PowerToggle\"}]}]");
    CHECK(device_combine_power_steps(act, branch, remap, &wait) == 1, "a device that only a branch uses is used");
    cJSON_Delete(act);
    cJSON_Delete(branch);
    wait = 0;
    act = cJSON_Parse("{\"deviceIds\":[\"7\"],\"startSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"PowerOn\"}],"
                      "\"stopSequence\":[{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"PowerToggle\",\"delay\":9000}]}");
    CHECK(device_combine_power_steps(act, devs, remap, &wait) == 2 && wait == 0, "a stop step's wait is not for the warm-up");
    device_combine_rewrite(act, remap, "9");
    used = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(act, "deviceIds"));
    CHECK(used && strcmp(used, "[\"7\",\"9\"]") == 0, "the other devices of the activity stay");
    free(used);
    cJSON_Delete(act);

    printf("[-] the warm-up\n");
    static const struct { const char *dev; double wait; int want; } warm[] = {
        {"{\"powerOnDelay\":3000}", 2000, 3000}, {"{\"powerOnDelay\":3000}", 4000, 4000}, {"{}", 1000, -1},
        {"{}", 2000, 2000}, {"{}", 500000, 120000}};
    for (size_t k = 0; k < sizeof(warm) / sizeof(warm[0]); k++) {
        cJSON *d = cJSON_Parse(warm[k].dev);
        device_combine_warm_up(d, warm[k].wait);
        const cJSON *pod = cJSON_GetObjectItemCaseSensitive(d, "powerOnDelay");
        CHECK((pod ? pod->valueint : -1) == warm[k].want, "only a longer wait raises it");
        cJSON_Delete(d);
    }

    printf("[-] power steps the device's own power does not send\n");
    cJSON *own = cJSON_Parse("[{\"id\":\"1\",\"commands\":[{\"name\":\"PowerOn\"},{\"name\":\"PowerOff\"},{\"name\":\"PowerToggle\"},"
                             "{\"name\":\"Zone2On\",\"class\":\"power_on\"}]},{\"id\":\"3\",\"powerOnDelay\":3000,"
                             "\"commands\":[{\"name\":\"PowerOn\"},{\"name\":\"PowerOff\"},{\"name\":\"Mute\"}],\"powerOnSequence\":["
                             "{\"type\":\"Command\",\"command\":\"PowerOn\"},{\"type\":\"Delay\",\"delay\":\"1000\"},"
                             "{\"type\":\"Command\",\"command\":\"Mute\"},{\"type\":\"Delay\",\"delay\":200}],\"powerOffSequence\":["
                             "{\"type\":\"Command\",\"command\":\"PowerOff\",\"hold\":1000},{\"type\":\"Delay\",\"delay\":3000}]},"
                             "{\"id\":\"4\",\"commands\":[{\"name\":\"Home\"},{\"name\":\"Stop\"},{\"name\":\"Sleep\"}],"
                             "\"powerOnSequence\":[{\"command\":\"Home\"}],\"powerOffSequence\":[{\"command\":\"Stop\"},{\"command\":\"Sleep\"}]}]");
    cJSON *two = cJSON_Parse("{\"1\":[],\"3\":[]}"), *box = cJSON_Parse("{\"1\":[],\"4\":[]}");
    act = cJSON_Parse("{\"startSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"Zone2On\"}],"
                      "\"stopSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"PowerOff\",\"hold\":3000},{\"type\":\"Switched\"}]}");
    CHECK(device_combine_power_steps(act, own, two, &wait) == 2, "its steps stay, the other one's are added");
    start = seq_commands(act, "startSequence");
    stop = seq_commands(act, "stopSequence");
    CHECK(strcmp(start, "PowerOn|Mute||Zone2On|") == 0, start);
    CHECK(strcmp(stop, "PowerOff|PowerOff||") == 0, stop);
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(act, "startSequence"), 0),
                                           "delay")->valueint == 4000, "the wait and the warm-up are in the power step");
    CHECK(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(act, "stopSequence"), 1),
                                           "delay")->valueint == 3000, "at the stop the wait too");
    free(start);
    free(stop);
    cJSON_Delete(act);
#define TV "{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"PowerO"
#define IF(AT) "{\"type\":\"If\",\"when\":{\"not\":{\"deviceId\":\"1\",\"is\":\"on\"" AT "}},\"then\":[]}"
    static const struct { const char *act, *start, *stop, *name; } steps[] = {
        {"{\"deviceIds\":[\"1\"],\"startSequence\":[{\"deviceId\":\"1\",\"command\":\"PowerToggle\"}],"
         "\"stopSequence\":[{\"deviceId\":\"3\",\"command\":\"PowerOff\",\"hold\":1000}]}",
         "PowerOn|Mute||PowerToggle|", "", "a toggle beside PowerOn stays, a hold the own power has goes"},
        {"{\"startSequence\":[" IF("") "," TV "n\"}],\"stopSequence\":[" TV "ff\"}," IF("") "]}",
         "PowerOn|Mute|||PowerOn|", "PowerOff||PowerOff|", "an If step that would see another state: they stay"},
        {"{\"startSequence\":[" IF(",\"at\":\"start\"") "," TV "n\"}," IF("") "],\"stopSequence\":[" IF("") "," TV "ff\"}]}",
         "||", "|", "an If step that sees the same: they go"},
    };
    for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); k++) {
        act = cJSON_Parse(steps[k].act);
        CHECK(act && device_combine_power_steps(act, own, two, &wait) == 2, steps[k].name);
        start = seq_commands(act, "startSequence");
        stop = seq_commands(act, "stopSequence");
        CHECK(strcmp(start, steps[k].start) == 0, start);
        CHECK(strcmp(stop, steps[k].stop) == 0, stop);
        free(start);
        free(stop);
        cJSON_Delete(act);
    }
    act = cJSON_Parse("{\"deviceIds\":[\"4\"],\"startSequence\":[{\"deviceId\":\"4\",\"command\":\"Home\"}],"
                      "\"stopSequence\":[{\"deviceId\":\"4\",\"command\":\"Stop\"},{\"deviceId\":\"4\",\"command\":\"Sleep\"}]}");
    CHECK(device_combine_power_steps(act, own, box, &wait) == 1, "the key that puts a box to sleep goes at the stop");
    start = seq_commands(act, "startSequence");
    stop = seq_commands(act, "stopSequence");
    CHECK(strcmp(start, "Home|") == 0 && strcmp(stop, "Stop|") == 0, "Home at the start and Stop before Sleep stay");
    free(start);
    free(stop);
    cJSON_Delete(act);

    printf("[-] an activity that powers a device that is always on\n");
    cJSON_AddTrueToObject(cJSON_GetArrayItem(own, 0), "isPowerAlwaysOn");
    static const struct { const char *acts; int want; } on_acts[] = {
        {"[{\"name\":\"Movie\",\"startSequence\":[" TV "n\"}]}]", -1},
        {"[{\"name\":\"Movie\",\"deviceIds\":[\"3\"],\"stopSequence\":[" TV "ff\"}]}]", -1},
        {"[{\"name\":\"Movie\",\"deviceIds\":[\"7\"],\"stopSequence\":[" TV "ff\"}]}]", 0}, /* does not use the new device */
        {"[{\"id\":\"-1\",\"startSequence\":[" TV "n\"}]}]", 0}};
    for (size_t k = 0; k < sizeof(on_acts) / sizeof(on_acts[0]); k++) {
        cJSON *l = cJSON_Parse(on_acts[k].acts);
        err[0] = '\0';
        CHECK(l && device_combine_power_conflict(l, own, two, err, sizeof(err)) == on_acts[k].want &&
                  (on_acts[k].want == 0 || strstr(err, "activity Movie switches")), "refused where the engine would leave the step out");
        cJSON_Delete(l);
    }
    cJSON_Delete(two);
    cJSON_Delete(box);
    cJSON_Delete(own);

    printf("[-] device order\n");
    cJSON *m = cJSON_Parse("{\"deviceOrder\":[\"4\",\"1\",\"5\",\"3\"]}");
    device_combine_rewrite_map(m, remap, "9");
    char *ord = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(m, "deviceOrder"));
    CHECK(strcmp(ord, "[\"9\",\"5\"]") == 0, "the new device in the first source's place");
    free(ord);
    cJSON_Delete(m);
    cJSON_Delete(dev);
    cJSON_Delete(remap);
    cJSON_Delete(inputs);

    printf("[-] a plugin command without a code keeps its plugin\n");
    dev = build(devs, "[\"6\",\"7\"]", &remap, err);
    CHECK(dev && strcmp(s(cmd_named(dev, "Pause"), "plugin"), "sonos") == 0, "Pause goes to sonos");
    cJSON_Delete(dev);
    cJSON_Delete(remap);

    printf("[-] the transport clash names the right devices\n");
    CHECK(!build(devs, "[\"1\",\"8\",\"9a\"]", &remap, err) && strstr(err, "Hue and Shelly"), err);

    printf("[-] the number pad\n");
    cJSON *acts = cJSON_Parse("[{\"activities\":{\"10\":{\"numpadDevice\":\"3\"},"
                              "\"11\":{\"numpadDevice\":\"1\",\"numpadDisabled\":true}}}]");
    dev = build_with(devs, "[\"1\",\"3\"]", acts, &remap, NULL, err);
    const cJSON *n1 = cmd_named(dev, "Number1");
    CHECK(n1 && cJSON_GetObjectItemCaseSensitive(remap, "3") &&
              strcmp(s(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(remap, "3"), 3), "to"), "Number1") == 0,
          "the numpad device keeps Number1");
    cJSON_Delete(dev);
    cJSON_Delete(remap);
    cJSON_Delete(acts);
    acts = cJSON_Parse("[{\"activities\":{\"10\":{\"numpadDevice\":\"3\"}}},"
                       "{\"activities\":{\"-1\":{\"numpadDevice\":\"1\"}}}]");
    CHECK(!build_with(devs, "[\"1\",\"3\"]", acts, &remap, NULL, err) && strstr(err, "number keys"),
          "two numpad devices refused");
    cJSON_Delete(acts);
    cJSON_Delete(devs);

    printf("[-] an input menu, a state source\n");
    devs = cJSON_Parse(
        "[{\"id\":\"1\",\"name\":\"Box\",\"commands\":[{\"name\":\"Down\"},{\"name\":\"Select\"},{\"name\":\"PowerToggle\"}]},"
        "{\"id\":\"2\",\"name\":\"TV\",\"stateSource\":\"probe\",\"commands\":[{\"name\":\"Source\"},{\"name\":\"Down\"},"
        "  {\"name\":\"Select\"}],\"inputs\":[{\"name\":\"TV\"},{\"name\":\"HDMI 1\"}],\"inputSwitching\":{\"mode\":\"current\","
        "  \"open\":\"Source\",\"next\":\"Down\",\"confirm\":\"Select\"}},"
        "{\"id\":\"3\",\"name\":\"Bar\",\"commands\":[{\"name\":\"Opt\"}],\"inputs\":[{\"name\":\"Optical\",\"command\":\"Opt\"}]},"
        "{\"id\":\"4\",\"name\":\"Web\",\"type\":\"HTTP\",\"commands\":[{\"name\":\"Down\"}]}]");
    dev = build(devs, "[\"1\",\"2\"]", &remap, err);
    const cJSON *sw = cJSON_GetObjectItemCaseSensitive(dev, "inputSwitching");
    CHECK(strcmp(s(sw, "open"), "Source") == 0 && strcmp(s(sw, "next"), "Down (TV)") == 0 &&
              strcmp(s(sw, "confirm"), "Select (TV)") == 0,
          "the menu's keys follow the TV's renamed commands");
    cJSON_Delete(dev);
    cJSON_Delete(remap);
    dev = build(devs, "[\"2\",\"4\"]", &remap, err);
    CHECK(dev && cmd_named(dev, "Down (Web)"), "a menu key's name is on no other transport");
    cJSON_Delete(dev);
    cJSON_Delete(remap);
    CHECK(!build(devs, "[\"2\",\"3\"]", &remap, err) && strstr(err, "through a menu"), err);
    CHECK(!build(devs, "[\"2\",\"1\"]", &remap, err) && strstr(err, "power toggle"), err);
    /* a command in both power sequences is a toggle, but not beside PowerOn and PowerOff */
    cJSON_AddItemToArray(devs, cJSON_Parse(
        "{\"id\":\"5\",\"name\":\"Amp\",\"commands\":[{\"name\":\"Flip\"}],\"powerOnSequence\":[{\"command\":\"Flip\"},"
        "{\"deviceId\":\"3\",\"command\":\"PowerOn\"}],\"powerOffSequence\":[{\"command\":\"Flip\"},"
        "{\"deviceId\":\"3\",\"command\":\"PowerOff\"}]}"));
    cJSON_AddItemToArray(devs, cJSON_Parse(
        "{\"id\":\"6\",\"name\":\"Deck\",\"commands\":[{\"name\":\"CheckPower\"},{\"name\":\"PowerOn\"},{\"name\":\"PowerOff\"}],"
        "\"powerOnSequence\":[{\"command\":\"CheckPower\"},{\"command\":\"PowerOn\"}],"
        "\"powerOffSequence\":[{\"command\":\"CheckPower\"},{\"command\":\"PowerOff\"}]}"));
    CHECK(!build(devs, "[\"2\",\"5\"]", &remap, err) && strstr(err, "power toggle"), err);
    err[0] = '\0';
    dev = build(devs, "[\"2\",\"6\"]", &remap, err);
    CHECK(dev, err);
    cJSON_Delete(dev);
    cJSON_Delete(remap);
    /* the other device has PowerOn and PowerOff, but an activity uses its toggle */
    cJSON *tdevs = cJSON_Parse("[{\"id\":\"1\",\"name\":\"TV\",\"stateSource\":\"probe\",\"commands\":[]},"
                               "{\"id\":\"3\",\"name\":\"Bar\",\"commands\":[{\"name\":\"PowerOn\"},{\"name\":\"PowerOff\"},"
                               "{\"name\":\"PowerToggle\"}]}]");
    cJSON *tmap = cJSON_Parse("{\"1\":[],\"3\":[]}");
    cJSON *tacts = cJSON_Parse("[{\"name\":\"Movie\",\"startSequence\":[{\"deviceId\":\"3\",\"command\":\"PowerOn\"}]}]");
    CHECK(device_combine_power_conflict(tacts, tdevs, tmap, err, sizeof(err)) == 0, "PowerOn in an activity is fine");
    cJSON_AddItemToArray(tacts, cJSON_Parse("{\"name\":\"News\",\"stopSequence\":[{\"deviceId\":3,\"command\":\"PowerToggle\"}]}"));
    CHECK(device_combine_power_conflict(tacts, tdevs, tmap, err, sizeof(err)) == -1 && strstr(err, "activity News"), err);
    cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetArrayItem(tdevs, 0), "stateSource");
    CHECK(device_combine_power_conflict(tacts, tdevs, tmap, err, sizeof(err)) == 0, "no state source: fine");
    cJSON_Delete(tacts);
    cJSON_Delete(tmap);
    cJSON_Delete(tdevs);
    cJSON_Delete(devs);

    printf("[-] more than 32 inputs\n");
    char big[8192] = "[{\"id\":\"1\",\"name\":\"A\",\"commands\":[],\"inputs\":[";
    for (int i = 0; i < 20; i++) snprintf(big + strlen(big), sizeof(big) - strlen(big), "%s{\"name\":\"A%d\"}", i ? "," : "", i);
    strcat(big, "]},{\"id\":\"2\",\"name\":\"B\",\"type\":\"BT\",\"commands\":[],\"inputs\":[");
    for (int i = 0; i < 20; i++) snprintf(big + strlen(big), sizeof(big) - strlen(big), "%s{\"name\":\"B%d\"}", i ? "," : "", i);
    strcat(big, "]}]");
    devs = cJSON_Parse(big);
    CHECK(!build(devs, "[\"1\",\"2\"]", &remap, err) && strstr(err, "40 inputs"), "refused, not cut");
    cJSON_Delete(devs);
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

    printf("[-] links\n");
    {
        /* 1 is linked to 2 and 20 to 28, 2 to 1 and `from` to 35: without the sources themselves 16 or 17 */
        for (int from = 28; from >= 27; from--) {
            cJSON *two = cJSON_Duplicate(devs, 1), *l1 = cJSON_CreateArray(), *l2 = cJSON_CreateArray();
            char id[16];
            cJSON_AddItemToArray(l1, cJSON_CreateString("2"));
            cJSON_AddItemToArray(l2, cJSON_CreateString("1"));
            for (int i = 20; i <= 28; i++) {
                snprintf(id, sizeof(id), "%d", i);
                cJSON_AddItemToArray(l1, cJSON_CreateString(id));
            }
            for (int i = from; i <= (from == 28 ? 35 : 36); i++) {
                snprintf(id, sizeof(id), "%d", i);
                cJSON_AddItemToArray(l2, cJSON_CreateString(id));
            }
            cJSON_AddItemToObject(cJSON_GetArrayItem(two, 0), "linkedDevices", l1);
            cJSON_AddItemToObject(cJSON_GetArrayItem(two, 1), "linkedDevices", l2);
            cJSON *both = build(two, "[\"1\",\"2\"]", &remap, err);
            const cJSON *links = cJSON_GetObjectItemCaseSensitive(both, "linkedDevices");
            if (from == 28) {
                CHECK(cJSON_GetArraySize(links) == 16 && strcmp(cJSON_GetArrayItem(links, 0)->valuestring, "20") == 0 &&
                          strcmp(cJSON_GetArrayItem(links, 15)->valuestring, "35") == 0,
                      "the links of both, each once, without the sources");
            } else {
                CHECK(!both && strstr(err, "at most 16"), "17 together are refused");
            }
            cJSON_Delete(both);
            cJSON_Delete(remap);
            remap = NULL;
            cJSON_Delete(two);
        }
    }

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
    CHECK(sb_on && strcmp(s(sb_on, "class"), "power_on") == 0 && !cJSON_GetObjectItemCaseSensitive(tv_on, "class"),
          "a renamed power command keeps its class; one that keeps its name gets none");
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
    cJSON *more_in = NULL;
    dev = device_combine_build(more, src, NULL, "3", "Both", single, &remap, &more_in, err, sizeof(err));
    cJSON_Delete(more_in);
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
    review_cases();

    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
