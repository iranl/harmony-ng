/*
 * The Hub's Wi-Fi network: build, test, save (see wifi_config.h).
 *
 * Moved here from hub_network_util.c (the test) and http_api_network.c (the file text and the
 * save), so hub_daemon and hub_util use one implementation. Files go through
 * write_file_content() / read_file_text_alloc() (http_util.c) and atomic_file_write_pair()
 * (atomic_file.h).
 */
#include "wifi_config.h"
#include "wpa_conf.h"
#include "http_util.h"
#include "atomic_file.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

const char *wifi_config_path(const char *path, char *buf, size_t len) {
#ifdef TEST_HARNESS
    const char *root = getenv("HARMONY_WIFI_ROOT");
    if (root && root[0] && buf && len) {
        snprintf(buf, len, "%s%s", root, path);
        return buf;
    }
#endif
    (void)buf;
    (void)len;
    return path;
}

int wifi_config_has_sae(void) {
    char buf[256];
    return access(wifi_config_path(WIFI_SAE_MARK_PATH, buf, sizeof(buf)), F_OK) == 0;
}

/* 0, or -1 when buf is too small */
static int wifi_append_country(char *buf, size_t len, const char *country) {
    char cc[8] = {0};
    if (country) {
        if (!wifi_country_valid(country)) return -1;
        if (country[0] && strcmp(country, "00") != 0) snprintf(cc, sizeof(cc), "%s", country);
    } else {
        if (wifi_config_get_country(cc, sizeof(cc)) != 0) return -1;
    }
    if (!cc[0]) return 0;
    char copy[1024];
    if (strlen(buf) + 16 >= sizeof(copy) || strlen(buf) + 16 >= len) return -1;
    snprintf(copy, sizeof(copy), "%s", buf);
    const char *uc = strstr(copy, "update_config=1\n");
    if (!uc) return -1;
    size_t cut = (size_t)(uc - copy) + 16;
    int n = snprintf(buf, len, "%.*scountry=%s\n%s", (int)cut, copy, cc, copy + cut);
    return (n < 0 || (size_t)n >= len) ? -1 : 0;
}

int wifi_config_text(char *buf, size_t len, const char *ssid, const char *psk, int is_open, int hidden) {
    if (!buf || !len || !ssid) return -1;
    int n;
    /* written as given: wpa_supplicant reads a quoted value without escapes (see wpa_conf.h) */
    if (is_open) {
        n = snprintf(buf, len,
            "ctrl_interface=/var/run/wpa_supplicant\n"
            "update_config=1\n\n"
            "network={\n"
            "\tssid=\"%s\"\n"
            "\tkey_mgmt=NONE\n"
            "%s"
            "}\n",
            ssid, hidden ? "\tscan_ssid=1\n" : "");
    } else {
        const char *p = psk ? psk : "";
        /* WPA3-Personal (SAE) next to WPA2 when wpa_supplicant has it: it picks what the network
         * offers. SAE needs the pass phrase (a 64-hex PSK stays WPA2); PMF optional (WPA3 needs
         * it, WPA2 networks without it still connect); sae_pwe=2: hunting-and-pecking and
         * hash-to-element (WPA3-only networks may require the latter). A wpa_supplicant without
         * SAE refuses the whole file for key_mgmt=SAE, hence the check. */
        int sae = wpa_psk_quote(p)[0] && wifi_config_has_sae();
        n = snprintf(buf, len,
            "ctrl_interface=/var/run/wpa_supplicant\n"
            "update_config=1\n"
            "%s\n"
            "network={\n"
            "\tssid=\"%s\"\n"
            "\tpsk=%s%s%s\n"
            "%s"
            "%s"
            "}\n",
            sae ? "sae_pwe=2\n" : "",
            ssid, wpa_psk_quote(p), p, wpa_psk_quote(p),
            sae ? "\tkey_mgmt=WPA-PSK WPA-PSK-SHA256 SAE\n\tieee80211w=1\n" : "",
            hidden ? "\tscan_ssid=1\n" : "");
    }
    return (n < 0 || (size_t)n >= len) ? -1 : 0;
}

/* ---- the previous networks, kept as fallbacks ---- */

/* One network={...} block of a wpa_supplicant file: its lines (without the braces), its SSID,
 * priority and band tag. wpa_supplicant writes the closing brace on a line of its own, and a
 * value with a brace in it is never the whole line. */
struct wifi_block {
    const char *body;
    size_t body_len;
    int prio;
    int band;
    int open; /* key_mgmt=NONE: no key (open, or WEP) */
    int sae;  /* key_mgmt lists SAE (WPA3-Personal) */
    unsigned char ssid[32];
    int ssid_len; /* -1: no ssid line */
};

#define WIFI_MAX_BLOCKS 8

static int wifi_hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int wifi_line_is(const char *l, const char *e, const char *key) {
    size_t k = strlen(key);
    return (size_t)(e - l) >= k && memcmp(l, key, k) == 0;
}

/* ssid="text" (as typed) or ssid=6869 (hex, how wpa_supplicant writes other bytes) */
static void wifi_block_ssid(struct wifi_block *b, const char *v, const char *e) {
    int n = 0;
    if (v < e && *v == '"') {
        /* up to the last quote of the line, as wpa_supplicant reads it (the name may hold quotes) */
        const char *start = v + 1, *q = e;
        while (q > start && q[-1] != '"') q--;
        const char *end = q > start ? q - 1 : e;
        for (v = start; v < end && n < 32; v++) b->ssid[n++] = (unsigned char)*v;
    } else {
        for (; v + 1 < e && n < 32; v += 2) {
            int hi = wifi_hex(v[0]), lo = wifi_hex(v[1]);
            if (hi < 0 || lo < 0) break;
            b->ssid[n++] = (unsigned char)(hi << 4 | lo);
        }
    }
    b->ssid_len = n;
}

static int wifi_blocks(const char *text, struct wifi_block *bl, int max) {
    int n = 0;
    struct wifi_block *cur = NULL;
    for (const char *p = text; p && *p;) {
        const char *nl = strchr(p, '\n');
        const char *next = nl ? nl + 1 : p + strlen(p);
        const char *l = p, *e = nl ? nl : next;
        while (l < e && (*l == ' ' || *l == '\t')) l++;
        while (e > l && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) e--;
        if (!cur) {
            if (e - l == 9 && memcmp(l, "network={", 9) == 0 && n < max) {
                cur = &bl[n];
                memset(cur, 0, sizeof(*cur));
                cur->body = next;
                cur->ssid_len = -1;
            }
        } else if (e - l == 1 && *l == '}') {
            cur->body_len = (size_t)(p - cur->body);
            n++;
            cur = NULL;
        } else if (wifi_line_is(l, e, "ssid=")) {
            wifi_block_ssid(cur, l + 5, e);
        } else if (wifi_line_is(l, e, "priority=")) {
            cur->prio = atoi(l + 9);
        } else if (wifi_line_is(l, e, "id_str=\"" WIFI_BAND_TAG_24 "\"")) {
            cur->band = WIFI_BAND_24;
        } else if (wifi_line_is(l, e, "id_str=\"" WIFI_BAND_TAG_5 "\"")) {
            cur->band = WIFI_BAND_5;
        } else if (e - l == 13 && memcmp(l, "key_mgmt=NONE", 13) == 0) {
            cur->open = 1;
        } else if (wifi_line_is(l, e, "key_mgmt=")) {
            for (const char *t = l + 9; t + 3 <= e; t++)
                if (memcmp(t, "SAE", 3) == 0) cur->sae = 1;
        }
        p = next;
    }
    return n; /* a block without its closing brace is left out */
}

static int wifi_same_ssid(const struct wifi_block *a, const struct wifi_block *b) {
    return a->ssid_len >= 0 && a->ssid_len == b->ssid_len && memcmp(a->ssid, b->ssid, (size_t)a->ssid_len) == 0;
}

