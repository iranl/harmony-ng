#include "http_api_network.h"
#include "platform.h"
#include "bt_route.h"
#include "hub_network_util.h"
#include "http_util.h"
#include "config_store.h"
#include "cJSON.h"
#include "wpa_conf.h"
#include "wifi_config.h"
#include "http_api_ota.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdint.h>
#include <time.h>
#include <arpa/inet.h>
#include <sys/socket.h>

static int parse_ipv4(const char *s, uint32_t *out) {
    struct in_addr a;
    if (!s || !is_safe_ipv4(s) || inet_pton(AF_INET, s, &a) != 1) return 0;
    *out = ntohl(a.s_addr);
    return 1;
}

/* NULL when a static address, mask, gateway (optional) and DNS list (optional, space or comma
 * separated) can work together, otherwise the reason */
static const char *static_address_error(const char *ip_s, const char *mask_s, const char *gw_s, const char *dns_s) {
    uint32_t ip, mask, gw;
    if (!parse_ipv4(ip_s, &ip)) return "Static mode needs a valid IPv4 address";
    if (!parse_ipv4(mask_s, &mask) || mask == 0 || ((~mask) & ((~mask) + 1)) != 0) return "Invalid netmask";
    uint32_t net = ip & mask, host = ip & ~mask;
    if ((ip >> 24) == 0 || (ip >> 24) == 127 || (ip >> 24) >= 224) return "The address cannot be used by a host";
    if (~mask > 1 && (host == 0 || host == ~mask)) return "The address is the network or broadcast address of its subnet";
    if (gw_s && gw_s[0]) {
        if (!parse_ipv4(gw_s, &gw)) return "Invalid gateway address";
        if ((gw & mask) != net || gw == ip) return "The gateway is not in the same subnet as the address";
    }
    if (dns_s && dns_s[0]) {
        char buf[64], *save = NULL;
        if (strlen(dns_s) >= sizeof(buf)) return "Invalid DNS server list";
        snprintf(buf, sizeof(buf), "%s", dns_s);
        for (char *tok = strtok_r(buf, " ,", &save); tok; tok = strtok_r(NULL, " ,", &save)) {
            uint32_t d;
            if (!parse_ipv4(tok, &d)) return "Invalid DNS server address";
        }
    }
    return NULL;
}

/* The interface dump in GET /api/network-status: the program, and how long it may take */
#define IFCONFIG_MAX_MS 1000
static const char *ifconfig_path(void) {
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_IFCONFIG");
    if (t && t[0]) return t;
#endif
    return "/sbin/ifconfig";
}

/* RAM files of the background jobs and of network_manager.sh (/tmp; the test build: HARMONY_TEST_TMP_DIR) */
static const char *job_path(char *buf, size_t sz, const char *name) {
    const char *dir = "/tmp";
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_TEST_TMP_DIR");
    if (t && t[0]) dir = t;
#endif
    snprintf(buf, sz, "%s/%s", dir, name);
    return buf;
}

/* The trial of a fixed address: network_manager.sh runs it and describes these files
 * (CONF_PREV, TRIAL_FILE, TRIAL_CONTACT, TRIAL_SECONDS) */
#define ETH_CONF_PREV "ethernet.conf.prev"
#define ETH_TRIAL_FILE "harmony_eth_trial"
#define ETH_TRIAL_CONTACT "harmony_eth_contact"
#define ETH_TRIAL_SECONDS 120

struct eth_trial {
    char state[16]; /* trying, reverting or reverted */
    char ip[16];
    char reason[16]; /* reverting, reverted: no_answer, in_use or interrupted */
};

/* 1 when an address is on trial, or was given up since the Hub started */
static int eth_trial_read(struct eth_trial *t) {
    char path[256];
    memset(t, 0, sizeof(*t));
    FILE *f = fopen(job_path(path, sizeof(path), ETH_TRIAL_FILE), "r");
    if (!f) return 0;
    int n = fscanf(f, "%15s %15s %15s", t->state, t->ip, t->reason);
    fclose(f);
    return n >= 2;
}

static int eth_trial_running(const struct eth_trial *t) {
    return strcmp(t->state, "trying") == 0 || strcmp(t->state, "reverting") == 0;
}

void eth_trial_contact(int client_fd) {
    struct eth_trial t;
    char path[256];
    if (!eth_trial_read(&t) || strcmp(t.state, "trying") != 0) return;
    struct sockaddr_in local, peer;
    socklen_t len = sizeof(local);
    if (getsockname(client_fd, (struct sockaddr *)&local, &len) != 0) return;
    len = sizeof(peer);
    if (getpeername(client_fd, (struct sockaddr *)&peer, &len) != 0) return;
    struct in_addr ip;
    if (inet_pton(AF_INET, t.ip, &ip) != 1 || local.sin_addr.s_addr != ip.s_addr) return;
    if (peer.sin_addr.s_addr == ip.s_addr) return; /* the Hub itself */
    FILE *f = fopen(job_path(path, sizeof(path), ETH_TRIAL_CONTACT), "w");
    if (f) fclose(f);
}

/* Before new Ethernet settings replace the stored ones: with a new fixed address, keeps the stored
 * ones in ethernet.conf.prev, so network_manager.sh tries the address and can go back. Settings
 * already kept there stay: those in ethernet.conf were never tried. address: the ETH_MODE to
 * ETH_GATEWAY lines of the new settings. Returns 1 when the address will be tried, 0 when it is
 * the stored one, -1 when the copy could not be written. */
static int eth_trial_keep_previous(const char *address) {
    if (access(config_store_path(ETH_CONF_PREV), F_OK) == 0) return 1;
    size_t len = 0;
    char *stored = read_file_text_alloc(config_store_path("ethernet.conf"), 4096, &len);
    int same = stored && strstr(stored, address) != NULL;
    int rc = same ? 0 : write_file_content(config_store_path(ETH_CONF_PREV), stored && len ? stored : "ETH_MODE=\"dhcp\"\n") == 0 ? 1 : -1;
    free(stored);
    return rc;
}

/* The script for data and cache on a USB stick (the Linux 6.18 root file system's) */
static const char *usb_storage_script(void) {
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_USB_STORAGE_SH");
    if (t && t[0]) return t;
#endif
    return "/usr/lib/kernel6/usb_storage.sh";
}

/* A shell command run in the background: <tag>_running exists while it runs, and <tag>.rc
 * holds its exit code after, <tag>.log its output. args is put into the command as it is:
 * callers pass only fixed words and checked names. */
static void start_bg_job(const char *tag, const char *args) {
    char flag[256], rc_path[256], log_path[256], name[64], cmd[1024];
    snprintf(name, sizeof(name), "%s_running", tag);
    job_path(flag, sizeof(flag), name);
    snprintf(name, sizeof(name), "%s.rc", tag);
    job_path(rc_path, sizeof(rc_path), name);
    snprintf(name, sizeof(name), "%s.log", tag);
    job_path(log_path, sizeof(log_path), name);
    unlink(rc_path);
    /* the start time (seconds since boot): a job killed with its shell leaves the flag behind */
    FILE *ff = fopen(flag, "w");
    if (ff) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        fprintf(ff, "%ld\n", (long)ts.tv_sec);
        fclose(ff);
    }
    snprintf(cmd, sizeof(cmd),
             "/bin/sh -c 'sh %s >%s 2>&1; echo $? >%s; rm -f %s' >/dev/null 2>&1 &",
             args, log_path, rc_path, flag);
#ifndef TEST_HARNESS
    system(cmd);
#else
    printf("[*] background job (test build, not run): %s\n", cmd);
#endif
}

/* A job runs at most this long (copying a full data partition to a slow stick): an older flag
 * is one a killed job left, and the job no longer counts as running */
#define BG_JOB_MAX_SECS 1800

