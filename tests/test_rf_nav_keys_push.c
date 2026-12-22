/* Navigation keys on the Hub side, with the real hub_rf sources (main renamed), /dev/rfspi a
 * socket pair whose radio thread ACKs every frame, and the RF API on a test port:
 * - the config push sends each context's navKeys in RF_MSG_ACT_FLAGS (RF_ACT_FLAG_NAV_KEYS, six
 *   big-endian codes in payload[13..24], a 25-byte frame), "-1" falling back to "default"; an
 *   entry without keys and options sends no frame; a remote without RF_CAP_ACT_UI_OPTS gets none;
 * - its RF_MSG_SETTINGS_PUSH carries the mode in payload[23] (RF_NAV_KEYS_PER_ACTIVITY with keys,
 *   the home layout then the list; RF_NAV_KEYS_NONE without, and always to a remote that does not
 *   report RF_CAP_NAV_KEYS, which reads any value but 0 as the old switch), rf_build_settings_push_ex keeps
 *   0..2 and sends 0 for anything else;
 * - a settings backup reporting RF_NAV_KEYS_LEGACY gives a map without keys the old keys (and
 *   bumps the config version), leaves a map with keys alone, and stores no physicalNav field;
 * - GET /api/rf/remote-config adds navKeysActive; a POST of physicalNavEnabled true gives a map
 *   without keys the old keys and stores no physicalNav field, the layout then the list;
 * - rf_nav_migrate_at_start() (hub_rf's start) migrates the switch and raises the config version;
 *   with a map that cannot be read the switch stays through the start, the remote's backup and a
 *   save of the settings, nothing raises the config version, and a later start migrates it. */
#undef main
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "rf_state.h"
#include "rf_spi.h"
#include "rf_sync.h"
#include "rf_api.h"
#include "rf_config_push.h"

#define MAX_SEEN 64
typedef struct {
    int slot;
    uint8_t msg;
    uint8_t len;
    uint8_t p[25];
} seen_t;

static int s_radio_fd = -1;
static volatile int s_stop;
static seen_t s_seen[MAX_SEEN];
static int s_seen_count;
static int s_fail;
#define CHECK(cond, msg) do { if (!(cond)) { printf("[-] %s\n", msg); s_fail = 1; } else printf("[+] %s\n", msg); } while (0)