static int wifi_put(char *out, size_t len, size_t *pos, const char *s, size_t n) {
    if (*pos + n >= len) return -1;
    memcpy(out + *pos, s, n);
    *pos += n;
    out[*pos] = '\0';
    return 0;
}

/* the block's lines without its old priority and tag, then the new ones */
static int wifi_put_block(char *out, size_t len, size_t *pos, const struct wifi_block *b, int prio) {
    if (wifi_put(out, len, pos, "network={\n", 10) != 0) return -1;
    const char *end = b->body + b->body_len;
    for (const char *p = b->body; p < end;) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *next = nl ? nl + 1 : end;
        const char *l = p;
        while (l < next && (*l == ' ' || *l == '\t')) l++;
        if (!wifi_line_is(l, next, "priority=") && !wifi_line_is(l, next, "id_str=")) {
            if (wifi_put(out, len, pos, p, (size_t)(next - p)) != 0) return -1;
            if (!nl && wifi_put(out, len, pos, "\n", 1) != 0) return -1;
        }
        p = next;
    }
    const char *tag = b->band == WIFI_BAND_24 ? WIFI_BAND_TAG_24 : b->band == WIFI_BAND_5 ? WIFI_BAND_TAG_5 : NULL;
    char tail[64];
    int n = tag ? snprintf(tail, sizeof(tail), "\tpriority=%d\n\tid_str=\"%s\"\n}\n", prio, tag)
                : snprintf(tail, sizeof(tail), "\tpriority=%d\n}\n", prio);
    return wifi_put(out, len, pos, tail, (size_t)n);
}

/* highest priority first, file order among equals (the order wpa_supplicant prefers them in) */
static void wifi_order(const struct wifi_block *pb, int pn, int *order) {
    for (int i = 0; i < pn; i++) {
        int j = i;
        while (j > 0 && pb[order[j - 1]].prio < pb[i].prio) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }
}

/* 1 when the block's SSID is these bytes (a name as given in a request) */
static int wifi_ssid_is(const struct wifi_block *b, const char *text) {
    return text && text[0] && b->ssid_len == (int)strlen(text) && memcmp(b->ssid, text, (size_t)b->ssid_len) == 0;
}

/* The block's SSID as wpa_supplicant prints it in wpa_cli's status and list_networks
 * (wpa_ssid_txt(), printf_encode()): \" \\ \e \n \r \t, \xHH for every other byte outside
 * 32..126. out needs 4 x 32 + 1 bytes. */
static void wifi_ssid_txt(const struct wifi_block *b, char *out, size_t len) {
    size_t o = 0;
    out[0] = '\0';
    for (int i = 0; i < b->ssid_len && o + 5 <= len; i++) {
        unsigned char c = b->ssid[i];
        const char *esc = c == '"' ? "\\\"" : c == '\\' ? "\\\\" : c == 0x1b ? "\\e" : c == '\n' ? "\\n"
                        : c == '\r' ? "\\r" : c == '\t' ? "\\t" : NULL;
        if (esc) o += (size_t)snprintf(out + o, len - o, "%s", esc);
        else if (c >= 32 && c <= 126) out[o++] = (char)c;
        else o += (size_t)snprintf(out + o, len - o, "\\x%02x", c);
        out[o] = '\0';
    }
}

/* 1 when the block's SSID is text as wpa_cli prints it */
static int wifi_ssid_txt_is(const struct wifi_block *b, const char *text) {
    char t[4 * 32 + 1];
    if (!text || !text[0] || b->ssid_len <= 0) return 0;
    wifi_ssid_txt(b, t, sizeof(t));
    return strcmp(t, text) == 0;
}

/* The bytes of a name as wpa_cli prints it (wifi_ssid_txt() the other way) */
static void wifi_ssid_from_txt(struct wifi_block *b, const char *t) {
    memset(b, 0, sizeof(*b));
    while (*t && b->ssid_len < WIFI_SSID_MAX) {
        unsigned char c = (unsigned char)*t++;
        if (c == '\\' && *t) {
            c = (unsigned char)*t++;
            if (c == 'x') {
                int hi = wifi_hex(t[0]), lo = hi < 0 ? -1 : wifi_hex(t[1]);
                if (lo < 0) return;
                c = (unsigned char)(hi << 4 | lo);
                t += 2;
            } else {
                c = c == 'e' ? 0x1b : c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c;
            }
        }
        b->ssid[b->ssid_len++] = c;
    }
}

int wifi_config_merge(char *out, size_t len, const char *new_text, const char *prev_text, int band, const char *in_use,
                      int in_use_24) {
    struct wifi_block nb, pb[WIFI_MAX_BLOCKS];
    const char *net = new_text ? strstr(new_text, "network={") : NULL;
    if (!out || !len || !net || wifi_blocks(new_text, &nb, 1) != 1) return -1;
    nb.band = band;
    int pn = prev_text ? wifi_blocks(prev_text, pb, WIFI_MAX_BLOCKS) : 0;
    /* the network the built-in radio is on is a 2.4 GHz one, tagged or not */
    for (int i = 0; i < pn; i++)
        if (in_use_24 && !pb[i].band && wifi_ssid_txt_is(&pb[i], in_use)) pb[i].band = WIFI_BAND_24;
    int order[WIFI_MAX_BLOCKS];
    wifi_order(pb, pn, order);
    /* the network used before (the one the Hub is on, else the one of highest priority), and a
     * 2.4 GHz one when neither of the two is (the built-in radio has 2.4 GHz only: without the
     * USB adapter the Hub can join no other). Never an open network: the Hub would join any open
     * network of that name later (and, with scan_ssid=1, names it in its probe requests), with
     * nothing in the UI saying it is still stored. */
    int keep[2], k = 0;
    for (int pass = 0; pass < 2 && !k; pass++) {
        for (int o = 0; o < pn && !k; o++) {
            const struct wifi_block *b = &pb[order[o]];
            if (b->ssid_len < 0 || b->open || wifi_same_ssid(b, &nb)) continue;
            if (pass == 1 || wifi_ssid_txt_is(b, in_use)) keep[k++] = order[o];
        }
    }
    /* A network without a band tag was stored before the tags (or imported): the built-in radio
     * joined it, so it counts as 2.4 GHz when no tagged one is there. */
    if (k == 1 && band != WIFI_BAND_24 && pb[keep[0]].band != WIFI_BAND_24) {
        int pick = -1;
        for (int pass = 0; pass < 2 && pick < 0; pass++) {
            if (pass == 1 && pb[keep[0]].band == 0) break; /* the network used before is that one */
            for (int o = 0; o < pn && pick < 0; o++) {
                const struct wifi_block *b = &pb[order[o]];
                if (order[o] == keep[0] || b->ssid_len < 0 || b->open || wifi_same_ssid(b, &nb)) continue;
                if (b->band == (pass == 0 ? WIFI_BAND_24 : 0)) pick = order[o];
            }
        }
        if (pick >= 0) keep[k++] = pick;
    }
    size_t pos = 0;
    out[0] = '\0';
    /* the header is the new network's; sae_pwe=2 (hunting-and-pecking and hash-to-element) also
     * when only a fallback lists SAE: wpa_supplicant 2.11 defaults to hunting-and-pecking only,
     * and a WPA3 network that requires hash-to-element could not be joined */
    size_t hl = (size_t)(net - new_text);
    int need_pwe = 0;
    for (int i = 0; i < k; i++) need_pwe |= pb[keep[i]].sae;
    const char *uc = strstr(new_text, "update_config=1\n");
    if (need_pwe && !strstr(new_text, "sae_pwe=") && uc && uc < net) {
        size_t cut = (size_t)(uc - new_text) + 16;
        if (wifi_put(out, len, &pos, new_text, cut) != 0 || wifi_put(out, len, &pos, "sae_pwe=2\n", 10) != 0 ||
            wifi_put(out, len, &pos, new_text + cut, hl - cut) != 0)
            return -1;
    } else if (wifi_put(out, len, &pos, new_text, hl) != 0) {
        return -1;
    }
    if (wifi_put_block(out, len, &pos, &nb, k + 1) != 0) return -1;
    for (int i = 0; i < k; i++) {
        if (wifi_put(out, len, &pos, "\n", 1) != 0 || wifi_put_block(out, len, &pos, &pb[keep[i]], k - i) != 0) return -1;
    }
    return 0;
}