/* 1 while the job runs; *rc: its exit code, -1 when it never ran or still runs */
static int bg_job_state(const char *tag, int *rc) {
    char path[256], name[64], line[32];
    *rc = -1;
    snprintf(name, sizeof(name), "%s_running", tag);
    FILE *ff = fopen(job_path(path, sizeof(path), name), "r");
    if (ff) {
        long started = -1;
        if (fgets(line, sizeof(line), ff)) started = atol(line);
        fclose(ff);
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        if (started < 0 || (long)ts.tv_sec - started < BG_JOB_MAX_SECS) return 1;
        unlink(path);
    }
    snprintf(name, sizeof(name), "%s.rc", tag);
    FILE *f = fopen(job_path(path, sizeof(path), name), "r");
    if (f) {
        if (fgets(line, sizeof(line), f)) *rc = atoi(line);
        fclose(f);
    }
    return 0;
}

/* Systems on a USB stick that U-Boot-NG boots (docs/USB_BOOT.md, build/kernel6/usb_boot.sh) */
static const char *usb_boot_script(void) {
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_USB_BOOT_SH");
    if (t && t[0]) return t;
#endif
    return "/usr/lib/kernel6/usb_boot.sh";
}

/* a system name usb_boot.sh accepts (name_ok): 1 to 32 letters, digits, . _ -, not starting with a
 * dot (no . or .., nor the folders install builds in) */
static int usb_boot_name_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n == 0 || n > 32 || s[0] == '.') return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i]) && s[i] != '.' && s[i] != '_' && s[i] != '-') return 0;
    return 1;
}

/* the stick system this boot runs (harmony.usb=<name> from U-Boot-NG), or "" on a flash boot */
static void usb_boot_running(char *out, size_t len) {
    const char *path = "/proc/cmdline";
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_PROC_CMDLINE");
    if (t && t[0]) path = t;
#endif
    char line[1024] = "";
    out[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (!fgets(line, sizeof(line), f)) line[0] = '\0';
    fclose(f);
    for (char *p = line; (p = strstr(p, "harmony.usb=")); p++) {
        if (p != line && p[-1] != ' ') continue;
        p += strlen("harmony.usb=");
        size_t n = strcspn(p, " \r\n");
        snprintf(out, len, "%.*s", (int)n, p);
        if (!usb_boot_name_ok(out)) out[0] = '\0';
        return;
    }
}

/* GET /api/usb-boot: running (the stick system this boot runs, "" on a flash boot) and, on a stick
 * boot, the systems on the stick (name, size_kb) and the one U-Boot-NG boots (default, "" for the
 * flash). On a flash boot the stick is not read: that takes the USB port to host mode. */
static cJSON *usb_boot_json(void) {
    char running[40], cmd[320], line[256];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", 1);
    usb_boot_running(running, sizeof(running));
    cJSON_AddStringToObject(o, "running", running);
    cJSON *systems = cJSON_CreateArray();
    char def[40] = "";
    if (running[0]) {
        snprintf(cmd, sizeof(cmd), "sh %s list 2>/dev/null", usb_boot_script());
        FILE *f = popen(cmd, "r");
        while (f && fgets(line, sizeof(line), f)) {
            char mark, name[40];
            long kb;
            if (sscanf(line, "%c %39s %ld", &mark, name, &kb) != 3 || !usb_boot_name_ok(name)) continue;
            cJSON *e = cJSON_CreateObject();
            cJSON_AddStringToObject(e, "name", name);
            cJSON_AddNumberToObject(e, "size_kb", (double)kb);
            cJSON_AddItemToArray(systems, e);
            if (mark == '*') snprintf(def, sizeof(def), "%s", name);
        }
        if (f) pclose(f);
    }
    cJSON_AddItemToObject(o, "systems", systems);
    cJSON_AddStringToObject(o, "default", def);
    return o;
}

/* /dev/sdX or /dev/sdXN: a USB disk name usb_storage.sh setup accepts */
static int usb_disk_name_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if ((n != 8 && n != 9) || strncmp(s, "/dev/sd", 7) != 0 || s[7] < 'a' || s[7] > 'z') return 0;
    return n == 8 || (s[8] >= '1' && s[8] <= '9');
}

/* GET /api/usb-storage: usb_storage.sh status (mode flash, usb or usb-missing; the stick and its
 * space; package: the usb-storage kernel module package installed, missing or builtin) and devices (the USB disks, in host mode), the job running, and the last line the last
 * job printed (its result or why it failed) */
static cJSON *usb_storage_json(void) {
    char path[256], line[256], cmd[320];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", 1);
    cJSON_AddStringToObject(o, "mode", "flash");
    cJSON *disks = cJSON_CreateArray();
    snprintf(cmd, sizeof(cmd), "sh %s status 2>/dev/null; sh %s devices 2>/dev/null",
             usb_storage_script(), usb_storage_script());
    FILE *f = popen(cmd, "r");
    while (f && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *v = strchr(line, '=');
        if (v) {
            *v++ = '\0';
            if ((strcmp(line, "mode") == 0 || strcmp(line, "device") == 0 || strcmp(line, "package") == 0) &&
                is_safe_param(v, "/")) {
                cJSON_DeleteItemFromObjectCaseSensitive(o, line);
                cJSON_AddStringToObject(o, line, v);
            } else if ((strcmp(line, "total_kb") == 0 || strcmp(line, "free_kb") == 0) && v[0]) {
                cJSON_AddNumberToObject(o, line, (double)atol(v));
            }
            continue;
        }
        char dev[16];
        long kb;
        if (sscanf(line, "%15s %ld", dev, &kb) == 2 && usb_disk_name_ok(dev)) {
            cJSON *d = cJSON_CreateObject();
            cJSON_AddStringToObject(d, "device", dev);
            cJSON_AddNumberToObject(d, "size_kb", (double)kb);
            cJSON_AddItemToArray(disks, d);
        }
    }
    if (f) pclose(f);
    cJSON_AddItemToObject(o, "disks", disks);
    int rc, busy = bg_job_state("usb_storage", &rc);
    cJSON_AddBoolToObject(o, "busy", busy);
    char last[256] = "";
    f = fopen(job_path(path, sizeof(path), "usb_storage.log"), "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            if (line[0]) snprintf(last, sizeof(last), "%s", line);
        }
        fclose(f);
    }
    cJSON_AddStringToObject(o, "message", last);
    /* update_required: the package came with a newer system (usb_storage.sh, update.sh
     * kpkg-install exit 4). That failure is over once the package is there, installed another way
     * since (POST /api/kernel-packages) */
    const char *pkg = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "package"));
    int wants_update = strstr(last, "update_required") != NULL;
    int missing = pkg && strcmp(pkg, "missing") == 0;
    if (!busy && rc > 0 && (!wants_update || missing)) {
        cJSON_AddBoolToObject(o, "failed", 1);
        if (wants_update) cJSON_AddBoolToObject(o, "update_required", 1);
    }
    return o;
}

/* Kernel module packages (docs/KERNEL_PACKAGES.md): drivers the Linux 6.18 root file system leaves
 * out, downloaded on demand by update.sh kpkg-install. The root file system names its kernel build
 * (kpkg.build) and which package holds which module (kpkg.index, "<package> <module>"); an
 * installed package is /cache/kernel6/pkg/<build>/<name>/PACKAGE. The test build moves both. */
static const char *kpkg_lib(void) {
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_KPKG_LIB");
    if (t && t[0]) return t;
#endif
    return "/usr/lib/kernel6";
}

static const char *kpkg_dir(void) {
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_KPKG_DIR");
    if (t && t[0]) return t;
#endif
    return "/cache/kernel6/pkg";
}

static const char *update_script(void) {
#ifdef TEST_HARNESS
    const char *t = getenv("HARMONY_UPDATE_SH");
    if (t && t[0]) return t;
#endif
    return "/data/harmony/update.sh";
}

#define KPKG_MAX 8
#define KPKG_NAME_MAX 32

/* 1 to 32 of a-z, 0-9 and '-', not starting with '-' (update.sh kpkg_name_ok) */
static int kpkg_name_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n == 0 || n > KPKG_NAME_MAX || s[0] == '-') return 0;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-')) return 0;
    return 1;
}

