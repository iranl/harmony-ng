#ifndef CMD_CLASS_H
#define CMD_CLASS_H

/* Command classes (docs/INPUT_MODEL.md): whether holding a key repeats or fires once.
 * Stored as optional "commandClass" ("auto" | "repeatable" | "fire_once") on a command. */

#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "net_device.h"
#include "ble_adv_payload.h"

enum { HW_CMD_CLASS_AUTO = 0, HW_CMD_CLASS_REPEATABLE = 1, HW_CMD_CLASS_FIRE_ONCE = 2 };

static inline int command_class_from_name(const char *name) {
    if (!name || !name[0] || strcasecmp(name, "auto") == 0) return HW_CMD_CLASS_AUTO;
    if (strcasecmp(name, "repeatable") == 0) return HW_CMD_CLASS_REPEATABLE;
    if (strcasecmp(name, "fire_once") == 0) return HW_CMD_CLASS_FIRE_ONCE;
    return -1;
}

static inline const char *command_class_name(int cls) {
    if (cls == HW_CMD_CLASS_REPEATABLE) return "repeatable";
    if (cls == HW_CMD_CLASS_FIRE_ONCE) return "fire_once";
    return "auto";
}

static inline int cmd_class_name_is_fire_once_default(const char *name) {
    if (!name || !name[0]) return 0;
    static const char *const exact[] = {
        "Connect", "Disconnect", "BT_CONNECT", "BT_DISCONNECT",
        "PowerToggle", "PowerOn", "PowerOff", "Power",
        "Mute", "MuteToggle", "AudioMute",
        "Subtitles", "Subtitle", "Caption", "ClosedCaption", "CC",
        "Eject", "Sleep"
    };
    for (size_t i = 0; i < sizeof(exact) / sizeof(exact[0]); i++) {
        if (strcasecmp(name, exact[i]) == 0) return 1;
    }
    if (strncasecmp(name, "Toggle", 6) == 0) return 1;
    if (strncasecmp(name, "Input", 5) == 0) return 1;
    if (strncasecmp(name, "Source", 6) == 0) return 1;
    return 0;
}

static inline int cmd_class_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return 0;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) return 1;
    }
    return 0;
}

static inline int cmd_class_dev_is_mqtt(const cJSON *dev) {
    if (!dev) return 0;
    const cJSON *j_men = cJSON_GetObjectItemCaseSensitive(dev, "mqttEnabled");
    if (j_men) {
        if (cJSON_IsTrue(j_men)) return 1;
        if (cJSON_IsNumber(j_men) && j_men->valueint > 0) return 1;
        if (cJSON_IsString(j_men) && (strcmp(j_men->valuestring, "1") == 0 || strcasecmp(j_men->valuestring, "true") == 0)) return 1;
    }
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(dev, "type");
    if (cJSON_IsString(jt) && jt->valuestring && cmd_class_contains_ci(jt->valuestring, "mqtt")) return 1;
    const cJSON *jm = cJSON_GetObjectItemCaseSensitive(dev, "manufacturer");
    if (cJSON_IsString(jm) && jm->valuestring && cmd_class_contains_ci(jm->valuestring, "mqtt")) return 1;
    const cJSON *jtop = cJSON_GetObjectItemCaseSensitive(dev, "mqttTopic");
    if (cJSON_IsString(jtop) && jtop->valuestring && jtop->valuestring[0]) return 1;
    return 0;
}

/* A command an entry of the device's "inputs" names (docs/API.md 3.2) selects an input: with the
 * class "auto" it fires once while held, as Input* and Source* do (design section 6). Names are
 * compared without case, as the list matches them. */
static inline int cmd_class_named_in_inputs(const cJSON *dev, const char *name) {
    if (!dev || !name || !name[0]) return 0;
    const cJSON *e = NULL;
    const cJSON *in = cJSON_GetObjectItemCaseSensitive(dev, "inputs");
    cJSON_ArrayForEach(e, (cJSON_IsArray(in) ? in : NULL)) {
        const char *ec = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "command"));
        if (ec && strcasecmp(ec, name) == 0) return 1;
    }
    return 0;
}

static inline int hw_command_is_repeatable(const cJSON *dev, const cJSON *cmd) {
    if (cmd) {
        const char *cc = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "commandClass"));
        int cls = command_class_from_name(cc);
        if (cls == HW_CMD_CLASS_REPEATABLE) return 1;
        if (cls == HW_CMD_CLASS_FIRE_ONCE) return 0;
        if (device_command_is_macro(cmd)) return 0;
    }
    int combined = device_is_combined(dev);
    /* A Home Assistant command (a HomeAssistant device's, or a Combined device's "ha" command,
     * docs/API.md 12.3): its press, holds and release go to ha_command_send(), whose class decides
     * (12.4: only a "step" command ticks while held, any other is sent once on the press). Never
     * fired once here, by its transport or its name: a held step command of a Combined device then
     * stepped once, and a press became a tap. An explicit commandClass still counts (above). */
    if (device_is_home_assistant(dev) || (combined && cmd && device_command_transport(dev, cmd) == DEV_TR_HA))
        return 1;
    if (combined) {
        int tr = device_command_transport(dev, cmd);
        if (tr == DEV_TR_HTTP || tr == DEV_TR_TCP || tr == DEV_TR_MQTT || tr == DEV_TR_MACRO) return 0;
    } else if (dev) {
        if (net_device_kind(dev) != NET_KIND_NONE) return 0;
        const cJSON *dp = cJSON_GetObjectItemCaseSensitive(dev, "plugin");
        const cJSON *dt = cJSON_GetObjectItemCaseSensitive(dev, "type");
        int is_plug = (cJSON_IsString(dp) && dp->valuestring[0]) ||
                      (cJSON_IsString(dt) && strncasecmp(dt->valuestring, "plugin:", 7) == 0);
        if (!is_plug && cmd_class_dev_is_mqtt(dev)) return 0;
    }
    if (cmd) {
        const char *kc = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "keyCode"));
        if (!kc || !kc[0]) kc = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "raw"));
        if (kc && (strncmp(kc, BLE_ADV_KEYCODE_PREFIX, BLE_ADV_KEYCODE_PREFIX_LEN) == 0 ||
                   strncmp(kc, "G:MQTT", 6) == 0)) return 0;
        const char *cname = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "name"));
        if (cmd_class_name_is_fire_once_default(cname)) return 0;
        if (cmd_class_named_in_inputs(dev, cname)) return 0;
    }
    return 1;
}

#endif /* CMD_CLASS_H */