/* new_text's network in text: its band tag (0 = stored without one), -1 when it is not there */
static int wifi_file_band(const char *text, const char *new_text) {
    struct wifi_block nb, pb[WIFI_MAX_BLOCKS];
    if (!text || wifi_blocks(new_text, &nb, 1) != 1) return -1;
    int pn = wifi_blocks(text, pb, WIFI_MAX_BLOCKS);
    for (int i = 0; i < pn; i++)
        if (wifi_same_ssid(&pb[i], &nb)) return pb[i].band;
    return -1;
}

/* The band to tag new_text's network with when the link did not tell (stored = wifi_file_band()):
 * without the adapter 2.4 GHz; through it, the stored tag, and for a network not stored yet 5 GHz.
 * The merge reads "no tag" as "stored before the tags, so 2.4 GHz": a new block written without
 * a tag through the adapter would take that slot. An untagged network saved again keeps none. */
static int wifi_band_unknown(int stored, int adapter) {
    if (stored > 0) return stored;
    if (!adapter) return WIFI_BAND_24;
    return stored < 0 ? WIFI_BAND_5 : 0;
}

/* without a USB Wi-Fi adapter (build/kernel6/rc.sh) ath0 is the Hub's own radio: 2.4 GHz */
static int wifi_usb_adapter_in_use(void) {
    char abuf[256];
    return access(wifi_config_path(WIFI_ADAPTER_MARK_PATH, abuf, sizeof(abuf)), F_OK) == 0;
}

/* The network the Hub is on (link up), as wpa_cli prints it: copied to out (empty otherwise).
 * 1 when that is the built-in radio's (no USB adapter), so a 2.4 GHz one. */
static int wifi_in_use(char *out, size_t len) {
    out[0] = '\0';
    struct wifi_status st;
    wifi_config_status(&st);
    if (st.completed) snprintf(out, len, "%s", st.ssid);
    return out[0] && !wifi_usb_adapter_in_use();
}

/* ---- one test at a time, across processes ---- */

/* The lock is a kernel lock (flock) on a file in /tmp, never the file itself: the kernel drops it
 * when the holder exits or is killed, so there is no stale holder to detect and no moment where
 * the file exists but its owner is unknown. Two threads of hub_daemon open the file separately,
 * so they exclude each other too. The file stays; only the lock comes and goes. */
static int g_wifi_lock_fd = -1;

/* 1 = taken (release it), 0 = no lock file possible (run anyway), -1 = another test runs */
static int wifi_lock_take(void) {
    char pbuf[256];
    const char *path = wifi_config_path(WIFI_LOCK_PATH, pbuf, sizeof(pbuf));
    int fd = open(path, O_CREAT | O_RDWR, 0644);
    if (fd < 0) return 0;
    /* close-on-exec: a helper started with system() during the test would keep the lock */
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int busy = (errno == EWOULDBLOCK || errno == EAGAIN);
        close(fd);
        return busy ? -1 : 0;
    }
    g_wifi_lock_fd = fd;
    return 1;
}

static void wifi_lock_release(int taken) {
    if (taken != 1 || g_wifi_lock_fd < 0) return;
    int fd = g_wifi_lock_fd;
    g_wifi_lock_fd = -1; /* before the close: once it is closed another thread may take the lock */
    close(fd); /* drops the lock */
}

static int wifi_wait_seconds(void) {
#ifdef TEST_HARNESS
    const char *w = getenv("HARMONY_WIFI_TEST_WAIT");
    if (w && atoi(w) > 0) return atoi(w);
#endif
    return 12;
}

/* A shell command in a child that keeps none of the caller's descriptors (hub_daemon's
 * listening sockets must not stay open in a wpa_supplicant started here); waits for the shell
 * only, not for what it starts in the background. */
static void wifi_run_detached(const char *cmd) {
    pid_t pid = fork();
    if (pid == 0) {
        for (int fd = 3; fd < 1024; fd++) close(fd);
        setsid();
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) {
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
        }
    }
}

static void wifi_cli(const char *args) {
    char pbuf[256], cmd[400];
    snprintf(cmd, sizeof(cmd), "%s -i ath0 %s >/dev/null 2>&1", wifi_config_path(WIFI_CLI_PATH, pbuf, sizeof(pbuf)), args);
    system(cmd);
}

/* wpa_supplicant answers on ath0's control socket */
static int wifi_supplicant_running(const char *cli) {
    char cmd[400];
    snprintf(cmd, sizeof(cmd), "%s -i ath0 ping 2>/dev/null", cli);
    FILE *f = popen(cmd, "r");
    if (!f) return -1;
    char buf[32] = {0};
    int ok = fgets(buf, sizeof(buf), f) != NULL && strstr(buf, "PONG") != NULL;
    pclose(f);
    return ok;
}

/* Starts wpa_supplicant on ath0 with conf, the way rcS.local and network_manager.sh do (the
 * station interface is created first when it is missing) */
static void wifi_start_supplicant(const char *conf) {
    char wl[256], ifc[256], sup[256], cmd[1536];
    snprintf(cmd, sizeof(cmd),
             "%s ath0 >/dev/null 2>&1 || %s ath0 create wlandev wifi0 wlanmode sta >/dev/null 2>&1; "
             "%s ath0 up >/dev/null 2>&1; %s -s -iath0 -c %s >/dev/null 2>&1 &",
             wifi_config_path(WIFI_IFCONFIG_PATH, ifc, sizeof(ifc)),
             wifi_config_path(WIFI_WLANCONFIG_PATH, wl, sizeof(wl)),
             ifc, wifi_config_path(WIFI_SUPPLICANT_PATH, sup, sizeof(sup)), conf);
    wifi_run_detached(cmd);
}

/* ---- the previous files, kept on flash while a test runs ---- */

struct wifi_prev {
    char *conf;          /* NULL: the file did not exist */
    size_t conf_len;
    char *ath0;
    size_t ath0_len;
};

static void wifi_prev_free(struct wifi_prev *p) {
    free(p->conf);
    free(p->ath0);
    memset(p, 0, sizeof(*p));
}

/* One file: 0 with its text (NULL when it does not exist), -1 when it exists but cannot be
 * read (a test would lose it) */
static int wifi_prev_file(const char *path, char **text, size_t *len) {
    *text = read_file_text_alloc(path, 16384, len);
    if (*text || access(path, F_OK) != 0) return 0;
    return -1;
}

static int wifi_prev_read(struct wifi_prev *p, const char *conf, const char *ath0) {
    memset(p, 0, sizeof(*p));
    if (wifi_prev_file(conf, &p->conf, &p->conf_len) != 0 || wifi_prev_file(ath0, &p->ath0, &p->ath0_len) != 0) {
        wifi_prev_free(p);
        return -1;
    }
    return 0;
}

static void wifi_backup_remove(void) {
    char b1[256], b2[256], m[256];
    /* the mark first: without it the copies are never used */
    unlink(wifi_config_path(WIFI_TEST_MARK_PATH, m, sizeof(m)));
    unlink(wifi_config_path(WIFI_BACKUP_CONF_PATH, b1, sizeof(b1)));
    unlink(wifi_config_path(WIFI_BACKUP_ATH0_PATH, b2, sizeof(b2)));
}

