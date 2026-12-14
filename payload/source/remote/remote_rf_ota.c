#include "remote_rf_ota.h"
#include "remote_fb.h"
#include "remote_rf.h"
#include "remote_power.h"
#include "remote_ui.h"
#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <fcntl.h>
#include <sys/reboot.h>
#include <time.h>
#include <errno.h>
#include <dirent.h>
#include <signal.h>
#include <sys/wait.h>

#define OTA_MAX_CHUNKS 65536 /* every 16-bit chunk index; OTA_START rejects larger images */
#define OTA_BITMAP_SIZE (OTA_MAX_CHUNKS / 8)
/* Free space kept in /tmp (RAM: logs, the unpacked package) besides the image */
#define OTA_TMP_FREE_MARGIN (64 * 1024)
static uint8_t s_ota_bitmap[OTA_BITMAP_SIZE];
static uint32_t s_current_file_crc = 0;

typedef struct {
    uint32_t total_bytes;
    uint16_t total_chunks;
    uint32_t file_crc;
    uint16_t highest_contiguous_chunk;
    uint16_t chunk_bytes; /* RF_OTA_DATA_BYTES (windowed) or RF_OTA_CHUNK_BYTES (stop-and-wait) */
} ota_meta_t;

/* Chunk size of the transfer in progress (0 until the first data frame tells which kind) */
static uint16_t s_chunk_bytes;

static inline uint16_t ota_chunks_for(uint32_t tot_b, uint16_t chunk_bytes) {
    return (uint16_t)((tot_b + chunk_bytes - 1) / chunk_bytes);
}

static inline bool ota_is_chunk_received(uint32_t c_idx) {
    if (c_idx >= OTA_MAX_CHUNKS) return false;
    return (s_ota_bitmap[c_idx / 8] & (1 << (c_idx % 8))) != 0;
}

static inline void ota_mark_chunk_received(uint32_t c_idx) {
    if (c_idx >= OTA_MAX_CHUNKS) return;
    s_ota_bitmap[c_idx / 8] |= (1 << (c_idx % 8));
}

/* Every chunk below s_contig_hint is received (reset at OTA_START): each chunk ACK asks for the
 * contiguous count, so the scan continues from there instead of from chunk 0 */
static uint16_t s_contig_hint;
static uint16_t ota_get_highest_contiguous_chunk(uint16_t total_chunks) {
    for (uint32_t i = s_contig_hint; i < total_chunks && i < OTA_MAX_CHUNKS; i++) {
        if (!ota_is_chunk_received(i)) {
            s_contig_hint = i;
            return i;
        }
    }
    s_contig_hint = total_chunks;
    return total_chunks;
}

static void ota_save_meta(uint32_t tot_b, uint16_t tot_c, uint32_t crc, uint16_t contig_chunk) {
    FILE *fm = fopen("/tmp/remote_ui.ota.meta", "wb");
    if (!fm) return;
    ota_meta_t m = { tot_b, tot_c, crc, contig_chunk, s_chunk_bytes };
    fwrite(&m, sizeof(m), 1, fm);
    size_t bm_len = (tot_c + 7) / 8;
    if (bm_len > OTA_BITMAP_SIZE) bm_len = OTA_BITMAP_SIZE;
    fwrite(s_ota_bitmap, 1, bm_len, fm);
    fclose(fm);
}

/* Loads a checkpoint of the same image; on success s_chunk_bytes is the checkpoint's chunk size
 * and *out_contig the first chunk missing, in those units */
static bool ota_load_meta(uint32_t tot_b, uint32_t crc, uint16_t *out_contig) {
    FILE *fm = fopen("/tmp/remote_ui.ota.meta", "rb");
    if (!fm) return false;
    ota_meta_t m;
    if (fread(&m, sizeof(m), 1, fm) != 1) {
        fclose(fm);
        return false;
    }
    if (m.chunk_bytes != RF_OTA_DATA_BYTES && m.chunk_bytes != RF_OTA_CHUNK_BYTES) {
        fclose(fm);
        return false;
    }
    uint16_t tot_c = ota_chunks_for(tot_b, m.chunk_bytes);
    if (m.total_bytes != tot_b || m.total_chunks != tot_c || (crc != 0 && m.file_crc != crc)) {
        fclose(fm);
        return false;
    }
    size_t bm_len = (tot_c + 7) / 8;
    if (bm_len > OTA_BITMAP_SIZE || fread(s_ota_bitmap, 1, bm_len, fm) != bm_len) {
        fclose(fm);
        return false;
    }
    fclose(fm);
    s_chunk_bytes = m.chunk_bytes;
    if (out_contig) *out_contig = ota_get_highest_contiguous_chunk(tot_c);
    return true;
}

void render_ota_overlay(void) {
    /* Header */
    fb_fill_rect(0, 0, FB_WIDTH, 34, RGB_HEADER);
    fb_draw_text_aa(14, 9, tr(STR_OTA_TITLE), RGB_YELLOW, &g_font_title);
    fb_fill_rect(0, 34, FB_WIDTH, 1, RGB_DIVIDER);

    int card_y = 52;

    /* Title */
    fb_draw_text_aa(8, card_y + 18, tr(STR_UPDATING_FIRMWARE), RGB_WHITE, &g_font_title);
    fb_draw_text_aa(8, card_y + 40, tr(STR_RECEIVING_OVER_RF), RGB_TEXT_MUTED, &g_font_main);

    /* Progress Stats */
    char prog_str[48];
    int pct = (g_ota_total_bytes > 0) ? (int)((g_ota_received_bytes * 100ULL) / g_ota_total_bytes) : 0;
    if (pct > 100) pct = 100;
    snprintf(prog_str, sizeof(prog_str), "Progress: %d%% (%u / %u KB)",
             pct, g_ota_received_bytes / 1024, g_ota_total_bytes / 1024);
    fb_draw_text_aa(8, card_y + 72, prog_str, RGB_YELLOW, &g_font_main);

    char chunk_str[48];
    snprintf(chunk_str, sizeof(chunk_str), "Chunks: %u / %u",
             g_ota_received_chunks, g_ota_total_chunks);
    fb_draw_text_aa(8, card_y + 96, chunk_str, RGB_TEXT_MUTED, &g_font_main);

    /* Progress Bar */
    int bar_x = 8;
    int max_w = FB_WIDTH - 16;
    int bar_w = (int)((pct * max_w) / 100);
    fb_fill_rect(bar_x, card_y + 124, max_w, 10, RGB_BG);
    fb_draw_rect(bar_x, card_y + 124, max_w, 10, g_theme.pal.outline);
    if (bar_w > 0) {
        fb_fill_rect(bar_x, card_y + 124, bar_w, 10, RGB_YELLOW);
    }

    fb_draw_text_aa(8, card_y + 148, tr(STR_DO_NOT_POWER_OFF), RGB_RED, &g_font_main);
    fb_draw_text_aa(8, card_y + 172, tr(STR_KEEP_CLOSE_TO_HUB), RGB_TEXT_MUTED, &g_font_main);

    /* Lock banner / stall indication */
    fb_fill_rect(0, FB_HEIGHT - 30, FB_WIDTH, 30, RGB_HEADER);
    uint64_t quiet_ms = (g_ota_last_packet_ms > 0) ? ms_since(get_monotonic_ms(), g_ota_last_packet_ms) : 0;
    if (quiet_ms > 4000) {
        fb_draw_text_aa(18, FB_HEIGHT - 22, "Waiting for Hub...", RGB_YELLOW, &g_font_main);
    } else {
        fb_draw_text_aa(18, FB_HEIGHT - 22, tr(STR_UPDATE_IN_PROGRESS), RGB_YELLOW, &g_font_main);
    }
}

