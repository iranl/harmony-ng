#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>

#include "remote/remote_state.h"
#include "remote/remote_rf_ota.h"
#include "remote/remote_theme.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "rf_proto.h"
#include "sha256.h"

/* Linked with --wrap=link,--wrap=execl: a file system without hard links, and a new remote_ui whose
 * --check passes (the test's ARM files cannot run on this host) */
static bool s_link_fails, s_check_passes;
int __real_link(const char *from, const char *to);
int __wrap_link(const char *from, const char *to);
int __wrap_link(const char *from, const char *to) {
    if (s_link_fails) { errno = EPERM; return -1; }
    return __real_link(from, to);
}
int __wrap_execl(const char *path, const char *arg, ...);
int __wrap_execl(const char *path, const char *arg, ...) {
    (void)arg;
    if (s_check_passes) _exit(0);
    char *const argv[] = { (char *)path, (char *)"--check", NULL };
    return execv(path, argv);
}

/* Mock variables needed by remote_rf_ota.c */
remote_battery_info_t g_battery_info = { 80, 1, 4100, "battery" };
uint8_t g_remote_slot = 1;
bool g_screen_on = true;
volatile bool g_screen_dirty = false;
volatile bool g_is_ota_updating = false;
uint64_t g_ota_start_ms = 0;
volatile uint64_t g_ota_last_packet_ms = 0; /* volatile in remote_state.h */
uint32_t g_ota_total_bytes = 0;
uint32_t g_ota_received_bytes = 0;
uint16_t g_ota_total_chunks = 0;
uint16_t g_ota_received_chunks = 0;
time_t g_last_activity_time = 0;
FILE *g_ota_file = NULL;
int g_rf_fd = -1;
pthread_mutex_t g_rf_write_mutex = PTHREAD_MUTEX_INITIALIZER; /* RF frame writes (remote_state.c) */
uint8_t g_rf_pm = RF_PM_ACTIVE;   /* CC2544 power mode, set during an OTA transfer */
/* Power source; only read after a finished install, which this test never reaches (no OTA_END) */
bool is_remote_docked(void) { return true; }
bool remote_on_external_power(void) { return true; }
pthread_mutex_t g_ota_lock = PTHREAD_MUTEX_INITIALIZER; /* remote_state.c */
theme_t g_theme; /* the OTA overlay draws in the theme's colours */

/* Stubs for icon rx and activities referenced by handle_icon_frame in remote_rf_ota */
FILE *g_icon_rx_file = NULL;
uint32_t g_icon_rx_bytes = 0;
uint32_t g_icon_rx_tot_bytes = 0;
uint16_t g_icon_rx_chunks = 0;
uint8_t g_icon_rx_type = 0;
char g_icon_rx_id[32] = {0};
activity_item_t g_activities[MAX_ACTIVITIES];
rf_activity_t g_rf_activities[MAX_ACTIVITIES];
int g_activity_count = 0;
int g_rf_activity_count = 0;
void fb_invalidate_png_cache(const char *substr) { (void)substr; }

/* The test moves this clock forward: the remote saves its resume checkpoint at most every 500 ms
 * (remote_rf_ota.c), and the test sends its chunks within a millisecond */
static uint64_t s_clock_skew_ms = 0;
uint64_t get_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L) + s_clock_skew_ms;
}

/* Stubs for UI & power functions called by remote_rf_ota */
void fb_set_blank(bool blank) { (void)blank; }
/* Exercise the standalone overlay without linking a display or the other screens. */
static int s_progress;
static bool s_waiting, s_transfer, s_caption, s_warning;

const char *tr(remote_str_id_t id) {
    switch (id) {
        case STR_OTA_TITLE: return "Update";
        case STR_WAIT_FOR_HUB: return "Waiting";
        case STR_UPDATE_IN_PROGRESS: return "Transferring";
        case STR_DO_NOT_POWER_OFF: return "Keep power on";
        default: return "text";
    }
}

void ui_status_title(const char *title) {
    assert(!strcmp(title, "Update"));
    s_progress = -2;
    s_waiting = s_transfer = s_caption = s_warning = false;
}

void ui_label(int x, int y, int w, int h, const char *text, const font_aa_t *font,
              uint16_t color, bool center) {
    (void)color;
    assert(x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= FB_WIDTH && y + h <= FB_HEIGHT);
    assert(center && font && text && text[0]);
    if (!strcmp(text, "Waiting")) s_waiting = true;
    if (!strcmp(text, "Transferring")) s_transfer = true;
    if (!strcmp(text, "Keep power on")) s_warning = true;
    if (strstr(text, "25%") && strstr(text, "1 / 4 KB")) s_caption = true;
}

void ui_progress(int y, int percent, uint16_t color) {
    (void)color;
    assert(y > 0 && y < FB_HEIGHT);
    s_progress = percent;
}

