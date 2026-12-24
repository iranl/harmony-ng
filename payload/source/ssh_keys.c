/* Root's SSH authorized_keys, managed from the web UI (ssh_keys.h, docs/API.md 11.8) */
#include "ssh_keys.h"
#include "atomic_file.h"
#include "sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* The largest key blob taken: an RSA key of 16384 bits is about 2070 bytes */
#define SSH_KEY_BLOB_MAX 2304
#define SSH_KEY_B64_MAX (((SSH_KEY_BLOB_MAX + 2) / 3) * 4)
#define SSH_RSA_MIN_BITS 2048
#define SSH_RSA_MAX_BITS 16384

enum key_kind { KIND_ED25519, KIND_RSA, KIND_ECDSA, KIND_SK };

struct key_type {
    const char *name;
    enum key_kind kind;
    int addable;        /* 1: the web UI may add it (the others are only listed) */
    const char *curve;  /* ECDSA: the curve name in the blob */
    size_t point_len;   /* ECDSA: the uncompressed point's length */
};

static const struct key_type key_types[] = {
    {"ssh-ed25519", KIND_ED25519, 1, NULL, 0},
    {"ssh-rsa", KIND_RSA, 1, NULL, 0},
    {"ecdsa-sha2-nistp256", KIND_ECDSA, 1, "nistp256", 65},
    {"ecdsa-sha2-nistp384", KIND_ECDSA, 1, "nistp384", 97},
    {"ecdsa-sha2-nistp521", KIND_ECDSA, 1, "nistp521", 133},
    {"sk-ssh-ed25519@openssh.com", KIND_SK, 0, NULL, 0},
    {"sk-ecdsa-sha2-nistp256@openssh.com", KIND_SK, 0, NULL, 0},
};

static const struct key_type *find_type(const char *s, size_t len) {
    for (size_t i = 0; i < sizeof(key_types) / sizeof(key_types[0]); i++) {
        if (strlen(key_types[i].name) == len && memcmp(key_types[i].name, s, len) == 0) return &key_types[i];
    }
    return NULL;
}

const char *ssh_key_result_text(int result) {
    switch (result) {
    case SSH_KEY_OK: return "OK";
    case SSH_KEY_ERR_EMPTY: return "No public key given";
    case SSH_KEY_ERR_TOO_LONG: return "The key line is too long (at most 4096 bytes)";
    case SSH_KEY_ERR_MULTILINE: return "Give one key on one line";
    case SSH_KEY_ERR_CONTROL: return "The key line holds control characters or characters outside ASCII";
    case SSH_KEY_ERR_OPTIONS: return "Key options (command=, from=, no-pty, ...) are not accepted: give the key line only";
    case SSH_KEY_ERR_TYPE: return "Unknown key type: use ssh-ed25519, ssh-rsa or ecdsa-sha2-nistp256/384/521";
    case SSH_KEY_ERR_BASE64: return "The key data is not valid base64";
    case SSH_KEY_ERR_BLOB: return "The key data is not a whole key of the type named";
    case SSH_KEY_ERR_WEAK: return "RSA keys need at least 2048 bits";
    case SSH_KEY_ERR_COMMENT: return "The key comment is too long (at most 255 bytes)";
    case SSH_KEY_ERR_DUPLICATE: return "This key is already authorized";
    case SSH_KEY_ERR_FULL: return "The Hub holds at most 32 SSH keys: remove one first";
    case SSH_KEY_ERR_NOT_FOUND: return "No SSH key with this fingerprint";
    case SSH_KEY_ERR_LAST: return "This is the last SSH key: add another before removing it";
    case SSH_KEY_ERR_LAST_ED25519: return "This is the last Ed25519 key, the only type the Hub's SSH server takes: add another Ed25519 key before removing it";
    case SSH_KEY_ERR_ED25519_FIRST: return "Add an Ed25519 key first: the Hub's SSH server takes only those, and its password login ends as soon as the file holds a key";
    case SSH_KEY_ERR_READ: return "The authorized_keys file cannot be read (or is larger than 64 KB)";
    case SSH_KEY_ERR_WRITE: return "The authorized_keys file could not be written (flash full?); it was left as it was";
    default: return "SSH key error";
    }
}