/* copies first, then the mark; 0 or -1 (nothing left behind then) */
static int wifi_backup_write(const struct wifi_prev *p) {
    char b1[256], b2[256], m[256], mark[32];
    wifi_backup_remove();
    /* write_file_content: write, fsync, rename (atomic_file.h); the files are text */
    if (p->conf && write_file_content(wifi_config_path(WIFI_BACKUP_CONF_PATH, b1, sizeof(b1)), p->conf) != 0) goto fail;
    if (p->ath0 && write_file_content(wifi_config_path(WIFI_BACKUP_ATH0_PATH, b2, sizeof(b2)), p->ath0) != 0) goto fail;
    snprintf(mark, sizeof(mark), "conf=%d\nath0=%d\n", p->conf != NULL, p->ath0 != NULL);
    if (write_file_content(wifi_config_path(WIFI_TEST_MARK_PATH, m, sizeof(m)), mark) != 0) goto fail;
    return 0;
fail:
    wifi_backup_remove();
    return -1;
}

static void wifi_extract_country(const char *text, char *out, size_t len);

static void wifi_cli_set_country(const char *cli, const char *cc) {
    const char *cval = (cc && cc[0] && strcmp(cc, "00") != 0) ? cc : "00";
    char cmd[400];
    snprintf(cmd, sizeof(cmd), "%s -i ath0 set country %s >/dev/null 2>&1", cli, cval);
    (void)system(cmd);
}

/* Each file back as it was (removed when it did not exist), wpa_supplicant pointed at it, then
 * the copies removed */
static void wifi_prev_restore(const struct wifi_prev *p, const char *conf, const char *ath0) {
    char cli_buf[256], cur_cc[8] = {0}, old_cc[8] = {0};
    const char *cli = wifi_config_path(WIFI_CLI_PATH, cli_buf, sizeof(cli_buf));
    size_t cur_len = 0;
    char *cur = read_file_text_alloc(conf, 16384, &cur_len);
    if (cur) {
        wifi_extract_country(cur, cur_cc, sizeof(cur_cc));
        free(cur);
    }
    wifi_extract_country(p->conf ? p->conf : p->ath0, old_cc, sizeof(old_cc));
    if (p->conf) (void)write_file_content(conf, p->conf);
    else unlink(conf);
    if (p->ath0) (void)write_file_content(ath0, p->ath0);
    else unlink(ath0);
    if (strcmp(cur_cc, old_cc) != 0) wifi_cli_set_country(cli, old_cc);
    if (p->conf) {
        wifi_cli("reconfigure");
    } else {
        /* no file to read again: drop the candidate from the running wpa_supplicant */
        wifi_cli("remove_network all");
        wifi_cli("disconnect");
    }
    wifi_backup_remove();
}

/* with the lock held: an existing mark is from a test that did not finish */
static int wifi_recover_locked(void) {
    char m[256], b1[256], b2[256], c1[256], c2[256];
    const char *mark_path = wifi_config_path(WIFI_TEST_MARK_PATH, m, sizeof(m));
    size_t len = 0;
    char *mark = read_file_text_alloc(mark_path, 256, &len);
    if (!mark) return 0;
    int had_conf = strstr(mark, "conf=1") != NULL;
    int had_ath0 = strstr(mark, "ath0=1") != NULL;
    free(mark);
    struct wifi_prev p;
    memset(&p, 0, sizeof(p));
    if ((had_conf && !(p.conf = read_file_text_alloc(wifi_config_path(WIFI_BACKUP_CONF_PATH, b1, sizeof(b1)), 16384, &p.conf_len))) ||
        (had_ath0 && !(p.ath0 = read_file_text_alloc(wifi_config_path(WIFI_BACKUP_ATH0_PATH, b2, sizeof(b2)), 16384, &p.ath0_len)))) {
        printf("[wifi] An interrupted Wi-Fi test was found but its copies cannot be read; the Wi-Fi files stay as they are\n");
        fflush(stdout);
        wifi_prev_free(&p);
        wifi_backup_remove();
        return -1;
    }
    wifi_prev_restore(&p, wifi_config_path(WIFI_CONF_PATH, c1, sizeof(c1)),
                      wifi_config_path(WIFI_CONF_ATH0_PATH, c2, sizeof(c2)));
    wifi_prev_free(&p);
    printf("[wifi] An interrupted Wi-Fi test was undone: the previous Wi-Fi settings are back\n");
    fflush(stdout);
    return 1;
}

int wifi_config_recover(void) {
#ifdef TEST_HARNESS
    /* host builds without a test root never touch the host's /etc */
    if (!getenv("HARMONY_WIFI_ROOT")) return 0;
#endif
    int lock = wifi_lock_take();
    if (lock < 0) return 0; /* a live test: it restores the files itself */
    int rc = wifi_recover_locked();
    wifi_lock_release(lock);
    return rc;
}