static void *radio_worker(void *arg) {
    (void)arg;
    uint8_t buf[64];
    while (!s_stop) {
        ssize_t n = recv(s_radio_fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        if (n >= 30 && buf[0] == 0x12) {
            if ((buf[3] == RF_MSG_ACT_FLAGS || buf[3] == RF_MSG_SETTINGS_PUSH) && s_seen_count < MAX_SEEN) {
                seen_t *s = &s_seen[s_seen_count++];
                s->slot = buf[1] & 0x0F;
                s->msg = buf[3];
                memcpy(s->p, &buf[5], 25);
            }
            usleep(500);
            rf_signal_ack(buf[2] & 0x0F, 0, NULL);
        }
    }
    return NULL;
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    static char buf[16384];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

static void run_push(void) {
    s_seen_count = 0;
    s_stop = 0;
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) { perror("socketpair"); exit(1); }
    g_rf_fd = sv[0];
    s_radio_fd = sv[1];
    pthread_t th;
    pthread_create(&th, NULL, radio_worker, NULL);
    config_push_worker(NULL);
    s_stop = 1;
    shutdown(sv[0], SHUT_RDWR);
    pthread_join(th, NULL);
    close(sv[0]);
    close(sv[1]);
}

/* The RF_MSG_ACT_FLAGS frame slot got for ctx, or NULL */
static const seen_t *act_flags(int slot, const char *ctx) {
    for (int i = 0; i < s_seen_count; i++)
        if (s_seen[i].slot == slot && s_seen[i].msg == RF_MSG_ACT_FLAGS && strncmp((const char *)s_seen[i].p, ctx, 12) == 0)
            return &s_seen[i];
    return NULL;
}

static const seen_t *settings_push(int slot) {
    for (int i = 0; i < s_seen_count; i++)
        if (s_seen[i].slot == slot && s_seen[i].msg == RF_MSG_SETTINGS_PUSH) return &s_seen[i];
    return NULL;
}

static unsigned key_at(const seen_t *s, int role) {
    return ((unsigned)s->p[13 + 2 * role] << 8) | s->p[14 + 2 * role];
}

static int act_count(const char *ctx) {
    int n = 0;
    for (int i = 0; i < s_seen_count; i++)
        if (s_seen[i].msg == RF_MSG_ACT_FLAGS && strncmp((const char *)s_seen[i].p, ctx, 12) == 0) n++;
    return n;
}

static int api_body(const char *req, char *body, size_t body_len) {
    if (body && body_len) body[0] = '\0';
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sin = { .sin_family = AF_INET, .sin_port = htons(RF_API_PORT) };
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int i = 0; i < 50 && connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0; i++) {
        close(s);
        usleep(50000);
        s = socket(AF_INET, SOCK_STREAM, 0);
    }
    if (write(s, req, strlen(req)) < 0) { close(s); return -1; }
    static char resp[32768];
    ssize_t n = 0, r;
    while (n < (ssize_t)sizeof(resp) - 1 && (r = read(s, resp + n, sizeof(resp) - 1 - (size_t)n)) > 0) n += r;
    close(s);
    if (n < 12) return -1;
    resp[n] = '\0';
    const char *b = strstr(resp, "\r\n\r\n");
    if (body && body_len && b) snprintf(body, body_len, "%s", b + 4);
    return atoi(resp + 9);
}

/* The key name a map file gives role in ctx, "" when none */
static const char *map_nav(int slot, const char *ctx, const char *role) {
    static char out[32];
    char path[64];
    snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_map.json", slot);
    out[0] = '\0';
    cJSON *m = cJSON_Parse(read_file(path) ? read_file(path) : "");
    cJSON *k = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(m, "activities"), ctx),
                                         "navKeys"),
        role);
    if (cJSON_IsString(k)) snprintf(out, sizeof(out), "%s", k->valuestring);
    cJSON_Delete(m);
    return out;
}

static int file_has(const char *path, const char *text) {
    const char *s = read_file(path);
    return s && strstr(s, text) != NULL;
}

static int config_layout_is_list(int slot) {
    char path[64];
    snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_config.json", slot);
    const char *text = read_file(path);
    cJSON *c = cJSON_Parse(text ? text : "");
    cJSON *l = cJSON_GetObjectItem(c, "layout");
    int ok = cJSON_IsString(l) && strcmp(l->valuestring, "list") == 0;
    cJSON_Delete(c);
    return ok;
}

