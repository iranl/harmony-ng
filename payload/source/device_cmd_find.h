#ifndef DEVICE_CMD_FIND_H
#define DEVICE_CMD_FIND_H

/* The command of a device that a press sends: find_device_command(), shared by hub_daemon's
 * sender (hw_action.c) and hub_rf, which shows that command's icon on the remote
 * (rf_config_push.c). One function, so the icon is always the one of the command sent. */

#include "cJSON.h"
#include "net_device.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

/* The other name a remote key may be saved under (a device with "Select" and no "OK") */
static inline const char *command_alt_name(const char *command) {
    static const char *const pairs[][2] = {
        {"OK", "Select"},   {"Select", "OK"},     {"Enter", "Select"},      {"Back", "Return"},
        {"Return", "Back"}, {"Stop", "Pause"},    {"ChannelUp", "PageUp"},  {"ChannelDown", "PageDown"},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        if (strcasecmp(command, pairs[i][0]) == 0) return pairs[i][1];
    }
    return NULL;
}

static inline int cmd_same_slot_local(const cJSON *dev, const cJSON *a, const cJSON *b) {
    if (!a || !b) return 0;
    if (!device_is_combined(dev)) return 1;
    int ta = device_command_transport(dev, a);
    int tb = device_command_transport(dev, b);
    if (ta != tb) return 0;
    if (ta == DEV_TR_PLUGIN) {
        char pa[64] = {0}, pb[64] = {0};
        int ha = device_command_plugin_id(dev, a, pa, sizeof(pa));
        int hb = device_command_plugin_id(dev, b, pb, sizeof(pb));
        if (ha && hb && strcmp(pa, pb) != 0) return 0;
    }
    return 1;
}

/* Look up a command on dev by command_id (exact "id", falling back to command name if stale),
 * else by command name (exact, strcasecmp, or command_alt_name), optionally filtered by
 * transport and plugin_id. When strict_ambig != 0 and multiple commands in different
 * (transport, plugin) slots match by name, sets *ambiguous_out = 1 and returns NULL. */
static inline cJSON *find_device_command(const cJSON *dev, const char *command_id, const char *command,
                                  const char *transport, const char *plugin_id_filter,
                                  int strict_ambig, int *ambiguous_out) {
    if (ambiguous_out) *ambiguous_out = 0;
    if (!dev) return NULL;
    cJSON *cmds = cJSON_GetObjectItemCaseSensitive(dev, "commands");
    if (!cJSON_IsArray(cmds)) return NULL;

    if (command_id && command_id[0]) {
        cJSON *c = NULL;
        cJSON_ArrayForEach(c, cmds) {
            const cJSON *cid = cJSON_GetObjectItemCaseSensitive(c, "id");
            if (cJSON_IsString(cid) && strcmp(cid->valuestring, command_id) == 0) return c;
        }
        if (!command || !command[0]) return NULL;
        printf("[!] Command id '%s' not found; falling back to name '%s'\n", command_id, command);
    }
    if (!command || !command[0]) return NULL;

    int tr_filter = (transport && transport[0]) ? device_command_transport_bit(transport) : 0;
    if (transport && transport[0] && !tr_filter) return NULL;
    int has_plug_filter = (plugin_id_filter && plugin_id_filter[0]);
    int combined = device_is_combined(dev);
    const char *alt = command_alt_name(command);

    cJSON *first_exact = NULL;
    cJSON *exact_match = NULL;
    int diff_slot_exact = 0;
    cJSON *first_alt = NULL;
    cJSON *alt_match = NULL;
    int diff_slot_alt = 0;

    cJSON *c = NULL;
    cJSON_ArrayForEach(c, cmds) {
        if (combined && tr_filter && device_command_transport(dev, c) != tr_filter) continue;
        if (has_plug_filter) {
            if (combined && device_command_transport(dev, c) != DEV_TR_PLUGIN) continue;
            char cpid[64] = {0};
            if (!device_command_plugin_id(dev, c, cpid, sizeof(cpid)) ||
                strcmp(cpid, plugin_id_filter) != 0) continue;
        }
        cJSON *cn = cJSON_GetObjectItemCaseSensitive(c, "name");
        if (!cJSON_IsString(cn) || !cn->valuestring) continue;
        if (strcasecmp(cn->valuestring, command) == 0) {
            if (!first_exact) first_exact = c;
            else if (!cmd_same_slot_local(dev, first_exact, c)) diff_slot_exact = 1;
            if (!exact_match) exact_match = c;
        } else if (alt && strcasecmp(cn->valuestring, alt) == 0) {
            if (!first_alt) first_alt = c;
            else if (!cmd_same_slot_local(dev, first_alt, c)) diff_slot_alt = 1;
            if (!alt_match) alt_match = c;
        }
    }

    if (first_exact) {
        if (strict_ambig && diff_slot_exact) {
            if (ambiguous_out) *ambiguous_out = 1;
            return NULL;
        }
        return exact_match;
    }
    if (strict_ambig && diff_slot_alt) {
        if (ambiguous_out) *ambiguous_out = 1;
        return NULL;
    }
    return alt_match;
}

#endif
