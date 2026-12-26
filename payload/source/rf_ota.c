#define _GNU_SOURCE
#include "rf_ota.h"
#include "rf_spi.h"
#include "rf_pairing.h"
#include "hub_led.h"
#include "sha256.h"
#include "ota_verify.h"
#include "cJSON.h"
#include "ota_source.h"
#include "ota_channel.h"
#include "rf_blob.h"
#include "rf_plugin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>

/* Windowed transfer (remotes that put RF_OTA_WINDOWED in their OTA_START ACK): the Hub puts the
 * CC2544 in RF_PM_TRANSFER as Logitech's firmware does for its HOT transfers (the remote's radio
 * then fetches the queued frames by itself), streams RF_OTA_DATA frames (26 data bytes each)
 * without waiting, asks for an ACK every OTA_WIN_ACK_EVERY chunks, and the ACKs carry the
 * remote's contiguous chunk count. It stays at most OTA_WIN_IN_FLIGHT chunks ahead of that count
 * and resends from it when it stops advancing for OTA_WIN_REWIND_MS (go-back-N). The Hub's
 * CC2544 queues 8 frames: more than about one frame per 2 ms overflows it and frames are lost.
 * At 2 ms the losses still come in bursts on a Harmony Elite (Linux 6.18 image, 51,970 chunks):
 * about 780 rewinds, 111 chunks/s, 429 s. 3 ms was the fastest pace measured: no rewind,
 * 263 chunks/s, 198 s (3.5 ms: 232 chunks/s, 4 ms: 206).
 *
 * That fixed pace is now only the fallback. The radio reports each frame the remote took (0x42), so
 * the sender keeps at most OTA_WIN_RADIO_QUEUE frames in its queue of 8 and goes as fast as the
 * remote fetches them. A radio that reports nothing within OTA_WIN_REPORT_MS gets the fixed pace;
 * one that did report before had a remote out of reach, and the sender starts counting again. */
#define OTA_WIN_ACK_EVERY   16
#define OTA_WIN_GAP_US      3000
#define OTA_WIN_IN_FLIGHT   64
#define OTA_WIN_RADIO_QUEUE 6
#define OTA_WIN_REPORT_MS   100
#define OTA_WIN_REWIND_MS   300
#define OTA_WIN_STALL_MS    20000
/* OTA_END: sent this many times, each waiting this long for the ACK */
#define OTA_END_ATTEMPTS    3
#define OTA_END_WAIT_MS     6000

static volatile uint32_t s_win_contig;
static volatile uint8_t s_win_slot; /* slot of the windowed transfer in progress, 0 = none */

void ota_note_chunk_ack(uint8_t slot, const uint8_t *payload) {
    if (!payload || payload[4] != RF_OTA_WINDOWED) return;
    if (!s_win_slot || (slot & 0x0F) != s_win_slot) return; /* another remote's ACK */
    uint32_t c = rf_get_contig(payload);
    if (c > s_win_contig) s_win_contig = c; /* ACKs can arrive out of order */
}

/* The windowed sender, shared by the OTA and the remote plugin blobs (rf_plugin.c). Returns true
 * when the remote has every chunk; otherwise err says why (the transfer can resume). progress
 * gets the remote's contiguous chunk count; label names the transfer in the log. */
bool rf_send_windowed(FILE *f, uint8_t target_slot, uint32_t start, uint32_t tot_chunks, uint32_t tot_bytes,
                      void (*progress)(uint32_t contig, uint32_t tot_chunks, uint32_t tot_bytes),
                      const char *label, char *err, size_t err_sz) {
    s_win_contig = start;
    s_win_slot = target_slot & 0x0F;
    uint32_t next = start, last_contig = start, last_logged = start;
    /* last_progress moves only when the remote's count grows (stall abort); last_rewind paces
     * the resends, which must not count as progress or a remote that is gone is retried forever */
    uint64_t last_progress = get_monotonic_ms(), last_rewind = last_progress, t0 = last_progress;
    unsigned rewinds = 0;
    /* frames in the radio's queue: reports0 = its count of reports at the start */
    uint32_t reports0, reports, last_reports;
    bool fixed_pace = false;
    rf_radio_queue_reset(target_slot);
    rf_radio_queued(target_slot, &reports0);
    last_reports = reports0;
    uint64_t last_report = t0;

    while (g_running) {
        uint32_t contig = s_win_contig;
        uint64_t now = get_monotonic_ms();
        if (contig >= tot_chunks) break;
        if (contig > last_contig) {
            last_contig = contig;
            last_progress = now;
        }
        if (now - last_progress > OTA_WIN_STALL_MS) {
            snprintf(err, err_sz, "Chunk %u: no progress for %d s (can resume)", contig, OTA_WIN_STALL_MS / 1000);
            s_win_slot = 0;
            return false;
        }
        if (now - last_progress > OTA_WIN_REWIND_MS && now - last_rewind > OTA_WIN_REWIND_MS && next > contig) {
            next = contig; /* go back to the first chunk the remote is missing */
            rewinds++;
            last_rewind = now; /* give the resend a full period */
        }
        if (next < contig) next = contig;
        if (progress) progress(contig, tot_chunks, tot_bytes);
        if (contig / 1000 != last_logged / 1000) {
            last_logged = contig;
            printf("[*] Hub RF %s to Slot %d: %u%% (%u/%u chunks, windowed)\n", label, target_slot,
                   (uint32_t)((contig * 100ULL) / tot_chunks), contig, tot_chunks);
        }

        unsigned queued = rf_radio_queued(target_slot, &reports);
        if (reports != last_reports || queued == 0) {
            if (reports != last_reports && fixed_pace) {
                fixed_pace = false; /* only a slow start: the reports pace it again */
                printf("[*] Hub RF %s: the radio reports deliveries again, paced by them\n", label);
            }
            last_reports = reports;
            last_report = now;
        } else if (now - last_report > OTA_WIN_REPORT_MS) {
            if (reports == reports0 && !fixed_pace) {
                fixed_pace = true;
                printf("[*] Hub RF %s: the radio reports no deliveries, fixed pace\n", label);
            }
            rf_radio_queue_reset(target_slot);
            last_report = now;
            queued = 0;
        }

        if (next < tot_chunks && next - contig < OTA_WIN_IN_FLIGHT && (fixed_pace || queued < OTA_WIN_RADIO_QUEUE)) {
            uint8_t chunk_data[RF_OTA_DATA_BYTES];
            fseek(f, (long)next * RF_OTA_DATA_BYTES, SEEK_SET);
            size_t rd = fread(chunk_data, 1, sizeof(chunk_data), f);
            if (rd == 0) {
                s_win_slot = 0;
                snprintf(err, err_sz, "%s image read error", label);
                return false;
            }
            bool want_ack = (next + 1 == tot_chunks) || (next % OTA_WIN_ACK_EVERY == 0);
            rf_send_ota_data(target_slot, next, want_ack, chunk_data, rd);
            next++;
            if (fixed_pace) usleep(OTA_WIN_GAP_US);
        } else {
            usleep(fixed_pace ? 1000 : 300); /* window or queue full, or everything sent: wait for reports and ACKs */
        }
    }
    s_win_slot = 0;
    if (!g_running) {
        snprintf(err, err_sz, "hub_rf is stopping");
        return false;
    }
    uint64_t el = get_monotonic_ms() - t0;
    printf("[+] Hub RF %s to Slot %d: all %u chunks received by the remote in %llu s (windowed, %u resends from a gap)\n",
           label, target_slot, tot_chunks, (unsigned long long)(el / 1000), rewinds);
    return true;
}