void remote_rf_set_power_mode(uint8_t mode) {
    if (g_rf_fd < 0) return;
    uint8_t cmd[7] = {0x20, mode, 0x00, 0x00, 0x00, 0x00, 0x00};
    pthread_mutex_lock(&g_rf_write_mutex);
    if (write(g_rf_fd, cmd, sizeof(cmd)) < 0) {}
    pthread_mutex_unlock(&g_rf_write_mutex);
    g_rf_pm = mode;
    printf("[*] CC2544 power mode 0x%02X\n", mode);
}

/* Logitech's firmware keeps the radio in RF_PM_TRANSFER for a whole HOT transfer: in that mode the
 * remote's CC2544 fetches the Hub's queued frames by itself (about 250 a second on a Harmony
 * Ultimate), while in RF_PM_ACTIVE it gets one only in the acknowledgement of a frame it sent. */
void ota_set_updating(bool on) {
    g_is_ota_updating = on;
    remote_rf_set_power_mode(on ? RF_PM_TRANSFER : RF_PM_ACTIVE);
}

/* First data frame of a transfer: settle the chunk size. A checkpoint made with the other kind of
 * frames cannot be continued, so the image is restarted from chunk 0. */
static bool ota_begin_chunks(uint16_t chunk_bytes) {
    if (s_chunk_bytes == chunk_bytes) return true;
    if (s_chunk_bytes != 0) {
        printf("[*] RF OTA: %u-byte chunks after a checkpoint of %u-byte chunks, starting over\n", chunk_bytes, s_chunk_bytes);
        if (g_ota_file) fclose(g_ota_file);
        g_ota_file = fopen("/tmp/remote_ui.ota.gz", "wb");
        if (!g_ota_file) return false;
        unlink("/tmp/remote_ui.ota.meta");
        memset(s_ota_bitmap, 0, sizeof(s_ota_bitmap));
        g_ota_received_chunks = 0;
        g_ota_received_bytes = 0;
    }
    s_chunk_bytes = chunk_bytes;
    s_contig_hint = 0;
    g_ota_total_chunks = ota_chunks_for(g_ota_total_bytes, chunk_bytes);
    return true;
}

static void ota_send_chunk_ack(uint8_t seq) {
    /* The contiguous count lets a windowed Hub resend from the first missing chunk */
    uint16_t contig = ota_get_highest_contiguous_chunk(g_ota_total_chunks);
    rf_frame_t ack;
    rf_build_ack(&ack, g_remote_slot, seq, 0x00);
    ack.payload[2] = (uint8_t)(contig & 0xFF);
    ack.payload[3] = (uint8_t)((contig >> 8) & 0xFF);
    ack.payload[4] = RF_OTA_WINDOWED;
    rf_send_frame(&ack);

    /* Resume checkpoint, at most twice a second (a windowed Hub asks for an ACK about 15 times
     * a second) and once complete */
    static uint64_t s_last_meta_ms = 0;
    uint64_t t_meta = get_monotonic_ms();
    if (ms_since(t_meta, s_last_meta_ms) >= 500 || contig == g_ota_total_chunks) {
        s_last_meta_ms = t_meta;
        ota_save_meta(g_ota_total_bytes, g_ota_total_chunks, s_current_file_crc, contig);
    }
}

static void ota_mark_progress_render(void) {
    static uint64_t last_ota_render_ms = 0;
    uint64_t now_ms = get_monotonic_ms();
    if (now_ms - last_ota_render_ms >= 500) {
        last_ota_render_ms = now_ms;
        g_screen_dirty = true;
    }
}

/* A chunk that could not be written (/tmp full) is not counted as received */
static void ota_note_write_error(void) {
    static uint64_t s_last_ms = 0;
    uint64_t now = get_monotonic_ms();
    if (s_last_ms == 0 || ms_since(now, s_last_ms) > 5000) {
        s_last_ms = now;
        printf("[-] RF OTA: a chunk could not be written to /tmp/remote_ui.ota.gz: %s\n", strerror(errno));
    }
}

/* RF_OTA_DATA frame as read from /dev/rfspi: 20 <pipe> 12 <slot> <0x60|idx[3:0]|ack> <idx[11:4]> <data[26]> */
void handle_ota_data_frame(const uint8_t *pkt) {
    if (!g_is_ota_updating || !g_ota_file) return;
    if (!ota_begin_chunks(RF_OTA_DATA_BYTES)) return;
    g_ota_last_packet_ms = get_monotonic_ms();
    g_last_activity_time = time(NULL);

    /* 12-bit index, completed from the chunk expected next (at most 64 in flight either way) */
    uint32_t idx12 = (uint32_t)(pkt[4] & 0x0F) | ((uint32_t)pkt[5] << 4);
    uint32_t expect = s_contig_hint;
    uint32_t idx = (expect & ~0xFFFu) | idx12;
    if (idx + 2048 < expect) idx += 0x1000;
    else if (idx > expect + 2048 && idx >= 0x1000) idx -= 0x1000;
    if (idx >= g_ota_total_chunks) return;

    uint32_t off = idx * RF_OTA_DATA_BYTES;
    uint32_t d_len = g_ota_total_bytes - off;
    if (d_len > RF_OTA_DATA_BYTES) d_len = RF_OTA_DATA_BYTES;
    if (fseek(g_ota_file, (long)off, SEEK_SET) != 0 || fwrite(&pkt[6], 1, d_len, g_ota_file) != d_len) {
        ota_note_write_error();
        return; /* not received: the contiguous count stops here and the Hub sends it again */
    }
    if (!ota_is_chunk_received((uint16_t)idx)) {
        ota_mark_chunk_received((uint16_t)idx);
        g_ota_received_bytes += d_len;
        g_ota_received_chunks++;
    }
    if (pkt[4] & RF_OTA_HDR_ACK) ota_send_chunk_ack(pkt[4] & 0x0F);
    ota_mark_progress_render();
}

/* Free space kept on /data besides the new binary when it is staged */
#define OTA_INSTALL_FREE_MARGIN (64 * 1024)

int ota_sync_file(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int rc = fsync(fd);
    close(fd);
    return rc;
}