static int wifi_test_run(const char *ssid, const char *psk, int is_open, int hidden, const char *country,
                        char *err_msg, size_t err_len) {
    char cli_buf[256], conf_buf[256], ath0_buf[256];
    const char *cli = wifi_config_path(WIFI_CLI_PATH, cli_buf, sizeof(cli_buf));
    const char *conf = wifi_config_path(WIFI_CONF_PATH, conf_buf, sizeof(conf_buf));
    const char *conf_ath0 = wifi_config_path(WIFI_CONF_ATH0_PATH, ath0_buf, sizeof(ath0_buf));
    char cmd[400];

#ifdef TEST_HARNESS
    /* host builds without a test root never touch the host's /etc */
    if (!getenv("HARMONY_WIFI_ROOT")) return 0;
#endif
    int running = wifi_supplicant_running(cli);
    if (running < 0) return 0;
#ifndef TEST_HARNESS
    if (running == 0 && access(cli, X_OK) != 0) return 0; /* no wpa_cli: not a Hub */
#endif
    /* a test cut short before this one: put its previous files back first */
    (void)wifi_recover_locked();

    char test_wpa[1024];
    if (wifi_config_text(test_wpa, sizeof(test_wpa), ssid, psk, is_open, hidden) != 0 ||
        wifi_append_country(test_wpa, sizeof(test_wpa), country) != 0) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "The Wi-Fi settings are too long");
        return -1;
    }

    /* the network in use before the candidate replaces it: its band is known without the adapter */
    char in_use[sizeof(((struct wifi_status *)0)->ssid)];
    int in_use_24 = wifi_in_use(in_use, sizeof(in_use));

    struct wifi_prev prev;
    if (wifi_prev_read(&prev, conf, conf_ath0) != 0) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "The current Wi-Fi configuration cannot be read; nothing was changed");
        return -1;
    }
    if (wifi_backup_write(&prev) != 0) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "Could not write the Wi-Fi configuration (flash full?)");
        wifi_prev_free(&prev);
        return -1;
    }

    if (write_file_content(conf, test_wpa) != 0 ||
        write_file_content(conf_ath0, test_wpa) != 0) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "Could not write the Wi-Fi configuration (flash full?)");
        wifi_prev_restore(&prev, conf, conf_ath0);
        wifi_prev_free(&prev);
        return -1;
    }

    /* A Hub with no Wi-Fi network stored has no wpa_supplicant (it cannot start without its
     * file): start it on the candidate, as the scripts would, instead of refusing */
    if (running > 0) {
        char prev_cc[8] = {0}, new_cc[8] = {0};
        wifi_extract_country(prev.conf ? prev.conf : prev.ath0, prev_cc, sizeof(prev_cc));
        wifi_extract_country(test_wpa, new_cc, sizeof(new_cc));
        if (strcmp(prev_cc, new_cc) != 0) wifi_cli_set_country(cli, new_cc);
        wifi_cli("reconfigure");
    } else {
        printf("[wifi] wpa_supplicant is not running on ath0: starting it for the test\n");
        fflush(stdout);
        wifi_start_supplicant(conf);
    }

    /* wpa_supplicant 0.7.2 (the Hub's) never reports a wrong key in "status": a wrong pass phrase
     * shows as the key handshake starting (4WAY_HANDSHAKE) and the state falling back to
     * SCANNING or DISCONNECTED, once every few seconds (seen on a Hub, 2026-11-17). Two such
     * drops end the test as a wrong password; a handshake seen but never completed at the end
     * counts too. A network that never gets past scanning is reported as not found. */
    int connected = 0;
    int wrong_key = 0;
    int saw_assoc = 0, in_handshake = 0, handshake_drops = 0;
    int freq = 0; /* MHz of the network joined (wpa_cli status) */
    int wait_s = wifi_wait_seconds();
    snprintf(cmd, sizeof(cmd), "%s -i ath0 status 2>/dev/null", cli);
    for (int t = 0; t < wait_s && !connected && !wrong_key; t++) {
        sleep(1);
        FILE *f_st = popen(cmd, "r");
        if (!f_st) continue;
        char st_line[128];
        char state[32] = "";
        while (fgets(st_line, sizeof(st_line), f_st)) {
            if (strncmp(st_line, "wpa_state=", 10) == 0) {
                snprintf(state, sizeof(state), "%s", st_line + 10);
                state[strcspn(state, "\r\n")] = '\0';
            }
            if (strncmp(st_line, "freq=", 5) == 0) freq = atoi(st_line + 5);
            if (strstr(st_line, "WRONG_KEY") || strstr(st_line, "auth_failures")) wrong_key = 1;
        }
        pclose(f_st);
        if (strcmp(state, "COMPLETED") == 0) {
            connected = 1;
        } else if (strcmp(state, "4WAY_HANDSHAKE") == 0 || strcmp(state, "GROUP_HANDSHAKE") == 0) {
            saw_assoc = 1;
            in_handshake = 1;
        } else if (strcmp(state, "ASSOCIATING") == 0 || strcmp(state, "ASSOCIATED") == 0 ||
                   strcmp(state, "AUTHENTICATING") == 0) {
            saw_assoc = 1;
        } else if (in_handshake && (strcmp(state, "SCANNING") == 0 || strcmp(state, "DISCONNECTED") == 0)) {
            in_handshake = 0;
            if (++handshake_drops >= 2) wrong_key = 1;
        }
    }
    if (!connected && !is_open && (handshake_drops > 0 || in_handshake)) wrong_key = 1;
    if (wrong_key) connected = 0;
    if (!connected && err_msg && err_len && !err_msg[0]) {
        if (wrong_key) snprintf(err_msg, err_len, "Incorrect Wi-Fi password");
        else if (!saw_assoc) {
            /* a USB Wi-Fi adapter (build/kernel6/rc.sh) has 5 GHz too */
            snprintf(err_msg, err_len, "Wi-Fi network not found (check the name%s)",
                     wifi_usb_adapter_in_use() ? "" : "; 2.4 GHz networks only");
        }
    }

    if (!connected) {
        if (err_msg && err_len && !err_msg[0]) {
            snprintf(err_msg, err_len, "Connection timed out (AP unreachable or handshake failed)");
        }
        wifi_prev_restore(&prev, conf, conf_ath0);
        wifi_prev_free(&prev);
        return -1;
    }

    /* Connected: the previous networks go back into both files as fallbacks of lower priority
     * (the running wpa_supplicant stays on the candidate until it reads the files again). The
     * band is the link's: a USB adapter may have joined 5 GHz. */
    int adapter = wifi_usb_adapter_in_use();
    int band = !adapter ? WIFI_BAND_24 : freq >= 4900 ? WIFI_BAND_5 : freq > 0 ? WIFI_BAND_24
             : wifi_band_unknown(wifi_file_band(prev.conf ? prev.conf : prev.ath0, test_wpa), adapter);
    char merged[WIFI_TEXT_MAX];
    if (wifi_config_merge(merged, sizeof(merged), test_wpa, prev.conf ? prev.conf : prev.ath0, band, in_use, in_use_24) != 0 ||
        atomic_file_write_pair(conf, conf_ath0, merged, 16384) != 0) {
        printf("[wifi] Could not write the fallback networks; only the new network is stored\n");
        fflush(stdout);
    }
    wifi_backup_remove();
    wifi_prev_free(&prev);
    return 0;
}

static int wifi_check_values(const char *ssid, const char *psk, int is_open, char *err_msg, size_t err_len) {
    if (!ssid || !ssid[0]) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "SSID cannot be empty");
        return -1;
    }
    const char *bad = wpa_conf_value_error(ssid, 0);
    if (!bad && !is_open) bad = wpa_conf_value_error(psk ? psk : "", 1);
    if (bad) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "%s", bad);
        return -1;
    }
    return 0;
}

int wifi_config_test_country(const char *ssid, const char *psk, int is_open, int hidden, const char *country,
                             char *err_msg, size_t err_len) {
    if (country && !wifi_country_valid(country)) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "Invalid Wi-Fi country code");
        return -1;
    }
    if (wifi_check_values(ssid, psk, is_open, err_msg, err_len) != 0) return -1;
    int lock = wifi_lock_take();
    if (lock < 0) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "Another Wi-Fi test is running, try again in a few seconds");
        return -1;
    }
    int rc = wifi_test_run(ssid, psk, is_open, hidden, country, err_msg, err_len);
    wifi_lock_release(lock);
    return rc;
}

int wifi_config_test(const char *ssid, const char *psk, int is_open, int hidden, char *err_msg, size_t err_len) {
    return wifi_config_test_country(ssid, psk, is_open, hidden, NULL, err_msg, err_len);
}

static int wifi_save_locked(const char *ssid, const char *psk, int is_open, int hidden, const char *country, int apply) {
    char text[1024], merged[WIFI_TEXT_MAX];
    if (wifi_config_text(text, sizeof(text), ssid, psk, is_open, hidden) != 0 ||
        wifi_append_country(text, sizeof(text), country) != 0) return -1;
    char conf_buf[256], ath0_buf[256];
    const char *conf = wifi_config_path(WIFI_CONF_PATH, conf_buf, sizeof(conf_buf));
    const char *conf_ath0 = wifi_config_path(WIFI_CONF_ATH0_PATH, ath0_buf, sizeof(ath0_buf));
    /* the networks in the file stay as fallbacks; a test before this one left the new network
     * in it, tagged with its band */
    size_t cur_len = 0;
    char *cur = read_file_text_alloc(conf, 16384, &cur_len);
    if (!cur) cur = read_file_text_alloc(conf_ath0, 16384, &cur_len);
    int band = wifi_band_unknown(wifi_file_band(cur, text), wifi_usb_adapter_in_use());
    char in_use[sizeof(((struct wifi_status *)0)->ssid)];
    int in_use_24 = wifi_in_use(in_use, sizeof(in_use));
    int rc = wifi_config_merge(merged, sizeof(merged), text, cur, band, in_use, in_use_24);
    free(cur);
    if (rc != 0) {
        /* the previous networks do not fit next to it: the new network alone, as the test does */
        printf("[wifi] The previous networks do not fit next to the new one; only the new network is stored\n");
        fflush(stdout);
        snprintf(merged, sizeof(merged), "%s", text);
    }
    /* both or neither: a failed second write puts the first file back */
    if (atomic_file_write_pair(conf, conf_ath0, merged, 16384) != 0) {
        return -1;
    }
    if (apply) {
        char pbuf[256], cmd[400];
        snprintf(cmd, sizeof(cmd), "%s -i ath0 reconfigure 2>/dev/null || killall -HUP wpa_supplicant 2>/dev/null &",
                 wifi_config_path(WIFI_CLI_PATH, pbuf, sizeof(pbuf)));
        system(cmd);
    }
    return 0;
}

int wifi_config_save_country(const char *ssid, const char *psk, int is_open, int hidden, const char *country, int apply) {
    if (country && !wifi_country_valid(country)) return -1;
    /* read, merge, write under the lock: a forget or a test at the same moment would write back
     * the file this save just changed, or the other way round */
    int lock = wifi_lock_take();
    if (lock < 0) return WIFI_SAVE_BUSY;
    int rc = wifi_save_locked(ssid, psk, is_open, hidden, country, apply);
    wifi_lock_release(lock);
    return rc;
}

