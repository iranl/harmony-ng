/* End-to-end unit test for Remote Now Playing (RF_MSG_NOW_PLAYING 0x37,
 * RF_CAP_NOW_PLAYING in VERSION_REPORT payload[7], anti-flooding resend,
 * and device_state_select_now_playing priority).
 *
 * Compiled three times by tests/suite.d/50-rf.sh:
 *   -DNP_MODE_HUB    captures Hub-encoded rf_frame_t packets into NP_FRAMES_FILE
 *   -DNP_MODE_REMOTE feeds NP_FRAMES_FILE into handle_hub_frame_remote() + tests VERSION_REPORT
 *   -DNP_MODE_DS     tests device_state_select_now_playing() priority & elapsed extrapolation
 */
#define _GNU_SOURCE
#undef main
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <assert.h>

static int s_fail = 0;
#define CHECK(cond, ...) do { \
    if (!(cond)) { printf("  [FAIL] " __VA_ARGS__); printf("\n"); s_fail++; } \
} while (0)

#if defined(NP_MODE_HUB)
#include "rf_proto.h"
#include "rf_state.h"
#include "rf_sync.h"
#include "rf_config_push.h"

static rf_frame_t s_cap[64];
static int s_cap_n = 0;

int __wrap_rf_send_frame(rf_frame_t *f) {
    if (f && s_cap_n < 64) s_cap[s_cap_n++] = *f;
    return 0;
}

static void save_frames(const char *path) {
    FILE *fp = fopen(path, "wb");
    assert(fp != NULL);
    fwrite(&s_cap_n, sizeof(s_cap_n), 1, fp);
    fwrite(s_cap, sizeof(rf_frame_t), (size_t)s_cap_n, fp);
    fclose(fp);
}

int main(void) {
    const char *out_path = getenv("NP_FRAMES_FILE");
    const char *ver_dir = getenv("NP_VER_DIR");
    assert(out_path && ver_dir);
    g_rf_version_dir = ver_dir;

    /* 1. Version file round-trip with RF_CAP_NOW_PLAYING (bit 16) + RF_CAP_TIME64_KERNEL */
    g_paired_remotes[0].slot = 1;
    g_paired_remotes[0].active = true;
    g_paired_remotes[0].link_lost = false;
    g_paired_remotes[0].model = REMOTE_MODEL_JUNIPER;
    snprintf(g_remote_versions[0].sw_version, sizeof(g_remote_versions[0].sw_version), "4.1.8");
    g_remote_versions[0].caps = RF_CAP_TIME64_KERNEL | RF_CAP_NOW_PLAYING;
    rf_state_save_version_file(1);
    g_remote_versions[0].caps = 0;
    rf_state_load_version_file(1);
    CHECK(g_remote_versions[0].caps == (RF_CAP_TIME64_KERNEL | RF_CAP_NOW_PLAYING),
          "version file caps round-trip got 0x%06X", (unsigned)g_remote_versions[0].caps);

    /* 2. Slot eligibility: slot 1 capable, slot 2 missing cap, slot 3 companion with cap */
    g_paired_remotes[1].slot = 2;
    g_paired_remotes[1].active = true;
    g_paired_remotes[1].link_lost = false;
    g_paired_remotes[1].model = REMOTE_MODEL_JUNIPER;
    g_remote_versions[1].caps = RF_CAP_TIME64_KERNEL;

    g_paired_remotes[2].slot = 3;
    g_paired_remotes[2].active = true;
    g_paired_remotes[2].link_lost = false;
    g_paired_remotes[2].model = REMOTE_MODEL_COMPANION;
    g_remote_versions[2].caps = RF_CAP_NOW_PLAYING;

    g_rf_fd = 1;
    g_has_paired_device = true;

    /* 3. Multi-byte UTF-8 title + artist split across TITLE/TITLE2 and ARTIST/ARTIST2 */
    const char *utf8_title = "Caf\xC3\xA9 de la Musique: \xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";
    const char *utf8_artist = "Bj\xC3\xB6rk & Orchestre de Paris \xC3\xA0 Lyon";
    s_cap_n = 0;
    rf_send_now_playing(RF_NP_PLAYING, "42", utf8_title, utf8_artist, "Apple Music", 125, 300, 0);
    CHECK(s_cap_n == 6, "expected 6 frames for split UTF-8 full NP, got %d", s_cap_n);
    for (int i = 0; i < s_cap_n; i++) {
        CHECK(s_cap[i].dev_slot == 1, "expected only slot 1, got slot %u at %d", s_cap[i].dev_slot, i);
        CHECK(s_cap[i].msg_type == RF_MSG_NOW_PLAYING, "expected RF_MSG_NOW_PLAYING at %d", i);
    }

    /* 4. Anti-flooding: back-to-back rf_resend_now_playing_slot(1, 0) sends nothing; force=1 resends */
    int before = s_cap_n;
    rf_resend_now_playing_slot(1, 0);
    CHECK(s_cap_n == before, "resend(force=0) should not flood back-to-back (sent %d)", s_cap_n - before);
    rf_resend_now_playing_slot(1, 1);
    CHECK(s_cap_n == before + 6, "resend(force=1) should resend 6 frames, got %d", s_cap_n - before);

    /* 5. TIME_ONLY update sends 1 frame */
    before = s_cap_n;
    rf_send_now_playing(RF_NP_PAUSED, "42", utf8_title, utf8_artist, "Apple Music", 180, 300, 1);
    CHECK(s_cap_n == before + 1, "time_only should send 1 frame, got %d", s_cap_n - before);

    /* 6. STOPPED clears with 1 frame */
    before = s_cap_n;
    rf_send_now_playing(RF_NP_STOPPED, "", "", "", "", 0, 0, 0);
    CHECK(s_cap_n == before + 1, "stopped should send 1 frame, got %d", s_cap_n - before);

    /* 7. Re-send a clean ASCII track for remote round-trip check after stopped */
    s_cap_n = 0;
    rf_send_now_playing(RF_NP_PLAYING, "42", utf8_title, utf8_artist, "Apple Music", 125, 300, 0);
    rf_send_now_playing(RF_NP_PAUSED, "42", utf8_title, utf8_artist, "Apple Music", 180, 300, 1);
    save_frames(out_path);

    if (s_fail) return 1;
    printf("[+] test_remote_now_playing (HUB) passed!\n");
    return 0;
}

