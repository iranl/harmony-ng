/* The reported state of commands on the remotes' screens (RF_MSG_UI_STATE): rf_cmdstate.h. */
#define _GNU_SOURCE
#include "rf_cmdstate.h"
#include "rf_spi.h"
#include "device_state.h" /* DEVICE_STATE_CMD_FILE */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The state file is read by its size, up to this: 96 devices of 24 commands at under 100 bytes a
 * line are about 220 KB */
#define CMDSTATE_FILE_MAX (256 * 1024)
#define CMDSTATE_TARGETS_DIR "/data/harmony"  /* rf_ui_targets_<slot>.txt */

/* ── target lists ── */

int rf_ui_targets_add(rf_ui_targets_t *l, uint8_t kind, uint8_t a, uint8_t b, const char *dev, const char *cmd) {
    if (!l || !dev || !cmd || !dev[0] || !cmd[0]) return -1;
    if (strlen(dev) >= sizeof(l->t[0].dev) || strlen(cmd) >= sizeof(l->t[0].cmd)) return -1;
    if (strchr(dev, '\t') || strchr(dev, '\n') || strchr(cmd, '\t') || strchr(cmd, '\n')) return -1;
    if (l->n >= RF_CMDSTATE_MAX_TARGETS) return -1;
    if (!l->t) {
        l->t = (rf_ui_target_t *)calloc(RF_CMDSTATE_MAX_TARGETS, sizeof(rf_ui_target_t));
        if (!l->t) return -1;
    }
    rf_ui_target_t *t = &l->t[l->n++];
    t->kind = kind;
    t->a = a;
    t->b = b;
    snprintf(t->dev, sizeof(t->dev), "%s", dev);
    snprintf(t->cmd, sizeof(t->cmd), "%s", cmd);
    return 0;
}

void rf_ui_targets_free(rf_ui_targets_t *l) {
    if (!l) return;
    free(l->t);
    l->t = NULL;
    l->n = 0;
}

/* ── the state file ── */

uint8_t rf_cmdstate_lookup(const char *text, const char *dev, const char *cmd, uint8_t *level) {
    if (level) *level = RF_UI_LEVEL_NONE;
    if (!text || !dev || !cmd) return RF_UI_STATE_UNKNOWN;
    size_t dl = strlen(dev), cl = strlen(cmd);
    const char *p = text;
    while (*p) {
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        /* "<device>\t<power>\t<level>\t<name>" */
        if (len > dl && strncmp(p, dev, dl) == 0 && p[dl] == '\t') {
            const char *q = p + dl + 1;
            char *e1 = NULL, *e2 = NULL;
            long pw = strtol(q, &e1, 10);
            if (e1 && *e1 == '\t') {
                long lv = strtol(e1 + 1, &e2, 10);
                if (e2 && *e2 == '\t') {
                    const char *name = e2 + 1;
                    size_t nl = (size_t)((p + len) - name);
                    if (nl == cl && strncmp(name, cmd, cl) == 0) {
                        uint8_t code = pw == 2 ? RF_UI_STATE_ON : pw == 1 ? RF_UI_STATE_OFF : RF_UI_STATE_UNKNOWN;
                        if (level && code != RF_UI_STATE_UNKNOWN && lv >= 0 && lv <= 100) *level = (uint8_t)lv;
                        return code;
                    }
                }
            }
        }
        if (!end) break;
        p = end + 1;
    }
    return RF_UI_STATE_UNKNOWN;
}

/* ── per slot ── */

typedef struct {
    uint8_t state, level;
} ui_val_t;

/* What the remote shows for a target, as far as the Hub knows */
typedef struct {
    ui_val_t v;               /* the last value it acknowledged */
    uint8_t unsure;           /* a later value was sent and not acknowledged: the remote may have
                                 taken it (only the ACK was lost), so the next one always goes */
} ui_sent_t;

