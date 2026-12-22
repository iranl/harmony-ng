#define _GNU_SOURCE
#include "remote_platform.h"

#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int remote_record_platform(const char *exe_path, const char *data_dir, const char *platform) {
    size_t dl = strlen(data_dir);
    if (!exe_path || strncmp(exe_path, data_dir, dl) != 0 || exe_path[dl] != '/') return 0;
    char path[256], tmp[264];
    snprintf(path, sizeof(path), "%s/platform", data_dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    char cur[32] = "";
    FILE *f = fopen(path, "r");
    if (f) {
        if (fgets(cur, sizeof(cur), f)) cur[strcspn(cur, "\r\n")] = '\0';
        fclose(f);
    }
    if (strcmp(cur, platform) == 0) return 0;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    char line[32];
    int n = snprintf(line, sizeof(line), "%s\n", platform);
    bool ok = n > 0 && n < (int)sizeof(line) && write(fd, line, (size_t)n) == n && fsync(fd) == 0;
    close(fd);
    if (ok && rename(tmp, path) == 0) return 1;
    unlink(tmp);
    return -1;
}

bool remote_volume_is_squashfs(const char *dev) {
    char magic[4];
    int fd = open(dev, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    bool yes = read(fd, magic, sizeof(magic)) == (ssize_t)sizeof(magic) && memcmp(magic, "hsqs", sizeof(magic)) == 0;
    close(fd);
    return yes;
}
