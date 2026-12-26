#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <pthread.h>
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "../payload/source/plugin_mgr.h"
#include "../payload/source/plugin_defs.h"
#include "../payload/source/tweetnacl.h"
#include "../payload/source/cJSON.h"
#include "../payload/source/http_util.h"

/* Plugin manager on the host: install checks, the fork/exec lifecycle, binding of devices.
 * Built with -DHARMONY_PLUGIN_ROOT under the build folder (tests/suite.d/27-plugins.sh). */

#define ROOT HARMONY_PLUGIN_ROOT
#define RUN  HARMONY_PLUGINS_RUN_DIR
#define SRC  "/tmp/test_pkg_src"

cJSON *config_store_devices_copy(void) {
    size_t len = 0;
    char *txt = read_file_text_alloc(ROOT "/config/devices.json", 32768, &len);
    if (!txt) return NULL;
    cJSON *obj = cJSON_Parse(txt);
    free(txt);
    return obj;
}

static void write_file(const char *path, const char *text, int exec) {
    FILE *f = fopen(path, "w");
    assert(f != NULL);
    fputs(text, f);
    fclose(f);
    if (exec) chmod(path, 0755);
}

static void sh(const char *cmd) {
    int rc = system(cmd);
    (void)rc;
}

/* A plugin source folder: manifest with the given extra JSON, bin/drv running body */
static void make_src(const char *id, const char *version, const char *body) {
    sh("rm -rf " SRC " && mkdir -p " SRC "/bin");
    char m[1024];
    snprintf(m, sizeof(m),
             "{\"id\": \"%s\", \"name\": \"Test %s\", \"version\": \"%s\", \"entrypoint\": \"bin/drv\","
             " \"device_definition\": {\"device_type\": \"roku\", \"display_name\": \"Television\","
             " \"config_fields\": [{\"key\": \"host\", \"type\": \"string\"}]}}\n", id, id, version);
    write_file(SRC "/manifest.json", m, 0);
    char drv[512];
    snprintf(drv, sizeof(drv), "#!/bin/sh\n%s\n", body);
    write_file(SRC "/bin/drv", drv, 1);
}

static void pack(const char *out) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "tar -czf %s -C " SRC " manifest.json bin", out);
    sh(cmd);
}

static int installed_field(const char *id, const char *field) {
    int v = -1;
    cJSON *l = plugin_mgr_get_installed_json(), *i;
    cJSON_ArrayForEach(i, l) {
        cJSON *j = cJSON_GetObjectItemCaseSensitive(i, "id");
        if (strcmp(j->valuestring, id) != 0) continue;
        cJSON *f = cJSON_GetObjectItemCaseSensitive(i, field);
        v = f ? (cJSON_IsBool(f) ? cJSON_IsTrue(f) : f->valueint) : -2;
    }
    cJSON_Delete(l);
    return v;
}

/* gone, a zombie of another parent, or being reaped right now: the parent of a stopped helper
 * is init, which reaps it at its own time, and while it does the stat reads state X, or the
 * read fails once the entry goes (both were taken for "still running") */
static int pid_gone(pid_t pid) {
    if (kill(pid, 0) != 0) return 1;
    char path[64], st[256];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return 1;
    int ok = fgets(st, sizeof(st), f) != NULL;
    fclose(f);
    const char *p = ok ? strrchr(st, ')') : NULL;
    if (!p || p[1] != ' ') return 1;
    return p[2] == 'Z' || p[2] == 'X' || p[2] == 'x';
}

static pid_t read_pid(const char *path) {
    for (int i = 0; i < 50; i++) {
        FILE *f = fopen(path, "r");
        long pid = 0;
        if (f) {
            if (fscanf(f, "%ld", &pid) != 1) pid = 0;
            fclose(f);
        }
        if (pid > 1) return (pid_t)pid;
        usleep(20000);
    }
    return 0;
}

/* 1 once something accepts on 127.0.0.1:port (up to 15 s): a python3 -m http.server started in
 * the background took more than the fixed 0.5 s the checks waited on a loaded machine, and the
 * install then failed with "connection refused" */
static int wait_port(int port) {
    for (int i = 0; i < 750; i++) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return 0;
        struct sockaddr_in a;
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_port = htons((unsigned short)port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int ok = connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0;
        close(fd);
        if (ok) return 1;
        usleep(20000);
    }
    return 0;
}

/* Writes the official catalog of the test server with one plugin of the given version, and with
 * sign its signature by the test key (tests/ota_test_pubkey.txt) */
static void put_official(const char *version, int sign) {
    char repo[256];
    snprintf(repo, sizeof(repo), "{\"plugins\": [{\"id\": \"offi\", \"version\": \"%s\"}]}", version);
    write_file("/tmp/test_offi_srv/repository.json", repo, 0);
    if (!sign) return;
    unsigned char pk[32] = { OTA_EXTRA_PUBKEY }, sk[64], sm[512];
    unsigned long long smlen = 0;
    for (int i = 0; i < 32; i++) sk[i] = (unsigned char)(i + 1);
    memcpy(sk + 32, pk, 32);
    crypto_sign(sm, &smlen, (const unsigned char *)repo, strlen(repo), sk);
    char hex[130];
    for (int i = 0; i < 64; i++) snprintf(hex + 2 * i, 3, "%02x", sm[i]);
    write_file("/tmp/test_offi_srv/repository.json.sig", hex, 0);
}

/* 1 when the reloaded marketplace lists plugin id once, in this version and verified state */
static int market_has(const char *id, const char *version, int verified) {
    int n = 0, ok = 0;
    cJSON *cat = plugin_mgr_get_marketplace_catalog(1), *e;
    cJSON_ArrayForEach(e, cat) {
        if (strcmp(cJSON_GetObjectItemCaseSensitive(e, "id")->valuestring, id) != 0) continue;
        n++;
        ok = strcmp(cJSON_GetObjectItemCaseSensitive(e, "version")->valuestring, version) == 0 &&
             cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "verified")) == verified;
    }
    if (n != 1 || !ok) {
        char *txt = cJSON_PrintUnformatted(cat);
        fprintf(stderr, "expected %s %s verified=%d once, got %s\n", id, version, verified, txt);
        free(txt);
    }
    cJSON_Delete(cat);
    return n == 1 && ok;
}

static char *file_sha(const char *path, char out[65]) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "sha256sum %s | cut -c1-64 > /tmp/test_sum", path);
    sh(cmd);
    FILE *f = fopen("/tmp/test_sum", "r");
    assert(f && fscanf(f, "%64s", out) == 1);
    fclose(f);
    unlink("/tmp/test_sum");
    return out;
}

static const char *const MEMINFO_PLENTY = "MemTotal: 61440 kB\nMemFree: 20000 kB\nCached: 8000 kB\n";

static int s_restart_rc[2];
static void *restart_thread(void *arg) {
    *(int *)arg = plugin_mgr_restart("socky");
    return NULL;
}

static void *restart_slowstop_thread(void *arg) {
    *(int *)arg = plugin_mgr_restart("slowstop");
    return NULL;
}

/* 1 when the installed manifest of id holds text */
static int manifest_has(const char *id, const char *text) {
    char path[300];
    snprintf(path, sizeof(path), ROOT "/plugins/%s/manifest.json", id);
    size_t len = 0;
    char *m = read_file_text_alloc(path, 32768, &len);
    int hit = m && strstr(m, text) != NULL;
    free(m);
    return hit;
}

/* ps3-bd-remote as the catalog publishes it: the firmware carries no copy */
#define PS3_ID "ps3-bd-remote"
static char *ps3_manifest(void) {
    char path[512];
    const char *tail = strstr(__FILE__, "tests/test_plugin_mgr.c");
    assert(tail);
    snprintf(path, sizeof(path), "%.*stests/fixtures/" PS3_ID "/manifest.json", (int)(tail - __FILE__), __FILE__);
    size_t len = 0;
    char *text = read_file_text_alloc(path, 32768, &len);
    assert(text);
    return text;
}

static int install_manifest(const cJSON *m, char *err, size_t cap) {
    char *text = cJSON_PrintUnformatted(m);
    sh("rm -rf " SRC " && mkdir -p " SRC);
    write_file(SRC "/manifest.json", text, 0);
    free(text);
    sh("tar -czf /tmp/remote.tar.gz -C " SRC " manifest.json");
    return plugin_mgr_install_archive("/tmp/remote.tar.gz", NULL, err, cap);
}

static void test_remote_input(void) {
    char err[256], owner[64];
    char *text = ps3_manifest();
    cJSON *m = cJSON_Parse(text);
    free(text);
    /* Stale channel files before init must be cleared */
    mkdir(HARMONY_PLUGINS_RUN_DIR, 0755);
    write_file(CLASSIC_INPUT_PATH, "stale", 0);
    write_file(CLASSIC_OWNER_PATH, "stale-plugin", 0);
    assert(plugin_mgr_init() == 0 && installed_field(PS3_ID, "enabled") == -1);
    assert(access(CLASSIC_INPUT_PATH, F_OK) != 0 && access(CLASSIC_OWNER_PATH, F_OK) != 0);
    assert(!plugin_mgr_classic_input(owner, sizeof(owner)) && !owner[0]);

    /* Installed from an archive like any catalog plugin: data only, never a process */
    assert(install_manifest(m, err, sizeof(err)) == 0);
    assert(installed_field(PS3_ID, "running") == 1);
    assert(installed_field(PS3_ID, "pid") == -2);
    assert(plugin_mgr_is_running(PS3_ID));
    assert(plugin_mgr_classic_input(owner, sizeof(owner)) && !strcmp(owner, PS3_ID));
    assert(plugin_mgr_stop(PS3_ID) == 0);
    plugin_mgr_watchdog_tick();
    assert(!plugin_mgr_is_running(PS3_ID) && !plugin_mgr_classic_input(owner, sizeof(owner)));
    assert(plugin_mgr_start(PS3_ID) == 0);
    assert(plugin_mgr_restart(PS3_ID) == 0);
    assert(plugin_mgr_set_enabled(PS3_ID, 0) == 0);
    assert(plugin_mgr_start(PS3_ID) != 0);
    assert(access(CLASSIC_INPUT_PATH, F_OK) != 0);
    /* An update keeps it off */
    assert(install_manifest(m, err, sizeof(err)) == 0);
    assert(!plugin_mgr_is_running(PS3_ID) && installed_field(PS3_ID, "enabled") == 0);
    assert(plugin_mgr_set_enabled(PS3_ID, 1) == 0 && plugin_mgr_is_running(PS3_ID));

    /* Another classic-hid-input-v1 remote, with its own artwork: installed and queued for the channel */
    cJSON *other = cJSON_Duplicate(m, 1);
    cJSON_ReplaceItemInObject(other, "id", cJSON_CreateString("other-bd-remote"));
    cJSON *omapper = cJSON_GetObjectItem(cJSON_GetObjectItem(other, "remote_definition"), "mapper");
    cJSON_ReplaceItemInObject(omapper, "image",
        cJSON_CreateString("abababababababababababababababababababababababababababababababab"));
    assert(install_manifest(other, err, sizeof(err)) == 0);
    assert(!plugin_mgr_is_running("other-bd-remote") && installed_field("other-bd-remote", "running") == 0);
    assert(plugin_mgr_start("other-bd-remote") == 0 && !plugin_mgr_is_running("other-bd-remote"));
    /* an update of the queued remote is no failed start: no rollback, still queued */
    cJSON_ReplaceItemInObject(other, "version", cJSON_CreateString("1.2.1"));
    assert(install_manifest(other, err, sizeof(err)) == 0);
    assert(manifest_has("other-bd-remote", "1.2.1") && !plugin_mgr_is_running("other-bd-remote"));
    plugin_mgr_watchdog_tick();
    assert(plugin_mgr_classic_input(owner, sizeof(owner)) && !strcmp(owner, PS3_ID));
    /* the channel frees: the watchdog gives it to the waiting remote */
    assert(plugin_mgr_stop(PS3_ID) == 0);
    plugin_mgr_watchdog_tick();
    assert(plugin_mgr_is_running("other-bd-remote") && !plugin_mgr_is_running(PS3_ID));
    assert(plugin_mgr_start(PS3_ID) == 0 && !plugin_mgr_is_running(PS3_ID));
    /* stopping a remote that does not hold the channel leaves it alone */
    assert(plugin_mgr_stop(PS3_ID) == 0 && plugin_mgr_is_running("other-bd-remote"));
    assert(plugin_mgr_uninstall("other-bd-remote") == 0);
    assert(!plugin_mgr_classic_input(owner, sizeof(owner)));
    assert(plugin_mgr_start(PS3_ID) == 0 && plugin_mgr_is_running(PS3_ID));
    cJSON_Delete(other);

    /* Minimal remote without mapper is allowed; malformed mapper or bad image SHA-256 is refused */
    cJSON *def = cJSON_GetObjectItem(m, "remote_definition");
    cJSON *r = cJSON_GetObjectItem(def, "report");
    cJSON *buttons = cJSON_GetObjectItem(def, "buttons");
    remote_input_t profile;
    assert(remote_input_parse(m, &profile));
    cJSON *mapper = cJSON_DetachItemFromObject(def, "mapper");
    assert(install_manifest(m, err, sizeof(err)) == 0 && plugin_mgr_is_running(PS3_ID));
    cJSON_AddItemToObject(def, "mapper", mapper);
    char *image = strdup(cJSON_GetStringValue(cJSON_GetObjectItem(mapper, "image")));
    cJSON_DeleteItemFromObject(mapper, "image");
    assert(remote_input_parse(m, &profile));
    for (int i = 0; i < 2; i++) {
        if (i == 0) cJSON_AddStringToObject(mapper, "image", "unregistered");
        if (i == 1) cJSON_ReplaceItemInObject(mapper, "image",
            cJSON_CreateString("ABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABAB"));
        assert(install_manifest(m, err, sizeof(err)) != 0);
        assert(strstr(err, "remote image") && plugin_mgr_is_running(PS3_ID));
    }
    cJSON_DeleteItemFromObject(mapper, "image");
    cJSON_AddStringToObject(mapper, "image", image);
    free(image);
    cJSON_AddStringToObject(m, "entrypoint", "anything");
    assert(!remote_input_parse(m, &profile));
    cJSON_DeleteItemFromObject(m, "entrypoint");
    cJSON_AddItemToObject(m, "events", cJSON_Parse("[\"command_sent\"]"));
    assert(!remote_input_parse(m, &profile));
    cJSON_DeleteItemFromObject(m, "events");
    assert(remote_input_parse(m, &profile));
    cJSON_ReplaceItemInObject(def, "transport", cJSON_CreateString("bluetooth-le-v1"));
    assert(!remote_input_parse(m, &profile));
    cJSON_ReplaceItemInObject(def, "transport", cJSON_CreateString(CLASSIC_HID_TRANSPORT));
    cJSON_AddStringToObject(buttons, "54", "other");
    assert(!remote_input_parse(m, &profile));
    cJSON_DeleteItemFromObject(buttons, "54");
    cJSON_AddStringToObject(buttons, "ff", "collides");
    assert(!remote_input_parse(m, &profile));
    cJSON_DeleteItemFromObject(buttons, "ff");
    cJSON_AddStringToObject(buttons, "fe", "not a key");
    assert(!remote_input_parse(m, &profile));
    cJSON_DeleteItemFromObject(buttons, "fe");
    assert(remote_input_parse(m, &profile));
    cJSON_SetNumberValue(cJSON_GetObjectItem(r, "length"), 65);
    assert(!remote_input_parse(m, &profile));
    cJSON_SetNumberValue(cJSON_GetObjectItem(r, "length"), 13);
    cJSON_SetNumberValue(cJSON_GetObjectItem(r, "key_offset"), 1);
    assert(!remote_input_parse(m, &profile));
    cJSON_SetNumberValue(cJSON_GetObjectItem(r, "key_offset"), 13);
    assert(!remote_input_parse(m, &profile));
    assert(install_manifest(m, err, sizeof(err)) != 0);
    assert(strstr(err, "remote input") && plugin_mgr_is_running(PS3_ID));
    cJSON_SetNumberValue(cJSON_GetObjectItem(r, "key_offset"), 5);

    /* What the key codes mean: "ps3-bd" allows classic:* passthrough, another space or none does not */
    assert(remote_input_parse(m, &profile) && profile.ps3_codes == 1);
    cJSON_ReplaceItemInObject(def, "code_space", cJSON_CreateString("other-remote"));
    assert(remote_input_parse(m, &profile) && profile.ps3_codes == 0);
    cJSON_ReplaceItemInObject(def, "code_space", cJSON_CreateString("PS3 BD"));
    assert(!remote_input_parse(m, &profile));
    cJSON_ReplaceItemInObject(def, "code_space", cJSON_CreateNumber(1));
    assert(!remote_input_parse(m, &profile));
    cJSON_DeleteItemFromObject(def, "code_space");
    assert(remote_input_parse(m, &profile) && profile.ps3_codes == 0);
    cJSON_AddStringToObject(def, "code_space", "ps3-bd");

    /* Pairing: the Class of Device is a whole number of 13 bits, two inquiry modes, a PIN of digits */
    {
        const struct { const char *field, *value; int ok; } cases[] = {
            { "cod", "8191", 1 }, { "cod", "8192", 0 }, { "cod", "1.5", 0 }, { "cod", "-1", 0 },
            { "inquiry", "\"general\"", 1 }, { "inquiry", "\"auto\"", 0 },
            { "pin", "\"1234567890123456\"", 1 }, { "pin", "\"12345678901234567\"", 0 },
            { "pin", "\"12a4\"", 0 }, { "pin", "\"\"", 0 },
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            cJSON *c = cJSON_Duplicate(m, 1);
            cJSON *p = cJSON_GetObjectItem(cJSON_GetObjectItem(c, "remote_definition"), "pairing");
            cJSON_ReplaceItemInObject(p, cases[i].field, cJSON_Parse(cases[i].value));
            assert(remote_input_parse(c, &profile) == cases[i].ok);
            cJSON_Delete(c);
        }
    }

    /* Extra file inside a remote archive is refused */
    {
        char *rtext = cJSON_PrintUnformatted(m);
        sh("rm -rf " SRC " && mkdir -p " SRC);
        write_file(SRC "/manifest.json", rtext, 0);
        write_file(SRC "/extra.sh", "echo", 1);
        free(rtext);
        sh("tar -czf /tmp/remote.tar.gz -C " SRC " manifest.json extra.sh");
        assert(plugin_mgr_install_archive("/tmp/remote.tar.gz", NULL, err, sizeof(err)) != 0 &&
               strstr(err, "only manifest.json"));
    }

    /* Legacy executable plugin with "kind": "remote" (no remote_definition) stays a process */
    {
        make_src("legacy-remote", "1.0.0", "exec sleep 309");
        cJSON *lm = cJSON_Parse("{\"id\":\"legacy-remote\",\"name\":\"Legacy Remote\","
            "\"version\":\"1.0.0\",\"kind\":\"remote\",\"entrypoint\":\"bin/drv\","
            "\"files\":[\"manifest.json\",\"bin/drv\"]}");
        char *ltxt = cJSON_PrintUnformatted(lm);
        write_file(SRC "/manifest.json", ltxt, 0);
        free(ltxt);
        cJSON_Delete(lm);
        pack("/tmp/legacy_remote.tar.gz");
        assert(plugin_mgr_install_archive("/tmp/legacy_remote.tar.gz", NULL, err, sizeof(err)) == 0);
        assert(plugin_mgr_is_running("legacy-remote") && installed_field("legacy-remote", "pid") > 0);
        assert(plugin_mgr_uninstall("legacy-remote") == 0);
    }

    /* Removal keeps the pairing and the key map, and a restart installs nothing back */
    write_file(ROOT "/bt_classic_input", "test", 0);
    write_file(ROOT "/bt_remote_map.json", "{}", 0);
    assert(plugin_mgr_uninstall(PS3_ID) == 0);
    assert(!plugin_mgr_is_running(PS3_ID));
    assert(access(ROOT "/bt_classic_input", R_OK) == 0 && access(ROOT "/bt_remote_map.json", R_OK) == 0);
    assert(plugin_mgr_init() == 0 && installed_field(PS3_ID, "enabled") == -1);
    assert(install_manifest(m, err, sizeof(err)) == 0);
    assert(plugin_mgr_is_running(PS3_ID));
    cJSON_Delete(m);
    printf("[+] Remote plugin install, stop, disabled update, one BD channel, validation, removal passed.\n");
}

