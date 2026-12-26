/* What changed since the last push (rf_pending.c), as the RF status gives it: sync_pending_changes.
 * Runs the real hub_rf sources (main renamed) with /dev/rfspi replaced by a socket pair and a radio
 * thread that ACKs every frame, as test_rf_push_targets.c. The files are saved as hub_daemon saves
 * them: the file by a rename, then the notice. */
#undef main
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "atomic_file.h"
#include "cJSON.h"
#include "rf_api.h"
#include "rf_config_push.h"
#include "rf_keymap.h"
#include "rf_pending.h"
#include "rf_spi.h"
#include "rf_state.h"
#include "rf_sync.h"

#define FLAG "/data/harmony/rf_sync_pending.flag"
#define DETAILS "/data/harmony/rf_sync_pending_details.json"
#define DEVICES "/data/harmony/config/devices.json"
#define ACTIVITIES "/data/harmony/config/activities.json"

static int s_radio_fd = -1;
static volatile int s_asleep_slot;              /* ACKs nothing */
static const char *volatile s_save_during_push; /* devices.json saved at the push's first frame */
static int s_failures;

#define CHECK(cond, msg) do { \
    if (cond) printf("  PASS %s\n", msg); \
    else { s_failures++; printf("  FAIL %s (line %d): %s\n", msg, __LINE__, s_list); } } while (0)

static void notice(int slot, const char *more) {
    char details[160];
    snprintf(details, sizeof(details), "{\"slot\":%d,%s\"diff\":\"x\"}\n", slot, more);
    atomic_file_write_str(DETAILS, details);
    atomic_file_write_str(FLAG, "1\n");
}

static void save(const char *path, const char *text, int slot) {
    atomic_file_write_str(path, text);
    notice(slot, "");
}

static void *radio_worker(void *arg) {
    (void)arg;
    uint8_t buf[64];
    while (recv(s_radio_fd, buf, sizeof(buf), 0) > 0) {
        const char *text = s_save_during_push;
        if (text) {
            s_save_during_push = NULL;
            save(DEVICES, text, 0);
        }
        if (buf[0] == 0x12 && buf[1] != s_asleep_slot) rf_signal_ack(buf[2] & 0x0F, 0, NULL);
    }
    return NULL;
}

static char s_list[RF_PENDING_JSON_MAX + 64]; /* the changes of the last status, "-" for none given */
static char s_diff[128];
static bool s_pending;
static int s_slot, s_omitted, s_count;

/* The changes of the status in short: "device changed 1 TV; remote_settings changed @2 brightness" */
static const char *changes(void) {
    static char body[RF_STATUS_JSON_MAX];
    snprintf(s_list, sizeof(s_list), "-");
    cJSON *st = rf_build_status_json(body, sizeof(body), 0) > 0 ? cJSON_Parse(body) : NULL;
    if (!st) return snprintf(s_list, sizeof(s_list), "no status"), s_list;
    s_pending = cJSON_IsTrue(cJSON_GetObjectItem(st, "sync_pending"));
    s_slot = cJSON_GetObjectItem(st, "sync_pending_slot")->valueint;
    snprintf(s_diff, sizeof(s_diff), "%s", cJSON_GetStringValue(cJSON_GetObjectItem(st, "sync_pending_diff")));
    const cJSON *list = cJSON_GetObjectItem(st, "sync_pending_changes"), *c = NULL, *f = NULL;
    const cJSON *om = cJSON_GetObjectItem(st, "sync_pending_changes_omitted");
    s_omitted = om ? om->valueint : -1;
    s_count = cJSON_GetArraySize(list);
    size_t n = 0;
    if (list) s_list[0] = '\0';
    cJSON_ArrayForEach(c, list) {
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(c, "id"));
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(c, "name"));
        const cJSON *slot = cJSON_GetObjectItem(c, "slot");
        n += (size_t)snprintf(s_list + n, sizeof(s_list) - n, "%s%s %s", n ? "; " : "",
                              cJSON_GetStringValue(cJSON_GetObjectItem(c, "kind")),
                              cJSON_GetStringValue(cJSON_GetObjectItem(c, "action")));
        if (id) n += (size_t)snprintf(s_list + n, sizeof(s_list) - n, " %s %s", id, name);
        if (slot) n += (size_t)snprintf(s_list + n, sizeof(s_list) - n, " @%d", slot->valueint);
        cJSON_ArrayForEach(f, cJSON_GetObjectItem(c, "fields"))
            n += (size_t)snprintf(s_list + n, sizeof(s_list) - n, " %s", f->valuestring);
        if (n >= sizeof(s_list)) break;
    }
    cJSON_Delete(st);
    return s_list;
}
#define IS(text) (strcmp(changes(), text) == 0)

