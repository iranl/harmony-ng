#include "http_api_system.h"
#include "atomic_file.h"
#include "icon_trim.h"
#include "platform.h"
#include "ota_source.h"
#include "hub_info.h"
#include "hub_mdns.h"
#include "http_util.h"
#include "http_auth.h"
#include "http_api_custom_icons.h"
#include "icon_pack.h"
#include "hub_network_util.h"
#include "config_store.h"
#include "hw_action.h"
#include "orchestrator.h"
#include "hub_mqtt.h"
#include "hbus_server.h"
#include "hub_ssdp.h"
#include "harmony_version.h"
#include "resource_cache.h"
#include "cJSON.h"
#include "timezone_db.h"
#include "hub_led.h"
#include "http_api_ota.h"
#include "hub_cmd.h"
#include "hub_log.h"
#include "utf8_cut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/socket.h>
#include <sys/utsname.h>

extern int g_dry_run;



static void get_disk_space_kb(uint64_t *total_kb, uint64_t *free_kb) {
    struct statvfs sv;
    *total_kb = 5120;
    *free_kb = 0;
    if (statvfs("/data", &sv) == 0 && sv.f_frsize > 0) {
        *total_kb = ((uint64_t)sv.f_blocks * sv.f_frsize) / 1024;
        *free_kb = ((uint64_t)sv.f_bavail * sv.f_frsize) / 1024;
    } else if (statvfs("/", &sv) == 0 && sv.f_frsize > 0) {
        *total_kb = ((uint64_t)sv.f_blocks * sv.f_frsize) / 1024;
        *free_kb = ((uint64_t)sv.f_bavail * sv.f_frsize) / 1024;
    }
}

/* /cache on the file system of /data (the Linux 6.18 system's one data partition, or both on a
 * USB stick): the same blocks, counted once (as data) */
static int cache_shares_data(void) {
    struct statvfs d, c;
    if (statvfs("/data", &d) != 0 || statvfs("/cache", &c) != 0) return 0;
    return d.f_frsize == c.f_frsize && d.f_blocks == c.f_blocks && d.f_bfree == c.f_bfree;
}

/* 0 and 0 when /cache shares the data file system (cache_shares_data) */
static void get_cache_space_kb(uint64_t *total_kb, uint64_t *free_kb) {
    struct statvfs sv;
    *total_kb = 0;
    *free_kb = 0;
    if (cache_shares_data()) return;
    if (statvfs("/cache", &sv) == 0 && sv.f_frsize > 0) {
        *total_kb = ((uint64_t)sv.f_blocks * sv.f_frsize) / 1024;
        *free_kb = ((uint64_t)sv.f_bavail * sv.f_frsize) / 1024;
    }
}

/* /etc is on flash: rewrite only when the content changes (every start applies the settings) */
static void write_file_if_changed(const char *path, const char *text) {
    size_t len = 0;
    char *cur = read_file_text_alloc(path, 4096, &len);
    int same = cur && len == strlen(text) && memcmp(cur, text, len) == 0;
    free(cur);
    if (!same && write_file_content(path, text) != 0) {
        fprintf(stderr, "[-] Could not write %s\n", path);
    }
}

static void apply_hub_hostname(const char *hub_name) {
#ifdef TEST_HARNESS
    (void)hub_name;
#else
    if (g_dry_run) return;
    if (PLATFORM_OS_MANAGED) return; /* the operating system's hostname */
    char host[64];
    net_sanitize_hostname(hub_name, host, sizeof(host));
    char cur[64];
    cur[0] = '\0';
    if (gethostname(cur, sizeof(cur)) == 0) {
        cur[sizeof(cur) - 1] = '\0';
    } else {
        cur[0] = '\0';
    }
    int changed = (strcmp(cur, host) != 0);
    if (changed && sethostname(host, strlen(host)) != 0) {
        fprintf(stderr, "[-] Could not set hostname to %s: %s\n", host, strerror(errno));
    }
    char line[80];
    snprintf(line, sizeof(line), "%s\n", host);
    write_file_if_changed("/etc/hostname", line);
    if (changed) {
        const char *nm = (access("/data/harmony/network_manager.sh", X_OK) == 0)
                         ? "/data/harmony/network_manager.sh"
                         : (access("/data/harmony/bin/network_manager.sh", X_OK) == 0
                            ? "/data/harmony/bin/network_manager.sh" : NULL);
        if (nm) {
            char cmd[192];
            snprintf(cmd, sizeof(cmd), "/bin/sh -c 'sleep 1; %s renew_dhcp' >/dev/null 2>&1 &", nm);
            if (system(cmd) < 0) {
                /* best-effort background DHCP renewal */
            }
        }
    }
#endif
}

/* The Logitech icon archive (icon_trim.h): whether the whole of it is on the Hub, its size, and
 * whether it is kept (else hub_daemon keeps only the icons in use) */
static void icon_archive_fields(cJSON *resp) {
    long bytes = 0;
    cJSON_AddBoolToObject(resp, "icon_archive_installed", icon_archive_installed(&bytes));
    cJSON_AddNumberToObject(resp, "icon_archive_bytes", (double)bytes);
    cJSON_AddBoolToObject(resp, "icon_archive_keep", access(ICON_TRIM_KEEP_FILE, F_OK) == 0);
}

void apply_hub_settings(const struct hub_settings *s) {
    if (!s) return;
    hw_set_hub_name(s->hub_name);   /* sent to plugins as "hub_name" */
    apply_hub_hostname(s->hub_name);
    hub_mdns_apply_settings(s);
    hbus_apply_settings(s);
    hub_ssdp_apply_settings(s);
    if (s->timezone[0]) {
        char posix_tz[64];
        timezone_to_posix(s->timezone, posix_tz, sizeof(posix_tz));
        char line[80];
        snprintf(line, sizeof(line), "%s\n", posix_tz);
        write_file_if_changed("/etc/TZ", line);
        setenv("TZ", posix_tz, 1);
        tzset();
    }
    /* the colour, or off in the night window (hub_led_night.c, docs/HUB_LED.md); after the time zone,
     * which the window is in */
    hub_led_configure(s->led_mode, s->led_ack, s->led_night_enabled, s->led_night_start, s->led_night_end);
    if (s->ntp_server[0] && !g_dry_run) {
        char line[160];
        snprintf(line, sizeof(line), "server %s\n", s->ntp_server);
        write_file_if_changed("/etc/ntp.conf", line);
    }
}

