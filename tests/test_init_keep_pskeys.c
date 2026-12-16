/* build/kernel6/init.c: a factory reset keeps the stock firmware's PSKEY files (#602). They are
 * copied to RAM and back whole; other files are not kept. */
#include <sys/mount.h>
#define main init_main
#define move_mount init_move_mount   /* glibc has one of its own */
#include "../build/kernel6/init.c"
#undef main

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } } while (0)

static char s_path[320];
static const char *at(const char *dir, const char *name) {
    snprintf(s_path, sizeof(s_path), "%s/%s", dir, name);
    return s_path;
}

static void put(const char *path, size_t size) {
    FILE *f = fopen(path, "w");
    for (size_t i = 0; f && i < size; i++) fputc((int)(i * 7 % 251), f);
    if (f) fclose(f);
}

static int whole(const char *path, size_t size) {
    FILE *f = fopen(path, "r");
    size_t i = 0;
    int c;
    if (!f) return 0;
    while ((c = fgetc(f)) != EOF && c == (int)(i * 7 % 251)) i++;
    fclose(f);
    return c == EOF && i == size;
}

int main(void) {
    char top[] = "/tmp/init_pskeys_XXXXXX", from[128], keep[128], cmd[160];
    if (!mkdtemp(top)) return 1;
    snprintf(from, sizeof(from), "%s/firmware", top);
    snprintf(keep, sizeof(keep), "%s/keep", top);

    CHECK(copy_pskeys(from, keep) == 0 && access(keep, F_OK) != 0, "a Hub without the folder kept something");
    mkdir(from, 0755);
    put(at(from, "csr8811-a06.psr"), 10237);
    put(at(from, "csr8811-a08.psr"), 8192);   /* a whole number of buffers */
    put(at(from, "other.bin"), 100);
    CHECK(copy_pskeys(from, keep) == 2, "two PSKEY files expected");
    CHECK(whole(at(keep, "csr8811-a06.psr"), 10237), "csr8811-a06.psr is not whole");
    CHECK(whole(at(keep, "csr8811-a08.psr"), 8192), "csr8811-a08.psr is not whole");
    CHECK(access(at(keep, "other.bin"), F_OK) != 0, "a file that is no PSKEY file was kept");
    CHECK(access(at(keep, "csr8811-a06.psr.new"), F_OK) != 0, "a partial name is left");

    /* a folder of the target's name: the copy fails and leaves nothing half written */
    put(at(from, "csr8811-a08-pb1.psr"), 10);
    mkdir(at(keep, "csr8811-a08-pb1.psr"), 0755);
    CHECK(copy_pskeys(from, keep) == 2, "a copy that failed was counted");
    CHECK(access(at(keep, "csr8811-a08-pb1.psr.new"), F_OK) != 0, "a failed copy left its partial file");

    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", top);
    if (system(cmd) != 0) return 1;
    if (s_fail) return 1;
    printf("[+] test_init_keep_pskeys: the PSKEY files are copied whole, nothing else\n");
    return 0;
}