int main(void) {
    write_file("/data/harmony/config/devices.json",
               "{\"devices\": [{\"id\": \"1\", \"name\": \"TV\", \"commands\": []}]}");
    write_file("/data/harmony/config/activities.json",
               "{\"activities\": ["
               "{\"id\": \"10\", \"name\": \"Watch\", \"deviceIds\": [\"1\"]},"
               "{\"id\": \"11\", \"name\": \"Music\", \"deviceIds\": [\"1\"]},"
               "{\"id\": \"12\", \"name\": \"Game\", \"deviceIds\": [\"1\"]}"
               "]}");
    /* slot 1: Off under "default", Watch the D-pad, Music none, Game options only */
    write_file("/data/harmony/remote_slot1_map.json",
               "{\"activities\": {"
               "\"default\": {\"navKeys\": {\"up\": \"RockerUp\", \"select\": \"Ha1\", \"back\": \"Ha3\"}},"
               "\"10\": {\"navKeys\": {\"up\": \"DirectionUp\", \"down\": \"DirectionDown\", \"left\": \"DirectionLeft\","
               " \"right\": \"DirectionRight\", \"select\": \"Select\", \"back\": \"Back\"}},"
               "\"11\": {\"VolumeUp\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"VolumeUp\"}},"
               "\"12\": {\"numpadDisabled\": true}"
               "}}");
    write_file("/data/harmony/remote_slot1_config.json", "{\"touchEnabled\": true, \"layout\": \"grid\"}");
    /* slot 2: the same keys, an older remote without RF_CAP_ACT_UI_OPTS */
    write_file("/data/harmony/remote_slot2_map.json",
               "{\"activities\": {\"-1\": {}, \"10\": {\"navKeys\": {\"select\": \"Select\"}}}}");
    write_file("/data/harmony/remote_slot2_config.json", "{\"touchEnabled\": true, \"layout\": \"grid\"}");

    for (int i = 0; i < 2; i++) {
        g_paired_remotes[i].slot = (uint8_t)(i + 1);
        g_paired_remotes[i].active = true;
        g_paired_remotes[i].heard = true;
        g_paired_remotes[i].model = REMOTE_MODEL_JUNIPER;
        g_paired_remotes[i].equad_id = RF_EQUAD_JUNIPER;
        g_paired_remotes[i].rf_addr[0] = (uint8_t)(0x10 + i);
    }
    g_remote_versions[0].caps = RF_CAP_LONG_NAMES | RF_CAP_ACT_UI_OPTS | RF_CAP_NAV_KEYS;
    g_remote_versions[1].caps = RF_CAP_LONG_NAMES;
    g_remote_versions[2].caps = RF_CAP_LONG_NAMES | RF_CAP_ACT_UI_OPTS | RF_CAP_NAV_KEYS;
    g_has_paired_device = true;
    g_remote_slot = 1;
    g_config_version = 7;

    run_push();

    const seen_t *off = act_flags(1, "-1");
    CHECK(off && (off->p[12] & RF_ACT_FLAG_NAV_KEYS) && key_at(off, RF_NAV_ROLE_UP) == 0x0FF0 &&
          key_at(off, RF_NAV_ROLE_SELECT) == 0x0FF2 && key_at(off, RF_NAV_ROLE_BACK) == 0x0FF4 &&
          key_at(off, RF_NAV_ROLE_DOWN) == 0 && key_at(off, RF_NAV_ROLE_LEFT) == 0,
          "Off: the \"default\" entry's keys go out as \"-1\", 0 for a role without a key");
    const seen_t *watch = act_flags(1, "10");
    CHECK(watch && watch->p[12] == RF_ACT_FLAG_NAV_KEYS && key_at(watch, RF_NAV_ROLE_UP) == 0x0052 &&
          key_at(watch, RF_NAV_ROLE_SELECT) == 0x0058 && key_at(watch, RF_NAV_ROLE_BACK) == 0x0225,
          "an activity's keys: RF_ACT_FLAG_NAV_KEYS and six big-endian codes in payload[13..24]");
    CHECK(act_count("11") == 0, "an activity without keys or options sends no RF_MSG_ACT_FLAGS");
    const seen_t *game = act_flags(1, "12");
    CHECK(game && game->p[12] == RF_ACT_FLAG_NUMPAD_DISABLED && key_at(game, RF_NAV_ROLE_UP) == 0 &&
          key_at(game, RF_NAV_ROLE_BACK) == 0,
          "options without keys: no RF_ACT_FLAG_NAV_KEYS and no key bytes");
    CHECK(act_flags(2, "10") == NULL, "a remote without RF_CAP_ACT_UI_OPTS gets no RF_MSG_ACT_FLAGS");
    const seen_t *set1 = settings_push(1), *set2 = settings_push(2);
    CHECK(set1 && set1->p[23] == RF_NAV_KEYS_PER_ACTIVITY && set1->p[22] == rf_layout_id("list"),
          "settings push: a map with keys sends RF_NAV_KEYS_PER_ACTIVITY and the list layout");
    CHECK(set2 && set2->p[23] == RF_NAV_KEYS_NONE && set2->p[22] == rf_layout_id("grid"),
          "a remote without RF_CAP_NAV_KEYS gets RF_NAV_KEYS_NONE and its own layout (it would read 2 as the old switch)");
    CHECK(rf_remote_nav_mode(1) == RF_NAV_KEYS_PER_ACTIVITY && rf_remote_nav_mode(2) == RF_NAV_KEYS_NONE &&
          rf_slot_nav_mode(2) == RF_NAV_KEYS_PER_ACTIVITY,
          "rf_remote_nav_mode: the map's mode only for a remote with RF_CAP_NAV_KEYS");
    g_remote_versions[1].caps |= RF_CAP_NAV_KEYS;

    write_file("/data/harmony/remote_slot2_map.json", "{\"activities\": {\"-1\": {}}}");
    run_push();
    set2 = settings_push(2);
    CHECK(set2 && set2->p[23] == RF_NAV_KEYS_NONE && set2->p[22] == rf_layout_id("grid"),
          "settings push: a map without keys sends RF_NAV_KEYS_NONE and keeps the chosen layout");

    rf_frame_t f;
    int modes[] = {0, 1, 2, 3, -1};
    int want[] = {0, 1, 2, 0, 0};
    int ok = 1;
    for (int i = 0; i < 5; i++) {
        memset(&f, 0, sizeof(f));
        rf_build_settings_push_ex(&f, 1, 2, 10, 1, 1, 139, 1, 1, 2, 0, 2, 22, 7, 0, 0, 1, 0, 0, 0, 0, modes[i], 0, 1);
        ok = ok && f.payload[23] == want[i];
    }
    CHECK(ok, "rf_build_settings_push_ex: payload[23] keeps 0..2, anything else is 0");

    /* the backup of an older remote with the switch on */
    uint8_t bk[25] = {0};
    bk[0] = 2; bk[1] = 10; bk[2] = 1; bk[7] = 1; bk[9] = 2; bk[17] = 1;
    bk[22] = RF_NAV_KEYS_LEGACY;
    uint8_t v0 = g_config_version;
    save_remote_config_backup(2, bk);
    CHECK(strcmp(map_nav(2, "-1", "up"), "RockerUp") == 0 && strcmp(map_nav(2, "-1", "back"), "Ha3") == 0 &&
          strcmp(map_nav(2, "12", "select"), "Ha1") == 0 && strcmp(map_nav(2, "10", "right"), "Ha4") == 0,
          "backup with RF_NAV_KEYS_LEGACY: Off and every activity get the old keys");
    CHECK(g_config_version != v0, "backup with RF_NAV_KEYS_LEGACY: the config version is bumped for a push");
    CHECK(!file_has("/data/harmony/remote_slot2_config.json", "physicalNav") &&
          !file_has("/data/harmony/remote_slot2_config.json", "physical_nav"),
          "backup: no physicalNav field is stored");
    v0 = g_config_version;
    save_remote_config_backup(1, bk);
    CHECK(strcmp(map_nav(1, "10", "up"), "DirectionUp") == 0 && strcmp(map_nav(1, "11", "up"), "") == 0 &&
          g_config_version == v0,
          "backup with RF_NAV_KEYS_LEGACY: a map with keys stays as it is");
    write_file("/data/harmony/remote_slot2_map.json", "{\"activities\": {\"-1\": {}}}");
    bk[22] = RF_NAV_KEYS_NONE;
    save_remote_config_backup(2, bk);
    CHECK(strcmp(map_nav(2, "-1", "up"), "") == 0, "backup with RF_NAV_KEYS_NONE: no keys are given");

    /* RF API */
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    g_rf_fd = sv[0];
    pthread_t api;
    pthread_create(&api, NULL, api_server_worker, NULL);
    char body[8192];
    int st = api_body("GET /api/rf/remote-config?slot=1 HTTP/1.1\r\nHost: x\r\n\r\n", body, sizeof(body));
    cJSON *j = cJSON_Parse(body);
    CHECK(st == 200 && cJSON_IsTrue(cJSON_GetObjectItem(j, "navKeysActive")), "GET: navKeysActive true with keys in the map");
    cJSON_Delete(j);
    st = api_body("GET /api/rf/remote-config?slot=2 HTTP/1.1\r\nHost: x\r\n\r\n", body, sizeof(body));
    j = cJSON_Parse(body);
    CHECK(st == 200 && cJSON_IsFalse(cJSON_GetObjectItem(j, "navKeysActive")), "GET: navKeysActive false without keys");
    cJSON_Delete(j);
    g_remote_versions[0].caps &= ~(uint32_t)RF_CAP_NAV_KEYS;
    st = api_body("GET /api/rf/remote-config?slot=1 HTTP/1.1\r\nHost: x\r\n\r\n", body, sizeof(body));
    j = cJSON_Parse(body);
    CHECK(st == 200 && cJSON_IsFalse(cJSON_GetObjectItem(j, "navKeysActive")),
          "GET: navKeysActive false for a remote without RF_CAP_NAV_KEYS, keys in the map or not");
    g_remote_versions[0].caps |= RF_CAP_NAV_KEYS;
    cJSON_Delete(j);
    write_file("/data/harmony/remote_slot3_map.json", "{\"activities\": {}}");
    g_paired_remotes[2].slot = 3;
    g_paired_remotes[2].active = true;
    g_paired_remotes[2].model = REMOTE_MODEL_JUNIPER;
    g_paired_remotes[2].equad_id = RF_EQUAD_JUNIPER;
    st = api_body("GET /api/rf/remote-config?slot=3 HTTP/1.1\r\nHost: x\r\n\r\n", body, sizeof(body));
    j = cJSON_Parse(body);
    CHECK(st == 200 && cJSON_IsFalse(cJSON_GetObjectItem(j, "navKeysActive")) &&
          !cJSON_GetObjectItem(j, "physicalNavEnabled") && !cJSON_GetObjectItem(j, "physical_nav"),
          "GET defaults: navKeysActive false, no physicalNav field");
    cJSON_Delete(j);

    v0 = g_config_version;
    const char *post = "{\"touchEnabled\":false,\"layout\":\"grid\",\"physicalNavEnabled\":true}";
    char req[512];
    snprintf(req, sizeof(req), "POST /api/rf/remote-config?slot=3 HTTP/1.1\r\nHost: x\r\nContent-Length: %zu\r\n\r\n%s",
             strlen(post), post);
    st = api_body(req, body, sizeof(body));
    CHECK(st == 200 && strcmp(map_nav(3, "-1", "select"), "Ha1") == 0 && strcmp(map_nav(3, "10", "up"), "RockerUp") == 0 &&
          strcmp(map_nav(3, "12", "left"), "Ha2") == 0,
          "POST physicalNavEnabled true: a map without keys gets the old keys");
    CHECK(g_config_version != v0, "POST physicalNavEnabled true: the config version is bumped");
    CHECK(!file_has("/data/harmony/remote_slot3_config.json", "physicalNav") &&
          !file_has("/data/harmony/remote_slot3_config.json", "physical_nav") &&
          config_layout_is_list(3),
          "POST: no physicalNav field is stored, the layout is the list");
    st = api_body("GET /api/rf/remote-config?slot=3 HTTP/1.1\r\nHost: x\r\n\r\n", body, sizeof(body));
    j = cJSON_Parse(body);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(j, "navKeysActive")), "GET after the POST: navKeysActive true");
    cJSON_Delete(j);

    write_file("/data/harmony/remote_slot3_map.json",
               "{\"activities\": {\"10\": {\"navKeys\": {\"select\": \"Select\"}}}}");
    st = api_body(req, body, sizeof(body));
    CHECK(st == 200 && strcmp(map_nav(3, "10", "select"), "Select") == 0 && strcmp(map_nav(3, "10", "up"), "") == 0 &&
          strcmp(map_nav(3, "-1", "up"), "") == 0,
          "POST physicalNavEnabled true: a map with keys stays as it is");

    /* At hub_rf's start (rf_nav_migrate_at_start(), rf_main.c): the switch of slot 4 becomes keys
     * and the config version rises */
    write_file("/data/harmony/remote_slot4_map.json",
               "{\"activities\": {\"10\": {\"VolumeUp\": {\"type\": \"command\", \"deviceId\": \"1\", \"command\": \"VolumeUp\"}}}}");
    write_file("/data/harmony/remote_slot4_config.json", "{\"physicalNavEnabled\": true}");
    v0 = g_config_version;
    CHECK(rf_nav_migrate_at_start() == 1 && g_config_version != v0 && strcmp(map_nav(4, "10", "up"), "RockerUp") == 0 &&
          !file_has("/data/harmony/remote_slot4_config.json", "physicalNav"),
          "at the start the switch becomes keys, the switch goes and the config version rises");

    /* slot 5: a map that cannot be read. The switch stays, through the start, the remote's backup
     * and a save of the settings, and nothing raises the config version */
    g_paired_remotes[4].slot = 5;
    g_paired_remotes[4].active = true;
    g_paired_remotes[4].model = REMOTE_MODEL_JUNIPER;
    g_paired_remotes[4].equad_id = RF_EQUAD_JUNIPER;
    write_file("/data/harmony/remote_slot5_map.json", "{\"activities\": {\"10\":");
    write_file("/data/harmony/remote_slot5_config.json", "{\"physicalNavEnabled\": true, \"layout\": \"grid\"}");
    v0 = g_config_version;
    CHECK(rf_nav_migrate_at_start() == 0 && g_config_version == v0 &&
          file_has("/data/harmony/remote_slot5_config.json", "physicalNavEnabled"),
          "start, map unreadable: the switch stays, no config version");
    {
        uint8_t b5[25];
        memcpy(b5, bk, sizeof(b5));
        b5[22] = RF_NAV_KEYS_LEGACY;
        save_remote_config_backup(5, b5);
    }
    CHECK(g_config_version == v0 && file_has("/data/harmony/remote_slot5_config.json", "physicalNavEnabled"),
          "the remote's backup (mode 1) on that slot: the switch stays, no config version");
    {
        const char *p5 = "{\"touchEnabled\":true,\"layout\":\"grid\"}";
        char r5[512];
        snprintf(r5, sizeof(r5), "POST /api/rf/remote-config?slot=5 HTTP/1.1\r\nHost: x\r\nContent-Length: %zu\r\n\r\n%s",
                 strlen(p5), p5);
        st = api_body(r5, body, sizeof(body));
        CHECK(st == 200 && file_has("/data/harmony/remote_slot5_config.json", "physicalNavEnabled") && g_config_version == v0,
              "a save of the settings without the switch keeps the one the start kept");
        write_file("/data/harmony/remote_slot5_config.json", "{\"layout\": \"grid\"}");
        p5 = "{\"touchEnabled\":true,\"layout\":\"grid\",\"physicalNavEnabled\":true}";
        snprintf(r5, sizeof(r5), "POST /api/rf/remote-config?slot=5 HTTP/1.1\r\nHost: x\r\nContent-Length: %zu\r\n\r\n%s",
                 strlen(p5), p5);
        st = api_body(r5, body, sizeof(body));
        CHECK(st == 200 && file_has("/data/harmony/remote_slot5_config.json", "physicalNavEnabled") && g_config_version == v0,
              "a POST of the switch whose map cannot be saved: stored for the next start, no config version");
    }
    write_file("/data/harmony/remote_slot5_map.json", "{\"activities\": {}}");
    CHECK(rf_nav_migrate_at_start() == 1 && g_config_version != v0 && strcmp(map_nav(5, "-1", "up"), "RockerUp") == 0 &&
          !file_has("/data/harmony/remote_slot5_config.json", "physicalNav"),
          "the map readable again, the next start migrates the kept switch");

    /* a kept switch (slot 5, map unreadable) ends when it should: turned off by an older client,
     * or once the map has keys. And a backup reporting it on with the map unreadable stores it. */
    {
        char r5[512];
        const char *p5;
#define POST5(body_text)                                                                                        \
    (p5 = (body_text),                                                                                          \
     snprintf(r5, sizeof(r5), "POST /api/rf/remote-config?slot=5 HTTP/1.1\r\nHost: x\r\nContent-Length: %zu\r\n\r\n%s", \
              strlen(p5), p5),                                                                                  \
     api_body(r5, body, sizeof(body)))
        uint8_t b5[25];
        memcpy(b5, bk, sizeof(b5));
        const char *bad_map = "{\"activities\": {\"10\":";
        const char *kept = "{\"physicalNavEnabled\": true, \"layout\": \"grid\"}";

        /* turned off by an older client (the legacy web UI and the Android app send false) */
        write_file("/data/harmony/remote_slot5_map.json", bad_map);
        write_file("/data/harmony/remote_slot5_config.json", kept);
        st = POST5("{\"touchEnabled\":true,\"layout\":\"grid\",\"physicalNavEnabled\":false}");
        CHECK(st == 200 && !file_has("/data/harmony/remote_slot5_config.json", "physicalNav"),
              "a kept switch: a POST of false turns it off");
        write_file("/data/harmony/remote_slot5_map.json", "{\"activities\": {}}");
        v0 = g_config_version;
        CHECK(rf_nav_migrate_at_start() == 0 && strcmp(map_nav(5, "-1", "up"), "") == 0,
              "and the next start, the map good again, gives no keys");

        /* keys given by a POST of true before the next start: the switch goes, so a later removal
         * of every navigation key is not undone by a start */
        write_file("/data/harmony/remote_slot5_config.json", kept);
        st = POST5("{\"touchEnabled\":true,\"layout\":\"grid\",\"physicalNavEnabled\":true}");
        CHECK(st == 200 && strcmp(map_nav(5, "-1", "up"), "RockerUp") == 0 &&
                  !file_has("/data/harmony/remote_slot5_config.json", "physicalNav"),
              "a kept switch: a POST of true gives the keys and the switch goes");
        write_file("/data/harmony/remote_slot5_map.json", "{\"activities\": {}}"); /* the user removes them */
        CHECK(rf_nav_migrate_at_start() == 0 && strcmp(map_nav(5, "-1", "up"), "") == 0,
              "and the next start does not put removed keys back");

        /* keys given by the remote's backup (mode 1) */
        write_file("/data/harmony/remote_slot5_config.json", kept);
        b5[22] = RF_NAV_KEYS_LEGACY;
        save_remote_config_backup(5, b5);
        CHECK(strcmp(map_nav(5, "-1", "up"), "RockerUp") == 0 &&
                  !file_has("/data/harmony/remote_slot5_config.json", "physicalNav"),
              "a kept switch: the backup (mode 1) gives the keys and the switch goes");

        /* a save of other settings once the map has keys (from the button map) drops it too */
        write_file("/data/harmony/remote_slot5_config.json", kept);
        st = POST5("{\"touchEnabled\":true,\"layout\":\"grid\"}");
        CHECK(st == 200 && !file_has("/data/harmony/remote_slot5_config.json", "physicalNav"),
              "a kept switch: a settings save once the map has keys drops it");
        save_remote_config_backup(5, b5); /* map has keys: mode 1 changes nothing */
        write_file("/data/harmony/remote_slot5_config.json", kept);
        b5[22] = RF_NAV_KEYS_NONE;
        save_remote_config_backup(5, b5);
        CHECK(!file_has("/data/harmony/remote_slot5_config.json", "physicalNav"),
              "a kept switch: a backup (mode 0) once the map has keys drops it");

        /* the other way round: the backup reports the switch on, the map cannot be read and the
         * settings hold no switch: it is stored, as a POST of true does */
        write_file("/data/harmony/remote_slot5_map.json", bad_map);
        write_file("/data/harmony/remote_slot5_config.json", "{\"layout\": \"grid\"}");
        b5[22] = RF_NAV_KEYS_LEGACY;
        save_remote_config_backup(5, b5);
        CHECK(file_has("/data/harmony/remote_slot5_config.json", "physicalNavEnabled"),
              "a backup (mode 1) whose map cannot be read stores the switch for the next start");
        write_file("/data/harmony/remote_slot5_map.json", "{\"activities\": {}}");
        CHECK(rf_nav_migrate_at_start() == 1 && strcmp(map_nav(5, "-1", "up"), "RockerUp") == 0 &&
                  !file_has("/data/harmony/remote_slot5_config.json", "physicalNav"),
              "and the next start migrates it");
#undef POST5
    }

    /* VERSION_REPORT payload[7] (rf_main.c): bits 16..23 of caps, RF_CAP_NAV_KEYS among them; the
     * version file keeps all 32 bits for the next start of hub_rf */
    {
        int sv[2];
        if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) { perror("socketpair"); return 1; }
        g_rf_fd = sv[0];
        s_radio_fd = sv[1];
        s_stop = 0;
        pthread_t th;
        pthread_create(&th, NULL, radio_worker, NULL);
        g_remote_versions[0].caps = 0;
        snprintf(g_remote_versions[0].sw_version, sizeof(g_remote_versions[0].sw_version), "4.0.1");
        g_remote_versions[0].config_version = (uint8_t)g_config_version;
        uint32_t want = RF_CAP_LONG_NAMES | RF_CAP_ACT_UI_OPTS;
        uint8_t vp[25] = {4, 0, 1, (uint8_t)g_config_version, (uint8_t)(want & 0xFF), (uint8_t)((want >> 8) & 0xFF)};
        vp[7] = (uint8_t)(RF_CAP_NAV_KEYS >> 16);
        rf_frame_t vf;
        rf_build_frame(&vf, 1, RF_MSG_VERSION_REPORT, 0x21, 0, vp, 10);
        handle_rf_frame(&vf);
        CHECK((g_remote_versions[0].caps & RF_CAP_NAV_KEYS) && (g_remote_versions[0].caps & RF_CAP_ACT_UI_OPTS),
              "VERSION_REPORT payload[7]: RF_CAP_NAV_KEYS reaches caps");
        CHECK(rf_remote_nav_mode(1) == RF_NAV_KEYS_PER_ACTIVITY, "that remote now gets mode 2 for a map with keys");
        rf_state_save_version_file(1);
        g_remote_versions[0].caps = 0;
        rf_state_load_version_file(1);
        CHECK(g_remote_versions[0].caps & RF_CAP_NAV_KEYS, "the version file keeps RF_CAP_NAV_KEYS (caps past 16 bits)");
        vp[7] = 0;
        rf_build_frame(&vf, 1, RF_MSG_VERSION_REPORT, 0x22, 0, vp, 10);
        handle_rf_frame(&vf);
        CHECK(!(g_remote_versions[0].caps & RF_CAP_NAV_KEYS) && rf_remote_nav_mode(1) == RF_NAV_KEYS_NONE,
              "a report without payload[7] (an older remote_ui) takes the keys away again");
        s_stop = 1;
        shutdown(sv[0], SHUT_RDWR);
        pthread_join(th, NULL);
        close(sv[0]);
        close(sv[1]);
    }

    if (s_fail) { printf("[-] Hub navigation key push tests failed\n"); return 1; }
    printf("[+] Hub navigation key push tests passed\n");
    return 0;
}
