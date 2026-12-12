/* remote_platform.c: remote_ui records its own platform in <data>/platform at start, only when
 * it runs from <data>/ (installed, or the remote_ui.bak fallback), never from /tmp (a test build),
 * and writes only when the file differs. Also remote_volume_is_squashfs(). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "remote_platform.h"

static int failed;
#define CHECK(c, name) do { if (c) printf("  PASS %s\n", name); else { printf("  FAIL %s\n", name); failed++; } } while (0)

static char dir[64];
static char path[128];

static const char *content(void) {
    static char buf[64];
    buf[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

int main(void) {
    snprintf(dir, sizeof(dir), "/tmp/remote_platform_XXXXXX");
    if (!mkdtemp(dir)) return 1;
    snprintf(path, sizeof(path), "%s/platform", dir);
    char exe[160], bak[160], other[160];
    snprintf(exe, sizeof(exe), "%s/remote_ui", dir);
    snprintf(bak, sizeof(bak), "%s/remote_ui.bak", dir);
    snprintf(other, sizeof(other), "%sx/remote_ui", dir);

    CHECK(remote_record_platform("/tmp/remote_ui.test", dir, "v4-time64") == 0 && !content(),
          "run from /tmp: no file written");
    CHECK(remote_record_platform(other, dir, "v4-time64") == 0 && !content(),
          "a directory that only starts with the data dir's name does not count");
    CHECK(remote_record_platform(exe, dir, "v4-time64") == 1 && content() && strcmp(content(), "v4-time64\n") == 0,
          "installed remote_ui: its platform written");
    struct stat a, b;
    stat(path, &a);
    CHECK(remote_record_platform(exe, dir, "v4-time64") == 0, "the same platform: not written again");
    stat(path, &b);
    CHECK(a.st_ino == b.st_ino, "the file stays the same one");
    CHECK(remote_record_platform(bak, dir, "v4") == 1 && strcmp(content(), "v4\n") == 0,
          "the remote_ui.bak fallback records its own (another) platform");
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    CHECK(access(tmp, F_OK) != 0, "no temporary file left");
    FILE *f = fopen(path, "w");
    fputs("v4-time64\r\n", f);
    fclose(f);
    CHECK(remote_record_platform(exe, dir, "v4-time64") == 0, "a CRLF line ending reads as the same platform");
    chmod(dir, 0555);
    int ro = remote_record_platform(exe, dir, "v4");
    chmod(dir, 0755);
    if (geteuid() != 0) CHECK(ro == -1 && strcmp(content(), "v4-time64\r\n") == 0, "a read-only data dir: -1, the old file stays");

    /* remote_volume_is_squashfs: which way the stock root volume is mounted */
    static const struct { const char *data; size_t len; bool yes; const char *name; } vol[] = {
        {"hsqs\x10\x00", 6, true, "squashfs (little-endian, 4.0)"},
        {"\x31\x18\x10\x06\x00", 5, false, "a UBIFS superblock node"},
        {"sqsh\x00\x00", 6, false, "a big-endian squashfs"},
        {"hsq", 3, false, "three bytes"},
        {"hsqX\x00", 5, false, "another fourth byte"},
        {"", 0, false, "an empty volume"},
    };
    for (size_t i = 0; i < sizeof(vol) / sizeof(vol[0]); i++) {
        f = fopen(path, "w");
        fwrite(vol[i].data, 1, vol[i].len, f);
        fclose(f);
        CHECK(remote_volume_is_squashfs(path) == vol[i].yes, vol[i].name);
    }
    unlink(path);
    CHECK(!remote_volume_is_squashfs(path), "no such volume");
    CHECK(!remote_volume_is_squashfs(dir), "a directory");
    rmdir(dir);
    printf("%s\n", failed ? "FAILED" : "All remote_platform checks passed");
    return failed ? 1 : 0;
}