/* the root file system's kernel build (hex digits), "" when it has no packages */
static void kpkg_build(char *out, size_t sz) {
    char path[256], line[64] = "";
    out[0] = '\0';
    snprintf(path, sizeof(path), "%s/kpkg.build", kpkg_lib());
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (!fgets(line, sizeof(line), f)) line[0] = '\0';
    fclose(f);
    line[strcspn(line, "\r\n ")] = '\0';
    for (const char *c = line; *c; c++)
        if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f'))) return;
    snprintf(out, sz, "%s", line);
}

/* the package names of kpkg.index, each once, in their order there; returns how many */
static int kpkg_names(char names[KPKG_MAX][KPKG_NAME_MAX + 1]) {
    char path[256], line[256];
    int n = 0;
    snprintf(path, sizeof(path), "%s/kpkg.index", kpkg_lib());
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    while (n < KPKG_MAX && fgets(line, sizeof(line), f)) {
        line[strcspn(line, " \t\r\n")] = '\0';
        if (!kpkg_name_ok(line)) continue;
        int seen = 0;
        for (int i = 0; i < n; i++)
            if (strcmp(names[i], line) == 0) seen = 1;
        if (!seen) snprintf(names[n++], KPKG_NAME_MAX + 1, "%s", line);
    }
    fclose(f);
    return n;
}

static int kpkg_installed(const char *build, const char *name) {
    char path[384];
    if (!build[0]) return 0;
    snprintf(path, sizeof(path), "%s/%s/%s/PACKAGE", kpkg_dir(), build, name);
    return access(path, F_OK) == 0;
}

/* GET /api/kernel-packages: the build, each package (installed; needed: the Hub uses it and it is
 * missing, with why), the job running (install or remove) and the last line it printed */
static cJSON *kpkg_json(void) {
    char build[64], names[KPKG_MAX][KPKG_NAME_MAX + 1], path[384], line[256];
    kpkg_build(build, sizeof(build));
    int n = build[0] ? kpkg_names(names) : 0;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", 1);
    cJSON_AddStringToObject(o, "build", build);
    /* the adapter rc.sh found at boot without the usb-wifi package (its driver's name) */
    char adapter[64] = "";
    FILE *f = fopen(job_path(path, sizeof(path), "harmony_usb_wifi_pkg_missing"), "r");
    if (f) {
        if (fgets(adapter, sizeof(adapter), f)) adapter[strcspn(adapter, "\r\n")] = '\0';
        fclose(f);
        if (!is_safe_param(adapter, "_-")) adapter[0] = '\0';
    }
    /* /cache/kernel6/usb-storage: the data are on a stick. Not through "pkg/..": that folder does
     * not exist before the first package */
    snprintf(path, sizeof(path), "%s", kpkg_dir());
    char *slash = strrchr(path, '/');
    if (slash) snprintf(slash, sizeof(path) - (size_t)(slash - path), "/usb-storage");
    struct stat sb;
    int usb_data = slash && stat(path, &sb) == 0 && sb.st_size > 0;
    int adapter_on = wifi_usb_adapter_setting(config_store_path("ethernet.conf"));
    /* an adapter besides the Hub's own radio in bt_adapters.json; the boot found no package for it */
    int bt_on = bt_route_multi();
    int bt_missed = access(job_path(path, sizeof(path), "harmony_usb_bt_pkg_missing"), F_OK) == 0;
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < n; i++) {
        cJSON *p = cJSON_CreateObject();
        int inst = kpkg_installed(build, names[i]);
        cJSON_AddStringToObject(p, "name", names[i]);
        cJSON_AddBoolToObject(p, "installed", inst);
        const char *why = NULL;
        if (!inst && strcmp(names[i], "usb-storage") == 0 && usb_data) why = "usb-data";
        if (!inst && strcmp(names[i], "usb-wifi") == 0 && adapter[0]) why = "adapter";
        int is_bt = strcmp(names[i], "usb-bluetooth") == 0;
        if (!inst && is_bt && bt_on) why = "bt-adapter";
        cJSON_AddBoolToObject(p, "needed", why != NULL);
        /* in use: not removable (update.sh do_kpkg_remove) */
        cJSON_AddBoolToObject(p, "used", (strcmp(names[i], "usb-storage") == 0 && usb_data) ||
                                         (strcmp(names[i], "usb-wifi") == 0 && adapter_on) || (is_bt && bt_on));
        if (why) cJSON_AddStringToObject(p, "reason", why);
        if (why && strcmp(why, "adapter") == 0) cJSON_AddStringToObject(p, "driver", adapter);
        /* installed after the boot found the adapter without it: taken at the next restart */
        if (inst && ((strcmp(names[i], "usb-wifi") == 0 && adapter[0]) || (is_bt && bt_on && bt_missed))) cJSON_AddBoolToObject(p, "restart_needed", 1);
        cJSON_AddItemToArray(arr, p);
    }
    cJSON_AddItemToObject(o, "packages", arr);
    int rc, busy = bg_job_state("kernel_pkg", &rc);
    cJSON_AddBoolToObject(o, "busy", busy);
    if (!busy && rc > 0) cJSON_AddBoolToObject(o, "failed", 1);
    /* exit 4: the update source holds a newer system; an update installs the package with it */
    if (!busy && rc == 4) cJSON_AddBoolToObject(o, "update_required", 1);
    char last[256] = "";
    f = fopen(job_path(path, sizeof(path), "kernel_pkg.log"), "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            if (line[0]) snprintf(last, sizeof(last), "%s", line);
        }
        fclose(f);
    }
    cJSON_AddStringToObject(o, "message", last);
    return o;
}

/* Installs a package of this system in the background (the job kernel_pkg) when it is not
 * installed and no package job runs: the USB Wi-Fi adapter switch turned on. 1 when started. */
static int kpkg_auto_install(const char *name) {
    char build[64], names[KPKG_MAX][KPKG_NAME_MAX + 1], args[400];
    kpkg_build(build, sizeof(build));
    if (!build[0] || kpkg_installed(build, name)) return 0;
    int n = kpkg_names(names), known = 0, rc;
    for (int i = 0; i < n; i++)
        if (strcmp(names[i], name) == 0) known = 1;
    if (!known || bg_job_state("kernel_pkg", &rc)) return 0;
    /* name: a fixed package name of the callers */
    snprintf(args, sizeof(args), "%s kpkg-install %s", update_script(), name);
    start_bg_job("kernel_pkg", args);
    return 1;
}

