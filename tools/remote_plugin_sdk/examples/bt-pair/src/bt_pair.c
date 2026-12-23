/* bt-pair: Bluetooth pairing from the remote, in view mode, over the gateway's bt.pair.*
 * services (docs/REMOTE_PLUGINS.md). It is the proof the plan asks for: start, PIN, paired,
 * cancel, time-out and a missing service, each a state below; hng_emu plays the Hub's answers
 * ("hub {...}") on a PC.
 *
 * Opened from a device page (entry "device", HNG_ARGS the device id) it pairs for that device;
 * from Apps it lists the Hub's devices first. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hng_app.h"

enum { S_LOAD, S_PICK, S_STARTING, S_WAITING, S_PIN, S_PAIRED, S_ERROR };

static int state = S_LOAD;
static char device[32], error_key[24];
static int call_list = -1, call_start = -1, call_status = -1, call_pin = -1;
static uint64_t started_ms, poll_ms;
static char devices_json[2048]; /* the items of the device list, already as view items */

static void show(hng_app_t *a) {
    char v[3000];
    switch (state) {
        case S_LOAD:
            snprintf(v, sizeof(v), "{\"title\":\"@title\",\"items\":[{\"type\":\"progress\",\"value\":-1}]}");
            break;
        case S_PICK:
            snprintf(v, sizeof(v), "{\"title\":\"@title\",\"items\":[{\"type\":\"text\",\"text\":\"@pick\"}%s]}",
                     devices_json[0] ? devices_json : ",{\"type\":\"text\",\"text\":\"@none\"}");
            break;
        case S_STARTING:
        case S_WAITING:
            snprintf(v, sizeof(v), "{\"title\":\"@title\",\"items\":[{\"type\":\"text\",\"text\":\"@waiting\"},"
                     "{\"type\":\"progress\",\"value\":-1},{\"type\":\"button\",\"id\":\"cancel\",\"label\":\"@cancel\"}]}");
            break;
        case S_PIN:
            snprintf(v, sizeof(v), "{\"title\":\"@title\",\"items\":[{\"type\":\"text\",\"text\":\"@pin\"},"
                     "{\"type\":\"pin\",\"id\":\"pin\",\"digits\":6},{\"type\":\"button\",\"id\":\"cancel\",\"label\":\"@cancel\"}],"
                     "\"focus\":\"pin\"}");
            break;
        case S_PAIRED:
            snprintf(v, sizeof(v), "{\"title\":\"@title\",\"items\":[{\"type\":\"text\",\"text\":\"@paired\"},"
                     "{\"type\":\"button\",\"id\":\"done\",\"label\":\"@done\"}]}");
            break;
        default:
            snprintf(v, sizeof(v), "{\"title\":\"@title\",\"items\":[{\"type\":\"text\",\"text\":\"@%s\"},"
                     "{\"type\":\"button\",\"id\":\"again\",\"label\":\"@again\"},"
                     "{\"type\":\"button\",\"id\":\"done\",\"label\":\"@done\"}]}", error_key);
            break;
    }
    hng_view(a, v);
}

static void fail(hng_app_t *a, const char *key) {
    snprintf(error_key, sizeof(error_key), "%s", key);
    state = S_ERROR;
    show(a);
}

/* The answer's error, as one of the locale keys */
static void fail_from(hng_app_t *a, const char *answer) {
    long code = hng_json_num(answer, "code", 500);
    fail(a, code == 404 ? "missing" : code == 403 ? "denied" : "failed");
}

static void start(hng_app_t *a) {
    char args[96];
    snprintf(args, sizeof(args), "{\"deviceId\":\"%s\",\"profile\":\"keyboard\"}", device);
    call_start = hng_hub_call(a, "bt.pair.start", args);
    state = S_STARTING;
    started_ms = poll_ms = hng_now_ms();
    show(a);
}

static void cancel(hng_app_t *a) {
    hng_hub_call(a, "bt.pair.stop", NULL);
    if (state == S_PIN) hng_hub_call(a, "bt.pair.pin", "{\"cancel\":true}");
}