int ssh_key_result_http_status(int result) {
    switch (result) {
    case SSH_KEY_OK: return 200;
    case SSH_KEY_ERR_DUPLICATE:
    case SSH_KEY_ERR_FULL:
    case SSH_KEY_ERR_LAST:
    case SSH_KEY_ERR_LAST_ED25519:
    case SSH_KEY_ERR_ED25519_FIRST: return 409;
    case SSH_KEY_ERR_NOT_FOUND: return 404;
    case SSH_KEY_ERR_READ:
    case SSH_KEY_ERR_WRITE: return 500;
    default: return 400;
    }
}

/* ---- base64 (RFC 4648, padded: what ssh-keygen writes) ---- */

static const char b64_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* Strict decode: length a multiple of 4, '=' only as the last one or two characters */
static int b64_decode_strict(const char *s, size_t len, unsigned char *out, size_t out_max, size_t *out_len) {
    if (len == 0 || len % 4 != 0) return -1;
    size_t o = 0;
    for (size_t i = 0; i < len; i += 4) {
        int v[4];
        int pad = 0;
        for (int j = 0; j < 4; j++) {
            unsigned char c = (unsigned char)s[i + j];
            if (c == '=') {
                int last = (i + 4 == len);
                if (!last || j < 2 || (j == 2 && s[i + 3] != '=')) return -1;
                v[j] = 0;
                pad++;
            } else {
                if (pad) return -1;
                v[j] = b64_val(c);
                if (v[j] < 0) return -1;
            }
        }
        uint32_t n = ((uint32_t)v[0] << 18) | ((uint32_t)v[1] << 12) | ((uint32_t)v[2] << 6) | (uint32_t)v[3];
        size_t take = 3 - (size_t)pad;
        if (o + take > out_max) return -1;
        out[o++] = (unsigned char)(n >> 16);
        if (take > 1) out[o++] = (unsigned char)(n >> 8);
        if (take > 2) out[o++] = (unsigned char)n;
    }
    *out_len = o;
    return 0;
}

void ssh_key_fingerprint(const unsigned char *blob, size_t len, char out[SSH_KEY_FP_MAX]) {
    uint8_t d[32];
    sha256_hash(blob, len, d);
    size_t o = 0;
    memcpy(out, "SHA256:", 7);
    o = 7;
    for (size_t i = 0; i < 32; i += 3) {
        uint32_t n = (uint32_t)d[i] << 16;
        size_t have = 32 - i >= 3 ? 3 : 32 - i;
        if (have > 1) n |= (uint32_t)d[i + 1] << 8;
        if (have > 2) n |= d[i + 2];
        out[o++] = b64_chars[(n >> 18) & 63];
        out[o++] = b64_chars[(n >> 12) & 63];
        if (have > 1) out[o++] = b64_chars[(n >> 6) & 63];
        if (have > 2) out[o++] = b64_chars[n & 63];
    }
    out[o] = '\0';
}

/* ---- the key blob (RFC 4253 6.6, RFC 5656 3.1, RFC 8709 4) ---- */

static int blob_string(const unsigned char *b, size_t n, size_t *off, const unsigned char **s, size_t *slen) {
    if (*off > n || n - *off < 4) return -1;
    uint32_t l = ((uint32_t)b[*off] << 24) | ((uint32_t)b[*off + 1] << 16) | ((uint32_t)b[*off + 2] << 8) | b[*off + 3];
    *off += 4;
    if (l > n - *off) return -1;
    *s = b + *off;
    *slen = l;
    *off += l;
    return 0;
}