typedef struct {
    rf_ui_target_t *t;        /* the targets of the config the remote holds; NULL: none known */
    int n;
    uint8_t ver;              /* that config's version */
    unsigned gen;             /* new for every target list: a send for an older list is dropped */
    ui_sent_t *sent;          /* per target */
    int kick;                 /* send what differs */
    int inflight;
    int loaded;               /* the flash copy was tried once */
} slot_ui_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *s_state_path = DEVICE_STATE_CMD_FILE;
static const char *s_targets_dir = CMDSTATE_TARGETS_DIR;
static char *s_text;                                   /* the state file as last read */
static slot_ui_t s_slot[MAX_PAIRED_REMOTES + 1];

static void slot_clear_locked(slot_ui_t *s) {
    free(s->t);
    free(s->sent);
    memset(s, 0, sizeof(*s));
}

void rf_cmdstate_set_files(const char *state_file, const char *targets_dir) {
    pthread_mutex_lock(&s_lock);
    s_state_path = state_file ? state_file : DEVICE_STATE_CMD_FILE;
    s_targets_dir = targets_dir ? targets_dir : CMDSTATE_TARGETS_DIR;
    free(s_text);
    s_text = NULL;
    for (int i = 0; i <= MAX_PAIRED_REMOTES; i++) {
        unsigned gen = s_slot[i].gen;
        slot_clear_locked(&s_slot[i]);
        s_slot[i].gen = gen + 1;
    }
    pthread_mutex_unlock(&s_lock);
}

static void targets_path(uint8_t slot, char *out, size_t len) {
    snprintf(out, len, "%s/rf_ui_targets_%u.txt", s_targets_dir, (unsigned)slot);
}

/* Written whole and renamed; the first line is "v<version>", then "kind a b\tdev\tcmd" */
static void save_targets_locked(uint8_t slot, const slot_ui_t *s) {
    char path[256], tmp[264];
    targets_path(slot, path, sizeof(path));
    if (!s->t || s->n == 0) {
        unlink(path);
        return;
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    int ok = fprintf(f, "v%u\n", (unsigned)s->ver) > 0;
    for (int i = 0; ok && i < s->n; i++) {
        ok = fprintf(f, "%u %u %u\t%s\t%s\n", s->t[i].kind, s->t[i].a, s->t[i].b, s->t[i].dev, s->t[i].cmd) > 0;
    }
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, path) != 0) unlink(tmp);
}

/* The flash copy, when it belongs to the config version the remote reports */
static void load_targets_locked(uint8_t slot, slot_ui_t *s) {
    s->loaded = 1;
    char path[256];
    targets_path(slot, path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[160];
    unsigned ver = 0;
    rf_ui_targets_t l = {0};
    if (fgets(line, sizeof(line), f) && sscanf(line, "v%u", &ver) == 1) {
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\n")] = '\0';
            unsigned k, a, b;
            char *t1 = strchr(line, '\t');
            char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
            if (!t2 || sscanf(line, "%u %u %u", &k, &a, &b) != 3 || a > 255 || b > 255) continue;
            *t1 = *t2 = '\0';
            rf_ui_targets_add(&l, (uint8_t)k, (uint8_t)a, (uint8_t)b, t1 + 1, t2 + 1);
        }
    }
    fclose(f);
    if (l.n > 0 && ver == g_remote_versions[slot - 1].config_version) {
        s->t = l.t;
        s->n = l.n;
        s->ver = (uint8_t)ver;
        s->sent = (ui_sent_t *)calloc((size_t)l.n, sizeof(ui_sent_t));
        /* the remote may still draw what it got before the Hub restarted */
        for (int i = 0; s->sent && i < l.n; i++) s->sent[i].unsure = 1;
        s->gen++;
        s->kick = 1;
        if (!s->sent) {
            free(s->t);
            s->t = NULL;
            s->n = 0;
        }
        printf("[*] UI state: %d targets of config v%u for slot %u from flash\n", s->n, ver, (unsigned)slot);
    } else {
        rf_ui_targets_free(&l);
    }
}