/* A data-only output plugin (ps3, from the catalog): a device the Hub drives over bluetooth-bd-v1 */
static void test_output_plugin(void) {
    char err[256];
    cJSON *m = cJSON_Parse("{\"id\":\"ps3\",\"name\":\"PlayStation 3\",\"version\":\"1.0.0\",\"kind\":\"device\","
        "\"platform\":\"any\",\"output_definition\":{\"transport\":\"bluetooth-bd-v1\",\"pairing_profile\":\"ps3\"},"
        "\"device_definition\":{\"device_type\":\"ps3\",\"display_name\":\"PlayStation 3\",\"default_commands\":["
        "{\"name\":\"DirectionUp\",\"keyCode\":\"PS3:54\"},{\"name\":\"PS\",\"keyCode\":\"ps3:43\"}]}}");
    assert(m && install_manifest(m, err, sizeof(err)) == 0);
    /* nothing runs: on is running, no process, no Classic HID channel */
    assert(plugin_mgr_is_running("ps3") && installed_field("ps3", "running") == 1 &&
           installed_field("ps3", "pid") == -2);
    char owner[64];
    assert(!plugin_mgr_classic_input(owner, sizeof(owner)) || strcmp(owner, "ps3"));
    /* the key path knows it without its manifest: 1 on, -1 stopped or disabled, 0 no output plugin */
    assert(plugin_mgr_output_plugin_state("ps3") == 1 && plugin_mgr_output_plugin_state("other") == 0);
    assert(rename(ROOT "/plugins/ps3/manifest.json", ROOT "/ps3_manifest") == 0);
    assert(plugin_mgr_output_plugin_state("ps3") == 1);
    assert(rename(ROOT "/ps3_manifest", ROOT "/plugins/ps3/manifest.json") == 0);
    assert(plugin_mgr_stop("ps3") == 0 && !plugin_mgr_is_running("ps3"));
    assert(plugin_mgr_output_plugin_state("ps3") == -1);
    plugin_mgr_watchdog_tick();
    assert(!plugin_mgr_is_running("ps3"));
    assert(plugin_mgr_start("ps3") == 0 && plugin_mgr_is_running("ps3"));
    assert(plugin_mgr_set_enabled("ps3", 0) == 0 && !plugin_mgr_is_running("ps3") && plugin_mgr_start("ps3") != 0);
    /* found again at a start of hub_daemon and kept by an update, also while disabled */
    assert(plugin_mgr_init() == 0 && plugin_mgr_output_plugin_state("ps3") == -1);
    assert(install_manifest(m, err, sizeof(err)) == 0 && plugin_mgr_output_plugin_state("ps3") == -1);
    assert(plugin_mgr_set_enabled("ps3", 1) == 0 && plugin_mgr_is_running("ps3"));
    /* refused: another transport, a program, a command that is no key code, a file */
    const char *bad[][2] = {
        { "output_definition", "{\"transport\":\"bluetooth-le-v1\"}" },
        { "output_definition", "{\"transport\":\"classic-hid-input-v1\"}" }, /* the input's name */
        { "entrypoint", "\"bin/x\"" },
        { "events", "[\"command_sent\"]" }, /* no program that could take them */
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        cJSON *b = cJSON_Duplicate(m, 1);
        cJSON_DeleteItemFromObject(b, bad[i][0]);
        cJSON_AddItemToObject(b, bad[i][0], cJSON_Parse(bad[i][1]));
        assert(install_manifest(b, err, sizeof(err)) != 0 && strstr(err, "utput plugin"));
        cJSON_Delete(b);
    }
    const char *codes[] = { "PLUGIN:ps3:Up", "PS3:5", "PS3:5G", "PS3:543" };
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        cJSON *b = cJSON_Duplicate(m, 1);
        cJSON *c = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(b, "device_definition"), "default_commands"), 0);
        cJSON_ReplaceItemInObject(c, "keyCode", cJSON_CreateString(codes[i]));
        assert(install_manifest(b, err, sizeof(err)) != 0 && strstr(err, "key codes"));
        cJSON_Delete(b);
    }
    char *text = cJSON_PrintUnformatted(m);
    sh("rm -rf " SRC " && mkdir -p " SRC);
    write_file(SRC "/manifest.json", text, 0);
    write_file(SRC "/extra.sh", "echo", 1);
    free(text);
    sh("tar -czf /tmp/remote.tar.gz -C " SRC " manifest.json extra.sh");
    assert(plugin_mgr_install_archive("/tmp/remote.tar.gz", NULL, err, sizeof(err)) != 0 &&
           strstr(err, "only manifest.json"));
    assert(plugin_mgr_is_running("ps3") && plugin_mgr_uninstall("ps3") == 0 && !plugin_mgr_is_running("ps3"));
    assert(plugin_mgr_output_plugin_state("ps3") == 0);
    cJSON_Delete(m);
    printf("[+] Output plugin: data only, on without a process, stop/start/disable, refusals.\n");
}

/* The app themes plugin_mgr_app_themes_json() lists: id, base and tokens of the enabled ones */
static int app_theme_listed(const char *id, const char *base) {
    int found = 0;
    cJSON *l = plugin_mgr_app_themes_json(), *i;
    cJSON_ArrayForEach(i, l) {
        if (strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(i, "id")), id) != 0) continue;
        const cJSON *tokens = cJSON_GetObjectItem(i, "tokens");
        found = !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(i, "base")), base) &&
                !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(tokens, "--canvas")), "#101820");
    }
    cJSON_Delete(l);
    return found;
}

/* A data-only app theme: colours of the web and mobile app, never a process */
static void test_app_theme(void) {
    char err[256];
    cJSON *m = cJSON_Parse("{\"id\":\"ocean\",\"name\":\"Ocean\",\"version\":\"1.0.0\",\"platform\":\"any\","
        "\"app_theme\":{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"#101820\",\"--primary\":\"rgb(64 160 255)\","
        "\"--scrim\":\"rgb(10 14 23 / 72%)\",\"--radius-card\":\"12px\"}}}");
    assert(m && install_manifest(m, err, sizeof(err)) == 0);
    assert(plugin_mgr_is_running("ocean") && installed_field("ocean", "pid") == -2);
    cJSON *l = plugin_mgr_get_installed_json(), *i;
    cJSON_ArrayForEach(i, l) {
        if (!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(i, "id")), "ocean"))
            assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(i, "kind")), "app-theme"));
    }
    cJSON_Delete(l);
    assert(app_theme_listed("ocean", "dark"));
    /* stopped or disabled: not offered to the app; the watchdog starts nothing */
    assert(plugin_mgr_stop("ocean") == 0 && !plugin_mgr_is_running("ocean") && !app_theme_listed("ocean", "dark"));
    plugin_mgr_watchdog_tick();
    assert(!plugin_mgr_is_running("ocean"));
    assert(plugin_mgr_start("ocean") == 0 && app_theme_listed("ocean", "dark"));
    assert(plugin_mgr_set_enabled("ocean", 0) == 0 && !app_theme_listed("ocean", "dark"));
    assert(plugin_mgr_set_enabled("ocean", 1) == 0 && app_theme_listed("ocean", "dark"));
    /* refused: no CSS beyond a colour or a length, no program, no other definition */
    const char *bad[][2] = {
        { "app_theme", "{\"base\":\"blue\",\"tokens\":{\"--canvas\":\"#000\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"canvas\":\"#000\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--Canvas\":\"#000\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"url(https://x.example/a.png)\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"#000; background: red\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"image-set(x)\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"xrgb(0 0 0)\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"-rgb(0 0 0)\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"var(--x)\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"#12345\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"rgb(0 0 0) #000\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":\"\\\"a\\\"\"}}" },
        { "app_theme", "{\"base\":\"dark\",\"tokens\":{\"--canvas\":5}}" },
        { "entrypoint", "\"bin/x\"" },
        { "events", "[\"config_changed\"]" },
        { "output_definition", "{\"transport\":\"bluetooth-bd-v1\"}" },
    };
    for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
        cJSON *b = cJSON_Duplicate(m, 1);
        cJSON_DeleteItemFromObject(b, bad[k][0]);
        cJSON_AddItemToObject(b, bad[k][0], cJSON_Parse(bad[k][1]));
        assert(install_manifest(b, err, sizeof(err)) != 0 && strstr(err, "pp theme"));
        cJSON_Delete(b);
    }
    char *text = cJSON_PrintUnformatted(m);
    sh("rm -rf " SRC " && mkdir -p " SRC);
    write_file(SRC "/manifest.json", text, 0);
    write_file(SRC "/style.css", "body{}", 0);
    free(text);
    sh("tar -czf /tmp/remote.tar.gz -C " SRC " manifest.json style.css");
    assert(plugin_mgr_install_archive("/tmp/remote.tar.gz", NULL, err, sizeof(err)) != 0 &&
           strstr(err, "only manifest.json"));
    /* a manifest changed by hand after the install is not offered */
    write_file(ROOT "/plugins/ocean/manifest.json",
               "{\"id\":\"ocean\",\"version\":\"1.0.0\",\"platform\":\"any\",\"app_theme\":{\"base\":\"dark\","
               "\"tokens\":{\"--canvas\":\"url(x)\"}}}", 0);
    assert(!app_theme_listed("ocean", "dark"));
    assert(plugin_mgr_uninstall("ocean") == 0 && !plugin_mgr_is_running("ocean"));
    cJSON_Delete(m);
    printf("[+] App theme: data only, listed while on, stop/start/disable, refusals.\n");
}

#ifdef PLUGIN_UPDATE_TESTS
#include "plugin_update_cases.h"
#endif

/* What the last dropped on-demand command said (plugin_drop_fn) */
static volatile int od_drops;
static unsigned od_seq;
static char od_req[32], od_why[128];
static void od_dropped(const char *req_id, unsigned seq, const char *reason) {
    od_seq = seq;
    snprintf(od_req, sizeof(od_req), "%s", req_id);
    snprintf(od_why, sizeof(od_why), "%s", reason);
    __atomic_add_fetch(&od_drops, 1, __ATOMIC_RELEASE);
}
static void od_wait_drops(int n, int ms) {
    for (; __atomic_load_n(&od_drops, __ATOMIC_ACQUIRE) < n && ms > 0; ms -= 20) usleep(20000);
}
static int od_out_has(const char *text) {
    char buf[1024] = {0};
    FILE *f = fopen("/tmp/test_od_out", "r");
    if (!f) return 0;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    return strstr(buf, text) != NULL;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0); /* progress survives an abort in CI logs */
    char err[256] = {0};
    int rc;
    printf("[*] Running Plugin Manager Core Unit Tests...\n");
    sh("rm -rf " ROOT " && mkdir -p " ROOT "/config");
    /* no repository: the catalog is empty and no test goes to the network */
    write_file(ROOT "/config/repositories.json", "[]\n", 0);
    unlink(RUN "/marketplace_cache.json");
    /* /tmp has no size here (statfs of /proc, as ramfs on the Hub): free RAM is read from this */
    write_file(PLUGIN_MEMINFO_PATH, MEMINFO_PLENTY, 0);

#ifdef PLUGIN_UPDATE_TESTS
    test_space_updates();
    test_update_rules();
#ifdef PLUGIN_UPDATE_TESTS_ONLY
    return 0;
