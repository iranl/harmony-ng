#ifndef DEVICE_COMBINE_H
#define DEVICE_COMBINE_H

#include <stddef.h>

#include "cJSON.h"

/* Combining devices into one new Combined device (docs/API.md 3.11): the device itself, and the
 * rewrite of everything that named the old ones (activities, other devices, remote maps, the web
 * remote layouts). Pure: these work on JSON trees; http_api_device_combine.c reads and writes the
 * files. */

#define COMBINE_SOURCES_MAX 8
#define COMBINE_NAME_MAX 63

/* A device of one transport turned into the combined form: its transport is listed, its HTTP or
 * TCP connection moves into "http" / "tcp", each command is marked with the transport (old_tr:
 * DEV_TR_*). Also used by device-save when a device becomes combined (3.10). */
void device_combined_convert(cJSON *dev, int old_tr);

/* The new device from the sources (ids, in order: the first one's settings lead), with id new_id
 * and name. maps (an array of the remote maps, or NULL): the source whose number keys an activity
 * uses there (numpadDevice) keeps its command names. single_tr gives the DEV_TR_* of a device that is not combined (the sender's
 * choice). *remap gets what the rewrite needs: per source id, each command's old and new name and
 * id. *inputs: per source id, each old input name -> {"name", "command"} on the new device
 * (device_combine_move_inputs). The new device powers each source that is not always on by its
 * own sequence or power command, one after the other. NULL with err when the sources cannot be
 * combined: fewer than 2 or more than COMBINE_SOURCES_MAX, one twice, one missing, a Home
 * Assistant device, two that need the one connection a device has of a kind (Bluetooth, HTTP,
 * TCP, MQTT, or the same plugin), one with an input menu and another with inputs, more than
 * DEVICE_INPUTS_MAX inputs, a first one with a state source and another with a power toggle, or
 * activities that use the number keys of two of them. */
cJSON *device_combine_build(const cJSON *devices, const cJSON *sources, const cJSON *maps, const char *new_id,
                            const char *name, int (*single_tr)(const cJSON *dev), cJSON **remap, cJSON **inputs,
                            char *err, size_t err_sz);

/* The commands renamed because another source had one of that name on the same transport:
 * [{"deviceId", "from", "to"}] (the caller frees it) */
cJSON *device_combine_renamed(const cJSON *remap);

/* Every reference to a source in tree (an activity list, a device list, the new device's own
 * sequences): "deviceId", "targetDevice", "numpadDevice", "deviceIds" and "deviceOrder" name new_id, and a step
 * or binding's "command" / "commandId" / "transport" / "plugin" follow the remap. Returns how many
 * references changed. */
int device_combine_rewrite(cJSON *tree, const cJSON *remap, const char *new_id);

/* Before the rewrite: the engine leaves a device's own power out when the activity's start or stop
 * sequence powers it, and after the combine that is so for every source. So where a sequence powers
 * one source, the power steps of the other sources that are not always on and that it does not power
 * go into it, also of those the activity did not use: it uses the whole new device now. At the start
 * first, their waits and warm-up in the "delay" of the power steps; at the stop last, before a
 * Switched step. The Power Off activity (-1) stays as it is. devices: the list with the sources.
 * Returns how many sequences changed. */
int device_combine_add_power(cJSON *act, const cJSON *devices, const cJSON *remap);

/* -1 with err when the first source has a state source and an activity of acts (a list) powers
 * another source with a toggle: that state would decide whether the toggle is sent. Else 0. */
int device_combine_toggle_conflict(const cJSON *acts, const cJSON *devices, const cJSON *remap,
                                   char *err, size_t err_sz);

/* An activity's inputTargets (device ids as keys) moved to new_id: the first source's target stays
 * one (inputs as device_combine_build made it); another source's becomes a start step before the
 * Switched marker; one that names an input its device no longer has goes. Returns how many changed. */
int device_combine_move_inputs(cJSON *act, const cJSON *inputs, const char *new_id);

/* Before the rewrite: the input names that steps of tree look for in a source's state get the name the
 * input has on the new device (inputs as device_combine_build made it): the "value" of an If step's
 * condition and a step's "verify". Returns how many changed. */
int device_combine_rename_inputs(cJSON *tree, const cJSON *inputs);

/* A remote map (remote_slot<N>_map.json, bt_remote_map.json): the references as above, the
 * sources' own pages ("devices"/<id>) merged into one for new_id (the first source's key wins),
 * and the keyboard targets of the Bluetooth map. Returns how many things changed. */
int device_combine_rewrite_map(cJSON *map, const cJSON *remap, const char *new_id);

/* The web remote layouts (web_remote_layouts.json): the buttons as above, and the first source's
 * "device_<id>" and "web_device_<id>" layouts become the new device's (the others go). */
int device_combine_rewrite_layouts(cJSON *root, const cJSON *remap, const char *new_id);

#endif