static void test_transfer_overlay(void) {
    static const font_aa_t face = {0};
    g_theme.font_main = g_theme.font_main_base = g_theme.font_title = &face;
    render_ota_overlay();
    assert(s_progress == -1 && s_transfer && !s_waiting && s_warning);

    g_ota_total_bytes = 4096;
    g_ota_received_bytes = 1024;
    g_ota_last_packet_ms = get_monotonic_ms();
    render_ota_overlay();
    assert(s_progress == 25 && s_caption && s_transfer && !s_waiting && s_warning);

    s_clock_skew_ms += 5000;
    render_ota_overlay();
    assert(s_progress == 25 && s_caption && !s_transfer && s_waiting && s_warning);
    g_ota_last_packet_ms = get_monotonic_ms();
    render_ota_overlay();
    assert(s_progress == 25 && s_transfer && !s_waiting && s_warning);

    s_clock_skew_ms = g_ota_last_packet_ms = 0;
    g_ota_total_bytes = g_ota_received_bytes = 0;
    puts("[+] Update overlay: unknown size, progress, interrupted transfer and resumed packets");
}

void read_remote_battery(void) {}
void render_screen(void) {}

/* Mock RF transmit capturing */
static rf_frame_t s_last_sent_ack;
int rf_send_frame(rf_frame_t *f) {
    if (f) memcpy(&s_last_sent_ack, f, sizeof(s_last_sent_ack));
    return 0;
}

