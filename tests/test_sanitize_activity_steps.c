#include "cJSON.h"
#include "config_sanitize.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

/* No plugins installed: the sanitizer only asks which device types belong to a plugin */

int main(void) {
    printf("[*] Testing sanitize_activity_steps (canonical single 'delay' key, no duplicates)...\n");

    /* 1. Test delay with canonical "delay": 2500 */
    cJSON *steps1 = cJSON_Parse("[{\"type\":\"Delay\",\"deviceId\":\"0\",\"command\":\"\",\"delay\":2500}]");
    assert(steps1 != NULL);
    sanitize_activity_steps(steps1);
    cJSON *s0 = cJSON_GetArrayItem(steps1, 0);
    assert(s0 != NULL);
    cJSON *t0 = cJSON_GetObjectItemCaseSensitive(s0, "type");
    cJSON *d0 = cJSON_GetObjectItemCaseSensitive(s0, "delay");
    assert(t0 && strcmp(t0->valuestring, "Delay") == 0);
    assert(d0 && d0->valueint == 2500);
    /* Verify NO duplicate legacy keys */
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delayMs") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "Delay") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "Duration") == NULL);
    cJSON_Delete(steps1);

    /* 2. Test delay with string representation "delay": "3500" */
    cJSON *steps2 = cJSON_Parse("[{\"type\":\"Delay\",\"delay\":\"3500\"}]");
    assert(steps2 != NULL);
    sanitize_activity_steps(steps2);
    s0 = cJSON_GetArrayItem(steps2, 0);
    assert(s0 != NULL);
    d0 = cJSON_GetObjectItemCaseSensitive(s0, "delay");
    assert(d0 && d0->valueint == 3500);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delayMs") == NULL);
    cJSON_Delete(steps2);

    /* 3. Test Delay type step with default delay when delay is 0 */
    cJSON *steps3 = cJSON_Parse("[{\"type\":\"Delay\"}]");
    assert(steps3 != NULL);
    sanitize_activity_steps(steps3);
    s0 = cJSON_GetArrayItem(steps3, 0);
    assert(s0 != NULL);
    d0 = cJSON_GetObjectItemCaseSensitive(s0, "delay");
    assert(d0 && d0->valueint == 1000);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "Duration") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    cJSON_Delete(steps3);

    /* 4. Test Switched pseudo-step is preserved */
    cJSON *steps4 = cJSON_Parse("[{\"type\":\"Switched\",\"deviceId\":\"0\",\"command\":\"Switched\",\"delay\":0}]");
    assert(steps4 != NULL);
    sanitize_activity_steps(steps4);
    s0 = cJSON_GetArrayItem(steps4, 0);
    assert(s0 != NULL);
    t0 = cJSON_GetObjectItemCaseSensitive(s0, "type");
    cJSON *cmd0 = cJSON_GetObjectItemCaseSensitive(s0, "command");
    assert(t0 && strcmp(t0->valuestring, "Switched") == 0);
    assert(cmd0 && strcmp(cmd0->valuestring, "Switched") == 0);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    cJSON_Delete(steps4);

    /* 5. Test Command step */
    cJSON *steps5 = cJSON_Parse("[{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"PowerOn\"}]");
    assert(steps5 != NULL);
    sanitize_activity_steps(steps5);
    s0 = cJSON_GetArrayItem(steps5, 0);
    assert(s0 != NULL);
    t0 = cJSON_GetObjectItemCaseSensitive(s0, "type");
    cmd0 = cJSON_GetObjectItemCaseSensitive(s0, "command");
    cJSON *dev0 = cJSON_GetObjectItemCaseSensitive(s0, "deviceId");
    assert(t0 && strcmp(t0->valuestring, "Command") == 0);
    assert(cmd0 && strcmp(cmd0->valuestring, "PowerOn") == 0);
    assert(dev0 && strcmp(dev0->valuestring, "3") == 0);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    cJSON_Delete(steps5);

    /* 6. Non-string type/command (null, number, array): no crash, step without a command dropped */
    cJSON *steps6 = cJSON_Parse("[{\"command\":2},{\"type\":null},{\"type\":[],\"command\":{}},"
                                "{\"type\":null,\"command\":\"Mute\",\"deviceId\":\"4\"}]");
    assert(steps6 != NULL);
    sanitize_activity_steps(steps6);
    assert(cJSON_GetArraySize(steps6) == 1);
    s0 = cJSON_GetArrayItem(steps6, 0);
    cmd0 = cJSON_GetObjectItemCaseSensitive(s0, "command");
    assert(cmd0 && strcmp(cmd0->valuestring, "Mute") == 0);
    cJSON_Delete(steps6);

    /* 7. Numeric deviceId is kept as its string form, not replaced by "0" */
    cJSON *steps7 = cJSON_Parse("[{\"type\":\"Command\",\"command\":\"PowerOn\",\"deviceId\":3}]");
    assert(steps7 != NULL);
    sanitize_activity_steps(steps7);
    s0 = cJSON_GetArrayItem(steps7, 0);
    dev0 = cJSON_GetObjectItemCaseSensitive(s0, "deviceId");
    assert(dev0 && cJSON_IsString(dev0) && strcmp(dev0->valuestring, "3") == 0);
    cJSON_Delete(steps7);

    /* 8. Activities are sorted by Display Order (stable; no order goes last) */
    cJSON *acts = cJSON_Parse("{\"activities\":[{\"id\":\"a\",\"name\":\"A\",\"order\":3},{\"id\":\"b\",\"name\":\"B\"},"
                              "{\"id\":\"c\",\"name\":\"C\",\"order\":1},{\"id\":\"d\",\"name\":\"D\",\"order\":3}]}");
    assert(acts != NULL);
    sanitize_activities_json(acts);
    const char *want[] = { "c", "a", "d", "b" };
    cJSON *arr = cJSON_GetObjectItemCaseSensitive(acts, "activities");
    assert(cJSON_GetArraySize(arr) == 4);
    for (int i = 0; i < 4; i++) {
        cJSON *id = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(arr, i), "id");
        assert(id && strcmp(id->valuestring, want[i]) == 0);
    }
    cJSON_Delete(acts);

    /* The fixed value of a step (12.4): a number or a text that fits a stored step is kept, a
     * longer text, an object or a boolean becomes false (the save's check refuses it), null and a
     * Bluetooth step's value go; nothing large is stored */
    {
        char big[4200];
        memset(big, 'z', sizeof(big) - 1);
        big[sizeof(big) - 1] = '\0';
        char json[5000];
        snprintf(json, sizeof(json),
                 "[{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":\"HDMI 2\"},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Dim\",\"value\":0.5},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":\"%s\"},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":{\"a\":1}},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":null},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":\"%.31s\"},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":\"%.32s\"}]",
                 big, big, big);
        cJSON *steps = cJSON_Parse(json);
        assert(steps);
        sanitize_activity_steps(steps);
        assert(cJSON_GetArraySize(steps) == 7);
        const cJSON *v;
        v = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 0), "value");
        assert(cJSON_IsString(v) && strcmp(v->valuestring, "HDMI 2") == 0);
        v = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 1), "value");
        assert(cJSON_IsNumber(v) && v->valuedouble == 0.5);
        assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 2), "value")));
        assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 3), "value")));
        assert(!cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 4), "value"));
        v = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 5), "value");
        assert(cJSON_IsString(v) && strlen(v->valuestring) == 31);
        assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 6), "value")));
        char *out = cJSON_PrintUnformatted(steps);
        assert(out && strlen(out) < 1000);
        free(out);
        cJSON_Delete(steps);
        printf("[+] step values: kept when they fit a stored step, else false, never large\n");
    }
    printf("[+] ALL sanitize_activity_steps tests passed (100%% canonical, zero duplicate keys)!\n");
    return 0;
}