void rf_cmdstate_set_targets(uint8_t slot, uint8_t ver, const rf_ui_targets_t *l) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_lock);
    slot_ui_t *s = &s_slot[slot];
    unsigned gen = s->gen;
    slot_clear_locked(s);
    s->gen = gen + 1;
    s->loaded = 1;
    s->ver = ver;
    if (l && l->n > 0) {
        s->t = (rf_ui_target_t *)malloc((size_t)l->n * sizeof(rf_ui_target_t));
        s->sent = (ui_sent_t *)calloc((size_t)l->n, sizeof(ui_sent_t)); /* a new config draws nothing */
        if (s->t && s->sent) {
            memcpy(s->t, l->t, (size_t)l->n * sizeof(rf_ui_target_t));
            s->n = l->n;
        } else {
            free(s->t);
            free(s->sent);
            s->t = NULL;
            s->sent = NULL;
        }
    }
    save_targets_locked(slot, s);
    s->kick = 1;
    pthread_mutex_unlock(&s_lock);
    if (l && l->n > 0) printf("[*] UI state: %d targets for slot %u (config v%u)\n", l->n, (unsigned)slot, (unsigned)ver);
}

static int slot_shows_state(int slot) {
    return g_paired_remotes[slot - 1].active && (g_remote_versions[slot - 1].caps & RF_CAP_UI_STATE);
}

typedef struct {
    uint8_t slot, ver;
    unsigned gen;
    int n;
    int idx[RF_CMDSTATE_MAX_TARGETS];   /* target index of each item */
    ui_val_t val[RF_CMDSTATE_MAX_TARGETS];
    uint8_t kind[RF_CMDSTATE_MAX_TARGETS], a[RF_CMDSTATE_MAX_TARGETS], b[RF_CMDSTATE_MAX_TARGETS];
} send_job_t;

static int send_items(const send_job_t *job, int from, int count) {
    uint8_t p[25] = {0};
    p[0] = job->ver;
    p[1] = (uint8_t)count;
    for (int k = 0; k < count; k++) {
        uint8_t *it = &p[2 + k * RF_UI_STATE_ITEM_LEN];
        it[0] = job->kind[from + k];
        it[1] = job->a[from + k];
        it[2] = job->b[from + k];
        it[3] = job->val[from + k].state;
        it[4] = job->val[from + k].level;
    }
    rf_frame_t f;
    rf_build_frame(&f, job->slot, RF_MSG_UI_STATE, ++g_tx_seq, RF_FLAG_ACK_REQ, p,
                   (uint8_t)(2 + count * RF_UI_STATE_ITEM_LEN));
    for (int attempt = 0; attempt < 3; attempt++) {
        if (rf_send_frame_acked(&f, 300) == 0) return 0;
    }
    return -1;
}

static void *send_worker(void *arg) {
    send_job_t *job = (send_job_t *)arg;
    int done = 0;
    while (done < job->n) {
        int count = job->n - done;
        if (count > RF_UI_STATE_ITEMS_MAX) count = RF_UI_STATE_ITEMS_MAX;
        slot_ui_t *s = &s_slot[job->slot];
        pthread_mutex_lock(&s_lock);
        int current = s->gen == job->gen && s->sent;
        for (int k = done; current && k < done + count; k++) s->sent[job->idx[k]].unsure = 1;
        pthread_mutex_unlock(&s_lock);
        if (!current) break; /* another config, or the remote restarted: the next dispatch sends */
        if (send_items(job, done, count) != 0) break;
        pthread_mutex_lock(&s_lock);
        if (s->gen == job->gen && s->sent) {
            for (int k = done; k < done + count; k++) {
                s->sent[job->idx[k]].v = job->val[k];
                s->sent[job->idx[k]].unsure = 0;
            }
        }
        pthread_mutex_unlock(&s_lock);
        done += count;
    }
    printf("[*] UI state to slot %u: %d of %d changes%s\n", (unsigned)job->slot, done, job->n,
           done == job->n ? "" : " (not acknowledged, again when the remote is heard)");
    pthread_mutex_lock(&s_lock);
    s_slot[job->slot].inflight = 0;
    pthread_mutex_unlock(&s_lock);
    free(job);
    return NULL;
}