int ota_stage_file(const char *src, const char *dst, uint64_t free_margin) {
    struct stat st;
    if (stat(src, &st) != 0 || st.st_size <= 0) {
        printf("[-] OTA install: cannot read %s\n", src);
        return -1;
    }
    char dir[160];
    snprintf(dir, sizeof(dir), "%s", dst);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) *slash = '\0';
    else snprintf(dir, sizeof(dir), "%s", slash ? "/" : ".");
    struct statvfs vfs;
    if (statvfs(dir, &vfs) == 0) {
        uint64_t avail = (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
        if (avail < (uint64_t)st.st_size + free_margin) {
            printf("[-] OTA install: %llu bytes free in %s, %llu needed\n", (unsigned long long)avail, dir,
                   (unsigned long long)st.st_size + (unsigned long long)free_margin);
            return -1;
        }
    }

    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (out < 0) {
        printf("[-] OTA install: cannot create %s: %s\n", dst, strerror(errno));
        close(in);
        return -1;
    }
    uint8_t buf[8192];
    off_t total = 0;
    int ok = 1;
    for (;;) {
        ssize_t n = read(in, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { ok = 0; break; }
        if (n == 0) break;
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out, buf + off, (size_t)(n - off));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) { ok = 0; break; }
            off += w;
            total += w;
        }
        if (!ok) break;
    }
    if (ok && fsync(out) != 0) ok = 0;
    if (close(out) != 0) ok = 0;
    close(in);
    if (!ok || total != st.st_size) {
        printf("[-] OTA install: copy to %s failed (%lld of %lld bytes): %s\n", dst, (long long)total,
               (long long)st.st_size, strerror(errno));
        unlink(dst);
        return -1;
    }
    chmod(dst, 0755);
    return 0;
}

int ota_replace_file(const char *new_path, const char *path, const char *bak_path) {
    if (bak_path && access(path, F_OK) == 0) {
        /* The backup is a second name of the current file: no copy, no extra space */
        unlink(bak_path);
        if (link(path, bak_path) != 0) {
            /* A file system without hard links (or a union mount refusing them): copy as before */
            printf("[!] OTA install: hard link %s -> %s failed (%s), copying\n", path, bak_path, strerror(errno));
            char cmd[400];
            snprintf(cmd, sizeof(cmd), "cp -f '%s' '%s' 2>/dev/null", path, bak_path);
            if (system(cmd) != 0) printf("[!] OTA install: no backup of %s\n", path);
        }
    }
    /* Same file system: path is the old file or the complete new one, never a part of it */
    if (rename(new_path, path) != 0) {
        printf("[-] OTA install: rename %s -> %s failed: %s\n", new_path, path, strerror(errno));
        return -1;
    }
    char dir[160];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = '\0';
        ota_sync_file(dir); /* the rename itself on flash */
    }
    return 0;
}

/* self_exe (/proc/self/exe) is the backup file: the supervisor started it because the installed
 * binary is missing or keeps failing. Decided from the running file itself (same inode), whatever
 * name or link it was started through. */
static bool ota_runs_backup(const char *bak_path, const char *self_exe) {
    struct stat run_st, bak_st;
    return bak_path && self_exe && stat(self_exe, &run_st) == 0 && stat(bak_path, &bak_st) == 0 &&
           run_st.st_dev == bak_st.st_dev && run_st.st_ino == bak_st.st_ino;
}

int ota_install_binary(const char *new_path, const char *path, const char *bak_path, const char *self_exe) {
    /* The previous version is started by the supervisor when the installed one keeps failing.
     * If that previous version is what runs now, the installed binary is the failing one: keep
     * the backup instead of replacing it with it. */
    if (ota_runs_backup(bak_path, self_exe)) {
        printf("[*] OTA install: running the backup %s, it is kept (the replaced %s is not backed up)\n",
               bak_path, path);
        bak_path = NULL;
    }
    return ota_replace_file(new_path, path, bak_path);
}

static int ota_file_add(ota_file_t *files, int max, int n, const char *src, const char *dir, const char *name) {
    if (n < 0 || n >= max) return -1;
    if (snprintf(files[n].src, sizeof(files[n].src), "%s", src) >= (int)sizeof(files[n].src) ||
        snprintf(files[n].dst, sizeof(files[n].dst), "%s/%s", dir, name) >= (int)sizeof(files[n].dst)) {
        printf("[-] OTA install: path too long for %s\n", name);
        return -1;
    }
    return n + 1;
}

int ota_package_files(const char *pkg_dir, const char *data_dir, const char *initd_dir, ota_file_t *files, int max) {
    char src[OTA_PATH_MAX];
    int n = 0;
    snprintf(src, sizeof(src), "%s/rcS.local", pkg_dir);
    if (access(src, F_OK) == 0) {
        n = ota_file_add(files, max, n, src, initd_dir, "rcS.local");
        n = ota_file_add(files, max, n, src, data_dir, "rcS.local");
    }
    DIR *d = opendir(pkg_dir);
    if (!d) return -1;
    struct dirent *e;
    while (n >= 0 && (e = readdir(d)) != NULL) {
        size_t len = strlen(e->d_name);
        if (len <= 3 || e->d_name[0] == '.' || strcmp(e->d_name + len - 3, ".sh") != 0) continue;
        if (snprintf(src, sizeof(src), "%s/%s", pkg_dir, e->d_name) >= (int)sizeof(src)) { n = -1; break; }
        struct stat st;
        if (stat(src, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        n = ota_file_add(files, max, n, src, data_dir, e->d_name);
    }
    closedir(d);
    snprintf(src, sizeof(src), "%s/remote_sync", pkg_dir);
    if (n >= 0 && access(src, F_OK) == 0) n = ota_file_add(files, max, n, src, data_dir, "remote_sync");
    return n;
}

/* ELF32 little-endian fields (the remote is ARM little-endian; read byte by byte, so the test
 * host's own order does not matter) */
static uint32_t ota_le32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static uint16_t ota_le16(const uint8_t *b) { return (uint16_t)(b[0] | (b[1] << 8)); }

int ota_elf_interp(const char *path, char *interp, size_t interp_sz) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint8_t eh[52];
    if (fread(eh, 1, sizeof(eh), f) != sizeof(eh) || memcmp(eh, "\177ELF", 4) != 0 ||
        eh[4] != 1 /* ELFCLASS32 */ || eh[5] != 1 /* ELFDATA2LSB */) {
        fclose(f);
        return -1;
    }
    uint32_t phoff = ota_le32(eh + 28);
    uint16_t phentsize = ota_le16(eh + 42), phnum = ota_le16(eh + 44);
    if (phentsize < 32 || phnum == 0 || phnum > 64) {
        fclose(f);
        return -1;
    }
    int rc = 0; /* no PT_INTERP: a static program */
    for (uint16_t i = 0; i < phnum; i++) {
        uint8_t ph[32];
        if (fseek(f, (long)phoff + (long)i * phentsize, SEEK_SET) != 0 || fread(ph, 1, sizeof(ph), f) != sizeof(ph)) {
            rc = -1;
            break;
        }
        if (ota_le32(ph) != 3 /* PT_INTERP */) continue;
        uint32_t off = ota_le32(ph + 4), sz = ota_le32(ph + 16);
        char buf[128];
        if (sz < 2 || sz > sizeof(buf) || fseek(f, (long)off, SEEK_SET) != 0 || fread(buf, 1, sz, f) != sz ||
            buf[sz - 1] != '\0' || buf[0] != '/') {
            rc = -1;
            break;
        }
        if (interp && interp_sz) snprintf(interp, interp_sz, "%s", buf);
        rc = 1;
        break;
    }
    fclose(f);
    return rc;
}

bool ota_elf_loader_present(const char *path, const char *root) {
    char interp[128];
    int rc = ota_elf_interp(path, interp, sizeof(interp));
    if (rc <= 0) return rc == 0;
    char full[256];
    snprintf(full, sizeof(full), "%s%s", root ? root : "", interp);
    if (access(full, R_OK) == 0) return true;
    printf("[-] OTA install: the new remote_ui needs %s, which this system does not have\n", interp);
    return false;
}

bool ota_program_check_runs(const char *path, int timeout_ms) {
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, STDIN_FILENO);
            dup2(nul, STDOUT_FILENO);
            if (nul > STDERR_FILENO) close(nul);
        }
        execl(path, path, "--check", (char *)NULL);
        _exit(127);
    }
    int status = 0;
    for (int waited = 0;; waited += 50) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0 && errno != EINTR) return false;
        if (waited >= timeout_ms) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            printf("[-] OTA install: %s --check did not end within %d ms\n", path, timeout_ms);
            return false;
        }
        usleep(50000);
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return true;
    printf("[-] OTA install: %s --check failed (%s %d): it would not start here\n", path,
           WIFEXITED(status) ? "exit" : "signal", WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));
    return false;
}

