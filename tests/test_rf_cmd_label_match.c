/* A remote names the command of a device's page it sends (RF_MSG_DEVICE_CMD_INDEX): the name
   of a plain command, the label of a HomeAssistant command, which is what the push sent for it
   (docs/HARMONY_RF_PROTOCOL.md 5.3). rf_device_cmd_matches_prefix takes what was sent. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rf_keymap.h"

int g_log_level = 3;
volatile bool g_running = true;
uint64_t get_monotonic_ms(void) { return 0; }
void mark_remote_slot_active(uint8_t slot) { (void)slot; }
bool is_companion_slot(uint8_t slot) { (void)slot; return false; }
bool rf_slot_keeps_pushed_map(uint8_t slot) { (void)slot; return true; }
bool is_smart_keyboard_slot(uint8_t slot) { (void)slot; return false; }
void rf_note_slot_family(uint8_t slot, remote_model_t family) { (void)slot; (void)family; }
int http_post_local(int port, const char *path, const char *body) { (void)port; (void)path; (void)body; return 200; }

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } } while (0)

int main(void) {
    cJSON *hadev = cJSON_Parse("{\"id\":\"2\",\"type\":\"HomeAssistant\",\"ha\":{\"key\":\"k\"}}");
    cJSON *keyless = cJSON_Parse("{\"id\":\"3\",\"type\":\"HomeAssistant\"}");
    cJSON *tv = cJSON_Parse("{\"id\":\"1\",\"type\":\"IR\"}");
    cJSON *cmd = cJSON_Parse("{\"id\":\"c_1\",\"name\":\"PowerToggle\",\"label\":\"Toggle\",\"transport\":\"ha\"}");
    cJSON *plain = cJSON_Parse("{\"id\":\"c_2\",\"name\":\"VolumeUp\"}");
    cJSON *str = cJSON_CreateString("Mute");
    cJSON *empty_lbl = cJSON_Parse("{\"name\":\"PowerOn\",\"label\":\"\"}");

    CHECK(rf_is_ha_device(hadev) && !rf_is_ha_device(keyless) && !rf_is_ha_device(tv) && !rf_is_ha_device(NULL),
          "a HomeAssistant device has ha.key");
    CHECK(rf_device_cmd_matches_prefix(hadev, cmd, "Toggle"), "HA command found by its label");
    CHECK(!rf_device_cmd_matches_prefix(hadev, cmd, "PowerToggle"), "HA command with a label: not by its name");
    CHECK(!rf_device_cmd_matches_prefix(hadev, cmd, "On"), "another label does not match");
    CHECK(rf_device_cmd_matches_prefix(hadev, plain, "VolumeUp"), "HA command without a label: by its name");
    CHECK(rf_device_cmd_matches_prefix(hadev, empty_lbl, "PowerOn"), "HA command with an empty label: by its name");
    CHECK(!rf_device_cmd_matches_prefix(hadev, empty_lbl, ""), "an empty label matches no empty prefix");
    CHECK(rf_device_cmd_matches_prefix(tv, cmd, "PowerToggle") && !rf_device_cmd_matches_prefix(tv, cmd, "Toggle"),
          "another device: by the name, not by a label");
    CHECK(rf_device_cmd_matches_prefix(keyless, cmd, "PowerToggle") && !rf_device_cmd_matches_prefix(keyless, cmd, "Toggle"),
          "a HomeAssistant device without ha.key is sent by name: by the name");
    CHECK(rf_device_cmd_matches_prefix(tv, plain, "VolumeUp"), "plain command by name");
    CHECK(!rf_device_cmd_matches_prefix(tv, plain, "Toggle"), "plain command, other name");
    CHECK(rf_device_cmd_matches_prefix(tv, str, "Mute"), "command given as a string");
    CHECK(!rf_device_cmd_matches_prefix(hadev, NULL, "Toggle"), "no command");

    cJSON_Delete(hadev); cJSON_Delete(keyless); cJSON_Delete(tv);
    cJSON_Delete(cmd); cJSON_Delete(plain); cJSON_Delete(str); cJSON_Delete(empty_lbl);
    if (fails) return 1;
    printf("test_rf_cmd_label_match: all checks passed\n");
    return 0;
}
