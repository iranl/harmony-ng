/* The Bluetooth Pairing screen of a remote over RF. The remote picks what the Hub pairs as (a
 * keyboard, or a PlayStation 3 BD Remote) and the device the host belongs to; hub_rf passes each
 * request to the daemon (POST /api/bt-pairing, /api/bt-pairing-pin) on a short-lived thread, so
 * the RF loop never waits for HTTP, and answers with RF_MSG_BT_PAIR_STATUS, read from
 * hub_btstack's status file. The remote asks for the state while its screen shows pairing. */
#define _GNU_SOURCE
#include "rf_btpair.h"
#include "rf_spi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define BTP_STATUS_FILE   "/tmp/hub_btstack_status.json"
#define BTP_STATUS_MAX    32768
#define BTP_WINDOW_S      180   /* hub_btstack's pairing window (bt_cmd.c pair_host_on) */
#define BTP_MAX_HOSTS     16
#define BDR_SEARCH_S      10    /* hub_btstack bt_bdr.c: the inquiry for a BD Remote */
#define BDR_GRACE_S       3     /* the status right after the request may predate it */

typedef struct {
    uint8_t slot;
    uint8_t op;
    uint8_t profile;
    char dev[9];
    char pin[17];
} btpair_job_t;

/* The pairing a remote started: the hosts known before it, and when it ends */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_before[BTP_MAX_HOSTS][18];
static int s_n_before = -1;          /* -1: no pairing started from a remote */
static long long s_open_until;       /* CLOCK_MONOTONIC seconds */
static int s_stopped;                /* a remote stopped it */

/* The BD Remote registration a remote started: the remote registered before, and when */
static char s_bdr_before[18];
static int s_bdr_searched;
static long long s_bdr_started;

static long long monotonic_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec;
}

static uint8_t frame_slot(const rf_frame_t *f) {
    uint8_t slot = f->dev_slot & 0x0F;
    return (slot < 1 || slot > MAX_PAIRED_REMOTES) ? 1 : slot;
}

static char *read_status_file(void) {
    FILE *f = fopen(BTP_STATUS_FILE, "r");
    if (!f) return NULL;
    char *buf = NULL;
    long sz = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (sz > 0 && sz < BTP_STATUS_MAX && fseek(f, 0, SEEK_SET) == 0) {
        buf = malloc((size_t)sz + 1);
        if (buf) buf[fread(buf, 1, (size_t)sz, f)] = '\0';
    }
    fclose(f);
    return buf;
}

int rf_btpair_parse_addr(const char *s, uint8_t out[6]) {
    unsigned b[6];
    if (!s || sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) return 0;
    for (int i = 0; i < 6; i++) out[i] = (uint8_t)b[i];
    return 1;
}

static const char *json_str(const cJSON *o, const char *key) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(j) ? j->valuestring : "";
}

static void copy_out(char *out, size_t len, const char *s) {
    if (out && len) snprintf(out, len, "%s", s ? s : "");
}

uint8_t rf_btpair_status_from_json(const char *json, const char before[][18], int n_before, int ended_early,
                                   char *addr_out, size_t addr_len, char *name_out, size_t name_len) {
    copy_out(addr_out, addr_len, "");
    copy_out(name_out, name_len, "");
    cJSON *j = json ? cJSON_Parse(json) : NULL;
    if (!j) return RF_BTP_NO_BT;
    uint8_t code = RF_BTP_OFF;
    const cJSON *pin = cJSON_GetObjectItemCaseSensitive(j, "pin");
    const cJSON *host = cJSON_GetObjectItemCaseSensitive(j, "host");
    if (strcmp(json_str(pin, "state"), "waiting") == 0) {
        code = RF_BTP_PIN_WAIT;
        copy_out(addr_out, addr_len, json_str(pin, "addr"));
        copy_out(name_out, name_len, json_str(pin, "name"));
    } else if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(host, "pairing"))) {
        code = RF_BTP_OPEN;
    } else if (n_before >= 0) {
        /* a host that was not known when the remote started pairing */
        const cJSON *hosts = cJSON_GetObjectItemCaseSensitive(j, "hosts");
        const cJSON *h;
        cJSON_ArrayForEach(h, hosts) {
            const char *a = json_str(h, "addr");
            if (!a[0]) continue;
            int known = 0;
            for (int i = 0; i < n_before && !known; i++) known = strcasecmp(before[i], a) == 0;
            if (!known) {
                code = RF_BTP_PAIRED;
                copy_out(addr_out, addr_len, a);
                copy_out(name_out, name_len, json_str(h, "name"));
                break;
            }
        }
        /* a host that paired again (known before): pairing mode ended early with it connected */
        if (code == RF_BTP_OFF && ended_early && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(host, "connected"))) {
            code = RF_BTP_PAIRED;
            copy_out(addr_out, addr_len, json_str(host, "addr"));
        }
    }
    cJSON_Delete(j);
    return code;
}

