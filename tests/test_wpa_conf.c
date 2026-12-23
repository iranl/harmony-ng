/*
 * Wi-Fi values in wpa_supplicant.conf and the network scan (wpa_conf.h, hub_network_util.c).
 *
 * wpa_supplicant reads a quoted value as it is (no escape sequences), so the values must be
 * written as typed: a backslash added before $ or " becomes part of the key. Checks:
 * - wpa_conf_value_error(): line breaks and control characters refused, SSID 1 to 32 bytes,
 *   pass phrase 8 to 63 characters or 64 hex digits;
 * - net_test_wifi_connection() writes ssid and psk unchanged, a 64 hex digit key unquoted,
 *   refuses a value the file cannot carry before touching anything, and runs one test at a
 *   time (a second test while one runs is refused);
 * - net_get_stored_wifi_psk() reads the key of the network asked for (the file holds fallbacks
 *   too): a quoted pass phrase up to the last quote of the line, a raw key, nothing for another
 *   or an open network;
 * - net_scan_wifi_networks() (GET /api/wifi-scan): the networks wpa_cli lists, each name once
 *   with its strongest access point, strongest first; none when wpa_cli fails;
 * - names in the scan and in net_get_wifi_ssid() are the real ones, not wpa_cli's escaped form,
 *   and can be saved.
 *
 * The wpa_cli calls (popen, system), the file writes and fopen of /etc are replaced below;
 * nothing on the host is touched.
 */
#define _GNU_SOURCE
#include "hub_network_util.h"
#include "wifi_config.h"
#include "wpa_conf.h"

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_failures;
#define CHECK(c, msg) do { if (c) printf("  PASS %s\n", msg); else { printf("  FAIL %s (line %d)\n", msg, __LINE__); g_failures++; } } while (0)

/* ---- replaced dependencies ---- */
static char g_written[2048];
static int g_writes;
static volatile int g_block_ping, g_ping_entered;
static char g_psk_file[256];
static const char *g_scan_results; /* what wpa_cli prints; NULL: it cannot be run */
static int g_scans;
static const char *g_status = "wpa_state=COMPLETED\n";

const char *config_store_path(const char *name) { return name; }

int write_file_content(const char *filepath, const char *content) {
    if (strcmp(filepath, "/etc/wpa_supplicant.conf") == 0) {
        snprintf(g_written, sizeof(g_written), "%s", content);
        g_writes++;
    }
    return 0;
}

char *read_file_text_alloc(const char *path, size_t max_sz, size_t *out_len) {
    (void)path; (void)max_sz;
    if (out_len) *out_len = 0;
    return NULL; /* no previous configuration */
}

int system(const char *cmd) {
    if (strstr(cmd, "wpa_cli -i ath0 scan ")) g_scans++;
    return 0;
}

/* the host's /etc is never looked at or changed: no Wi-Fi file there, removals only counted */
int access(const char *path, int mode) {
    static int (*real_access)(const char *, int);
    if (!real_access) real_access = (int (*)(const char *, int))dlsym(RTLD_NEXT, "access");
    if (strncmp(path, "/etc/", 5) == 0) {
        errno = ENOENT;
        return -1;
    }
    return real_access(path, mode);
}

int unlink(const char *path) {
    static int (*real_unlink)(const char *);
    if (!real_unlink) real_unlink = (int (*)(const char *))dlsym(RTLD_NEXT, "unlink");
    if (strncmp(path, "/etc/", 5) == 0) return 0;
    return real_unlink(path);
}

FILE *popen(const char *cmd, const char *mode) {
    (void)mode;
    if (strstr(cmd, " ping")) {
        g_ping_entered = 1;
        for (int i = 0; g_block_ping && i < 3000; i++) usleep(1000); /* never hang the test */
        return fmemopen((void *)"PONG\n", 5, "r");
    }
    if (strstr(cmd, " status")) return fmemopen((void *)g_status, strlen(g_status), "r");
    if (strstr(cmd, " scan_results") && g_scan_results)
        return fmemopen((void *)g_scan_results, strlen(g_scan_results), "r");
    return NULL;
}

int pclose(FILE *f) { return fclose(f); }

unsigned int sleep(unsigned int s) { (void)s; return 0; }