/* SSH_KEY_OK when the blob names kt; full: also a whole key of that type and nothing after it */
static int check_blob(const struct key_type *kt, const unsigned char *b, size_t n, int full) {
    size_t off = 0;
    const unsigned char *s;
    size_t sl;
    if (blob_string(b, n, &off, &s, &sl) != 0 || sl != strlen(kt->name) || memcmp(s, kt->name, sl) != 0)
        return SSH_KEY_ERR_BLOB;
    if (!full) return SSH_KEY_OK;
    switch (kt->kind) {
    case KIND_ED25519:
        if (blob_string(b, n, &off, &s, &sl) != 0 || sl != 32) return SSH_KEY_ERR_BLOB;
        break;
    case KIND_RSA: {
        const unsigned char *e, *m;
        size_t el, ml;
        if (blob_string(b, n, &off, &e, &el) != 0 || blob_string(b, n, &off, &m, &ml) != 0) return SSH_KEY_ERR_BLOB;
        /* positive mpints: no sign bit set, e odd and above 1 */
        if (el == 0 || el > 8 || (e[0] & 0x80) || !(e[el - 1] & 1)) return SSH_KEY_ERR_BLOB;
        if (el == 1 && e[0] < 3) return SSH_KEY_ERR_BLOB;
        if (ml == 0 || (m[0] & 0x80)) return SSH_KEY_ERR_BLOB;
        while (ml > 0 && m[0] == 0) {
            m++;
            ml--;
        }
        if (ml == 0) return SSH_KEY_ERR_BLOB;
        unsigned bits = (unsigned)(ml - 1) * 8;
        for (unsigned char top = m[0]; top; top >>= 1) bits++;
        if (bits > SSH_RSA_MAX_BITS) return SSH_KEY_ERR_BLOB;
        if (bits < SSH_RSA_MIN_BITS) return SSH_KEY_ERR_WEAK;
        break;
    }
    case KIND_ECDSA:
        if (blob_string(b, n, &off, &s, &sl) != 0 || sl != strlen(kt->curve) || memcmp(s, kt->curve, sl) != 0)
            return SSH_KEY_ERR_BLOB;
        if (blob_string(b, n, &off, &s, &sl) != 0 || sl != kt->point_len || s[0] != 0x04) return SSH_KEY_ERR_BLOB;
        break;
    case KIND_SK:
        return SSH_KEY_ERR_TYPE;
    }
    return off == n ? SSH_KEY_OK : SSH_KEY_ERR_BLOB;
}

/* ---- key lines ---- */

static int is_blank(char c) { return c == ' ' || c == '\t'; }

/* The comment as shown: printable ASCII, any other byte '?', cut to the buffer */
static void copy_comment(char *dst, const char *src, size_t len) {
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < SSH_KEY_COMMENT_MAX; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[o++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
    }
    dst[o] = '\0';
}