uint8_t rf_btpair_bdr_status(const char *json, const char *before, int searched, int starting, char *addr_out,
                             size_t addr_len) {
    copy_out(addr_out, addr_len, "");
    cJSON *j = json ? cJSON_Parse(json) : NULL;
    if (!j) return RF_BTP_NO_BT;
    const cJSON *bd = cJSON_GetObjectItemCaseSensitive(j, "bd_remote");
    const char *addr = json_str(bd, "addr");
    uint8_t code = RF_BTP_OFF;
    if (starting || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(bd, "pairing"))) {
        code = RF_BTP_OPEN;
    } else if (addr[0] && (!searched || strcasecmp(addr, before ? before : "") != 0 ||
                           cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(bd, "connected")))) {
        code = RF_BTP_PAIRED;
        copy_out(addr_out, addr_len, addr);
    }
    cJSON_Delete(j);
    return code;
}

static int send_status(uint8_t slot, uint8_t op, uint8_t code, uint16_t secs_left, const char *addr,
                       const char *name, int acked);

/* The BD Remote request of a remote: the bridge's command, then its state */
static void bdr_job(const btpair_job_t *job) {
    char resp[512] = {0};
    int st = 200;
    if (job->op == RF_BTP_OP_START) {
        char *txt = read_status_file();
        cJSON *j = txt ? cJSON_Parse(txt) : NULL;
        pthread_mutex_lock(&s_lock);
        snprintf(s_bdr_before, sizeof(s_bdr_before), "%s",
                 json_str(cJSON_GetObjectItemCaseSensitive(j, "bd_remote"), "addr"));
        s_bdr_searched = 1;
        s_bdr_started = monotonic_s();
        pthread_mutex_unlock(&s_lock);
        cJSON_Delete(j);
        free(txt);
        st = http_request_local(DAEMON_PORT, "POST", "/api/bt-bd-remote", "{\"action\":\"pair\"}", resp,
                                sizeof(resp), 3000);
        if (st == 200) usleep(400 * 1000);
    }
    char addr[18] = "";
    uint8_t code;
    uint16_t left = 0;
    if (st != 200) {
        code = st == 503 ? RF_BTP_NO_BT : RF_BTP_FAILED;
    } else if (job->op == RF_BTP_OP_STOP) {
        code = RF_BTP_OFF; /* the search ends by itself */
    } else {
        char *txt = read_status_file();
        pthread_mutex_lock(&s_lock);
        long long since = monotonic_s() - s_bdr_started;
        int starting = s_bdr_searched && since < BDR_GRACE_S;
        code = rf_btpair_bdr_status(txt, s_bdr_before, s_bdr_searched, starting, addr, sizeof(addr));
        if (code == RF_BTP_OPEN && s_bdr_searched && since < BDR_SEARCH_S) left = (uint16_t)(BDR_SEARCH_S - since);
        pthread_mutex_unlock(&s_lock);
        free(txt);
    }
    if (job->op != RF_BTP_OP_QUERY || code != RF_BTP_OPEN) {
        printf("[*] BD Remote from slot %d: op %d -> HTTP %d, status 0x%02X%s%s\n", job->slot, job->op, st, code,
               addr[0] ? " remote " : "", addr);
    }
    send_status(job->slot, job->op, code, left, addr, code == RF_BTP_PAIRED ? "BD Remote" : NULL, 1);
}

/* The hosts hub_btstack knows now, as the "before" of a new pairing */
static void snapshot_hosts_locked(void) {
    s_n_before = 0;
    char *txt = read_status_file();
    cJSON *j = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    const cJSON *h;
    cJSON_ArrayForEach(h, cJSON_GetObjectItemCaseSensitive(j, "hosts")) {
        const char *a = json_str(h, "addr");
        if (a[0] && s_n_before < BTP_MAX_HOSTS) snprintf(s_before[s_n_before++], sizeof(s_before[0]), "%s", a);
    }
    cJSON_Delete(j);
}