int main(void) {
    printf("[*] Starting test_rf_ota_resume unit test...\n");

    test_transfer_overlay();

    /* Clean old test artifacts */
    unlink("/tmp/remote_ui.ota.gz");
    unlink("/tmp/remote_ui.ota.meta");

    /* 1. Generate synthetic payload of 2,200 bytes = 100 chunks of 22 bytes */
    const size_t test_size = 2200;
    const uint16_t total_chunks = (uint16_t)((test_size + 21) / 22);
    uint8_t synthetic_data[2200];
    for (size_t i = 0; i < test_size; i++) {
        synthetic_data[i] = (uint8_t)((i * 37 + 13) & 0xFF);
    }

    uint32_t file_crc = rf_crc32(synthetic_data, test_size);
    uint8_t expected_digest[32] = {0};
    sha256_hash(synthetic_data, test_size, expected_digest);

    /* 2. Step 1: RF_MSG_OTA_START (Clean Start) */
    rf_frame_t start_f;
    memset(&start_f, 0, sizeof(start_f));
    start_f.msg_type = RF_MSG_OTA_START;
    start_f.seq = 1;
    start_f.payload[0] = (uint8_t)(test_size & 0xFF);
    start_f.payload[1] = (uint8_t)((test_size >> 8) & 0xFF);
    start_f.payload[2] = 0;
    start_f.payload[3] = 0;
    start_f.payload[4] = (uint8_t)(total_chunks & 0xFF);
    start_f.payload[5] = (uint8_t)((total_chunks >> 8) & 0xFF);
    start_f.payload[6] = (uint8_t)(file_crc & 0xFF);
    start_f.payload[7] = (uint8_t)((file_crc >> 8) & 0xFF);
    start_f.payload[8] = (uint8_t)((file_crc >> 16) & 0xFF);
    start_f.payload[9] = (uint8_t)((file_crc >> 24) & 0xFF);

    bool res = handle_ota_frame(&start_f);
    assert(res == true);
    assert(g_is_ota_updating == true);
    assert(g_ota_received_chunks == 0);
    /* ACK payload[2..3] must report resume_chunk = 0 */
    uint16_t res_chunk = (uint16_t)s_last_sent_ack.payload[2] | ((uint16_t)s_last_sent_ack.payload[3] << 8);
    assert(res_chunk == 0);
    printf("[+] Step 1 passed: OTA_START clean start initialized (resume_chunk=0)\n");

    /* 3. Step 2: Stream chunks 0 .. 49. Only the first chunk's checkpoint is written at once; 600 ms
     *    later the last one writes the next (contiguous count 50) */
    for (uint16_t c = 0; c < 50; c++) {
        if (c == 49) s_clock_skew_ms += 600;
        rf_frame_t chunk_f;
        memset(&chunk_f, 0, sizeof(chunk_f));
        chunk_f.msg_type = RF_MSG_OTA_CHUNK;
        chunk_f.flags = (c % 4 == 0 || c == 49) ? RF_FLAG_ACK_REQ : 0;
        chunk_f.seq = (uint8_t)(c & 0x0F);
        chunk_f.payload[0] = (uint8_t)(c & 0xFF);
        chunk_f.payload[1] = (uint8_t)((c >> 8) & 0xFF);
        chunk_f.payload[2] = 22;
        memcpy(&chunk_f.payload[3], synthetic_data + (c * 22), 22);

        assert(handle_ota_frame(&chunk_f) == true);
    }
    assert(g_ota_received_chunks == 50);
    printf("[+] Step 2 passed: Received 50 chunks (g_ota_received_chunks=50)\n");

    /* 4. Step 3: Retransmit duplicate chunks 20 .. 25 (idempotency check) */
    for (uint16_t c = 20; c <= 25; c++) {
        rf_frame_t dup_f;
        memset(&dup_f, 0, sizeof(dup_f));
        dup_f.msg_type = RF_MSG_OTA_CHUNK;
        dup_f.flags = RF_FLAG_ACK_REQ;
        dup_f.seq = (uint8_t)(c & 0x0F);
        dup_f.payload[0] = (uint8_t)(c & 0xFF);
        dup_f.payload[1] = (uint8_t)((c >> 8) & 0xFF);
        dup_f.payload[2] = 22;
        memcpy(&dup_f.payload[3], synthetic_data + (c * 22), 22);

        assert(handle_ota_frame(&dup_f) == true);
    }
    /* Count must STILL be 50 without duplicate increments */
    assert(g_ota_received_chunks == 50);
    assert(g_ota_received_bytes == 50 * 22);
    printf("[+] Step 3 passed: Duplicate chunk retransmission handled idempotently (no count inflation)\n");

    /* 5. Step 4: Simulate RF link disruption & restart with Resume */
    if (g_ota_file) {
        fflush(g_ota_file);
        fclose(g_ota_file);
        g_ota_file = NULL;
    }
    g_is_ota_updating = false;

    /* New OTA_START with same CRC32 */
    res = handle_ota_frame(&start_f);
    assert(res == true);
    assert(g_is_ota_updating == true);
    res_chunk = (uint16_t)s_last_sent_ack.payload[2] | ((uint16_t)s_last_sent_ack.payload[3] << 8);
    printf("[*] Remote returned resume_chunk=%u in ACK\n", res_chunk);
    assert(res_chunk == 50);
    assert(g_ota_received_chunks == 50);
    assert(g_ota_received_bytes == 50 * 22);
    printf("[+] Step 4 passed: Resume detected checkpoint at chunk 50!\n");

    /* 6. Step 5: Send remaining chunks 50 .. 99 */
    for (uint16_t c = 50; c < 100; c++) {
        rf_frame_t chunk_f;
        memset(&chunk_f, 0, sizeof(chunk_f));
        chunk_f.msg_type = RF_MSG_OTA_CHUNK;
        chunk_f.flags = ((c + 1 == 100) || (c % 4 == 0)) ? RF_FLAG_ACK_REQ : 0;
        chunk_f.seq = (uint8_t)(c & 0x0F);
        chunk_f.payload[0] = (uint8_t)(c & 0xFF);
        chunk_f.payload[1] = (uint8_t)((c >> 8) & 0xFF);
        chunk_f.payload[2] = 22;
        memcpy(&chunk_f.payload[3], synthetic_data + (c * 22), 22);

        assert(handle_ota_frame(&chunk_f) == true);
    }
    assert(g_ota_received_chunks == 100);
    printf("[+] Step 5 passed: Streamed chunks 50..99 to completion (total=100)\n");

    /* 7. Step 6: Verify file on disk matches byte-for-byte */
    if (g_ota_file) {
        fflush(g_ota_file);
        fclose(g_ota_file);
        g_ota_file = NULL;
    }
    FILE *fcheck = fopen("/tmp/remote_ui.ota.gz", "rb");
    assert(fcheck != NULL);
    uint8_t written_data[2200];
    size_t rd = fread(written_data, 1, sizeof(written_data), fcheck);
    fclose(fcheck);
    assert(rd == test_size);
    assert(memcmp(written_data, synthetic_data, test_size) == 0);
    printf("[+] Step 6 passed: Written file matches synthetic test payload 100%% byte-for-byte!\n");

    /* 8. Step 7: installing the binary keeps the old one unless the new one is complete */
    {
        char dir[] = "/tmp/remote_ota_install_XXXXXX";
        assert(mkdtemp(dir) != NULL);
        char cur[128], neu[128], bak[128], src[128];
        snprintf(cur, sizeof(cur), "%s/remote_ui", dir);
        snprintf(neu, sizeof(neu), "%s/remote_ui.new", dir);
        snprintf(bak, sizeof(bak), "%s/remote_ui.bak", dir);
        snprintf(src, sizeof(src), "%s/package_remote_ui", dir);
        FILE *fo = fopen(cur, "wb");
        assert(fo); fputs("old binary", fo); fclose(fo);
        FILE *fs = fopen(src, "wb");
        assert(fs); fwrite(synthetic_data, 1, test_size, fs); fclose(fs);
        uint8_t back[2200];
        struct stat st;

        /* not enough free space: refused before anything is written */
        assert(ota_stage_file(src, neu, (uint64_t)1 << 62) != 0);
        assert(access(neu, F_OK) != 0);

        /* the copy stops part-way (no space left): refused, nothing left behind */
        struct rlimit old_lim, lim;
        getrlimit(RLIMIT_FSIZE, &old_lim);
        lim = old_lim;
        lim.rlim_cur = 1024;
        signal(SIGXFSZ, SIG_IGN);
        setrlimit(RLIMIT_FSIZE, &lim);
        int cut_rc = ota_stage_file(src, neu, 0);
        setrlimit(RLIMIT_FSIZE, &old_lim);
        assert(cut_rc != 0);
        assert(access(neu, F_OK) != 0);

        /* nothing to switch to: the current binary stays */
        assert(ota_replace_file(neu, cur, bak) != 0);
        FILE *fc = fopen(cur, "rb");
        assert(fc); size_t n = fread(back, 1, sizeof(back), fc); fclose(fc);
        assert(n == strlen("old binary") && memcmp(back, "old binary", n) == 0);

        /* a complete copy is switched in with one rename, the old binary kept as the backup */
        assert(ota_stage_file(src, neu, 0) == 0);
        assert(stat(neu, &st) == 0 && st.st_size == (off_t)test_size && (st.st_mode & 0111));
        assert(ota_replace_file(neu, cur, bak) == 0);
        fc = fopen(cur, "rb");
        assert(fc); n = fread(back, 1, sizeof(back), fc); fclose(fc);
        assert(n == test_size && memcmp(back, synthetic_data, test_size) == 0);
        fc = fopen(bak, "rb");
        assert(fc); n = fread(back, 1, sizeof(back), fc); fclose(fc);
        assert(n == strlen("old binary") && memcmp(back, "old binary", n) == 0);
        assert(access(neu, F_OK) != 0);

        unlink(cur); unlink(bak); unlink(src); rmdir(dir);
        printf("[+] Step 7 passed: binary install is refused without space or on a cut copy, and switched by rename\n");
    }

    /* 9. Step 8: the boot hook and the scripts of a package are installed all or none, by rename */
    {
        char root[] = "/tmp/remote_ota_files_XXXXXX";
        assert(mkdtemp(root) != NULL);
        char pkg[128], data[128], initd[128], path[256];
        snprintf(pkg, sizeof(pkg), "%s/pkg", root);
        snprintf(data, sizeof(data), "%s/data", root);
        snprintf(initd, sizeof(initd), "%s/initd", root);
        assert(mkdir(pkg, 0755) == 0 && mkdir(data, 0755) == 0 && mkdir(initd, 0755) == 0);
        char big[2048];
        memset(big, '#', sizeof(big));
        struct { const char *dir, *name, *text; } seed[] = {
            { pkg, "rcS.local", "new boot hook" }, { pkg, "init.sh", NULL }, { pkg, "remote_sync", "new sync" },
            { pkg, "remote_ui", "not a script" }, { pkg, "notes.txt", "not installed" },
            { data, "init.sh", "old init" }, { data, "rcS.local", "old data hook" }, { initd, "rcS.local", "old boot hook" },
        };
        for (size_t i = 0; i < sizeof(seed) / sizeof(seed[0]); i++) {
            snprintf(path, sizeof(path), "%s/%s", seed[i].dir, seed[i].name);
            FILE *fw = fopen(path, "wb");
            assert(fw);
            if (seed[i].text) fputs(seed[i].text, fw);
            else fwrite(big, 1, sizeof(big), fw); /* the new init.sh: larger than the cut below */
            fclose(fw);
        }
#define READ_BACK(dir, name, buf) do { snprintf(path, sizeof(path), "%s/%s", dir, name); \
            FILE *fr_ = fopen(path, "rb"); assert(fr_); size_t n_ = fread(buf, 1, sizeof(buf) - 1, fr_); \
            buf[n_] = 0; fclose(fr_); } while (0)
#define GONE(dir, name) (snprintf(path, sizeof(path), "%s/%s", dir, name), access(path, F_OK) != 0)
        char got[4096];

        ota_file_t files[OTA_MAX_PKG_FILES];
        int n = ota_package_files(pkg, data, initd, files, OTA_MAX_PKG_FILES);
        assert(n == 4); /* rcS.local twice, init.sh, remote_sync */

        /* not enough space: nothing staged, every installed file unchanged */
        assert(ota_stage_files(files, n, (uint64_t)1 << 62) != 0);
        assert(GONE(initd, "rcS.local.new") && GONE(data, "init.sh.new"));

        /* a copy cut part-way (no space left): the files staged before it are removed too */
        struct rlimit old_lim, lim;
        getrlimit(RLIMIT_FSIZE, &old_lim);
        lim = old_lim;
        lim.rlim_cur = 1024;
        signal(SIGXFSZ, SIG_IGN);
        setrlimit(RLIMIT_FSIZE, &lim);
        int cut_rc = ota_stage_files(files, n, 0);
        setrlimit(RLIMIT_FSIZE, &old_lim);
        assert(cut_rc != 0);
        assert(GONE(initd, "rcS.local.new") && GONE(data, "rcS.local.new") && GONE(data, "init.sh.new") &&
               GONE(data, "remote_sync.new"));
        READ_BACK(initd, "rcS.local", got); assert(strcmp(got, "old boot hook") == 0);
        READ_BACK(data, "init.sh", got); assert(strcmp(got, "old init") == 0);

        /* complete: switched by rename, old versions kept as .bak, a reader of the old init.sh
         * (the running supervisor) still reads the old text */
        snprintf(path, sizeof(path), "%s/init.sh", data);
        FILE *running = fopen(path, "rb");
        assert(running);
        assert(ota_stage_files(files, n, 0) == 0);
        assert(ota_commit_files(files, n) == 0);
        READ_BACK(initd, "rcS.local", got); assert(strcmp(got, "new boot hook") == 0);
        READ_BACK(data, "rcS.local", got); assert(strcmp(got, "new boot hook") == 0);
        READ_BACK(data, "remote_sync", got); assert(strcmp(got, "new sync") == 0);
        READ_BACK(data, "init.sh", got); assert(strlen(got) == sizeof(big));
        READ_BACK(initd, "rcS.local.bak", got); assert(strcmp(got, "old boot hook") == 0);
        READ_BACK(data, "rcS.local.bak", got); assert(strcmp(got, "old data hook") == 0);
        READ_BACK(data, "init.sh.bak", got); assert(strcmp(got, "old init") == 0);
        assert(GONE(data, "remote_sync.bak")); /* no earlier version: no backup */
        assert(GONE(data, "notes.txt") && GONE(data, "remote_ui"));
        size_t rn = fread(got, 1, sizeof(got) - 1, running);
        got[rn] = 0;
        fclose(running);
        assert(strcmp(got, "old init") == 0);
        struct stat sst;
        snprintf(path, sizeof(path), "%s/init.sh", data);
        assert(stat(path, &sst) == 0 && (sst.st_mode & 0111));
        assert(GONE(initd, "rcS.local.new") && GONE(data, "init.sh.new"));
#undef READ_BACK
#undef GONE
        char cmd[200];
        snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
        assert(system(cmd) == 0);
        printf("[+] Step 8 passed: boot hook and scripts staged all or none, switched by rename, old kept as .bak\n");
    }

    /* 10. Step 9: an update installed while the backup runs keeps that backup */
    {
        char dir[] = "/tmp/remote_ota_onbak_XXXXXX";
        assert(mkdtemp(dir) != NULL);
        char cur[128], neu[128], bak[128], lnk_dir[128], lnk[160], got[64];
        snprintf(cur, sizeof(cur), "%s/remote_ui", dir);
        snprintf(neu, sizeof(neu), "%s/remote_ui.new", dir);
        snprintf(bak, sizeof(bak), "%s/remote_ui.bak", dir);
        snprintf(lnk_dir, sizeof(lnk_dir), "%s/fallback", dir);
        snprintf(lnk, sizeof(lnk), "%s/remote_ui", lnk_dir);
        assert(mkdir(lnk_dir, 0755) == 0);
        assert(symlink(bak, lnk) == 0); /* how the supervisor starts the backup */
#define PUT(path, text) do { FILE *fp_ = fopen(path, "wb"); assert(fp_); fputs(text, fp_); fclose(fp_); } while (0)
#define GET(path) do { FILE *fp_ = fopen(path, "rb"); assert(fp_); size_t n_ = fread(got, 1, sizeof(got) - 1, fp_); \
            got[n_] = 0; fclose(fp_); } while (0)
        /* running the backup (through its link): the failing binary is replaced, the backup kept */
        PUT(cur, "failing binary"); PUT(bak, "good backup"); PUT(neu, "new binary");
        assert(ota_install_binary(neu, cur, bak, lnk) == 0);
        GET(cur); assert(strcmp(got, "new binary") == 0);
        GET(bak); assert(strcmp(got, "good backup") == 0);
        assert(access(neu, F_OK) != 0);

        /* running the installed binary: it becomes the backup, as before */
        PUT(neu, "newer binary");
        assert(ota_install_binary(neu, cur, bak, cur) == 0);
        GET(cur); assert(strcmp(got, "newer binary") == 0);
        GET(bak); assert(strcmp(got, "new binary") == 0);

        /* this test program is neither: same as above */
        PUT(neu, "newest binary");
        assert(ota_install_binary(neu, cur, bak, "/proc/self/exe") == 0);
        GET(bak); assert(strcmp(got, "newer binary") == 0);