int ota_check_new_binary(const char *path, const char *root, int timeout_ms) {
    char interp[128];
    int rc = ota_elf_interp(path, interp, sizeof(interp));
    if (rc < 0) {
        /* not a 32-bit little-endian ELF, or its program headers cannot be read: a corrupt transfer */
        FILE *f = fopen(path, "rb");
        uint8_t hdr[4] = {0};
        bool elf = f && fread(hdr, 1, 4, f) == 4 && memcmp(hdr, "\177ELF", 4) == 0;
        if (f) fclose(f);
        return elf ? OTA_BIN_WONT_RUN : OTA_BIN_NOT_ELF;
    }
    if (rc == 0) return OTA_BIN_OK; /* static: starts on every system of its platform */
    /* a shared-library build: its loader, then one start of it, which with -z now (build/compile_all.sh)
     * loads every library and resolves every symbol before main() returns at --check */
    if (!ota_elf_loader_present(path, root)) return OTA_BIN_WONT_RUN;
    return ota_program_check_runs(path, timeout_ms) ? OTA_BIN_OK : OTA_BIN_WONT_RUN;
}

int ota_keep_static(const char *new_path, const char *path, const char *bak_path, const char *static_path,
                    const char *self_exe) {
    /* A shared-library build replaces a static one: the static one stays as static_path, which no
     * later shared-library update replaces. /data outlives the root file system (an older image
     * booted as rootfs.sqfs.old, one put back over USB), and without its C library no
     * shared-library build starts: init.sh and remote_watchdog.sh start static_path then. When
     * the backup runs, the installed build is the one that fails: the backup is the one to keep. */
    if (ota_elf_interp(new_path, NULL, 0) != 1) return 0;
    const char *src = NULL;
    if (ota_runs_backup(bak_path, self_exe) && ota_elf_interp(bak_path, NULL, 0) == 0) src = bak_path;
    else if (ota_elf_interp(path, NULL, 0) == 0) src = path;
    else if (ota_elf_interp(static_path, NULL, 0) == 0) return 0; /* made when the first shared-library build came */
    else if (bak_path && ota_elf_interp(bak_path, NULL, 0) == 0) src = bak_path; /* static_path is missing */
    if (!src) {
        /* Refused: the Hub sends the static image next, which the shared-library update after it keeps */
        printf("[-] OTA install: no static remote_ui to keep as %s: no shared-library build without it\n", static_path);
        return -1;
    }
    char tmp[OTA_PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", static_path);
    unlink(tmp);
    /* a second name of the file: no copy, the space is the one remote_ui.bak would hold */
    if (link(src, tmp) != 0) {
        printf("[!] OTA install: hard link %s -> %s failed (%s), copying\n", src, tmp, strerror(errno));
        if (ota_stage_file(src, tmp, OTA_INSTALL_FREE_MARGIN) != 0) tmp[0] = '\0';
    }
    if (!tmp[0] || rename(tmp, static_path) != 0) {
        if (tmp[0]) unlink(tmp);
        printf("[-] OTA install: could not keep the static %s as %s: no shared-library build without it\n", src,
               static_path);
        return -1;
    }
    unlink(tmp); /* rename() leaves it when both names already were the same file */
    printf("[*] OTA install: the static %s kept as %s\n", src, static_path);
    return 0;
}

int ota_install_remote_ui(const char *new_path, const char *path, const char *bak_path, const char *static_path,
                          const char *self_exe) {
    int new_kind = ota_elf_interp(new_path, NULL, 0);
    if (ota_install_binary(new_path, path, bak_path, self_exe) != 0) return -1;
    /* a static build installed: it is the fallback itself */
    if (new_kind == 0 && static_path && unlink(static_path) == 0)
        printf("[*] OTA install: a static remote_ui is installed, %s removed\n", static_path);
    return 0;
}

static void ota_drop_staged(const ota_file_t *files, int from, int to) {
    char neu[OTA_PATH_MAX + 8];
    for (int i = from; i < to; i++) {
        snprintf(neu, sizeof(neu), "%s.new", files[i].dst);
        unlink(neu);
    }
}

int ota_stage_files(const ota_file_t *files, int n, uint64_t free_margin) {
    char neu[OTA_PATH_MAX + 8];
    for (int i = 0; i < n; i++) {
        snprintf(neu, sizeof(neu), "%s.new", files[i].dst);
        if (ota_stage_file(files[i].src, neu, free_margin) != 0) {
            ota_drop_staged(files, 0, i);
            return -1;
        }
    }
    return 0;
}

int ota_commit_files(const ota_file_t *files, int n) {
    char neu[OTA_PATH_MAX + 8], bak[OTA_PATH_MAX + 8];
    for (int i = 0; i < n; i++) {
        snprintf(neu, sizeof(neu), "%s.new", files[i].dst);
        snprintf(bak, sizeof(bak), "%s.bak", files[i].dst);
        if (ota_replace_file(neu, files[i].dst, bak) != 0) {
            ota_drop_staged(files, i, n);
            return -1;
        }
    }
    return 0;
}

int ota_prepare_install(const char *bin_path, const char *pkg_dir, const char *data_dir, const char *initd_dir,
                        const char *root, const char *self_exe, ota_file_t *files, int *count) {
    char path[OTA_PATH_MAX], neu[OTA_PATH_MAX + 8], bak[OTA_PATH_MAX + 8], stat_path[OTA_PATH_MAX + 8];
    *count = 0;
    if (snprintf(path, sizeof(path), "%s/remote_ui", data_dir) >= (int)sizeof(path)) return OTA_BIN_NOT_STAGED;
    snprintf(neu, sizeof(neu), "%s.new", path);
    snprintf(bak, sizeof(bak), "%s.bak", path);
    snprintf(stat_path, sizeof(stat_path), "%s.static", path);
    /* An ELF file, and one that starts on this system: a shared-library build needs its loader and
     * the C library it was built with */
    int check = ota_check_new_binary(bin_path, root, OTA_CHECK_TIMEOUT_MS);
    if (check != OTA_BIN_OK) return check;
    /* The new binary is written to /data first, next to its target, and checked: the switch is
     * then a single rename, so /data/remote_ui is always the old binary or the whole new one, and
     * a copy that fails (no space left) keeps the old one in place */
    if ((pkg_dir ? ota_stage_file(bin_path, neu, OTA_INSTALL_FREE_MARGIN) : ota_sync_file(neu)) != 0)
        return OTA_BIN_NOT_STAGED;
    /* The boot hook, the scripts and remote_sync of a package are staged the same way, each as
     * <target>.new next to its target, before any of them replaces a file: a copy that fails
     * leaves every installed file as it was */
    int n = pkg_dir ? ota_package_files(pkg_dir, data_dir, initd_dir, files, OTA_MAX_PKG_FILES) : 0;
    if (n < 0) printf("[-] OTA install: cannot list the files of the package\n");
    if (n < 0 || ota_stage_files(files, n, OTA_INSTALL_FREE_MARGIN) != 0) {
        unlink(neu);
        return OTA_BIN_NOT_STAGED;
    }
    if (ota_keep_static(neu, path, bak, stat_path, self_exe) != 0) {
        ota_drop_staged(files, 0, n);
        unlink(neu);
        return OTA_BIN_NOT_STAGED;
    }
    *count = n;
    return OTA_BIN_OK;
}

static void ota_install_failed(uint8_t seq) {
    printf("[-] OTA install failed: the current binary is kept\n");
    system("rm -rf /tmp/remote_ota_pkg /data/remote_ui.new /tmp/remote_ui.ota.gz 2>/dev/null || true");
    rf_frame_t ack;
    rf_build_ack(&ack, g_remote_slot, seq, RF_OTA_INSTALL_FAILED);
    rf_send_frame(&ack);
    ota_set_updating(false);
    g_screen_dirty = true;
}

bool handle_ota_frame(const rf_frame_t *f) {
    switch (f->msg_type) {
        case RF_MSG_OTA_START: {
            read_remote_battery();
            uint32_t tot_b = (uint32_t)f->payload[0] | ((uint32_t)f->payload[1] << 8) |
                             ((uint32_t)f->payload[2] << 16) | ((uint32_t)f->payload[3] << 24);
            uint16_t tot_c = (uint16_t)f->payload[4] | ((uint16_t)f->payload[5] << 8);
            uint32_t file_crc = (uint32_t)f->payload[6] | ((uint32_t)f->payload[7] << 8) |
                                ((uint32_t)f->payload[8] << 16) | ((uint32_t)f->payload[9] << 24);
            s_current_file_crc = file_crc;
            s_contig_hint = 0;
            s_chunk_bytes = 0;

            printf("[*] RF OTA START: %u bytes, %u chunks, CRC32=0x%08X, batt=%d%% chg=%d\n",
                   tot_b, tot_c, file_crc, g_battery_info.percent, g_battery_info.charging);

            if (tot_b == 0 || tot_b > RF_OTA_MAX_BYTES) {
                printf("[-] RF OTA REJECTED: image size %u outside 1..%u bytes\n", tot_b, (unsigned)RF_OTA_MAX_BYTES);
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x03);
                rf_send_frame(&ack);
                return true;
            }

            if (g_battery_info.percent < 40 && !g_battery_info.charging) {
                printf("[-] RF OTA REJECTED: Low battery (%d%%) and not charging!\n", g_battery_info.percent);
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x02);
                rf_send_frame(&ack);
                return true;
            }

            /* /tmp is RAM and also holds the logs: an image that does not fit was received to the
             * end, failed the digest, and both sides started over */
            {
                struct stat cur;
                uint64_t have = (stat("/tmp/remote_ui.ota.gz", &cur) == 0 && cur.st_size > 0) ? (uint64_t)cur.st_size : 0;
                uint64_t need = (uint64_t)tot_b > have ? (uint64_t)tot_b - have : 0;
                struct statvfs vfs;
                if (statvfs("/tmp", &vfs) == 0) {
                    uint64_t avail = (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
                    if (avail < need + OTA_TMP_FREE_MARGIN) {
                        printf("[-] RF OTA REJECTED: %llu bytes free in /tmp, %llu needed\n",
                               (unsigned long long)avail, (unsigned long long)(need + OTA_TMP_FREE_MARGIN));
                        rf_frame_t ack;
                        rf_build_ack(&ack, g_remote_slot, f->seq, 0x03);
                        rf_send_frame(&ack);
                        return true;
                    }
                }
            }

            if (g_ota_file) {
                fclose(g_ota_file);
                g_ota_file = NULL;
            }

            uint16_t resume_chunk = 0;
            bool can_resume = false;
            struct stat st;
            if (stat("/tmp/remote_ui.ota.gz", &st) == 0 && st.st_size > 0) {
                if (ota_load_meta(tot_b, file_crc, &resume_chunk)) {
                    uint16_t have_c = ota_chunks_for(tot_b, s_chunk_bytes);
                    /* resume_chunk == have_c: every chunk is here (the Hub's OTA_END was lost):
                     * the Hub sends OTA_END only, instead of the whole image again */
                    if (resume_chunk > 0 && resume_chunk <= have_c) {
                        g_ota_file = fopen("/tmp/remote_ui.ota.gz", "r+b");
                        if (g_ota_file) {
                            can_resume = true;
                            tot_c = have_c;
                            printf("[+] RF OTA resuming from chunk %u / %u (%u bytes, %u-byte chunks)\n",
                                   resume_chunk, tot_c, (uint32_t)resume_chunk * s_chunk_bytes, s_chunk_bytes);
                        }
                    }
                }
            }

            if (!can_resume) {
                resume_chunk = 0;
                s_chunk_bytes = 0;
                memset(s_ota_bitmap, 0, sizeof(s_ota_bitmap));
                unlink("/tmp/remote_ui.ota.meta");
                g_ota_file = fopen("/tmp/remote_ui.ota.gz", "wb");
                if (!g_ota_file) {
                    printf("[-] RF OTA REJECTED: Could not open /tmp/remote_ui.ota.gz\n");
                    rf_frame_t ack;
                    rf_build_ack(&ack, g_remote_slot, f->seq, 0x03);
                    rf_send_frame(&ack);
                    return true;
                }
            }

            ota_set_updating(true);
            g_last_activity_time = time(NULL);
            if (!g_screen_on) {
                fb_set_blank(false);
            }
            g_ota_start_ms = get_monotonic_ms();
            g_ota_last_packet_ms = g_ota_start_ms;
            g_ota_total_bytes = tot_b;
            g_ota_total_chunks = tot_c;
            g_ota_received_chunks = resume_chunk;
            g_ota_received_bytes = (uint32_t)resume_chunk * (can_resume ? s_chunk_bytes : 0);
            g_screen_dirty = true;

            /* The resume chunk goes in the field of its kind: payload[2..3] for a stop-and-wait
             * Hub (22-byte chunks), payload[6..7] for a windowed one (26-byte chunks) */
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            if (can_resume && s_chunk_bytes == RF_OTA_CHUNK_BYTES) {
                ack.payload[2] = (uint8_t)(resume_chunk & 0xFF);
                ack.payload[3] = (uint8_t)((resume_chunk >> 8) & 0xFF);
            } else if (can_resume && s_chunk_bytes == RF_OTA_DATA_BYTES) {
                ack.payload[6] = (uint8_t)(resume_chunk & 0xFF);
                ack.payload[7] = (uint8_t)((resume_chunk >> 8) & 0xFF);
            }
            ack.payload[4] = RF_OTA_WINDOWED;
            rf_send_frame(&ack);
            return true;
        }

        case RF_MSG_OTA_CHUNK: {
            if (!g_is_ota_updating || !g_ota_file) return true;
            if (!ota_begin_chunks(RF_OTA_CHUNK_BYTES)) return true;
            g_ota_last_packet_ms = get_monotonic_ms();
            g_last_activity_time = time(NULL);

            uint16_t c_idx = (uint16_t)f->payload[0] | ((uint16_t)f->payload[1] << 8);
            uint8_t d_len = f->payload[2];
            if (d_len > RF_OTA_CHUNK_BYTES) d_len = RF_OTA_CHUNK_BYTES;
            /* Only chunks of the announced image, and the last one no longer than what is left
             * of it (the windowed frames are checked the same way) */
            uint32_t c_off = (uint32_t)c_idx * RF_OTA_CHUNK_BYTES;
            if (c_idx >= g_ota_total_chunks || c_off >= g_ota_total_bytes) d_len = 0;
            else if (d_len > g_ota_total_bytes - c_off) d_len = (uint8_t)(g_ota_total_bytes - c_off);
            bool write_failed = false;

            if (d_len > 0) {
                /* Seek to precise chunk offset for idempotency against retransmissions */
                if (fseek(g_ota_file, (long)c_off, SEEK_SET) != 0 || fwrite(&f->payload[3], 1, d_len, g_ota_file) != d_len) {
                    ota_note_write_error();
                    write_failed = true;
                    d_len = 0; /* not received */
                }
            }
            if (d_len > 0) {
                bool already_had = ota_is_chunk_received(c_idx);
                if (!already_had) {
                    ota_mark_chunk_received(c_idx);
                    g_ota_received_bytes += d_len;
                    g_ota_received_chunks++;
                }
            }

            if (write_failed && (f->flags & RF_FLAG_ACK_REQ)) {
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x03); /* cannot write: the Hub sends it again */
                rf_send_frame(&ack);
            } else if (f->flags & RF_FLAG_ACK_REQ) {
                ota_send_chunk_ack(f->seq);
            }
            ota_mark_progress_render();
            return true;
        }

        case RF_MSG_OTA_END: {
            if (!g_is_ota_updating || !g_ota_file) return true;
            /* stdio reports a write that did not fit in /tmp only here */
            bool write_err = (fflush(g_ota_file) != 0) || ferror(g_ota_file);
            if (fclose(g_ota_file) != 0) write_err = true;
            g_ota_file = NULL;
            if (write_err) {
                printf("[-] OTA END rejected: the image could not be written to /tmp (no space?)\n");
                unlink("/tmp/remote_ui.ota.gz");
                unlink("/tmp/remote_ui.ota.meta");
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x03);
                rf_send_frame(&ack);
                ota_set_updating(false);
                g_screen_dirty = true;
                return true;
            }

            /* Check that all chunks were actually received */
            uint16_t contig = ota_get_highest_contiguous_chunk(g_ota_total_chunks);
            if (contig < g_ota_total_chunks) {
                printf("[-] OTA END rejected: missing chunks (have up to %u of %u)\n", contig, g_ota_total_chunks);
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x05);
                rf_send_frame(&ack);
                /* The file is closed: leave OTA mode (and the transfer power mode) now instead of
                 * after the 60 s timeout; the checkpoint stays, so the Hub can resume */
                ota_set_updating(false);
                g_screen_dirty = true;
                return true;
            }

            printf("[+] RF OTA END received! Received %u bytes (%u chunks). Verifying file from disk...\n",
                   g_ota_received_bytes, g_ota_received_chunks);

            /* Compute SHA-256 of the complete file on disk (tmpfs in RAM) */
            uint8_t actual_digest[32] = {0};
            FILE *vfile = fopen("/tmp/remote_ui.ota.gz", "rb");
            if (vfile) {
                sha256_ctx_t file_sha;
                sha256_init(&file_sha);
                uint8_t vbuf[4096];
                size_t vrd;
                while ((vrd = fread(vbuf, 1, sizeof(vbuf), vfile)) > 0) {
                    sha256_update(&file_sha, vbuf, vrd);
                }
                sha256_final(actual_digest, &file_sha);
                fclose(vfile);
            }

            /* The image is installed only with the SHA-256 digest (type 0x01) and only when it
             * matches: an OTA_END without the digest marker skipped the check and the image was
             * installed after a 4-byte ELF test. Hubs send the digest since v2.0.0. */
            {
                if (f->payload[0] != 0x01 || memcmp(&f->payload[1], actual_digest, 20) != 0) {
                    printf("[-] OTA %s! Corrupted transfer or untrusted payload.\n",
                           f->payload[0] != 0x01 ? "END without a SHA-256 digest" : "SHA-256 digest mismatch");
                    system("rm -rf /tmp/remote_ota_pkg /data/remote_ui.new /tmp/remote_ui.ota.gz /tmp/remote_ui.ota.meta 2>/dev/null || true");
                    rf_frame_t ack;
                    rf_build_ack(&ack, g_remote_slot, f->seq, 0x06);
                    rf_send_frame(&ack);
                    ota_set_updating(false);
                    g_screen_dirty = true;
                    return true;
                }
                printf("[+] OTA SHA-256 digest verified successfully!\n");
            }

            unlink("/tmp/remote_ui.ota.meta");

            system("rm -rf /tmp/remote_ota_pkg && mkdir -p /tmp/remote_ota_pkg");
            int tar_rc = system("tar -xzf /tmp/remote_ui.ota.gz -C /tmp/remote_ota_pkg 2>/dev/null || "
                                "/data/busybox tar -xzf /tmp/remote_ui.ota.gz -C /tmp/remote_ota_pkg 2>/dev/null || "
                                "/bin/busybox tar -xzf /tmp/remote_ui.ota.gz -C /tmp/remote_ota_pkg 2>/dev/null");

            bool is_pkg = false;
            char bin_path[128] = {0};

            if (tar_rc == 0) {
                static const char *const k_pkg_bins[] = {
                    "/tmp/remote_ota_pkg/remote_ui", "/tmp/remote_ota_pkg/bin/remote_ui", NULL };
                for (int bi = 0; k_pkg_bins[bi]; bi++) {
                    if (access(k_pkg_bins[bi], F_OK) == 0) {
                        snprintf(bin_path, sizeof(bin_path), "%s", k_pkg_bins[bi]);
                        is_pkg = true;
                        break;
                    }
                }
            }

            if (!is_pkg) {
                system("gzip -d -c /tmp/remote_ui.ota.gz > /data/remote_ui.new 2>/dev/null || cat /tmp/remote_ui.ota.gz > /data/remote_ui.new");
                strcpy(bin_path, "/data/remote_ui.new");
            }
            system("chmod +x /tmp/remote_ota_pkg/* /data/remote_ui.new 2>/dev/null || true");

            /* checked (it starts here) and staged next to its targets; nothing is replaced yet */
            ota_file_t pkg_files[OTA_MAX_PKG_FILES];
            int pkg_count = 0;
            int prepared = ota_prepare_install(bin_path, is_pkg ? "/tmp/remote_ota_pkg" : NULL, "/data", "/etc/init.d",
                                               "", "/proc/self/exe", pkg_files, &pkg_count);
            if (prepared == OTA_BIN_WONT_RUN || prepared == OTA_BIN_NOT_STAGED) {
                ota_install_failed(f->seq); /* the Hub is told, the working binary stays */
                return true;
            }

            rf_frame_t ack;
            if (prepared == OTA_BIN_OK) {
                printf("[+] ELF header verified! Replacing binary and installing scripts...\n");

                if (is_pkg) {
                    /* Built-in themes replace their older versions; other themes stay.
                       No basename: the stock BusyBox has none, and an empty name made
                       older builds wipe /data/themes and leave the last theme's files
                       at its top level; those stray files are removed here. */
                    system("mkdir -p /data/themes && rm -f /data/themes/* 2>/dev/null; for t in /tmp/remote_ota_pkg/themes/*; do [ -d \"$t\" ] && rm -rf \"/data/themes/${t##*/}\" && cp -r \"$t\" /data/themes/; done 2>/dev/null || true");
                }
                /* One rename per file, the previous version kept as <target>.bak. A script that
                 * is running (init.sh) keeps reading its old copy. */
                if (ota_commit_files(pkg_files, pkg_count) != 0 ||
                    ota_install_remote_ui("/data/remote_ui.new", "/data/remote_ui", "/data/remote_ui.bak",
                                          "/data/remote_ui.static", "/proc/self/exe") != 0) {
                    ota_install_failed(f->seq);
                    return true;
                }

                system("rm -rf /tmp/remote_ota_pkg /tmp/remote_ui.ota.gz /data/remote_ui.new 2>/dev/null || true");

                rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
                rf_send_frame(&ack);

                ota_set_updating(false);
                render_screen();
                if (g_rf_fd >= 0) {
                    close(g_rf_fd);
                    g_rf_fd = -1;
                }
                read_remote_battery();
                if (!remote_on_external_power()) {
                    /* On battery a reboot switches the remote off (the SoC reset makes the PMIC
                     * cut power; only the Off key turns it back on), as Settings > Reboot already
                     * knows: start the new binary in place instead. Scripts and themes are
                     * installed already; a changed rcS.local applies at the next boot. */
                    printf("[*] RF OTA installed on battery: restarting remote_ui instead of rebooting\n");
                    fflush(stdout);
                    system("/data/remote_sync 2>/dev/null || /data/sync 2>/dev/null || sync 2>/dev/null || true");
                    char *const args[] = { "/data/remote_ui", NULL };
                    execv("/data/remote_ui", args);
                    exit(143); /* execv failed: the supervisor in init.sh starts it again */
                }
                system("touch /tmp/remote_stop 2>/dev/null || true; "
                       "if [ -x /data/safe_reboot.sh ]; then (/data/safe_reboot.sh >/dev/null 2>&1 &); "
                       "else killall -9 init.sh remote_watchdog.sh 2>/dev/null || true; "
                       "sleep 1; "
                       "mount -o remount,ro /cache 2>/dev/null || true; "
                       "mount -o remount,ro /mnt/data 2>/dev/null || true; "
                       "mount -o remount,ro / 2>/dev/null || true; "
                       "/data/remote_sync 2>/dev/null || sync 2>/dev/null || true; "
                       "sleep 1; "
                       "(/sbin/reboot -f 2>/dev/null || reboot -f 2>/dev/null || (sleep 1 && echo b > /proc/sysrq-trigger)) & fi");
                exit(0);
            } else {
                printf("[-] OTA ELF verification failed! Corrupted transfer.\n");
                system("rm -rf /tmp/remote_ota_pkg /data/remote_ui.new /tmp/remote_ui.ota.gz 2>/dev/null || true");
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x05);
                rf_send_frame(&ack);
                ota_set_updating(false);
                g_screen_dirty = true;
            }
            return true;
        }

        default:
            return false;
    }
}

