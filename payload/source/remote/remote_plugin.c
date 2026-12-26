#include "remote_plugin.h"
#include "remote_plugin_app.h"
#include "remote_plugin_pkg.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "remote_rf_ota.h"
#include "remote_state.h"
#include "remote_theme.h"
#include "sha256.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---------------------------------------------------------------- versions and features */

static int s_kernel6 = -1; /* the running kernel has the 64-bit time calls (Linux 6.18) */

static bool kernel6(void) {
    if (s_kernel6 < 0) {
        struct utsname un;
        s_kernel6 = (uname(&un) == 0 && rf_kernel_has_time64(un.release)) ? 1 : 0;
    }
    return s_kernel6 == 1;
}

uint8_t remote_plugin_api_version(void) { return kernel6() ? RF_REMOTE_PLUGIN_API : 0; }
uint8_t remote_theme_api_version(void) { return kernel6() ? RF_REMOTE_THEME_API : 0; }

/* What theme.json can ask for that this firmware draws (remote_theme.c theme_load). A theme that
 * lists a feature a remote lacks is refused at install, instead of being drawn wrong. */
int remote_theme_need_ok(const char *feature) {
    static const char *const known[] = {
        "rows.flat", "rows.glass", "navigation.footer", "footer.help", "footer.opacity",
        "layout.grid", "layout.carousel", "layout.list", "grid.textured", "grid.labels",
        "grid.wide_icons", "grid.active_overlay", "keypad.telephone", "fonts.large",
        "fonts.display", "fonts.progress", "large_text", "wallpaper", "glass_controls",
        "icon_light", "line_art", "assets", NULL
    };
    for (int i = 0; feature && known[i]; i++) {
        if (strcmp(feature, known[i]) == 0) return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- file helpers */

#define REMOVE_DEPTH_MAX 32 /* folders held open at once; deeper, remove_flat() takes over */

/* Empties the folder dfd with two descriptors whatever its depth: the entries of each subfolder
 * that is not empty move up into dfd (renameat), and dfd is read again until nothing is left */
static int remove_flat(int dfd) {
    unsigned long seq = 0;
    for (;;) {
        int dup_fd = dup(dfd);
        DIR *d = dup_fd >= 0 ? fdopendir(dup_fd) : NULL;
        if (!d) {
            if (dup_fd >= 0) close(dup_fd);
            return -1;
        }
        rewinddir(d);
        bool any = false, progress = false;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            any = true;
            struct stat st;
            if (fstatat(dfd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
            if (!S_ISDIR(st.st_mode) || unlinkat(dfd, e->d_name, AT_REMOVEDIR) == 0) {
                if (S_ISDIR(st.st_mode) || unlinkat(dfd, e->d_name, 0) == 0) progress = true;
                continue;
            }
            int cfd = openat(dfd, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            DIR *c = cfd >= 0 ? fdopendir(cfd) : NULL;
            if (!c) {
                if (cfd >= 0) close(cfd);
                continue;
            }
            struct dirent *g;
            while ((g = readdir(c)) != NULL) {
                if (strcmp(g->d_name, ".") == 0 || strcmp(g->d_name, "..") == 0) continue;
                char up[32];
                for (int t = 0; t < 1000; t++) { /* a free name in dfd */
                    snprintf(up, sizeof(up), ".rm%lu", seq++);
                    struct stat ust;
                    if (fstatat(dfd, up, &ust, AT_SYMLINK_NOFOLLOW) != 0) break;
                }
                if (renameat(cfd, g->d_name, dfd, up) == 0) progress = true;
            }
            closedir(c);
        }
        closedir(d);
        if (!any) return 0;
        if (!progress) return -1;
    }
}

/* Removes name (in the folder at) and all under it, relative to each folder's descriptor: no
 * path length limit (an app's data can nest deeper than PATH_MAX), never following a link, and
 * at most REMOVE_DEPTH_MAX folders open (an app can nest deeper than the descriptor limit) */
static int remove_at(int at, const char *name, int depth) {
    struct stat st;
    if (fstatat(at, name, &st, AT_SYMLINK_NOFOLLOW) != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) return unlinkat(at, name, 0);
    int fd = openat(at, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    int rc = 0;
    if (depth >= REMOVE_DEPTH_MAX) {
        rc = remove_flat(fd);
        close(fd);
    } else {
        DIR *d = fdopendir(fd);
        if (!d) {
            close(fd);
            return -1;
        }
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            if (remove_at(dirfd(d), e->d_name, depth + 1) != 0) rc = -1;
        }
        closedir(d);
    }
    if (unlinkat(at, name, AT_REMOVEDIR) != 0) rc = -1;
    return rc;
}

int rplugin_remove_tree(const char *path) {
    return remove_at(AT_FDCWD, path, 0);
}

static int copy_file(const char *src, const char *dst, mode_t mode) {
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (out < 0) { close(in); return -1; }
    char buf[4096];
    ssize_t n;
    int rc = 0;
    while ((n = read(in, buf, sizeof(buf))) > 0) {
        char *p = buf;
        while (n > 0) {
            ssize_t w = write(out, p, (size_t)n);
            if (w <= 0) { rc = -1; break; }
            p += w;
            n -= w;
        }
        if (rc) break;
    }
    if (n < 0) rc = -1;
    /* exactly the mode asked for, whatever the umask and the source had */
    if (rc == 0 && fchmod(out, mode) != 0) rc = -1;
    if (rc == 0 && fsync(out) != 0) rc = -1;
    close(in);
    if (close(out) != 0) rc = -1;
    if (rc) unlink(dst);
    return rc;
}

int rplugin_copy_tree(const char *src, const char *dst) {
    if (mkdir(dst, 0755) != 0 && errno != EEXIST) return -1;
    DIR *d = opendir(src);
    if (!d) return -1;
    struct dirent *e;
    int rc = 0;
    while (rc == 0 && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char s[320], t[320];
        if (snprintf(s, sizeof(s), "%s/%s", src, e->d_name) >= (int)sizeof(s) ||
            snprintf(t, sizeof(t), "%s/%s", dst, e->d_name) >= (int)sizeof(t)) { rc = -1; break; }
        struct stat st;
        if (lstat(s, &st) != 0) { rc = -1; break; }
        if (S_ISDIR(st.st_mode)) rc = rplugin_copy_tree(s, t);
        else if (S_ISREG(st.st_mode)) rc = copy_file(s, t, (st.st_mode & 0111) ? 0755 : 0644);
        else rc = -1; /* the checks let only files and folders through */
    }
    closedir(d);
    return rc;
}

static uint64_t free_bytes(const char *path) {
    struct statvfs vfs;
    if (statvfs(path, &vfs) != 0) return 0;
    return (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
}

/* Runs tar with BusyBox fallbacks, as the OTA install does; no shell, the arguments are ours */
static int run_tar(const char *const args[], const char *out_path) {
    static const char *const tars[] = { "tar", "/data/busybox", "/bin/busybox", NULL };
    for (int i = 0; tars[i]; i++) {
        pid_t pid = fork();
        if (pid < 0) return -1;
        if (pid == 0) {
            int devnull = open("/dev/null", O_RDWR);
            int out = out_path ? open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600) : devnull;
            if (out >= 0) dup2(out, 1);
            if (devnull >= 0) dup2(devnull, 2);
            const char *argv[12];
            int n = 0;
            if (i > 0) argv[n++] = tars[i];
            argv[n++] = "tar";
            for (int a = 0; args[a] && n < 11; a++) argv[n++] = args[a];
            argv[n] = NULL;
            if (i == 0) execvp("tar", (char *const *)argv);
            else execv(tars[i], (char *const *)argv);
            _exit(127);
        }
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;
        if (WIFEXITED(status) && WEXITSTATUS(status) != 127) return -1; /* tar ran and failed */
    }
    return -1;
}

/* RPLUGIN_WORK_DIR, made if missing; refused when it is not remote_ui's (root's) own private
 * folder: an app could have made it, or put a link there */
static bool work_dir_ok(void) {
    struct stat st;
    if (mkdir(RPLUGIN_WORK_DIR, 0700) != 0 && errno != EEXIST) return false;
    if (lstat(RPLUGIN_WORK_DIR, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 077)) {
        printf("[!] %s is not root's private folder: plugin transfers refused\n", RPLUGIN_WORK_DIR);
        return false;
    }
    return true;
}

/* Every entry is a plain file or folder inside the package (no link, no absolute or "../"
 * name), and the listed sizes add up to at most RPKG_MAX_UNPACKED (plugin_mgr.c does the same
 * for Hub plugins) */
static int archive_safe(const char *archive, uint64_t *unpacked) {
    const char *list = RPLUGIN_LIST_PATH;
    const char *verbose[] = { "-tvzf", archive, NULL };
    *unpacked = 0;
    if (run_tar(verbose, list) != 0) { unlink(list); return 0; }
    FILE *f = fopen(list, "r");
    char line[512];
    int ok = f != NULL;
    while (ok && fgets(line, sizeof(line), f)) {
        if (line[0] != '-' && line[0] != 'd') ok = 0;
        /* BusyBox tar (the remote's) lists a hard link as a plain file, "-rw-r--r-- ... a -> b":
         * on the devices this is the only listing check that refuses one */
        if (strstr(line, " -> ")) ok = 0;
        unsigned long long sz = 0;
        if (ok && sscanf(line, "%*s %*s %llu", &sz) == 1) *unpacked += sz;
        if (*unpacked > RPKG_MAX_UNPACKED) ok = 0;
    }
    if (f) fclose(f);
    const char *names[] = { "-tzf", archive, NULL };
    if (ok && run_tar(names, list) == 0 && (f = fopen(list, "r")) != NULL) {
        while (ok && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            const char *name = line;
            while (name[0] == '.' && name[1] == '/') name += 2;
            if (name[0] == '/') ok = 0;
            for (const char *c = name; ok && *c;) {
                size_t len = strcspn(c, "/");
                if (len == 2 && c[0] == '.' && c[1] == '.') ok = 0;
                c += len;
                if (*c == '/') c++;
            }
        }
        fclose(f);
    } else {
        ok = 0;
    }
    unlink(list);
    return ok;
}

/* ---------------------------------------------------------------- install, remove, select */

bool remote_plugin_theme_installed(const char *id) {
    if (!rf_plugin_id_valid(id)) return false;
    char p[128];
    snprintf(p, sizeof(p), RPLUGIN_THEME_DIR "/%s/manifest.json", id);
    struct stat st;
    return lstat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static bool app_installed(const char *id) {
    if (!rf_plugin_id_valid(id)) return false;
    char p[128];
    snprintf(p, sizeof(p), RPLUGIN_APP_DIR "/%s/manifest.json", id);
    struct stat st;
    return lstat(p, &st) == 0 && S_ISREG(st.st_mode);
}

/* Copies the package to <base>/.<id>.new (path in new_path) */
static int stage_new(const char *dir, const char *base, const char *id, char *new_path, size_t new_sz) {
    snprintf(new_path, new_sz, "%s/.%s.new", base, id);
    mkdir(base, 0755);
    rplugin_remove_tree(new_path);
    if (rplugin_copy_tree(dir, new_path) != 0) {
        rplugin_remove_tree(new_path);
        return RF_PLUGIN_ERR_IO;
    }
    return 0;
}

/* Moves a staged <base>/.<id>.new in: the old version to <base>/.<id>.old, the new one to
 * <base>/<id>, and the old one away */
static int commit_new(const char *base, const char *id) {
    char final_path[128], new_path[128], old_path[128];
    snprintf(final_path, sizeof(final_path), "%s/%s", base, id);
    snprintf(new_path, sizeof(new_path), "%s/.%s.new", base, id);
    snprintf(old_path, sizeof(old_path), "%s/.%s.old", base, id);
    rplugin_remove_tree(old_path);
    struct stat st;
    bool had_old = lstat(final_path, &st) == 0;
    if (had_old && rename(final_path, old_path) != 0) {
        rplugin_remove_tree(new_path);
        return RF_PLUGIN_ERR_IO;
    }
    if (rename(new_path, final_path) != 0) {
        if (had_old) rename(old_path, final_path);
        rplugin_remove_tree(new_path);
        return RF_PLUGIN_ERR_IO;
    }
    rplugin_remove_tree(old_path);
    sync();
    return 0;
}

/* Moves the checked package in */
static int swap_in(const char *dir, const char *base, const char *id) {
    char new_path[128];
    int rc = stage_new(dir, base, id, new_path, sizeof(new_path));
    return rc ? rc : commit_new(base, id);
}

static bool theme_in_use(const char *id) {
    return strcmp(g_theme.name, id) == 0 || strcmp(g_theme_manual, id) == 0 ||
           strcmp(g_theme_day, id) == 0 || strcmp(g_theme_night, id) == 0;
}

int remote_plugin_install_dir(const char *dir, char *err, size_t err_sz) {
    rpkg_manifest_t m;
    int rc = rpkg_read_manifest(dir, &m, err, err_sz);
    if (rc) return rc;
    uint64_t total = 0;
    rc = rpkg_check_tree(dir, &m, &total, err, err_sz);
    if (rc) return rc;
    if (free_bytes("/data") < total + RPLUGIN_DATA_RESERVE) {
        snprintf(err, err_sz, "needs %llu KB and %u KB kept free on /data",
                 (unsigned long long)(total / 1024), RPLUGIN_DATA_RESERVE / 1024);
        return RF_PLUGIN_ERR_SPACE;
    }
    if (m.type == RF_PLUGIN_TYPE_THEME) {
        if (!remote_theme_api_version()) return RF_PLUGIN_ERR_TYPE;
        char missing[128];
        if (rpkg_theme_needs(dir, remote_theme_need_ok, missing, sizeof(missing)) > 0) {
            snprintf(err, err_sz, "needs %s", missing);
            return RF_PLUGIN_ERR_NEEDS;
        }
        char final_path[128];
        snprintf(final_path, sizeof(final_path), RPLUGIN_THEME_DIR "/%s", m.id);
        struct stat st;
        if (lstat(final_path, &st) == 0 && !remote_plugin_theme_installed(m.id) && !rpkg_theme_bundled_id(m.id)) {
            snprintf(err, err_sz, "%s is a built-in theme", m.id);
            return RF_PLUGIN_ERR_RESERVED; /* a folder without manifest.json: the firmware's own */
        }
        rc = swap_in(dir, RPLUGIN_THEME_DIR, m.id);
        if (rc) return rc;
        char removed[128];
        snprintf(removed, sizeof(removed), RPLUGIN_THEME_DIR "/.%s.removed", m.id);
        unlink(removed); /* installed again: firmware updates may bring it back */
        printf("[+] Remote plugin: theme %s %s installed (%llu KB)\n", m.id, m.version, (unsigned long long)(total / 1024));
        if (theme_in_use(m.id)) theme_reload(m.id);
        g_screen_dirty = true;
        return 0;
    }
    /* an app: checked where it will run, as /data/plugins/.<id>.new. The unpack folder is in
     * root's private /tmp/.rplugin, which the app's own uid cannot enter. */
    if (remote_plugin_app_running(m.id)) {
        snprintf(err, err_sz, "%s is running", m.id);
        return RF_PLUGIN_ERR_BUSY;
    }
    char staged[128];
    bool was_installed = app_installed(m.id);
    rc = stage_new(dir, RPLUGIN_APP_DIR, m.id, staged, sizeof(staged));
    if (rc) return rc;
    rc = remote_plugin_app_install_check(staged, &m, err, err_sz);
    if (!rc) {
        rc = commit_new(RPLUGIN_APP_DIR, m.id);
        /* checked but not installed: a new id gives back the uid its check took */
        if (rc && !was_installed) remote_plugin_app_forget(m.id);
    }
    if (rc) {
        rplugin_remove_tree(staged);
        return rc;
    }
    char data_dir[128];
    mkdir(RPLUGIN_DATA_DIR, 0755);
    snprintf(data_dir, sizeof(data_dir), RPLUGIN_DATA_DIR "/%s", m.id);
    mkdir(data_dir, 0700);
    remote_plugin_app_prepare_data(data_dir);
    printf("[+] Remote plugin: app %s %s installed (%llu KB)\n", m.id, m.version, (unsigned long long)(total / 1024));
    g_screen_dirty = true;
    return 0;
}

int remote_plugin_remove(const char *id) {
    if (!rf_plugin_id_valid(id)) return RF_PLUGIN_ERR_BAD_ID;
    char path[128];
    if (remote_plugin_theme_installed(id) || rpkg_theme_bundled_id(id)) {
        snprintf(path, sizeof(path), RPLUGIN_THEME_DIR "/%s", id);
        struct stat tst;
        if (lstat(path, &tst) != 0) return RF_PLUGIN_ERR_NOT_FOUND;
        bool changed = false;
        if (strcmp(g_theme_day, id) == 0) { snprintf(g_theme_day, sizeof(g_theme_day), "classic"); changed = true; }
        if (strcmp(g_theme_night, id) == 0) { snprintf(g_theme_night, sizeof(g_theme_night), "classic"); changed = true; }
        if (strcmp(g_theme_manual, id) == 0 || strcmp(g_theme.name, id) == 0) {
            apply_theme("classic");
            changed = true;
        }
        if (changed) save_settings_conf();
        if (rplugin_remove_tree(path) != 0) return RF_PLUGIN_ERR_IO;
        /* a firmware update (RF or deploy_remote.py) brings back no theme the user removed */
        char removed[128];
        snprintf(removed, sizeof(removed), RPLUGIN_THEME_DIR "/.%s.removed", id);
        int fd = open(removed, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
        if (fd >= 0) close(fd);
        sync();
        printf("[*] Remote plugin: theme %s removed\n", id);
        g_screen_dirty = true;
        return 0;
    }
    char data_dir[128];
    snprintf(data_dir, sizeof(data_dir), RPLUGIN_DATA_DIR "/%s", id);
    struct stat dst;
    /* also when only the data folder is left (a removal that could not delete it, or a power cut
     * in between): this removal deletes it */
    if (app_installed(id) || lstat(data_dir, &dst) == 0) {
        remote_plugin_app_stop_id(id);
        /* every process of the app's uid ends first: one still writing would keep its data
         * folder alive, and the next app with that uid would read it */
        if (!remote_plugin_app_kill(id)) return RF_PLUGIN_ERR_BUSY;
        snprintf(path, sizeof(path), RPLUGIN_APP_DIR "/%s", id);
        if (rplugin_remove_tree(path) != 0) return RF_PLUGIN_ERR_IO;
        snprintf(path, sizeof(path), "/tmp/rplugin-%s.log", id);
        unlink(path);
        rplugin_remove_tree(data_dir);
        /* the uid is free again only once its data is gone; until then no other app gets it, and
         * the removal is not done: the Hub keeps its record and it can be tried again */
        if (lstat(data_dir, &dst) == 0) {
            printf("[-] Remote plugin: %s still there, uid of %s kept\n", data_dir, id);
            sync();
            return RF_PLUGIN_ERR_IO;
        }
        remote_plugin_app_forget(id);
        sync();
        printf("[*] Remote plugin: app %s removed\n", id);
        g_screen_dirty = true;
        return 0;
    }
    char theme_dir[128];
    snprintf(theme_dir, sizeof(theme_dir), RPLUGIN_THEME_DIR "/%s", id);
    struct stat st;
    if (lstat(theme_dir, &st) == 0 || strcmp(id, "classic") == 0) return RF_PLUGIN_ERR_RESERVED;
    return RF_PLUGIN_ERR_NOT_FOUND;
}

int remote_plugin_set_theme(const char *id, int slot) {
    if (!id || strlen(id) >= sizeof(g_theme_day) || strchr(id, '/')) return RF_PLUGIN_ERR_BAD_ID;
    if (!theme_available(id)) return RF_PLUGIN_ERR_NOT_FOUND;
    if (slot == RF_THEME_SLOT_DAY) snprintf(g_theme_day, sizeof(g_theme_day), "%s", id);
    else if (slot == RF_THEME_SLOT_NIGHT) snprintf(g_theme_night, sizeof(g_theme_night), "%s", id);
    else {
        g_theme_auto = false;
        apply_theme(id);
    }
    theme_schedule_tick(time(NULL));
    save_settings_conf();
    g_screen_dirty = true;
    printf("[*] Remote plugin: theme %s set (%s)\n", id,
           slot == RF_THEME_SLOT_DAY ? "day" : slot == RF_THEME_SLOT_NIGHT ? "night" : "now");
    return 0;
}

/* ---------------------------------------------------------------- blob receiver */

#define BLOB_MAX_CHUNKS ((RF_PLUGIN_MAX_BYTES + RF_BLOB_CHUNK_BYTES - 1) / RF_BLOB_CHUNK_BYTES)
static uint8_t s_bitmap[(BLOB_MAX_CHUNKS + 7) / 8];
static struct {
    bool open;          /* between an accepted BLOB_START and its END (or the idle drop) */
    bool resumable;     /* the bitmap and file belong to size/crc below */
    uint8_t kind, fmt;
    uint32_t size, crc;
    uint16_t chunk_bytes; /* 0 until the first data frame */
    uint32_t chunks;
    uint32_t contig;    /* every chunk below it is in */
    uint32_t received;
    uint64_t last_ms;
    FILE *file;
    uint32_t pos; /* of file, UINT32_MAX when unknown */
} s_blob;

/* The answer to the last BLOB_END, for a repeated one (its ACK was lost while installing) */
static uint8_t s_end_status = RF_BLOB_BAD_DIGEST, s_end_detail;

bool remote_plugin_blob_active(void) { return s_blob.open; }

static void blob_close(bool keep_for_resume) {
    if (s_blob.file) fclose(s_blob.file);
    s_blob.file = NULL;
    if (s_blob.open && !g_is_ota_updating) remote_rf_set_power_mode(RF_PM_ACTIVE);
    s_blob.open = false;
    if (!keep_for_resume) {
        s_blob.resumable = false;
        unlink(RPLUGIN_BLOB_PATH);
    }
}

static bool chunk_have(uint32_t i) { return i < BLOB_MAX_CHUNKS && (s_bitmap[i / 8] & (1u << (i % 8))); }
static void chunk_mark(uint32_t i) { if (i < BLOB_MAX_CHUNKS) s_bitmap[i / 8] |= (uint8_t)(1u << (i % 8)); }

static uint32_t blob_contig(void) {
    while (s_blob.contig < s_blob.chunks && chunk_have(s_blob.contig)) s_blob.contig++;
    return s_blob.contig;
}

/* The first data frame settles the chunk size; data of the other kind starts the blob over */
static bool blob_chunk_size(uint16_t bytes) {
    if (s_blob.chunk_bytes == bytes) return true;
    if (s_blob.chunk_bytes != 0) {
        printf("[*] Remote plugin blob: %u-byte chunks after %u-byte ones, starting over\n", bytes, s_blob.chunk_bytes);
        memset(s_bitmap, 0, sizeof(s_bitmap));
        s_blob.received = 0;
    }
    s_blob.chunk_bytes = bytes;
    s_blob.chunks = (s_blob.size + bytes - 1) / bytes;
    s_blob.contig = 0;
    return s_blob.chunks <= BLOB_MAX_CHUNKS;
}

static void send_ack(uint8_t seq, uint8_t status, uint8_t detail, bool with_contig) {
    rf_frame_t ack;
    rf_build_ack(&ack, g_remote_slot, seq, status);
    if (with_contig) {
        uint32_t c = blob_contig();
        rf_put_contig(ack.payload, c);
        ack.payload[4] = RF_OTA_WINDOWED;
    } else {
        ack.payload[2] = detail;
    }
    rf_send_frame(&ack);
}

static bool blob_write(uint32_t idx, const uint8_t *data, uint32_t len) {
    uint32_t off = idx * s_blob.chunk_bytes;
    if (off >= s_blob.size) return false;
    if (len > s_blob.size - off) len = s_blob.size - off;
    /* a seek flushes: one for every chunk costs a write to flash for every 26 bytes */
    if (!s_blob.file || (off != s_blob.pos && fseek(s_blob.file, (long)off, SEEK_SET) != 0) ||
        fwrite(data, 1, len, s_blob.file) != len) {
        s_blob.pos = UINT32_MAX;
        return false;
    }
    s_blob.pos = off + len;
    if (!chunk_have(idx)) {
        chunk_mark(idx);
        s_blob.received += len;
    }
    s_blob.last_ms = get_monotonic_ms();
    g_last_activity_time = time(NULL); /* a transfer keeps the remote awake */
    return true;
}

bool remote_plugin_blob_data(const uint8_t *pkt) {
    if (!s_blob.open) return false;
    if (!blob_chunk_size(RF_OTA_DATA_BYTES)) return true;
    /* 12-bit index completed from the chunk expected next, as handle_ota_data_frame() */
    uint32_t idx12 = (uint32_t)(pkt[4] & 0x0F) | ((uint32_t)pkt[5] << 4);
    uint32_t expect = blob_contig();
    uint32_t idx = (expect & ~0xFFFu) | idx12;
    if (idx + 2048 < expect) idx += 0x1000;
    else if (idx > expect + 2048 && idx >= 0x1000) idx -= 0x1000;
    if (idx < s_blob.chunks) blob_write(idx, &pkt[6], RF_OTA_DATA_BYTES);
    if (pkt[4] & RF_OTA_HDR_ACK) send_ack(pkt[4] & 0x0F, 0x00, 0, true);
    return true;
}

/* as in remote_blob.c: remote_plugin_tick() must not see a blob that is open but has no last_ms yet */
static pthread_mutex_t s_start_lock = PTHREAD_MUTEX_INITIALIZER;

static uint8_t blob_start(const rf_frame_t *f) {
    uint8_t kind = f->payload[0], fmt = f->payload[1];
    uint32_t size = (uint32_t)f->payload[2] | (uint32_t)f->payload[3] << 8 | (uint32_t)f->payload[4] << 16 |
                    (uint32_t)f->payload[5] << 24;
    uint32_t crc = (uint32_t)f->payload[6] | (uint32_t)f->payload[7] << 8 | (uint32_t)f->payload[8] << 16 |
                   (uint32_t)f->payload[9] << 24;
    if (kind != RF_BLOB_KIND_PLUGIN || fmt != RF_BLOB_FMT_TGZ || !remote_theme_api_version()) return RF_BLOB_BAD_KIND;
    if (g_is_ota_updating) return RF_BLOB_BUSY;
    if (size == 0 || size > RF_PLUGIN_MAX_BYTES) return RF_BLOB_TOO_LARGE;
    if (!work_dir_ok()) return RF_BLOB_NO_SPACE;
    bool same = s_blob.resumable && s_blob.size == size && s_blob.crc == crc && s_blob.kind == kind;
    if (!same) {
        blob_close(false);
        if (free_bytes("/tmp") < (uint64_t)size + RPKG_MAX_UNPACKED + RPLUGIN_TMP_RESERVE) return RF_BLOB_NO_SPACE;
        memset(s_bitmap, 0, sizeof(s_bitmap));
        memset(&s_blob, 0, sizeof(s_blob));
        s_blob.kind = kind;
        s_blob.fmt = fmt;
        s_blob.size = size;
        s_blob.crc = crc;
        s_blob.file = fopen(RPLUGIN_BLOB_PATH, "w+b");
    } else if (!s_blob.file) {
        s_blob.file = fopen(RPLUGIN_BLOB_PATH, "r+b");
        if (!s_blob.file) {
            memset(s_bitmap, 0, sizeof(s_bitmap));
            s_blob.received = 0;
            s_blob.chunk_bytes = 0;
            // cppcheck-suppress incompatibleFileOpen ; the r+b open above failed, so the file is open once
            s_blob.file = fopen(RPLUGIN_BLOB_PATH, "w+b");
        }
    }
    if (!s_blob.file) return RF_BLOB_NO_SPACE;
    s_blob.pos = UINT32_MAX; /* a file kept open from before is anywhere */
    s_blob.open = true;
    s_blob.resumable = true;
    s_blob.contig = 0;
    s_blob.last_ms = get_monotonic_ms();
    remote_rf_set_power_mode(RF_PM_TRANSFER); /* the radio fetches the Hub's queued frames by itself */
    printf("[*] Remote plugin blob: %u bytes, CRC32 %08X%s\n", size, crc, same ? ", resuming" : "");
    return RF_BLOB_OK;
}

static bool blob_digest_ok(const uint8_t *want20) {
    FILE *f = s_blob.file;
    if (f) {
        fflush(f);
        rewind(f);
    } else {
        f = fopen(RPLUGIN_BLOB_PATH, "rb");
    }
    if (!f) return false;
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    uint8_t buf[4096];
    size_t n, total = 0;
    uint32_t crc = 0xFFFFFFFFu;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        sha256_update(&ctx, buf, n);
        for (size_t i = 0; i < n; i++) {
            crc ^= buf[i];
            for (int j = 0; j < 8; j++) crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0u);
        }
        total += n;
    }
    if (f != s_blob.file) fclose(f);
    else s_blob.pos = UINT32_MAX; /* read to its end: the next write seeks */
    uint8_t digest[32];
    sha256_final(digest, &ctx);
    return total == s_blob.size && ~crc == s_blob.crc && memcmp(digest, want20, 20) == 0;
}

/* Unpacks and installs the received package; 0 or an RF_PLUGIN_ERR_* */
/* Checks, unpacks and installs a package archive in RPLUGIN_WORK_DIR, then deletes it */
static int install_archive(const char *archive, char *err, size_t err_sz) {
    uint64_t unpacked = 0;
    if (!archive_safe(archive, &unpacked)) {
        unlink(archive);
        snprintf(err, err_sz, "archive refused");
        return RF_PLUGIN_ERR_ARCHIVE;
    }
    rplugin_remove_tree(RPLUGIN_UNPACK_DIR);
    if (mkdir(RPLUGIN_UNPACK_DIR, 0700) != 0) return RF_PLUGIN_ERR_IO;
    const char *args[] = { "-xzf", archive, "-C", RPLUGIN_UNPACK_DIR, NULL };
    int rc = run_tar(args, NULL) == 0 ? 0 : RF_PLUGIN_ERR_ARCHIVE;
    unlink(archive); /* RAM back before the copy to /data */
    if (!rc) rc = remote_plugin_install_dir(RPLUGIN_UNPACK_DIR, err, err_sz);
    rplugin_remove_tree(RPLUGIN_UNPACK_DIR);
    return rc;
}

static int blob_install(char *err, size_t err_sz) { return install_archive(RPLUGIN_BLOB_PATH, err, err_sz); }

/* ---------------------------------------------------------------- over USB (tools/remote_plugin.py) */

/* A developer's request over SSH, as root: a trigger file in /tmp that root made, holding one
 * line (a package in RPLUGIN_WORK_DIR, or a plugin id). The result goes to RPLUGIN_RESULT_PATH.
 * Apps run under other uids and can write /tmp, so any other file is removed and ignored. */
static bool local_trigger(const char *path, char *arg, size_t arg_sz) {
    struct stat st;
    if (lstat(path, &st) != 0) return false;
    bool ok = S_ISREG(st.st_mode) && st.st_uid == geteuid() && st.st_size < (off_t)arg_sz;
    arg[0] = '\0';
    FILE *f = ok ? fopen(path, "r") : NULL;
    if (f) {
        if (!fgets(arg, (int)arg_sz, f)) arg[0] = '\0';
        fclose(f);
    }
    unlink(path);
    if (!ok) printf("[!] %s not made by root: ignored\n", path);
    arg[strcspn(arg, "\r\n")] = '\0';
    return ok;
}

static void local_result(int rc, const char *err) {
    FILE *f = fopen(RPLUGIN_RESULT_PATH ".tmp", "w");
    if (!f) return;
    if (rc == 0) fprintf(f, "ok\n");
    else fprintf(f, "error %d %s: %s\n", rc, rpkg_err_text(rc), err ? err : "");
    fclose(f);
    rename(RPLUGIN_RESULT_PATH ".tmp", RPLUGIN_RESULT_PATH);
}

void remote_plugin_local_triggers(void) {
    char arg[160], err[160] = "";
    if (local_trigger(RPLUGIN_TRIGGER_DIR "/trigger_plugin_install", arg, sizeof(arg))) {
        int rc;
        char real[PATH_MAX];
        /* only a package root put in its own folder */
        if (!work_dir_ok() || !realpath(arg, real) || strncmp(real, RPLUGIN_WORK_DIR "/", sizeof(RPLUGIN_WORK_DIR)) != 0) {
            snprintf(err, sizeof(err), "the package must be in %s", RPLUGIN_WORK_DIR);
            rc = RF_PLUGIN_ERR_IO;
        } else if (s_blob.open) {
            snprintf(err, sizeof(err), "a transfer from the Hub runs");
            rc = RF_PLUGIN_ERR_BUSY;
        } else {
            rc = install_archive(real, err, sizeof(err));
        }
        printf("[*] Remote plugin over USB: install %s: %s %s\n", arg, rc ? rpkg_err_text(rc) : "ok", err);
        if (work_dir_ok()) local_result(rc, err);
    }
    if (local_trigger(RPLUGIN_TRIGGER_DIR "/trigger_plugin_remove", arg, sizeof(arg)))
        local_result(remote_plugin_remove(arg), NULL);
    if (local_trigger(RPLUGIN_TRIGGER_DIR "/trigger_plugin_run", arg, sizeof(arg)))
        local_result(remote_plugin_app_launch(arg, RF_PLUGIN_ENTRY_APPS, NULL, false), NULL);
    if (local_trigger(RPLUGIN_TRIGGER_DIR "/trigger_plugin_stop", arg, sizeof(arg)))
        local_result(remote_plugin_app_stop_id(arg[0] ? arg : NULL), NULL);
}

/* ---------------------------------------------------------------- plugin list */

typedef struct {
    char id[RF_PLUGIN_ID_MAX + 1];
    uint8_t type, flags, ver[3];
} plugin_entry_t;

static int list_dir(const char *base, uint8_t type, plugin_entry_t *out, int n, int max) {
    DIR *d = opendir(base);
    struct dirent *e;
    while (d && n < max && (e = readdir(d)) != NULL) {
        if (!rf_plugin_id_valid(e->d_name)) continue;
        char dir[128];
        snprintf(dir, sizeof(dir), "%s/%.*s", base, RF_PLUGIN_ID_MAX, e->d_name);
        rpkg_manifest_t m;
        char err[64];
        if (rpkg_read_manifest(dir, &m, err, sizeof(err)) != 0 || strcmp(m.id, e->d_name) != 0) continue;
        plugin_entry_t *p = &out[n++];
        snprintf(p->id, sizeof(p->id), "%s", m.id);
        p->type = type;
        memcpy(p->ver, m.ver, 3);
        p->flags = 0;
        if (type == RF_PLUGIN_TYPE_THEME) {
            if (strcmp(g_theme.name, m.id) == 0) p->flags |= RF_PLUGIN_FLAG_ACTIVE;
            if (strcmp(g_theme_day, m.id) == 0) p->flags |= RF_PLUGIN_FLAG_DAY;
            if (strcmp(g_theme_night, m.id) == 0) p->flags |= RF_PLUGIN_FLAG_NIGHT;
        } else if (remote_plugin_app_running(m.id)) {
            p->flags |= RF_PLUGIN_FLAG_ACTIVE;
        }
    }
    if (d) closedir(d);
    return n;
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint32_t kb_clamp(uint64_t bytes) {
    uint64_t kb = bytes / 1024u;
    return kb > 0xFFFFFFFEu ? 0xFFFFFFFEu : (uint32_t)kb;
}

static void send_list(void) {
    enum { MAX = 64 };
    static plugin_entry_t entries[MAX];
    int n = list_dir(RPLUGIN_THEME_DIR, RF_PLUGIN_TYPE_THEME, entries, 0, MAX);
    n = list_dir(RPLUGIN_APP_DIR, RF_PLUGIN_TYPE_APP, entries, n, MAX);
    for (int i = 0; i < n; i++) {
        uint8_t p[25] = { 0 };
        p[0] = RF_PLUGIN_OP_ENTRY;
        p[1] = (uint8_t)i;
        p[2] = (uint8_t)n;
        p[3] = (uint8_t)(entries[i].type | entries[i].flags);
        memcpy(&p[4], entries[i].ver, 3);
        memcpy(&p[7], entries[i].id, strlen(entries[i].id));
        rf_frame_t f;
        rf_build_frame(&f, g_remote_slot, RF_MSG_PLUGIN_CTRL, ++g_tx_seq, 0, p, sizeof(p));
        rf_send_frame(&f);
        usleep(8000);
    }
    uint8_t end[25] = { RF_PLUGIN_OP_LIST_END, 0, (uint8_t)n };
    /* the room for plugins, so the Hub can show it and warn before it sends a package */
    put_le32(&end[3], kb_clamp(free_bytes("/data")));
    put_le32(&end[7], RPLUGIN_DATA_RESERVE / 1024u);
    put_le32(&end[11], kb_clamp(free_bytes("/tmp")));
    put_le32(&end[15], (RPKG_MAX_UNPACKED + RPLUGIN_TMP_RESERVE) / 1024u);
    rf_frame_t f;
    rf_build_frame(&f, g_remote_slot, RF_MSG_PLUGIN_CTRL, ++g_tx_seq, 0, end, sizeof(end));
    rf_send_frame(&f);
}

/* ---------------------------------------------------------------- frames */

static void ctrl_id(const rf_frame_t *f, char *id, size_t sz) {
    size_t n = 0;
    while (n < RF_PLUGIN_ID_MAX && n + 1 < sz && f->payload[2 + n]) {
        id[n] = (char)f->payload[2 + n];
        n++;
    }
    id[n] = '\0';
}

static void handle_ctrl(const rf_frame_t *f) {
    char id[RF_PLUGIN_ID_MAX + 1];
    ctrl_id(f, id, sizeof(id));
    uint8_t status = 0;
    bool acked = false;
    switch (f->payload[0]) {
        case RF_PLUGIN_OP_LIST:
            if (f->flags & RF_FLAG_ACK_REQ) send_ack(f->seq, 0x00, 0, false);
            acked = true;
            send_list();
            break;
        case RF_PLUGIN_OP_REMOVE:
            status = (uint8_t)remote_plugin_remove(id);
            break;
        case RF_PLUGIN_OP_SET_THEME:
            /* a built-in name (classic, dark, ...) is valid too, so not rf_plugin_id_valid() */
            status = (uint8_t)remote_plugin_set_theme(id, f->payload[1]);
            break;
        case RF_PLUGIN_OP_LAUNCH:
            status = (uint8_t)remote_plugin_app_launch(id, f->payload[1], NULL, true);
            break;
        case RF_PLUGIN_OP_STOP:
            status = (uint8_t)remote_plugin_app_stop_id(id[0] ? id : NULL);
            break;
        case RF_PLUGIN_OP_PROMPT:
            status = (uint8_t)remote_plugin_app_prompt(id, f->payload[1]);
            break;
        default:
            status = RF_PLUGIN_ERR_TYPE;
            break;
    }
    if (!acked && (f->flags & RF_FLAG_ACK_REQ)) {
        rf_frame_t ack;
        rf_build_ack(&ack, g_remote_slot, f->seq, status);
        rf_send_frame(&ack);
    }
}

bool remote_plugin_handle_frame(const rf_frame_t *f) {
    switch (f->msg_type) {
        case RF_MSG_BLOB_START: {
            pthread_mutex_lock(&s_start_lock);
            uint8_t st = blob_start(f);
            pthread_mutex_unlock(&s_start_lock);
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, st);
            if (st == RF_BLOB_OK) {
                ack.payload[4] = RF_OTA_WINDOWED;
                uint32_t resume = s_blob.chunk_bytes == RF_OTA_DATA_BYTES ? blob_contig() : 0;
                rf_put_resume(ack.payload, resume);
                /* stop-and-wait senders read the 22-byte chunk to resume from in [2..3] */
                uint32_t resume22 = s_blob.chunk_bytes == RF_BLOB_CHUNK_BYTES ? blob_contig() : 0;
                ack.payload[2] = (uint8_t)(resume22 & 0xFF);
                ack.payload[3] = (uint8_t)(resume22 >> 8);
            }
            rf_send_frame(&ack);
            return true;
        }
        case RF_MSG_BLOB_CHUNK: {
            if (!s_blob.open) {
                if (f->flags & RF_FLAG_ACK_REQ) send_ack(f->seq, RF_BLOB_BUSY, 0, false);
                return true;
            }
            uint32_t idx = (uint32_t)f->payload[0] | (uint32_t)f->payload[1] << 8;
            uint8_t len = f->payload[2];
            bool ok = blob_chunk_size(RF_BLOB_CHUNK_BYTES) && len <= RF_BLOB_CHUNK_BYTES && idx < s_blob.chunks &&
                      blob_write(idx, &f->payload[3], len);
            if (f->flags & RF_FLAG_ACK_REQ) send_ack(f->seq, ok ? 0x00 : RF_BLOB_INSTALL_FAILED, 0, ok);
            return true;
        }
        case RF_MSG_BLOB_END: {
            /* A repeated END after the install (its ACK was lost): the blob is closed and gone */
            if (!s_blob.open) {
                if (f->flags & RF_FLAG_ACK_REQ) send_ack(f->seq, s_end_status, s_end_detail, false);
                return true;
            }
            uint8_t status = RF_BLOB_OK, detail = 0;
            if (s_blob.file) fflush(s_blob.file);
            if (f->payload[0] != 1 || blob_contig() < s_blob.chunks || !blob_digest_ok(&f->payload[1])) {
                status = RF_BLOB_BAD_DIGEST;
                printf("[-] Remote plugin blob: %u of %u chunks, digest check failed\n", blob_contig(), s_blob.chunks);
                blob_close(blob_contig() < s_blob.chunks); /* keep a partial one for the resume */
            } else {
                if (s_blob.file) fclose(s_blob.file);
                s_blob.file = NULL;
                char err[160] = "";
                int rc = blob_install(err, sizeof(err));
                if (rc) {
                    status = RF_BLOB_INSTALL_FAILED;
                    detail = (uint8_t)rc;
                    printf("[-] Remote plugin install failed: %s (%s)\n", rpkg_err_text(rc), err);
                }
                blob_close(false);
            }
            s_end_status = status;
            s_end_detail = detail;
            if (f->flags & RF_FLAG_ACK_REQ) send_ack(f->seq, status, detail, false);
            return true;
        }
        case RF_MSG_PLUGIN_CTRL:
            handle_ctrl(f);
            return true;
        case RF_MSG_PLUGIN_DATA:
            remote_plugin_app_rf_data(f);
            if (f->flags & RF_FLAG_ACK_REQ) send_ack(f->seq, 0x00, 0, false);
            return true;
        default:
            return false;
    }
}

void remote_plugin_tick(void) {
    static uint64_t s_trigger_ms;
    uint64_t now = get_monotonic_ms();
    static bool s_work_made;
    if (!s_work_made && remote_theme_api_version()) {
        s_work_made = true;
        work_dir_ok(); /* before any app runs: an app cannot take the name first */
    }
    if (remote_theme_api_version() && ms_since(now, s_trigger_ms) >= 1000) {
        s_trigger_ms = now;
        remote_plugin_local_triggers();
    }
    if (pthread_mutex_trylock(&s_start_lock) == 0) {
        if (s_blob.open && ms_since(get_monotonic_ms(), s_blob.last_ms) > RPLUGIN_BLOB_IDLE_MS) {
            printf("[*] Remote plugin blob: no data for %d s, closed (kept for a resume)\n", RPLUGIN_BLOB_IDLE_MS / 1000);
            blob_close(true);
        }
        pthread_mutex_unlock(&s_start_lock);
    }
    remote_plugin_app_tick();
}