FILE *fopen(const char *path, const char *mode) {
    static FILE *(*real_fopen)(const char *, const char *);
    if (!real_fopen) real_fopen = (FILE * (*)(const char *, const char *))dlsym(RTLD_NEXT, "fopen");
    if (strcmp(path, "/etc/wpa_supplicant.conf") == 0) path = g_psk_file;
    else if (strcmp(path, "/etc/wpa_supplicant.ath0.conf") == 0) path = "/nonexistent/x";
    return real_fopen(path, mode);
}

/* ---- tests ---- */
static void test_value_rules(void) {
    CHECK(wpa_conf_value_error("Home", 0) == NULL, "plain SSID accepted");
    CHECK(wpa_conf_value_error("My \"Home\" $net", 0) == NULL, "SSID with quotes and $ accepted");
    CHECK(wpa_conf_value_error("Home\nnetwork={", 0) != NULL, "SSID with a line break refused");
    CHECK(wpa_conf_value_error("", 0) != NULL, "empty SSID refused");
    CHECK(wpa_conf_value_error("123456789012345678901234567890123", 0) != NULL, "SSID of 33 bytes refused");
    CHECK(wpa_conf_value_error("Pa$$word2026", 1) == NULL, "pass phrase with $ accepted");
    CHECK(wpa_conf_value_error("short", 1) != NULL, "pass phrase of 5 characters refused");
    CHECK(wpa_conf_value_error("pass\rword123", 1) != NULL, "pass phrase with a control character refused");
    char long_pw[65];
    memset(long_pw, 'x', 64);
    long_pw[64] = '\0';
    CHECK(wpa_conf_value_error(long_pw, 1) != NULL, "pass phrase of 64 non-hex characters refused");
    memset(long_pw, 'a', 64);
    CHECK(wpa_conf_value_error(long_pw, 1) == NULL && wpa_psk_is_hex(long_pw), "64 hex digits accepted as the raw key");
}

static void test_written_as_typed(void) {
    char err[256] = "";
    g_writes = 0;
    int rc = net_test_wifi_connection("My \"Home\"", "Pa$$word`2026\\", 0, 0, err, sizeof(err));
    CHECK(rc == 0, "test with special characters succeeds");
    CHECK(strstr(g_written, "ssid=\"My \"Home\"\"\n") != NULL, "SSID written unchanged");
    CHECK(strstr(g_written, "psk=\"Pa$$word`2026\\\"\n") != NULL, "pass phrase written unchanged (no backslashes added)");

    char hexkey[65];
    memset(hexkey, 'b', 64);
    hexkey[64] = '\0';
    rc = net_test_wifi_connection("Home", hexkey, 0, 0, err, sizeof(err));
    char want[80];
    snprintf(want, sizeof(want), "psk=%s\n", hexkey);
    CHECK(rc == 0 && strstr(g_written, want) != NULL, "64 hex digit key written without quotes");

    g_writes = 0;
    err[0] = '\0';
    rc = net_test_wifi_connection("Home", "short", 0, 0, err, sizeof(err));
    CHECK(rc != 0 && g_writes == 0 && strstr(err, "8 to 63"), "short pass phrase refused before anything is written");
    rc = net_test_wifi_connection("Home\nnetwork={", "password123", 0, 0, err, sizeof(err));
    CHECK(rc != 0 && g_writes == 0, "SSID with a line break refused before anything is written");
}

static void *first_test(void *arg) {
    char err[256] = "";
    *(int *)arg = net_test_wifi_connection("Home", "password123", 0, 0, err, sizeof(err));
    return NULL;
}

static void test_one_at_a_time(void) {
    int rc1 = -99;
    pthread_t th;
    g_block_ping = 1;
    g_ping_entered = 0;
    pthread_create(&th, NULL, first_test, &rc1);
    for (int i = 0; i < 5000 && !g_ping_entered; i++) usleep(1000);
    char err[256] = "";
    int writes_before = g_writes;
    int rc2 = net_test_wifi_connection("Other", "password456", 0, 0, err, sizeof(err));
    int writes_during = g_writes - writes_before;
    g_block_ping = 0;
    pthread_join(th, NULL);
    CHECK(rc2 != 0 && strstr(err, "Another Wi-Fi test is running") != NULL, "a second test while one runs is refused");
    CHECK(writes_during == 0, "the refused test writes nothing");
    CHECK(rc1 == 0, "the first test completes");
    err[0] = '\0';
    CHECK(net_test_wifi_connection("Other", "password456", 0, 0, err, sizeof(err)) == 0, "the next test runs after it");
}