int ssh_key_validate_new(const char *text, struct ssh_key_entry *out, char *canon, size_t canon_sz) {
    if (!text || !out || !canon || canon_sz < SSH_KEY_LINE_MAX + 2) return SSH_KEY_ERR_EMPTY;
    memset(out, 0, sizeof(*out));
    size_t len = strnlen(text, SSH_KEY_LINE_MAX + 3);
    if (len > SSH_KEY_LINE_MAX + 2) return SSH_KEY_ERR_TOO_LONG;
    if (len > 0 && text[len - 1] == '\n') len--;
    if (len > 0 && text[len - 1] == '\r') len--;
    if (len > SSH_KEY_LINE_MAX) return SSH_KEY_ERR_TOO_LONG;
    for (size_t i = 0; i < len; i++) {
        if (text[i] == '\n' || text[i] == '\r') return SSH_KEY_ERR_MULTILINE;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x20 || c >= 0x7f) return SSH_KEY_ERR_CONTROL;
    }
    size_t a = 0, z = len;
    while (a < z && text[a] == ' ') a++;
    while (z > a && text[z - 1] == ' ') z--;
    if (a == z) return SSH_KEY_ERR_EMPTY;

    /* the key type */
    size_t t0 = a, t1 = a;
    while (t1 < z && text[t1] != ' ') t1++;
    const struct key_type *kt = find_type(text + t0, t1 - t0);
    size_t b0 = t1;
    while (b0 < z && text[b0] == ' ') b0++;
    size_t b1 = b0;
    while (b1 < z && text[b1] != ' ') b1++;
    if (!kt) {
        /* options first ("from=...", "no-pty", ...): the next word is a key type */
        if (memchr(text + t0, '=', t1 - t0) || memchr(text + t0, '"', t1 - t0) ||
            memchr(text + t0, ',', t1 - t0) || (b1 > b0 && find_type(text + b0, b1 - b0)))
            return SSH_KEY_ERR_OPTIONS;
        return SSH_KEY_ERR_TYPE;
    }
    if (!kt->addable) return SSH_KEY_ERR_TYPE;
    if (b0 == b1) return SSH_KEY_ERR_BLOB;
    if (b1 - b0 > SSH_KEY_B64_MAX) return SSH_KEY_ERR_BLOB;

    size_t c0 = b1;
    while (c0 < z && text[c0] == ' ') c0++;
    size_t clen = z - c0;
    if (clen >= SSH_KEY_COMMENT_MAX) return SSH_KEY_ERR_COMMENT;

    unsigned char blob[SSH_KEY_BLOB_MAX];
    size_t blen = 0;
    if (b64_decode_strict(text + b0, b1 - b0, blob, sizeof(blob), &blen) != 0) return SSH_KEY_ERR_BASE64;
    int rc = check_blob(kt, blob, blen, 1);
    if (rc != SSH_KEY_OK) return rc;

    snprintf(out->type, sizeof(out->type), "%s", kt->name);
    ssh_key_fingerprint(blob, blen, out->fingerprint);
    copy_comment(out->comment, text + c0, clen);
    out->usable = kt->kind == KIND_ED25519; /* the line stored is always in the shape Dropbear reads */
    int n = snprintf(canon, canon_sz, "%s %.*s%s%.*s", kt->name, (int)(b1 - b0), text + b0,
                     clen ? " " : "", (int)clen, text + c0);
    if (n < 0 || (size_t)n >= canon_sz) return SSH_KEY_ERR_TOO_LONG;
    return SSH_KEY_OK;
}

/* The options Dropbear (build/build_minimal_dropbear.sh) knows; a line with any other one, such as
 * from="...", is skipped as a whole ("Bad pubkey option"). A name ending in '=' takes a quoted value.
 * permitopen= is left out: Dropbear refuses the line when its value is no host and port. A key with a
 * good one does log in, so ssh_keys_remove_content() goes by the type of the removed key. */
static const char *const dropbear_options[] = {
    "no-port-forwarding", "no-agent-forwarding", "no-X11-forwarding", "no-pty", "restrict",
    "no-touch-required", "verify-required", "command=",
};

/* 1 when the options field [p, end) is a comma-separated list of options Dropbear knows */
static int dropbear_options_ok(const char *p, const char *end) {
    int commands = 0;
    for (;;) {
        size_t i, n = 0;
        for (i = 0; i < sizeof(dropbear_options) / sizeof(dropbear_options[0]); i++) {
            n = strlen(dropbear_options[i]);
            if ((size_t)(end - p) >= n && strncasecmp(p, dropbear_options[i], n) == 0) break;
        }
        if (i == sizeof(dropbear_options) / sizeof(dropbear_options[0])) return 0;
        p += n;
        if (dropbear_options[i][n - 1] == '=') {
            if (p == end || *p != '"' || ++commands > 1) return 0; /* a second command= is refused */
            for (p++; p < end && *p != '"'; p++) {
                if (*p == '\\' && p + 1 < end) p++;
            }
            if (p == end) return 0;
            p++;
        }
        if (p == end) return 1;
        if (*p != ',') return 0;
        p++;
    }
}

#define DROPBEAR_LINE_MAX 3000 /* MAX_AUTHKEYS_LINE: a longer line is skipped */

/* 1 when the Hub's SSH server logs in with this line: the shape Dropbear reads, as
 * has_ed25519_user_key() in payload/scripts/update.sh (the table of tests/test_ssh_ed25519_checks.py
 * is repeated in tests/test_ssh_keys.c): "ssh-ed25519" at the start of the line, or after blanks, one
 * options field of known options and one blank; then one space, the whole key blob, and a space or
 * the end. */