int wifi_config_save(const char *ssid, const char *psk, int is_open, int hidden, int apply) {
    return wifi_config_save_country(ssid, psk, is_open, hidden, NULL, apply);
}

int wifi_config_apply(const char *ssid, const char *psk, int is_open, int hidden, char *err_msg, size_t err_len) {
    if (wifi_check_values(ssid, psk, is_open, err_msg, err_len) != 0) return -1;
    int lock = wifi_lock_take();
    if (lock < 0) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "Another Wi-Fi test is running, try again in a few seconds");
        return -1;
    }
    const char *save_cc = NULL;
    int rc = wifi_test_run(ssid, psk, is_open, hidden, NULL, err_msg, err_len);
    if (rc != 0 && (!err_msg || strcmp(err_msg, "Incorrect Wi-Fi password") != 0)) {
        char stored_cc[8] = {0};
        if (wifi_config_get_country(stored_cc, sizeof(stored_cc)) == 0 && stored_cc[0]) {
            /* A stored country (e.g. US) may block the AP's channel; retry with world/default */
            printf("[usbwifi] Retrying without stored country (%s)\n", stored_cc);
            fflush(stdout);
            if (err_msg && err_len) err_msg[0] = '\0';
            rc = wifi_test_run(ssid, psk, is_open, hidden, "", err_msg, err_len);
            if (rc == 0) save_cc = "";
        }
    }
    /* the test left wpa_supplicant on this very configuration: save it without another
     * reconfigure, which would drop the new link for a moment */
    if (rc == 0 && wifi_save_locked(ssid, psk, is_open, hidden, save_cc, 0) != 0) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "Could not save the Wi-Fi settings (flash full?)");
        rc = -1;
    }
    wifi_lock_release(lock);
    return rc;
}

int wifi_config_psk_of(const char *text, const char *ssid, char *out, size_t len) {
    if (!out || !len) return -1;
    out[0] = '\0';
    if (!text || !ssid) return -1;
    struct wifi_block pb[WIFI_MAX_BLOCKS];
    int pn = wifi_blocks(text, pb, WIFI_MAX_BLOCKS);
    for (int i = 0; i < pn; i++) {
        if (pb[i].open || !wifi_ssid_is(&pb[i], ssid)) continue;
        const char *end = pb[i].body + pb[i].body_len;
        for (const char *p = pb[i].body; p < end;) {
            const char *nl = memchr(p, '\n', (size_t)(end - p));
            const char *e = nl ? nl : end;
            const char *l = p;
            while (l < e && (*l == ' ' || *l == '\t')) l++;
            while (e > l && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) e--;
            if (wifi_line_is(l, e, "psk=")) {
                const char *v = l + 4, *ve;
                if (v < e && *v == '"') {
                    /* a quoted pass phrase: up to the last quote, as wpa_supplicant reads it */
                    v++;
                    ve = e;
                    while (ve > v && ve[-1] != '"') ve--;
                    if (ve > v) ve--;
                    else ve = e;
                } else {
                    ve = v;
                    while (ve < e && *ve != ' ' && *ve != '\t') ve++;
                }
                size_t n = (size_t)(ve - v);
                if (n == 0 || n >= len) return -1;
                memcpy(out, v, n);
                out[n] = '\0';
                return 0;
            }
            p = nl ? nl + 1 : end;
        }
        return -1; /* that network has no psk line */
    }
    return -1;
}

/* the stored file: wpa_supplicant.conf, or the ath0 copy when it is missing (NULL when neither) */
static char *wifi_stored_text(void) {
    char c1[256], c2[256];
    size_t n = 0;
    char *t = read_file_text_alloc(wifi_config_path(WIFI_CONF_PATH, c1, sizeof(c1)), 16384, &n);
    if (!t) t = read_file_text_alloc(wifi_config_path(WIFI_CONF_ATH0_PATH, c2, sizeof(c2)), 16384, &n);
    return t;
}

/* 1 when the block's SSID is UTF-8 text without control bytes (listed as it is) */
static int wifi_ssid_plain_utf8(const struct wifi_block *b) {
    for (int i = 0; i < b->ssid_len;) {
        unsigned char c = b->ssid[i];
        int n = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 && c >= 0xc2 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 && c <= 0xf4 ? 3 : -1;
        if (n < 0 || (n == 0 && (c < 32 || c == 127)) || i + n >= b->ssid_len) return 0;
        for (int j = 1; j <= n; j++)
            if ((b->ssid[i + j] & 0xc0) != 0x80) return 0;
        /* overlong, a surrogate, past U+10FFFF */
        if ((c == 0xe0 && b->ssid[i + 1] < 0xa0) || (c == 0xed && b->ssid[i + 1] > 0x9f) ||
            (c == 0xf0 && b->ssid[i + 1] < 0x90) || (c == 0xf4 && b->ssid[i + 1] > 0x8f)) return 0;
        i += n + 1;
    }
    return 1;
}

void wifi_config_ssid_name(const char *txt, char *out, size_t len) {
    struct wifi_block b;
    wifi_ssid_from_txt(&b, txt);
    /* text that is not wpa_cli's escaped form (the stock 0.7.2 prints \ and " as they are) stays */
    if (wifi_ssid_txt_is(&b, txt) && wifi_ssid_plain_utf8(&b))
        snprintf(out, len, "%.*s", b.ssid_len, (const char *)b.ssid);
    else
        snprintf(out, len, "%s", txt);
}

int wifi_config_fallbacks(char ssids[][WIFI_SSID_TXT_MAX], int max) {
#ifdef TEST_HARNESS
    if (!getenv("HARMONY_WIFI_ROOT")) return 0; /* never the host's /etc */
#endif
    char *text = wifi_stored_text();
    if (!text) return 0;
    struct wifi_block pb[WIFI_MAX_BLOCKS];
    int order[WIFI_MAX_BLOCKS], n = 0;
    int pn = wifi_blocks(text, pb, WIFI_MAX_BLOCKS);
    wifi_order(pb, pn, order);
    /* the first is the Hub's network, the others its fallbacks */
    for (int o = 1; o < pn && n < max; o++) {
        const struct wifi_block *b = &pb[order[o]];
        if (b->ssid_len <= 0) continue;
        if (wifi_ssid_plain_utf8(b)) {
            memcpy(ssids[n], b->ssid, (size_t)b->ssid_len);
            ssids[n][b->ssid_len] = '\0';
        } else {
            wifi_ssid_txt(b, ssids[n], WIFI_SSID_TXT_MAX);
        }
        n++;
    }
    free(text);
    return n;
}

/* The ids the running wpa_supplicant gives the block's network (list_networks, which prints the
 * name as wifi_ssid_txt() writes it), read before the files change: removing a network it is
 * not on does not touch the link */
static int wifi_supplicant_ids(const struct wifi_block *b, int *ids, int max) {
    char pbuf[256], cmd[400], line[256], want[4 * 32 + 1];
    wifi_ssid_txt(b, want, sizeof(want));
    snprintf(cmd, sizeof(cmd), "%s -i ath0 list_networks 2>/dev/null", wifi_config_path(WIFI_CLI_PATH, pbuf, sizeof(pbuf)));
    FILE *f = popen(cmd, "r");
    if (!f) return 0;
    int n = 0;
    /* "network id / ssid / bssid / flags", then "<id>\t<ssid>\t<bssid>\t<flags>" */
    while (fgets(line, sizeof(line), f)) {
        char *tab = strchr(line, '\t');
        if (!tab || line[0] < '0' || line[0] > '9') continue;
        char *name = tab + 1, *end = strchr(name, '\t');
        if (!end) continue;
        *end = '\0';
        if (strcmp(name, want) == 0 && n < max) ids[n++] = atoi(line);
    }
    pclose(f);
    return n;
}