#endif
#endif

    /* 1. Unreadable and corrupt archives */
    assert(plugin_mgr_install_archive("/tmp/non_existent_archive.tar.gz", NULL, err, sizeof(err)) == -1 && err[0]);
    write_file("/tmp/test_corrupt.tar.gz", "This is garbage data, not a gzip archive\n", 0);
    assert(plugin_mgr_install_archive("/tmp/test_corrupt.tar.gz", NULL, err, sizeof(err)) == -1);
    unlink("/tmp/test_corrupt.tar.gz");
    printf("[+] Unreadable and corrupt archives refused.\n");

    /* 2. Manifest validation runs in the firmware: each bad manifest is refused */
    static const char *const bad_manifests[][2] = {
        { "{\"id\": \"../x\", \"version\": \"1\", \"entrypoint\": \"bin/drv\"}", "plugin id" },
        { "{\"id\": \"ok\", \"entrypoint\": \"bin/drv\"}", "version" },
        { "{\"id\": \"ok\", \"version\": \"1\"}", "entrypoint" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"/bin/sh\"}", "entrypoint" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/missing\"}", "not in the plugin" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"config_fields\": 5}}", "array" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"config_fields\": [null]}}", "key" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"L\", \"range\": [100, 1]}]}}", "range" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"L\", \"range\": [1.5, 9]}]}}", "range" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"L\", \"range\": [1]}]}}", "range" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\", \"irKeyCode\": 5}]}}", "irKeyCode" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\", \"irKeyCode\": \"\"}]}}", "irKeyCode" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\", \"irWhen\": \"a b\"}]}}", "irWhen" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\", \"irWhen\": true}]}}", "irWhen" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"optional_commands\": [{\"name\": \"L\", \"range\": [100, 1]}]}}", "range" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"optional_commands\": [{\"name\": \"H\", \"irKeyCode\": \"\"}]}}", "irKeyCode" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"optional_commands\": [{\"name\": \"H\", \"irWhen\": \"a b\"}]}}", "irWhen" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}, {\"name\": \"M\", \"transport\": \"macro\", \"macroSteps\": []}]}}", "needs 1 to" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}, {\"name\": \"M\", \"transport\": \"macro\", \"macroSteps\": [7]}]}}", "must be an object" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}, {\"name\": \"M\", \"transport\": \"macro\", \"macroSteps\": [{\"command\": \"Typo\"}]}]}}", "not in default_commands" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}, {\"name\": \"M\", \"transport\": \"macro\", \"macroSteps\": [{\"command\": \"M\"}]}]}}", "is a macro too" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}, {\"name\": \"M\", \"transport\": \"macro\", \"macroSteps\": [{\"transport\": \"plugin\"}]}]}}", "names no command" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}, {\"name\": \"M\", \"transport\": \"macro\", \"macroSteps\": [{\"type\": \"delay\"}]}]}}", "needs a delay" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}, {\"name\": \"M\", \"transport\": \"macro\", \"macroSteps\": [{\"type\": \"delay\", \"delay\": 120001}]}]}}", "needs a delay" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}], \"optional_commands\": [{\"name\": \"O\"}, {\"name\": \"M\", \"transport\": \"macro\", \"macroSteps\": [{\"command\": \"O\"}]}]}}", "not in default_commands" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}, {\"name\": \"M\", \"transport\": \"macro\", \"macroSteps\": [{\"command\": \"H\", \"stopOnError\": \"yes\"}]}]}}", "true or false" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {\"default_commands\": [{\"name\": \"H\"}, {\"name\": \"M\", \"macroSteps\": [{\"command\": \"H\"}]}]}}", "needs \"transport\"" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"requires_libs\": \"libbearssl.so.0\"}", "must be an array" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"requires_libs\": [\"../lib/x.so\"]}", "bad library name" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"requires_libs\": [\"libnope.so.0\"]}", "does not have" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"needs\": \"ipv6\"}", "needs must be an array" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"needs\": [6]}", "bad entry" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"needs\": [\"zigbee\"]}", "does not provide" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"events\": \"device_state\"}", "events must be an array" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"events\": []}", "events must be an array" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"events\": [1]}", "events must be an array" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"events\": [\"\"]}", "events must be an array" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"events\": [\"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\"]}", "events must be an array" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"events\": [\"e0\",\"e1\",\"e2\",\"e3\",\"e4\",\"e5\",\"e6\",\"e7\",\"e8\",\"e9\",\"e10\",\"e11\",\"e12\",\"e13\",\"e14\",\"e15\",\"e16\"]}", "events must be an array" },
        /* the reporter name of Home Assistant state reports (docs/API.md 13.4) */
        { "{\"id\": \"ha\", \"version\": \"1\", \"entrypoint\": \"bin/drv\"}", "reserved" },
        /* a remote plugin package (docs/REMOTE_PLUGINS.md) goes through /api/remote-plugins */
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"target\": \"remote\"}", "for the screen remotes" },
        { "{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"target\": 1}", "for the screen remotes" },
    };
    for (size_t i = 0; i < sizeof(bad_manifests) / sizeof(bad_manifests[0]); i++) {
        make_src("ok", "1", "exec sleep 300");
        write_file(SRC "/manifest.json", bad_manifests[i][0], 0);
        pack("/tmp/test_bad.tar.gz");
        rc = plugin_mgr_install_archive("/tmp/test_bad.tar.gz", NULL, err, sizeof(err));
        if (rc != -1 || !strstr(err, bad_manifests[i][1])) {
            fprintf(stderr, "manifest %zu: rc=%d err=%s\n", i, rc, err);
            assert(0);
        }
    }
    /* a manifest over the 32 KB cap is named as such, not as a missing one */
    make_src("ok", "1", "exec sleep 300");
    sh("{ printf '{\"id\": \"ok\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"pad\": \"'; "
       "i=0; while [ $i -lt 33 ]; do printf '%01024d' 0; i=$((i+1)); done; printf '\"}'; } > " SRC "/manifest.json");
    pack("/tmp/test_bad.tar.gz");
    rc = plugin_mgr_install_archive("/tmp/test_bad.tar.gz", NULL, err, sizeof(err));
    if (rc != -1 || !strstr(err, "larger than 32 KB")) {
        fprintf(stderr, "large manifest: rc=%d err=%s\n", rc, err);
        assert(0);
    }
    assert(access(ROOT "/plugins/ok", F_OK) != 0);
    unlink("/tmp/test_bad.tar.gz");
    printf("[+] Bad manifests refused (id, version, entrypoint, config_fields, command range, irKeyCode, irWhen, requires_libs, needs, events).\n");

    /* "events": names this Hub does not know are no error; what is left goes to the plugin, and the Hub
     * knows who takes what for as long as the plugin runs */
    make_src("evuser", "1", "echo \"ev=$HARMONY_EVENTS\" > " ROOT "/evuser.env; exec sleep 300");
    write_file(SRC "/manifest.json", "{\"id\": \"evuser\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"events\": "
               "[\"media_watch\", \"device_state:all\", \"command_sent\", \"command_sent\", \"command_sent:none\"]}", 0);
    pack("/tmp/test_ev.tar.gz");
    plugin_taker_t takers[PLUGIN_TAKERS_MAX];
    assert(plugin_mgr_event_takers(PLUGIN_EV_COMMAND_SENT, takers) == 0 && !plugin_mgr_event_wanted(PLUGIN_EV_DEVICE_STATE));
    rc = plugin_mgr_install_archive("/tmp/test_ev.tar.gz", NULL, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "events install: rc=%d err=%s\n", rc, err);
    assert(rc == 0 && plugin_mgr_is_running("evuser"));
    assert(plugin_mgr_event_takers(PLUGIN_EV_COMMAND_SENT, takers) == 1 && strcmp(takers[0].id, "evuser") == 0 && !takers[0].all);
    assert(plugin_mgr_event_takers(PLUGIN_EV_DEVICE_STATE, takers) == 1 && takers[0].all);
    assert(plugin_mgr_event_takers(PLUGIN_EV_ACTIVITY_STATE, takers) == 0 && !plugin_mgr_event_wanted(PLUGIN_EV_CONFIG_CHANGED));
    {
        char *txt = NULL;
        size_t len = 0;
        for (int i = 0; i < 100 && !(txt && strchr(txt, '\n')); i++) {
            free(txt);
            usleep(20000);
            txt = read_file_text_alloc(ROOT "/evuser.env", 256, &len);
        }
        if (!txt || strcmp(txt, "ev=device_state:all,command_sent\n") != 0) fprintf(stderr, "HARMONY_EVENTS: %s\n", txt ? txt : "(none)");
        assert(txt && strcmp(txt, "ev=device_state:all,command_sent\n") == 0);
        free(txt);
    }
    assert(plugin_mgr_stop("evuser") == 0 && !plugin_mgr_event_wanted(PLUGIN_EV_COMMAND_SENT));
    assert(plugin_mgr_event_takers(PLUGIN_EV_DEVICE_STATE, takers) == 0);
    assert(plugin_mgr_start("evuser") == 0 && plugin_mgr_event_wanted(PLUGIN_EV_COMMAND_SENT));
    assert(plugin_mgr_uninstall("evuser") == 0 && !plugin_mgr_event_wanted(PLUGIN_EV_COMMAND_SENT));
    unlink("/tmp/test_ev.tar.gz");
    unlink(ROOT "/evuser.env");
    printf("[+] events: known names reach the plugin, takers follow its starts and stops.\n");

    /* A command with an infrared alternative (irKeyCode, irWhen) is accepted */
    make_src("iralt", "1", "exec sleep 300");
    write_file(SRC "/manifest.json",
               "{\"id\": \"iralt\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {"
               "\"config_fields\": [{\"key\": \"hdmi_via_ir\", \"type\": \"boolean\"}], \"default_commands\": ["
               "{\"name\": \"HDMI 2\", \"keyCode\": \"PLUGIN:iralt:KEY_HDMI2\", \"irKeyCode\": \"G:GoVideoO1 32 Bit:()(0xE0E07D82)():3\","
               " \"irWhen\": \"hdmi_via_ir\"}]}}", 0);
    pack("/tmp/test_iralt.tar.gz");
    rc = plugin_mgr_install_archive("/tmp/test_iralt.tar.gz", NULL, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "irKeyCode install: rc=%d err=%s\n", rc, err);
    assert(rc == 0);
    plugin_mgr_uninstall("iralt");
    unlink("/tmp/test_iralt.tar.gz");
    printf("[+] default_commands with irKeyCode and irWhen: installed.\n");

    /* The sequence of docs/PLUGINS.md is accepted, its step names in any case; 33 steps are not */
    for (int nsteps = 32; nsteps <= 33; nsteps++) {
        char man[4096];
        int l = snprintf(man, sizeof(man),
                         "{\"id\": \"seq\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {"
                         "\"default_commands\": [{\"name\": \"PortCheck\"}, {\"name\": \"Home\"},"
                         " {\"name\": \"WakeAndHome\", \"transport\": \"macro\", \"macroSteps\": ["
                         "{\"type\": \"command\", \"command\": \"portcheck\", \"stopOnError\": true},"
                         " {\"type\": \"delay\", \"delay\": 500}");
        for (int i = 2; i < nsteps; i++)
            l += snprintf(man + l, sizeof(man) - (size_t)l, ", {\"type\": \"command\", \"command\": \"Home\"}");
        snprintf(man + l, sizeof(man) - (size_t)l, "]}]}}");
        make_src("seq", "1", "exec sleep 300");
        write_file(SRC "/manifest.json", man, 0);
        pack("/tmp/test_seq.tar.gz");
        rc = plugin_mgr_install_archive("/tmp/test_seq.tar.gz", NULL, err, sizeof(err));
        if (rc != (nsteps > 32 ? -1 : 0) || (rc && !strstr(err, "needs 1 to 32"))) {
            fprintf(stderr, "sequence of %d steps: rc=%d err=%s\n", nsteps, rc, err);
            assert(0);
        }
        if (rc == 0) plugin_mgr_uninstall("seq");
    }
    unlink("/tmp/test_seq.tar.gz");
    printf("[+] default_commands with a command sequence: 32 steps installed, 33 refused.\n");

    /* Valid optional_commands with range, irKeyCode and irWhen are accepted */
    make_src("optcmd", "1", "exec sleep 300");
    write_file(SRC "/manifest.json",
               "{\"id\": \"optcmd\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"device_definition\": {"
               "\"config_fields\": [{\"key\": \"hdmi_via_ir\", \"type\": \"boolean\"}], \"default_commands\": [{\"name\": \"Home\"}],"
               " \"optional_commands\": ["
               "{\"name\": \"GoHome\", \"transport\": \"macro\", \"macroSteps\": [{\"type\": \"delay\", \"delay\": 120000},"
               " {\"command\": \"Home\"}]},"
               "{\"name\": \"Optical\", \"keyCode\": \"PLUGIN:optcmd:KEY_OPTICAL\", \"range\": [0, 10],"
               " \"irKeyCode\": \"G:GoVideoO1 32 Bit:()(0xE0E07D82)():3\", \"irWhen\": \"hdmi_via_ir\"}]}}", 0);
    pack("/tmp/test_optcmd.tar.gz");
    rc = plugin_mgr_install_archive("/tmp/test_optcmd.tar.gz", NULL, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "optcmd install: rc=%d err=%s\n", rc, err);
    assert(rc == 0);
    plugin_mgr_uninstall("optcmd");
    unlink("/tmp/test_optcmd.tar.gz");
    printf("[+] optional_commands with range, irKeyCode, irWhen and a sequence of default_commands: installed.\n");

    /* A library the Hub has (HARMONY_PLUGIN_LIB_DIR) is accepted */
    sh("mkdir -p " ROOT "/lib && : > " ROOT "/lib/libok.so.0");
    make_src("libuser", "1", "exec sleep 300");
    write_file(SRC "/manifest.json",
               "{\"id\": \"libuser\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"requires_libs\": [\"libok.so.0\"]}", 0);
    pack("/tmp/test_libuser.tar.gz");
    rc = plugin_mgr_install_archive("/tmp/test_libuser.tar.gz", NULL, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "requires_libs install: rc=%d err=%s\n", rc, err);
    assert(rc == 0);
    plugin_mgr_uninstall("libuser");
    unlink("/tmp/test_libuser.tar.gz");
    sh("rm -rf " ROOT "/lib");
    printf("[+] requires_libs with a library the Hub has: installed.\n");

    /* "needs": ["ipv6"]: the start writes the marker that lets modprobe.sh load IPv6 and loads it;
     * the marker goes with the last plugin that needed it, unless someone else wrote it */
    write_file(ROOT "/modprobe", "#!/bin/sh\necho \"$*\" >> " ROOT "/modprobe_calls\n", 1);
    unlink(ROOT "/modprobe_calls");
    unlink(HARMONY_IPV6_MARKER);
    make_src("v6user", "1", "exec sleep 300");
    write_file(SRC "/manifest.json",
               "{\"id\": \"v6user\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"needs\": [\"ipv6\"]}", 0);
    pack("/tmp/test_v6user.tar.gz");
    /* a Hub that cannot load IPv6 (stock or older firmware: no ipv6.ko in modules.dep) refuses
     * the plugin at install, as for an unknown need, instead of starting it without IPv6 */
    write_file(HARMONY_MODULES_DEP, "kernel/net/bridge/bridge.ko: kernel/net/802/stp.ko\nkernel/net/802/stp.ko:\n", 0);
    rc = plugin_mgr_install_archive("/tmp/test_v6user.tar.gz", NULL, err, sizeof(err));
    assert(rc == -1 && strstr(err, "does not provide"));
    assert(access(ROOT "/plugins/v6user", F_OK) != 0 && access(HARMONY_IPV6_MARKER, F_OK) != 0);
    unlink(HARMONY_MODULES_DEP);
    rc = plugin_mgr_install_archive("/tmp/test_v6user.tar.gz", NULL, err, sizeof(err));
    assert(rc == -1 && strstr(err, "does not provide"));
    write_file(HARMONY_MODULES_DEP, "kernel/net/ipv6/ipv6.ko: kernel/lib/crypto/libsha1.ko\nkernel/lib/crypto/libsha1.ko:\n", 0);
    /* a temporary marker a cut write left counts for nothing and is written over */
    write_file(HARMONY_IPV6_MARKER ".tmp", "", 0);
    rc = plugin_mgr_install_archive("/tmp/test_v6user.tar.gz", NULL, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "needs ipv6 install: rc=%d err=%s\n", rc, err);
    assert(rc == 0);
    assert(access(HARMONY_IPV6_MARKER, F_OK) == 0 && access(HARMONY_IPV6_MARKER ".tmp", F_OK) != 0);
    {
        /* the marker is complete (renamed into place), never an empty file */
        size_t n = 0;
        char *txt = read_file_text_alloc(HARMONY_IPV6_MARKER, 256, &n);
        assert(txt && strcmp(txt, "a plugin needs IPv6 (plugin_mgr)\n") == 0);
        free(txt);
    }
    {
        size_t n = 0;
        char *calls = read_file_text_alloc(ROOT "/modprobe_calls", 4096, &n);
        assert(calls && strstr(calls, "-q ipv6"));
        free(calls);
    }
    /* disabled: no enabled plugin needs it, the marker goes; enabled again: back */
    assert(plugin_mgr_set_enabled("v6user", 0) == 0);
    assert(access(HARMONY_IPV6_MARKER, F_OK) != 0);
    assert(plugin_mgr_set_enabled("v6user", 1) == 0);
    assert(access(HARMONY_IPV6_MARKER, F_OK) == 0);
    /* an update that drops the need: the marker goes (no other plugin needs it); an update that
     * adds it back writes it again */
    make_src("v6user", "2", "exec sleep 300");
    pack("/tmp/test_v6user2.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_v6user2.tar.gz", NULL, err, sizeof(err)) == 0);
    assert(access(HARMONY_IPV6_MARKER, F_OK) != 0);
    unlink("/tmp/test_v6user2.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_v6user.tar.gz", NULL, err, sizeof(err)) == 0);
    assert(access(HARMONY_IPV6_MARKER, F_OK) == 0);
    /* an update of a plugin that needs IPv6 keeps the marker */
    assert(plugin_mgr_install_archive("/tmp/test_v6user.tar.gz", NULL, err, sizeof(err)) == 0);
    assert(access(HARMONY_IPV6_MARKER, F_OK) == 0);
    plugin_mgr_uninstall("v6user");
    assert(access(HARMONY_IPV6_MARKER, F_OK) != 0);
    /* a marker that cannot be written (here its temporary file is a folder): no empty marker is
     * left, and the plugin starts all the same */
    mkdir(HARMONY_IPV6_MARKER ".tmp", 0755);
    assert(plugin_mgr_install_archive("/tmp/test_v6user.tar.gz", NULL, err, sizeof(err)) == 0);
    assert(access(HARMONY_IPV6_MARKER, F_OK) != 0);
    assert(installed_field("v6user", "pid") > 0);
    rmdir(HARMONY_IPV6_MARKER ".tmp");
    plugin_mgr_uninstall("v6user");
    /* a plugin without the need does not touch IPv6 */
    unlink(ROOT "/modprobe_calls");
    make_src("v4user", "1", "exec sleep 300");
    pack("/tmp/test_v6user.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_v6user.tar.gz", NULL, err, sizeof(err)) == 0);
    assert(access(HARMONY_IPV6_MARKER, F_OK) != 0 && access(ROOT "/modprobe_calls", F_OK) != 0);
    /* a marker written by hand stays when a plugin goes */
    write_file(HARMONY_IPV6_MARKER, "", 0);
    plugin_mgr_uninstall("v4user");
    assert(access(HARMONY_IPV6_MARKER, F_OK) == 0);
    unlink(HARMONY_IPV6_MARKER);
    unlink("/tmp/test_v6user.tar.gz");
    printf("[+] needs ipv6: marker and module at the start, marker gone with the last plugin (a hand-written one stays).\n");

    /* A plugin's C-library ABI must match the Hub's (uClibc-ng 1.0.59 breaks the 1.0.24 ABI).
     * The host build is platform "v4" (no __UCLIBC_USE_TIME64__). */
    make_src("abimismatch", "1", "exec sleep 300");
    write_file(SRC "/manifest.json",
               "{\"id\": \"abimismatch\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"platform\": \"v4-time64\"}", 0);
    pack("/tmp/test_abi.tar.gz");
    rc = plugin_mgr_install_archive("/tmp/test_abi.tar.gz", NULL, err, sizeof(err));
    assert(rc == -1 && strstr(err, "platform"));
    assert(access(ROOT "/plugins/abimismatch", F_OK) != 0);
    make_src("abimatch", "1", "exec sleep 300");  /* no platform field: v4 */
    pack("/tmp/test_abi.tar.gz");
    rc = plugin_mgr_install_archive("/tmp/test_abi.tar.gz", NULL, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "platform match install: rc=%d err=%s\n", rc, err);
    assert(rc == 0);
    /* installed, then its manifest changed on disk (a plugin of the other platform left over
     * from before an OTA): it is not started */
    plugin_mgr_stop("abimatch");
    write_file(ROOT "/plugins/abimatch/manifest.json",
               "{\"id\": \"abimatch\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"platform\": \"v4-time64\"}", 0);
    assert(plugin_mgr_start("abimatch") != 0);
    plugin_mgr_uninstall("abimatch");
    make_src("abiany", "1", "exec sleep 300");  /* a shell-only plugin: every platform */
    write_file(SRC "/manifest.json",
               "{\"id\": \"abiany\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"platform\": \"any\"}", 0);
    pack("/tmp/test_abi.tar.gz");
    rc = plugin_mgr_install_archive("/tmp/test_abi.tar.gz", NULL, err, sizeof(err));
    assert(rc == 0);
    plugin_mgr_uninstall("abiany");
    unlink("/tmp/test_abi.tar.gz");
    printf("[+] Plugin platform gate: other platform refused at install and start, matching one installed.\n");

    /* The marketplace lists entries of this kind of box (the host build is v4, a Hub): its own
     * platform, "any", or another Hub platform (shown as not installable); never a Linux-only one
     * (harmony-ng-plugins#80) */
    {
        static const struct { const char *json; int listed; } cases[] = {
            { "{\"id\": \"a\"}", 1 },
            { "{\"id\": \"a\", \"platform\": \"v4\"}", 1 },
            { "{\"id\": \"a\", \"platform\": \"any\"}", 1 },
            { "{\"id\": \"a\", \"platform\": \"v4-time64\"}", 1 },
            { "{\"id\": \"a\", \"platform\": \"linux-arm64\"}", 0 },
            { "{\"id\": \"a\", \"platform\": \"linux-x86_64\"}", 0 },
            { "{\"id\": \"a\", \"platform\": \"v40\"}", 0 },
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            cJSON *e = cJSON_Parse(cases[i].json);
            assert(e && plugin_mgr_platform_listed(e) == cases[i].listed);
            cJSON_Delete(e);
        }
    }
    printf("[+] Marketplace: entries for another kind of box are not listed.\n");

    /* 3. Archives that write outside the unpack directory, or link, are refused before the
     * unpack. Python writes the entries: tar drops '../' when it packs. A hard link is
     * listed as a plain file by BusyBox tar ("-rw-r--r-- ... name -> target"). */
    make_src("evil", "1", "exec sleep 300");
    sh("python3 -c \"import tarfile,io\n"
       "def mk(p, extra):\n"
       "  t = tarfile.open(p, 'w:gz'); t.add('" SRC "/manifest.json', 'manifest.json'); t.add('" SRC "/bin/drv', 'bin/drv'); extra(t); t.close()\n"
       "def dotdot(t):\n"
       "  i = tarfile.TarInfo('../escaped'); i.size = 1; t.addfile(i, io.BytesIO(b'x'))\n"
       "def link(t):\n"
       "  i = tarfile.TarInfo('link'); i.type = tarfile.SYMTYPE; i.linkname = '/etc'; t.addfile(i)\n"
       "def hard(t):\n"
       "  i = tarfile.TarInfo('outside_link'); i.type = tarfile.LNKTYPE; i.linkname = '../secret'; t.addfile(i)\n"
       "mk('/tmp/test_evil_dotdot.tar.gz', dotdot); mk('/tmp/test_evil_link.tar.gz', link); mk('/tmp/test_evil_hard.tar.gz', hard)\"");
    assert(plugin_mgr_install_archive("/tmp/test_evil_dotdot.tar.gz", NULL, err, sizeof(err)) == -1 && strstr(err, "'..'"));
    assert(plugin_mgr_install_archive("/tmp/test_evil_link.tar.gz", NULL, err, sizeof(err)) == -1 && strstr(err, "link"));
    assert(plugin_mgr_install_archive("/tmp/test_evil_hard.tar.gz", NULL, err, sizeof(err)) == -1 && strstr(err, "link"));
    assert(access("/tmp/escaped", F_OK) != 0);
    assert(access(ROOT "/plugins/evil", F_OK) != 0);
    sh("rm -f /tmp/test_evil_dotdot.tar.gz /tmp/test_evil_link.tar.gz /tmp/test_evil_hard.tar.gz");
    printf("[+] Archives with '..', symlink or hard-link entries refused.\n");

    /* 4. URLs a shell or wget would read as more than a URL are refused, unfetched */
    static const char *const bad_urls[] = {
        "http://x/\"; touch /tmp/pwned; \"", "https://x/$(id).tar.gz", "https://x/`id`", "ftp://x/a.tar.gz",
        "https://x/a b.tar.gz", "-O/etc/passwd"
    };
    for (size_t i = 0; i < sizeof(bad_urls) / sizeof(bad_urls[0]); i++) {
        assert(plugin_mgr_install_from_url(bad_urls[i], NULL, err, sizeof(err)) == -1);
        assert(strstr(err, "Invalid URL") != NULL);
        assert(plugin_mgr_install_dev_raw(bad_urls[i], err, sizeof(err)) == -1);
        assert(plugin_mgr_add_repository(bad_urls[i]) == -1);
    }
    assert(access("/tmp/pwned", F_OK) != 0);
    printf("[+] Unsafe URLs refused.\n");

    /* 5. A URL install needs a SHA-256: none given and no catalog entry is refused unfetched */
    assert(plugin_mgr_install_from_url("http://127.0.0.1:9/p.tar.gz", NULL, err, sizeof(err)) == -1);
    assert(strstr(err, "No SHA-256") != NULL);
    printf("[+] URL install without a SHA-256 refused.\n");

    /* 6. Device binding: only the plugin field or a plugin:<id> type, with a safe id */
    {
        char id[64];
        cJSON *d = cJSON_Parse("{\"plugin\": \"roku-ecp\", \"type\": \"Roku\"}");
        assert(plugin_mgr_device_plugin_id(d, id, sizeof(id)) == 1 && strcmp(id, "roku-ecp") == 0);
        cJSON_Delete(d);
        d = cJSON_Parse("{\"type\": \"plugin:android-tv\"}");
        assert(plugin_mgr_device_plugin_id(d, id, sizeof(id)) == 1 && strcmp(id, "android-tv") == 0);
        cJSON_Delete(d);
        d = cJSON_Parse("{\"type\": \"Television\"}"); /* free text, even if a plugin is named so */
        assert(plugin_mgr_device_plugin_id(d, id, sizeof(id)) == 0 && id[0] == '\0');
        cJSON_Delete(d);
        d = cJSON_Parse("{\"plugin\": \"../../tmp/evil\"}");
        assert(plugin_mgr_device_plugin_id(d, id, sizeof(id)) == 0);
        cJSON_Delete(d);
        assert(plugin_mgr_is_safe_id("android-tv") && !plugin_mgr_is_safe_id("../x") && !plugin_mgr_is_safe_id(""));
        assert(plugin_mgr_id_reserved("ha") == 1 && plugin_mgr_id_reserved("hub") == 1 && plugin_mgr_id_reserved("kodi") == 0);
    }
    printf("[+] Device binding by plugin field / plugin:<id> type only, safe ids only.\n");

    /* 7. Install and start: the Hub forks and execs the entrypoint, which stays in the
     * foreground with the socket as argv[1] and the HARMONY_* environment. Its own child
     * (a helper) is in the same process group. */
    make_src("test-roku", "1.2.3",
             "echo \"$1|$HARMONY_PLUGIN_ID|$HARMONY_SOCKET|$HARMONY_PLUGIN_DATA|$LD_LIBRARY_PATH\" > /tmp/test_plug_env\n"
             "sleep 300 &\necho $! > /tmp/test_plug_child\nexec sleep 300");
    pack("/tmp/test_mock_plug.tar.gz");
    unlink("/tmp/test_plug_env");
    unlink("/tmp/test_plug_child");
    /* A long inherited PATH (CI runners have one) reaches the plugin whole: a fixed buffer cut
     * it before /usr/bin, and the plugin's commands were not found */
    {
        const char *p = getenv("PATH");
        size_t n = 1200 + strlen(p ? p : "");
        char *longp = malloc(n);
        assert(longp);
        memset(longp, 0, n);
        for (int i = 0; i < 40; i++) strcat(longp, "/nonexistent/long/path/entry:");
        strcat(longp, p ? p : "/usr/bin:/bin");
        setenv("PATH", longp, 1);
        free(longp);
    }
    rc = plugin_mgr_install_archive("/tmp/test_mock_plug.tar.gz", NULL, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "install: %s\n", err);
    assert(rc == 0);
    assert(plugin_mgr_is_running("test-roku"));
    pid_t child = read_pid("/tmp/test_plug_child");
    assert(child > 1);
    int pid = installed_field("test-roku", "pid");
    if (pid <= 1) sh("cat " RUN "/test-roku.log >&2");
    assert(pid > 1);
    {
        char env[512] = {0};
        FILE *f = fopen("/tmp/test_plug_env", "r");
        assert(f && fgets(env, sizeof(env), f));
        fclose(f);
        assert(strstr(env, RUN "/test-roku.sock|test-roku|" RUN "/test-roku.sock|" ROOT "/plugin-data/test-roku"));
        /* the shared libraries for plugins: the stock ld-uClibc ignores a binary's rpath */
        assert(strstr(env, "|" ROOT "/lib"));
    }
    assert(access(ROOT "/plugins/test-roku/.source.json", F_OK) != 0); /* local archive: no source */
    /* no source: a pull would take the first catalog entry with this id, from any repository */
    assert(plugin_mgr_pull("test-roku", err, sizeof(err)) == -1 && strstr(err, "not known"));
    printf("[+] Install starts the entrypoint (pid %d, argv and environment checked).\n", pid);

    /* 8. Listing and storage */
    assert(installed_field("test-roku", "size_bytes") > 0);
    cJSON *storage = plugin_mgr_get_storage_json();
    assert(storage && cJSON_GetObjectItemCaseSensitive(storage, "total_bytes")->valuedouble > 0);
    cJSON_Delete(storage);

    /* 9. Stop: SIGTERM to the process group, the helper child goes too */
    assert(plugin_mgr_stop("test-roku") == 0);
    assert(!plugin_mgr_is_running("test-roku"));
    assert(pid_gone((pid_t)pid));
    for (int i = 0; i < 50 && !pid_gone(child); i++) usleep(20000);
    assert(pid_gone(child));
    assert(access(RUN "/test-roku.stopped", F_OK) == 0);
    printf("[+] Stop ends the plugin and its process group.\n");

    /* 10. A stale pid of another process no longer decides anything: the Hub knows its child */
    write_file(RUN "/test-roku.pid", "1\n", 0);
    assert(!plugin_mgr_is_running("test-roku"));
    unlink(RUN "/test-roku.pid");

    /* 11. Enable / disable; a reinstall keeps a disabled plugin disabled and stopped */
    assert(plugin_mgr_set_enabled("test-roku", 0) == 0);
    assert(access(ROOT "/plugins/test-roku/disabled", F_OK) == 0);
    assert(plugin_mgr_install_archive("/tmp/test_mock_plug.tar.gz", NULL, err, sizeof(err)) == 0);
    assert(access(ROOT "/plugins/test-roku/disabled", F_OK) == 0);
    assert(!plugin_mgr_is_running("test-roku"));
    assert(plugin_mgr_set_enabled("test-roku", 1) == 0);
    assert(plugin_mgr_is_running("test-roku"));
    assert(access(ROOT "/plugin-data/test-roku", F_OK) == 0);
    printf("[+] Enable/disable, reinstall keeps the disabled state.\n");

    /* 12. An install that cannot be written keeps the installed version, running.
     * A read-only plugins folder stands in for a full flash (root ignores the mode). */
    if (geteuid() != 0) {
        int pid_before = installed_field("test-roku", "pid");
        make_src("test-roku", "9.9.9", "exec sleep 300");
        pack("/tmp/test_v2.tar.gz");
        chmod(ROOT "/plugins", 0555);
        rc = plugin_mgr_install_archive("/tmp/test_v2.tar.gz", NULL, err, sizeof(err));
        chmod(ROOT "/plugins", 0755);
        assert(rc == -1 && strstr(err, "unchanged"));
        cJSON *l = plugin_mgr_get_installed_json(), *i;
        int v1 = 0;
        cJSON_ArrayForEach(i, l) {
            if (strcmp(cJSON_GetObjectItemCaseSensitive(i, "id")->valuestring, "test-roku") == 0)
                v1 = strcmp(cJSON_GetObjectItemCaseSensitive(i, "version")->valuestring, "1.2.3") == 0;
        }
        cJSON_Delete(l);
        assert(v1);
        assert(installed_field("test-roku", "pid") == pid_before);
        unlink("/tmp/test_v2.tar.gz");
        printf("[+] A failed write keeps v1 installed and running.\n");
    } else {
        printf("[~] Failed-write check skipped (running as root).\n");
    }

    /* 13. Archive SHA-256: a wrong one refuses, the right one installs */
    {
        char sha[65];
        file_sha("/tmp/test_mock_plug.tar.gz", sha);
        assert(plugin_mgr_install_archive("/tmp/test_mock_plug.tar.gz",
               "0000000000000000000000000000000000000000000000000000000000000000", err, sizeof(err)) == -1);
        assert(strstr(err, "SHA-256"));
        assert(plugin_mgr_install_archive("/tmp/test_mock_plug.tar.gz", sha, err, sizeof(err)) == 0);
    }
    printf("[+] Archive SHA-256 check (mismatch refused, match installed).\n");

    /* 14. Crash: the exit is reaped, the watchdog restarts with a growing gap, and a plugin
     * stopped by request is left alone */
    make_src("crashy", "1", "exit 3");
    pack("/tmp/test_crashy.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_crashy.tar.gz", NULL, err, sizeof(err)) == 0);
    for (int i = 0; i < 100 && plugin_mgr_is_running("crashy"); i++) usleep(20000);
    assert(!plugin_mgr_is_running("crashy"));
    plugin_mgr_watchdog_tick();
    assert(installed_field("crashy", "restarts") == 1);
    for (int i = 0; i < 100 && plugin_mgr_is_running("crashy"); i++) usleep(20000);
    plugin_mgr_watchdog_tick(); /* within the 20 s gap: no new attempt */
    assert(installed_field("crashy", "restarts") == 1);
    plugin_mgr_stop("crashy");
    plugin_mgr_watchdog_tick();
    assert(installed_field("crashy", "restarts") == 1);
    assert(plugin_mgr_uninstall("crashy") == 0);
    unlink("/tmp/test_crashy.tar.gz");
    printf("[+] Crash reaped, watchdog backoff, stop-by-request respected.\n");

    /* 15. A plugin left by a killed hub_daemon (not our child, HARMONY_PLUGIN_ID in its
     * environment) is stopped at init. A program started by hand in the plugin folder is no
     * plugin: the sweep by working directory killed it, and the shell that ran init.sh. */
    plugin_mgr_stop("test-roku");
    /* a shell that exported only the id, and a plugin of another run folder (a second test
     * daemon on the same machine), are no plugin of this hub_daemon either */
    char *const env_orphan[] = { "HARMONY_PLUGIN_ID=test-roku", "HARMONY_SOCKET=" RUN "/test-roku.sock", "PATH=/usr/bin:/bin", NULL };
    char *const env_by_hand[] = { "PATH=/usr/bin:/bin", NULL };
    char *const env_id_only[] = { "HARMONY_PLUGIN_ID=test-roku", "PATH=/usr/bin:/bin", NULL };
    char *const env_other[] = { "HARMONY_PLUGIN_ID=test-roku", "HARMONY_SOCKET=/tmp/elsewhere/test-roku.sock", "PATH=/usr/bin:/bin", NULL };
    char *const *envs[] = { env_orphan, env_by_hand, env_id_only, env_other };
    pid_t procs[4];
    for (int i = 0; i < 4; i++) {
        procs[i] = fork();
        if (procs[i] == 0) {
            if (chdir(ROOT "/plugins/test-roku") != 0) _exit(1);
            execle("/bin/sleep", "sleep", "300", (char *)NULL, envs[i]);
            _exit(1);
        }
    }
    usleep(100000);
    plugin_mgr_init();
    int st;
    for (int i = 0; i < 100 && waitpid(procs[0], &st, WNOHANG) == 0; i++) usleep(20000);
    assert(kill(procs[0], 0) != 0);
    for (int i = 1; i < 4; i++) {
        assert(waitpid(procs[i], &st, WNOHANG) == 0); /* still running */
        kill(procs[i], SIGKILL);
        waitpid(procs[i], &st, 0);
    }
    assert(plugin_mgr_is_running("test-roku")); /* enabled: started again by init */
    printf("[+] Orphan plugin process stopped at init; by hand, id only and another run folder kept; plugin started fresh.\n");

    /* 15b. The helper of a leader that died goes before the next start (each restart of a
     * plugin that forks added a copy); a copy that daemonized goes with the uninstall */
    make_src("forky", "1", "sleep 301 &\necho $! > /tmp/test_forky_child\nexec sleep 302");
    pack("/tmp/test_forky.tar.gz");
    unlink("/tmp/test_forky_child");
    assert(plugin_mgr_install_archive("/tmp/test_forky.tar.gz", NULL, err, sizeof(err)) == 0);
    pid_t helper = read_pid("/tmp/test_forky_child");
    int leader = installed_field("forky", "pid");
    assert(helper > 1 && leader > 1);
    kill(leader, SIGKILL);
    for (int i = 0; i < 100 && plugin_mgr_is_running("forky"); i++) usleep(20000);
    assert(!plugin_mgr_is_running("forky"));
    assert(!pid_gone(helper)); /* the leader alone died */
    assert(plugin_mgr_start("forky") == 0);
    for (int i = 0; i < 100 && !pid_gone(helper); i++) usleep(20000);
    assert(pid_gone(helper));
    assert(plugin_mgr_is_running("forky"));
    /* 15c. /tmp without a size (ramfs on the Hub, 0 blocks): free RAM from meminfo, which
     * refuses an unpack that would leave less than 2 MB */
    write_file(PLUGIN_MEMINFO_PATH, "MemTotal: 61440 kB\nMemFree: 100 kB\nCached: 200 kB\n", 0);
    rc = plugin_mgr_install_archive("/tmp/test_forky.tar.gz", NULL, err, sizeof(err));
    assert(rc != 0 && strstr(err, "RAM"));
    write_file(PLUGIN_MEMINFO_PATH, MEMINFO_PLENTY, 0);
    make_src("forky", "2", "setsid sleep 303 </dev/null >/dev/null 2>&1 &\necho $! > /tmp/test_forky_child\nexit 0");
    pack("/tmp/test_forky.tar.gz");
    unlink("/tmp/test_forky_child");
    assert(plugin_mgr_install_archive("/tmp/test_forky.tar.gz", NULL, err, sizeof(err)) == 0);
    pid_t daemonized = read_pid("/tmp/test_forky_child");
    assert(daemonized > 1);
    for (int i = 0; i < 100 && plugin_mgr_is_running("forky"); i++) usleep(20000);
    assert(!pid_gone(daemonized));
    assert(plugin_mgr_uninstall("forky") == 0);
    /* the sweep sends its SIGTERM at once; a missed copy would sleep 303 s, so a 10 s wait
     * for a loaded machine still catches a miss */
    for (int i = 0; i < 500 && !pid_gone(daemonized); i++) usleep(20000);
    assert(pid_gone(daemonized));
    unlink("/tmp/test_forky.tar.gz");
    unlink("/tmp/test_forky_child");
    printf("[+] Helpers of a dead leader and a daemonized copy are stopped; ramfs /tmp read from meminfo.\n");

    /* 15c2. A daemonized copy inside an exec when the uninstall sweeps: its environ reads as
     * empty for that moment, and the sweep took it for no plugin. Helpers that exec
     * themselves without end spend about a fifth of their time there; without the second
     * read of an empty environ about one in seven of them was left running. */
    make_src("execy", "1", "L='exec sh -c \"$0\" \"$0\"'\n"
             "for i in 1 2 3 4 5 6 7 8; do setsid sh -c \"$L\" \"$L\" </dev/null >/dev/null 2>&1 & echo $! >> /tmp/test_execy_children; done\n"
             "echo end >> /tmp/test_execy_children\nexit 0");
    pack("/tmp/test_execy.tar.gz");
    int execy_left = 0;
    for (int round = 0; round < 5; round++) {
        unlink("/tmp/test_execy_children");
        assert(plugin_mgr_install_archive("/tmp/test_execy.tar.gz", NULL, err, sizeof(err)) == 0);
        pid_t kids[8];
        int n_kids = 0, done = 0;
        for (int i = 0; i < 500 && !done; i++) {
            FILE *f = fopen("/tmp/test_execy_children", "r");
            char line[32];
            n_kids = 0;
            while (f && fgets(line, sizeof(line), f)) {
                if (line[0] == 'e') done = 1;
                else if (n_kids < 8) kids[n_kids++] = (pid_t)atoi(line);
            }
            if (f) fclose(f);
            if (!done) usleep(20000);
        }
        assert(done && n_kids == 8);
        for (int i = 0; i < 500 && plugin_mgr_is_running("execy"); i++) usleep(20000);
        assert(plugin_mgr_uninstall("execy") == 0);
        for (int k = 0; k < n_kids; k++) {
            /* the tick empties the leftover table (32 places) of the helpers that went: a full
             * one SIGKILLs at once, which cut the EXIT trap of 15g short */
            for (int i = 0; i < 500 && !pid_gone(kids[k]); i++) {
                plugin_mgr_tick();
                usleep(20000);
            }
            if (!pid_gone(kids[k])) {
                fprintf(stderr, "round %d: helper %d inside an exec was left running\n", round, (int)kids[k]);
                execy_left++;
                kill(kids[k], SIGKILL);
            }
        }
        plugin_mgr_tick();
    }
    unlink("/tmp/test_execy.tar.gz");
    unlink("/tmp/test_execy_children");
    assert(execy_left == 0);
    printf("[+] Daemonized copies caught inside an exec are stopped by the uninstall (40 of 40).\n");

    /* 15d. An entrypoint with a dot name (the copy skips those) is refused; v1 stays */
    make_src("dotty", "1", "exec sleep 304");
    pack("/tmp/test_dotty.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_dotty.tar.gz", NULL, err, sizeof(err)) == 0);
    make_src("dotty", "2", "exec sleep 305");
    sh("mv " SRC "/bin/drv " SRC "/bin/.drv && sed -i 's#bin/drv#bin/.drv#' " SRC "/manifest.json");
    pack("/tmp/test_dotty.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_dotty.tar.gz", NULL, err, sizeof(err)) != 0);
    assert(plugin_mgr_is_running("dotty") && manifest_has("dotty", "\"version\": \"1\""));
    assert(plugin_mgr_uninstall("dotty") == 0);
    unlink("/tmp/test_dotty.tar.gz");

    /* 15e. Two restarts at once: one waits its turn as busy, the socket the new instance
     * created stays (the older stop removed it) */
    make_src("socky", "1", "touch \"$1\"\nexec sleep 306");
    pack("/tmp/test_socky.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_socky.tar.gz", NULL, err, sizeof(err)) == 0);
    pthread_t th[2];
    for (int i = 0; i < 2; i++) pthread_create(&th[i], NULL, restart_thread, &s_restart_rc[i]);
    for (int i = 0; i < 2; i++) pthread_join(th[i], NULL);
    assert(s_restart_rc[0] == 0 || s_restart_rc[1] == 0);
    assert((s_restart_rc[0] == 0 || s_restart_rc[0] == PLUGIN_ERR_BUSY) && (s_restart_rc[1] == 0 || s_restart_rc[1] == PLUGIN_ERR_BUSY));
    for (int i = 0; i < 100 && access(RUN "/socky.sock", F_OK) != 0; i++) usleep(20000);
    usleep(200000);
    assert(access(RUN "/socky.sock", F_OK) == 0 && plugin_mgr_is_running("socky"));
    assert(plugin_mgr_uninstall("socky") == 0);
    unlink("/tmp/test_socky.tar.gz");

    /* 15f. stop or disable of an id that is not installed: not found, no marker in /tmp */
    assert(plugin_mgr_stop("never-installed") == PLUGIN_ERR_NOT_FOUND);
    assert(plugin_mgr_set_enabled("never-installed", 0) == PLUGIN_ERR_NOT_FOUND);
    assert(access(RUN "/never-installed.stopped", F_OK) != 0);
    printf("[+] Dot-named entrypoint refused, overlapping restarts keep the socket, unknown stop is 404.\n");

    /* 15g. A helper's EXIT trap (2 s here, about 5 s for ps5-wake) is not cut: one SIGTERM,
     * the SIGKILL only after the grace (3 s in this build). A stop whose leader exits on
     * SIGTERM sends its group no second one; a start after the leader died does not wait. */
    make_src("trappy", "1",
             "( trap 'sleep 2; touch /tmp/test_trap_done; exit 0' TERM; while :; do sleep 1 & wait $!; done ) &\n"
             "echo $! > /tmp/test_trap_child\nexec sleep 310");
    pack("/tmp/test_trappy.tar.gz");
    unlink("/tmp/test_trap_done");
    unlink("/tmp/test_trap_child");
    assert(plugin_mgr_install_archive("/tmp/test_trappy.tar.gz", NULL, err, sizeof(err)) == 0);
    pid_t trap_child = read_pid("/tmp/test_trap_child");
    assert(trap_child > 1);
    usleep(200000);
    assert(plugin_mgr_stop("trappy") == 0);
    for (int i = 0; i < 150 && access("/tmp/test_trap_done", F_OK) != 0; i++) {
        plugin_mgr_tick();
        usleep(20000);
    }
    assert(access("/tmp/test_trap_done", F_OK) == 0);
    unlink("/tmp/test_trap_done");
    unlink("/tmp/test_trap_child");
    assert(plugin_mgr_start("trappy") == 0);
    trap_child = read_pid("/tmp/test_trap_child");
    assert(trap_child > 1);
    usleep(200000);
    kill(installed_field("trappy", "pid"), SIGKILL);
    for (int i = 0; i < 100 && plugin_mgr_is_running("trappy"); i++) usleep(20000);
    {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        assert(plugin_mgr_start("trappy") == 0);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
        assert(ms < 500); /* the main loop (watchdog restart) is not held */
    }
    for (int i = 0; i < 150 && access("/tmp/test_trap_done", F_OK) != 0; i++) {
        plugin_mgr_tick();
        usleep(20000);
    }
    assert(access("/tmp/test_trap_done", F_OK) == 0);
    assert(plugin_mgr_uninstall("trappy") == 0);
    /* a helper that ignores SIGTERM gets the SIGKILL from the tick once the grace has passed */
    make_src("stubborn", "1", "( trap '' TERM; while :; do sleep 1; done ) &\necho $! > /tmp/test_trap_child\nexec sleep 311");
    pack("/tmp/test_trappy.tar.gz");
    unlink("/tmp/test_trap_child");
    assert(plugin_mgr_install_archive("/tmp/test_trappy.tar.gz", NULL, err, sizeof(err)) == 0);
    pid_t stubborn = read_pid("/tmp/test_trap_child");
    assert(stubborn > 1);
    usleep(200000);
    kill(installed_field("stubborn", "pid"), SIGKILL);
    for (int i = 0; i < 100 && plugin_mgr_is_running("stubborn"); i++) usleep(20000);
    assert(plugin_mgr_start("stubborn") == 0);
    plugin_mgr_tick();
    usleep(500000);
    assert(!pid_gone(stubborn)); /* within the grace */
    for (int i = 0; i < 250 && !pid_gone(stubborn); i++) {
        plugin_mgr_tick();
        usleep(20000);
    }
    assert(pid_gone(stubborn));
    stubborn = read_pid("/tmp/test_trap_child"); /* the helper of the new instance */
    assert(plugin_mgr_uninstall("stubborn") == 0);
    for (int i = 0; i < 250 && !pid_gone(stubborn); i++) {
        plugin_mgr_tick();
        usleep(20000);
    }
    assert(pid_gone(stubborn));
    unlink("/tmp/test_trappy.tar.gz");
    unlink("/tmp/test_trap_done");
    unlink("/tmp/test_trap_child");

    /* 15h. A disable while a restart runs answers busy and changes nothing */
    make_src("slowstop", "1", "trap '' TERM\nwhile :; do sleep 1; done");
    pack("/tmp/test_slowstop.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_slowstop.tar.gz", NULL, err, sizeof(err)) == 0);
    usleep(200000);
    {
        pthread_t t;
        int t_rc = -99;
        pthread_create(&t, NULL, restart_slowstop_thread, &t_rc);
        usleep(300000); /* its stop waits 1 s for a leader that ignores SIGTERM */
        assert(plugin_mgr_set_enabled("slowstop", 0) == PLUGIN_ERR_BUSY);
        assert(access(ROOT "/plugins/slowstop/disabled", F_OK) != 0);
        {   FILE *lf = fopen(ROOT "/plugins/.slowstop.old", "w"); assert(lf); fputs("x", lf); fclose(lf);
            int brc = plugin_mgr_install_archive("/tmp/test_slowstop.tar.gz", NULL, err, sizeof(err));
            assert(brc == PLUGIN_ERR_BUSY && !access(ROOT "/plugins/.slowstop.old", F_OK));
            unlink(ROOT "/plugins/.slowstop.old"); }
        pthread_join(t, NULL);
        assert(t_rc == 0 && plugin_mgr_is_running("slowstop"));
    }
    assert(plugin_mgr_uninstall("slowstop") == 0);
    unlink("/tmp/test_slowstop.tar.gz");

    /* 15i. The log cap acts at the 1 s tick */
    make_src("loud", "1", "head -c 400000 /dev/zero | tr '\\000' x\nexec sleep 312");
    pack("/tmp/test_loud.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_loud.tar.gz", NULL, err, sizeof(err)) == 0);
    {
        struct stat lst;
        for (int i = 0; i < 100 && (stat(RUN "/loud.log", &lst) != 0 || lst.st_size < 400000); i++) usleep(20000);
        assert(lst.st_size >= 400000);
        plugin_mgr_tick();
        assert(stat(RUN "/loud.log", &lst) == 0 && lst.st_size < 256 * 1024);
    }
    assert(plugin_mgr_uninstall("loud") == 0);
    unlink("/tmp/test_loud.tar.gz");
    /* a log no running slot writes (a helper writing on while its leader is dead) is capped too */
    {
        char big[1024];
        memset(big, 'x', sizeof(big));
        FILE *f = fopen(RUN "/ghost.log", "w");
        assert(f);
        for (int i = 0; i < 400; i++) fwrite(big, 1, sizeof(big), f);
        fclose(f);
        struct stat lst;
        plugin_mgr_tick();
        assert(stat(RUN "/ghost.log", &lst) == 0 && lst.st_size == 0);
        unlink(RUN "/ghost.log");
    }

    /* 15j. A leader that ignores SIGTERM gets the SIGKILL at 1 s, its helper does not: the
     * helper's EXIT trap (ps5-wake: signal() keeps recv() blocking) still completes */
    make_src("deaf", "1",
             "( trap 'sleep 2; touch /tmp/test_trap_done; exit 0' TERM; while :; do sleep 1 & wait $!; done ) &\n"
             "echo $! > /tmp/test_trap_child\ntrap '' TERM\nwhile :; do sleep 1; done");
    pack("/tmp/test_deaf.tar.gz");
    unlink("/tmp/test_trap_done");
    unlink("/tmp/test_trap_child");
    assert(plugin_mgr_install_archive("/tmp/test_deaf.tar.gz", NULL, err, sizeof(err)) == 0);
    trap_child = read_pid("/tmp/test_trap_child");
    assert(trap_child > 1);
    usleep(200000);
    int deaf_leader = installed_field("deaf", "pid");
    assert(plugin_mgr_stop("deaf") == 0);
    assert(pid_gone(deaf_leader));
    for (int i = 0; i < 200 && access("/tmp/test_trap_done", F_OK) != 0; i++) {
        plugin_mgr_tick();
        usleep(20000);
    }
    assert(access("/tmp/test_trap_done", F_OK) == 0);
    unlink("/tmp/test_trap_done");

    /* 15k. hub_daemon start does not wait for a leftover that ignores SIGTERM (the HTTP
     * sockets already listen): the tick sends the SIGKILL after the grace */
    {
        char *const env_deaf[] = { "HARMONY_PLUGIN_ID=deaf", "HARMONY_SOCKET=" RUN "/deaf.sock", "PATH=/usr/bin:/bin", NULL };
        pid_t deaf = fork();
        if (deaf == 0) {
            execle("/bin/sh", "sh", "-c", "trap '' TERM; while :; do sleep 1; done", (char *)NULL, env_deaf);
            _exit(1);
        }
        usleep(200000);
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        plugin_mgr_init();
        clock_gettime(CLOCK_MONOTONIC, &t1);
        long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
        assert(ms < 500);
        int dst;
        assert(waitpid(deaf, &dst, WNOHANG) == 0); /* within the grace */
        int gone = 0;
        for (int i = 0; i < 250 && !gone; i++) {
            plugin_mgr_tick();
            usleep(20000);
            gone = waitpid(deaf, &dst, WNOHANG) == deaf;
        }
        assert(gone && WIFSIGNALED(dst) && WTERMSIG(dst) == SIGKILL);
    }
    assert(plugin_mgr_uninstall("deaf") == 0);
    unlink("/tmp/test_deaf.tar.gz");
    unlink("/tmp/test_trap_child");
    printf("[+] Helper traps not cut (also with a leader that ignores SIGTERM), non-blocking restart and init sweeps, SIGKILL after grace, busy disable unchanged, log cap at the tick for every log.\n");

    /* 16. In-use guard */
    write_file(ROOT "/config/devices.json",
               "{\"devices\":[{\"id\":\"1\",\"name\":\"Living Room TV\",\"type\":\"plugin:test-roku\",\"plugin\":\"test-roku\"},"
               "{\"id\":\"2\",\"name\":\"IR TV\",\"type\":\"Television\"}]}\n", 0);
    char dev_name[64] = {0};
    assert(plugin_mgr_is_in_use_by_device("test-roku", dev_name, sizeof(dev_name)) == 1);
    assert(strcmp(dev_name, "Living Room TV") == 0);
    assert(plugin_mgr_is_in_use_by_device("non-existent-plugin", NULL, 0) == 0);
    write_file(ROOT "/config/devices.json", "{\"devices\":[]}\n", 0);
    assert(plugin_mgr_is_in_use_by_device("test-roku", NULL, 0) == 0);
    printf("[+] In-use check.\n");

    /* 17. Repositories */
    const char *custom_repo = "https://example.com/custom_repo.json";
    assert(plugin_mgr_add_repository(custom_repo) == 0);
    assert(plugin_mgr_add_repository(custom_repo) == 0);
    cJSON *repos = plugin_mgr_get_repositories();
    assert(cJSON_GetArraySize(repos) == 1);
    cJSON_Delete(repos);
    assert(plugin_mgr_remove_repository(custom_repo) == 0);
    repos = plugin_mgr_get_repositories();
    assert(cJSON_GetArraySize(repos) == 0);
    cJSON_Delete(repos);
    /* the official repository's old URL is its current one, listed once */
    write_file(ROOT "/config/repositories.json",
               "[\"" HARMONY_OLD_REPO_URL "\", \"https://example.com/r.json\", \"" HARMONY_DEFAULT_REPO_URL "\"]\n", 0);
    repos = plugin_mgr_get_repositories();
    assert(cJSON_GetArraySize(repos) == 2);
    assert(strcmp(cJSON_GetArrayItem(repos, 0)->valuestring, HARMONY_DEFAULT_REPO_URL) == 0);
    assert(strcmp(cJSON_GetArrayItem(repos, 1)->valuestring, "https://example.com/r.json") == 0);
    cJSON_Delete(repos);
    assert(plugin_mgr_add_repository(HARMONY_OLD_REPO_URL) == 0);
    assert(plugin_mgr_remove_repository(HARMONY_OLD_REPO_URL) == 0);
    repos = plugin_mgr_get_repositories();
    assert(cJSON_GetArraySize(repos) == 1);
    cJSON_Delete(repos);
    assert(plugin_mgr_remove_repository("https://example.com/r.json") == 0);
    printf("[+] Repository add/remove/deduplication, old official URL.\n");

    /* 18. Uninstall: an unknown id is an error; the plugin's data and log go with it */
    assert(plugin_mgr_uninstall("not-installed") == PLUGIN_ERR_NOT_FOUND);
    write_file(ROOT "/plugin-data/test-roku/key.der", "k", 0);
    assert(plugin_mgr_uninstall("test-roku") == 0);
    assert(access(ROOT "/plugins/test-roku", F_OK) != 0);
    assert(access(ROOT "/plugin-data/test-roku", F_OK) != 0);
    assert(access(RUN "/test-roku.log", F_OK) != 0);
    assert(installed_field("test-roku", "pid") == -1);
    printf("[+] Uninstall removes plugin, data and log; unknown id refused.\n");

    /* 18a. on_demand is for executable plugins without events */
    static const char *const bad_od[] = {
        "{\"id\": \"badod\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"on_demand\": true, \"events\": [\"command_sent\"]}\n",
        "{\"id\": \"badod\", \"version\": \"1\", \"platform\": \"any\", \"on_demand\": true, \"app_theme\": {\"base\": \"dark\", \"tokens\": {\"--canvas\": \"#0a0e17\"}}}\n",
        "{\"id\": \"badod\", \"version\": \"1\", \"platform\": \"any\", \"on_demand\": true, \"output_definition\": {\"transport\": \"bluetooth-bd-v1\"}, "
            "\"device_definition\": {\"device_type\": \"x\", \"default_commands\": [{\"name\": \"Play\", \"keyCode\": \"PS3:32\"}]}}\n",
    };
    for (int i = 0; i < 3; i++) {
        sh("rm -rf " SRC " && mkdir -p " SRC "/bin");
        write_file(SRC "/manifest.json", bad_od[i], 0);
        if (i == 0) write_file(SRC "/bin/drv", "#!/bin/sh\nexit 0\n", 1);
        else rmdir(SRC "/bin");
        pack("/tmp/test_bad_od.tar.gz");
        assert(plugin_mgr_install_archive("/tmp/test_bad_od.tar.gz", NULL, err, sizeof(err)) == -1);
        assert(strstr(err, "on_demand") != NULL);
        unlink("/tmp/test_bad_od.tar.gz");
    }

    /* 18b. On-demand plugins: manifest validation, no autostart/watchdog restart, HARMONY_ON_DEMAND=1,
     * serialized back-to-back command delivery, disabled refusal, and runtime safety cap */
    sh("rm -rf " SRC " && mkdir -p " SRC "/bin");
    write_file(SRC "/manifest.json", "{\"id\": \"badod\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"on_demand\": \"yes\"}\n", 0);
    write_file(SRC "/bin/drv", "#!/bin/sh\nexit 0\n", 1);
    pack("/tmp/test_bad_od.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_bad_od.tar.gz", NULL, err, sizeof(err)) == -1);
    assert(strstr(err, "on_demand") != NULL);
    unlink("/tmp/test_bad_od.tar.gz");

    sh("rm -rf " SRC " && mkdir -p " SRC "/bin");
    write_file(SRC "/manifest.json", "{\"id\": \"ondem\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"on_demand\": true}\n", 0);
    write_file(SRC "/bin/drv",
               "#!/usr/bin/env python3\n"
               "import os, socket, sys, time\n"
               "if os.path.exists('/tmp/test_od_nosock'): time.sleep(30)\n"
               "s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)\n"
               "s.bind(sys.argv[1])\n"
               "msg = s.recv(4096).decode()\n"
               "with open('/tmp/test_od_out', 'a') as f:\n"
               "    f.write(os.environ.get('HARMONY_ON_DEMAND', '') + ':' + msg + '\\n')\n"
               "s.close()\n"
               "if 'HANG' in msg:\n"
               "    import time; time.sleep(30)\n",
               1);
    pack("/tmp/test_od.tar.gz");
    unlink("/tmp/test_od_out");
    assert(plugin_mgr_install_archive("/tmp/test_od.tar.gz", NULL, err, sizeof(err)) == 0);
    unlink("/tmp/test_od.tar.gz");

    assert(plugin_mgr_is_on_demand("ondem") == 1);
    assert(installed_field("ondem", "on_demand") == 1);
    assert(!plugin_mgr_is_running("ondem"));
    plugin_mgr_init();
    assert(!plugin_mgr_is_running("ondem"));
    assert(plugin_mgr_set_enabled("ondem", 1) == 0);
    assert(!plugin_mgr_is_running("ondem"));
    plugin_mgr_watchdog_tick();
    assert(!plugin_mgr_is_running("ondem"));

    /* Two back-to-back commands: both delivered across separate invocations */
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"Wake1\"}", NULL, NULL, 0) == 0);
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"Wake2\"}", NULL, NULL, 0) == 0);
    int got_both = 0;
    for (int i = 0; i < 150; i++) {
        FILE *f = fopen("/tmp/test_od_out", "r");
        if (f) {
            char buf[512] = {0};
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            fclose(f);
            buf[n] = '\0';
            if (strstr(buf, "1:{\"command\":\"Wake1\"}") && strstr(buf, "1:{\"command\":\"Wake2\"}")) {
                got_both = 1;
                break;
            }
        }
        usleep(50000);
    }
    assert(got_both);
    for (int i = 0; i < 40 && plugin_mgr_is_running("ondem"); i++) usleep(50000);
    assert(!plugin_mgr_is_running("ondem"));
    plugin_mgr_watchdog_tick();
    assert(!plugin_mgr_is_running("ondem"));

    /* Disabled on-demand plugin refuses commands */
    assert(plugin_mgr_set_enabled("ondem", 0) == 0);
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"Wake3\"}", NULL, NULL, 0) == -1);
    assert(plugin_mgr_set_enabled("ondem", 1) == 0);

    /* Hung on-demand plugin stopped by watchdog safety cap (-DPLUGIN_ON_DEMAND_MAX_RUN_S=2) */
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"HANG\"}", NULL, NULL, 0) == 0);
    for (int i = 0; i < 60 && !plugin_mgr_is_running("ondem"); i++) usleep(50000);
    assert(plugin_mgr_is_running("ondem"));
    sleep(3);
    plugin_mgr_watchdog_tick();
    assert(!plugin_mgr_is_running("ondem"));
    assert(installed_field("ondem", "stopped") == 0); /* the limit is no stop on request */

    /* 18c. A command that never arrives is told, with its reason, whatever drops it */
    od_drops = 0;
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"HANG\"}", od_dropped, "a", 1) == 0);
    for (int i = 0; i < 100 && !od_out_has("HANG"); i++) usleep(50000);
    unlink("/tmp/test_od_out");
    /* behind the running one: too old after OD_QUEUE_MAX_AGE_MS (4 s here) */
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"Old\"}", od_dropped, "b", 2) == 0);
    od_wait_drops(1, 8000);
    assert(od_drops == 1 && od_seq == 2 && !strcmp(od_req, "b") && strstr(od_why, "busy"));
    /* a full queue refuses, a disable drops what waits */
    int queued = 0, qrc;
    while ((qrc = plugin_mgr_send_on_demand("ondem", "{\"command\":\"Full\"}", od_dropped, "c", 3)) == 0) queued++;
    assert(qrc == PLUGIN_ERR_BUSY && queued == 16);
    assert(plugin_mgr_set_enabled("ondem", 0) == 0);
    assert(od_drops == 17 && strstr(od_why, "disabled"));
    assert(plugin_mgr_set_enabled("ondem", 1) == 0);
    usleep(300000);
    assert(!plugin_mgr_is_running("ondem") && !od_out_has("Full"));

    /* no socket within 3 s */
    write_file("/tmp/test_od_nosock", "", 0);
    assert(plugin_mgr_send_on_demand_wait("ondem", "{\"command\":\"NoSock\"}") == -1);
    unlink("/tmp/test_od_nosock");
    assert(plugin_mgr_stop("ondem") == 0);
    /* the pairing's way: returns once the plugin has it */
    assert(plugin_mgr_send_on_demand_wait("ondem", "{\"command\":\"Pair\"}") == 0);
    for (int i = 0; i < 100 && plugin_mgr_is_running("ondem"); i++) usleep(50000);
    assert(od_out_has("Pair"));

    /* a restart by hand while a command runs: the next command does not wait for the old instance */
    assert(plugin_mgr_send_on_demand_wait("ondem", "{\"command\":\"HANG\"}") == 0);
    assert(plugin_mgr_restart("ondem") == 0);
    assert(plugin_mgr_send_on_demand_wait("ondem", "{\"command\":\"After\"}") == 0);
    for (int i = 0; i < 100 && plugin_mgr_is_running("ondem"); i++) usleep(50000);
    assert(od_out_has("After"));

    /* what cannot run is refused at once: its program is missing, then another platform */
    sh("chmod -x " HARMONY_PLUGIN_ROOT "/plugins/ondem/bin/drv");
    plugin_mgr_init();
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"X\"}", od_dropped, "d", 4) == PLUGIN_ERR_CANNOT_RUN);
    sh("chmod +x " HARMONY_PLUGIN_ROOT "/plugins/ondem/bin/drv && "
       "sed -i 's/\"on_demand\"/\"platform\": \"other\", \"on_demand\"/' " HARMONY_PLUGIN_ROOT "/plugins/ondem/manifest.json");
    plugin_mgr_init();
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"X\"}", od_dropped, "d", 4) == PLUGIN_ERR_CANNOT_RUN);
    sh("sed -i 's/\"platform\": \"other\", //' " HARMONY_PLUGIN_ROOT "/plugins/ondem/manifest.json");
    plugin_mgr_init();

    /* an update to a persistent version that does not start goes back to the on-demand one */
    sh("rm -rf " SRC " && mkdir -p " SRC "/bin");
    write_file(SRC "/manifest.json", "{\"id\": \"ondem\", \"version\": \"2\", \"entrypoint\": \"bin/drv\"}\n", 0);
    write_file(SRC "/bin/drv", "#!/no/such/interpreter\n", 1);
    pack("/tmp/test_od.tar.gz");
    assert(plugin_mgr_install_archive("/tmp/test_od.tar.gz", NULL, err, sizeof(err)) != 0);
    unlink("/tmp/test_od.tar.gz");
    assert(plugin_mgr_is_on_demand("ondem") == 1);
    assert(plugin_mgr_send_on_demand_wait("ondem", "{\"command\":\"Back\"}") == 0);

    /* nothing starts after the shutdown, until the next init */
    plugin_mgr_shutdown();
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"Late\"}", od_dropped, "e", 5) == -1);
    assert(!plugin_mgr_is_running("ondem"));
    plugin_mgr_init();
    /* an uninstall drops what waits and forgets the plugin */
    od_drops = 0;
    assert(plugin_mgr_send_on_demand_wait("ondem", "{\"command\":\"HANG\"}") == 0);
    assert(plugin_mgr_send_on_demand("ondem", "{\"command\":\"Gone\"}", od_dropped, "f", 6) == 0);
    assert(plugin_mgr_uninstall("ondem") == 0);
    assert(od_drops == 1 && strstr(od_why, "uninstalled"));
    assert(plugin_mgr_is_on_demand("ondem") == 0);
    plugin_mgr_shutdown();
    unlink("/tmp/test_od_out");
    printf("[+] On-demand plugin validation, serialized execution, and safety timeout verified.\n");

    /* 19. Dev install from raw files over HTTP; pull installs it again from the same URL */
    sh("rm -rf /tmp/test_dev_src && mkdir -p /tmp/test_dev_src/bin /tmp/test_dev_src/sub /tmp/test_dev_src/big");
    write_file("/tmp/test_dev_src/manifest.json",
               "{\"id\": \"test-dev-plug\", \"name\": \"Dev Test Plugin\", \"version\": \"2.0.0\","
               " \"entrypoint\": \"bin/drv\", \"files\": [\"manifest.json\", \"bin/drv\", \"sub/helper.sh\"]}\n", 0);
    write_file("/tmp/test_dev_src/bin/drv", "#!/bin/sh\nexec sleep 300\n", 1);
    write_file("/tmp/test_dev_src/sub/helper.sh", "#!/bin/sh\necho helper\n", 1);
    sh("python3 -m http.server 9988 --directory /tmp/test_dev_src >/dev/null 2>&1 & echo $! > /tmp/test_http_pid");
    assert(wait_port(9988));
    /* a manifest over 32 KB (the download allows more) is named as such */
    sh("{ printf '{\"id\": \"big\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"pad\": \"'; "
       "i=0; while [ $i -lt 33 ]; do printf '%01024d' 0; i=$((i+1)); done; printf '\"}'; } > /tmp/test_dev_src/big/manifest.json");
    rc = plugin_mgr_install_dev_raw("http://127.0.0.1:9988/big/manifest.json", err, sizeof(err));
    if (rc != -1 || !strstr(err, "larger than 32 KB")) fprintf(stderr, "dev large manifest: rc=%d err=%s\n", rc, err);
    assert(rc == -1 && strstr(err, "larger than 32 KB"));
    /* the id ha is reserved on the dev install path too */
    sh("mkdir -p /tmp/test_dev_src/ha/bin && printf '#!/bin/sh\\nexec sleep 300\\n' > /tmp/test_dev_src/ha/bin/drv && "
       "printf '{\"id\": \"ha\", \"version\": \"1\", \"entrypoint\": \"bin/drv\", \"files\": [\"manifest.json\", \"bin/drv\"]}' "
       "> /tmp/test_dev_src/ha/manifest.json");
    rc = plugin_mgr_install_dev_raw("http://127.0.0.1:9988/ha/manifest.json", err, sizeof(err));
    if (rc != -1 || !strstr(err, "reserved")) fprintf(stderr, "dev ha: rc=%d err=%s\n", rc, err);
    assert(rc == -1 && strstr(err, "reserved") && access(ROOT "/plugins/ha", F_OK) != 0);
    /* data-only remote plugins are refused on the dev raw install path (no NULL deref crash) */
    {
        char *rmtxt = ps3_manifest();
        sh("mkdir -p /tmp/test_dev_src/remote");
        write_file("/tmp/test_dev_src/remote/manifest.json", rmtxt, 0);
        free(rmtxt);
        rc = plugin_mgr_install_dev_raw("http://127.0.0.1:9988/remote/manifest.json", err, sizeof(err));
        if (rc != -1 || !strstr(err, "Data-only plugins install from an archive"))
            fprintf(stderr, "dev remote: rc=%d err=%s\n", rc, err);
        assert(rc == -1 && strstr(err, "Data-only plugins install from an archive"));
        write_file("/tmp/test_dev_src/remote/manifest.json",
                   "{\"id\":\"ps3\",\"version\":\"1.0.0\",\"platform\":\"any\","
                   "\"output_definition\":{\"transport\":\"bluetooth-bd-v1\"},\"device_definition\":"
                   "{\"default_commands\":[{\"name\":\"Up\",\"keyCode\":\"PS3:54\"}]}}", 0);
        rc = plugin_mgr_install_dev_raw("http://127.0.0.1:9988/remote/manifest.json", err, sizeof(err));
        assert(rc == -1 && strstr(err, "Data-only plugins install from an archive"));
    }
    rc = plugin_mgr_install_dev_raw("http://127.0.0.1:9988/manifest.json", err, sizeof(err));
    int rc_pull = plugin_mgr_pull("test-dev-plug", err, sizeof(err));
    /* A development source may have switched to a different project. */
    write_file("/tmp/test_dev_src/manifest.json",
               "{\"id\":\"other-dev\",\"version\":\"2.0.1\",\"entrypoint\":\"bin/drv\"}", 0);
    assert(plugin_mgr_pull("test-dev-plug", err, sizeof(err)) < 0 && strstr(err, "ID"));
    assert(access(ROOT "/plugins/other-dev", F_OK) && manifest_has("test-dev-plug", "2.0.0"));
    sh("kill -9 $(cat /tmp/test_http_pid 2>/dev/null) 2>/dev/null; rm -f /tmp/test_http_pid");
    if (rc != 0 || rc_pull != 0) fprintf(stderr, "dev: rc=%d pull=%d err=%s\n", rc, rc_pull, err);
    assert(rc == 0 && rc_pull == 0);
    assert(access(ROOT "/plugins/test-dev-plug/bin/drv", X_OK) == 0);
    assert(access(ROOT "/plugins/test-dev-plug/sub/helper.sh", X_OK) == 0);
    assert(access(ROOT "/plugins/test-dev-plug/.source.json", R_OK) == 0);
    assert(plugin_mgr_is_running("test-dev-plug"));
    /* a release install with no repository listing it cannot be pulled */
    assert(plugin_mgr_pull("not-installed", err, sizeof(err)) == -1);
    assert(plugin_mgr_uninstall("test-dev-plug") == 0);
    printf("[+] Dev raw install, pull from its source.\n");

    /* 19b. Two repositories list the same id: a pull takes the entry of the repository the
     * plugin was installed from, not the first one */
    sh("rm -rf /tmp/test_repo_srv && mkdir -p /tmp/test_repo_srv");
    make_src("twin", "1.0.0", "exec sleep 307");
    pack("/tmp/test_repo_srv/b.tar.gz");
    make_src("twin", "9.9.9", "exec sleep 308");
    pack("/tmp/test_repo_srv/a.tar.gz");
    {
        char sha[65], json[512];
        const char *names[] = { "a", "b" }, *vers[] = { "9.9.9", "1.0.0" };
        for (int i = 0; i < 2; i++) {
            char path[128];
            snprintf(path, sizeof(path), "/tmp/test_repo_srv/%s.tar.gz", names[i]);
            file_sha(path, sha);
            snprintf(json, sizeof(json), "{\"plugins\": [{\"id\": \"twin\", \"version\": \"%s\","
                     " \"download_url\": \"http://127.0.0.1:9990/%s.tar.gz\", \"sha256\": \"%s\"}]}\n", vers[i], names[i], sha);
            snprintf(path, sizeof(path), "/tmp/test_repo_srv/%s.json", names[i]);
            write_file(path, json, 0);
        }
    }
    write_file(ROOT "/config/repositories.json",
               "[\"http://127.0.0.1:9990/a.json\", \"http://127.0.0.1:9990/b.json\"]\n", 0);
    unlink(RUN "/marketplace_cache.json");
    sh("python3 -m http.server 9990 --directory /tmp/test_repo_srv >/dev/null 2>&1 & echo $! > /tmp/test_http_pid");
    assert(wait_port(9990));
    int rc_twin = plugin_mgr_install_from_url("http://127.0.0.1:9990/b.tar.gz", NULL, err, sizeof(err));
    int had_b = manifest_has("twin", "1.0.0");
    /* The Update action uses install_from_url, not pull. A matching id
     * alone must not let the other repository replace the plugin. */
    assert(plugin_mgr_install_from_url("http://127.0.0.1:9990/a.tar.gz", NULL, err, sizeof(err)) == -1);
    assert(strstr(err, "source") && manifest_has("twin", "1.0.0"));
    char proxy_sha[65];
    file_sha("/tmp/test_repo_srv/b.tar.gz", proxy_sha);
    assert(plugin_mgr_install_archive("/tmp/test_repo_srv/b.tar.gz", proxy_sha, err, sizeof(err)) == 0);
    int rc_twin_pull = plugin_mgr_pull("twin", err, sizeof(err));
    /* Two mirrors point at the same archive. For an already-installed plugin,
     * its recorded repository breaks the tie on both URL and proxy upload paths. */
    {
        char catalog[832];
        const char *url = "http://127.0.0.1:9990/b.tar.gz";
        snprintf(catalog, sizeof(catalog),
                 "[{\"id\":\"twin\",\"version\":\"1.0.0\",\"repository\":\"http://127.0.0.1:9990/b.json\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"},"
                 "{\"id\":\"twin\",\"version\":\"1.0.0\",\"repository\":\"http://127.0.0.1:9990/a.json\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"}]", url, proxy_sha, url, proxy_sha);
        write_file(RUN "/marketplace_cache.json", catalog, 0);
        assert(plugin_mgr_install_from_url(url, proxy_sha, err, sizeof(err)) == 0);
        assert(plugin_mgr_install_archive("/tmp/test_repo_srv/b.tar.gz", proxy_sha, err, sizeof(err)) == 0);
        assert(!plugin_mgr_pull("twin", err, sizeof(err)));
        /* A fresh install (not yet installed) still refuses ambiguous mirrors. */
        snprintf(catalog, sizeof(catalog),
                 "[{\"id\":\"fresh_m\",\"version\":\"1.0.0\",\"repository\":\"http://127.0.0.1:9990/b.json\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"},"
                 "{\"id\":\"fresh_m\",\"version\":\"1.0.0\",\"repository\":\"http://127.0.0.1:9990/a.json\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"}]", url, proxy_sha, url, proxy_sha);
        write_file(RUN "/marketplace_cache.json", catalog, 0);
        assert(plugin_mgr_install_from_url(url, proxy_sha, err, sizeof(err)) < 0 && strstr(err, "Multiple"));
    }
    /* A community entry that does not say it is a remote: its archive is one, and is refused */
    {
        char catalog[512], rsha[65];
        char *rtext = ps3_manifest();
        sh("rm -rf " SRC " && mkdir -p " SRC);
        write_file(SRC "/manifest.json", rtext, 0);
        cJSON *rm = cJSON_Parse(rtext);
        free(rtext);
        sh("tar -czf /tmp/test_repo_srv/r.tar.gz -C " SRC " manifest.json");
        file_sha("/tmp/test_repo_srv/r.tar.gz", rsha);
        snprintf(catalog, sizeof(catalog),
                 "[{\"id\":\"" PS3_ID "\",\"version\":\"%s\",\"repository\":\"http://127.0.0.1:9990/b.json\","
                 "\"download_url\":\"http://127.0.0.1:9990/r.tar.gz\",\"sha256\":\"%s\"}]",
                 cJSON_GetStringValue(cJSON_GetObjectItem(rm, "version")), rsha);
        cJSON_Delete(rm);
        write_file(RUN "/marketplace_cache.json", catalog, 0);
        assert(plugin_mgr_install_from_url("http://127.0.0.1:9990/r.tar.gz", NULL, err, sizeof(err)) < 0);
        assert(strstr(err, "official Harmony-NG plugin catalog"));
    }
    /* Pull handles CATALOG_SHARED (same archive under two versions) and reports Multiple on
     * CATALOG_AMBIGUOUS (two different archives for the same id in one repository). */
    {
        char catalog[1024];
        const char *url = "http://127.0.0.1:9990/b.tar.gz", *b = "http://127.0.0.1:9990/b.json";
        snprintf(catalog, sizeof(catalog),
                 "[{\"id\":\"twin\",\"version\":\"2.0.0\",\"repository\":\"%s\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"},"
                 "{\"id\":\"twin\",\"version\":\"1.0.0\",\"repository\":\"%s\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"}]", b, url, proxy_sha, b, url, proxy_sha);
        write_file(RUN "/marketplace_cache.json", catalog, 0);
        assert(plugin_mgr_pull("twin", err, sizeof(err)) == 0);
        /* Browser upload also skips entries for other plugin IDs sharing the same archive. */
        snprintf(catalog, sizeof(catalog),
                 "[{\"id\":\"other\",\"version\":\"1.0.0\",\"repository\":\"%s\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"},"
                 "{\"id\":\"twin\",\"version\":\"1.0.0\",\"repository\":\"%s\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"}]", b, url, proxy_sha, b, url, proxy_sha);
        write_file(RUN "/marketplace_cache.json", catalog, 0);
        assert(plugin_mgr_install_archive("/tmp/test_repo_srv/b.tar.gz", proxy_sha, err, sizeof(err)) == 0);
        /* Two different archives for twin in repo b => Multiple (not "no longer lists"). */
        char a_sha[65];
        file_sha("/tmp/test_repo_srv/a.tar.gz", a_sha);
        snprintf(catalog, sizeof(catalog),
                 "[{\"id\":\"twin\",\"version\":\"1.0.0\",\"repository\":\"%s\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"},"
                 "{\"id\":\"twin\",\"version\":\"9.9.9\",\"repository\":\"%s\","
                 "\"download_url\":\"http://127.0.0.1:9990/a.tar.gz\",\"sha256\":\"%s\"}]",
                 b, url, proxy_sha, b, a_sha);
        write_file(RUN "/marketplace_cache.json", catalog, 0);
        assert(plugin_mgr_pull("twin", err, sizeof(err)) < 0 && strstr(err, "Multiple") && strstr(err, "repository"));
        /* Shared archive in repo b listed as twin 1.0.0, twin 2.0.0 and other 1.0.0,
         * where the archive actually contains other 1.0.0: pulling twin must refuse it. */
        {
            char imp_sha[65];
            make_src("other", "1.0.0", "exec sleep 309");
            pack("/tmp/test_repo_srv/impostor.tar.gz");
            file_sha("/tmp/test_repo_srv/impostor.tar.gz", imp_sha);
            const char *imp_url = "http://127.0.0.1:9990/impostor.tar.gz";
            snprintf(catalog, sizeof(catalog),
                     "[{\"id\":\"twin\",\"version\":\"1.0.0\",\"repository\":\"%s\",\"download_url\":\"%s\",\"sha256\":\"%s\"},"
                     "{\"id\":\"twin\",\"version\":\"2.0.0\",\"repository\":\"%s\",\"download_url\":\"%s\",\"sha256\":\"%s\"},"
                     "{\"id\":\"other\",\"version\":\"1.0.0\",\"repository\":\"%s\",\"download_url\":\"%s\",\"sha256\":\"%s\"}]",
                     b, imp_url, imp_sha, b, imp_url, imp_sha, b, imp_url, imp_sha);
            write_file(RUN "/marketplace_cache.json", catalog, 0);
            assert(plugin_mgr_pull("twin", err, sizeof(err)) < 0 && strstr(err, "selected release"));
            assert(access(ROOT "/plugins/other", F_OK) != 0);
            assert(manifest_has("twin", "1.0.0") && plugin_mgr_is_running("twin"));
        }
        /* Mirrors a and c both list twin 1.0.0 (neither is the recorded repo b):
         * both URL update and browser upload must report Multiple, not No SHA-256 or ID mismatch. */
        snprintf(catalog, sizeof(catalog),
                 "[{\"id\":\"twin\",\"version\":\"1.0.0\",\"repository\":\"http://127.0.0.1:9990/a.json\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"},"
                 "{\"id\":\"twin\",\"version\":\"1.0.0\",\"repository\":\"http://127.0.0.1:9990/c.json\","
                 "\"download_url\":\"%s\",\"sha256\":\"%s\"}]", url, proxy_sha, url, proxy_sha);
        write_file(RUN "/marketplace_cache.json", catalog, 0);
        assert(plugin_mgr_install_from_url(url, NULL, err, sizeof(err)) < 0 && strstr(err, "Multiple"));
        assert(plugin_mgr_install_archive("/tmp/test_repo_srv/b.tar.gz", proxy_sha, err, sizeof(err)) < 0 && strstr(err, "Multiple"));
    }
    /* Several plugins may list one archive: its manifest (twin 1.0.0) picks the entry. */
    {
        const char *url = "http://127.0.0.1:9990/b.tar.gz", *b = "http://127.0.0.1:9990/b.json";
        const char *other_sha = "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff";
        const struct {
            const char *id[3], *version[3], *repo[3], *sha[3], *error;
        } shared[] = {
            {{"other", "twin"}, {"1.0.0", "1.0.0"}, {"b", "b"}, {proxy_sha, proxy_sha}, NULL},
            {{"twin", "twin"}, {"2.0.0", "1.0.0"}, {"a", "b"}, {proxy_sha, proxy_sha}, NULL},
            {{"other", "another"}, {"1.0.0", "1.0.0"}, {"b", "b"}, {proxy_sha, proxy_sha}, "selected release"},
            {{"other", "twin"}, {"1.0.0", "9.0.0"}, {"b", "b"}, {proxy_sha, proxy_sha}, "selected release"},
            {{"twin", "twin", "other"}, {"1.0.0", "1.0.0", "1.0.0"}, {"b", "a", "b"},
             {proxy_sha, proxy_sha, proxy_sha}, NULL},
            {{"twin", "other"}, {"1.0.0", "1.0.0"}, {"b", "b"}, {proxy_sha, other_sha}, "Multiple"},
        };
        for (size_t c = 0; c < sizeof(shared) / sizeof(shared[0]); c++) {
            char catalog[1600];
            size_t n = 0;
            for (int i = 0; i < 3 && shared[c].id[i]; i++)
                n += snprintf(catalog + n, sizeof(catalog) - n,
                              "%c{\"id\":\"%s\",\"version\":\"%s\",\"repository\":\"%s\","
                              "\"download_url\":\"%s\",\"sha256\":\"%s\"}", i ? ',' : '[',
                              shared[c].id[i], shared[c].version[i],
                              !strcmp(shared[c].repo[i], "b") ? b : "http://127.0.0.1:9990/a.json",
                              url, shared[c].sha[i]);
            snprintf(catalog + n, sizeof(catalog) - n, "]");
            write_file(RUN "/marketplace_cache.json", catalog, 0);
            int pid = installed_field("twin", "pid");
            int rc_shared = plugin_mgr_install_from_url(url, NULL, err, sizeof(err));
            if (shared[c].error)
                assert(rc_shared < 0 && strstr(err, shared[c].error) && installed_field("twin", "pid") == pid);
            else {
                /* installed, and bound to the repository of the entry it picked */
                assert(!rc_shared && manifest_has("twin", "1.0.0"));
                sh("grep -q '/b.json' " ROOT "/plugins/twin/.source.json");
            }
            assert(access(ROOT "/plugins/other", F_OK));
        }
    }
    /* A correct digest alone does not prove that the catalog describes the
     * downloaded package. Check pulls, the Update button and browser proxy. */
    for (int wrong_id = 0; wrong_id <= 1; ++wrong_id) {
        char digest[65], catalog[512];
        make_src(wrong_id ? "other-audio" : "twin", "2.0.0", "exec sleep 309");
        pack("/tmp/test_repo_srv/change.tar.gz");
        file_sha("/tmp/test_repo_srv/change.tar.gz", digest);
        const char *url = "http://127.0.0.1:9990/change.tar.gz";
        snprintf(catalog, sizeof(catalog), "[{\"id\":\"twin\",\"version\":\"%s\","
                 "\"repository\":\"http://127.0.0.1:9990/b.json\",\"download_url\":\"%s\","
                 "\"sha256\":\"%s\"}]", wrong_id ? "2.0.0" : "2.1.0", url, digest);
        write_file(RUN "/marketplace_cache.json", catalog, 0);
        assert(plugin_mgr_pull("twin", err, sizeof(err)) < 0 && strstr(err, "selected release"));
        assert(plugin_mgr_install_from_url(url, digest, err, sizeof(err)) < 0 && strstr(err, "selected release"));
        assert(plugin_mgr_install_archive("/tmp/test_repo_srv/change.tar.gz", digest, err, sizeof(err)) < 0);
        assert(strstr(err, "selected release") && access(ROOT "/plugins/other-audio", F_OK));
        assert(manifest_has("twin", "1.0.0") && plugin_mgr_is_running("twin"));
    }
    /* Once repository b is removed from repositories.json, twin can switch cleanly to a. */
    {
        write_file(ROOT "/config/repositories.json", "[\"http://127.0.0.1:9990/a.json\"]\n", 0);
        unlink(RUN "/marketplace_cache.json");
        assert(plugin_mgr_install_from_url("http://127.0.0.1:9990/a.tar.gz", NULL, err, sizeof(err)) == 0);
        assert(manifest_has("twin", "9.9.9"));
    }
    sh("kill -9 $(cat /tmp/test_http_pid 2>/dev/null) 2>/dev/null; rm -f /tmp/test_http_pid; rm -rf /tmp/test_repo_srv");
    if (rc_twin != 0 || rc_twin_pull != 0) fprintf(stderr, "twin: %d %d %s\n", rc_twin, rc_twin_pull, err);
    assert(rc_twin == 0 && had_b && rc_twin_pull == 0);
    assert(manifest_has("twin", "9.9.9"));
    write_file(ROOT "/config/repositories.json", "[]\n", 0);
    unlink(RUN "/marketplace_cache.json");
    assert(plugin_mgr_uninstall("twin") == 0);
    printf("[+] Pull uses the repository the plugin was installed from.\n");

    /* 19c. A power cut between the two renames of an update leaves .<id>.new (complete) and
     * no <id>: init puts it in place and removes what is left */
    sh("mkdir -p " ROOT "/plugins/.phoenix.new/bin " ROOT "/plugins/.phoenix.old");
    write_file(ROOT "/plugins/.phoenix.new/manifest.json", "{\"id\": \"phoenix\", \"version\": \"2\", \"entrypoint\": \"bin/drv\"}\n", 0);
    write_file(ROOT "/plugins/.phoenix.new/bin/drv", "#!/bin/sh\nexec sleep 309\n", 1);
    /* a first install cut during its copy (no .old): half the files, never put in place */
    sh("mkdir -p " ROOT "/plugins/.halfcopy.new/bin");
    write_file(ROOT "/plugins/.halfcopy.new/manifest.json", "{\"id\": \"halfcopy\", \"version\": \"1\", \"entrypoint\": \"bin/drv\"}\n", 0);
    write_file(ROOT "/plugins/.halfcopy.new/bin/drv", "#!/bin/sh\ntouch /tmp/test_halfcopy_ran\nexec sl", 1);
    unlink("/tmp/test_halfcopy_ran");
    plugin_mgr_init();
    assert(access(ROOT "/plugins/phoenix/bin/drv", F_OK) == 0);
    assert(access(ROOT "/plugins/.phoenix.new", F_OK) != 0 && access(ROOT "/plugins/.phoenix.old", F_OK) != 0);
    assert(plugin_mgr_is_running("phoenix"));
    assert(plugin_mgr_uninstall("phoenix") == 0);
    assert(access(ROOT "/plugins/halfcopy", F_OK) != 0 && access(ROOT "/plugins/.halfcopy.new", F_OK) != 0);
    usleep(100000);
    assert(access("/tmp/test_halfcopy_ran", F_OK) != 0);
    printf("[+] An update cut between its renames is put back in place at init; a cut first install is removed.\n");

    /* 20. URL install with the right SHA-256, then the shutdown stops every child */
    sh("rm -rf /tmp/test_sha_srv && mkdir -p /tmp/test_sha_srv && cp /tmp/test_mock_plug.tar.gz /tmp/test_sha_srv/p.tar.gz");
    char good_sha[65];
    file_sha("/tmp/test_sha_srv/p.tar.gz", good_sha);
    sh("python3 -m http.server 9989 --directory /tmp/test_sha_srv >/dev/null 2>&1 & echo $! > /tmp/test_http_pid");
    assert(wait_port(9989));
    rc = plugin_mgr_install_from_url("http://127.0.0.1:9989/p.tar.gz",
                                     "0000000000000000000000000000000000000000000000000000000000000000", err, sizeof(err));
    int rc_good = plugin_mgr_install_from_url("http://127.0.0.1:9989/p.tar.gz", good_sha, err, sizeof(err));
    int rc_down = plugin_mgr_install_from_url("http://127.0.0.1:9/none.tar.gz", good_sha, err, sizeof(err));
    sh("kill -9 $(cat /tmp/test_http_pid 2>/dev/null) 2>/dev/null; rm -f /tmp/test_http_pid; rm -rf /tmp/test_sha_srv");
    assert(rc == -1);
    assert(rc_good == 0);
    assert(rc_down == PLUGIN_ERR_DOWNLOAD);
    assert(access(ROOT "/plugins/test-roku/.source.json", R_OK) == 0);
    int last_pid = installed_field("test-roku", "pid");
    assert(last_pid > 1);
    test_remote_input();
    test_output_plugin();
    test_app_theme();
    plugin_mgr_shutdown();
    assert(!plugin_mgr_is_running(PS3_ID));
    assert(plugin_mgr_uninstall(PS3_ID) == 0);
    assert(pid_gone((pid_t)last_pid));
    assert(plugin_mgr_uninstall("test-roku") == 0);
    printf("[+] URL install SHA-256 checked, download failure reported, shutdown stops plugins.\n");

    /* 21. A plugin with the reserved id ha installed by an older firmware is never started: not
     * by a start, a restart, the init nor the watchdog (docs/API.md 13.4) */
    {
        cJSON *l = plugin_mgr_get_installed_json();
        assert(cJSON_GetArraySize(l) == 0); /* nothing else for the init and the watchdog to start */
        cJSON_Delete(l);
        make_src("ha", "1", "touch /tmp/test_ha_ran\nexec sleep 300");
        sh("mkdir -p " ROOT "/plugins && cp -a " SRC " " ROOT "/plugins/ha");
        unlink("/tmp/test_ha_ran");
        assert(plugin_mgr_start("ha") == -1);
        assert(plugin_mgr_restart("ha") != 0);
        plugin_mgr_init();
        plugin_mgr_watchdog_tick();
        usleep(300000);
        assert(!plugin_mgr_is_running("ha") && access("/tmp/test_ha_ran", F_OK) != 0);
        assert(plugin_mgr_uninstall("ha") == 0 && access(ROOT "/plugins/ha", F_OK) != 0);
    }
    printf("[+] The reserved id ha: refused at install (archive, dev), never started when already there.\n");

    /* 22. Official repository.json Ed25519 signature verification (roadmap 1.3) */
    {
        unsigned char pk[32] = { OTA_EXTRA_PUBKEY };
        unsigned char sk[64];
        for (int i = 0; i < 32; i++) sk[i] = (unsigned char)(i + 1);
        memcpy(sk + 32, pk, 32);

        const char *repo = "{\"repo_name\":\"Official\",\"plugins\":[]}";
        size_t rlen = strlen(repo);
        unsigned char sm[256];
        unsigned long long smlen = 0;
        crypto_sign(sm, &smlen, (const unsigned char *)repo, rlen, sk);

        char sig_hex[130];
        for (int i = 0; i < 64; i++) snprintf(sig_hex + 2 * i, 3, "%02x", sm[i]);
        sig_hex[128] = '\n';
        sig_hex[129] = '\0';

        assert(plugin_mgr_verify_repo_sig(repo, rlen, sig_hex, strlen(sig_hex)) == 1);
        assert(plugin_mgr_verify_repo_sig(repo, rlen, (const char *)sm, 64) == 1);

        const char *tampered = "{\"repo_name\":\"Evil\",\"plugins\":[]}";
        assert(plugin_mgr_verify_repo_sig(tampered, strlen(tampered), sig_hex, strlen(sig_hex)) == 0);
        assert(plugin_mgr_verify_repo_sig(repo, rlen, "deadbeef", 8) == 0);
        assert(plugin_mgr_verify_repo_sig(repo, rlen, NULL, 0) == 0);
    }
    printf("[+] Official repository.json Ed25519 signature verification passed.\n");

    /* 23. The marketplace with the official repository (HARMONY_DEFAULT_REPO_URL of this build) and
     * a community one: verified entries are only replaced by verified ones, and remote plugins
     * appear only from the verified official catalog. */
    sh("rm -rf /tmp/test_offi_srv && mkdir -p /tmp/test_offi_srv");
    write_file("/tmp/test_offi_srv/community.json", "{\"plugins\": [{\"id\": \"comm\", \"version\": \"1\", \"verified\": true}, "
               "{\"id\": \"comm-remote\", \"kind\": \"remote\", \"version\": \"1\"}]}", 0);
    write_file(ROOT "/config/repositories.json",
               "[\"" HARMONY_DEFAULT_REPO_URL "\", \"http://127.0.0.1:9988/community.json\"]\n", 0);
    unlink(RUN "/marketplace_cache.json");
    sh("python3 -m http.server 9988 --directory /tmp/test_offi_srv >/dev/null 2>&1 & echo $! > /tmp/test_http_pid");
    int market_ok = wait_port(9988);
    put_official("1", 0); /* missing signature: official catalog refused */
    market_ok = market_ok && !market_has("offi", "1", 0) && !market_has("offi", "1", 1) && market_has("comm", "1", 0);
    market_ok = market_ok && !market_has("comm-remote", "1", 0) && !market_has("comm-remote", "1", 1);
    put_official("2", 1);
    market_ok = market_ok && market_has("offi", "2", 1);
    {
        /* A verified official remote plugin IS listed */
        const char *repo = "{\"plugins\": [{\"id\": \"offi\", \"version\": \"5\"}, {\"id\": \"offi-remote\", \"kind\": \"remote\", \"version\": \"1.2.0\"}]}";
        write_file("/tmp/test_offi_srv/repository.json", repo, 0);
        unsigned char pk[32] = { OTA_EXTRA_PUBKEY }, sk[64], sm[512];
        unsigned long long smlen = 0;
        for (int i = 0; i < 32; i++) sk[i] = (unsigned char)(i + 1);
        memcpy(sk + 32, pk, 32);
        crypto_sign(sm, &smlen, (const unsigned char *)repo, strlen(repo), sk);
        char hex[130];
        for (int i = 0; i < 64; i++) snprintf(hex + 2 * i, 3, "%02x", sm[i]);
        write_file("/tmp/test_offi_srv/repository.json.sig", hex, 0);
        market_ok = market_ok && market_has("offi-remote", "1.2.0", 1);
    }
    put_official("2", 1);
    market_ok = market_ok && market_has("offi", "2", 1);
    put_official("3", 0); /* new catalog, signature of the old one */
    market_ok = market_ok && market_has("offi", "2", 1) && market_has("comm", "1", 0);
    unlink("/tmp/test_offi_srv/repository.json.sig"); /* the signature cannot be downloaded */
    market_ok = market_ok && market_has("offi", "2", 1) && market_has("offi", "2", 1);
    unlink("/tmp/test_offi_srv/repository.json"); /* nor the catalog, the community one can */
    market_ok = market_ok && market_has("offi", "2", 1) && market_has("comm", "1", 0);
    put_official("4", 1);
    market_ok = market_ok && market_has("offi", "4", 1);
    sh("kill -9 $(cat /tmp/test_http_pid 2>/dev/null) 2>/dev/null; rm -f /tmp/test_http_pid; rm -rf /tmp/test_offi_srv");
    assert(market_ok);
    write_file(ROOT "/config/repositories.json", "[]\n", 0);
    unlink(RUN "/marketplace_cache.json");
    printf("[+] Marketplace: verified official entries stay when the signature is wrong or missing.\n");

    /* 24. A Hub from before the official repository moved: its saved list, its cached catalog and
     * its installed plugin name the old URL (which serves nothing here). A community repository
     * answers too: with none, the whole old cache is served whatever URL its entries name */
    {
        char sha[65], repo[512];
        sh("mkdir -p /tmp/test_offi_srv");
        write_file(ROOT "/config/repositories.json",
                   "[\"" HARMONY_OLD_REPO_URL "\", \"http://127.0.0.1:9988/comm.json\"]\n", 0);
        sh("python3 -m http.server 9988 --directory /tmp/test_offi_srv >/dev/null 2>&1 & echo $! > /tmp/test_http_pid");
        int moved_ok = wait_port(9988);
        put_official("5", 0); /* still refused without a signature */
        cJSON *cat = plugin_mgr_get_marketplace_catalog(1);
        moved_ok = moved_ok && cJSON_GetArraySize(cat) == 0;
        cJSON_Delete(cat);
        write_file("/tmp/test_offi_srv/comm.json", "{\"plugins\": [{\"id\": \"comm\", \"version\": \"1\"}]}", 0);
        write_file(RUN "/marketplace_cache.json", "[{\"id\": \"offi\", \"version\": \"4\", \"verified\": true,"
                   " \"repository\": \"" HARMONY_OLD_REPO_URL "\"}]", 0);
        moved_ok = moved_ok && market_has("offi", "4", 1) && market_has("comm", "1", 0);
        put_official("5", 1);
        moved_ok = moved_ok && market_has("offi", "5", 1);

        make_src("moved", "1.0.0", "exec sleep 309");
        pack("/tmp/test_offi_srv/moved.tar.gz");
        file_sha("/tmp/test_offi_srv/moved.tar.gz", sha);
        int rc_first = plugin_mgr_install_archive("/tmp/test_offi_srv/moved.tar.gz", sha, err, sizeof(err));
        write_file(ROOT "/plugins/moved/.source.json", "{\"url\": \"http://127.0.0.1:9988/moved.tar.gz\","
                   " \"repository\": \"" HARMONY_OLD_REPO_URL "\"}", 0);
        make_src("moved", "2.0.0", "exec sleep 309");
        pack("/tmp/test_offi_srv/moved.tar.gz");
        file_sha("/tmp/test_offi_srv/moved.tar.gz", sha);
        snprintf(repo, sizeof(repo), "[{\"id\": \"moved\", \"version\": \"2.0.0\", \"verified\": true,"
                 " \"repository\": \"" HARMONY_DEFAULT_REPO_URL "\","
                 " \"download_url\": \"http://127.0.0.1:9988/moved.tar.gz\", \"sha256\": \"%s\"}]", sha);
        write_file(RUN "/marketplace_cache.json", repo, 0);
        int rc_moved = plugin_mgr_pull("moved", err, sizeof(err));
        sh("kill -9 $(cat /tmp/test_http_pid 2>/dev/null) 2>/dev/null; rm -f /tmp/test_http_pid; rm -rf /tmp/test_offi_srv");
        if (rc_first || rc_moved) fprintf(stderr, "moved: %d %d %s\n", rc_first, rc_moved, err);
        assert(moved_ok && rc_first == 0 && rc_moved == 0 && manifest_has("moved", "2.0.0"));
        assert(plugin_mgr_uninstall("moved") == 0);
        write_file(ROOT "/config/repositories.json", "[]\n", 0);
        unlink(RUN "/marketplace_cache.json");
    }
    printf("[+] The official repository's old URL: signature still required, plugins still updated.\n");

    sh("rm -rf " SRC " /tmp/test_mock_plug.tar.gz /tmp/test_dev_src /tmp/test_plug_env /tmp/test_plug_child");

    printf("\n===========================================================\n");
    printf("  ALL PLUGIN MANAGER CORE UNIT TESTS PASSED!\n");
    printf("===========================================================\n");
    return 0;
}