static void ota_win_progress(uint32_t contig, uint32_t tot_chunks, uint32_t tot_bytes) {
    (void)tot_chunks;
    uint64_t done = (uint64_t)contig * RF_OTA_DATA_BYTES;
    ota_set_progress(done > tot_bytes ? tot_bytes : (uint32_t)done, (uint16_t)contig);
}

/* Returns true when the remote has every chunk; otherwise the status is set (resumable) */
static bool ota_send_windowed(FILE *f, uint8_t target_slot, uint32_t start, uint32_t tot_chunks, uint32_t tot_bytes) {
    char err[128];
    if (rf_send_windowed(f, target_slot, start, tot_chunks, tot_bytes, ota_win_progress, "OTA", err, sizeof(err)))
        return true;
    if (g_running) ota_set_status(-1, false, err);
    return false;
}

/* rf_blob.c's; this default for the tests that link rf_ota.c without it: no blob ever runs */
__attribute__((weak)) bool rf_blob_busy(void) {
    return false;
}
__attribute__((weak)) rf_blob_result_t rf_blob_send(FILE *f, uint32_t size, uint8_t slot, uint8_t kind, uint8_t fmt,
                                                    void (*progress)(uint32_t sent, uint32_t total), const char *label,
                                                    uint8_t *status, uint8_t *detail, char *err, size_t err_sz) {
    (void)f; (void)size; (void)slot; (void)kind; (void)fmt; (void)progress; (void)label; (void)status; (void)detail;
    snprintf(err, err_sz, "no blob sender");
    return RF_BLOB_LOCAL;
}

bool is_ota_busy(void) {
    pthread_mutex_lock(&g_ota_lock);
    bool busy = g_rf_ota.in_progress;
    pthread_mutex_unlock(&g_ota_lock);
    return busy;
}

void ota_set_progress(uint32_t sent_bytes, uint16_t sent_chunks) {
    pthread_mutex_lock(&g_ota_lock);
    g_rf_ota.sent_bytes = sent_bytes;
    g_rf_ota.sent_chunks = sent_chunks;
    pthread_mutex_unlock(&g_ota_lock);
}

void ota_set_status(int status, bool in_prog, const char *err) {
    pthread_mutex_lock(&g_ota_lock);
    g_rf_ota.status_code = status;
    g_rf_ota.in_progress = in_prog;
    if (err) {
        snprintf(g_rf_ota.error_msg, sizeof(g_rf_ota.error_msg), "%s", err);
    } else {
        g_rf_ota.error_msg[0] = '\0';
    }
    pthread_mutex_unlock(&g_ota_lock);
    if (in_prog) hub_led_show(HUB_LED_ALT_SLOW);
    else if (status < 0) hub_led_show_failure();
    else hub_led_restore();
    if (!in_prog) {
        rf_set_power_mode(RF_PM_ACTIVE);
        if (status == 2) {
            printf("[+] Hub RF OTA finished: SUCCESS\n");
        } else if (status < 0) {
            printf("[-] Hub RF OTA finished: FAILED (%s)\n", err ? err : "unknown error");
        }
    }
}

/* The update source goes into a shell command between single quotes: only the characters the
 * update API accepts for it (letters, digits and - _ . / : @ ~) */
static bool ota_repo_chars_ok(const char *s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (!isalnum(c) && !strchr("-_./:@~", c)) return false;
    }
    return true;
}

#ifndef OTA_SETTINGS_FILE
#define OTA_SETTINGS_FILE "/data/harmony/config/settings.json"
#endif

/* The update_repo setting in settings.json; empty when unset or not usable */
static void ota_repo_from_settings(char *out_repo, size_t out_sz) {
    out_repo[0] = '\0';
    FILE *f = fopen(OTA_SETTINGS_FILE, "r");
    if (!f) return;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    cJSON *root = cJSON_Parse(buf);
    if (!root) return;
    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "update_repo");
    if (cJSON_IsString(item) && ota_source_url_ok(item->valuestring) && strlen(item->valuestring) < out_sz) {
        snprintf(out_repo, out_sz, "%s", item->valuestring);
        /* as config_store does at load: a settings.json from a backup is not normalised */
        ota_source_normalize(out_repo);
        if (!ota_source_url_ok(out_repo)) out_repo[0] = '\0';
    }
    cJSON_Delete(root);
}

/* A development channel (ota_channel.h): always the build's folder on the official development
 * branch (the setting and the last check do not count). Otherwise the update_repo setting, else
 * the source of the last update check (not one in the development branch: left from a
 * development channel), else the default. */