static void test_psk_reader(void) {
    FILE *(*real_fopen)(const char *, const char *) = (FILE * (*)(const char *, const char *))dlsym(RTLD_NEXT, "fopen");
    snprintf(g_psk_file, sizeof(g_psk_file), "/tmp/test_wpa_conf_%d.conf", (int)getpid());
    FILE *f = real_fopen(g_psk_file, "w");
    fputs("ctrl_interface=/var/run/wpa_supplicant\nnetwork={\n\tssid=\"Home\"\n\tpsk=\"Pa$$\"word2026\"\n}\n", f);
    fclose(f);
    char psk[128];
    CHECK(net_get_stored_wifi_psk("Home", psk, sizeof(psk)) == 0 && strcmp(psk, "Pa$$\"word2026") == 0,
          "stored pass phrase read up to the last quote");

    f = real_fopen(g_psk_file, "w");
    fputs("network={\n\tssid=\"Home\"\n\tpsk=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n}\n", f);
    fclose(f);
    CHECK(net_get_stored_wifi_psk("Home", psk, sizeof(psk)) == 0 && strlen(psk) == 64 && psk[0] == 'b',
          "stored raw key (unquoted) read");

    /* the Hub's network first, the fallback after it: each network gets its own key */
    f = real_fopen(g_psk_file, "w");
    fputs("network={\n\tssid=\"Fast5\"\n\tpsk=\"fast5-password\"\n\tpriority=2\n}\n\n"
          "network={\n\tssid=\"Home24\"\n\tpsk=\"home24-password\"\n\tpriority=1\n}\n\n"
          "network={\n\tssid=\"Open\"\n\tkey_mgmt=NONE\n}\n", f);
    fclose(f);
    CHECK(net_get_stored_wifi_psk("Home24", psk, sizeof(psk)) == 0 && strcmp(psk, "home24-password") == 0,
          "the fallback's own key, not the first one of the file");
    CHECK(net_get_stored_wifi_psk("Fast5", psk, sizeof(psk)) == 0 && strcmp(psk, "fast5-password") == 0,
          "the first network's key");
    CHECK(net_get_stored_wifi_psk("Elsewhere", psk, sizeof(psk)) != 0 && psk[0] == '\0',
          "a network not stored has no key");
    CHECK(net_get_stored_wifi_psk("Open", psk, sizeof(psk)) != 0, "an open network has no key");
    unlink(g_psk_file);
}

#define SCAN_HEADER "bssid / frequency / signal level / flags / ssid\n"

/* The "networks" of GET /api/wifi-scan when wpa_cli prints this */
static cJSON *scan(const char *results) {
    cJSON *networks = cJSON_CreateArray();
    g_scan_results = results;
    int count = net_scan_wifi_networks(networks);
    if (count != cJSON_GetArraySize(networks)) CHECK(0, "scan: the count is the length of the list");
    return networks;
}

static int scan_is(const char *results, const char *want) {
    cJSON *networks = scan(results);
    char *got = cJSON_PrintUnformatted(networks);
    int same = strcmp(got, want) == 0;
    if (!same) printf("  got  %s\n  want %s\n", got, want);
    free(got);
    cJSON_Delete(networks);
    return same;
}

