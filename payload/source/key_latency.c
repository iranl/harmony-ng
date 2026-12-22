/* Latency of the keys of RF remotes (key_latency.h, docs/API.md 1.13) */
#include "key_latency.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { PH_RF = 0, PH_SEND, PH_TOTAL, PH_COUNT };
static const char *const s_phase_names[PH_COUNT] = { "rf", "send", "total" };
static const char *const s_path_names[KEY_PATH_COUNT] = { "fast", "disambiguated" };
static const char *const s_transport_names[KEY_TRANSPORT_COUNT] = { "ir", "bt", "ip" };

typedef struct {
    int32_t ph[PH_COUNT]; /* ms, -1 = unknown (no "dts" from an older hub_rf) */
    int32_t channel;      /* hub_rf's hand-over -> hub_daemon took it, -1 = unknown */
    uint64_t at_ms;       /* when the command started */
    char button[24];
} lat_sample_t;

typedef struct {
    uint32_t keys;
    uint32_t n[PH_COUNT]; /* keys with this phase known */
    uint32_t min[PH_COUNT];
    uint32_t max[PH_COUNT];
    lat_sample_t ring[KEY_LATENCY_WINDOW];
    unsigned head; /* next slot of ring */
    unsigned filled;
} lat_group_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static lat_group_t s_groups[KEY_PATH_COUNT][KEY_TRANSPORT_COUNT];
static uint32_t s_stale;

static int32_t span(uint64_t from, uint64_t to) {
    if (!from || !to) return -1;
    if (to <= from) return 0;
    uint64_t d = to - from;
    return d > 0x7fffffffULL ? 0x7fffffff : (int32_t)d;
}

void key_latency_record(const key_trace_t *t, int transport, uint64_t start_ms) {
    if (!t || !t->rx_ms || !start_ms || t->path >= KEY_PATH_COUNT || transport < 0 ||
        transport >= KEY_TRANSPORT_COUNT)
        return;
    lat_sample_t s;
    memset(&s, 0, sizeof(s));
    s.ph[PH_RF] = span(t->rx_ms, t->disp_ms);
    s.ph[PH_SEND] = span(t->disp_ms, start_ms);
    s.ph[PH_TOTAL] = span(t->rx_ms, start_ms);
    s.channel = span(t->disp_ms, t->daemon_ms);
    s.at_ms = start_ms;
    memcpy(s.button, t->button, sizeof(s.button));
    s.button[sizeof(s.button) - 1] = '\0';

    pthread_mutex_lock(&s_lock);
    lat_group_t *g = &s_groups[t->path][transport];
    g->keys++;
    for (int p = 0; p < PH_COUNT; p++) {
        if (s.ph[p] < 0) continue;
        uint32_t v = (uint32_t)s.ph[p];
        if (!g->n[p] || v < g->min[p]) g->min[p] = v;
        if (!g->n[p] || v > g->max[p]) g->max[p] = v;
        g->n[p]++;
    }
    g->ring[g->head] = s;
    g->head = (g->head + 1) % KEY_LATENCY_WINDOW;
    if (g->filled < KEY_LATENCY_WINDOW) g->filled++;
    pthread_mutex_unlock(&s_lock);
}

void key_latency_note_stale(void) {
    pthread_mutex_lock(&s_lock);
    s_stale++;
    pthread_mutex_unlock(&s_lock);
}

void key_latency_reset(void) {
    pthread_mutex_lock(&s_lock);
    memset(s_groups, 0, sizeof(s_groups));
    s_stale = 0;
    pthread_mutex_unlock(&s_lock);
}

static int cmp_i32(const void *a, const void *b) {
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}

/* Nearest rank of the sorted values v[0..n-1] */
static int32_t pct(const int32_t *v, unsigned n, unsigned p) {
    unsigned rank = (p * n + 99) / 100;
    if (rank < 1) rank = 1;
    return v[rank - 1];
}

static void add_ms(cJSON *o, const char *name, int32_t v) {
    if (v < 0) cJSON_AddNullToObject(o, name);
    else cJSON_AddNumberToObject(o, name, v);
}

static cJSON *group_json(const lat_group_t *g, int path, int transport, uint64_t now_ms) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddStringToObject(o, "path", s_path_names[path]);
    cJSON_AddStringToObject(o, "transport", s_transport_names[transport]);
    cJSON_AddNumberToObject(o, "count", g->keys);
    for (int p = 0; p < PH_COUNT; p++) {
        cJSON *ph = cJSON_AddObjectToObject(o, s_phase_names[p]);
        if (!ph) continue;
        int32_t win[KEY_LATENCY_WINDOW];
        unsigned n = 0;
        for (unsigned i = 0; i < g->filled; i++)
            if (g->ring[i].ph[p] >= 0) win[n++] = g->ring[i].ph[p];
        cJSON_AddNumberToObject(ph, "count", g->n[p]);
        if (!g->n[p] || !n) {
            cJSON_AddNullToObject(ph, "min");
            cJSON_AddNullToObject(ph, "p50");
            cJSON_AddNullToObject(ph, "p95");
            cJSON_AddNullToObject(ph, "max");
            continue;
        }
        qsort(win, n, sizeof(win[0]), cmp_i32);
        cJSON_AddNumberToObject(ph, "min", g->min[p]);
        cJSON_AddNumberToObject(ph, "p50", pct(win, n, 50));
        cJSON_AddNumberToObject(ph, "p95", pct(win, n, 95));
        cJSON_AddNumberToObject(ph, "max", g->max[p]);
    }
    cJSON *recent = cJSON_AddArrayToObject(o, "recent");
    for (unsigned k = 0; recent && k < g->filled && k < KEY_LATENCY_RECENT; k++) {
        const lat_sample_t *s = &g->ring[(g->head + KEY_LATENCY_WINDOW - 1 - k) % KEY_LATENCY_WINDOW];
        cJSON *r = cJSON_CreateObject();
        if (!r) break;
        cJSON_AddStringToObject(r, "button", s->button);
        add_ms(r, "rf", s->ph[PH_RF]);
        add_ms(r, "channel", s->channel);
        add_ms(r, "send", s->ph[PH_SEND]);
        add_ms(r, "total", s->ph[PH_TOTAL]);
        cJSON_AddNumberToObject(r, "ageMs", (double)(now_ms > s->at_ms ? now_ms - s->at_ms : 0));
        cJSON_AddItemToArray(recent, r);
    }
    return o;
}

cJSON *key_latency_json(uint64_t now_ms) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    pthread_mutex_lock(&s_lock);
    cJSON_AddNumberToObject(o, "window", KEY_LATENCY_WINDOW);
    cJSON_AddNumberToObject(o, "stale", s_stale);
    cJSON *groups = cJSON_AddArrayToObject(o, "groups");
    for (int p = 0; groups && p < KEY_PATH_COUNT; p++) {
        for (int t = 0; t < KEY_TRANSPORT_COUNT; t++) {
            cJSON *g = group_json(&s_groups[p][t], p, t, now_ms);
            if (g) cJSON_AddItemToArray(groups, g);
        }
    }
    pthread_mutex_unlock(&s_lock);
    return o;
}
