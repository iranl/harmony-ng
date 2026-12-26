#ifndef SSH_KEYS_H
#define SSH_KEYS_H

/* Root's SSH authorized_keys on the Hub, managed from the web UI (docs/API.md 11.8, issue #931).
 *
 * The file is the one the Hub's Dropbear reads: .ssh/authorized_keys in root's home directory
 * (from /etc/passwd, /home/root when it names none). The environment variable
 * HARMONY_AUTHORIZED_KEYS names another file (host tests). Lines this code does not take as a key
 * (comments, keys with options, other types) are kept as they are when the file is written.
 *
 * Key lines added here are checked strictly: one line of printable ASCII, a known key type first
 * (no options such as command= or from=), a base64 blob whose embedded type string is that type
 * and whose structure is a whole key of that type, then an optional comment. Keys are named by
 * their OpenSSH SHA256 fingerprint ("SHA256:" and the unpadded base64 of the SHA-256 of the blob).
 * Nothing here logs key material. */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SSH_KEYS_MAX 32            /* keys in the file (an add past it is refused) */
#define SSH_KEY_LINE_MAX 4096      /* bytes of one key line an add takes */
#define SSH_KEY_COMMENT_MAX 256    /* bytes of a comment, NUL included */
#define SSH_KEY_TYPE_MAX 40        /* "sk-ecdsa-sha2-nistp256@openssh.com" fits */
#define SSH_KEY_FP_MAX 52          /* "SHA256:" + 43 characters + NUL */
#define SSH_KEYS_FILE_MAX 65536    /* a larger authorized_keys is not read or changed */
#define SSH_KEYS_DEFAULT_HOME "/home/root"

/* Results; the HTTP route maps them to status codes (ssh_keys_http_status) */
enum ssh_key_result {
    SSH_KEY_OK = 0,
    SSH_KEY_ERR_EMPTY = 1,       /* no key given */
    SSH_KEY_ERR_TOO_LONG = 2,    /* over SSH_KEY_LINE_MAX bytes */
    SSH_KEY_ERR_MULTILINE = 3,   /* more than one line */
    SSH_KEY_ERR_CONTROL = 4,     /* control or non-ASCII characters */
    SSH_KEY_ERR_OPTIONS = 5,     /* starts with key options (command=, from=, ...) */
    SSH_KEY_ERR_TYPE = 6,        /* not one of the key types taken */
    SSH_KEY_ERR_BASE64 = 7,      /* the key data is not base64 */
    SSH_KEY_ERR_BLOB = 8,        /* the key data is not a whole key of the type named */
    SSH_KEY_ERR_WEAK = 9,        /* RSA key under 2048 bits */
    SSH_KEY_ERR_COMMENT = 10,    /* comment longer than SSH_KEY_COMMENT_MAX - 1 bytes */
    SSH_KEY_ERR_DUPLICATE = 11,  /* the key is in the file already */
    SSH_KEY_ERR_FULL = 12,       /* SSH_KEYS_MAX keys in the file already */
    SSH_KEY_ERR_NOT_FOUND = 13,  /* no key with that fingerprint */
    SSH_KEY_ERR_LAST = 14,       /* removing it would leave no key */
    SSH_KEY_ERR_LAST_ED25519 = 15, /* removing it would leave no Ed25519 key */
    SSH_KEY_ERR_READ = 16,       /* the file cannot be read, or is over SSH_KEYS_FILE_MAX */
    SSH_KEY_ERR_WRITE = 17,      /* the file could not be written (left as it was) */
    SSH_KEY_ERR_ED25519_FIRST = 18, /* not Ed25519 while the file holds no Ed25519 key */
};

struct ssh_key_entry {
    char type[SSH_KEY_TYPE_MAX];
    char fingerprint[SSH_KEY_FP_MAX];
    /* printable ASCII only: any other byte of the file's comment is shown as '?' */
    char comment[SSH_KEY_COMMENT_MAX];
    int has_options; /* the file's line starts with key options (listed, never written here) */
    int usable;      /* the Hub's SSH server logs in with it: Ed25519 in the line shape Dropbear reads */
};

/* An English sentence for a result, for the API's error text */
const char *ssh_key_result_text(int result);
/* The HTTP status for a result (400, 409, 404, 500) */
int ssh_key_result_http_status(int result);

/* "SHA256:<base64 of the SHA-256 of blob, no padding>" into out (SSH_KEY_FP_MAX bytes) */
void ssh_key_fingerprint(const unsigned char *blob, size_t len, char out[SSH_KEY_FP_MAX]);

/* Checks a public key line a user pasted (one trailing line break is allowed). On SSH_KEY_OK,
 * out describes it and canon (at least SSH_KEY_LINE_MAX + 2 bytes) holds the line to store:
 * "<type> <base64>[ <comment>]" with blanks squeezed at the ends. */
int ssh_key_validate_new(const char *text, struct ssh_key_entry *out, char *canon, size_t canon_sz);

/* One line of an authorized_keys file (no line break): 0 and *out filled when it holds a key of a
 * known type (options allowed) whose blob decodes and names that type, else -1. */
int ssh_key_parse_line(const char *line, size_t len, struct ssh_key_entry *out);

/* The keys of a file's content (NUL-terminated), at most max into out, each fingerprint once;
 * returns how many there are in all (may be more than max). */
int ssh_keys_list_content(const char *content, struct ssh_key_entry *out, int max);

/* The content with canon_line added at the end (*out malloc'd, the caller frees). Refused with
 * SSH_KEY_ERR_DUPLICATE / SSH_KEY_ERR_FULL. An Ed25519 key that is only on lines the Hub's SSH
 * server skips (not usable) is no duplicate: it is added, and those lines stay. */
int ssh_keys_add_content(const char *content, const char *canon_line, char **out);

/* The content without the lines of the key with this fingerprint (*out malloc'd). Refused with
 * SSH_KEY_ERR_NOT_FOUND, SSH_KEY_ERR_LAST (no key would be left) and SSH_KEY_ERR_LAST_ED25519 (the
 * key is an Ed25519 key, usable or not, and no usable key would be left: the Hub's SSH server takes
 * Ed25519 keys only, in the line shape it reads). On SSH_KEY_OK *removed is the key's entry. */
int ssh_keys_remove_content(const char *content, const char *fingerprint, char **out,
                            struct ssh_key_entry *removed);

/* The file's path into buf: $HARMONY_AUTHORIZED_KEYS, else <root's home>/.ssh/authorized_keys */
const char *ssh_keys_path(char *buf, size_t size);

/* Reads the file: SSH_KEY_OK and *content (malloc'd; "" when there is no file), or
 * SSH_KEY_ERR_READ */
int ssh_keys_read_file(const char *path, char **content);

/* Replaces the file: a temporary file in the same directory, written, synced, mode 0600, renamed
 * over it, then the directory synced. The .ssh directory is created (0700) when missing. A path
 * that is a symbolic link is written through. SSH_KEY_OK or SSH_KEY_ERR_WRITE. */
int ssh_keys_write_file(const char *path, const char *content);

/* Read, change and write the file under one lock (the HTTP workers are threads). */
int ssh_keys_list_file(const char *path, struct ssh_key_entry *out, int max, int *count);
int ssh_keys_add_file(const char *path, const char *text, struct ssh_key_entry *added);
int ssh_keys_remove_file(const char *path, const char *fingerprint, struct ssh_key_entry *removed);

#ifdef __cplusplus
}
#endif

#endif /* SSH_KEYS_H */