#define ICON_RX_TMP "/tmp/custom_icon_rx.tmp"

static void icon_rx_drop(void) {
    if (g_icon_rx_file) {
        fclose(g_icon_rx_file);
        g_icon_rx_file = NULL;
    }
    unlink(ICON_RX_TMP);
    g_icon_rx_id[0] = '\0';
    g_icon_rx_bytes = 0;
    g_icon_rx_chunks = 0;
}

/* Copy src to dst through a temporary file in dst's directory and rename(): no shell, and
 * dst is either the old file or the complete new one. */
static int icon_install(const char *src, const char *dst) {
    char tmp[160];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", dst) >= (int)sizeof(tmp)) return -1;
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        close(in);
        return -1;
    }
    char buf[1024];
    ssize_t r;
    int rc = 0;
    while (rc == 0 && (r = read(in, buf, sizeof(buf))) != 0) {
        if (r < 0) {
            if (errno == EINTR) continue;
            rc = -1;
            break;
        }
        for (ssize_t off = 0; off < r;) {
            ssize_t w = write(out, buf + off, (size_t)(r - off));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) {
                rc = -1;
                break;
            }
            off += w;
        }
    }
    if (rc == 0 && fsync(out) != 0) rc = -1;
    if (close(out) != 0) rc = -1;
    close(in);
    if (rc == 0 && rename(tmp, dst) != 0) rc = -1;
    if (rc != 0) unlink(tmp);
    return rc;
}