void get_ota_repo_source(char *out_repo, size_t out_sz) {
    ota_channel_t ch;
    ota_channel_read(&ch);
    if (ota_channel_is_dev(&ch) && ota_dev_keys_built_in() > 0) {
        ota_channel_dev_url(&ch, out_repo, out_sz);
        if (out_repo[0]) return;
    }
    ota_repo_from_settings(out_repo, out_sz);
    if (out_repo[0]) return;
    FILE *f = fopen("/data/harmony/update_state.conf", "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "source=", 7) == 0) {
                char *src = line + 7;
                char *nl = strchr(src, '\r'); if (nl) *nl = '\0';
                nl = strchr(src, '\n'); if (nl) *nl = '\0';
                /* a value that does not fit or has other characters is not used: a cut URL
                 * is a wrong one */
                if (strncmp(src, HARMONY_OTA_DEV_URL, strlen(HARMONY_OTA_DEV_URL)) == 0) {
                    printf("[*] RF OTA: update source of a development channel, not followed on this channel\n");
                } else if (*src && strlen(src) < out_sz && ota_repo_chars_ok(src)) {
                    snprintf(out_repo, out_sz, "%s", src);
                } else if (*src) {
                    printf("[-] RF OTA: update source in update_state.conf not usable, using the default\n");
                }
                break;
            }
        }
        fclose(f);
    }
    if (!out_repo[0]) {
        snprintf(out_repo, out_sz, "%s", HARMONY_OTA_DEFAULT_URL);
    }
}

static void get_hub_version(char *out_ver, size_t sz) {
    out_ver[0] = '\0';
    const char *vdir = g_rf_version_dir ? g_rf_version_dir : "/data/harmony";
    char p[256];
    snprintf(p, sizeof(p), "%s/remote_ui.version", vdir);
    FILE *f = fopen(p, "r");
    if (!f) {
        snprintf(p, sizeof(p), "%s/VERSION", vdir);
        f = fopen(p, "r");
    }
    if (f) {
        if (fgets(out_ver, sz, f)) {
            char *nl = strchr(out_ver, '\r'); if (nl) *nl = '\0';
            nl = strchr(out_ver, '\n'); if (nl) *nl = '\0';
            while (out_ver[0] == 'v' || out_ver[0] == 'V') memmove(out_ver, out_ver + 1, strlen(out_ver));
        }
        fclose(f);
    }
    if (!out_ver[0]) {
        strncpy(out_ver, "2.0.0", sz - 1);
    }
}

bool rf_ota_verify_manifest(const uint8_t *digest, char *err_buf, size_t err_sz) {
    return rf_ota_verify_manifest_for(RF_OTA_STATIC_IMAGE, digest, err_buf, err_sz);
}

bool rf_ota_verify_manifest_for(const char *name, const uint8_t *digest, char *err_buf, size_t err_sz) {
    const char *manifest_path = "/tmp/remote_manifest.json";
    const char *sig_path = "/tmp/remote_manifest.json.sig";
    if (err_buf && err_sz > 0) {
        snprintf(err_buf, err_sz, "Remote OTA manifest missing or invalid");
    }

    if (access(manifest_path, R_OK) != 0) {
        unlink(sig_path);
        return false;
    }

    /* The manifest must carry a valid release signature (ota_verify.c): the download server
     * and TLS are not relied on, so an unsigned or altered manifest is refused. */
    char sig_err[160];
    char *mbuf = ota_load_signed_manifest(manifest_path, sig_path, sig_err, sizeof(sig_err));
    unlink(sig_path);
    if (!mbuf) {
        printf("[-] Remote OTA manifest refused: %s\n", sig_err);
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "Remote OTA manifest not signed by a release key");
        }
        unlink(manifest_path);
        return false;
    }

    cJSON *mroot = cJSON_Parse(mbuf);
    free(mbuf);
    if (!mroot) {
        unlink(manifest_path);
        return false;
    }

    /* ota_manifest_accept also takes a Hub package of the platform this firmware crosses to
     * (HARMONY_OTA_CROSS_PLATFORM, with its system images): its remote image is built for that
     * platform too, and the remotes of this Hub run this one's. Absent: a release before the field. */
    const cJSON *j_pf = cJSON_GetObjectItemCaseSensitive(mroot, "platform");
    if (j_pf && !(cJSON_IsString(j_pf) && strcmp(j_pf->valuestring, HARMONY_OTA_PLATFORM) == 0)) {
        printf("[-] Remote OTA manifest refused: its remote image is for another platform than %s\n", HARMONY_OTA_PLATFORM);
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz, "Remote OTA image is for another platform than this Hub");
        }
        cJSON_Delete(mroot);
        unlink(manifest_path);
        return false;
    }

    bool ok = false;
    cJSON *j_ver = cJSON_GetObjectItemCaseSensitive(mroot, "version");
    if (j_ver && cJSON_IsString(j_ver) && j_ver->valuestring) {
        const char *mver = j_ver->valuestring;
        while (*mver == 'v' || *mver == 'V') mver++;
        char hub_ver[64];
        get_hub_version(hub_ver, sizeof(hub_ver));
        if (strcmp(mver, hub_ver) != 0) {
            printf("[-] Remote OTA version mismatch: manifest %s vs Hub %s\n", mver, hub_ver);
            if (err_buf && err_sz > 0) {
                snprintf(err_buf, err_sz, "Remote OTA version mismatch against Hub");
            }
            cJSON_Delete(mroot);
            unlink(manifest_path);
            return false;
        }

        cJSON *files = cJSON_GetObjectItemCaseSensitive(mroot, "files");
        if (files && cJSON_IsObject(files)) {
            char key[96];
            snprintf(key, sizeof(key), "bin/arm/%s", name);
            cJSON *file_obj = cJSON_GetObjectItemCaseSensitive(files, key);
            if (file_obj && cJSON_IsObject(file_obj)) {
                cJSON *j_sha = cJSON_GetObjectItemCaseSensitive(file_obj, "sha256");
                if (j_sha && cJSON_IsString(j_sha) && j_sha->valuestring) {
                    char computed_sha_hex[65];
                    for (int i = 0; i < 32; i++) {
                        snprintf(computed_sha_hex + (i * 2), 3, "%02x", digest[i]);
                    }
                    if (strcasecmp(j_sha->valuestring, computed_sha_hex) != 0) {
                        printf("[-] Remote OTA SHA-256 mismatch: manifest %s vs file %s\n",
                               j_sha->valuestring, computed_sha_hex);
                        if (err_buf && err_sz > 0) {
                            snprintf(err_buf, err_sz, "Remote OTA SHA-256 checksum mismatch");
                        }
                    } else {
                        ok = true;
                    }
                }
            }
        }
    }

    cJSON_Delete(mroot);
    unlink(manifest_path);
    return ok;
}