int http_api_system_handle(int client_fd, const char *method, const char *clean_path,
                           const char *query, const char *body, const char *req,
                           enum http_role auth_role, const char *auth_user) {
    (void)req;

    /* Route: GET /api/status */
    if (strcmp(clean_path, "/api/status") == 0 && strcmp(method, "GET") == 0) {
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        struct hub_settings cs;
        config_store_get_settings(&cs);
        cJSON_AddStringToObject(st, "hub_name", cs.hub_name[0] ? cs.hub_name : "Harmony Hub");
        char fw_now[128];
        hub_info_firmware(fw_now, sizeof(fw_now));
        cJSON_AddStringToObject(st, "firmware", fw_now);
        uint32_t kib = hub_info_mem_total_kb();
        if (kib) cJSON_AddNumberToObject(st, "mem_total_kb", kib);
        hub_info_add_status_fields(st, &cs);
        cJSON_AddStringToObject(st, "activity", orch_get_current_activity());
        cJSON_AddNumberToObject(st, "state", (int)orch_get_state());
        cJSON_AddBoolToObject(st, "busy", orch_is_busy() ? 1 : 0);
        /* what an import may still add to devices.json (commands-batch answers 413 past it) */
        cJSON_AddNumberToObject(st, "devicesBytes", (double)config_store_devices_bytes());
        cJSON_AddNumberToObject(st, "configMaxBytes", CONFIG_FILE_MAX_BYTES);
        char local_ip[64];
        net_get_local_ip(client_fd, local_ip, sizeof(local_ip));
        cJSON_AddStringToObject(st, "ip", local_ip);
        uint64_t total_kb = 5120, free_kb = 0;
        get_disk_space_kb(&total_kb, &free_kb);
        cJSON_AddNumberToObject(st, "total_kb", (double)total_kb);
        cJSON_AddNumberToObject(st, "free_kb", (double)free_kb);
        uint64_t cache_total_kb = 0, cache_free_kb = 0;
        get_cache_space_kb(&cache_total_kb, &cache_free_kb);
        cJSON_AddNumberToObject(st, "cache_total_kb", (double)cache_total_kb);
        cJSON_AddNumberToObject(st, "cache_free_kb", (double)cache_free_kb);
        /* updating (and update_state, update_run, update_target, update_error): hub_info_add_status_fields */

        int auth_on = 0;
        load_user_accounts(NULL, 0, &auth_on);
        cJSON_AddBoolToObject(st, "auth_enabled", auth_on);
        cJSON_AddStringToObject(st, "role", auth_role == ROLE_USER ? "user" : "admin");
        cJSON_AddStringToObject(st, "user", auth_user && auth_user[0] ? auth_user : "admin");

        FILE *uf = fopen("/proc/uptime", "r");
        if (uf) {
            double up_sec = 0;
            if (fscanf(uf, "%lf", &up_sec) == 1) {
                cJSON_AddNumberToObject(st, "uptime_sec", (long)up_sec);
            }
            fclose(uf);
        }

        char mhost[128] = {0}, mbase[128] = {0};
        int mport = 1883, mconn = 0;
        daemon_get_mqtt_info(mhost, sizeof(mhost), &mport, mbase, sizeof(mbase), &mconn);

        cJSON *mj = cJSON_CreateObject();
        cJSON_AddBoolToObject(mj, "connected", mconn);
        cJSON_AddStringToObject(mj, "broker", mhost);
        cJSON_AddNumberToObject(mj, "port", mport);
        cJSON_AddStringToObject(mj, "baseTopic", mbase);
        cJSON_AddBoolToObject(mj, "v2", 1);
        cJSON_AddItemToObject(st, "mqtt", mj);

        http_ensure_icons_extracted();
        int icons_present = icon_pack_available();
        struct stat st_icon;
        const char *icon_dir = HARMONY_TMP_WWW "/assets/icons";
        if (stat(icon_dir, &st_icon) != 0) {
            icon_dir = "/cache/www/assets/icons";
        }
        if (stat(icon_dir, &st_icon) == 0 && S_ISDIR(st_icon.st_mode)) {
            DIR *d = opendir(icon_dir);
            if (d) {
                struct dirent *de;
                while ((de = readdir(d)) != NULL) {
                    if (de->d_name[0] != '.') {
                        icons_present = 1;
                        break;
                    }
                }
                closedir(d);
            }
        }
        cJSON_AddBoolToObject(st, "has_icons", icons_present);

        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/mqtt-status */
    if (strcmp(clean_path, "/api/mqtt-status") == 0 && strcmp(method, "GET") == 0) {
        char mhost[128] = {0}, mbase[128] = {0};
        int mport = 1883, mconn = 0;
        daemon_get_mqtt_info(mhost, sizeof(mhost), &mport, mbase, sizeof(mbase), &mconn);

        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddBoolToObject(resp, "connected", mconn);
        cJSON_AddStringToObject(resp, "broker", mhost);
        cJSON_AddNumberToObject(resp, "port", mport);
        cJSON_AddStringToObject(resp, "baseTopic", mbase);
        cJSON_AddBoolToObject(resp, "v2", 1);
        /* what a first save stores when it sends no client id: the forms show it */
        char def_cid[64];
        hub_mqtt_default_client_id(def_cid, sizeof(def_cid));
        cJSON_AddStringToObject(resp, "defaultClientId", def_cid);

        cJSON *cfg = config_store_get_mqtt_json();
        if (cfg) {
            /* never send the stored broker password back: the UI only needs to know there is
             * one (an empty field on save keeps it) */
            cJSON *pw = cJSON_GetObjectItemCaseSensitive(cfg, "password");
            int has_pw = cJSON_IsString(pw) && pw->valuestring && pw->valuestring[0];
            cJSON_DeleteItemFromObjectCaseSensitive(cfg, "password");
            cJSON_AddBoolToObject(cfg, "has_password", has_pw);
            /* the id the Hub connects with when the file has none */
            cJSON *cid = cJSON_GetObjectItemCaseSensitive(cfg, "clientId");
            if (!cJSON_IsString(cid) || !cid->valuestring || !cid->valuestring[0]) {
                cJSON_DeleteItemFromObject(cfg, "clientId");
                cJSON_AddStringToObject(cfg, "clientId", HUB_MQTT_LEGACY_CLIENT_ID);
            }
            cJSON_AddItemToObject(resp, "config", cfg);
        }
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/logs */
    if (strcmp(clean_path, "/api/logs") == 0 && strcmp(method, "GET") == 0) {
        const char *src = "daemon";
        char qsrc[16];
        http_query_param(query, "source", qsrc, sizeof(qsrc));
        if (strcmp(qsrc, "btstack") == 0) src = "btstack";
        else if (strcmp(qsrc, "rf") == 0) src = "rf";
        else if (strcmp(qsrc, "system") == 0) src = "system";
        else if (strcmp(qsrc, "network") == 0) src = "network";

        /* init.sh sends the output of hub_daemon and hub_rf to harmony-init.log (hub_btstack keeps
         * its own file), the network scripts write harmony-network.log */
        const char *filepath = "/tmp/harmony-init.log";
        if (strcmp(src, "btstack") == 0) filepath = "/tmp/hub-btstack.log";
        else if (strcmp(src, "network") == 0) filepath = "/tmp/harmony-network.log";

        char log_buf[16384] = {0};
        if (strcmp(src, "system") == 0) {
            FILE *p = popen("dmesg 2>/dev/null | tail -c 6000; logread 2>/dev/null | tail -c 10000", "r");
            if (p) {
                size_t rd = fread(log_buf, 1, sizeof(log_buf) - 1, p);
                log_buf[rd] = '\0';
                pclose(p);
            }
        } else {
            /* The last 12 KB: from <log>.1 (what init.sh kept at the last cut) and the live file */
            size_t used = 0;
            long live_sz = 0;
            FILE *f = fopen(filepath, "r");
            if (f) {
                fseek(f, 0, SEEK_END);
                live_sz = ftell(f);
                fclose(f);
            }
            if (live_sz < 12288) {
                char old_path[64];
                snprintf(old_path, sizeof(old_path), "%s.1", filepath);
                FILE *o = fopen(old_path, "r");
                if (o) {
                    fseek(o, 0, SEEK_END);
                    long osz = ftell(o);
                    long want = 12288 - live_sz;
                    fseek(o, osz > want ? osz - want : 0, SEEK_SET);
                    used = fread(log_buf, 1, (size_t)want, o);
                    fclose(o);
                }
            }
            f = fopen(filepath, "r");
            if (f) {
                fseek(f, 0, SEEK_END);
                long sz = ftell(f);
                long off = (sz > 12288) ? (sz - 12288) : 0;
                fseek(f, off, SEEK_SET);
                used += fread(log_buf + used, 1, sizeof(log_buf) - 1 - used, f);
                fclose(f);
            }
            log_buf[used] = '\0';
        }

        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "source", src);
        cJSON_AddStringToObject(resp, "logs", log_buf);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/system-info */
    if (strcmp(clean_path, "/api/system-info") == 0 && strcmp(method, "GET") == 0) {
        char uptime_str[128] = "Unknown";
        FILE *uf = fopen("/proc/uptime", "r");
        if (uf) {
            double up_sec = 0;
            if (fscanf(uf, "%lf", &up_sec) == 1) {
                long s = (long)up_sec;
                long d = s / 86400;
                long h = (s % 86400) / 3600;
                long m = (s % 3600) / 60;
                snprintf(uptime_str, sizeof(uptime_str), "%ldd %ldh %ldm (%lds)", d, h, m, s);
            }
            fclose(uf);
        }

        char load_str[64] = "N/A";
        FILE *lf = fopen("/proc/loadavg", "r");
        if (lf) {
            if (fgets(load_str, sizeof(load_str), lf)) {
                char *nl = strchr(load_str, '\n'); if (nl) *nl = '\0';
            }
            fclose(lf);
        }

        char kernel_str[256] = "Linux";
        FILE *kf = fopen("/proc/version", "r");
        if (kf) {
            if (fgets(kernel_str, sizeof(kernel_str), kf)) {
                char *nl = strchr(kernel_str, '\n'); if (nl) *nl = '\0';
            }
            fclose(kf);
        }

        long total = 0, free_mem = 0, buffers = 0, cached = 0, swap_total = 0, swap_free = 0;
        FILE *mf = fopen("/proc/meminfo", "r");
        if (mf) {
            char line[128];
            while (fgets(line, sizeof(line), mf)) {
                long val = 0;
                if (sscanf(line, "MemTotal: %ld kB", &val) == 1) total = val;
                else if (sscanf(line, "MemFree: %ld kB", &val) == 1) free_mem = val;
                else if (sscanf(line, "Buffers: %ld kB", &val) == 1) buffers = val;
                else if (sscanf(line, "Cached: %ld kB", &val) == 1) cached = val;
                else if (sscanf(line, "SwapTotal: %ld kB", &val) == 1) swap_total = val;
                else if (sscanf(line, "SwapFree: %ld kB", &val) == 1) swap_free = val;
            }
            fclose(mf);
        }
        long avail = free_mem + buffers + cached;
        char mem_str[256];
        snprintf(mem_str, sizeof(mem_str), "Total: %ld MB, Free: %ld MB (Avail: %ld MB)",
                 total / 1024, free_mem / 1024, avail / 1024);

        char net_details[4096] = "=== Network Interfaces (/proc/net/dev) ===\n";
        FILE *ndf = fopen("/proc/net/dev", "r");
        if (ndf) {
            size_t cur_len = strlen(net_details);
            size_t r = fread(net_details + cur_len, 1, sizeof(net_details) - cur_len - 512, ndf);
            net_details[cur_len + r] = '\0';
            fclose(ndf);
        }
        strncat(net_details, "\n=== Routing Table (/proc/net/route) ===\n", sizeof(net_details) - strlen(net_details) - 1);
        FILE *nrf = fopen("/proc/net/route", "r");
        if (nrf) {
            size_t cur_len = strlen(net_details);
            size_t r = fread(net_details + cur_len, 1, sizeof(net_details) - cur_len - 1, nrf);
            net_details[cur_len + r] = '\0';
            fclose(nrf);
        }

        char fw_str[128];
        hub_info_firmware(fw_str, sizeof(fw_str));

        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        struct hub_settings cs;
        config_store_get_settings(&cs);
        cJSON_AddStringToObject(st, "hub_name", cs.hub_name[0] ? cs.hub_name : "Harmony Hub");
        cJSON_AddStringToObject(st, "uptime", uptime_str);
        cJSON_AddStringToObject(st, "loadavg", load_str);
        cJSON_AddStringToObject(st, "kernel", kernel_str);
        cJSON_AddStringToObject(st, "firmware", fw_str);
        cJSON_AddStringToObject(st, "version", HARMONY_VERSION);
        cJSON_AddStringToObject(st, "commit", HARMONY_COMMIT);
        cJSON_AddStringToObject(st, "platform", PLATFORM_NAME); /* platform.h */
        int cap_ir_tx = 1, cap_ir_rx = 1, cap_rf = 1, cap_bt = 1;
        platform_hw_capabilities(&cap_ir_tx, &cap_ir_rx, &cap_rf, &cap_bt);
        cJSON *caps = cJSON_CreateObject();
        cJSON_AddBoolToObject(caps, "ir_tx", cap_ir_tx);
        cJSON_AddBoolToObject(caps, "ir_rx", cap_ir_rx);
        cJSON_AddBoolToObject(caps, "rf", cap_rf);
        cJSON_AddBoolToObject(caps, "bt", cap_bt);
        cJSON_AddItemToObject(st, "capabilities", caps);
        cJSON_AddStringToObject(st, "build_time", __DATE__ " " __TIME__);
        cJSON_AddStringToObject(st, "memory", mem_str);
        cJSON_AddNumberToObject(st, "mem_total_kb", total);
        cJSON_AddNumberToObject(st, "mem_free_kb", free_mem);
        cJSON_AddNumberToObject(st, "mem_available_kb", avail);
        /* the zram swap of the Linux 6.18 system (build/kernel6/rc.sh): in use = total - free */
        int zram_avail = (swap_total > 0 || access("/sys/block/zram0", F_OK) == 0);
        cJSON_AddBoolToObject(st, "zram_available", zram_avail);
        cJSON_AddNumberToObject(st, "swap_total_kb", swap_total);
        cJSON_AddNumberToObject(st, "swap_free_kb", swap_free);
        if (swap_total > 0) {
            cJSON_AddNumberToObject(st, "swap_used_kb", (swap_total > swap_free) ? (swap_total - swap_free) : 0);
        }
        cJSON_AddNumberToObject(st, "log_level", g_log_level);
        cJSON_AddStringToObject(st, "log_level_name", hub_log_level_name(g_log_level));
        cJSON_AddBoolToObject(st, "debug_logging", g_log_level >= LOG_LVL_DEBUG);
        cJSON_AddStringToObject(st, "network_details", net_details);

        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/disk-space */
    if (strcmp(clean_path, "/api/disk-space") == 0 && strcmp(method, "GET") == 0) {
        uint64_t total_kb = 5120, free_kb = 0;
        get_disk_space_kb(&total_kb, &free_kb);
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON_AddNumberToObject(st, "total_kb", (double)total_kb);
        cJSON_AddNumberToObject(st, "free_kb", (double)free_kb);
        cJSON_AddNumberToObject(st, "used_kb", (double)(total_kb > free_kb ? total_kb - free_kb : 0));
        cJSON_AddNumberToObject(st, "percent_free", total_kb ? (double)(free_kb * 100 / total_kb) : 0);

        uint64_t cache_total_kb = 0, cache_free_kb = 0;
        get_cache_space_kb(&cache_total_kb, &cache_free_kb);
        cJSON_AddNumberToObject(st, "cache_total_kb", (double)cache_total_kb);
        cJSON_AddNumberToObject(st, "cache_free_kb", (double)cache_free_kb);
        cJSON_AddNumberToObject(st, "cache_used_kb", (double)(cache_total_kb > cache_free_kb ? cache_total_kb - cache_free_kb : 0));
        cJSON_AddNumberToObject(st, "cache_percent_free", cache_total_kb ? (double)(cache_free_kb * 100 / cache_total_kb) : 0);
        /* true: /cache is on the data file system, the cache_* figures are 0 (total_kb has it) */
        cJSON_AddBoolToObject(st, "cache_shared", cache_shares_data());

        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/sync or POST /api/reload */
    if ((strcmp(clean_path, "/api/sync") == 0 || strcmp(clean_path, "/api/reload") == 0) && strcmp(method, "POST") == 0) {
        invalidate_device_list_cache();
        config_store_init();
        notify_rf_push_config();
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "message", "Configuration reloaded and synchronized");
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /mqtt or POST /api/mqtt-save */
    if ((strcmp(clean_path, "/mqtt") == 0 || strcmp(clean_path, "/api/mqtt-save") == 0) && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        if (params) {
            cJSON *cfg = config_store_get_mqtt_json();
            int had_cfg = cfg != NULL;
            if (!cfg) cfg = cJSON_CreateObject();

            cJSON *p_en = cJSON_GetObjectItemCaseSensitive(params, "enabled");
            if (p_en) {
                int is_en = (cJSON_IsTrue(p_en) ||
                             (cJSON_IsNumber(p_en) && p_en->valueint > 0) ||
                             (cJSON_IsString(p_en) && (strcmp(p_en->valuestring, "1") == 0 || strcasecmp(p_en->valuestring, "true") == 0)));
                cJSON_DeleteItemFromObject(cfg, "enabled");
                cJSON_AddBoolToObject(cfg, "enabled", is_en);
            } else if (!cJSON_GetObjectItemCaseSensitive(cfg, "enabled")) {
                cJSON_AddBoolToObject(cfg, "enabled", 1);
            }

            cJSON *p_host = cJSON_GetObjectItemCaseSensitive(params, "host");
            if (p_host && cJSON_IsString(p_host) && p_host->valuestring) {
                cJSON_DeleteItemFromObject(cfg, "host");
                cJSON_AddStringToObject(cfg, "host", p_host->valuestring);
            }

            cJSON *p_port = cJSON_GetObjectItemCaseSensitive(params, "port");
            if (p_port) {
                int pnum = cJSON_IsNumber(p_port) ? p_port->valueint : (cJSON_IsString(p_port) ? atoi(p_port->valuestring) : 1883);
                cJSON_DeleteItemFromObject(cfg, "port");
                cJSON_AddNumberToObject(cfg, "port", pnum > 0 ? pnum : 1883);
            }

            cJSON *p_user = cJSON_GetObjectItemCaseSensitive(params, "username");
            if (p_user && cJSON_IsString(p_user)) {
                cJSON_DeleteItemFromObject(cfg, "username");
                cJSON_AddStringToObject(cfg, "username", p_user->valuestring);
                /* No user name, no password: clearing the user name is how stored credentials are
                 * removed (an empty password field keeps the stored one) */
                if (!p_user->valuestring[0]) cJSON_DeleteItemFromObject(cfg, "password");
            }

            /* A typed password replaces the stored one; an empty or missing field keeps it. The old
             * keep_password flag is ignored: ticked by default, it threw a typed password away.
             * A password is stored only with a user name. */
            cJSON *p_pass = cJSON_GetObjectItemCaseSensitive(params, "password");
            cJSON *s_user = cJSON_GetObjectItemCaseSensitive(cfg, "username");
            int has_user = cJSON_IsString(s_user) && s_user->valuestring[0];
            if (has_user && p_pass && cJSON_IsString(p_pass) && p_pass->valuestring[0]) {
                cJSON_DeleteItemFromObject(cfg, "password");
                cJSON_AddStringToObject(cfg, "password", p_pass->valuestring);
            }

            cJSON *p_bt = cJSON_GetObjectItemCaseSensitive(params, "baseTopic");
            if (p_bt && cJSON_IsString(p_bt) && p_bt->valuestring[0]) {
                cJSON_DeleteItemFromObject(cfg, "baseTopic");
                cJSON_AddStringToObject(cfg, "baseTopic", p_bt->valuestring);
            }

            cJSON *p_cid = cJSON_GetObjectItemCaseSensitive(params, "clientId");
            /* an older cached form fills in the id all Hubs once shared: on a first save that one
             * counts as none, so the Hub gets its own below */
            if (!had_cfg && p_cid && cJSON_IsString(p_cid) && strcmp(p_cid->valuestring, HUB_MQTT_SHARED_CLIENT_ID) == 0)
                p_cid = NULL;
            if (p_cid && cJSON_IsString(p_cid) && p_cid->valuestring[0]) {
                cJSON_DeleteItemFromObject(cfg, "clientId");
                cJSON_AddStringToObject(cfg, "clientId", p_cid->valuestring);
            }
            /* Still no client id: a new configuration gets one of this Hub's own (the broker drops
             * a connection when another client connects with the same id, so two Hubs with one
             * shared default take the connection from each other every few seconds). A stored
             * configuration without one keeps the id it connects with, which the discovery ids
             * are built from. */
            cJSON *s_cid = cJSON_GetObjectItemCaseSensitive(cfg, "clientId");
            if (!cJSON_IsString(s_cid) || !s_cid->valuestring || !s_cid->valuestring[0]) {
                char cid[64];
                if (had_cfg) snprintf(cid, sizeof(cid), "%s", HUB_MQTT_LEGACY_CLIENT_ID);
                else hub_mqtt_default_client_id(cid, sizeof(cid));
                cJSON_DeleteItemFromObject(cfg, "clientId");
                cJSON_AddStringToObject(cfg, "clientId", cid);
            }

            cJSON *p_disc = cJSON_GetObjectItemCaseSensitive(params, "discoveryPrefix");
            if (p_disc && cJSON_IsString(p_disc) && p_disc->valuestring[0]) {
                cJSON_DeleteItemFromObject(cfg, "discoveryPrefix");
                cJSON_AddStringToObject(cfg, "discoveryPrefix", p_disc->valuestring);
            }
            cJSON *p_ha = cJSON_GetObjectItemCaseSensitive(params, "haDiscovery");
            if (p_ha) {
                int ha_val = (cJSON_IsTrue(p_ha) || (cJSON_IsNumber(p_ha) && p_ha->valueint > 0) ||
                              (cJSON_IsString(p_ha) && (strcmp(p_ha->valuestring, "1") == 0 || strcasecmp(p_ha->valuestring, "true") == 0)));
                cJSON_DeleteItemFromObject(cfg, "haDiscovery");
                cJSON_AddBoolToObject(cfg, "haDiscovery", ha_val);
            }

            /* Fields of the old MQTT layer that have no v2 equivalent are dropped: device name
             * (the hub name is used), keepalive and the per-remote event topics (button events
             * always go to <base>/remote/<slot>/button) */
            static const char *const k_legacy_keys[] = {
                "name", "deviceName", "keepAlive",
                "btRemoteEvents", "btRemoteTopic", "remoteEvents", "remoteTopic",
                "eliteRemoteEvents", "eliteRemoteTopic", /* names before the elite -> remote rename */
                "slot1RemoteEvents", "slot1RemoteTopic", "slot2RemoteEvents", "slot2RemoteTopic", NULL
            };
            for (int lk = 0; k_legacy_keys[lk]; lk++) cJSON_DeleteItemFromObject(cfg, k_legacy_keys[lk]);
            cJSON_DeleteItemFromObject(cfg, "pollSeconds");
            cJSON_DeleteItemFromObject(cfg, "mqttDevices");
            cJSON_DeleteItemFromObject(cfg, "devices");

            int save_rc = config_store_save_mqtt_json(cfg);
            cJSON_Delete(cfg);
            cJSON_Delete(params);
            if (save_rc != 0) {
                send_json_error(client_fd, 500, "Could not save the MQTT settings (flash full?)");
                close(client_fd);
                return 1;
            }

            daemon_sync_mqtt();

            cJSON *resp = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp, "ok", 1);
            cJSON_AddStringToObject(resp, "message", "MQTT settings saved");
            send_cjson_resp(client_fd, 200, resp);
            cJSON_Delete(resp);
            close(client_fd);
            return 1;
        }
        send_json_error(client_fd, 400, "Invalid parameters");
        close(client_fd);
        return 1;
    }

    /* Route: POST /system or POST /api/system-action */
    if ((strcmp(clean_path, "/system") == 0 || strcmp(clean_path, "/api/system-action") == 0) && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        if (params) {
            cJSON *p_act = cJSON_GetObjectItemCaseSensitive(params, "action");
            if (p_act && cJSON_IsString(p_act) && strcmp(p_act->valuestring, "reboot") == 0) {
                if (ota_update_busy()) {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 409, "Software update in progress. Manual reboot blocked.");
                    close(client_fd);
                    return 1;
                }
                if (ota_kernel_incomplete()) {
                    /* no kernel to boot: the update again (or tools/install_kernel6.py) first */
                    cJSON_Delete(params);
                    send_json_error(client_fd, 409, "The last update could not write the kernel: the Hub would not start. "
                                    "Run the update again first. Reboot blocked.");
                    close(client_fd);
                    return 1;
                }
                cJSON_Delete(params);
                cJSON *resp = cJSON_CreateObject();
                cJSON_AddBoolToObject(resp, "ok", 1);
                cJSON_AddStringToObject(resp, "message", "Rebooting hub now");
                send_cjson_resp(client_fd, 200, resp);
                cJSON_Delete(resp);
                close(client_fd);
#ifndef TEST_HARNESS
                sync();
                system("/data/harmony/bin/safe_reboot.sh 2>/dev/null || (killall -9 hub_rf hub_btstack 2>/dev/null; sync 2>/dev/null; sleep 2; reboot -f) 2>/dev/null &");
#else
                printf("[*] reboot (test build, not run)\n"); /* never reboot the test host */
#endif
                return 1;
            } else if (p_act && cJSON_IsString(p_act) && strcmp(p_act->valuestring, "factory_reset") == 0 &&
                       PLATFORM_OS_MANAGED) {
                /* factory_reset.sh writes the Hub's stock firmware back: not where the OS is someone else's */
                cJSON_Delete(params);
                send_json_error(client_fd, 501, "Not available on this platform: the operating system manages it");
                close(client_fd);
                return 1;
            } else if (p_act && cJSON_IsString(p_act) && strcmp(p_act->valuestring, "factory_reset") == 0) {
                cJSON *p_conf = cJSON_GetObjectItemCaseSensitive(params, "confirm");
                if (p_conf && cJSON_IsString(p_conf) && strcmp(p_conf->valuestring, "RESET") == 0) {
                    cJSON_Delete(params);
                    /* the reset ends in a reboot: with the kernel partition incomplete the Hub would
                     * not start again */
                    if (ota_kernel_incomplete()) {
                        send_json_error(client_fd, 409, "The last update could not write the kernel: the Hub would not start. "
                                        "Run the update again first. Factory reset blocked.");
                        close(client_fd);
                        return 1;
                    }
                    /* The installers do not put the script here: say so instead of answering
                     * "initiated" for a reset that never runs */
                    if (access("/data/harmony/bin/factory_reset.sh", X_OK) != 0) {
                        send_json_error(client_fd, 500, "Factory reset script not installed on this Hub");
                        close(client_fd);
                        return 1;
                    }
                    struct utsname uts;
                    if (uname(&uts) == 0 && atoi(uts.release) >= 5) {
                        send_json_error(client_fd, 409,
                                        "Factory reset from the web UI is not supported on Linux 6.18. "
                                        "Use tools/rollback_kernel6.py over SSH to restore the stock firmware.");
                        close(client_fd);
                        return 1;
                    }
                    cJSON *resp = cJSON_CreateObject();
                    cJSON_AddBoolToObject(resp, "ok", 1);
                    cJSON_AddStringToObject(resp, "message", "Factory reset initiated. Reverting to stock firmware and rebooting.");
                    send_cjson_resp(client_fd, 200, resp);
                    cJSON_Delete(resp);
                    close(client_fd);
                    system("/data/harmony/bin/factory_reset.sh --confirm 2>/dev/null &");
                    return 1;
                } else {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 400, "Confirmation parameter 'RESET' required");
                    close(client_fd);
                    return 1;
                }
            } else if (p_act && cJSON_IsString(p_act) && strcmp(p_act->valuestring, "mqtt_publish") == 0) {
                cJSON *j_top = cJSON_GetObjectItemCaseSensitive(params, "topic");
                cJSON *j_pay = cJSON_GetObjectItemCaseSensitive(params, "payload");
                const char *top = (j_top && cJSON_IsString(j_top)) ? j_top->valuestring : "";
                const char *pay = (j_pay && cJSON_IsString(j_pay)) ? j_pay->valuestring : "";
                if (top[0]) {
                    hub_mqtt_publish_plain(top, pay[0] ? pay : "cmd");
                }
                cJSON_Delete(params);
                cJSON *resp = cJSON_CreateObject();
                cJSON_AddBoolToObject(resp, "ok", 1);
                send_cjson_resp(client_fd, 200, resp);
                cJSON_Delete(resp);
                close(client_fd);
                return 1;
            } else if (p_act && cJSON_IsString(p_act) && strcmp(p_act->valuestring, "auth") == 0) {
                cJSON *j_u = cJSON_GetObjectItemCaseSensitive(params, "authUsername");
                cJSON *j_p = cJSON_GetObjectItemCaseSensitive(params, "authPassword");
                const char *uname = (j_u && cJSON_IsString(j_u)) ? j_u->valuestring : "";
                const char *pass = (j_p && cJSON_IsString(j_p)) ? j_p->valuestring : "";
                if (strlen(pass) > MAX_PASSWORD_BYTES || strchr(pass, '\r') || strchr(pass, '\n')) {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 400, "Username must be 1 to 63 characters (A-Z, a-z, 0-9, _ . @ + -), password at most 128 bytes without line breaks");
                    close(client_fd);
                    return 1;
                }

                struct user_account ulist[MAX_HTTP_USERS];
                int curr_auth_enabled = 0;
                int ucnt = load_user_accounts(ulist, MAX_HTTP_USERS, &curr_auth_enabled);

                /* A request without authEnabled keeps the current state (a password change alone
                 * must not turn authentication off) */
                int new_auth_enabled = curr_auth_enabled;
                cJSON *j_en = cJSON_GetObjectItemCaseSensitive(params, "authEnabled");
                if (j_en) {
                    if (cJSON_IsBool(j_en)) new_auth_enabled = cJSON_IsTrue(j_en) ? 1 : 0;
                    else if (cJSON_IsNumber(j_en)) new_auth_enabled = (j_en->valueint != 0);
                    else if (cJSON_IsString(j_en)) {
                        new_auth_enabled = (strcmp(j_en->valuestring, "1") == 0 ||
                                            strcasecmp(j_en->valuestring, "true") == 0);
                    }
                }

                int admin_idx = -1;
                for (int i = 0; i < ucnt; i++) {
                    if (ulist[i].role == ROLE_ADMIN) {
                        admin_idx = i;
                        break;
                    }
                }

                /* Apply the charset rule only when creating a new admin or renaming the existing one. */
                int renaming_or_new = uname[0] && (admin_idx < 0 || strcmp(uname, ulist[admin_idx].username) != 0);
                if (renaming_or_new && !http_auth_valid_username(uname)) {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 400, "Username must be 1 to 63 characters (A-Z, a-z, 0-9, _ . @ + -), password at most 128 bytes without line breaks");
                    close(client_fd);
                    return 1;
                }

                if (admin_idx >= 0) {
                    int renaming = uname[0] && strcmp(uname, ulist[admin_idx].username) != 0;
                    if (renaming && !pass[0]) {
                        /* the stored digest covers the name: without the password the account
                         * could not log in under either name */
                        cJSON_Delete(params);
                        send_json_error(client_fd, 400, "Give the password to rename the admin account");
                        close(client_fd);
                        return 1;
                    }
                    if (renaming) {
                        /* a name another account has: refused before anything changes (its
                         * tokens would be taken for leftovers below) */
                        for (int i = 0; i < ucnt; i++) {
                            if (i != admin_idx && strcmp(ulist[i].username, uname) == 0) {
                                cJSON_Delete(params);
                                send_json_error(client_fd, 409, "Another account already has this name");
                                close(client_fd);
                                return 1;
                            }
                        }
                        /* tokens left by a deleted account of the new name must not come back */
                        int stale = http_tokens_remove_owner(uname);
                        if (stale < 0) {
                            cJSON_Delete(params);
                            if (stale == HTTP_TOKENS_BUSY) send_json_error(client_fd, 503, "The token list is busy, try again");
                            else send_json_error(client_fd, 500, "Old access tokens of this name could not be removed: " HTTP_TOKENS_UNREADABLE_MSG);
                            close(client_fd);
                            return 1;
                        }
                    }
                    if (renaming || pass[0]) http_auth_drop_user_sessions(ulist[admin_idx].username);
                    if (renaming) {
                        memset(ulist[admin_idx].username, 0, sizeof(ulist[admin_idx].username));
                        strncpy(ulist[admin_idx].username, uname, sizeof(ulist[admin_idx].username) - 1);
                    }
                    if (pass[0]) {
                        ulist[admin_idx].password[0] = '\0';
                        compute_ha1(ulist[admin_idx].username, HARMONY_AUTH_REALM, pass, ulist[admin_idx].ha1);
                    }
                } else if (pass[0] && ucnt < MAX_HTTP_USERS) {
                    const char *new_name = uname[0] ? uname : "admin";
                    for (int i = 0; i < ucnt; i++) {
                        if (strcmp(ulist[i].username, new_name) == 0) {
                            cJSON_Delete(params);
                            send_json_error(client_fd, 409, "Another account already has this name");
                            close(client_fd);
                            return 1;
                        }
                    }
                    int stale = http_tokens_remove_owner(new_name);
                    if (stale < 0) {
                        cJSON_Delete(params);
                        if (stale == HTTP_TOKENS_BUSY) send_json_error(client_fd, 503, "The token list is busy, try again");
                        else send_json_error(client_fd, 500, "Old access tokens of this name could not be removed: " HTTP_TOKENS_UNREADABLE_MSG);
                        close(client_fd);
                        return 1;
                    }
                    admin_idx = ucnt++;
                    memset(&ulist[admin_idx], 0, sizeof(ulist[admin_idx]));
                    strncpy(ulist[admin_idx].username, uname[0] ? uname : "admin", sizeof(ulist[admin_idx].username) - 1);
                    compute_ha1(ulist[admin_idx].username, HARMONY_AUTH_REALM, pass, ulist[admin_idx].ha1);
                    ulist[admin_idx].role = ROLE_ADMIN;
                }

                /* No admin account and no password given: never invent admin/admin (the web UI
                 * used to save the moment the checkbox was ticked, before the form was filled).
                 * Enabling needs an admin account first. */
                if (new_auth_enabled && admin_idx < 0) {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 400, "Set the admin username and password before enabling authentication");
                    close(client_fd);
                    return 1;
                }

                if (!save_user_accounts(ulist, ucnt, new_auth_enabled)) {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 500, "Could not save the user accounts (flash full?)");
                    close(client_fd);
                    return 1;
                }
                if (new_auth_enabled != curr_auth_enabled) http_auth_drop_all_sessions();
                ota_channel_drop_dev_if_auth_off();
                cJSON_Delete(params);

                cJSON *resp = cJSON_CreateObject();
                cJSON_AddBoolToObject(resp, "ok", 1);
                cJSON_AddBoolToObject(resp, "auth_enabled", new_auth_enabled);
                if (admin_idx >= 0) {
                    cJSON_AddStringToObject(resp, "username", ulist[admin_idx].username);
                }
                cJSON_AddStringToObject(resp, "message", "Authentication settings updated");
                if (!curr_auth_enabled && new_auth_enabled) {
                    /* turned on: the accounts and tokens to check, but the admin set here */
                    http_auth_add_switch_check(resp, ulist, ucnt, admin_idx >= 0 ? ulist[admin_idx].username : NULL);
                }
                send_cjson_resp(client_fd, 200, resp);
                cJSON_Delete(resp);
                close(client_fd);
                return 1;
            } else if (p_act && cJSON_IsString(p_act) && (strcmp(p_act->valuestring, "log_level") == 0 || strcmp(p_act->valuestring, "debug_logging") == 0)) {
                /* A level 0..3 or its name; the old debugLogging flag gives 3 or 1; neither: a read */
                int new_lvl = -2;
                cJSON *j_lvl = cJSON_GetObjectItemCaseSensitive(params, "logLevel");
                if (!j_lvl) j_lvl = cJSON_GetObjectItemCaseSensitive(params, "log_level");
                if (j_lvl && !cJSON_IsNull(j_lvl)) {
                    new_lvl = -1;
                    if (cJSON_IsNumber(j_lvl) && j_lvl->valuedouble == (double)j_lvl->valueint) new_lvl = j_lvl->valueint;
                    else if (cJSON_IsString(j_lvl)) new_lvl = hub_log_parse_level(j_lvl->valuestring);
                    if (new_lvl < LOG_LVL_ERROR || new_lvl > LOG_LVL_DEBUG) {
                        cJSON_Delete(params);
                        send_json_error(client_fd, 400, "logLevel must be 0 to 3 or error, default, developer, debug");
                        close(client_fd);
                        return 1;
                    }
                } else {
                    cJSON *j_dbg = cJSON_GetObjectItemCaseSensitive(params, "debugLogging");
                    if (!j_dbg) j_dbg = cJSON_GetObjectItemCaseSensitive(params, "debug_logging");
                    if (j_dbg) {
                        int on = 0;
                        if (cJSON_IsBool(j_dbg)) on = cJSON_IsTrue(j_dbg);
                        else if (cJSON_IsNumber(j_dbg)) on = (j_dbg->valueint != 0);
                        else if (cJSON_IsString(j_dbg) && j_dbg->valuestring) {
                            on = (strcmp(j_dbg->valuestring, "1") == 0 || strcasecmp(j_dbg->valuestring, "true") == 0);
                        }
                        new_lvl = on ? LOG_LVL_DEBUG : LOG_LVL_DEFAULT;
                    }
                }
                int rf_applied = 0;
                if (new_lvl >= LOG_LVL_ERROR) {
                    if (hub_log_save_level(new_lvl) != 0) {
                        cJSON_Delete(params);
                        send_json_error(client_fd, 500, "Could not save the log level (flash full?)");
                        close(client_fd);
                        return 1;
                    }
                    g_log_level = new_lvl;
                    /* hub_rf takes it at once; it reads the saved level when it starts */
                    char rf_path[64];
                    snprintf(rf_path, sizeof(rf_path), "/api/rf/log-level?level=%d", new_lvl);
                    rf_applied = hub_rf_request("POST", rf_path, NULL) == 200;
                }

                cJSON_Delete(params);
                cJSON *resp = cJSON_CreateObject();
                cJSON_AddBoolToObject(resp, "ok", 1);
                if (new_lvl >= LOG_LVL_ERROR) cJSON_AddBoolToObject(resp, "rf_applied", rf_applied);
                cJSON_AddNumberToObject(resp, "log_level", g_log_level);
                cJSON_AddStringToObject(resp, "log_level_name", hub_log_level_name(g_log_level));
                cJSON_AddBoolToObject(resp, "debug_logging", g_log_level >= LOG_LVL_DEBUG);
                send_cjson_resp(client_fd, 200, resp);
                cJSON_Delete(resp);
                close(client_fd);
                return 1;
            }
            cJSON_Delete(params);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/settings */
    if (strcmp(clean_path, "/api/settings") == 0 && strcmp(method, "GET") == 0) {
        struct hub_settings s;
        config_store_get_settings(&s);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "hub_name", s.hub_name[0] ? s.hub_name : "Harmony Hub");
        cJSON_AddBoolToObject(resp, "dry_run", g_dry_run ? 1 : 0);
        cJSON_AddStringToObject(resp, "ntp_server", s.ntp_server);
        cJSON_AddStringToObject(resp, "timezone", s.timezone[0] ? s.timezone : "UTC");
        cJSON_AddStringToObject(resp, "led_mode", s.led_mode[0] ? s.led_mode : HUB_LED_DEFAULT_MODE);
        cJSON_AddBoolToObject(resp, "led_ack", s.led_ack ? 1 : 0);
        icon_archive_fields(resp);
        cJSON_AddBoolToObject(resp, "led_night_enabled", s.led_night_enabled ? 1 : 0);
        cJSON_AddStringToObject(resp, "led_night_start", s.led_night_start);
        cJSON_AddStringToObject(resp, "led_night_end", s.led_night_end);
        cJSON_AddBoolToObject(resp, "led_night_now", hub_led_night_now() ? 1 : 0);
        cJSON_AddBoolToObject(resp, "mdns_enabled", s.mdns_enabled ? 1 : 0);
        cJSON_AddBoolToObject(resp, "legacy_enabled", s.legacy_enabled ? 1 : 0);
        cJSON_AddStringToObject(resp, "update_repo", s.update_repo);
        cJSON_AddStringToObject(resp, "update_repo_default", HARMONY_OTA_DEFAULT_URL);
        cJSON_AddBoolToObject(resp, "auto_update_check", s.auto_update_check ? 1 : 0);
        cJSON_AddNumberToObject(resp, "custom_icon_max_bytes",
                                s.custom_icon_max_bytes > 0 ? s.custom_icon_max_bytes : 16384);
        cJSON_AddNumberToObject(resp, "custom_icon_max_count",
                                s.custom_icon_max_count > 0 ? s.custom_icon_max_count : 128);
        cJSON_AddNumberToObject(resp, "custom_icon_max_total_bytes",
                                s.custom_icon_max_total_bytes > 0 ? s.custom_icon_max_total_bytes : 512 * 1024);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/settings */
    if (strcmp(clean_path, "/api/settings") == 0 && strcmp(method, "POST") == 0) {
        cJSON *p = parse_request_params(body);
        struct hub_settings s;
        config_store_settings_lock();
        config_store_get_settings(&s);
        if (p) {
            cJSON *item = cJSON_GetObjectItemCaseSensitive(p, "dry_run");
            if (item) {
                if (cJSON_IsBool(item)) g_dry_run = cJSON_IsTrue(item) ? 1 : 0;
                else if (cJSON_IsNumber(item)) g_dry_run = (int)item->valuedouble ? 1 : 0;
                s.dry_run = 0;
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "hub_name");
            if (item && cJSON_IsString(item) && item->valuestring && item->valuestring[0]) {
                utf8_copy(s.hub_name, sizeof(s.hub_name), item->valuestring);
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "ntp_server");
            if (item && cJSON_IsString(item) && item->valuestring) {
                strncpy(s.ntp_server, item->valuestring, sizeof(s.ntp_server) - 1);
                s.ntp_server[sizeof(s.ntp_server) - 1] = '\0';
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "timezone");
            if (item && cJSON_IsString(item) && item->valuestring && !timezone_is_known(item->valuestring)) {
                /* it used to be stored and silently run as Central European time */
                config_store_settings_unlock();
                cJSON_Delete(p);
                send_json_error(client_fd, 400, "Unknown timezone: use a name from the list or a POSIX TZ string");
                close(client_fd);
                return 1;
            }
            if (item && cJSON_IsString(item) && item->valuestring) {
                strncpy(s.timezone, item->valuestring, sizeof(s.timezone) - 1);
                s.timezone[sizeof(s.timezone) - 1] = '\0';
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "led_mode");
            if (item && cJSON_IsString(item) && item->valuestring) {
                strncpy(s.led_mode, item->valuestring, sizeof(s.led_mode) - 1);
                s.led_mode[sizeof(s.led_mode) - 1] = '\0';
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "led_ack");
            if (item) {
                if (cJSON_IsBool(item)) s.led_ack = cJSON_IsTrue(item) ? 1 : 0;
                else if (cJSON_IsNumber(item)) s.led_ack = item->valueint ? 1 : 0;
            }
            /* not in settings.json: a mark build/deploy_hub.py --icon-archive sets too */
            item = cJSON_GetObjectItemCaseSensitive(p, "icon_archive_keep");
            if (cJSON_IsBool(item)) {
                if (cJSON_IsTrue(item)) {
                    if (atomic_file_write_str(ICON_TRIM_KEEP_FILE, "1\n") != 0) {
                        config_store_settings_unlock();
                        cJSON_Delete(p);
                        send_json_error(client_fd, 500, "Could not save the settings (flash full?)");
                        close(client_fd);
                        return 1;
                    }
                } else if (access(ICON_TRIM_KEEP_FILE, F_OK) == 0) {
                    unlink(ICON_TRIM_KEEP_FILE);
                    icon_trim_start(0); /* the icons in use stay, the archive goes */
                }
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "led_night_enabled");
            if (item) {
                if (cJSON_IsBool(item)) s.led_night_enabled = cJSON_IsTrue(item) ? 1 : 0;
                else if (cJSON_IsNumber(item)) s.led_night_enabled = item->valueint ? 1 : 0;
            }
            static const char *const night_keys[] = { "led_night_start", "led_night_end" };
            for (int k = 0; k < 2; k++) {
                item = cJSON_GetObjectItemCaseSensitive(p, night_keys[k]);
                if (!item) continue;
                if (!cJSON_IsString(item) || hub_led_hhmm(item->valuestring) < 0) {
                    config_store_settings_unlock();
                    cJSON_Delete(p);
                    send_json_error(client_fd, 400, "led_night_start and led_night_end are times as HH:MM");
                    close(client_fd);
                    return 1;
                }
                snprintf(k ? s.led_night_end : s.led_night_start, sizeof(s.led_night_start), "%s", item->valuestring);
            }
            if (s.led_night_enabled && strcmp(s.led_night_start, s.led_night_end) == 0) {
                config_store_settings_unlock();
                cJSON_Delete(p);
                send_json_error(client_fd, 400, "the night starts and ends at the same time");
                close(client_fd);
                return 1;
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "mdns_enabled");
            if (item) {
                if (cJSON_IsBool(item)) s.mdns_enabled = cJSON_IsTrue(item) ? 1 : 0;
                else if (cJSON_IsNumber(item)) s.mdns_enabled = item->valueint ? 1 : 0;
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "legacy_enabled");
            if (item) {
                if (cJSON_IsBool(item)) s.legacy_enabled = cJSON_IsTrue(item) ? 1 : 0;
                else if (cJSON_IsNumber(item)) s.legacy_enabled = item->valueint ? 1 : 0;
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "auto_update_check");
            if (item) {
                if (cJSON_IsBool(item)) s.auto_update_check = cJSON_IsTrue(item) ? 1 : 0;
                else if (cJSON_IsNumber(item)) s.auto_update_check = item->valueint ? 1 : 0;
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "update_repo");
            if (item && cJSON_IsString(item) && item->valuestring) {
                /* empty: back to the default source */
                char repo[sizeof(s.update_repo)];
                snprintf(repo, sizeof(repo), "%s", item->valuestring);
                /* stored without a trailing slash or /bin/mips, as every consumer expects */
                ota_source_normalize(repo);
                if (item->valuestring[0] && (!ota_source_url_ok(item->valuestring) || !ota_source_url_ok(repo))) {
                    config_store_settings_unlock();
                    cJSON_Delete(p);
                    send_json_error(client_fd, 400, "Update source must be an http(s):// URL with a host, without spaces or quotes");
                    close(client_fd);
                    return 1;
                }
                snprintf(s.update_repo, sizeof(s.update_repo), "%s", repo);
            }
            struct stat usb_sb;
            int usb_active = stat("/cache/kernel6/usb-storage", &usb_sb) == 0 && usb_sb.st_size > 0;
            item = cJSON_GetObjectItemCaseSensitive(p, "custom_icon_max_bytes");
            if (item && cJSON_IsNumber(item)) {
                int v = (int)item->valuedouble;
                if (v <= 0) s.custom_icon_max_bytes = 0;
                else if (v < 4096) s.custom_icon_max_bytes = 4096;
                else if (v > 262144) s.custom_icon_max_bytes = 262144;
                else s.custom_icon_max_bytes = v;
                if (!usb_active && s.custom_icon_max_bytes > 16384) {
                    config_store_settings_unlock();
                    cJSON_Delete(p);
                    send_json_error(client_fd, 400, "Custom icon limits above flash defaults require USB storage");
                    close(client_fd);
                    return 1;
                }
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "custom_icon_max_count");
            if (item && cJSON_IsNumber(item)) {
                int v = (int)item->valuedouble;
                if (v <= 0) s.custom_icon_max_count = 0;
                else if (v < 16) s.custom_icon_max_count = 16;
                else if (v > 2048) s.custom_icon_max_count = 2048;
                else s.custom_icon_max_count = v;
                if (!usb_active && s.custom_icon_max_count > 128) {
                    config_store_settings_unlock();
                    cJSON_Delete(p);
                    send_json_error(client_fd, 400, "Custom icon limits above flash defaults require USB storage");
                    close(client_fd);
                    return 1;
                }
            }
            item = cJSON_GetObjectItemCaseSensitive(p, "custom_icon_max_total_bytes");
            if (item && cJSON_IsNumber(item)) {
                int v = (int)item->valuedouble;
                if (v <= 0) s.custom_icon_max_total_bytes = 0;
                else if (v < 128 * 1024) s.custom_icon_max_total_bytes = 128 * 1024;
                else if (v > 64 * 1024 * 1024) s.custom_icon_max_total_bytes = 64 * 1024 * 1024;
                else s.custom_icon_max_total_bytes = v;
                if (!usb_active && s.custom_icon_max_total_bytes > 512 * 1024) {
                    config_store_settings_unlock();
                    cJSON_Delete(p);
                    send_json_error(client_fd, 400, "Custom icon limits above flash defaults require USB storage");
                    close(client_fd);
                    return 1;
                }
            }
            int save_rc = config_store_save_settings(&s);
            cJSON_Delete(p);
            if (save_rc != 0) {
                config_store_settings_unlock();
                send_json_error(client_fd, 500, "Could not save the settings (flash full?)");
                close(client_fd);
                return 1;
            }
            apply_hub_settings(&s);
        }
        config_store_settings_unlock();
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "hub_name", s.hub_name[0] ? s.hub_name : "Harmony Hub");
        cJSON_AddBoolToObject(resp, "dry_run", g_dry_run ? 1 : 0);
        cJSON_AddStringToObject(resp, "ntp_server", s.ntp_server);
        cJSON_AddStringToObject(resp, "timezone", s.timezone[0] ? s.timezone : "UTC");
        cJSON_AddStringToObject(resp, "led_mode", s.led_mode[0] ? s.led_mode : HUB_LED_DEFAULT_MODE);
        cJSON_AddBoolToObject(resp, "led_ack", s.led_ack ? 1 : 0);
        icon_archive_fields(resp);
        cJSON_AddBoolToObject(resp, "led_night_enabled", s.led_night_enabled ? 1 : 0);
        cJSON_AddStringToObject(resp, "led_night_start", s.led_night_start);
        cJSON_AddStringToObject(resp, "led_night_end", s.led_night_end);
        cJSON_AddBoolToObject(resp, "led_night_now", hub_led_night_now() ? 1 : 0);
        cJSON_AddBoolToObject(resp, "mdns_enabled", s.mdns_enabled ? 1 : 0);
        cJSON_AddBoolToObject(resp, "legacy_enabled", s.legacy_enabled ? 1 : 0);
        cJSON_AddStringToObject(resp, "update_repo", s.update_repo);
        cJSON_AddStringToObject(resp, "update_repo_default", HARMONY_OTA_DEFAULT_URL);
        cJSON_AddBoolToObject(resp, "auto_update_check", s.auto_update_check ? 1 : 0);
        cJSON_AddNumberToObject(resp, "custom_icon_max_bytes",
                                s.custom_icon_max_bytes > 0 ? s.custom_icon_max_bytes : 16384);
        cJSON_AddNumberToObject(resp, "custom_icon_max_count",
                                s.custom_icon_max_count > 0 ? s.custom_icon_max_count : 128);
        cJSON_AddNumberToObject(resp, "custom_icon_max_total_bytes",
                                s.custom_icon_max_total_bytes > 0 ? s.custom_icon_max_total_bytes : 512 * 1024);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: GET / or GET /health */
    if (strcmp(clean_path, "/") == 0 || strcmp(clean_path, "/health") == 0) {
        cJSON *hj = cJSON_CreateObject();
        cJSON_AddStringToObject(hj, "status", "ok");
        cJSON_AddStringToObject(hj, "service", "hub_daemon");
        cJSON_AddStringToObject(hj, "version", HARMONY_VERSION);
        cJSON_AddStringToObject(hj, "min_app_version", "1.3.0");
        send_cjson_resp(client_fd, 200, hj);
        cJSON_Delete(hj);
        close(client_fd);
        return 1;
    }

    return 0;
}