static void test_scan(void) {
    g_scans = 0;
    CHECK(scan_is(SCAN_HEADER
                  "02:00:00:00:00:01\t2437\t-71\t[WPA2-PSK-CCMP][ESS]\tHome\n"
                  "02:00:00:00:00:02\t2412\t-45\t[ESS]\t Guest  room \n"
                  "02:00:00:00:00:03\t2484\t-60\t[WPA2-PSK-CCMP][ESS]\tit's <b>&amp; 100%\n",
                  "[{\"ssid\":\" Guest  room \",\"bssid\":\"02:00:00:00:00:02\",\"signal\":-45,\"channel\":1,"
                  "\"frequency\":2412,\"security\":\"Open\",\"flags\":\"[ESS]\"},"
                  "{\"ssid\":\"it's <b>&amp; 100%\",\"bssid\":\"02:00:00:00:00:03\",\"signal\":-60,\"channel\":14,"
                  "\"frequency\":2484,\"security\":\"WPA2\",\"flags\":\"[WPA2-PSK-CCMP][ESS]\"},"
                  "{\"ssid\":\"Home\",\"bssid\":\"02:00:00:00:00:01\",\"signal\":-71,\"channel\":6,"
                  "\"frequency\":2437,\"security\":\"WPA2\",\"flags\":\"[WPA2-PSK-CCMP][ESS]\"}]"),
          "scan: every field, strongest first, names with spaces and punctuation unchanged");
    CHECK(g_scans == 1, "scan: a new scan is asked for");

    CHECK(scan_is(SCAN_HEADER
                  "02:00:00:00:00:01\t2412\t-80\t[WPA-PSK-TKIP][ESS]\tMesh\n"
                  "02:00:00:00:00:02\t2462\t-50\t[WPA2-PSK-CCMP][ESS]\tMesh\n"
                  "02:00:00:00:00:03\t2437\t-70\t[ESS]\tMesh\n",
                  "[{\"ssid\":\"Mesh\",\"bssid\":\"02:00:00:00:00:02\",\"signal\":-50,\"channel\":11,"
                  "\"frequency\":2462,\"security\":\"WPA2\",\"flags\":\"[WPA2-PSK-CCMP][ESS]\"}]"),
          "scan: a name heard from three access points is listed once, as the strongest");

    CHECK(scan_is(SCAN_HEADER
                  "02:00:00:00:00:01\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\t\n"
                  "02:00:00:00:00:02\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\n"
                  "02:00:00:00:00:03\t2412\n\n", "[]"),
          "scan: networks without a name and cut lines are left out");

    CHECK(scan_is(SCAN_HEADER "b2:00:00:00:00:01\t2412\t-50\t[ESS]\tHome\n",
                  "[{\"ssid\":\"Home\",\"bssid\":\"b2:00:00:00:00:01\",\"signal\":-50,\"channel\":1,"
                  "\"frequency\":2412,\"security\":\"Open\",\"flags\":\"[ESS]\"}]"),
          "scan: an access point whose BSSID starts with b, as the header line does, is listed");

    CHECK(scan_is(SCAN_HEADER, "[]"), "scan: nothing in range gives an empty list");
    CHECK(scan_is("Failed to connect to non-global ctrl_ifname: ath0  error: No such file or directory\n", "[]"),
          "scan: wpa_supplicant not running gives an empty list");
    CHECK(scan_is(NULL, "[]"), "scan: wpa_cli that cannot be run gives an empty list");
}

static void test_scan_security(void) {
    static const struct { const char *flags, *security; } cases[] = {
        { "[WPA2-PSK-CCMP][WPS][ESS]", "WPA2" },
        { "[WPA-PSK-CCMP+TKIP][WPA2-PSK-CCMP+TKIP][ESS]", "WPA/WPA2" },
        { "[WPA2-SAE-CCMP][ESS]", "WPA3" },
        { "[WPA2-PSK+SAE-CCMP][ESS]", "WPA2/WPA3" },
        { "[WPA-PSK-TKIP][ESS]", "WPA" },
        { "[WEP][ESS]", "WEP" },
        { "[ESS]", "Open" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char results[256], msg[128];
        snprintf(results, sizeof(results), SCAN_HEADER "02:00:00:00:00:01\t2412\t-50\t%s\tHome\n", cases[i].flags);
        snprintf(msg, sizeof(msg), "scan: %s is %s", cases[i].flags, cases[i].security);
        cJSON *networks = scan(results);
        const char *got = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(networks, 0), "security"));
        CHECK(got && strcmp(got, cases[i].security) == 0, msg);
        cJSON_Delete(networks);
    }
}

#define X4(s) s s s s
#define E_ACUTE_16 X4(X4("\xc3\xa9"))         /* 32 bytes, the longest name */
#define E_ACUTE_16_TXT X4(X4("\\xc3\\xa9")) /* as wpa_cli prints it */