#elif defined(NP_MODE_REMOTE)
#include <sys/socket.h>
#include "remote/remote_state.h"
#include "remote/remote_rf_sync.h"
#include "remote/remote_rf.h"
#include "rf_proto.h"

static bool valid_utf8(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p < 0x80) p++;
        else if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) p += 2;
        else if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) p += 3;
        else if ((*p & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) p += 4;
        else return false;
    }
    return true;
}

int main(void) {
    const char *in_path = getenv("NP_FRAMES_FILE");
    assert(in_path != NULL);

    /* 1. VERSION_REPORT advertises RF_CAP_NOW_PLAYING in payload[7] */
    int sv[2] = { -1, -1 };
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, sv) == 0);
    g_rf_fd = sv[0];
    send_version_report_rf();
    uint8_t ver_cap7 = 0;
    int got_ver = 0;
    uint8_t buf[64];
    ssize_t rn;
    while ((rn = recv(sv[1], buf, sizeof(buf), MSG_DONTWAIT)) > 0) {
        if (rn >= 15 && buf[5] == RF_MSG_VERSION_REPORT) {
            ver_cap7 = buf[7 + 7];
            got_ver = 1;
        }
    }
    close(sv[0]); close(sv[1]);
    g_rf_fd = -1;
    CHECK(got_ver, "VERSION_REPORT not sent");
    CHECK((ver_cap7 & (RF_CAP_NOW_PLAYING >> 16)) != 0,
          "VERSION_REPORT payload[7]=0x%02X missing RF_CAP_NOW_PLAYING", ver_cap7);

    /* 2. Decode Hub-encoded UTF-8 split NP frames + TIME_ONLY update */
    FILE *fp = fopen(in_path, "rb");
    assert(fp != NULL);
    int n = 0;
    assert(fread(&n, sizeof(n), 1, fp) == 1 && n == 7);
    rf_frame_t frames[16];
    assert(fread(frames, sizeof(rf_frame_t), (size_t)n, fp) == (size_t)n);
    fclose(fp);

    g_screen_on = true;
    g_current_view = VIEW_DEVICES;
    strcpy(g_active_activity_id, "101");

    for (int i = 0; i < 6; i++) handle_hub_frame_remote(&frames[i]);
    CHECK(g_now_playing.state == RF_NP_PLAYING, "expected PLAYING, got %u", g_now_playing.state);
    CHECK(strcmp(g_now_playing.device_id, "42") == 0, "device_id='%s'", g_now_playing.device_id);
    CHECK(strcmp(g_now_playing.app, "Apple Music") == 0, "app='%s'", g_now_playing.app);
    CHECK(g_now_playing.elapsed_s == 125 && g_now_playing.duration_s == 300,
          "time=%u/%u", g_now_playing.elapsed_s, g_now_playing.duration_s);
    CHECK(valid_utf8(g_now_playing.title) && strncmp(g_now_playing.title, "Caf\xC3\xA9 de la Musique:", 20) == 0,
          "bad UTF-8 title='%s'", g_now_playing.title);
    CHECK(valid_utf8(g_now_playing.artist) && strncmp(g_now_playing.artist, "Bj\xC3\xB6rk & Orchestre", 18) == 0,
          "bad UTF-8 artist='%s'", g_now_playing.artist);

    /* 3. Mismatched seq TIME_ONLY is ignored */
    rf_frame_t bad_to = frames[6];
    bad_to.payload[1] ^= 0x55;
    handle_hub_frame_remote(&bad_to);
    CHECK(g_now_playing.state == RF_NP_PLAYING && g_now_playing.elapsed_s == 125,
          "mismatched TIME_ONLY mutated state=%u elapsed=%u", g_now_playing.state, g_now_playing.elapsed_s);

    /* 4. Valid TIME_ONLY preserves metadata and updates state/time */
    handle_hub_frame_remote(&frames[6]);
    CHECK(g_now_playing.state == RF_NP_PAUSED && g_now_playing.elapsed_s == 180,
          "valid TIME_ONLY got state=%u elapsed=%u", g_now_playing.state, g_now_playing.elapsed_s);
    CHECK(strcmp(g_now_playing.app, "Apple Music") == 0 && strcmp(g_now_playing.device_id, "42") == 0,
          "TIME_ONLY wiped metadata");

    /* 5. RF_NP_STOPPED clears g_now_playing */
    rf_frame_t stop_f;
    uint8_t sp[3] = { (RF_NP_PART_TITLE << 4) | RF_NP_STOPPED, 99, 0 };
    rf_build_frame(&stop_f, 1, RF_MSG_NOW_PLAYING, 10, 0, sp, sizeof(sp));
    handle_hub_frame_remote(&stop_f);
    CHECK(g_now_playing.state == RF_NP_STOPPED && g_now_playing.title[0] == '\0', "STOPPED did not clear");

    /* 6. Activity switch to "-1" or another activity clears g_now_playing */
    for (int i = 0; i < 6; i++) handle_hub_frame_remote(&frames[i]);
    CHECK(g_now_playing.state == RF_NP_PLAYING, "re-seed failed");
    rf_frame_t act_f;
    uint8_t ap[25] = {0};
    strcpy((char *)ap, "-1");
    ap[24] = RF_ACT_SYNC_COMPLETE;
    rf_build_frame(&act_f, 1, RF_MSG_ACTIVITY_SYNC, 11, 0, ap, sizeof(ap));
    handle_hub_frame_remote(&act_f);
    CHECK(g_now_playing.state == RF_NP_STOPPED && g_now_playing.title[0] == '\0',
          "activity switch to -1 did not clear g_now_playing");

    if (s_fail) return 1;
    printf("[+] test_remote_now_playing (REMOTE) passed!\n");
    return 0;
}