static int dropbear_takes(const char *line, size_t len) {
    static const char type[] = "ssh-ed25519 ";
    const size_t tl = sizeof(type) - 1;
    if (len > DROPBEAR_LINE_MAX) return 0;
    if (len > 0 && line[len - 1] == '\r') len--;
    size_t i = 0;
    if (!(len >= tl && memcmp(line, type, tl) == 0)) {
        while (i < len && is_blank(line[i])) i++;
        size_t o0 = i;
        int inq = 0;
        while (i < len && (inq || !is_blank(line[i]))) {
            if (line[i] == '"') inq = !inq; /* also after a '\': Dropbear looks for the end this way */
            i++;
        }
        if (inq || i == o0 || i == len || !dropbear_options_ok(line + o0, line + i)) return 0;
        i++; /* one blank */
        if (len - i < tl || memcmp(line + i, type, tl) != 0) return 0;
    }
    i += tl;
    size_t b0 = i;
    while (i < len && line[i] != ' ') i++;
    if (i - b0 != 68) return 0; /* the blob of an Ed25519 key, base64 without padding */
    unsigned char blob[SSH_KEY_BLOB_MAX];
    size_t blen = 0;
    if (b64_decode_strict(line + b0, i - b0, blob, sizeof(blob), &blen) != 0) return 0;
    return check_blob(&key_types[0], blob, blen, 1) == SSH_KEY_OK;
}

int ssh_key_parse_line(const char *line, size_t len, struct ssh_key_entry *out) {
    if (!line || !out) return -1;
    memset(out, 0, sizeof(*out));
    size_t whole = len;
    while (len > 0 && (line[len - 1] == '\r' || is_blank(line[len - 1]))) len--;
    size_t i = 0;
    while (i < len && is_blank(line[i])) i++;
    if (i == len || line[i] == '#') return -1;

    size_t t0 = i, t1 = i;
    while (t1 < len && !is_blank(line[t1])) t1++;
    const struct key_type *kt = find_type(line + t0, t1 - t0);
    if (!kt) {
        /* options: up to the first blank outside double quotes */
        size_t j = i;
        int inq = 0;
        while (j < len) {
            char c = line[j];
            if (inq && c == '\\' && j + 1 < len) {
                j += 2;
                continue;
            }
            if (c == '"') inq = !inq;
            else if (!inq && is_blank(c)) break;
            j++;
        }
        if (inq) return -1;
        while (j < len && is_blank(line[j])) j++;
        t0 = j;
        t1 = j;
        while (t1 < len && !is_blank(line[t1])) t1++;
        kt = find_type(line + t0, t1 - t0);
        if (!kt) return -1;
        out->has_options = 1;
    }
    size_t b0 = t1;
    while (b0 < len && is_blank(line[b0])) b0++;
    size_t b1 = b0;
    while (b1 < len && !is_blank(line[b1])) b1++;
    if (b0 == b1 || b1 - b0 > SSH_KEY_B64_MAX) return -1;
    unsigned char blob[SSH_KEY_BLOB_MAX];
    size_t blen = 0;
    if (b64_decode_strict(line + b0, b1 - b0, blob, sizeof(blob), &blen) != 0) return -1;
    if (check_blob(kt, blob, blen, 0) != SSH_KEY_OK) return -1;
    size_t c0 = b1;
    while (c0 < len && is_blank(line[c0])) c0++;

    snprintf(out->type, sizeof(out->type), "%s", kt->name);
    ssh_key_fingerprint(blob, blen, out->fingerprint);
    copy_comment(out->comment, line + c0, len - c0);
    out->usable = kt->kind == KIND_ED25519 && dropbear_takes(line, whole);
    return 0;
}

/* Calls fn for each line of content (without its '\n'); stops when fn returns non-zero */
typedef int (*line_fn)(const char *line, size_t len, void *ctx);
static void each_line(const char *content, line_fn fn, void *ctx) {
    const char *p = content;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (fn(p, len, ctx)) return;
        if (!nl) break;
        p = nl + 1;
    }
}