/* acked: from a worker thread. The RF receive thread sends without ACK (as rf_sleep.c does). */
static int send_status(uint8_t slot, uint8_t op, uint8_t code, uint16_t secs_left, const char *addr,
                       const char *name, int acked) {
    uint8_t p[25] = {0};
    p[0] = code;
    p[1] = (uint8_t)(secs_left & 0xFF);
    p[2] = (uint8_t)(secs_left >> 8);
    p[3] = (uint8_t)(op + 1);
    if (addr) rf_btpair_parse_addr(addr, &p[4]);
    if (name) { /* cut to the field, not NUL-terminated: the remote terminates it */
        size_t n = strlen(name);
        memcpy(&p[RF_BTP_NAME_OFF], name, n < RF_BTP_NAME_LEN ? n : RF_BTP_NAME_LEN);
    }
    rf_frame_t f;
    rf_build_frame(&f, slot, RF_MSG_BT_PAIR_STATUS, ++g_tx_seq, acked ? RF_FLAG_ACK_REQ : 0, p, 25);
    if (!acked) return rf_send_frame(&f);
    for (int attempt = 0; attempt < 3; attempt++) {
        if (rf_send_frame_acked(&f, 300) == 0) return 0;
    }
    printf("[-] Bluetooth pairing: no ACK for status 0x%02X from slot %d\n", code, slot);
    return -1;
}

static int is_plain_id(const char *s) {
    if (!s || !s[0]) return 0;
    for (; *s; s++) {
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
              *s == '_' || *s == '-' || *s == '.')) return 0;
    }
    return 1;
}

static void *btpair_worker(void *arg) {
    btpair_job_t job = *(btpair_job_t *)arg;
    free(arg);
    if (job.profile == RF_BTP_PROFILE_BDR) {
        bdr_job(&job);
        return NULL;
    }
    char resp[512] = {0};
    char body[128];
    int st = 200;
    switch (job.op) {
        case RF_BTP_OP_START:
            if (!is_plain_id(job.dev)) { st = 400; break; }
            pthread_mutex_lock(&s_lock);
            snapshot_hosts_locked();
            s_open_until = monotonic_s() + BTP_WINDOW_S;
            s_stopped = 0;
            pthread_mutex_unlock(&s_lock);
            snprintf(body, sizeof(body), "{\"enable\":true,\"deviceId\":\"%s\",\"profile\":\"%s\"}", job.dev,
                     job.profile == RF_BTP_PROFILE_PS3 ? "ps3" : "keyboard");
            st = http_request_local(DAEMON_PORT, "POST", "/api/bt-pairing", body, resp, sizeof(resp), 3000);
            if (st == 200) usleep(400 * 1000); /* hub_btstack takes the command and writes its status */
            break;
        case RF_BTP_OP_STOP:
            pthread_mutex_lock(&s_lock);
            s_stopped = 1;
            pthread_mutex_unlock(&s_lock);
            st = http_request_local(DAEMON_PORT, "POST", "/api/bt-pairing", "{\"enable\":false}", resp, sizeof(resp), 3000);
            if (st == 200) usleep(300 * 1000);
            break;
        case RF_BTP_OP_PIN:
            snprintf(body, sizeof(body), "{\"pin\":\"%s\"}", job.pin);
            st = http_request_local(DAEMON_PORT, "POST", "/api/bt-pairing-pin", body, resp, sizeof(resp), 3000);
            if (st == 200) usleep(300 * 1000);
            break;
        case RF_BTP_OP_PIN_CANCEL:
            st = http_request_local(DAEMON_PORT, "POST", "/api/bt-pairing-pin", "{\"cancel\":true}", resp, sizeof(resp), 3000);
            break;
        default:
            break;
    }

    char addr[18] = "", name[64] = "";
    uint8_t code;
    uint16_t left = 0;
    if (st != 200) {
        code = st == 503 ? RF_BTP_NO_BT : RF_BTP_FAILED;
        /* a PIN the host no longer waits for (409) is not an error worth a red screen */
        if (job.op == RF_BTP_OP_PIN && st == 409) code = RF_BTP_OPEN;
    } else {
        char *txt = read_status_file();
        pthread_mutex_lock(&s_lock);
        long long now = monotonic_s();
        int ended_early = s_n_before >= 0 && !s_stopped && now < s_open_until - 2;
        code = rf_btpair_status_from_json(txt, (const char (*)[18])s_before, s_n_before, ended_early,
                                          addr, sizeof(addr), name, sizeof(name));
        if (code == RF_BTP_OPEN && s_open_until > now) left = (uint16_t)(s_open_until - now);
        if (code == RF_BTP_PAIRED) s_n_before = -1; /* reported: the next query shows the state as it is */
        pthread_mutex_unlock(&s_lock);
        free(txt);
    }
    if (job.op != RF_BTP_OP_QUERY || code != RF_BTP_OPEN) {
        printf("[*] Bluetooth pairing from slot %d: op %d -> HTTP %d, status 0x%02X%s%s\n", job.slot, job.op, st, code,
               addr[0] ? " host " : "", addr);
    }
    send_status(job.slot, job.op, code, left, addr, name, 1);
    return NULL;
}