/* devices.list's answer -> view items: {"type":"item","id":"<id>","label":"<name>"} */
static void take_devices(const char *answer) {
    devices_json[0] = '\0';
    const char *p = strstr(answer, "\"devices\":[");
    size_t used = 0;
    while (p && (p = strstr(p, "{\"id\":\"")) != NULL) {
        char id[32] = "", name[64] = "";
        hng_json_str(p, "id", id, sizeof(id));
        hng_json_str(p, "name", name, sizeof(name));
        p++;
        if (!id[0] || strchr(name, '"') || strchr(name, '\\')) continue;
        int n = snprintf(devices_json + used, sizeof(devices_json) - used,
                         ",{\"type\":\"item\",\"id\":\"%s\",\"label\":\"%s\"}", id, name);
        if (n < 0 || (size_t)n >= sizeof(devices_json) - used) break;
        used += (size_t)n;
    }
}

static void on_answer(hng_app_t *a, const char *json) {
    long id = hng_json_num(json, "id", -1);
    if (id == call_list) {
        if (!hng_json_ok(json)) return fail_from(a, json);
        take_devices(json);
        state = S_PICK;
        show(a);
    } else if (id == call_start) {
        if (!hng_json_ok(json)) return fail_from(a, json);
        state = S_WAITING;
        show(a);
    } else if (id == call_status && (state == S_WAITING || state == S_PIN)) {
        if (!hng_json_ok(json)) return;
        char pin_state[16] = "";
        /* hub_btstack's pin.state "waiting": a host asks for a code */
        const char *pin = strstr(json, "\"pin\":{");
        if (pin) hng_json_str(pin, "state", pin_state, sizeof(pin_state));
        if (strcmp(pin_state, "waiting") == 0 && state != S_PIN) {
            state = S_PIN;
            show(a);
        } else if (strstr(json, "\"pairing\":false") && strstr(json, "\"hosts\":[{")) {
            state = S_PAIRED;
            show(a);
        }
    } else if (id == call_pin && !hng_json_ok(json)) {
        fail_from(a, json);
    }
}

static void on_view(hng_app_t *a, const char *json) {
    char ev[16] = "", id[32] = "", value[24] = "";
    hng_json_str(json, "event", ev, sizeof(ev));
    hng_json_str(json, "id", id, sizeof(id));
    if (strcmp(ev, "back") == 0) {
        if (state == S_STARTING || state == S_WAITING || state == S_PIN) {
            cancel(a);
            state = device[0] && strcmp(getenv("HNG_ENTRY") ? getenv("HNG_ENTRY") : "", "device") == 0 ? S_ERROR : S_PICK;
            if (state == S_ERROR) snprintf(error_key, sizeof(error_key), "failed");
            show(a);
        } else {
            hng_close(a);
            exit(0);
        }
    } else if (strcmp(ev, "pin") == 0) {
        hng_json_str(json, "value", value, sizeof(value));
        char args[48];
        snprintf(args, sizeof(args), "{\"pin\":\"%s\"}", value);
        call_pin = hng_hub_call(a, "bt.pair.pin", args);
        state = S_WAITING;
        show(a);
    } else if (strcmp(ev, "select") == 0) {
        if (strcmp(id, "cancel") == 0) {
            cancel(a);
            state = S_PICK;
            show(a);
        } else if (strcmp(id, "done") == 0) {
            hng_close(a);
            exit(0);
        } else if (strcmp(id, "again") == 0) {
            if (device[0]) start(a);
        } else if (state == S_PICK) {
            snprintf(device, sizeof(device), "%s", id);
            start(a);
        }
    }
}

int main(int argc, char **argv) {
    if (hng_check(argc, argv)) return 0;
    hng_app_t app;
    if (hng_open(&app) != 0) return 1;
    if (app.entry && strcmp(app.entry, "device") == 0 && app.args && app.args[0]) {
        snprintf(device, sizeof(device), "%s", app.args);
        start(&app);
    } else {
        call_list = hng_hub_call(&app, "devices.list", NULL);
        show(&app);
    }
    for (;;) {
        hng_event_t ev;
        int r = hng_poll(&app, &ev, 200);
        if (r < 0 || ev.type == HNG_EV_STOP) break;
        if (ev.type == HNG_EV_HUB) on_answer(&app, ev.json);
        else if (ev.type == HNG_EV_VIEW) on_view(&app, ev.json);
        else if (ev.type == HNG_EV_RESUME) show(&app);
        uint64_t now = hng_now_ms();
        if (state == S_WAITING || state == S_PIN) {
            if (now - started_ms > 120000) {
                cancel(&app);
                fail(&app, "timeout");
            } else if (now - poll_ms >= 2000) {
                poll_ms = now;
                call_status = hng_hub_call(&app, "bt.pair.status", NULL);
            }
        }
    }
    hng_close(&app);
    return 0;
}