static int wifi_forget_locked(const char *ssid, char *err, size_t err_len) {
    char c1[256], c2[256];
    const char *conf = wifi_config_path(WIFI_CONF_PATH, c1, sizeof(c1));
    const char *conf_ath0 = wifi_config_path(WIFI_CONF_ATH0_PATH, c2, sizeof(c2));
    char *text = wifi_stored_text();
    struct wifi_block pb[WIFI_MAX_BLOCKS];
    int order[WIFI_MAX_BLOCKS];
    int pn = text ? wifi_blocks(text, pb, WIFI_MAX_BLOCKS) : 0;
    if (pn > 0) wifi_order(pb, pn, order);
    int hit = -1;
    for (int o = 0; o < pn && hit < 0; o++)
        if (wifi_ssid_is(&pb[order[o]], ssid)) hit = o;
    /* else as wifi_config_fallbacks() lists a name that is not plain text */
    for (int o = 0; o < pn && hit < 0; o++)
        if (!wifi_ssid_plain_utf8(&pb[order[o]]) && wifi_ssid_txt_is(&pb[order[o]], ssid)) hit = o;
    if (hit < 0) {
        free(text);
        snprintf(err, err_len, "This Wi-Fi network is not stored");
        return WIFI_FORGET_NOT_STORED;
    }
    struct wifi_status st;
    wifi_config_status(&st);
    if (hit == 0 || (st.completed && wifi_ssid_txt_is(&pb[order[hit]], st.ssid))) {
        free(text);
        snprintf(err, err_len, hit == 0 ? "This is the Hub's Wi-Fi network: save another network to replace it"
                                        : "The Hub is connected to this network now: it cannot be forgotten");
        return WIFI_FORGET_IN_USE;
    }
    int ids[WIFI_MAX_BLOCKS];
    int nids = wifi_supplicant_ids(&pb[order[hit]], ids, WIFI_MAX_BLOCKS);
    /* the file without that block: from its network={ line to the line after its brace */
    const struct wifi_block *b = &pb[order[hit]];
    const char *start = b->body;
    if (start > text) start--; /* the newline that ends network={ */
    while (start > text && start[-1] != '\n') start--;
    const char *end = b->body + b->body_len;
    const char *nl = strchr(end, '\n');
    end = nl ? nl + 1 : end + strlen(end);
    size_t len = strlen(text);
    char *out = malloc(len + 1);
    if (!out) {
        free(text);
        snprintf(err, err_len, "Out of memory");
        return WIFI_FORGET_WRITE;
    }
    size_t head = (size_t)(start - text);
    memcpy(out, text, head);
    memcpy(out + head, end, len - (size_t)(end - text) + 1);
    free(text);
    int rc = atomic_file_write_pair(conf, conf_ath0, out, 16384);
    free(out);
    if (rc != 0) {
        snprintf(err, err_len, "Could not write the Wi-Fi configuration (flash full?)");
        return WIFI_FORGET_WRITE;
    }
    /* the running wpa_supplicant drops it too */
    for (int i = 0; i < nids; i++) {
        char args[48];
        snprintf(args, sizeof(args), "remove_network %d", ids[i]);
        wifi_cli(args);
    }
    return 0;
}

int wifi_config_forget(const char *ssid, char *err, size_t err_len) {
    char dummy[8];
    if (!err || !err_len) {
        err = dummy;
        err_len = sizeof(dummy);
    }
    err[0] = '\0';
    if (!ssid || !ssid[0]) {
        snprintf(err, err_len, "SSID cannot be empty");
        return WIFI_FORGET_NOT_STORED;
    }
#ifdef TEST_HARNESS
    if (!getenv("HARMONY_WIFI_ROOT")) return 0; /* never the host's /etc */
#endif
    int lock = wifi_lock_take();
    if (lock < 0) {
        snprintf(err, err_len, "Another Wi-Fi test is running, try again in a few seconds");
        return WIFI_FORGET_BUSY;
    }
    int rc = wifi_forget_locked(ssid, err, err_len);
    wifi_lock_release(lock);
    return rc;
}

/* "key=value" line of wpa_cli status: the value when the line starts with key= */
static int status_value(const char *line, const char *key, char *out, size_t out_len) {
    size_t kl = strlen(key);
    if (strncmp(line, key, kl) != 0 || line[kl] != '=') return 0;
    snprintf(out, out_len, "%s", line + kl + 1);
    out[strcspn(out, "\r\n")] = '\0';
    return 1;
}

void wifi_config_status(struct wifi_status *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    char pbuf[256], cmd[400];
    snprintf(cmd, sizeof(cmd), "%s -i ath0 status 2>/dev/null", wifi_config_path(WIFI_CLI_PATH, pbuf, sizeof(pbuf)));
    FILE *f = popen(cmd, "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (status_value(line, "wpa_state", st->wpa_state, sizeof(st->wpa_state))) continue;
            if (status_value(line, "ssid", st->ssid, sizeof(st->ssid))) continue;
            if (status_value(line, "key_mgmt", st->key_mgmt, sizeof(st->key_mgmt))) continue;
            status_value(line, "ip_address", st->ip, sizeof(st->ip));
        }
        pclose(f);
    }
    st->completed = strcmp(st->wpa_state, "COMPLETED") == 0;
    if (!st->completed) {
        /* the association data describes the network wpa_supplicant tries, not a link */
        st->ssid[0] = '\0';
        st->key_mgmt[0] = '\0';
    }
    if (!st->ip[0]) {
        int s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s >= 0) {
            struct ifreq ifr;
            memset(&ifr, 0, sizeof(ifr));
            strncpy(ifr.ifr_name, "ath0", IFNAMSIZ - 1);
            ifr.ifr_addr.sa_family = AF_INET;
            if (ioctl(s, SIOCGIFADDR, &ifr) == 0) {
                inet_ntop(AF_INET, &((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr, st->ip, sizeof(st->ip));
            }
            close(s);
        }
    }
    if (strcmp(st->ip, "0.0.0.0") == 0) st->ip[0] = '\0';
}

/* a 0/1 switch in ethernet.conf: dflt when the file or the key is missing; a default-on switch
 * is off only at 0, a default-off one on only at 1 */
static int conf_switch(const char *conf_path, const char *name, int dflt) {
    char line[128];
    FILE *f = conf_path ? fopen(conf_path, "r") : NULL;
    if (!f) return dflt;
    int on = dflt;
    while (fgets(line, sizeof(line), f)) {
        char key[32], val[32];
        size_t k = 0, v = 0;
        const char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        while (*s && *s != '=' && *s != ' ' && *s != '\t' && k + 1 < sizeof(key)) key[k++] = *s++;
        key[k] = '\0';
        while (*s == ' ' || *s == '\t') s++;
        if (*s != '=' || strcmp(key, name) != 0) continue;
        for (s++; *s && v + 1 < sizeof(val); s++)
            if (*s != ' ' && *s != '\t' && *s != '"' && *s != '\r' && *s != '\n') val[v++] = *s;
        val[v] = '\0';
        on = dflt ? strcmp(val, "0") != 0 : strcmp(val, "1") == 0;
    }
    fclose(f);
    return on;
}

int wifi_usb_setup_setting(const char *conf_path) {
    return conf_switch(conf_path, "USB_WIFI_SETUP", 1);
}

int wifi_usb_adapter_setting(const char *conf_path) {
    return conf_switch(conf_path, "USB_WIFI_ADAPTER", 0);
}

int wifi_country_valid(const char *cc) {
    if (!cc || !cc[0] || strcmp(cc, "00") == 0) return 1;
    return (cc[0] >= 'A' && cc[0] <= 'Z' && cc[1] >= 'A' && cc[1] <= 'Z' && cc[2] == '\0');
}

