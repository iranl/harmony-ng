/* Classic Bluetooth HID remote as a Hub input (bt_classic_input.h). Registration: an inquiry
 * (LIAC or GIAC per plugin pairing metadata) finds a device matching the plugin's Class of Device,
 * and the Hub opens its HID channels without authentication. From then on the remote connects to
 * the Hub when a key is pressed: build/patches/btstack.patch lets its address open the HID
 * channels without authentication (bt_main.c's exemption asks bt_classic_input_is_ours) and hands
 * its DATA reports here raw (hid_device would check them against the keyboard descriptor). A
 * report's key code becomes a button name for dispatch_button_event (bt_main.c passes it in), the
 * path of the BLE remote: what the key does is the remote map's business, not this file's. */
#include "bt_classic_input.h"
#include "bt_pairing.h"
#include "../plugin_defs.h"
#include "../atomic_file.h"

#define CLASSIC_INQUIRY_UNITS 8  /* 8 x 1.28 s */
#define CLASSIC_LIAC          0x9E8B00
#define CLASSIC_GIAC          0x9E8B33

/* Only the plugin manager writes this fixed-size file in RAM, replacing it
 * atomically. Keep its inode open to detect a replacement even in one tick. */
static int s_profile_fd = -1;
static remote_input_t s_profile;

static bool profile_ready(void) {
    struct stat current, cached;
    if (stat(CLASSIC_INPUT_PATH, &current) == 0 && S_ISREG(current.st_mode) &&
        current.st_size == (off_t)sizeof(s_profile)) {
        if (s_profile_fd >= 0 && fstat(s_profile_fd, &cached) == 0 &&
            cached.st_dev == current.st_dev && cached.st_ino == current.st_ino) return true;
        int fd = open(CLASSIC_INPUT_PATH, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd >= 0) {
            if (read(fd, &s_profile, sizeof(s_profile)) == (ssize_t)sizeof(s_profile) &&
                s_profile.key_offset < s_profile.length && s_profile.state_offset < s_profile.length &&
                s_profile.key_offset >= 2 && s_profile.state_offset >= 2 &&
                memchr(s_profile.pin, 0, sizeof(s_profile.pin))) {
                if (s_profile_fd >= 0) close(s_profile_fd);
                s_profile_fd = fd;
                return true;
            }
            close(fd);
        }
    }
    if (s_profile_fd >= 0) close(s_profile_fd);
    s_profile_fd = -1;
    return false;
}

static bd_addr_t s_addr;          /* the registered remote */
static bool s_have;
static uint16_t s_cid;            /* its HID link, 0 while down */
static bool s_pairing;            /* registration running */
static bool s_found;              /* the inquiry found a remote */
static bd_addr_t s_pair_addr;
static bool s_connecting;         /* the Hub opens the found remote's channels */
static bool s_drop;               /* a registration cancelled while its connect was under way: */
static bd_addr_t s_drop_addr;     /* that link is still ours, and is closed when it opens */
static char s_active[24];         /* the button held down, "" none */
static char s_addr_str[18];
static void (*s_on_button)(const char *btn, int is_press);

static void status_changed(void) {
    update_status(app_state == APP_READY ? "ready" : "standby");
}

static void save(void) {
    if (s_have) {
        char line[32];
        snprintf(line, sizeof(line), "%s\n", bd_addr_to_str(s_addr));
        atomic_file_write(CLASSIC_INPUT_FILE, line, strlen(line));
    } else {
        unlink(CLASSIC_INPUT_FILE);
    }
}

