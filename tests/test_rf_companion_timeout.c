/*
 * test_rf_companion_timeout.c - A held companion (stock protocol) key whose key-up packet
 * is lost must be released by check_companion_timeouts() after 30 s, and the hold repeats
 * must stop. Runs the real rf_keymap.c and its dispatch worker with a test clock and
 * counts the actions of the /api/button-press bodies it posts.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

#include "rf_keymap.h"
int g_log_level = 3; /* hub_log.h: every line, as before the levels */

volatile bool g_running = true;
static volatile uint64_t s_now_ms = 0;
uint64_t get_monotonic_ms(void) { return s_now_ms; }
void mark_remote_slot_active(uint8_t slot) { (void)slot; }
bool is_companion_slot(uint8_t slot) { (void)slot; return false; }
/* a paired screen remote: the map stays cached until the test invalidates it */
bool rf_slot_keeps_pushed_map(uint8_t slot) { (void)slot; return true; }
bool is_smart_keyboard_slot(uint8_t slot) { return slot == 2; }
void rf_note_slot_family(uint8_t slot, remote_model_t family) { (void)slot; (void)family; }

static pthread_mutex_t s_log_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_actions[256][16];
static char s_buttons[256][32];
static int s_action_count = 0;

int http_post_local(int port, const char *path, const char *body) {
    (void)port;
    if (strcmp(path, "/api/button-press") != 0 || !body) return 200;
    const char *a = strstr(body, "\"action\":\"");
    if (!a) return 200;
    a += strlen("\"action\":\"");
    const char *b = strstr(body, "\"button\":\"");
    if (b) b += strlen("\"button\":\"");
    pthread_mutex_lock(&s_log_lock);
    if (s_action_count < 256) {
        size_t n = strcspn(a, "\"");
        if (n >= sizeof(s_actions[0])) n = sizeof(s_actions[0]) - 1;
        memcpy(s_actions[s_action_count], a, n);
        s_actions[s_action_count][n] = '\0';
        if (b) {
            size_t bn = strcspn(b, "\"");
            if (bn >= sizeof(s_buttons[0])) bn = sizeof(s_buttons[0]) - 1;
            memcpy(s_buttons[s_action_count], b, bn);
            s_buttons[s_action_count][bn] = '\0';
        } else {
            s_buttons[s_action_count][0] = '\0';
        }
        s_action_count++;
    }
    pthread_mutex_unlock(&s_log_lock);
    return 200;
}

static int s_failures = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("  [ok] %s\n", msg); \
    else { printf("  [FAIL] %s\n", msg); s_failures++; } \
} while (0)

static int action_count(void) {
    pthread_mutex_lock(&s_log_lock);
    int n = s_action_count;
    pthread_mutex_unlock(&s_log_lock);
    return n;
}

/* Move the clock and give the dispatch worker (which polls the timeouts every 20 ms and
 * sends what is queued) time to post until `want` events were seen, or 1 s at most. */
static void advance_to(uint64_t t, int want) {
    s_now_ms = t;
    for (int i = 0; i < 100 && action_count() < want; i++) usleep(10000);
    usleep(60000);
}

