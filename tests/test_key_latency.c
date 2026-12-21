/*
 * test_key_latency.c - the statistics behind GET /api/latency (payload/source/key_latency.c):
 * one group per path and transport, the phases rf, send and total from a key's times, min and
 * max over every key, p50 and p95 over the last KEY_LATENCY_WINDOW keys, the newest keys first
 * in "recent", a key without "dts" (an older hub_rf), keys that carry no trace, and the reset.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "key_latency.h"

static key_trace_t trace(uint64_t rx, uint64_t disp, uint64_t daemon, int path, const char *button) {
    key_trace_t t;
    memset(&t, 0, sizeof(t));
    t.rx_ms = rx;
    t.disp_ms = disp;
    t.daemon_ms = daemon;
    t.path = (uint8_t)path;
    snprintf(t.button, sizeof(t.button), "%s", button);
    return t;
}

static cJSON *group(cJSON *root, const char *path, const char *transport) {
    cJSON *g = NULL;
    cJSON_ArrayForEach(g, cJSON_GetObjectItemCaseSensitive(root, "groups")) {
        if (strcmp(cJSON_GetObjectItemCaseSensitive(g, "path")->valuestring, path) == 0 &&
            strcmp(cJSON_GetObjectItemCaseSensitive(g, "transport")->valuestring, transport) == 0)
            return g;
    }
    return NULL;
}

static double num(cJSON *g, const char *phase, const char *field) {
    cJSON *p = phase ? cJSON_GetObjectItemCaseSensitive(g, phase) : g;
    cJSON *v = cJSON_GetObjectItemCaseSensitive(p, field);
    assert(v && cJSON_IsNumber(v));
    return v->valuedouble;
}

static int is_null(cJSON *g, const char *phase, const char *field) {
    return cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(g, phase), field));
}

int main(void) {
    /* 1. Empty: six groups (fast, disambiguated x ir, bt, ip), nothing counted */
    cJSON *root = key_latency_json(1000);
    assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(root, "groups")) == 6);
    assert(num(root, NULL, "window") == KEY_LATENCY_WINDOW);
    cJSON *g = group(root, "fast", "ir");
    assert(g && num(g, NULL, "count") == 0 && is_null(g, "total", "p50"));
    assert(group(root, "disambiguated", "ip") != NULL);
    cJSON_Delete(root);
    printf("[+] 1. six empty groups\n");

    /* 2. One fast infrared key: rf 4 ms, send 11 ms (channel 1), total 15 ms */
    key_trace_t t = trace(10000, 10004, 10005, KEY_PATH_FAST, "VolumeUp");
    key_latency_record(&t, KEY_TRANSPORT_IR, 10015);
    root = key_latency_json(10115);
    g = group(root, "fast", "ir");
    assert(num(g, NULL, "count") == 1);
    assert(num(g, "rf", "min") == 4 && num(g, "rf", "max") == 4 && num(g, "rf", "p50") == 4);
    assert(num(g, "send", "p95") == 11);
    assert(num(g, "total", "min") == 15 && num(g, "total", "max") == 15);
    cJSON *r = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(g, "recent"), 0);
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(r, "button")->valuestring, "VolumeUp") == 0);
    assert(num(r, NULL, "channel") == 1 && num(r, NULL, "total") == 15 && num(r, NULL, "ageMs") == 100);
    assert(num(group(root, "disambiguated", "ir"), NULL, "count") == 0);
    assert(num(group(root, "fast", "bt"), NULL, "count") == 0);
    cJSON_Delete(root);
    printf("[+] 2. one fast infrared key: its three phases\n");

    /* 3. Path and transport pick the group; no trace, a bad transport or path count nowhere */
    t = trace(20000, 20500, 20501, KEY_PATH_DISAMBIG, "Mute");
    key_latency_record(&t, KEY_TRANSPORT_BT, 20510);
    t = trace(30000, 30002, 30003, KEY_PATH_FAST, "Power");
    key_latency_record(&t, KEY_TRANSPORT_IP, 30040);
    t = trace(0, 1, 2, KEY_PATH_FAST, "none");
    key_latency_record(&t, KEY_TRANSPORT_IR, 5);
    t = trace(40000, 40001, 40002, KEY_PATH_FAST, "bad");
    key_latency_record(&t, KEY_TRANSPORT_COUNT, 40005);
    t.path = KEY_PATH_COUNT;
    key_latency_record(&t, KEY_TRANSPORT_IR, 40005);
    key_latency_record(NULL, KEY_TRANSPORT_IR, 40005);
    root = key_latency_json(40010);
    g = group(root, "disambiguated", "bt");
    assert(num(g, NULL, "count") == 1 && num(g, "rf", "max") == 500 && num(g, "send", "max") == 10);
    g = group(root, "fast", "ip");
    assert(num(g, NULL, "count") == 1 && num(g, "total", "max") == 40);
    assert(num(group(root, "fast", "ir"), NULL, "count") == 1);
    cJSON_Delete(root);
    printf("[+] 3. groups by path and transport, untraced keys left out\n");

    /* 4. An older hub_rf sends no "dts": total only, rf and send unknown */
    key_latency_reset();
    t = trace(50000, 0, 50003, KEY_PATH_FAST, "Old");
    key_latency_record(&t, KEY_TRANSPORT_IR, 50020);
    root = key_latency_json(50020);
    g = group(root, "fast", "ir");
    assert(num(g, NULL, "count") == 1 && num(g, "total", "p50") == 20);
    assert(num(g, "rf", "count") == 0 && is_null(g, "rf", "min") && is_null(g, "send", "p95"));
    r = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(g, "recent"), 0);
    assert(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(r, "rf")) && num(r, NULL, "total") == 20);
    cJSON_Delete(root);
    printf("[+] 4. a key without dts: total only\n");

    /* 5. Percentiles over the window, min and max over every key, recent newest first */
    key_latency_reset();
    for (int i = 1; i <= 100; i++) { /* totals 1..100 ms; the window keeps 37..100 */
        t = trace(100000, 100000, 100000, KEY_PATH_FAST, "K");
        snprintf(t.button, sizeof(t.button), "K%d", i);
        key_latency_record(&t, KEY_TRANSPORT_IR, 100000 + (uint64_t)i);
    }
    root = key_latency_json(200000);
    g = group(root, "fast", "ir");
    assert(num(g, NULL, "count") == 100);
    assert(num(g, "total", "min") == 1 && num(g, "total", "max") == 100);
    /* window 37..100 (64 keys): nearest rank 32 -> 68, rank 61 -> 97 */
    assert(num(g, "total", "p50") == 68);
    assert(num(g, "total", "p95") == 97);
    cJSON *rec = cJSON_GetObjectItemCaseSensitive(g, "recent");
    assert(cJSON_GetArraySize(rec) == KEY_LATENCY_RECENT);
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(rec, 0), "button")->valuestring, "K100") == 0);
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(rec, 7), "button")->valuestring, "K93") == 0);
    cJSON_Delete(root);
    printf("[+] 5. p50/p95 over the last %d keys, min/max over all, recent newest first\n", KEY_LATENCY_WINDOW);

    /* 6. Stale keys and the reset */
    key_latency_note_stale();
    key_latency_note_stale();
    root = key_latency_json(200000);
    assert(num(root, NULL, "stale") == 2);
    cJSON_Delete(root);
    key_latency_reset();
    root = key_latency_json(200000);
    assert(num(root, NULL, "stale") == 0);
    g = group(root, "fast", "ir");
    assert(num(g, NULL, "count") == 0 && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(g, "recent")) == 0);
    cJSON_Delete(root);
    printf("[+] 6. stale count and reset\n");

    printf("[+] test_key_latency passed\n");
    return 0;
}