static void wifi_extract_country(const char *text, char *out, size_t len) {
    if (!out || !len) return;
    out[0] = '\0';
    if (!text) return;
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t ll = nl ? (size_t)(nl - p) : strlen(p);
        const char *s = p;
        size_t rem = ll;
        while (rem > 0 && (*s == ' ' || *s == '\t')) { s++; rem--; }
        if (rem >= 9 && strncmp(s, "network={", 9) == 0) break;
        if (rem >= 8 && strncmp(s, "country=", 8) == 0) {
            const char *v = s + 8;
            size_t vl = rem - 8;
            while (vl > 0 && (v[vl - 1] == '\r' || v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
            if (vl == 2 && v[0] >= 'A' && v[0] <= 'Z' && v[1] >= 'A' && v[1] <= 'Z') {
                if (len >= 3) { out[0] = v[0]; out[1] = v[1]; out[2] = '\0'; }
            } else if (vl == 2 && v[0] == '0' && v[1] == '0') {
                out[0] = '\0';
            }
        }
        p = nl ? nl + 1 : p + ll;
    }
}

int wifi_config_get_country(char *out, size_t len) {
    if (!out || !len) return -1;
    out[0] = '\0';
    char conf_buf[256], ath0_buf[256];
    const char *conf = wifi_config_path(WIFI_CONF_PATH, conf_buf, sizeof(conf_buf));
    const char *conf_ath0 = wifi_config_path(WIFI_CONF_ATH0_PATH, ath0_buf, sizeof(ath0_buf));
    size_t cur_len = 0;
    char *cur = read_file_text_alloc(conf, 16384, &cur_len);
    if (!cur) cur = read_file_text_alloc(conf_ath0, 16384, &cur_len);
    if (!cur) return 0;
    wifi_extract_country(cur, out, len);
    free(cur);
    return 0;
}

static int wifi_rewrite_country(char *out, size_t out_len, const char *src, const char *cc) {
    size_t pos = 0;
    out[0] = '\0';
    int in_net = 0;
    int inserted = 0;
    int want_cc = (cc && cc[0] && strcmp(cc, "00") != 0);
    const char *p = src;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t ll = nl ? (size_t)(nl - p) : strlen(p);
        const char *s = p;
        size_t rem = ll;
        while (rem > 0 && (*s == ' ' || *s == '\t')) { s++; rem--; }
        if (!in_net && rem >= 9 && strncmp(s, "network={", 9) == 0) {
            if (want_cc && !inserted) {
                char cline[16];
                int cl = snprintf(cline, sizeof(cline), "country=%s\n", cc);
                if (cl < 0 || wifi_put(out, out_len, &pos, cline, (size_t)cl) != 0) return -1;
                inserted = 1;
            }
            in_net = 1;
        }
        if (!in_net && rem >= 8 && strncmp(s, "country=", 8) == 0) {
            p = nl ? nl + 1 : p + ll;
            continue;
        }
        if (wifi_put(out, out_len, &pos, p, ll) != 0) return -1;
        if (nl && wifi_put(out, out_len, &pos, "\n", 1) != 0) return -1;
        if (!in_net && want_cc && !inserted && rem >= 15 && strncmp(s, "update_config=1", 15) == 0) {
            if (!nl && wifi_put(out, out_len, &pos, "\n", 1) != 0) return -1;
            char cline[16];
            int cl = snprintf(cline, sizeof(cline), "country=%s\n", cc);
            if (cl < 0 || wifi_put(out, out_len, &pos, cline, (size_t)cl) != 0) return -1;
            inserted = 1;
        }
        p = nl ? nl + 1 : p + ll;
    }
    if (want_cc && !inserted) {
        if (pos > 0 && out[pos - 1] != '\n' && wifi_put(out, out_len, &pos, "\n", 1) != 0) return -1;
        char cline[16];
        int cl = snprintf(cline, sizeof(cline), "country=%s\n", cc);
        if (cl < 0 || wifi_put(out, out_len, &pos, cline, (size_t)cl) != 0) return -1;
    }
    return 0;
}

int wifi_config_set_country(const char *cc, int apply, char *err_msg, size_t err_len) {
    if (!wifi_country_valid(cc)) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "Invalid Wi-Fi country code");
        return -1;
    }
#ifdef TEST_HARNESS
    if (!getenv("HARMONY_WIFI_ROOT")) { (void)apply; return 0; }
#endif
    int lock = wifi_lock_take();
    if (lock < 0) {
        if (err_msg && err_len) snprintf(err_msg, err_len, "Another Wi-Fi test or save is running, try again in a few seconds");
        return WIFI_SAVE_BUSY;
    }
    char conf_buf[256], ath0_buf[256], cli_buf[256];
    const char *conf = wifi_config_path(WIFI_CONF_PATH, conf_buf, sizeof(conf_buf));
    const char *conf_ath0 = wifi_config_path(WIFI_CONF_ATH0_PATH, ath0_buf, sizeof(ath0_buf));
    const char *cli = wifi_config_path(WIFI_CLI_PATH, cli_buf, sizeof(cli_buf));

    const char *norm_cc = (cc && cc[0] && strcmp(cc, "00") != 0) ? cc : "";
    char prev_cc[8] = {0};
    (void)wifi_config_get_country(prev_cc, sizeof(prev_cc));
    if (strcmp(prev_cc, norm_cc) == 0) {
        wifi_lock_release(lock);
        return 0;
    }

    size_t cur_len = 0;
    char *cur = read_file_text_alloc(conf, 16384, &cur_len);
    if (!cur) cur = read_file_text_alloc(conf_ath0, 16384, &cur_len);
    const char *src = cur ? cur : "ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n";
    char *out = malloc(16384);
    if (!out) {
        free(cur);
        if (err_msg && err_len) snprintf(err_msg, err_len, "Out of memory");
        wifi_lock_release(lock);
        return -1;
    }
    int rc = wifi_rewrite_country(out, 16384, src, norm_cc);
    free(cur);
    if (rc != 0) {
        free(out);
        if (err_msg && err_len) snprintf(err_msg, err_len, "Wi-Fi configuration is too long");
        wifi_lock_release(lock);
        return -1;
    }

    int running = apply ? wifi_supplicant_running(cli) : 0;
    if (running > 0) {
        (void)wifi_recover_locked();
        struct wifi_status before_st;
        wifi_config_status(&before_st);

        struct wifi_prev prev;
        if (wifi_prev_read(&prev, conf, conf_ath0) != 0 || wifi_backup_write(&prev) != 0) {
            free(out);
            wifi_prev_free(&prev);
            if (err_msg && err_len) snprintf(err_msg, err_len, "Could not back up the Wi-Fi configuration (flash full?)");
            wifi_lock_release(lock);
            return -1;
        }
        if (write_file_content(conf, out) != 0 || write_file_content(conf_ath0, out) != 0) {
            free(out);
            wifi_prev_restore(&prev, conf, conf_ath0);
            wifi_prev_free(&prev);
            if (err_msg && err_len) snprintf(err_msg, err_len, "Could not write the Wi-Fi configuration (flash full?)");
            wifi_lock_release(lock);
            return -1;
        }
        free(out);

        wifi_cli_set_country(cli, norm_cc);
        wifi_cli("reconfigure");

        if (before_st.completed) {
            int connected = 0;
            int wait_s = wifi_wait_seconds();
            for (int t = 0; t < wait_s && !connected; t++) {
                sleep(1);
                struct wifi_status cur_st;
                wifi_config_status(&cur_st);
                if (cur_st.completed) connected = 1;
            }
            if (!connected) {
                wifi_prev_restore(&prev, conf, conf_ath0);
                wifi_prev_free(&prev);
                if (err_msg && err_len) {
                    snprintf(err_msg, err_len, "Wi-Fi connection failed with this country setting; previous country restored");
                }
                wifi_lock_release(lock);
                return WIFI_COUNTRY_CONN_FAILED;
            }
        }
        wifi_backup_remove();
        wifi_prev_free(&prev);
    } else {
        rc = atomic_file_write_pair(conf, conf_ath0, out, 16384);
        free(out);
        if (rc != 0 && err_msg && err_len) snprintf(err_msg, err_len, "Could not write the Wi-Fi configuration (flash full?)");
    }
    wifi_lock_release(lock);
    return rc;
}