/* The channel the Hub follows now: a development channel of a firmware without a development key
 * is the stable channel (as update.sh and get_ota_repo_source() follow it) */
static void rf_ota_effective_channel(ota_channel_t *ch) {
    ota_channel_read(ch);
    if (ota_channel_is_dev(ch) && ota_dev_keys_built_in() <= 0) ota_channel_set_stable(ch);
}

static bool rf_ota_file_sha256(const char *path, uint8_t digest[32]) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    sha256_ctx_t c;
    sha256_init(&c);
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) sha256_update(&c, buf, n);
    fclose(f);
    sha256_final(digest, &c);
    return true;
}

static void rf_ota_sha_hex(const uint8_t digest[32], char out[65]) {
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", digest[i]);
}

/* The record of a retained image: "<channel value>\n<sha256 of the image>\n", written when the
 * image was checked against a signed manifest for that channel. Tied to the image by its hash: a
 * record left behind by an image that is gone never counts for another one. Written only when it
 * changes (tmpfs, but the same rule as the flash files). */
void rf_ota_record_image_channel(const char *record_path, const uint8_t digest[32]) {
    ota_channel_t ch;
    rf_ota_effective_channel(&ch);
    char hex[65], want[OTA_BRANCH_MAX + 96], cur[sizeof(want)] = "";
    rf_ota_sha_hex(digest, hex);
    snprintf(want, sizeof(want), "%s\n%s\n", ch.value, hex);
    FILE *f = fopen(record_path, "r");
    if (f) {
        size_t n = fread(cur, 1, sizeof(cur) - 1, f);
        cur[n] = '\0';
        fclose(f);
        if (strcmp(cur, want) == 0) return;
    }
    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.tmp", record_path);
    f = fopen(tmp, "w");
    if (!f) return;
    int ok = fputs(want, f) >= 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, record_path) != 0) unlink(tmp);
}

/* Whether an image kept in /tmp (a transfer that can be resumed) may still be sent on the
 * channel the Hub follows now. Such an image is sent without a manifest check (the check ran
 * when it was downloaded), so one checked for another channel, a development build after the
 * channel went back to stable or authentication was turned off, must be fetched and checked
 * again. An image with no record of its own (staged by hand, deploy_hub.py --stage-remote-ota)
 * is sent as before on stable and beta, never on a development channel. why: the reason when
 * it is not usable. */
bool rf_ota_retained_image_usable(const char *image_path, const char *record_path, char *why, size_t why_sz) {
    uint8_t digest[32];
    if (!rf_ota_file_sha256(image_path, digest)) return true; /* nothing retained */
    ota_channel_t cur;
    rf_ota_effective_channel(&cur);
    char rec[OTA_BRANCH_MAX + 96] = "";
    FILE *f = fopen(record_path, "r");
    if (f) {
        size_t n = fread(rec, 1, sizeof(rec) - 1, f);
        rec[n] = '\0';
        fclose(f);
    }
    char *nl = strchr(rec, '\n');
    char hex[65];
    rf_ota_sha_hex(digest, hex);
    if (nl && strncmp(nl + 1, hex, 64) == 0 && nl[65] == '\n') {
        *nl = '\0';
        if (strcmp(rec, cur.value) == 0) return true;
        if (why && why_sz) snprintf(why, why_sz, "checked for the %s channel, the Hub follows %s now", rec, cur.value);
        return false;
    }
    if (!ota_channel_is_dev(&cur)) return true;
    if (why && why_sz) snprintf(why, why_sz, "no check of it is recorded, and the Hub follows the %s channel", cur.value);
    return false;
}

/* A remote image: its name in bin/arm/ of a release, its copy in /tmp and the record of the
 * channel that copy was checked for */
typedef struct {
    const char *name;
    const char *path;
    const char *record;
} rf_ota_image_t;

static void rf_ota_drop_image(const rf_ota_image_t *img) {
    unlink(img->path);
    unlink("/tmp/remote_manifest.json");
    unlink("/tmp/remote_manifest.json.sig");
    unlink(img->record);
}

static const rf_ota_image_t k_system = { RF_OTA_SYSTEM_IMAGE, "/tmp/" RF_OTA_SYSTEM_IMAGE, RF_OTA_SYSTEM_IMAGE_RECORD };

/* An image kept in /tmp for more than 2 hours goes (RAM), with the manifest */
static void rf_ota_age_out(const rf_ota_image_t *img) {
    struct stat ota_st;
    if (stat(img->path, &ota_st) == 0 && time(NULL) - ota_st.st_mtime > 7200) {
        printf("[*] Remote OTA image %s is older than 2 hours; purging stale cache\n", img->path);
        rf_ota_drop_image(img);
    }
}

/* The image retained in /tmp (staged by hand, or kept for a resume), opened when it may be sent
 * on this channel; NULL when there is none */
static FILE *rf_ota_open_staged(const rf_ota_image_t *img) {
    /* a retained image checked for another channel (or never checked, on a development channel)
     * is not sent: it is fetched and checked again */
    char why[200];
    if (access(img->path, R_OK) == 0 && !rf_ota_retained_image_usable(img->path, img->record, why, sizeof(why))) {
        printf("[*] Remote OTA image %s not used (%s): fetching it again\n", img->path, why);
        rf_ota_drop_image(img);
    }
    return fopen(img->path, "rb");
}

bool rf_ota_manifest_lists(const char *manifest, const char *name) {
    char *text = NULL, entry[96];
    bool listed = false;
    FILE *f = fopen(manifest, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz > 0 && sz <= 256 * 1024 && fseek(f, 0, SEEK_SET) == 0 && (text = (char *)malloc((size_t)sz + 1))) {
            text[fread(text, 1, (size_t)sz, f)] = '\0';
            snprintf(entry, sizeof(entry), "\"bin/arm/%s\"", name);
            listed = strstr(text, entry) != NULL;
        }
    }
    free(text);
    fclose(f);
    return listed;
}

static int rf_ota_hub_fetch_real(const char *url, const char *path, int timeout_s) {
    char cmd[900];
    snprintf(cmd, sizeof(cmd),
             "LD_LIBRARY_PATH=/data/harmony/lib /data/harmony/bin/hub_fetch -T %d -o '%s' '%s' 2>/dev/null", timeout_s,
             path, url);
    return system(cmd) == 0 ? 0 : -1;
}