struct list_ctx {
    struct ssh_key_entry *out;
    int max;
    int count;
};

static int list_line(const char *line, size_t len, void *vctx) {
    struct list_ctx *c = vctx;
    struct ssh_key_entry e;
    if (ssh_key_parse_line(line, len, &e) != 0) return 0;
    /* the same key on several lines is one entry: usable when the server takes any of them */
    for (int i = 0; c->out && i < c->count && i < c->max; i++) {
        if (strcmp(c->out[i].fingerprint, e.fingerprint) == 0) {
            c->out[i].usable |= e.usable;
            c->out[i].has_options |= e.has_options;
            return 0;
        }
    }
    if (c->out && c->count < c->max) c->out[c->count] = e;
    c->count++;
    return 0;
}

int ssh_keys_list_content(const char *content, struct ssh_key_entry *out, int max) {
    struct list_ctx c = {out, max, 0};
    each_line(content, list_line, &c);
    return c.count;
}

struct find_ctx {
    const char *fp;
    int found;
    int found_usable; /* on a line the server logs in with */
    int ed25519; /* lines the Hub's SSH server logs in with (usable Ed25519 keys) */
};

static int find_line(const char *line, size_t len, void *vctx) {
    struct find_ctx *c = vctx;
    struct ssh_key_entry e;
    if (ssh_key_parse_line(line, len, &e) != 0) return 0;
    if (e.usable) c->ed25519++;
    if (strcmp(e.fingerprint, c->fp) == 0) {
        c->found = 1;
        c->found_usable |= e.usable;
    }
    return 0;
}

int ssh_keys_add_content(const char *content, const char *canon_line, char **out) {
    if (!out) return SSH_KEY_ERR_WRITE;
    *out = NULL;
    if (!content) content = "";
    struct ssh_key_entry e;
    if (!canon_line || ssh_key_parse_line(canon_line, strlen(canon_line), &e) != 0) return SSH_KEY_ERR_BLOB;
    struct find_ctx f = {e.fingerprint, 0, 0, 0};
    each_line(content, find_line, &f);
    /* An Ed25519 key that is only on lines the server skips is added again on a line it takes:
     * refusing it would leave its owner locked out. The skipped lines stay; one remove takes all. */
    if (f.found_usable || (f.found && !e.usable)) return SSH_KEY_ERR_DUPLICATE;
    /* hub_sshd and rc.sh clear the unit id password and start Dropbear without password logins
     * once the file holds any key line, and Dropbear takes only Ed25519 user keys: a first RSA or
     * ECDSA key would lock the Hub */
    if (strcmp(e.type, "ssh-ed25519") != 0 && f.ed25519 == 0) return SSH_KEY_ERR_ED25519_FIRST;
    if (!f.found && ssh_keys_list_content(content, NULL, 0) >= SSH_KEYS_MAX) return SSH_KEY_ERR_FULL;
    size_t cl = strlen(content), ll = strlen(canon_line);
    int need_nl = cl > 0 && content[cl - 1] != '\n';
    if (cl + ll + 2 > SSH_KEYS_FILE_MAX) return SSH_KEY_ERR_FULL;
    char *buf = malloc(cl + (size_t)need_nl + ll + 2);
    if (!buf) return SSH_KEY_ERR_WRITE;
    memcpy(buf, content, cl);
    size_t o = cl;
    if (need_nl) buf[o++] = '\n';
    memcpy(buf + o, canon_line, ll);
    o += ll;
    buf[o++] = '\n';
    buf[o] = '\0';
    *out = buf;
    return SSH_KEY_OK;
}

struct remove_ctx {
    const char *fp;
    char *buf;
    size_t len;
    int removed;
    int left;
    int left_ed25519; /* usable Ed25519 lines left */
    struct ssh_key_entry entry;
};