typedef struct {
    uint8_t slot;
    uint8_t p[25];
} btprompt_job_t;

static void *btprompt_worker(void *arg) {
    btprompt_job_t *job = arg;
    rf_frame_t f;
    rf_build_frame(&f, job->slot, RF_MSG_BT_PAIR_STATUS, ++g_tx_seq, RF_FLAG_ACK_REQ, job->p, 25);
    int ok = 0;
    /* Paced as rf_wake_remote(): the remote's own polls carry the Hub's frames, so one can take
     * longer than 300 ms to go out, and tries sent back to back fill the CC2544's queue (NAK 0x09) */
    for (int attempt = 0; attempt < 6 && !ok; attempt++) {
        if (attempt) usleep(150000);
        ok = rf_send_frame_acked(&f, 700) == 0;
    }
    printf("[*] Bluetooth pairing prompt to slot %d: %s\n", job->slot, ok ? "acknowledged" : "no ACK");
    free(job);
    return NULL;
}

int rf_btpair_prompt(int slot, const char *dev_id, const char *name, uint8_t profile) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) {
        slot = 0;
        uint64_t best = 0;
        for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
            const paired_remote_t *r = &g_paired_remotes[i];
            if (!r->active || !r->heard || !(g_remote_versions[i].caps & RF_CAP_BT_PAIRING)) continue;
            if (!slot || r->last_seen_ms > best) { slot = i + 1; best = r->last_seen_ms; }
        }
        if (!slot) return -1;
    }
    btprompt_job_t *job = calloc(1, sizeof(*job));
    if (!job) return -1;
    job->slot = (uint8_t)slot;
    job->p[0] = RF_BTP_PROMPT;
    job->p[1] = profile;
    if (dev_id) memcpy(&job->p[4], dev_id, strnlen(dev_id, 6));
    if (name) memcpy(&job->p[RF_BTP_NAME_OFF], name, strnlen(name, RF_BTP_NAME_LEN));
    pthread_t th;
    if (rf_create_thread(&th, 64 * 1024, btprompt_worker, job) != 0) {
        free(job);
        return -1;
    }
    pthread_detach(th);
    return slot;
}

void rf_btpair_request(const rf_frame_t *f) {
    uint8_t slot = frame_slot(f);
    btpair_job_t *job = calloc(1, sizeof(*job));
    if (!job) {
        send_status(slot, f->payload[0], RF_BTP_FAILED, 0, NULL, NULL, 0);
        return;
    }
    job->slot = slot;
    job->op = f->payload[0];
    job->profile = f->payload[1];
    if (job->op == RF_BTP_OP_PIN) {
        memcpy(job->pin, &f->payload[2], 16);
        for (char *c = job->pin; *c; c++) {
            if (*c < '0' || *c > '9') { job->op = 0xFF; break; }
        }
        if (!job->pin[0]) job->op = 0xFF;
    } else {
        memcpy(job->dev, &f->payload[2], 8);
    }
    if (job->op > RF_BTP_OP_PIN_CANCEL) {
        send_status(slot, f->payload[0], RF_BTP_FAILED, 0, NULL, NULL, 0);
        free(job);
        return;
    }
    pthread_t th;
    if (rf_create_thread(&th, 64 * 1024, btpair_worker, job) == 0) {
        pthread_detach(th);
    } else {
        send_status(slot, job->op, RF_BTP_FAILED, 0, NULL, NULL, 0);
        free(job);
    }
}