static void load(void) {
    s_have = false;
    FILE *f = fopen(CLASSIC_INPUT_FILE, "r");
    if (!f) return;
    char line[32] = "";
    unsigned int b[6];
    if (fgets(line, sizeof(line), f) &&
        sscanf(line, "%2x:%2x:%2x:%2x:%2x:%2x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6) {
        for (int i = 0; i < 6; i++) s_addr[i] = (uint8_t)b[i];
        s_have = true;
    }
    fclose(f);
}

const char *bt_classic_input_addr_str(void) {
    if (!s_have) return "";
    snprintf(s_addr_str, sizeof(s_addr_str), "%s", bd_addr_to_str(s_addr));
    return s_addr_str;
}
bool bt_classic_input_connected(void) { return s_cid != 0; }
bool bt_classic_input_pairing(void) { return s_pairing; }

static bool is_registered(const uint8_t *addr) {
    return s_have && memcmp(addr, s_addr, 6) == 0;
}

static bool is_being_registered(const uint8_t *addr) {
    return s_pairing && s_found && memcmp(addr, s_pair_addr, 6) == 0;
}

static bool is_dropped(const uint8_t *addr) {
    return s_drop && memcmp(addr, s_drop_addr, 6) == 0;
}

bool bt_classic_input_is_ours(const bd_addr_t addr) {
    return is_dropped(addr) || ((is_registered(addr) || is_being_registered(addr)) && profile_ready());
}

static const char *input_name(uint8_t code) {
    for (int i = 0; i < INPUT_MAX_KEYS && s_profile.keys[i].name[0]; i++) {
        const char *name = s_profile.keys[i].name;
        if (s_profile.keys[i].code == code && memchr(name, 0, sizeof(s_profile.keys[i].name)))
            return name;
    }
    return NULL;
}

const char *bt_classic_input_button_name(uint8_t code) {
    return profile_ready() ? input_name(code) : NULL;
}

int bt_classic_input_button_code(const char *name) {
    if (!name || !profile_ready()) return -1;
    for (int i = 0; i < INPUT_MAX_KEYS && s_profile.keys[i].name[0]; i++) {
        if (memchr(s_profile.keys[i].name, 0, sizeof(s_profile.keys[i].name)) &&
            strcmp(s_profile.keys[i].name, name) == 0) return s_profile.keys[i].code;
    }
    return -1;
}

int bt_classic_input_ps3_code(const char *name) {
    return profile_ready() && s_profile.ps3_codes ? bt_classic_input_button_code(name) : -1;
}

static void button(const char *btn, int is_press) {
    if (s_on_button) s_on_button(btn, is_press);
}

static void release_active(void) {
    if (!s_active[0]) return;
    button(s_active, 0);
    s_active[0] = '\0';
}

bool bt_classic_input_report(uint16_t hid_cid, const uint8_t *packet, uint16_t size) {
    if (hid_cid == 0 || hid_cid != s_cid) return false;
    if (!profile_ready()) {
        bt_classic_input_poll();
        return true;
    }
    if (size < s_profile.length || packet[0] != 0xA1 || packet[1] != s_profile.id) return true;
    if (packet[s_profile.state_offset] != s_profile.down) {
        release_active();
        status_changed();
        return true;
    }
    uint8_t code = packet[s_profile.key_offset];
    const char *btn = code == s_profile.no_key ? NULL : input_name(code);
    if (!btn) {
        hub_bt_log_debug("Classic HID input: report without a known key");
        return true;
    }
    if (s_active[0] && strcmp(s_active, btn) == 0) {
        button(btn, 2 /* hold/repeat */);
        return true;
    }
    release_active();
    snprintf(s_active, sizeof(s_active), "%s", btn);
    button(s_active, 1);
    /* dispatch_button_event marks the BLE remote ready: give the status its real state back */
    status_changed();
    return true;
}

void bt_classic_input_init(void (*on_button)(const char *btn, int is_press)) {
    s_on_button = on_button;
    load();
    if (s_have) {
        char msg[96];
        snprintf(msg, sizeof(msg), "Classic HID input: %s registered, its keys go through the remote map", bd_addr_to_str(s_addr));
        log_msg(msg);
    }
}

static void pairing_end(const char *why) {
    s_pairing = false;
    s_found = false;
    s_connecting = false;
    gap_inquiry_set_lap(CLASSIC_GIAC);
    char msg[128];
    snprintf(msg, sizeof(msg), "Classic HID input: registration ended (%s)", why);
    log_msg(msg);
    status_changed();
}

void bt_classic_input_pair_start(void) {
    if (s_pairing || !profile_ready()) return;
    s_pairing = true;
    s_found = false;
    s_connecting = false;
    gap_inquiry_set_lap(s_profile.limited_inquiry ? CLASSIC_LIAC : CLASSIC_GIAC);
    int err = gap_inquiry_start(CLASSIC_INQUIRY_UNITS);
    char msg[128];
    snprintf(msg, sizeof(msg), "Classic HID input: looking for a matching remote in pairing mode, err=%d", err);
    log_msg(msg);
    if (err) pairing_end("inquiry could not start");
    else status_changed();
}

static void disconnect_input(void) {
    release_active();
    if (s_cid) hid_device_disconnect(s_cid);
    s_cid = 0;
    if (s_pairing && !s_connecting) gap_inquiry_stop();
    if (s_pairing && s_connecting) {
        /* the connect cannot be called back: its opened event must still find it ours, not a host */
        memcpy(s_drop_addr, s_pair_addr, 6);
        s_drop = true;
    }
    if (s_pairing) pairing_end("cancelled");
}

/* A stop or uninstall also releases a held key when no further report arrives.
 * Do no polling I/O at all for sleeping or unregistered remotes. */
void bt_classic_input_poll(void) {
    if ((s_pairing || s_cid) && !profile_ready()) {
        disconnect_input();
        status_changed();
    }
}

void bt_classic_input_forget(void) {
    disconnect_input();
    bool had = s_have;
    s_have = false;
    memset(s_addr, 0, sizeof(s_addr));
    save();
    log_msg(had ? "Classic HID input: remote forgotten" : "Classic HID input: no remote to forget");
    status_changed();
}

void bt_classic_input_inquiry_result(const bd_addr_t addr, uint32_t cod) {
    if (!s_pairing || s_found || !profile_ready() || !bt_classic_input_cod_matches(cod, s_profile.cod)) return;
    /* not a host the Hub knows */
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, addr, 6) == 0) return;
    }
    s_found = true;
    memcpy(s_pair_addr, addr, 6);
    char msg[96];
    snprintf(msg, sizeof(msg), "Classic HID input: found %s (class 0x%06x)", bd_addr_to_str(addr), (unsigned)cod);
    log_msg(msg);
    gap_inquiry_stop(); /* the connect waits for the inquiry to end */
}