int http_api_network_handle(int client_fd, const char *method, const char *clean_path,
                            const char *query, const char *body, const char *req) {
    (void)query;
    (void)req;

    /* Route: GET /api/network-status */
    if (strcmp(clean_path, "/api/network-status") == 0 && strcmp(method, "GET") == 0) {
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);

        int usb_host = net_get_usb_host_mode();
        cJSON_AddBoolToObject(st, "usb_host_mode", usb_host);

        char eth_if[32] = {0};
        int eth_onboard = 0;
        int eth_present = net_find_usb_eth_interface_ex(eth_if, sizeof(eth_if), &eth_onboard);
        int eth_carrier = eth_present ? net_get_iface_carrier(eth_if) : 0;
        char eth_ip[32] = {0}, eth_mask[32] = {0}, eth_mac[32] = {0};
        if (eth_present) {
            net_get_iface_ip_mask_mac(eth_if, eth_ip, sizeof(eth_ip), eth_mask, sizeof(eth_mask), eth_mac, sizeof(eth_mac));
        }

        char wifi_ip[32] = {0}, wifi_mask[32] = {0}, wifi_mac[32] = {0}, wifi_ssid[WIFI_SSID_TXT_MAX] = {0}, wifi_if[32];
        platform_wifi_iface(wifi_if, sizeof(wifi_if));
        net_get_iface_ip_mask_mac(wifi_if, wifi_ip, sizeof(wifi_ip), wifi_mask, sizeof(wifi_mask), wifi_mac, sizeof(wifi_mac));
        int wifi_connected = (wifi_ip[0] != '\0');
        if (wifi_connected) {
            net_get_wifi_ssid(wifi_ssid, sizeof(wifi_ssid));
        }

        char gw[64] = "", default_iface[32] = "";
        char mask_dummy[64] = "", mac_dummy[64] = "";
        net_get_network_details(default_iface, sizeof(default_iface), gw, sizeof(gw), mask_dummy, sizeof(mask_dummy), mac_dummy, sizeof(mac_dummy));

        const char *active_if = default_iface[0] ? default_iface : (eth_carrier && eth_ip[0] ? eth_if : wifi_if);
        cJSON_AddStringToObject(st, "active_interface", active_if);

        const char *conn_type = "Disconnected";
        if (eth_carrier && eth_ip[0] && wifi_connected) {
            conn_type = (strcmp(active_if, eth_if) == 0)
                ? (eth_onboard ? "Dual (Onboard Ethernet Active + Wi-Fi Standby)" : "Dual (Ethernet Active + Wi-Fi Standby)")
                : (eth_onboard ? "Dual (Wi-Fi Active + Onboard Ethernet Standby)" : "Dual (Wi-Fi Active + Ethernet Standby)");
        } else if (eth_carrier && eth_ip[0]) {
            conn_type = eth_onboard ? "Onboard Ethernet (PoE/RJ45)" : "Ethernet";
        } else if (wifi_connected && eth_carrier) {
            conn_type = eth_onboard ? "Dual (Wi-Fi Active + Onboard Ethernet Link Up)" : "Dual (Wi-Fi Active + Ethernet Link Up)";
        } else if (wifi_connected && eth_present) {
            conn_type = eth_onboard ? "Dual (Wi-Fi Active + Onboard Ethernet Standby)" : "Dual (Wi-Fi Active + Ethernet Standby)";
        } else if (wifi_connected) {
            conn_type = "Wi-Fi";
        } else if (eth_carrier) {
            conn_type = eth_onboard ? "Onboard Ethernet (Link Up, No IP)" : "Ethernet (Link Up, No IP)";
        }
        cJSON_AddStringToObject(st, "connection_type", conn_type);
        cJSON_AddStringToObject(st, "mode", (strncmp(active_if, "eth", 3) == 0) ? "ethernet" : "wifi");

        if (strcmp(active_if, eth_if) == 0 && eth_ip[0]) {
            cJSON_AddStringToObject(st, "ip", eth_ip);
            cJSON_AddStringToObject(st, "netmask", eth_mask);
            cJSON_AddStringToObject(st, "mac", eth_mac);
        } else {
            char local_ip[64];
            net_get_local_ip(client_fd, local_ip, sizeof(local_ip));
            cJSON_AddStringToObject(st, "ip", wifi_ip[0] ? wifi_ip : local_ip);
            cJSON_AddStringToObject(st, "netmask", wifi_mask[0] ? wifi_mask : "255.255.255.0");
            cJSON_AddStringToObject(st, "mac", wifi_mac[0] ? wifi_mac : mac_dummy);
        }
        cJSON_AddStringToObject(st, "gateway", gw);

        cJSON_AddBoolToObject(st, "eth_present", eth_present);
        cJSON_AddBoolToObject(st, "eth_onboard", eth_onboard);
        cJSON_AddBoolToObject(st, "eth_carrier", eth_carrier);
        cJSON_AddStringToObject(st, "eth_interface", eth_if[0] ? eth_if : "none");
        cJSON_AddStringToObject(st, "eth_ip", eth_ip);
        cJSON_AddStringToObject(st, "eth_mask", eth_mask);
        cJSON_AddStringToObject(st, "eth_mac", eth_mac);

        cJSON_AddBoolToObject(st, "wifi_connected", wifi_connected);
        cJSON_AddStringToObject(st, "wifi_interface", wifi_if);
        cJSON_AddStringToObject(st, "wifi_ip", wifi_ip);
        cJSON_AddStringToObject(st, "wifi_mask", wifi_mask);
        cJSON_AddStringToObject(st, "wifi_mac", wifi_mac);
        cJSON_AddStringToObject(st, "wifi_ssid", wifi_ssid);
        char wifi_country[8] = {0};
        wifi_config_get_country(wifi_country, sizeof(wifi_country));
        cJSON_AddStringToObject(st, "wifi_country", wifi_country);

        cJSON *cfg = cJSON_CreateObject();
        int usb_wifi = 1; /* Wi-Fi setup over USB (hub_util usbwifi): on unless USB_WIFI_SETUP=0 */
        FILE *cff = fopen(config_store_path("ethernet.conf"), "r");
        if (cff) {
            char cline[128];
            while (fgets(cline, sizeof(cline), cff)) {
                char *eq = strchr(cline, '=');
                if (!eq) continue;
                *eq = '\0';
                char *k = cline;
                char *v = eq + 1;
                while (*k == ' ' || *k == '\t') k++;
                char *ken = k + strlen(k) - 1;
                while (ken > k && (*ken == ' ' || *ken == '\t' || *ken == '\r' || *ken == '\n')) *ken-- = '\0';
                while (*v == ' ' || *v == '\t' || *v == '"') v++;
                char *ven = v + strlen(v) - 1;
                while (ven >= v && (*ven == ' ' || *ven == '\t' || *ven == '\r' || *ven == '\n' || *ven == '"')) *ven-- = '\0';
                if (strcmp(k, "ETH_ENABLED") == 0) cJSON_AddBoolToObject(cfg, "eth_enabled", atoi(v) == 1);
                else if (strcmp(k, "ETH_FALLBACK_WIFI") == 0) cJSON_AddBoolToObject(cfg, "eth_fallback_wifi", atoi(v) == 1);
                else if (strcmp(k, "ETH_MODE") == 0) cJSON_AddStringToObject(cfg, "eth_mode", v);
                else if (strcmp(k, "ETH_IP") == 0) cJSON_AddStringToObject(cfg, "eth_ip", v);
                else if (strcmp(k, "ETH_NETMASK") == 0) cJSON_AddStringToObject(cfg, "eth_netmask", v);
                else if (strcmp(k, "ETH_GATEWAY") == 0) cJSON_AddStringToObject(cfg, "eth_gateway", v);
                else if (strcmp(k, "ETH_DNS") == 0) cJSON_AddStringToObject(cfg, "eth_dns", v);
                else if (strcmp(k, "USB_WIFI_SETUP") == 0) usb_wifi = strcmp(v, "0") != 0;
            }
            fclose(cff);
        }
        cJSON_AddBoolToObject(cfg, "usb_wifi_setup", usb_wifi);
        /* USB Wi-Fi adapter (build/kernel6/rc.sh): the switch, and whether one is in use */
        cJSON_AddBoolToObject(cfg, "usb_wifi_adapter", wifi_usb_adapter_setting(config_store_path("ethernet.conf")));
        cJSON_AddBoolToObject(st, "wifi_usb_adapter", access("/tmp/harmony_wifi_adapter", F_OK) == 0);
        /* the networks kept after the Hub's own one (wifi_config.c), joined when that one is gone */
        char fallbacks[7][WIFI_SSID_TXT_MAX];
        int nfb = wifi_config_fallbacks(fallbacks, 7);
        cJSON *fba = cJSON_AddArrayToObject(st, "wifi_fallbacks");
        for (int i = 0; i < nfb && fba; i++) cJSON_AddItemToArray(fba, cJSON_CreateString(fallbacks[i]));
        cJSON_AddItemToObject(st, "config", cfg);
        struct eth_trial trial;
        if (eth_trial_read(&trial)) {
            cJSON *tr = cJSON_AddObjectToObject(st, "eth_trial");
            cJSON_AddStringToObject(tr, "state", eth_trial_running(&trial) ? "trying" : "reverted");
            cJSON_AddStringToObject(tr, "ip", trial.ip);
            if (!eth_trial_running(&trial)) cJSON_AddStringToObject(tr, "reason", trial.reason);
        }

        /* The ifconfig text is only shown in the web UI: a program that hangs, or is slow to
         * start, must not hold back the answer, so it gets IFCONFIG_MAX_MS and is then killed
         * (the text keeps what it printed until then) */
        char ifconfig_buf[8192];
        char *ifc_argv[] = { (char *)ifconfig_path(), NULL };
        if (run_argv_capture(ifc_argv, ifconfig_buf, sizeof(ifconfig_buf), IFCONFIG_MAX_MS) == RUN_TOO_SLOW) {
            printf("[!] network-status: %s still running after %d ms, killed\n", ifc_argv[0], IFCONFIG_MAX_MS);
        }
        cJSON_AddStringToObject(st, "ifconfig", ifconfig_buf);

        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/wifi-scan */
    if (strcmp(clean_path, "/api/wifi-scan") == 0 && strcmp(method, "GET") == 0) {
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON *networks = cJSON_CreateArray();
        net_scan_wifi_networks(networks);
        cJSON_AddItemToObject(resp, "networks", networks);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/wifi-test */
    if (strcmp(clean_path, "/api/wifi-test") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        if (params) {
            cJSON *p_ssid = cJSON_GetObjectItemCaseSensitive(params, "ssid");
            cJSON *p_pass = cJSON_GetObjectItemCaseSensitive(params, "password");
            cJSON *p_open = cJSON_GetObjectItemCaseSensitive(params, "open");
            cJSON *p_hid = cJSON_GetObjectItemCaseSensitive(params, "hidden");
            cJSON *p_keep = cJSON_GetObjectItemCaseSensitive(params, "keep_password");
            cJSON *p_cc = cJSON_GetObjectItemCaseSensitive(params, "country");
            const char *req_cc = (p_cc && cJSON_IsString(p_cc)) ? p_cc->valuestring : NULL;

            if (req_cc && !wifi_country_valid(req_cc)) {
                cJSON_Delete(params);
                send_json_error(client_fd, 400, "country must be empty, 00, or a 2-letter ISO code (e.g. US, GB, DE)");
                close(client_fd);
                return 1;
            }

            const char *raw_ssid = (p_ssid && cJSON_IsString(p_ssid)) ? p_ssid->valuestring : "";
            char pass_buf[128] = {0};
            int is_open = (p_open && ((cJSON_IsBool(p_open) && cJSON_IsTrue(p_open)) || (cJSON_IsNumber(p_open) && p_open->valueint == 1) || (cJSON_IsString(p_open) && strcmp(p_open->valuestring, "1") == 0)));
            int is_hidden = (p_hid && ((cJSON_IsBool(p_hid) && cJSON_IsTrue(p_hid)) || (cJSON_IsNumber(p_hid) && p_hid->valueint == 1) || (cJSON_IsString(p_hid) && strcmp(p_hid->valuestring, "1") == 0)));
            int keep_pass = (p_keep && ((cJSON_IsBool(p_keep) && cJSON_IsTrue(p_keep)) || (cJSON_IsNumber(p_keep) && p_keep->valueint == 1) || (cJSON_IsString(p_keep) && strcmp(p_keep->valuestring, "1") == 0)));

            if (p_pass && cJSON_IsString(p_pass) && p_pass->valuestring[0]) {
                strncpy(pass_buf, p_pass->valuestring, sizeof(pass_buf) - 1);
            } else if (keep_pass && !is_open && net_get_stored_wifi_psk(raw_ssid, pass_buf, sizeof(pass_buf)) != 0) {
                cJSON_Delete(params);
                send_json_error(client_fd, 400, "No password is stored for this network: enter its password");
                close(client_fd);
                return 1;
            }

            char err_buf[256] = {0};
            const char *bad = wpa_conf_value_error(raw_ssid, 0);
            if (!bad && !is_open) bad = wpa_conf_value_error(pass_buf, 1);
            int res = bad ? -1 : net_test_wifi_connection_country(raw_ssid, pass_buf, is_open, is_hidden, req_cc, err_buf, sizeof(err_buf));
            if (bad) snprintf(err_buf, sizeof(err_buf), "%s", bad);
            cJSON_Delete(params);

            cJSON *resp = cJSON_CreateObject();
            if (res == 0) {
                cJSON_AddBoolToObject(resp, "ok", 1);
                cJSON_AddStringToObject(resp, "message", "Wi-Fi test connection successful");
                send_cjson_resp(client_fd, 200, resp);
            } else {
                cJSON_AddBoolToObject(resp, "ok", 0);
                cJSON_AddStringToObject(resp, "error", err_buf[0] ? err_buf : "Wi-Fi test connection failed");
                send_cjson_resp(client_fd, 400, resp);
            }
            cJSON_Delete(resp);
            close(client_fd);
            return 1;
        }
        send_json_error(client_fd, 400, "Invalid parameters");
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/wifi-forget: removes a stored fallback network */
    if (strcmp(clean_path, "/api/wifi-forget") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        cJSON *p_ssid = params ? cJSON_GetObjectItemCaseSensitive(params, "ssid") : NULL;
        const char *ssid = (p_ssid && cJSON_IsString(p_ssid)) ? p_ssid->valuestring : "";
        char err[160] = "";
        int rc = wifi_config_forget(ssid, err, sizeof(err));
        int has_ssid = ssid[0] != '\0'; /* ssid points into params */
        cJSON_Delete(params);
        if (rc == 0) {
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp, "ok", 1);
            cJSON_AddStringToObject(resp, "message", "Wi-Fi network forgotten");
            send_cjson_resp(client_fd, 200, resp);
            cJSON_Delete(resp);
        } else {
            int code = rc == WIFI_FORGET_BUSY ? 409 : rc == WIFI_FORGET_WRITE ? 500 : rc == WIFI_FORGET_NOT_STORED && has_ssid ? 404 : 400;
            send_json_error(client_fd, code, err[0] ? err : "Wi-Fi network not forgotten");
        }
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/wifi-country */
    if (strcmp(clean_path, "/api/wifi-country") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        cJSON *p_cc = params ? cJSON_GetObjectItemCaseSensitive(params, "country") : NULL;
        const char *cc = (p_cc && cJSON_IsString(p_cc)) ? p_cc->valuestring : "";
        if (!p_cc || !cJSON_IsString(p_cc) || !wifi_country_valid(cc)) {
            if (params) cJSON_Delete(params);
            send_json_error(client_fd, 400, "country must be empty, 00, or a 2-letter ISO code (e.g. US, GB, DE)");
            close(client_fd);
            return 1;
        }
        char cc_copy[8] = {0};
        snprintf(cc_copy, sizeof(cc_copy), "%s", strcmp(cc, "00") == 0 ? "" : cc);
        cJSON_Delete(params);
        char err_buf[256] = {0};
        int rc = wifi_config_set_country(cc_copy, 1, err_buf, sizeof(err_buf));
        if (rc == 0) {
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp, "ok", 1);
            cJSON_AddStringToObject(resp, "country", cc_copy);
            send_cjson_resp(client_fd, 200, resp);
            cJSON_Delete(resp);
        } else if (rc == WIFI_COUNTRY_CONN_FAILED) {
            send_json_error(client_fd, 400, err_buf[0] ? err_buf : "Wi-Fi connection failed with this country setting; previous country restored");
        } else if (rc == WIFI_SAVE_BUSY) {
            send_json_error(client_fd, 409, "Another Wi-Fi test or save is running, try again in a few seconds");
        } else {
            send_json_error(client_fd, 500, err_buf[0] ? err_buf : "Could not save Wi-Fi country (flash full?)");
        }
        close(client_fd);
        return 1;
    }

    /* Route: POST /wifi or POST /api/wifi-save */
    if ((strcmp(clean_path, "/wifi") == 0 || strcmp(clean_path, "/api/wifi-save") == 0) && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        if (params) {
            cJSON *p_ssid = cJSON_GetObjectItemCaseSensitive(params, "ssid");
            cJSON *p_pass = cJSON_GetObjectItemCaseSensitive(params, "password");
            cJSON *p_open = cJSON_GetObjectItemCaseSensitive(params, "open");
            cJSON *p_hid = cJSON_GetObjectItemCaseSensitive(params, "hidden");
            cJSON *p_keep = cJSON_GetObjectItemCaseSensitive(params, "keep_password");
            cJSON *p_force = cJSON_GetObjectItemCaseSensitive(params, "force");
            cJSON *p_app = cJSON_GetObjectItemCaseSensitive(params, "apply");
            cJSON *p_cc = cJSON_GetObjectItemCaseSensitive(params, "country");
            const char *req_cc = (p_cc && cJSON_IsString(p_cc)) ? p_cc->valuestring : NULL;

            if (req_cc && !wifi_country_valid(req_cc)) {
                cJSON_Delete(params);
                send_json_error(client_fd, 400, "country must be empty, 00, or a 2-letter ISO code (e.g. US, GB, DE)");
                close(client_fd);
                return 1;
            }

            const char *raw_ssid = (p_ssid && cJSON_IsString(p_ssid)) ? p_ssid->valuestring : "";
            if (raw_ssid[0]) {
                /* written as typed: wpa_supplicant reads a quoted value without escapes */
                char esc_pass[128] = {0};

                int is_open = (p_open && ((cJSON_IsBool(p_open) && cJSON_IsTrue(p_open)) || (cJSON_IsNumber(p_open) && p_open->valueint == 1) || (cJSON_IsString(p_open) && strcmp(p_open->valuestring, "1") == 0)));
                int is_hidden = (p_hid && ((cJSON_IsBool(p_hid) && cJSON_IsTrue(p_hid)) || (cJSON_IsNumber(p_hid) && p_hid->valueint == 1) || (cJSON_IsString(p_hid) && strcmp(p_hid->valuestring, "1") == 0)));
                int keep_pass = (p_keep && ((cJSON_IsBool(p_keep) && cJSON_IsTrue(p_keep)) || (cJSON_IsNumber(p_keep) && p_keep->valueint == 1) || (cJSON_IsString(p_keep) && strcmp(p_keep->valuestring, "1") == 0)));
                int force_save = (p_force && ((cJSON_IsBool(p_force) && cJSON_IsTrue(p_force)) || (cJSON_IsNumber(p_force) && p_force->valueint == 1) || (cJSON_IsString(p_force) && strcmp(p_force->valuestring, "1") == 0)));

                const char *app_mode = (p_app && cJSON_IsString(p_app)) ? p_app->valuestring : "save";
                int should_apply = (strcmp(app_mode, "reconfigure") == 0 || strcmp(app_mode, "apply") == 0 || strcmp(app_mode, "1") == 0 || strcmp(app_mode, "reboot") == 0);
                if (strcmp(app_mode, "reboot") == 0 && ota_kernel_incomplete()) {
                    /* the save would end in a reboot, and the kernel partition is incomplete */
                    cJSON_Delete(params);
                    send_json_error(client_fd, 409, "The last update could not write the kernel: the Hub would not start. "
                                    "Run the update again first. Nothing was saved.");
                    close(client_fd);
                    return 1;
                }

                if (p_pass && cJSON_IsString(p_pass) && p_pass->valuestring[0]) {
                    snprintf(esc_pass, sizeof(esc_pass), "%s", p_pass->valuestring);
                } else if (keep_pass && !is_open && net_get_stored_wifi_psk(raw_ssid, esc_pass, sizeof(esc_pass)) != 0) {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 400, "No password is stored for this network: enter its password");
                    close(client_fd);
                    return 1;
                }
                const char *bad = wpa_conf_value_error(raw_ssid, 0);
                if (!bad && !is_open) bad = wpa_conf_value_error(esc_pass, 1);
                if (bad) {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 400, bad);
                    close(client_fd);
                    return 1;
                }

                if (req_cc && (!should_apply || force_save)) {
                    const char *norm_cc = (req_cc[0] && strcmp(req_cc, "00") != 0) ? req_cc : "";
                    char cur_cc[8] = {0};
                    (void)wifi_config_get_country(cur_cc, sizeof(cur_cc));
                    if (strcmp(norm_cc, cur_cc) != 0) {
                        cJSON_Delete(params);
                        send_json_error(client_fd, 400, "apply the country with POST /api/wifi-country");
                        close(client_fd);
                        return 1;
                    }
                }

                if (should_apply && !force_save) {
                    char err_buf[256] = {0};
                    int res = net_test_wifi_connection_country(raw_ssid, esc_pass, is_open, is_hidden, req_cc, err_buf, sizeof(err_buf));
                    if (res != 0) {
                        cJSON_Delete(params);
                        cJSON *resp = cJSON_CreateObject();
                        cJSON_AddBoolToObject(resp, "ok", 0);
                        char full_err[300];
                        snprintf(full_err, sizeof(full_err), "Wi-Fi test connection failed: %s. Settings not changed.", err_buf[0] ? err_buf : "handshake timeout");
                        cJSON_AddStringToObject(resp, "error", full_err);
                        send_cjson_resp(client_fd, 400, resp);
                        cJSON_Delete(resp);
                        close(client_fd);
                        return 1;
                    }
                }

                /* both files or neither (wifi_config.c); a failed save keeps the old ones */
                int reboot_after = strcmp(app_mode, "reboot") == 0;
                int saved = wifi_config_save_country(raw_ssid, esc_pass, is_open, is_hidden, req_cc, should_apply && !reboot_after);
                if (saved != 0) {
                    cJSON_Delete(params);
                    if (saved == WIFI_SAVE_BUSY)
                        send_json_error(client_fd, 409, "Another Wi-Fi test is running, try again in a few seconds");
                    else
                        send_json_error(client_fd, 500, "Could not save the Wi-Fi settings (flash full?)");
                    close(client_fd);
                    return 1;
                }

                if (reboot_after) {
#ifndef TEST_HARNESS
                    system("/data/harmony/bin/safe_reboot.sh 2>/dev/null || (killall -9 hub_rf hub_btstack 2>/dev/null; sync 2>/dev/null; sleep 2; reboot -f) &");
#else
                    printf("[*] reboot (test build, not run)\n"); /* never reboot the test host */
#endif
                }

                cJSON_Delete(params);
                cJSON *resp = cJSON_CreateObject();
                cJSON_AddBoolToObject(resp, "ok", 1);
                cJSON_AddStringToObject(resp, "message", should_apply ? "Wi-Fi settings verified and applied" : "Wi-Fi settings saved");
                send_cjson_resp(client_fd, 200, resp);
                cJSON_Delete(resp);
                close(client_fd);
                return 1;
            }
            cJSON_Delete(params);
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp, "ok", 0);
            cJSON_AddStringToObject(resp, "error", "Missing or empty SSID");
            send_cjson_resp(client_fd, 400, resp);
            cJSON_Delete(resp);
            close(client_fd);
            return 1;
        }
        send_json_error(client_fd, 400, "Invalid parameters");
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/usb-storage: data and cache on a USB stick (Linux 6.18 system) */
    if (strcmp(clean_path, "/api/usb-storage") == 0 && strcmp(method, "GET") == 0) {
        cJSON *st = usb_storage_json();
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/usb-boot: the systems on the USB stick U-Boot-NG boots (docs/USB_BOOT.md) */
    if (strcmp(clean_path, "/api/usb-boot") == 0 && strcmp(method, "GET") == 0) {
        cJSON *st = usb_boot_json();
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/usb-boot {action: "default", system} | {action: "off"}: the system U-Boot-NG
     * boots from the stick from the next start, or the flash. Only on a stick boot (the stick is
     * mounted; a flash boot would take the USB port to host mode). */
    if (strcmp(clean_path, "/api/usb-boot") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        cJSON *ja = params ? cJSON_GetObjectItemCaseSensitive(params, "action") : NULL;
        cJSON *js = params ? cJSON_GetObjectItemCaseSensitive(params, "system") : NULL;
        char action[16] = "", sys[40] = "", running[40], args[400];
        if (cJSON_IsString(ja) && (strcmp(ja->valuestring, "default") == 0 || strcmp(ja->valuestring, "off") == 0))
            snprintf(action, sizeof(action), "%s", ja->valuestring);
        if (cJSON_IsString(js) && usb_boot_name_ok(js->valuestring))
            snprintf(sys, sizeof(sys), "%s", js->valuestring);
        cJSON_Delete(params);
        usb_boot_running(running, sizeof(running));
        if (!action[0] || (strcmp(action, "default") == 0 && !sys[0])) {
            send_json_error(client_fd, 400, "action must be default (with system) or off");
            close(client_fd);
            return 1;
        }
        if (!running[0]) {
            send_json_error(client_fd, 409, "The Hub runs from its flash: pick the stick's system with tools/install_usb_boot.py --use");
            close(client_fd);
            return 1;
        }
        /* action is a fixed word, sys checked (letters, digits, . _ -) */
        if (strcmp(action, "default") == 0)
            snprintf(args, sizeof(args), "sh %s default %s >/dev/null 2>&1", usb_boot_script(), sys);
        else
            snprintf(args, sizeof(args), "sh %s off >/dev/null 2>&1", usb_boot_script());
        int rc = system(args);
        if (rc != 0) {
            send_json_error(client_fd, 400, strcmp(action, "default") == 0 ? "No such system on the stick" :
                            "The stick could not be written");
            close(client_fd);
            return 1;
        }
        cJSON *st = usb_boot_json();
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/usb-storage {action}: scan (USB host mode, the USB disks: the USB
     * device side goes), setup {device, confirm: true} (erases that disk, copies data and cache
     * to it, reboots onto it), disable (the flash again from the next boot, as it was at the
     * setup). Runs usb_storage.sh in the background; GET shows busy until it ends. */
    if (strcmp(clean_path, "/api/usb-storage") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        cJSON *ja = params ? cJSON_GetObjectItemCaseSensitive(params, "action") : NULL;
        cJSON *jd = params ? cJSON_GetObjectItemCaseSensitive(params, "device") : NULL;
        int confirm = params && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "confirm"));
        char action[16] = "", device[16] = "";
        if (cJSON_IsString(ja) && (strcmp(ja->valuestring, "scan") == 0 ||
                                   strcmp(ja->valuestring, "setup") == 0 ||
                                   strcmp(ja->valuestring, "disable") == 0))
            snprintf(action, sizeof(action), "%s", ja->valuestring);
        if (cJSON_IsString(jd) && usb_disk_name_ok(jd->valuestring))
            snprintf(device, sizeof(device), "%s", jd->valuestring);
        cJSON_Delete(params);
        if (!action[0]) {
            send_json_error(client_fd, 400, "action must be scan, setup or disable");
            close(client_fd);
            return 1;
        }
        if (strcmp(action, "setup") == 0 && ota_kernel_incomplete()) {
            /* the setup ends in a reboot, and the kernel partition is incomplete */
            send_json_error(client_fd, 409, "The last update could not write the kernel: the Hub would not start. "
                            "Run the update again first. Nothing was changed.");
            close(client_fd);
            return 1;
        }
        if (strcmp(action, "setup") == 0) {
            /* only a disk the Hub lists, and only with the erase confirmed */
            int listed = 0;
            cJSON *st = usb_storage_json();
            cJSON *d;
            cJSON_ArrayForEach(d, cJSON_GetObjectItemCaseSensitive(st, "disks")) {
                cJSON *dv = cJSON_GetObjectItemCaseSensitive(d, "device");
                if (cJSON_IsString(dv) && strcmp(dv->valuestring, device) == 0) listed = 1;
            }
            cJSON_Delete(st);
            if (!listed || !confirm) {
                send_json_error(client_fd, 400, "setup needs a listed USB disk and confirm: true (the disk is erased)");
                close(client_fd);
                return 1;
            }
        }
        int rc;
        if (bg_job_state("usb_storage", &rc)) {
            send_json_error(client_fd, 409, "A USB storage action is already running");
            close(client_fd);
            return 1;
        }
        char args[400];
        /* action is a fixed word and device /dev/sd[a-z][1-9] (checked above) */
        if (strcmp(action, "setup") == 0)
            snprintf(args, sizeof(args), "%s setup %s --yes", usb_storage_script(), device);
        else
            snprintf(args, sizeof(args), "%s %s", usb_storage_script(), action);
        start_bg_job("usb_storage", args);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "status", "running");
        cJSON_AddStringToObject(resp, "action", action);
        send_cjson_resp(client_fd, 202, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/kernel-packages: the drivers the Hub downloads on demand (USB storage, USB
     * Wi-Fi), installed or not */
    if (strcmp(clean_path, "/api/kernel-packages") == 0 && strcmp(method, "GET") == 0) {
        cJSON *st = kpkg_json();
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/kernel-packages {action: install|remove, name}: update.sh kpkg-install
     * (download from the update source, checked against the signed release manifest) or
     * kpkg-remove, in the background; GET shows busy until it ends and its last line */
    if (strcmp(clean_path, "/api/kernel-packages") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        cJSON *ja = params ? cJSON_GetObjectItemCaseSensitive(params, "action") : NULL;
        cJSON *jn = params ? cJSON_GetObjectItemCaseSensitive(params, "name") : NULL;
        char action[16] = "", name[KPKG_NAME_MAX + 1] = "", build[64];
        if (cJSON_IsString(ja) && (strcmp(ja->valuestring, "install") == 0 || strcmp(ja->valuestring, "remove") == 0))
            snprintf(action, sizeof(action), "%s", ja->valuestring);
        if (cJSON_IsString(jn) && kpkg_name_ok(jn->valuestring))
            snprintf(name, sizeof(name), "%s", jn->valuestring);
        cJSON_Delete(params);
        if (!action[0]) {
            send_json_error(client_fd, 400, "action must be install or remove");
            close(client_fd);
            return 1;
        }
        /* only a package of this system (kpkg.index) */
        char names[KPKG_MAX][KPKG_NAME_MAX + 1];
        kpkg_build(build, sizeof(build));
        int n = build[0] ? kpkg_names(names) : 0, known = 0;
        for (int i = 0; i < n; i++)
            if (name[0] && strcmp(names[i], name) == 0) known = 1;
        if (!known) {
            send_json_error(client_fd, 400, "name must be a package of this system (GET /api/kernel-packages)");
            close(client_fd);
            return 1;
        }
        int rc;
        if (bg_job_state("kernel_pkg", &rc)) {
            send_json_error(client_fd, 409, "A kernel package action is already running");
            close(client_fd);
            return 1;
        }
        char args[400];
        /* action is a fixed word, name a listed package name (a-z, 0-9, -) */
        snprintf(args, sizeof(args), "%s kpkg-%s %s", update_script(), action, name);
        start_bg_job("kernel_pkg", args);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "status", "running");
        cJSON_AddStringToObject(resp, "action", action);
        cJSON_AddStringToObject(resp, "name", name);
        send_cjson_resp(client_fd, 202, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /ethernet or POST /api/ethernet-save */
    if ((strcmp(clean_path, "/ethernet") == 0 || strcmp(clean_path, "/api/ethernet-save") == 0) && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        if (params) {
            struct eth_trial trial;
            if (eth_trial_read(&trial) && eth_trial_running(&trial)) {
                cJSON_Delete(params);
                send_json_error(client_fd, 409, "The Hub is trying a new address, try again in a few seconds");
                close(client_fd);
                return 1;
            }
            char conf_buf[1024], address[256];
            cJSON *p_en = cJSON_GetObjectItemCaseSensitive(params, "eth_enabled");
            cJSON *p_fb = cJSON_GetObjectItemCaseSensitive(params, "eth_fallback_wifi");
            cJSON *p_mode = cJSON_GetObjectItemCaseSensitive(params, "eth_mode");
            cJSON *p_ip = cJSON_GetObjectItemCaseSensitive(params, "eth_ip");
            cJSON *p_mask = cJSON_GetObjectItemCaseSensitive(params, "eth_netmask");
            cJSON *p_gw = cJSON_GetObjectItemCaseSensitive(params, "eth_gateway");
            cJSON *p_dns = cJSON_GetObjectItemCaseSensitive(params, "eth_dns");
            cJSON *p_usb = cJSON_GetObjectItemCaseSensitive(params, "usb_wifi_setup");

            int is_pro = (access("/usr/bin/network_switch.sh", F_OK) == 0 || access("/sys/class/net/ethsw", F_OK) == 0);
            if (!is_pro) {
                FILE *sf = fopen(config_store_path("skin"), "r");
                if (sf) {
                    char sbuf[16] = {0};
                    if (fgets(sbuf, sizeof(sbuf), sf) && strstr(sbuf, "115")) is_pro = 1;
                    fclose(sf);
                }
            }
            int eth_en = 1;
            if (p_en && !is_pro) {
                if (cJSON_IsBool(p_en)) eth_en = cJSON_IsTrue(p_en);
                else if (cJSON_IsNumber(p_en)) eth_en = (p_en->valueint != 0);
                else if (cJSON_IsString(p_en)) eth_en = (strcmp(p_en->valuestring, "0") != 0 && strcasecmp(p_en->valuestring, "false") != 0);
            }
            int eth_fb = 1;
            if (p_fb) {
                if (cJSON_IsBool(p_fb)) eth_fb = cJSON_IsTrue(p_fb);
                else if (cJSON_IsNumber(p_fb)) eth_fb = (p_fb->valueint != 0);
                else if (cJSON_IsString(p_fb)) eth_fb = (strcmp(p_fb->valuestring, "0") != 0 && strcasecmp(p_fb->valuestring, "false") != 0);
            }

            /* Unlike the other fields, usb_wifi_setup left out keeps the stored value: the web UIs
             * send it only after reading the stored value, and an Ethernet save from an older
             * client must not turn the USB setup back on */
            int usb_wifi = wifi_usb_setup_setting(config_store_path("ethernet.conf"));
            if (p_usb) {
                if (cJSON_IsBool(p_usb)) usb_wifi = cJSON_IsTrue(p_usb);
                else if (cJSON_IsNumber(p_usb)) usb_wifi = (p_usb->valueint != 0);
                else if (cJSON_IsString(p_usb)) usb_wifi = (strcmp(p_usb->valuestring, "0") != 0 && strcasecmp(p_usb->valuestring, "false") != 0);
            }
            /* the USB Wi-Fi adapter switch: also kept when left out (it applies at the next boot;
             * an adapter unplugged meanwhile hands over to the built-in Wi-Fi: network_manager.sh) */
            cJSON *p_adp = cJSON_GetObjectItemCaseSensitive(params, "usb_wifi_adapter");
            int usb_adapter = wifi_usb_adapter_setting(config_store_path("ethernet.conf"));
            if (p_adp) {
                int want = usb_adapter;
                if (cJSON_IsBool(p_adp)) want = cJSON_IsTrue(p_adp);
                else if (cJSON_IsNumber(p_adp)) want = (p_adp->valueint != 0);
                else if (cJSON_IsString(p_adp)) want = (strcmp(p_adp->valuestring, "0") != 0 && strcasecmp(p_adp->valuestring, "false") != 0);
                usb_adapter = want;
            }

            const char *mode_val = (p_mode && cJSON_IsString(p_mode) && strcasecmp(p_mode->valuestring, "static") == 0) ? "static" : "dhcp";
            const char *raw_ip = (p_ip && cJSON_IsString(p_ip)) ? p_ip->valuestring : "";
            const char *raw_mask = (p_mask && cJSON_IsString(p_mask)) ? p_mask->valuestring : "255.255.255.0";
            const char *raw_gw = (p_gw && cJSON_IsString(p_gw)) ? p_gw->valuestring : "";
            const char *raw_dns = (p_dns && cJSON_IsString(p_dns)) ? p_dns->valuestring : "";

            const char *valid_ip = is_safe_ipv4(raw_ip) ? raw_ip : "";
            const char *valid_mask = is_safe_ipv4(raw_mask) ? raw_mask : "255.255.255.0";
            const char *valid_gw = is_safe_ipv4(raw_gw) ? raw_gw : "";
            const char *valid_dns = (is_safe_param(raw_dns, ". ,") && strlen(raw_dns) < 64) ? raw_dns : "";

            /* A static address is applied to Ethernet and Wi-Fi: refuse values that cannot work
             * instead of trying them (dhcp mode keeps the old lenient handling) */
            if (strcmp(mode_val, "static") == 0) {
                const char *bad = static_address_error(raw_ip, raw_mask, raw_gw, raw_dns);
                if (bad) {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 400, bad);
                    close(client_fd);
                    return 1;
                }
            }

            snprintf(address, sizeof(address),
                "ETH_MODE=\"%s\"\n"
                "ETH_IP=\"%s\"\n"
                "ETH_NETMASK=\"%s\"\n"
                "ETH_GATEWAY=\"%s\"\n",
                mode_val, valid_ip, valid_mask, valid_gw);
            snprintf(conf_buf, sizeof(conf_buf),
                "ETH_ENABLED=%d\n"
                "ETH_FALLBACK_WIFI=%d\n"
                "%s"
                "ETH_DNS=\"%s\"\n"
                "USB_WIFI_SETUP=%d\n"
                "USB_WIFI_ADAPTER=%d\n",
                eth_en, eth_fb, address, valid_dns, usb_wifi, usb_adapter);

            int is_static = strcmp(mode_val, "static") == 0;
            int on_trial = is_static ? eth_trial_keep_previous(address) : 0;
            if (on_trial < 0 || write_file_content(config_store_path("ethernet.conf"), conf_buf) != 0) {
                cJSON_Delete(params);
                send_json_error(client_fd, 500, "Could not save the Ethernet settings (flash full?)");
                close(client_fd);
                return 1;
            }

            if (!is_static) unlink(config_store_path(ETH_CONF_PREV)); /* an address saved but never tried */
            char trial_path[256];
            unlink(job_path(trial_path, sizeof(trial_path), ETH_TRIAL_FILE)); /* the last address given up */

            cJSON *p_app = cJSON_GetObjectItemCaseSensitive(params, "apply");
            if (p_app && cJSON_IsString(p_app) && (strcmp(p_app->valuestring, "apply") == 0 || strcmp(p_app->valuestring, "1") == 0 || strcmp(p_app->valuestring, "reconfigure") == 0 || strcmp(p_app->valuestring, "restart") == 0)) {
                /* the installers (deploy_hub.py, update.sh) put the scripts in /data/harmony/, as
                 * init.sh expects: /data/harmony/bin/ holds no network_manager.sh, so the apply
                 * did nothing while the request answered "saved" */
                system("/data/harmony/network_manager.sh apply 2>/dev/null &");
            }
            cJSON_Delete(params);

            /* the switch on: its drivers come as the usb-wifi package (GET /api/kernel-packages) */
            int pkg_started = usb_adapter ? kpkg_auto_install("usb-wifi") : 0;
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp, "ok", 1);
            cJSON_AddStringToObject(resp, "message", "Ethernet configuration saved");
            if (on_trial) cJSON_AddNumberToObject(resp, "trial_seconds", ETH_TRIAL_SECONDS);
            if (pkg_started) cJSON_AddBoolToObject(resp, "package_install", 1);
            send_cjson_resp(client_fd, 200, resp);
            cJSON_Delete(resp);
            close(client_fd);
            return 1;
        }
        send_json_error(client_fd, 400, "Invalid parameters");
        close(client_fd);
        return 1;
    }

    return 0;
}