static void *status_worker(void *arg) {
    (void)arg;
    char list[RF_PENDING_JSON_MAX];
    int omitted;
    rf_pending_changes_json(list, sizeof(list), &omitted);
    return NULL;
}

static void remote(int slot, bool companion, uint32_t caps) {
    paired_remote_t *r = &g_paired_remotes[slot - 1];
    r->slot = (uint8_t)slot;
    r->active = r->heard = true;
    r->link_lost = false;
    r->model = companion ? REMOTE_MODEL_COMPANION : REMOTE_MODEL_JUNIPER;
    r->equad_id = companion ? 0 : RF_EQUAD_JUNIPER;
    g_remote_versions[slot - 1].caps = caps;
}

#define TV(name, more) "{\"id\":\"1\",\"name\":\"" name "\",\"type\":\"TV\",\"commands\":[{\"name\":\"Mute\"}]" more "}"
#define AMP "{\"id\":\"2\",\"name\":\"Amp\",\"type\":\"Receiver\",\"commands\":[]}"
#define LAMP(name) "{\"id\":\"90\",\"name\":\"" name "\",\"type\":\"HomeAssistant\",\"ha\":{\"key\":\"light.a\"},\"commands\":[]}"
#define DEVS(list) "{\"devices\":[" list "]}"
#define ACTS(list) "{\"activities\":[" list "]}"
#define MOVIE "{\"id\":\"10\",\"name\":\"Movie\",\"deviceIds\":[\"1\"]}"

static void settings(int slot, const char *text) {
    char path[64];
    snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_config.json", slot);
    save(path, text, slot);
}