int main(void) {
    printf("[*] test_rf_companion_timeout\n");

    const uint64_t t0 = 1000;
    s_now_ms = t0;
    pthread_t th;
    pthread_create(&th, NULL, dispatch_worker, NULL);

    /* Key-down of Volume Up (consumer usage 0x00E9) from companion slot 1 */
    const uint8_t key_down[5] = {0x00, 0x01, 0x03, 0xE9, 0x00};
    handle_companion_packet(key_down, sizeof(key_down));
    advance_to(t0, 1);              /* press */

    /* The key-up never arrives */
    advance_to(t0 + 400, 2);        /* first hold after 350 ms */
    advance_to(t0 + 540, 3);        /* next hold 140 ms later */
    advance_to(t0 + 29000, 4);      /* still inside the 30 s: a hold, no release */
    advance_to(t0 + 30020, 5);      /* past the 30 s safety timeout: release */
    advance_to(t0 + 31000, 5);      /* after the release: nothing more */
    advance_to(t0 + 60000, 5);

    g_running = false;
    pthread_join(th, NULL);

    int press = 0, hold = 0, release = 0, hold_after_release = 0;
    for (int i = 0; i < s_action_count; i++) {
        if (strcmp(s_actions[i], "press") == 0) press++;
        else if (strcmp(s_actions[i], "hold") == 0) { hold++; if (release) hold_after_release++; }
        else if (strcmp(s_actions[i], "release") == 0) release++;
    }
    printf("  events: press=%d hold=%d release=%d\n", press, hold, release);

    CHECK(press == 1, "one press sent");
    CHECK(hold == 3, "hold repeats sent while the key is held");
    CHECK(release == 1, "the key is released once after the 30 s safety timeout");
    CHECK(s_action_count > 0 && strcmp(s_actions[s_action_count - 1], "release") == 0,
          "the release is the last event");
    CHECK(hold_after_release == 0, "no hold repeats after the release");

    /* Non-keyboard remotes must not get Smart Keyboard or QWERTY mappings */
    CHECK(map_button_code(0x00, 0x04) == NULL, "non-keyboard: 0x0004 unmapped");
    CHECK(map_button_code(0x00, 0x07) == NULL, "non-keyboard: 0x0007 unmapped");
    CHECK(map_button_code(0x01, 0x83) == NULL, "non-keyboard: 0x0183 unmapped");

    /* Harmony Smart Keyboard consumer, modified shortcut & QWERTY mappings */
    struct { uint8_t sub; uint8_t mod; uint16_t code; const char *want; } sk_keys[] = {
        { 0x03, 0x00, 0x0183, "Media" },
        { 0x03, 0x00, 0x0223, "Home" },
        { 0x03, 0x00, 0x0221, "Search" },
        { 0x03, 0x00, 0x00B6, "SkipBackward" },
        { 0x03, 0x00, 0x00CD, "PlayPause" },
        { 0x03, 0x00, 0x00B5, "SkipForward" },
        { 0x01, 0x01, 0x0007, "Dvr" },
        { 0x01, 0x01, 0x000B, "Guide" },
        { 0x01, 0x01, 0x000C, "Info" },
        { 0x01, 0x01, 0x000E, "Menu" },
        { 0x01, 0x00, 0x0004, "KeyA" },
        { 0x01, 0x00, 0x0007, "KeyD" },
        { 0x01, 0x00, 0x001D, "KeyZ" },
        { 0x01, 0x00, 0x0029, "Escape" },
        { 0x01, 0x00, 0x002A, "Back" },
        { 0x01, 0x00, 0x002B, "Tab" },
        { 0x01, 0x00, 0x002C, "Space" },
        { 0x01, 0x00, 0x0038, "Slash" },
        { 0x01, 0x00, 0x0039, "CapsLock" },
        { 0x01, 0x00, 0x003A, "F1" },
        { 0x01, 0x00, 0x0045, "F12" },
        { 0x01, 0x00, 0x0063, "Exit" },
    };
    for (size_t i = 0; i < sizeof(sk_keys) / sizeof(sk_keys[0]); i++) {
        const char *got = map_smart_keyboard_code(sk_keys[i].sub, sk_keys[i].mod, sk_keys[i].code);
        CHECK(got != NULL && strcmp(got, sk_keys[i].want) == 0, "Smart Keyboard key mapping");
    }

    /* Smart Keyboard 6KRO reports filled right-to-left (pkt[9] down to pkt[4]) */
    pthread_mutex_lock(&s_log_lock);
    s_action_count = 0;
    pthread_mutex_unlock(&s_log_lock);
    s_now_ms = t0 + 100000;
    g_running = true;
    pthread_create(&th, NULL, dispatch_worker, NULL);

    /* Single key 'A' in pkt[9] */
    const uint8_t sk_a_down[10]   = {0x20, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04};
    const uint8_t sk_all_up[10]   = {0x20, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    /* Rollover: S held in pkt[9], then A added in pkt[8], then A released while S stays */
    const uint8_t sk_s_down[10]   = {0x20, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x16};
    const uint8_t sk_sa_down[10]  = {0x20, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x16};
    /* ErrorRollOver report should not release held key */
    const uint8_t sk_rollerr[10]  = {0x20, 0x02, 0x01, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01};
    /* Left-to-right report in pkt[4] with modifier (Dvr) */
    const uint8_t sk_dvr_down[10] = {0x20, 0x02, 0x01, 0x01, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00};

    handle_companion_packet(sk_a_down, sizeof(sk_a_down));
    handle_companion_packet(sk_all_up, sizeof(sk_all_up));
    handle_companion_packet(sk_s_down, sizeof(sk_s_down));
    handle_companion_packet(sk_rollerr, sizeof(sk_rollerr));
    handle_companion_packet(sk_sa_down, sizeof(sk_sa_down));
    handle_companion_packet(sk_s_down, sizeof(sk_s_down));
    handle_companion_packet(sk_all_up, sizeof(sk_all_up));
    handle_companion_packet(sk_dvr_down, sizeof(sk_dvr_down));
    handle_companion_packet(sk_all_up, sizeof(sk_all_up));
    advance_to(t0 + 100000, 8);
    g_running = false;
    pthread_join(th, NULL);

    static const struct { const char *act; const char *btn; } want[] = {
        { "press", "KeyA" },
        { "release", "KeyA" },
        { "press", "KeyS" },
        { "release", "KeyS" },
        { "press", "KeyA" },
        { "release", "KeyA" },
        { "press", "Dvr" },
        { "release", "Dvr" },
    };
    CHECK(s_action_count == 8, "Smart Keyboard 6KRO event count");
    for (int i = 0; i < s_action_count && i < 8; i++) {
        if (strcmp(s_actions[i], want[i].act) != 0 || strcmp(s_buttons[i], want[i].btn) != 0) {
            printf("  [FAIL] event[%d]: got %s/%s, want %s/%s\n",
                   i, s_actions[i], s_buttons[i], want[i].act, want[i].btn);
            s_failures++;
        }
    }

    /* A keyboard key whose key-up is lost, and one a consumer key takes over, must not
     * swallow the next press of the same key (prev_kb_keys is cleared). */
    pthread_mutex_lock(&s_log_lock);
    s_action_count = 0;
    pthread_mutex_unlock(&s_log_lock);
    const uint64_t t1 = t0 + 200000;
    s_now_ms = t1;
    g_running = true;
    pthread_create(&th, NULL, dispatch_worker, NULL);

    const uint8_t sk_media_down[5] = {0x20, 0x02, 0x03, 0x83, 0x01};
    const uint8_t sk_media_up[5]   = {0x20, 0x02, 0x03, 0x00, 0x00};

    handle_companion_packet(sk_a_down, sizeof(sk_a_down));   /* key-up never arrives */
    advance_to(t1, 1);
    advance_to(t1 + 30020, 2);                               /* safety timeout release */
    handle_companion_packet(sk_a_down, sizeof(sk_a_down));   /* same key again */
    handle_companion_packet(sk_all_up, sizeof(sk_all_up));
    handle_companion_packet(sk_a_down, sizeof(sk_a_down));
    handle_companion_packet(sk_media_down, sizeof(sk_media_down)); /* consumer key takes over */
    handle_companion_packet(sk_media_up, sizeof(sk_media_up));
    handle_companion_packet(sk_a_down, sizeof(sk_a_down));   /* same keyboard key again */
    handle_companion_packet(sk_all_up, sizeof(sk_all_up));
    advance_to(t1 + 30020, 10);
    g_running = false;
    pthread_join(th, NULL);

    static const struct { const char *act; const char *btn; } want2[] = {
        { "press", "KeyA" },
        { "release", "KeyA" },
        { "press", "KeyA" },
        { "release", "KeyA" },
        { "press", "KeyA" },
        { "release", "KeyA" },
        { "press", "Media" },
        { "release", "Media" },
        { "press", "KeyA" },
        { "release", "KeyA" },
    };
    CHECK(s_action_count == 10, "same key pressed after a timeout or consumer takeover counts");
    for (int i = 0; i < s_action_count && i < 10; i++) {
        if (strcmp(s_actions[i], want2[i].act) != 0 || strcmp(s_buttons[i], want2[i].btn) != 0) {
            printf("  [FAIL] event[%d]: got %s/%s, want %s/%s\n",
                   i, s_actions[i], s_buttons[i], want2[i].act, want2[i].btn);
            s_failures++;
        }
    }

    if (s_failures) {
        printf("[-] test_rf_companion_timeout: %d check(s) failed\n", s_failures);
        return 1;
    }
    printf("[+] test_rf_companion_timeout passed\n");
    return 0;
}