bool handle_icon_frame(const rf_frame_t *f) {
    switch (f->msg_type) {
        case RF_MSG_ICON_START: {
            /* The id ends at a zero byte inside payload[5..24] and must pass rf_icon_id_valid():
             * it becomes part of file names below. Anything else ends the transfer. */
            const uint8_t *id_raw = &f->payload[5];
            const uint8_t *id_end = memchr(id_raw, 0, sizeof(f->payload) - 5);
            char id[RF_ICON_ID_MAX + 1] = {0};
            if (id_end && (size_t)(id_end - id_raw) <= RF_ICON_ID_MAX) memcpy(id, id_raw, (size_t)(id_end - id_raw));
            if (!id_end || !rf_icon_id_valid(id)) {
                printf("[-] Remote RF ICON_START: icon id refused (only A-Z a-z 0-9 _ -, 1..%d characters)\n",
                       RF_ICON_ID_MAX);
                icon_rx_drop();
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, RF_ICON_STATUS_BAD_ID);
                rf_send_frame(&ack);
                return true;
            }
            g_icon_rx_type = f->payload[0];
            g_icon_rx_tot_bytes = (uint32_t)f->payload[1] | ((uint32_t)f->payload[2] << 8);
            uint16_t tot_c = (uint16_t)f->payload[3] | ((uint16_t)f->payload[4] << 8);
            memset(g_icon_rx_id, 0, sizeof(g_icon_rx_id));
            memcpy(g_icon_rx_id, id, strlen(id));
            g_icon_rx_bytes = 0;
            g_icon_rx_chunks = 0;

            printf("[*] Remote RF ICON_START: id='%s' type=%d, %u bytes, %u chunks\n",
                   g_icon_rx_id, g_icon_rx_type, g_icon_rx_tot_bytes, tot_c);

            char exist_path[128];
            snprintf(exist_path, sizeof(exist_path), "/data/assets/custom/%s.png", g_icon_rx_id);
            struct stat st;
            if (stat(exist_path, &st) == 0 && st.st_size > 0 && (uint32_t)st.st_size == g_icon_rx_tot_bytes) {
                printf("[*] Custom icon %s already exists on remote (%u bytes) -> skip stream\n",
                       g_icon_rx_id, (unsigned int)st.st_size);
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, RF_ICON_STATUS_ALREADY_EXISTS);
                rf_send_frame(&ack);
                return true;
            }

            if (g_icon_rx_file) {
                fclose(g_icon_rx_file);
                g_icon_rx_file = NULL;
            }
            g_icon_rx_file = fopen(ICON_RX_TMP, "wb");
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, g_icon_rx_file ? RF_ICON_STATUS_OK : 0x03);
            rf_send_frame(&ack);
            return true;
        }

        case RF_MSG_ICON_CHUNK: {
            if (!g_icon_rx_file) return true;
            uint16_t c_idx = (uint16_t)f->payload[0] | ((uint16_t)f->payload[1] << 8);
            uint8_t d_len = f->payload[2];
            if (d_len > 22) d_len = 22;

            /* Written at its offset: a chunk the Hub sends again after a lost ACK replaces itself
             * (appended, it made the file 22 bytes longer and the CRC check at ICON_END failed) */
            uint32_t c_off = (uint32_t)c_idx * 22;
            if (c_off + d_len > RF_ICON_MAX_BYTES || (g_icon_rx_tot_bytes && c_off + d_len > g_icon_rx_tot_bytes)) {
                printf("[-] Remote RF ICON_CHUNK: chunk %u outside the icon (%u bytes, at most %d), transfer dropped\n",
                       c_idx, g_icon_rx_tot_bytes, RF_ICON_MAX_BYTES);
                icon_rx_drop();
                return true;
            }
            if (d_len > 0) {
                if (fseek(g_icon_rx_file, (long)c_off, SEEK_SET) != 0 ||
                    fwrite(&f->payload[3], 1, d_len, g_icon_rx_file) != d_len) {
                    printf("[-] Remote RF ICON_CHUNK: write failed, transfer dropped\n");
                    icon_rx_drop();
                    return true;
                }
                if (c_off + d_len > g_icon_rx_bytes) g_icon_rx_bytes = c_off + d_len;
                g_icon_rx_chunks++;
            }

            if ((f->flags & RF_FLAG_ACK_REQ) || (c_idx % 4 == 0)) {
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
                rf_send_frame(&ack);
            }
            return true;
        }

        case RF_MSG_ICON_END: {
            if (!g_icon_rx_file) return true;
            fclose(g_icon_rx_file);
            g_icon_rx_file = NULL;

            uint16_t expected_crc = (uint16_t)f->payload[0] | ((uint16_t)f->payload[1] << 8);

            /* Verify file integrity via CRC16 */
            FILE *v = fopen(ICON_RX_TMP, "rb");
            uint8_t ack_status = 0x01;
            if (v) {
                fseek(v, 0, SEEK_END);
                long sz = ftell(v);
                fseek(v, 0, SEEK_SET);
                if (sz > 0 && sz <= RF_ICON_MAX_BYTES) {
                    uint8_t *tmp_buf = (uint8_t *)malloc((size_t)sz);
                    if (tmp_buf) {
                        if (fread(tmp_buf, 1, (size_t)sz, v) == (size_t)sz) {
                            uint16_t actual_crc = rf_crc16(tmp_buf, (size_t)sz);
                            if (actual_crc == expected_crc) {
                                ack_status = 0x00;
                            } else {
                                printf("[-] Icon CRC mismatch: expected 0x%04X, got 0x%04X\n",
                                       expected_crc, actual_crc);
                            }
                        }
                        free(tmp_buf);
                    }
                }
                fclose(v);
            }

            const char *t_prefix = (g_icon_rx_type == 1) ? "device" : (g_icon_rx_type == 2 ? "button" : "activity");
            char dst_path[128], plain_path[128];
            snprintf(dst_path, sizeof(dst_path), "/data/assets/custom/%s_%s.png", t_prefix, g_icon_rx_id);
            snprintf(plain_path, sizeof(plain_path), "/data/assets/custom/%s.png", g_icon_rx_id);
            if (ack_status == 0x00) {
                mkdir("/data/assets", 0755);
                mkdir("/data/assets/custom", 0755);
                if (icon_install(ICON_RX_TMP, dst_path) != 0 || icon_install(ICON_RX_TMP, plain_path) != 0) {
                    printf("[-] Custom icon %s could not be saved: %s\n", g_icon_rx_id, strerror(errno));
                    ack_status = 0x03;
                }
            }
            unlink(ICON_RX_TMP);

            if (ack_status == 0x00) {
                fb_invalidate_png_cache(g_icon_rx_id);

                /* An icon also belongs to the activities whose custom icon number it is, but only
                 * when the id is a number: atoi() of a name is 0, the icon number of activities
                 * without a custom icon. */
                uint16_t icon_num = 0;
                if (strspn(g_icon_rx_id, "0123456789") == strlen(g_icon_rx_id)) icon_num = (uint16_t)atoi(g_icon_rx_id);
                for (int i = 0; i < g_activity_count; i++) {
                    if (strcmp(g_activities[i].id, g_icon_rx_id) == 0 ||
                        (icon_num != 0 && i < g_rf_activity_count && g_rf_activities[i].icon_id == icon_num)) {
                        copy_str(g_activities[i].icon_path, sizeof(g_activities[i].icon_path), plain_path);
                    }
                }
                g_screen_dirty = true;
                printf("[+] Custom Icon saved to %s and active screen dirtied!\n", dst_path);
            }

            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, ack_status);
            rf_send_frame(&ack);
            return true;
        }

        default:
            return false;
    }
}

void ota_check_timeout(void) {
    /* A frame handler holds the lock: frames are arriving, so this is no timeout. The main loop
     * never waits here (an install holds the lock for seconds). */
    if (pthread_mutex_trylock(&g_ota_lock) != 0) return;
    /* Again under the lock, with the time read now: an OTA_START handled since the main loop
     * read its clock is a new transfer, and its file must not be closed under it */
    if (g_is_ota_updating && ms_since(get_monotonic_ms(), g_ota_last_packet_ms) >= 60000) {
        printf("[!] OTA update timed out (60s without packets). UI unlocked (progress saved for resume).\n");
        ota_set_updating(false);
        if (g_ota_file) {
            fflush(g_ota_file);
            fclose(g_ota_file);
            g_ota_file = NULL;
        }
        g_screen_dirty = true;
    }
    pthread_mutex_unlock(&g_ota_lock);
}