#elif defined(NP_MODE_DS)
#define TEST_DEVICE_STATE 1
#include "../payload/source/device_state.c"

int g_log_level = LOG_LVL_DEFAULT;
static cJSON *s_root;
const cJSON *config_store_devices_acquire(cfg_snap_t **snap) { (void)snap; return s_root; }
void config_store_release(cfg_snap_t **snap) { (void)snap; }
void config_store_set_devices_listener(void (*fn)(void)) { (void)fn; }
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; cJSON_Delete(payload); }
int ha_bridge_have_instance(void) { return 0; }
int ha_bridge_is_bridge(int fd, uint32_t gen) { (void)fd; (void)gen; return 0; }
uint32_t ws_client_gen(int fd) { (void)fd; return 0; }
int net_ipv4_on_hub(uint32_t addr_be, int port) { (void)addr_be; (void)port; return 0; }

int main(void) {
    s_root = cJSON_Parse("{\"devices\":["
        "{\"id\":\"1\",\"plugin\":\"apple-tv\",\"stateSource\":\"plugin\"},"
        "{\"id\":\"2\",\"plugin\":\"apple-tv\",\"stateSource\":\"plugin\"},"
        "{\"id\":\"3\",\"plugin\":\"apple-tv\",\"stateSource\":\"plugin\"}]}");
    assert(s_root != NULL);
    ds_reload_locked(s_root, 1000);

    ds_entry_t *e1 = &g_ent[0];
    ds_entry_t *e2 = &g_ent[1];
    ds_entry_t *e3 = &g_ent[2];

    /* e1: outside active activity, playing with title (must be ignored) */
    e1->available = 1; e1->power = DS_P_ON; e1->value_ms = 5000;
    e1->rep.set = DS_F_PLAYING | DS_F_TITLE | DS_F_APP;
    e1->rep.playing = DS_PLAY_PLAYING;
    e1->media = ds_media_alloc();
    strcpy(e1->media->title, "Outside");
    strcpy(e1->rep.app, "Spotify");

    /* e2: inside activity, paused with title */
    e2->available = 1; e2->power = DS_P_ON; e2->value_ms = 4000;
    e2->rep.set = DS_F_PLAYING | DS_F_TITLE | DS_F_ARTIST | DS_F_APP;
    e2->rep.playing = DS_PLAY_PAUSED;
    e2->media = ds_media_alloc();
    strcpy(e2->media->title, "Paused Song");
    strcpy(e2->media->artist, "Artist A");
    strcpy(e2->rep.app, "Music");

    /* e3: inside activity, playing app-only */
    e3->available = 1; e3->power = DS_P_ON; e3->value_ms = 3000;
    e3->rep.set = DS_F_PLAYING | DS_F_APP;
    e3->rep.playing = DS_PLAY_PLAYING;
    strcpy(e3->rep.app, "Netflix");

    const char *act_devs[] = { "2", "3" };
    ds_now_playing_t out;

    /* Idle activity -> stopped */
    CHECK(ds_select_now_playing_locked(g_ent, g_n, 10000, NULL, 0, &out) == 0 && out.state == 0,
          "empty activity should return stopped");

    /* Playing app-only (e3) beats paused with title (e2); title falls back to app */
    CHECK(ds_select_now_playing_locked(g_ent, g_n, 10000, act_devs, 2, &out) == 1, "expected active");
    CHECK(strcmp(out.device_id, "3") == 0 && out.state == 1 && strcmp(out.title, "Netflix") == 0,
          "expected e3 app-only playing, got dev=%s st=%d title='%s'", out.device_id, out.state, out.title);

    /* Give e2 playing + elapsed -> e2 beats e3 because title > app-only, and elapsed extrapolates */
    e2->rep.playing = DS_PLAY_PLAYING;
    e2->rep.set |= DS_F_ELAPSED | DS_F_DURATION;
    e2->rep.elapsed = 100;
    e2->rep.duration = 105;
    e2->elapsed_ms = 2000;
    CHECK(ds_select_now_playing_locked(g_ent, g_n, 10000, act_devs, 2, &out) == 1, "expected active e2");
    CHECK(strcmp(out.device_id, "2") == 0 && strcmp(out.title, "Paused Song") == 0,
          "title should beat app-only, got dev=%s", out.device_id);
    CHECK(out.elapsed == 105, "elapsed should extrapolate and clamp to duration=105, got %d", out.elapsed);

    for (int i = 0; i < g_n; i++) { free(g_ent[i].media); g_ent[i].media = NULL; }
    cJSON_Delete(s_root);
    if (s_fail) return 1;
    printf("[+] test_remote_now_playing (DS) passed!\n");
    return 0;
}
#endif