/* hub_rf starts again: only the files are left */
static int after_restart(void) {
    remote(1, false, 0);
    rf_pending_start();
    CHECK(IS("device changed 1 Kitchen TV"), "after a restart the changes are still known");
    /* a file of another format is not compared with */
    system("sed -i 's/\"format\":1/\"format\":0/' \"$HARMONY_MOCK_DIR/data/harmony/rf_pushed.json\"");
    return s_failures != 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "restart") == 0) return after_restart();
    if (argc > 1) { /* "format": as after an update that hashes in another way, with a push due */
        remote(1, false, 0);
        rf_pending_start();
        CHECK(IS("-") && s_pending, "changes not known: no list, the push is still due");
        return s_failures != 0;
    }
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) { perror("socketpair"); return 1; }
    g_rf_fd = sv[0];
    s_radio_fd = sv[1];
    pthread_t th;
    pthread_create(&th, NULL, radio_worker, NULL);
    g_has_paired_device = true;
    g_rf_pending_settle = rf_pending_settle;
    g_config_version = 7;
    remote(1, false, 0);
    remote(2, false, 0);

    atomic_file_write_str(DEVICES, DEVS(TV("TV", "") "," AMP));
    atomic_file_write_str(ACTIVITIES, ACTS(MOVIE));
    rf_pending_start();
    CHECK(IS("") && s_omitted == 0 && !s_pending, "nothing changed: an empty list");

    save(DEVICES, DEVS(TV("Television", "") "," AMP), 0);
    save(DEVICES, DEVS(TV("Living room TV", "") "," AMP), 0);
    CHECK(IS("device changed 1 Living room TV") && s_pending, "a device saved twice is one change");
    save(DEVICES, DEVS(TV("TV", "") "," AMP), 0);
    CHECK(IS("") && s_pending, "changed back: no change left, the push stays offered as before");
    save(DEVICES, DEVS("{\"commands\":[{\"name\":\"Mute\"}],\"type\":\"TV\",\"name\":\"TV\",\"id\":\"1\",\"netHost\":\"192.0.2.1\","
                       "\"linkedDevices\":[\"2\"]},"
                       AMP), 0);
    CHECK(IS(""), "the order of the fields and fields only the Hub uses are no change");

    save(DEVICES, DEVS(TV("TV", "")), 0);
    save(ACTIVITIES, ACTS(MOVIE ",{\"id\":\"11\",\"name\":\"Music\"}"), 0);
    save("/data/harmony/remote_slot2_map.json", "{\"activities\":{\"10\":{}}}", 2);
    settings(1, "{\"brightness\":3,\"theme\":\"dark\",\"longPressMs\":600}");
    CHECK(IS("device removed 2 Amp; activity added 11 Music; remote_settings changed @1 brightness theme; "
             "remote_buttons changed @2"), "each kind, whatever the last notice says");
    save(ACTIVITIES, ACTS(MOVIE), 0);
    CHECK(strstr(changes(), "Music") == NULL, "added, then removed: no change");

    g_config_version++;
    config_push_worker(NULL);
    CHECK(IS("") && !s_pending && access(FLAG, F_OK) != 0, "a push to every remote clears the list and the notice");

    /* A save while the push runs */
    save(DEVICES, DEVS(TV("Den TV", "")), 0);
    s_save_during_push = DEVS(TV("Den TV", "") "," AMP);
    g_config_version++;
    config_push_worker(NULL);
    CHECK(IS("device added 2 Amp") && s_pending, "saved during a push: still to push, what the push took is gone");
    g_config_version++;
    config_push_worker(NULL);
    CHECK(IS("") && !s_pending, "the next push takes it");

    /* Slot 2 does not answer */
    save(DEVICES, DEVS(TV("TV", "")), 0);
    save("/data/harmony/remote_slot1_map.json", "{\"activities\":{\"10\":{\"a\":1}}}", 1);
    save("/data/harmony/remote_slot2_map.json", "{\"activities\":{\"10\":{\"a\":1}}}", 2);
    s_asleep_slot = 2;
    g_config_version++;
    config_push_worker(NULL);
    CHECK(IS("device changed 1 TV; device removed 2 Amp; remote_buttons changed @2") && s_pending && s_slot == 2,
          "slot 2 not reached: its changes and the shared ones stay, those of slot 1 are gone");
    s_asleep_slot = 0;

    /* Its link is lost: the push goes to slot 1 only, as before; slot 2 asks for the config once it wakes */
    g_paired_remotes[1].link_lost = true;
    g_config_version++;
    config_push_worker(NULL);
    CHECK(IS("remote_buttons changed @2") && s_pending && s_slot == 2, "slot 2 asleep: its own change stays");
    g_paired_remotes[1].link_lost = false;
    config_push_worker(NULL);
    CHECK(IS("") && !s_pending, "slot 2 awake and pushed: nothing left");

    /* Settings sent on their own, by the settings route or the remote's own backup */
    settings(1, "{\"brightness\":5,\"theme\":\"dark\"}");
    CHECK(IS("remote_settings changed @1 brightness"), "settings the remote did not ACK");
    settings(1, "{\"brightness\":5,\"theme\":\"dark\",\"remoteMode\":1}");
    CHECK(IS("remote_settings changed @1 brightness"), "remoteMode is no change: every push sends 0");
    rf_pending_settings_sent(1);
    rf_pending_settle();
    CHECK(IS("") && !s_pending, "settings the remote has: nothing left");
    settings(1, "{\"brightness\":4,\"theme\":\"dark\"}");
    save("/data/harmony/remote_slot1_map.json", "{}", 1);
    rf_pending_settings_sent(1);
    rf_pending_settle();
    CHECK(IS("remote_buttons changed @1") && s_pending && s_slot == 1, "settings sent: the slot's buttons still wait");
    config_push_worker(NULL);
    uint8_t backup[26] = { 2, 30, 1, 139, 0, 1, 0, 1, 1, 2, 0, 1, 0, 2, 22, 7 };
    backup[17] = 1;
    save_remote_config_backup(1, backup);
    notice(0, "");
    CHECK(IS(""), "settings changed on the remote itself are no change to push");

    /* A status that waits for the devices does not hold up the thread of the remotes' frames */
    save(DEVICES, DEVS(TV("TV", "") "," AMP), 0);
    settings(1, "{\"brightness\":1}");
    pthread_t status;
    rf_devices_cache_lock();
    pthread_create(&status, NULL, status_worker, NULL);
    usleep(200000);
    alarm(20); /* a deadlock ends the test */
    rf_pending_settings_sent(1);
    alarm(0);
    rf_devices_cache_unlock();
    pthread_join(status, NULL);
    CHECK(IS("device added 2 Amp"), "settings sent while the devices are read");

    /* Home Assistant devices, for the remotes that take them */
    save(DEVICES, DEVS(TV("TV", "") "," LAMP("Lamp")), 0);
    notice(0, "\"ha_only\":true,");
    CHECK(IS("") && !s_pending, "a Home Assistant device no remote takes");
    g_remote_versions[0].caps = RF_CAP_HA_DEVICES;
    CHECK(IS("ha_device added 90 Lamp") && s_pending, "a Home Assistant device for the remote that takes them");
    config_push_worker(NULL);

    /* The last notice is for a remote without a screen, or for one that is unpaired */
    save(DEVICES, DEVS(TV("Attic TV", "") "," LAMP("Lamp")), 0);
    remote(2, true, 0);
    save("/data/harmony/remote_slot2_map.json", "{\"b\":2}", 2);
    CHECK(IS("device changed 1 Attic TV") && s_pending && s_slot == 0, "the keys of a Companion hide no other change");
    CHECK(strcmp(s_diff, "Hub configuration changed. Push settings to sync.") == 0, "nor does the text name its slot");
    rf_slot_release(2);
    CHECK(IS("device changed 1 Attic TV") && s_pending, "unpairing the notice's remote keeps the other changes");

    /* Many changes, with names that need escapes and end in the middle of a character when cut */
    char *many = malloc(64 * 1024);
    size_t n = (size_t)sprintf(many, "{\"devices\":[");
    for (int i = 0; i < 60; i++)
        n += (size_t)sprintf(many + n, "%s{\"id\":\"%d\",\"name\":\"%s<b>\\\"\\u0001%s\",\"type\":\"TV\"}", i ? "," : "", 100 + i,
                             i % 2 ? "\xc3\xa9" : "", "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9"
                             "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9"
                             "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9");
    sprintf(many + n, "]}");
    save(DEVICES, many, 0);
    free(many);
    changes();
    CHECK(s_count > 5 && s_count <= RF_PENDING_LIST_MAX && s_count + s_omitted == 62, "a long list is cut, the rest counted");
    char list[RF_PENDING_JSON_MAX];
    int omitted;
    CHECK(rf_pending_changes_json(list, sizeof(list), &omitted) == 62 && strlen(list) < sizeof(list), "within its size");
    CHECK(rf_pending_changes_json(list, 40, &omitted) == 62 && omitted == 62 && strcmp(list, "[]") == 0, "no room at all");

    save(DEVICES, DEVS(TV("Attic TV", "") "," LAMP("Lamp")), 0);
    config_push_worker(NULL);
    unlink(DEVICES);
    notice(0, "");
    CHECK(IS("device removed 1 Attic TV; ha_device removed 90 Lamp"), "no devices file: every device is removed");
    save(DEVICES, "{\"devices\":[{", 0);
    CHECK(IS("-") && s_pending, "devices that cannot be read: no list, the push is still due");
    save(DEVICES, DEVS(TV("Kitchen TV", "") "," LAMP("Lamp")), 0);

    shutdown(sv[0], SHUT_RDWR);
    pthread_join(th, NULL);
    if (s_failures) return 1;
    printf("[+] test_rf_pending: the changes since the last push\n");
    return 0;
}