static int remove_line(const char *line, size_t len, void *vctx) {
    struct remove_ctx *c = vctx;
    struct ssh_key_entry e;
    int is_key = ssh_key_parse_line(line, len, &e) == 0;
    if (is_key && strcmp(e.fingerprint, c->fp) == 0) {
        if (!c->removed) c->entry = e;
        c->entry.usable |= e.usable;
        c->removed++;
        return 0;
    }
    if (is_key) {
        c->left++;
        if (e.usable) c->left_ed25519++;
    }
    memcpy(c->buf + c->len, line, len);
    c->len += len;
    c->buf[c->len++] = '\n';
    return 0;
}

int ssh_keys_remove_content(const char *content, const char *fingerprint, char **out,
                            struct ssh_key_entry *removed) {
    if (!out) return SSH_KEY_ERR_WRITE;
    *out = NULL;
    if (!content) content = "";
    if (!fingerprint || !fingerprint[0]) return SSH_KEY_ERR_NOT_FOUND;
    struct remove_ctx c;
    memset(&c, 0, sizeof(c));
    c.fp = fingerprint;
    c.buf = malloc(strlen(content) + 2);
    if (!c.buf) return SSH_KEY_ERR_WRITE;
    each_line(content, remove_line, &c);
    c.buf[c.len] = '\0';
    int rc = SSH_KEY_OK;
    if (!c.removed) rc = SSH_KEY_ERR_NOT_FOUND;
    else if (c.left == 0) rc = SSH_KEY_ERR_LAST;
    /* the type, not usable: Dropbear may still log in with a line that counts as not usable */
    else if (strcmp(c.entry.type, "ssh-ed25519") == 0 && c.left_ed25519 == 0) rc = SSH_KEY_ERR_LAST_ED25519;
    if (rc != SSH_KEY_OK) {
        free(c.buf);
        return rc;
    }
    if (removed) *removed = c.entry;
    *out = c.buf;
    return SSH_KEY_OK;
}

/* ---- the file ---- */

const char *ssh_keys_path(char *buf, size_t size) {
    const char *env = getenv("HARMONY_AUTHORIZED_KEYS");
    if (env && env[0]) {
        snprintf(buf, size, "%s", env);
        return buf;
    }
    char home[256] = "";
    FILE *f = fopen("/etc/passwd", "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "root:", 5) != 0) continue;
            /* name:password:uid:gid:gecos:home:shell */
            char *p = line;
            for (int field = 0; field < 5 && p; field++) {
                p = strchr(p, ':');
                if (p) p++;
            }
            if (p && *p == '/') {
                size_t l = strcspn(p, ":\r\n");
                if (l < sizeof(home)) {
                    memcpy(home, p, l);
                    home[l] = '\0';
                }
            }
            break;
        }
        fclose(f);
    }
    if (!home[0]) snprintf(home, sizeof(home), "%s", SSH_KEYS_DEFAULT_HOME);
    size_t hl = strlen(home);
    while (hl > 1 && home[hl - 1] == '/') home[--hl] = '\0';
    snprintf(buf, size, "%s/.ssh/authorized_keys", hl == 1 ? "" : home);
    return buf;
}

int ssh_keys_read_file(const char *path, char **content) {
    *content = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno != ENOENT) return SSH_KEY_ERR_READ;
        *content = calloc(1, 1);
        return *content ? SSH_KEY_OK : SSH_KEY_ERR_READ;
    }
    char *buf = malloc(SSH_KEYS_FILE_MAX + 1);
    if (!buf) {
        fclose(f);
        return SSH_KEY_ERR_READ;
    }
    size_t n = fread(buf, 1, SSH_KEYS_FILE_MAX + 1, f);
    int bad = ferror(f) || n > SSH_KEYS_FILE_MAX || memchr(buf, '\0', n) != NULL;
    fclose(f);
    if (bad) {
        free(buf);
        return SSH_KEY_ERR_READ;
    }
    buf[n] = '\0';
    *content = buf;
    return SSH_KEY_OK;
}

/* Creates the key file's directory and its parent (0700) when missing. A directory named .ssh
 * gets mode 0700 and its parent (root's home) loses group and other write: Dropbear refuses every
 * key when either can be written by others. */