#undef PUT
#undef GET
        unlink(lnk); rmdir(lnk_dir); unlink(cur); unlink(bak); rmdir(dir);
        printf("[+] Step 9 passed: an update installed while the backup runs keeps the backup\n");
    }

    /* 10. ota_elf_loader_present: a static remote_ui always; a shared-library one only when its
     * loader (PT_INTERP) is in the root file system; anything unreadable never */
    {
        char root[] = "/tmp/test_ota_loader_XXXXXX";
        assert(mkdtemp(root) != NULL);
        char libdir[300], loader[320], prog[300];
        snprintf(libdir, sizeof(libdir), "%s/lib", root);
        snprintf(loader, sizeof(loader), "%s/ld-uClibc.so.0", libdir);
        snprintf(prog, sizeof(prog), "%s/remote_ui", root);
        assert(mkdir(libdir, 0755) == 0);

        /* An ELF32 little-endian file: header, nph program headers at 52, the interpreter
         * string at 200 when interp is given */
        #define LE32(b, v) do { (b)[0] = (uint8_t)(v); (b)[1] = (uint8_t)((v) >> 8); \
                                (b)[2] = (uint8_t)((v) >> 16); (b)[3] = (uint8_t)((v) >> 24); } while (0)
        #define LE16(b, v) do { (b)[0] = (uint8_t)(v); (b)[1] = (uint8_t)((v) >> 8); } while (0)
        uint8_t img[256];
        const char *interp = "/lib/ld-uClibc.so.0";
        for (int c = 0; c < 2; c++) {
            memset(img, 0, sizeof(img));
            memcpy(img, "\177ELF", 4);
            img[4] = 1; img[5] = 1; img[6] = 1;
            LE32(img + 28, 52);   /* e_phoff */
            LE16(img + 42, 32);   /* e_phentsize */
            LE16(img + 44, 2);    /* e_phnum */
            LE32(img + 52, 1);    /* PT_LOAD */
            if (c == 1) {
                LE32(img + 84, 3);                              /* PT_INTERP */
                LE32(img + 84 + 4, 200);                        /* p_offset */
                LE32(img + 84 + 16, (uint32_t)strlen(interp) + 1); /* p_filesz */
                memcpy(img + 200, interp, strlen(interp) + 1);
            } else {
                LE32(img + 84, 1);
            }
            FILE *pf = fopen(prog, "wb");
            assert(pf && fwrite(img, 1, sizeof(img), pf) == sizeof(img));
            fclose(pf);
            if (c == 0) {
                assert(ota_elf_loader_present(prog, root));
            } else {
                assert(!ota_elf_loader_present(prog, root)); /* no loader yet */
                FILE *lf = fopen(loader, "w");
                assert(lf);
                fclose(lf);
                assert(ota_elf_loader_present(prog, root));
                unlink(loader);
            }
        }
        /* an interpreter string without its end, or truncated program headers: refused */
        img[200 + strlen(interp)] = 'x';
        FILE *pf = fopen(prog, "wb");
        assert(pf && fwrite(img, 1, sizeof(img), pf) == sizeof(img));
        fclose(pf);
        assert(!ota_elf_loader_present(prog, root));
        pf = fopen(prog, "wb");
        assert(pf && fwrite(img, 1, 60, pf) == 60);
        fclose(pf);
        assert(!ota_elf_loader_present(prog, root));
        /* a 64-bit ELF, or no ELF at all: not the remote's program */
        img[4] = 2;
        pf = fopen(prog, "wb");
        assert(pf && fwrite(img, 1, sizeof(img), pf) == sizeof(img));
        fclose(pf);
        assert(!ota_elf_loader_present(prog, root));
        assert(!ota_elf_loader_present("/nonexistent/remote_ui", root));
        assert(ota_elf_interp("/nonexistent/remote_ui", NULL, 0) == -1);

        /* ota_check_new_binary: what the installer decides. A static ELF: installed. A
         * shared-library one: refused without its loader, and refused when it does not pass
         * --check (this host cannot run an ARM program: exec fails). No ELF: a corrupt transfer. */
        for (int c = 0; c < 2; c++) {
            memset(img, 0, sizeof(img));
            memcpy(img, "\177ELF", 4);
            img[4] = 1; img[5] = 1; img[6] = 1;
            LE32(img + 28, 52); LE16(img + 42, 32); LE16(img + 44, 2);
            LE32(img + 52, 1);
            if (c == 1) {
                LE32(img + 84, 3); LE32(img + 84 + 4, 200); LE32(img + 84 + 16, (uint32_t)strlen(interp) + 1);
                memcpy(img + 200, interp, strlen(interp) + 1);
            } else {
                LE32(img + 84, 1);
            }
            pf = fopen(prog, "wb");
            assert(pf && fwrite(img, 1, sizeof(img), pf) == sizeof(img));
            fclose(pf);
            chmod(prog, 0755);
            char got[128] = "";
            assert(ota_elf_interp(prog, got, sizeof(got)) == c);
            assert(c == 0 || strcmp(got, interp) == 0);
            if (c == 0) {
                assert(ota_check_new_binary(prog, root, 2000) == OTA_BIN_OK);
            } else {
                assert(ota_check_new_binary(prog, root, 2000) == OTA_BIN_WONT_RUN); /* no loader */
                FILE *lf = fopen(loader, "w");
                assert(lf);
                fclose(lf);
                assert(ota_check_new_binary(prog, root, 2000) == OTA_BIN_WONT_RUN); /* --check does not run */
                unlink(loader);
            }
        }
        pf = fopen(prog, "wb");
        assert(pf && fwrite("garbage!", 1, 8, pf) == 8);
        fclose(pf);
        assert(ota_check_new_binary(prog, root, 2000) == OTA_BIN_NOT_ELF);
        #undef LE32
        #undef LE16

        /* ota_program_check_runs: the program's own --check, with its exit code, and killed
         * when it does not end */
        static const struct { const char *body; bool want; } runs[] = {
            { "#!/bin/sh\n[ \"$1\" = --check ] && [ $# = 1 ] && exit 0\nexit 9\n", true },
            { "#!/bin/sh\nexit 1\n", false },
            /* no descriptor of /dev/null but 0 and 1 reaches the program */
            { "#!/bin/sh\nfor f in /proc/$$/fd/*; do case ${f##*/} in 0|1|2) continue ;; esac\n"
              "[ \"$(readlink $f)\" = /dev/null ] && exit 1; done; exit 0\n", true },
            { "#!/bin/sh\nkill -SEGV $$\n", false },
            { "#!/bin/sh\nexec sleep 30\n", false },
        };
        for (size_t r = 0; r < sizeof(runs) / sizeof(runs[0]); r++) {
            pf = fopen(prog, "w");
            assert(pf);
            fputs(runs[r].body, pf);
            fclose(pf);
            chmod(prog, 0755);
            uint64_t t0 = get_monotonic_ms();
            assert(ota_program_check_runs(prog, 500) == runs[r].want);
            assert(get_monotonic_ms() - t0 < 5000); /* the one that hangs is killed */
        }
        assert(!ota_program_check_runs("/nonexistent/remote_ui", 500));
        unlink(prog); rmdir(libdir); rmdir(root);
        printf("[+] Step 10 passed: a shared-library remote_ui is installed only where its loader is and it starts\n");
    }

    /* 11. ota_install_remote_ui: a shared-library build replacing a static one keeps that static
     * one as remote_ui.static (a second name, no copy), which later shared-library updates leave
     * alone; a static build installed removes it */
    {
        char dir[] = "/tmp/test_ota_static_XXXXXX";
        assert(mkdtemp(dir) != NULL);
        char cur[300], neu[300], bak[300], st[300];
        snprintf(cur, sizeof(cur), "%s/remote_ui", dir);
        snprintf(neu, sizeof(neu), "%s/remote_ui.new", dir);
        snprintf(bak, sizeof(bak), "%s/remote_ui.bak", dir);
        snprintf(st, sizeof(st), "%s/remote_ui.static", dir);
        /* minimal ELF32 files: static (no PT_INTERP) or shared (PT_INTERP), tagged at byte 250 */
        #define MKELF(path, shared, tag) do { \
            uint8_t e[256] = {0}; memcpy(e, "\177ELF", 4); e[4] = 1; e[5] = 1; e[6] = 1; \
            e[28] = 52; e[42] = 32; e[44] = 1; e[52] = (shared) ? 3 : 1; \
            if (shared) { e[56] = 200; e[68] = 20; memcpy(e + 200, "/lib/ld-uClibc.so.0", 20); } \
            e[250] = (tag); FILE *ef = fopen(path, "wb"); assert(ef && fwrite(e, 1, 256, ef) == 256); fclose(ef); \
        } while (0)
        #define TAG(path) ({ uint8_t t_[256] = {0}; FILE *tf = fopen(path, "rb"); \
            size_t tn_ = tf ? fread(t_, 1, 256, tf) : 0; if (tf) fclose(tf); tn_ == 256 ? t_[250] : 0; })

        /* as the installer: the static build kept first, then the switch */
        #define INSTALL(self) (ota_keep_static(neu, cur, bak, st, self) != 0 ? -1 : ota_install_remote_ui(neu, cur, bak, st, self))

        MKELF(cur, false, 'S');
        MKELF(neu, true, '1');
        assert(INSTALL("/proc/self/exe") == 0);
        assert(TAG(cur) == '1' && TAG(bak) == 'S' && TAG(st) == 'S');
        struct stat a, b;
        assert(stat(bak, &a) == 0 && stat(st, &b) == 0 && a.st_ino == b.st_ino); /* one file, two names */

        /* a second shared update: remote_ui.bak becomes the first shared one, remote_ui.static stays */
        MKELF(neu, true, '2');
        assert(INSTALL("/proc/self/exe") == 0);
        assert(TAG(cur) == '2' && TAG(bak) == '1' && TAG(st) == 'S');

        /* a third one, the usual state of a 6.18 remote: remote_ui and remote_ui.bak are both
         * shared-library builds, and remote_ui.static stays */
        MKELF(neu, true, '9');
        assert(INSTALL("/proc/self/exe") == 0);
        assert(TAG(cur) == '9' && TAG(bak) == '2' && TAG(st) == 'S');
        /* a remote_ui.static that is a shared-library build is no fallback: refused, nothing changed */
        unlink(st);
        MKELF(st, true, 'Z'); MKELF(neu, true, 'Y');
        assert(INSTALL("/proc/self/exe") != 0);
        assert(TAG(cur) == '9' && TAG(bak) == '2' && TAG(neu) == 'Y' && TAG(st) == 'Z');
        unlink(st); unlink(neu);
        MKELF(st, false, 'S');

        /* a static build installed: it is the fallback itself, remote_ui.static goes */
        MKELF(neu, false, 'T');
        assert(INSTALL("/proc/self/exe") == 0);
        assert(TAG(cur) == 'T' && access(st, F_OK) != 0);

        /* static to static: no remote_ui.static made */
        MKELF(neu, false, 'U');
        assert(INSTALL("/proc/self/exe") == 0);
        assert(TAG(cur) == 'U' && access(st, F_OK) != 0);

        /* a failed install (no new file) keeps remote_ui.static */
        MKELF(cur, true, '3');
        MKELF(st, false, 'S');
        assert(ota_install_remote_ui(neu, cur, bak, st, "/proc/self/exe") != 0);
        assert(TAG(st) == 'S');

        /* the backup runs because the installed static build fails: the backup is the one kept.
         * Two files: the failed install above left remote_ui.bak a second name of remote_ui */
        unlink(st); unlink(bak); unlink(cur);
        MKELF(cur, false, 'F'); MKELF(bak, false, 'G'); MKELF(neu, true, '4');
        assert(INSTALL(bak) == 0);
        assert(TAG(cur) == '4' && TAG(bak) == 'G' && TAG(st) == 'G');
        /* again from that backup (already the same file): no temporary name left */
        MKELF(neu, true, '5');
        assert(INSTALL(bak) == 0);
        char stmp[320];
        snprintf(stmp, sizeof(stmp), "%s.tmp", st);
        assert(TAG(st) == 'G' && access(stmp, F_OK) != 0);
        /* a shared-library backup runs, the installed build is static: the only static one is kept */
        unlink(st);
        MKELF(cur, false, 'F'); unlink(bak); MKELF(bak, true, 'H'); MKELF(neu, true, '6');
        assert(INSTALL(bak) == 0);
        assert(TAG(st) == 'F' && TAG(bak) == 'H');
        /* remote_ui.static is missing and remote_ui is a shared-library build: a static backup is
         * kept, with none the shared-library build is refused and nothing changes */
        unlink(st); unlink(bak); unlink(cur);
        MKELF(cur, true, 'I'); MKELF(bak, false, 'J'); MKELF(neu, true, 'K');
        assert(INSTALL("/proc/self/exe") == 0);
        assert(TAG(cur) == 'K' && TAG(bak) == 'I' && TAG(st) == 'J');
        unlink(st);
        MKELF(neu, true, 'L');
        assert(INSTALL("/proc/self/exe") != 0);
        assert(TAG(cur) == 'K' && TAG(bak) == 'I' && TAG(neu) == 'L' && access(st, F_OK) != 0);
        /* no hard link: a copy */
        unlink(st); unlink(bak); unlink(cur);
        MKELF(cur, false, 'C'); MKELF(neu, true, '7');
        s_link_fails = true;
        assert(ota_keep_static(neu, cur, bak, st, "/proc/self/exe") == 0);
        s_link_fails = false;
        assert(TAG(st) == 'C' && stat(cur, &a) == 0 && stat(st, &b) == 0 && a.st_ino != b.st_ino);

        /* 12. ota_prepare_install: the whole install up to the first file replaced. The remote_ui of
         * a package that does not pass --check, or no static build that could be kept, replaces and
         * leaves nothing */
        char pkg[300], bin[320], scr[320], inst[300], instnew[320], lib[300], ld[320];
        snprintf(pkg, sizeof(pkg), "%s/pkg", dir);
        snprintf(bin, sizeof(bin), "%s/remote_ui", pkg);
        snprintf(scr, sizeof(scr), "%s/init.sh", pkg);
        snprintf(inst, sizeof(inst), "%s/init.sh", dir);
        snprintf(instnew, sizeof(instnew), "%s/init.sh.new", dir);
        snprintf(lib, sizeof(lib), "%s/lib", dir);
        snprintf(ld, sizeof(ld), "%s/ld-uClibc.so.0", lib);
        assert(mkdir(pkg, 0755) == 0 && mkdir(lib, 0755) == 0);
        FILE *sf = fopen(scr, "w"); assert(sf); fputs("new init", sf); fclose(sf);
        sf = fopen(ld, "w"); assert(sf); fclose(sf);
        ota_file_t files[OTA_MAX_PKG_FILES];
        int count = -1;
        unlink(st); unlink(bak); unlink(neu);
        MKELF(cur, false, 'P');
        MKELF(bin, true, 'Q'); /* the loader is there, but this host cannot run it: --check fails */
        assert(ota_prepare_install(bin, pkg, dir, dir, dir, "/proc/self/exe", files, &count) == OTA_BIN_WONT_RUN);
        assert(count == 0 && TAG(cur) == 'P' && access(neu, F_OK) != 0 && access(st, F_OK) != 0 && access(instnew, F_OK) != 0);
        sf = fopen(bin, "w"); assert(sf); fputs("garbage!", sf); fclose(sf);
        assert(ota_prepare_install(bin, pkg, dir, dir, dir, "/proc/self/exe", files, &count) == OTA_BIN_NOT_ELF);
        assert(access(neu, F_OK) != 0 && access(instnew, F_OK) != 0);
        /* one that starts: staged, the installed files untouched until the commit */
        s_check_passes = true;
        MKELF(bin, true, 'Q');
        assert(ota_prepare_install(bin, pkg, dir, dir, dir, "/proc/self/exe", files, &count) == OTA_BIN_OK);
        assert(count == 1 && TAG(cur) == 'P' && TAG(neu) == 'Q' && TAG(st) == 'P');
        assert(access(instnew, F_OK) == 0 && access(inst, F_OK) != 0);
        assert(ota_commit_files(files, count) == 0 && access(inst, F_OK) == 0);
        unlink(inst); unlink(st); unlink(neu);
        /* neither a link nor a copy of the static build (a directory has its name): refused */
        assert(mkdir(st, 0755) == 0);
        assert(ota_prepare_install(bin, pkg, dir, dir, dir, "/proc/self/exe", files, &count) == OTA_BIN_NOT_STAGED);
        assert(count == 0 && TAG(cur) == 'P' && access(neu, F_OK) != 0 && access(instnew, F_OK) != 0);
        s_check_passes = false;
        assert(rmdir(st) == 0);
        unlink(bin); unlink(scr); unlink(ld); rmdir(pkg); rmdir(lib);
        #undef INSTALL
        #undef MKELF
        #undef TAG
        unlink(cur); unlink(bak); unlink(st); unlink(neu); rmdir(dir);
        printf("[+] Step 11 passed: the last static remote_ui is kept while shared-library builds are installed\n");
    }

    /* Clean up */
    unlink("/tmp/remote_ui.ota.gz");
    unlink("/tmp/remote_ui.ota.meta");

    printf("\n[SUCCESS] All RF OTA idempotency, retransmission, and resume tests passed!\n");
    return 0;
}