/* Starts the sends the kicked slots need; s_lock held */
static void dispatch_locked(void) {
    for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        slot_ui_t *s = &s_slot[slot];
        if (!s->kick || s->inflight) continue;
        if (!slot_shows_state(slot)) continue; /* kept kicked: sent once the remote says it can */
        if (!s->loaded) load_targets_locked((uint8_t)slot, s);
        s->kick = 0;
        if (!s->t || !s->n) continue;
        if (s->ver != g_remote_versions[slot - 1].config_version) continue; /* a push will follow */
        send_job_t *job = NULL;
        for (int i = 0; i < s->n; i++) {
            ui_val_t v;
            v.state = rf_cmdstate_lookup(s_text, s->t[i].dev, s->t[i].cmd, &v.level);
            if (v.state == RF_UI_STATE_UNKNOWN) v.level = RF_UI_LEVEL_NONE;
            /* unknown is unknown whatever level was kept with it (calloc'd: 0) */
            const ui_sent_t *was = &s->sent[i];
            if (!was->unsure && v.state == was->v.state &&
                (v.state == RF_UI_STATE_UNKNOWN || v.level == was->v.level)) continue;
            if (!job && !(job = (send_job_t *)calloc(1, sizeof(*job)))) break;
            job->idx[job->n] = i;
            job->val[job->n] = v;
            job->kind[job->n] = s->t[i].kind;
            job->a[job->n] = s->t[i].a;
            job->b[job->n] = s->t[i].b;
            job->n++;
        }
        if (!job) continue;
        job->slot = (uint8_t)slot;
        job->ver = s->ver;
        job->gen = s->gen;
        pthread_t th;
        if (rf_create_thread(&th, 64 * 1024, send_worker, job) == 0) {
            s->inflight = 1;
            pthread_detach(th);
        } else {
            free(job);
            s->kick = 1;
        }
    }
}

/* The state file whole; NULL when it is missing (nothing reported: every state unknown) */
static char *read_state_file(void) {
    FILE *f = fopen(s_state_path, "r");
    if (!f) return NULL;
    /* hub_daemon renames a new file into place, so the open one keeps its size */
    struct stat st;
    size_t size = fstat(fileno(f), &st) == 0 && st.st_size > 0 ? (size_t)st.st_size : 0;
    if (size > CMDSTATE_FILE_MAX) size = CMDSTATE_FILE_MAX;
    char *buf = (char *)malloc(size + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, size, f);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

void rf_cmdstate_poll(void) {
    char *text = read_state_file();
    pthread_mutex_lock(&s_lock);
    int changed = (text == NULL) != (s_text == NULL) || (text && strcmp(text, s_text) != 0);
    if (changed) {
        free(s_text);
        s_text = text;
        text = NULL;
        for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) s_slot[slot].kick = 1;
    }
    dispatch_locked();
    pthread_mutex_unlock(&s_lock);
    free(text);
}

void rf_cmdstate_remote_heard(uint8_t slot, int restarted) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_lock);
    slot_ui_t *s = &s_slot[slot];
    if (restarted && s->sent && s->n > 0) {
        /* a remote that started draws nothing; a value under way (unsure) may still reach it */
        for (int i = 0; i < s->n; i++) memset(&s->sent[i].v, 0, sizeof(s->sent[i].v));
        s->gen++;                                              /* a send under way says nothing now */
    }
    s->kick = 1;
    dispatch_locked();
    pthread_mutex_unlock(&s_lock);
}