void bt_classic_input_inquiry_complete(void) {
    bt_classic_input_poll();
    if (!s_pairing || s_connecting) return;
    if (!s_found) {
        pairing_end("no matching remote in pairing mode found");
        return;
    }
    /* the remote holds no link key: bt_classic_input_is_ours exempts its channels from authentication */
    uint16_t cid = 0;
    uint8_t status = hid_device_connect(s_pair_addr, &cid);
    if (status != ERROR_CODE_SUCCESS) {
        char msg[96];
        snprintf(msg, sizeof(msg), "connect failed, status 0x%02x", status);
        pairing_end(msg);
        return;
    }
    s_connecting = true;
}

bool bt_classic_input_on_opened(uint8_t status, uint16_t cid, const bd_addr_t addr) {
    bt_classic_input_poll();
    if (is_dropped(addr) && !is_being_registered(addr)) {
        s_drop = false;
        if (status == ERROR_CODE_SUCCESS && cid) hid_device_disconnect(cid);
        log_msg("Classic HID input: a registration forgotten while it connected, its link is closed");
        return true;
    }
    bool registering = is_being_registered(addr);
    if (!registering && !is_registered(addr)) return false;
    if (!profile_ready()) {
        if (status == ERROR_CODE_SUCCESS && cid) hid_device_disconnect(cid);
        return true;
    }
    char msg[128];
    if (status != ERROR_CODE_SUCCESS) {
        if (registering) {
            snprintf(msg, sizeof(msg), "opening %s failed, status 0x%02x", bd_addr_to_str(addr), status);
            pairing_end(msg);
        }
        return true;
    }
    if (registering) {
        /* one Classic HID input at a time: a remote registered before is replaced. Its key still
         * held is released first, as its link's closed event will no longer match s_cid. */
        if (s_cid && s_cid != cid) {
            release_active();
            if (memcmp(s_addr, addr, 6) != 0) hid_device_disconnect(s_cid);
        }
        memcpy(s_addr, addr, 6);
        s_have = true;
        save();
        s_cid = cid;
        snprintf(msg, sizeof(msg), "Classic HID input: registered %s", bd_addr_to_str(addr));
        log_msg(msg);
        pairing_end("registered");
        return true;
    }
    s_cid = cid;
    snprintf(msg, sizeof(msg), "Classic HID input: %s connected", bd_addr_to_str(addr));
    hub_bt_log_debug(msg);
    status_changed();
    return true;
}

bool bt_classic_input_pin_request(const bd_addr_t addr) {
    if (!is_being_registered(addr) || !profile_ready() || !s_profile.pin[0]) return false;
    log_msg("Classic HID input: the remote asks for its PIN, answering from plugin pairing metadata");
    gap_pin_code_response((uint8_t *)addr, s_profile.pin);
    return true;
}

bool bt_classic_input_on_closed(uint16_t cid) {
    if (cid == 0 || cid != s_cid) return false;
    s_cid = 0;
    /* the remote sleeps between keys: a key still held is released */
    release_active();
    hub_bt_log_debug("Classic HID input: link closed (it sleeps between keys)");
    status_changed();
    return true;
}