int (*g_rf_ota_hub_fetch)(const char *url, const char *path, int timeout_s) = rf_ota_hub_fetch_real;

/* update.sh fetch-remote-ota, else hub_fetch: the image name of bin/arm/ to path, with the signed
 * manifest. 0: downloaded; 3: the release's manifest lists no such image. */
static int rf_ota_fetch_real(const char *name, const char *path) {
    char repo[256] = {0};
    get_ota_repo_source(repo, sizeof(repo));
    char fetch_cmd[600];
    snprintf(fetch_cmd, sizeof(fetch_cmd),
             "REMOTE_OTA_IMAGE='%s' /data/harmony/update.sh fetch-remote-ota '%s' >/tmp/ota_fetch.log 2>&1", name, repo);
    int rc = -1;
    if (access("/data/harmony/update.sh", X_OK) == 0) {
        rc = system(fetch_cmd);
        if (rc != -1 && WIFEXITED(rc) && WEXITSTATUS(rc) == 3) return 3;
    }
    if (rc != 0 || access(path, R_OK) != 0) {
        char url[400];
        /* a manifest of an earlier download is not this release's list */
        unlink("/tmp/remote_manifest.json");
        unlink("/tmp/remote_manifest.json.sig");
        snprintf(url, sizeof(url), "%s/manifest.json", repo);
        g_rf_ota_hub_fetch(url, "/tmp/remote_manifest.json", 10);
        snprintf(url, sizeof(url), "%s/manifest.json.sig", repo);
        g_rf_ota_hub_fetch(url, "/tmp/remote_manifest.json.sig", 10);
        /* the release's own list first, as update.sh does: an image it does not name is not asked for */
        if (access("/tmp/remote_manifest.json", R_OK) == 0 && !rf_ota_manifest_lists("/tmp/remote_manifest.json", name))
            return 3;
        snprintf(url, sizeof(url), "%s/bin/arm/%s", repo, name);
        if (g_rf_ota_hub_fetch(url, path, 20) != 0) unlink(path);
    }
    return access(path, R_OK) == 0 ? 0 : 1;
}

int (*g_rf_ota_fetch)(const char *name, const char *path) = rf_ota_fetch_real;

/* The image downloaded from the update source with its signed manifest, opened; NULL when it
 * cannot be had. update.sh does not fetch an image the release's manifest does not list: no
 * download and no second try then. */
static FILE *rf_ota_download(const rf_ota_image_t *img) {
    printf("[*] Remote OTA image not found in /tmp. Downloading to %s...\n", img->path);
    int rc = g_rf_ota_fetch(img->name, img->path);
    if (rc == 3) printf("[*] The release has no %s\n", img->name);
    FILE *f = rc == 3 ? NULL : fopen(img->path, "rb");
    if (!f) {
        /* a manifest left by the failed download is no other image's check */
        unlink(img->path);
        unlink("/tmp/remote_manifest.json");
        unlink("/tmp/remote_manifest.json.sig");
    }
    return f;
}