static void make_parent_dirs(const char *path) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (!slash || slash == dir) return;
    *slash = '\0';
    char *up = strrchr(dir, '/');
    int is_ssh = up && strcmp(up + 1, ".ssh") == 0;
    if (up && up != dir) {
        struct stat st;
        *up = '\0';
        (void)mkdir(dir, 0700);
        if (is_ssh && stat(dir, &st) == 0 && (st.st_mode & 022)) (void)chmod(dir, st.st_mode & 07755);
        *up = '/';
    }
    (void)mkdir(dir, 0700);
    if (is_ssh) (void)chmod(dir, 0700);
}

int ssh_keys_write_file(const char *path, const char *content) {
    char target[PATH_MAX];
    char tmp[PATH_MAX + 64];
    struct stat st;
    if (!path || !content) return SSH_KEY_ERR_WRITE;
    if (lstat(path, &st) == 0 && S_ISLNK(st.st_mode) && realpath(path, target)) path = target;
    make_parent_dirs(path);
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%d.%ld", path, (int)getpid(), atomic_file_thread_id());
    if (n < 0 || (size_t)n >= sizeof(tmp)) return SSH_KEY_ERR_WRITE;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return SSH_KEY_ERR_WRITE;
    const char *p = content;
    size_t left = strlen(content);
    int failed = 0;
    while (left > 0) {
        ssize_t w = write(fd, p, left);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) {
            failed = 1;
            break;
        }
        p += w;
        left -= (size_t)w;
    }
    /* Dropbear refuses a key file that others can write */
    if (!failed && fchmod(fd, 0600) != 0) failed = 1;
    if (!failed && fsync(fd) != 0) failed = 1;
    if (close(fd) != 0) failed = 1;
    if (failed || rename(tmp, path) != 0) {
        unlink(tmp);
        return SSH_KEY_ERR_WRITE;
    }
    atomic_file_sync_dir(path);
    return SSH_KEY_OK;
}

static pthread_mutex_t g_keys_lock = PTHREAD_MUTEX_INITIALIZER;

int ssh_keys_list_file(const char *path, struct ssh_key_entry *out, int max, int *count) {
    char *content = NULL;
    pthread_mutex_lock(&g_keys_lock);
    int rc = ssh_keys_read_file(path, &content);
    pthread_mutex_unlock(&g_keys_lock);
    if (rc != SSH_KEY_OK) return rc;
    int n = ssh_keys_list_content(content, out, max);
    if (count) *count = n;
    free(content);
    return SSH_KEY_OK;
}

int ssh_keys_add_file(const char *path, const char *text, struct ssh_key_entry *added) {
    struct ssh_key_entry e;
    char *canon = malloc(SSH_KEY_LINE_MAX + 2);
    if (!canon) return SSH_KEY_ERR_WRITE;
    int rc = ssh_key_validate_new(text, &e, canon, SSH_KEY_LINE_MAX + 2);
    if (rc != SSH_KEY_OK) {
        free(canon);
        return rc;
    }
    pthread_mutex_lock(&g_keys_lock);
    char *content = NULL, *next = NULL;
    rc = ssh_keys_read_file(path, &content);
    if (rc == SSH_KEY_OK) rc = ssh_keys_add_content(content, canon, &next);
    if (rc == SSH_KEY_OK) rc = ssh_keys_write_file(path, next);
    pthread_mutex_unlock(&g_keys_lock);
    free(content);
    free(next);
    free(canon);
    if (rc == SSH_KEY_OK && added) *added = e;
    return rc;
}

int ssh_keys_remove_file(const char *path, const char *fingerprint, struct ssh_key_entry *removed) {
    pthread_mutex_lock(&g_keys_lock);
    char *content = NULL, *next = NULL;
    int rc = ssh_keys_read_file(path, &content);
    if (rc == SSH_KEY_OK) rc = ssh_keys_remove_content(content, fingerprint, &next, removed);
    if (rc == SSH_KEY_OK) rc = ssh_keys_write_file(path, next);
    pthread_mutex_unlock(&g_keys_lock);
    free(content);
    free(next);
    return rc;
}