static void test_scan_names(void) {
    static const struct { const char *printed, *name; int saved; } cases[] = {
        { "Caf\\xc3\\xa9", "Caf\xc3\xa9", 1 },
        { "Bob\\\"s", "Bob\"s", 1 },
        { "a\\\\xc3\\\\", "a\\xc3\\", 1 },
        { E_ACUTE_16_TXT, E_ACUTE_16, 1 },
        /* not text a JSON answer or the saved file can carry: as wpa_cli prints it */
        { "Ca\\xe9", "Ca\\xe9", 0 },
        { "\\xc3", "\\xc3", 0 },
        { "\\xe0\\x80\\x80", "\\xe0\\x80\\x80", 0 },         /* overlong */
        { "\\xed\\xa0\\x80", "\\xed\\xa0\\x80", 0 },         /* a surrogate */
        { "\\xf4\\x90\\x80\\x80", "\\xf4\\x90\\x80\\x80", 0 }, /* past U+10FFFF */
        { "a\\x00b", "a\\x00b", 0 },
        { "a\\n\\r\\t\\e\\x7f", "a\\n\\r\\t\\e\\x7f", 0 },
        /* not escaped at all, as the stock wpa_cli 0.7.2 prints it */
        { "a\\b\"c\\", "a\\b\"c\\", 1 },
        { "a\\x4", "a\\x4", 1 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char results[512], msg[256], conf[1024], psk[128];
        /* flags as long as those of a WPA/WPA2/WPA3 access point */
        snprintf(results, sizeof(results), SCAN_HEADER "02:00:00:00:00:01\t2412\t-50\t"
                 "[WPA-PSK-CCMP+TKIP][WPA2-PSK+SAE+FT/PSK+FT/SAE+PSK-SHA256-CCMP+TKIP-preauth][WPS-PBC][ESS][P2P][UTF-8]"
                 "\t%s\n", cases[i].printed);
        cJSON *networks = scan(results);
        const char *got = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(networks, 0), "ssid"));
        snprintf(msg, sizeof(msg), "scan: the name printed as %s", cases[i].printed);
        CHECK(got && strcmp(got, cases[i].name) == 0, msg);
        if (got && cases[i].saved) {
            snprintf(msg, sizeof(msg), "scan: the name printed as %s can be saved", cases[i].printed);
            CHECK(!wpa_conf_value_error(got, 0) && wifi_config_text(conf, sizeof(conf), got, "password1", 0, 0) == 0 &&
                  wifi_config_psk_of(conf, got, psk, sizeof(psk)) == 0 && strcmp(psk, "password1") == 0, msg);
        }
        cJSON_Delete(networks);
    }

    /* alike up to the last of their 32 bytes */
    cJSON *networks = scan(SCAN_HEADER
        "02:00:00:00:00:01\t2412\t-50\t[ESS]\t" E_ACUTE_16_TXT "\n"
        "02:00:00:00:00:02\t2412\t-60\t[ESS]\t" X4("\\xc3\\xa9") X4("\\xc3\\xa9") X4("\\xc3\\xa9")
        "\\xc3\\xa9\\xc3\\xa9\\xc3\\xa9\\xc3\\xa8\n"
        "02:00:00:00:00:03\t2412\t-70\t[ESS]\t" E_ACUTE_16_TXT "\n");
    CHECK(cJSON_GetArraySize(networks) == 2, "scan: long names that differ at the end are two networks, the same one is one");
    cJSON_Delete(networks);
}

/* once only: the name is kept for 5 s */
static void test_current_name(void) {
    char ssid[WIFI_SSID_TXT_MAX];
    g_status = "bssid=02:00:00:00:00:01\nssid=" E_ACUTE_16_TXT "\nwpa_state=COMPLETED\n";
    net_get_wifi_ssid(ssid, sizeof(ssid));
    CHECK(strcmp(ssid, E_ACUTE_16) == 0, "status: the longest name of the current network, unescaped");
    net_get_wifi_ssid(ssid, sizeof(ssid));
    CHECK(strcmp(ssid, E_ACUTE_16) == 0, "status: the same name from the cache");
}

/* More networks than the list holds, with the longest names wpa_cli prints (32 bytes as \xHH) */
static void test_scan_limits(void) {
    static char results[70 * 256];
    size_t len = (size_t)snprintf(results, sizeof(results), SCAN_HEADER);
    for (int i = 0; i < 70; i++) {
        len += (size_t)snprintf(results + len, sizeof(results) - len, "02:00:00:00:00:%02x\t2412\t-50\t[ESS]\t%02d", i, i);
        for (int b = 2; b < 32; b++) len += (size_t)snprintf(results + len, sizeof(results) - len, "\\xc3");
        len += (size_t)snprintf(results + len, sizeof(results) - len, "\n");
    }
    cJSON *networks = scan(results);
    CHECK(cJSON_GetArraySize(networks) == 64, "scan: 64 networks at most");
    cJSON_Delete(networks);
}

int main(void) {
    test_value_rules();
    test_written_as_typed();
    test_one_at_a_time();
    test_psk_reader();
    test_scan();
    test_scan_security();
    test_scan_names();
    test_scan_limits();
    test_current_name();
    if (g_failures) {
        printf("%d Wi-Fi configuration check(s) FAILED\n", g_failures);
        return 1;
    }
    printf("All Wi-Fi configuration and scan checks passed\n");
    return 0;
}