void *rf_ota_sender_worker(void *arg) {
    uint8_t target_slot = (uint8_t)(uintptr_t)arg;
    if (target_slot < 1 || target_slot > MAX_PAIRED_REMOTES) target_slot = g_remote_slot ? g_remote_slot : 1;

    if (is_companion_slot(target_slot)) {
        printf("[-] Hub RF OTA rejected: slot %d is a Companion remote (no OTA support)\n", target_slot);
        ota_set_status(-1, false, "Remote model does not support OTA");
        return NULL;
    }
    /* every route (the web UI, a request from the remote, an image staged by hand without a
     * manifest): the image is taken as built for the Hub's own platform (ota_source.h), and a
     * v4-time64 one does not start on a stock-kernel remote (rf_remote_can_run_image) */
    if (!rf_remote_can_run_image(target_slot)) {
        printf("[-] Hub RF OTA rejected: the remote in slot %d does not report RF_CAP_TIME64_KERNEL\n", target_slot);
        ota_set_status(-1, false, "This remote does not report the Linux 6.18 system: switch it over USB first (tools/install_remote_kernel6.py), or, already on 6.18, install once over USB (remote/deploy_remote.py)");
        return NULL;
    }
    if (rf_remote_needs_usb_update(target_slot)) {
        printf("[-] Hub RF OTA rejected: the remote in slot %d runs v%s, older than %s: update it once over USB "
               "(remote/deploy_remote.py)\n", target_slot, rf_state_remote_version_full(target_slot), RF_REMOTE_OTA_MIN_VERSION);
        ota_set_status(-1, false, "Remote too old for RF update: update it once over USB (remote/deploy_remote.py)");
        return NULL;
    }

    pthread_mutex_lock(&g_ota_lock);
    g_rf_ota.in_progress = false;
    g_rf_ota.target_slot = target_slot;
    g_rf_ota.status_code = 3; /* downloading / preparing */
    snprintf(g_rf_ota.error_msg, sizeof(g_rf_ota.error_msg), "Preparing OTA update...");
    g_rf_ota.sent_bytes = 0;
    g_rf_ota.sent_chunks = 0;
    g_rf_ota.total_bytes = 0;
    g_rf_ota.total_chunks = 0;
    g_rf_ota.image[0] = '\0';
    pthread_mutex_unlock(&g_ota_lock);

    const char *manifest_path = "/tmp/remote_manifest.json";
    /* The shared-library image to a remote whose root file system has the C library it was built
     * with (rf_remote_takes_shared_image), else the static one, which every remote runs. An image
     * in /tmp (staged by hand, deploy_hub.py --stage-remote-ota, or kept for a resume) wins over
     * a download: the staged shared one, the staged static one, then the download of the shared
     * one and of the static one (a release without the shared image, or a failed download). */
    static const rf_ota_image_t k_static = { RF_OTA_STATIC_IMAGE, "/tmp/" RF_OTA_STATIC_IMAGE, RF_OTA_IMAGE_RECORD };
    static const rf_ota_image_t k_shared = { RF_OTA_SHARED_IMAGE, "/tmp/" RF_OTA_SHARED_IMAGE, RF_OTA_SHARED_IMAGE_RECORD };
    rf_ota_age_out(&k_system); /* 3 MB of RAM kept for a resume: not for ever */
    rf_ota_age_out(&k_static);
    rf_ota_age_out(&k_shared);
    bool shared_ok = rf_remote_takes_shared_image(target_slot);
    const rf_ota_image_t *img = NULL;
    bool was_staged = true;
    FILE *f = NULL;
    if (shared_ok && (f = rf_ota_open_staged(&k_shared)) != NULL) img = &k_shared;
    else if ((f = rf_ota_open_staged(&k_static)) != NULL) img = &k_static;
    else {
        was_staged = false;
        if (shared_ok && (f = rf_ota_download(&k_shared)) != NULL) img = &k_shared;
        else {
            if (shared_ok) printf("[*] No shared-library remote image: sending the static one\n");
            img = &k_static;
            f = rf_ota_download(&k_static);
        }
    }
    const char *ota_path = img->path;
    printf("[*] Remote OTA image: %s (%s%s)\n", img->name, img == &k_shared ? "shared library" : "static",
           was_staged ? ", staged in /tmp" : "");
    pthread_mutex_lock(&g_ota_lock);
    snprintf(g_rf_ota.image, sizeof(g_rf_ota.image), "%s", img == &k_shared ? "shared" : "static");
    pthread_mutex_unlock(&g_ota_lock);
    if (!f) {
        char err[128];
        snprintf(err, sizeof(err), "Failed to download OTA image to /tmp");
        ota_set_status(-1, false, err);
        return NULL;
    }

    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (file_size <= 0 || file_size > (long)RF_OTA_MAX_BYTES) {
        fclose(f);
        unlink(ota_path);
        unlink(manifest_path);
        char err[128];
        snprintf(err, sizeof(err), "Invalid OTA file size: %ld", file_size);
        ota_set_status(-1, false, err);
        return NULL;
    }

    uint32_t tot_bytes = (uint32_t)file_size;
    /* OTA_START carries the stop-and-wait chunk count; a windowed remote derives its own */
    uint16_t tot_chunks = (uint16_t)((tot_bytes + RF_OTA_CHUNK_BYTES - 1) / RF_OTA_CHUNK_BYTES);

    /* Pre-compute CRC32 and SHA-256 of entire file upfront for resume and verification */
    uint32_t file_crc = 0;
    uint8_t ota_digest[32] = {0};
    {
        uint8_t cbuf[4096];
        size_t crd;
        uint32_t cval = 0xFFFFFFFF;
        sha256_ctx_t full_sha;
        sha256_init(&full_sha);
        while ((crd = fread(cbuf, 1, sizeof(cbuf), f)) > 0) {
            for (size_t i = 0; i < crd; i++) {
                cval ^= cbuf[i];
                for (int j = 0; j < 8; j++) {
                    cval = (cval >> 1) ^ (0xEDB88320 & (0u - (cval & 1)));
                }
            }
            sha256_update(&full_sha, cbuf, crd);
        }
        file_crc = ~cval;
        sha256_final(ota_digest, &full_sha);
        fseek(f, 0, SEEK_SET);
    }

    /* Verify manifest:
     * - Required if worker downloaded the image itself (!was_staged)
     * - Required if a manifest sits next to the image in /tmp
     * - Skipped solely for staged builds where no manifest is present in /tmp
     */
    bool has_manifest = (access(manifest_path, R_OK) == 0);
    bool verified = !was_staged || has_manifest; /* then the image is the Hub's version */
    if (verified) {
        char manifest_err[128];
        if (!rf_ota_verify_manifest_for(img->name, ota_digest, manifest_err, sizeof(manifest_err))) {
            fclose(f);
            unlink(ota_path);
            ota_set_status(-1, false, manifest_err);
            return NULL;
        }
        /* checked for this channel: a retry of a transfer that can be resumed may send it again
         * on this channel only (rf_ota_retained_image_usable) */
        rf_ota_record_image_channel(img->record, ota_digest);
    }

    /* a config push that runs (or started while this downloaded) ends first: both use the radio
     * and its power mode. 60 s at most; a push gives up after 10 s without progress. */
    for (int w = 0; w < 600 && (g_config_push_running || rf_blob_busy() || rf_plugin_busy()) && g_running; w++) usleep(100000);
    if (g_config_push_running || rf_blob_busy() || rf_plugin_busy()) {
        fclose(f);
        ota_set_status(-1, false, "A config push, a blob or a plugin transfer did not end: start the update again");
        return NULL;
    }
    pthread_mutex_lock(&g_ota_lock);
    g_rf_ota.in_progress = true;
    g_rf_ota.status_code = 1;
    g_rf_ota.total_bytes = tot_bytes;
    g_rf_ota.total_chunks = tot_chunks;
    g_rf_ota.error_msg[0] = '\0';
    pthread_mutex_unlock(&g_ota_lock);

    printf("[*] Starting RF OTA to slot %d: %u bytes, %u chunks from %s\n",
           target_slot, tot_bytes, tot_chunks, ota_path);

    /* 1. RF_MSG_OTA_START with CRC32 file ID */
    rf_frame_t frame;
    uint8_t start_payload[25] = {0};
    start_payload[0] = (uint8_t)(tot_bytes & 0xFF);
    start_payload[1] = (uint8_t)((tot_bytes >> 8) & 0xFF);
    start_payload[2] = (uint8_t)((tot_bytes >> 16) & 0xFF);
    start_payload[3] = (uint8_t)((tot_bytes >> 24) & 0xFF);
    start_payload[4] = (uint8_t)(tot_chunks & 0xFF);
    start_payload[5] = (uint8_t)((tot_chunks >> 8) & 0xFF);
    start_payload[6] = (uint8_t)(file_crc & 0xFF);
    start_payload[7] = (uint8_t)((file_crc >> 8) & 0xFF);
    start_payload[8] = (uint8_t)((file_crc >> 16) & 0xFF);
    start_payload[9] = (uint8_t)((file_crc >> 24) & 0xFF);

    /* Transfer power mode for the whole update, as Logitech's firmware does (restored by ota_set_status) */
    rf_set_power_mode(RF_PM_TRANSFER);
    /* A remote with its screen off would only notice the update when someone wakes it */
    /* 4 attempts (about 3 s) cover a light-standby remote; a remote without RF_MSG_WAKE never
     * answers, so more attempts only delay its update */
    int woke = rf_wake_remote(target_slot, 4);
    if (woke)
        printf("[*] Remote in slot %d acknowledged the wake request (attempt %d)\n", target_slot, woke);
    else
        printf("[*] Remote in slot %d did not acknowledge a wake request (older remote or asleep)\n", target_slot);

    int ack_res = -1;
    for (int attempt = 1; attempt <= 10 && g_running; attempt++) {
        rf_build_frame(&frame, target_slot, RF_MSG_OTA_START, ++g_tx_seq, RF_FLAG_ACK_REQ, start_payload, 10);
        ack_res = rf_send_frame_acked(&frame, 1000);
        if (ack_res == 0) break;
        if (attempt < 10) {
            printf("[*] Waiting for remote in slot %d to respond to OTA_START (attempt %d/10)...\n",
                   target_slot, attempt);
            usleep(800000);
        }
    }

    if (ack_res != 0) {
        fclose(f);
        ota_set_status(-1, false, "Remote failed to ACK OTA_START (timeout - wake remote)");
        return NULL;
    }
    if (g_ack_status != 0x00) {
        fclose(f);
        char err[128];
        if (g_ack_status == 0x02) {
            snprintf(err, sizeof(err), "Remote rejected OTA: Low battery (<40%%)");
        } else {
            snprintf(err, sizeof(err), "Remote rejected OTA: Error code 0x%02X", g_ack_status);
        }
        ota_set_status(-1, false, err);
        return NULL;
    }

    /* 2. Windowed transfer (RF_OTA_DATA frames) if the remote supports it, else stop-and-wait
     * RF_MSG_OTA_CHUNK frames. Each has its own chunk size and resume count in the OTA_START ACK. */
    uint16_t c_idx = 0;
    uint32_t sent_bytes = 0;
    bool windowed = (g_ack_payload[4] == RF_OTA_WINDOWED);
    if (windowed) {
        uint32_t tot_data = (tot_bytes + RF_OTA_DATA_BYTES - 1) / RF_OTA_DATA_BYTES;
        uint32_t resume = (uint32_t)g_ack_payload[6] | ((uint32_t)g_ack_payload[7] << 8);
        /* resume == tot_data: the remote has every chunk (its OTA_END was lost), only OTA_END */
        if (resume > tot_data) resume = 0;
        pthread_mutex_lock(&g_ota_lock);
        g_rf_ota.total_chunks = (uint16_t)tot_data;
        pthread_mutex_unlock(&g_ota_lock);
        printf("[*] Remote supports the windowed OTA transfer: %u chunks of %d bytes%s\n", tot_data,
               RF_OTA_DATA_BYTES, resume ? ", resuming" : "");
        if (resume) {
            ota_set_progress(resume * RF_OTA_DATA_BYTES, (uint16_t)resume);
            printf("[+] Remote requested resume from chunk %u (%u / %u bytes, %u%%)\n", resume,
                   resume * RF_OTA_DATA_BYTES, tot_bytes, (uint32_t)((resume * RF_OTA_DATA_BYTES * 100ULL) / tot_bytes));
        }
        if (!ota_send_windowed(f, target_slot, resume, tot_data, tot_bytes)) {
            fclose(f);
            return NULL;
        }
        c_idx = tot_chunks;
    } else {
        uint16_t resume_chunk = (uint16_t)g_ack_payload[2] | ((uint16_t)g_ack_payload[3] << 8);
        if (resume_chunk > 0 && resume_chunk <= tot_chunks) {
            c_idx = resume_chunk;
            sent_bytes = (uint32_t)resume_chunk * RF_OTA_CHUNK_BYTES;
            fseek(f, (long)sent_bytes, SEEK_SET);
            ota_set_progress(sent_bytes, c_idx);
            printf("[+] Remote requested resume from chunk %u (%u / %u bytes, %u%%)\n",
                   c_idx, sent_bytes, tot_bytes, (uint32_t)((sent_bytes * 100ULL) / tot_bytes));
        }
    }
    while (c_idx < tot_chunks && g_running) {
        uint8_t chunk_data[RF_OTA_CHUNK_BYTES];
        size_t rd = fread(chunk_data, 1, sizeof(chunk_data), f);
        if (rd == 0) break;

        uint8_t chunk_payload[25] = {0};
        chunk_payload[0] = (uint8_t)(c_idx & 0xFF);
        chunk_payload[1] = (uint8_t)((c_idx >> 8) & 0xFF);
        chunk_payload[2] = (uint8_t)rd;
        memcpy(&chunk_payload[3], chunk_data, rd);

        bool need_ack = ((c_idx + 1 == tot_chunks) || (c_idx % 4 == 0));
        uint8_t flags = need_ack ? RF_FLAG_ACK_REQ : 0;
        rf_build_frame(&frame, target_slot, RF_MSG_OTA_CHUNK, ++g_tx_seq, flags, chunk_payload, (uint8_t)(3 + rd));

        if (need_ack) {
            int retries = 0;
            int ack_ok = -1;
            while (retries < 15 && g_running) {
                if (rf_send_frame_acked(&frame, 1200) == 0 && g_ack_status == 0x00) {
                    ack_ok = 0;
                    break;
                }
                retries++;
                if (retries == 3 || retries == 7 || retries == 11) {
                    uint8_t sync_pulse[10] = {0x12, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
                    rf_write_cmd(sync_pulse, sizeof(sync_pulse));
                }
                int backoff_ms = 50 + (retries * 15);
                if (backoff_ms > 275) backoff_ms = 275;
                usleep(backoff_ms * 1000);
            }
            if (ack_ok != 0) {
                fclose(f);
                char err[128];
                snprintf(err, sizeof(err), "Chunk %u ACK timeout (can resume)", c_idx);
                ota_set_status(-1, false, err);
                return NULL;
            }
        } else {
            rf_send_frame(&frame);
        }

        sent_bytes += rd;
        ota_set_progress(sent_bytes, c_idx + 1);
        if ((c_idx + 1) % 250 == 0 || c_idx + 1 == tot_chunks) {
            uint32_t pct = tot_chunks > 0 ? (uint32_t)(((c_idx + 1) * 100) / tot_chunks) : 0;
            printf("[*] Hub RF OTA to Slot %d: %u%% (%u/%u chunks, %u/%u bytes)\n",
                   target_slot, pct, (unsigned)(c_idx + 1), tot_chunks, sent_bytes, tot_bytes);
        }
        c_idx++;
        usleep(15000);
    }

    fclose(f);

    /* 3. RF_MSG_OTA_END with SHA-256 digest */
    uint8_t end_payload[25] = {0};
    end_payload[0] = 0x01; /* Algorithm 1 = SHA-256 (20-byte prefix) */
    memcpy(&end_payload[1], ota_digest, 20);
    rf_build_frame(&frame, target_slot, RF_MSG_OTA_END, ++g_tx_seq, RF_FLAG_ACK_REQ, end_payload, 21);
    /* The remote ACKs OTA_END only after it has checked and installed the image, which can take
     * longer than one wait, and a lost OTA_END cost a whole second transfer. The same frame
     * (same sequence number) is sent again, so a late ACK of the first one still counts; a remote
     * that took the first one ignores the others (it left OTA mode). */
    int end_ack = -1;
    for (int attempt = 1; attempt <= OTA_END_ATTEMPTS && g_running && end_ack != 0; attempt++) {
        end_ack = rf_send_frame_acked(&frame, OTA_END_WAIT_MS);
        if (end_ack != 0 && attempt < OTA_END_ATTEMPTS)
            printf("[*] No ACK for OTA_END from slot %d yet (attempt %d/%d)\n", target_slot, attempt, OTA_END_ATTEMPTS);
    }
    if (end_ack != 0) {
        ota_set_status(-1, false, "OTA_END ACK timeout");
        return NULL;
    }

    if (g_ack_status != 0x00) {
        char err[128];
        if (g_ack_status == 0x06) {
            unlink(ota_path);
            snprintf(err, sizeof(err), "Remote rejected OTA: SHA-256 integrity check failed");
        } else if (g_ack_status == RF_OTA_INSTALL_FAILED) {
            /* The shared-library image needs more of the remote than the static one (its C library,
             * a static fallback kept on /data): the next update sends the static one */
            bool shared = img == &k_shared;
            rf_state_note_shared_refused(target_slot, shared);
            if (shared) rf_ota_drop_image(img);
            snprintf(err, sizeof(err), "The remote could not install the update%s",
                     shared ? ": start it again, the other (static) image is sent then" : " (is its storage full?)");
        } else {
            snprintf(err, sizeof(err), "Remote verification failed (status 0x%02X)", g_ack_status);
        }
        ota_set_status(-1, false, err);
        return NULL;
    }

    unlink(ota_path);
    printf("[+] RF OTA completed successfully to slot %d!\n", target_slot);
    {
        /* the remote reports three fields only: remember the full version it got (a development
         * build has four), or forget one (an unverified image staged by hand) */
        char sent[64] = "";
        if (verified) get_hub_version(sent, sizeof(sent));
        rf_state_note_ota_sent(target_slot, sent);
        rf_state_note_shared_refused(target_slot, false);
    }
    ota_set_status(2, false, NULL);
    return NULL;
}

static const char *system_error_text(uint8_t detail) {
    switch (detail) {
        case RF_SYS_ERR_BUNDLE: return "the system bundle is damaged or incomplete";
        case RF_SYS_ERR_SYSTEM: return "the remote has no Linux 6.18 system to update";
        case RF_SYS_ERR_UBOOTNG: return "the remote has U-Boot-NG, this bundle does not support it";
        case RF_SYS_ERR_UNCONFIRMED: return "the remote has not confirmed its last system update yet";
        case RF_SYS_ERR_VOLUME: return "the kernel does not fit the remote";
        case RF_SYS_ERR_SPACE: return "not enough free space on the remote";
        default: return "the remote could not install the system";
    }
}

static void system_progress(uint32_t sent, uint32_t total) {
    (void)total;
    ota_set_progress(sent, 0);
}

void *rf_system_ota_worker(void *arg) {
    uint8_t slot = (uint8_t)(uintptr_t)arg;
    char err[128];

    pthread_mutex_lock(&g_ota_lock);
    g_rf_ota.sent_bytes = g_rf_ota.total_bytes = 0;
    g_rf_ota.sent_chunks = g_rf_ota.total_chunks = 0;
    snprintf(g_rf_ota.image, sizeof(g_rf_ota.image), "system");
    pthread_mutex_unlock(&g_ota_lock);

    rf_ota_age_out(&k_system);
    FILE *f = rf_ota_open_staged(&k_system);
    bool was_staged = f != NULL;
    if (!f) f = rf_ota_download(&k_system);
    if (!f) {
        ota_set_status(-1, false, "Failed to download the remote system to /tmp");
        return NULL;
    }
    sha256_ctx_t sha;
    uint8_t digest[32], buf[4096];
    size_t n, size = 0;
    sha256_init(&sha);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        sha256_update(&sha, buf, n);
        size += n;
    }
    sha256_final(digest, &sha);
    rewind(f);
    /* signed as the other images; only one staged by hand has no manifest next to it */
    if (!was_staged || access("/tmp/remote_manifest.json", R_OK) == 0) {
        if (!rf_ota_verify_manifest_for(k_system.name, digest, err, sizeof(err))) {
            fclose(f);
            rf_ota_drop_image(&k_system);
            ota_set_status(-1, false, err);
            return NULL;
        }
        rf_ota_record_image_channel(k_system.record, digest);
    }
    pthread_mutex_lock(&g_ota_lock);
    g_rf_ota.total_bytes = (uint32_t)size;
    pthread_mutex_unlock(&g_ota_lock);
    ota_set_status(1, true, NULL);
    for (int w = 0; w < 600 && (g_config_push_running || rf_blob_busy() || rf_plugin_busy()) && g_running; w++) usleep(100000);
    rf_wake_remote(slot, 4);

    uint8_t status = 0, detail = 0;
    rf_blob_result_t r = rf_blob_send(f, (uint32_t)size, slot, RF_BLOB_KIND_SYSTEM, RF_BLOB_FMT_TAR, system_progress,
                                      "system", &status, &detail, err, sizeof(err));
    fclose(f);
    if (r == RF_BLOB_SENT) {
        rf_ota_drop_image(&k_system);
        ota_set_status(2, false, NULL);
    } else { /* the image stays for the next try, which goes on where this one stopped */
        ota_set_status(-1, false, status == RF_BLOB_INSTALL_FAILED ? system_error_text(detail) : err);
    }
    return NULL;
}
