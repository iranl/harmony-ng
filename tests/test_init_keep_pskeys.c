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

static char s_flash[128];
static int s_wiped, s_wipe_rc;
static int wipe(void) {
    char cmd[200];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir '%s'", s_flash, s_flash);
    s_wiped++;
    return system(cmd) == 0 ? s_wipe_rc : -1;
}

/* The reset itself: the files of the folder in use come back, else those of the old one, into a
 * folder that has to be made again; nothing else survives */
static void test_reset(const char *top, int in_new, int in_old, int wipe_rc) {
    char dir[200], old[200], keep[200], cmd[700];
    snprintf(s_flash, sizeof(s_flash), "%s/flash", top);
    snprintf(dir, sizeof(dir), "%s/upper/kernel6/firmware", s_flash);
    snprintf(old, sizeof(old), "%s/kernel6/firmware", s_flash);
    snprintf(keep, sizeof(keep), "%s/reset-keep", top);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' '%s' && mkdir -p '%s' '%s'", s_flash, keep, dir, old);
    CHECK(system(cmd) == 0, "cannot set up the folders");
    if (in_new) put(at(dir, "csr8811-a06.psr"), 5000);
    if (in_old) put(at(old, "csr8811-a08.psr"), 6000);
    put(at(dir, "other.bin"), 100);
    put(at(s_flash, "settings"), 100);
    s_wiped = 0;
    s_wipe_rc = wipe_rc;
    reset_keeping_pskeys(dir, old, keep, wipe);
    CHECK(s_wiped == 1, "the partition was erased %d times", s_wiped);
    CHECK(whole(at(dir, "csr8811-a06.psr"), 5000) == (in_new && !wipe_rc), "new=%d old=%d rc=%d: a06", in_new, in_old, wipe_rc);
    CHECK(whole(at(dir, "csr8811-a08.psr"), 6000) == (in_old && !in_new && !wipe_rc), "new=%d old=%d rc=%d: a08", in_new, in_old, wipe_rc);
    CHECK(access(at(dir, "other.bin"), F_OK) != 0 && access(at(s_flash, "settings"), F_OK) != 0, "the reset kept another file");
    if (!in_new && !in_old) CHECK(access(dir, F_OK) != 0, "a folder without files was made");
}

int main(void) {
    {
        /* a staged root goes with the kernel whose uImage data CRC its .kernel tag names */
        uint8_t hdr[64] = { 0x27, 0x05, 0x19, 0x56 };
        hdr[24] = 0x12; hdr[25] = 0xab; hdr[26] = 0x00; hdr[27] = 0x7f;
        CHECK(kernel_tag_matches("12ab007f", hdr, 64), "the tag of the kernel in flash: written");
        CHECK(!kernel_tag_matches("12ab0080", hdr, 64), "another kernel's tag: dropped");
        CHECK(kernel_tag_matches("", hdr, 64), "no tag (an older stager): written as before");
        hdr[0] = 0xff;
        CHECK(kernel_tag_matches("12ab0080", hdr, 64), "no uImage in flash to compare: written as before");
    }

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

    /* a source that opens but cannot be read: the good copy that is there stays */
    CHECK(unlink(at(from, "csr8811-a08.psr")) == 0 && mkdir(at(from, "csr8811-a08.psr"), 0755) == 0, "set up");
    CHECK(copy_pskeys(from, keep) == 1, "a file that could not be read was counted");
    CHECK(whole(at(keep, "csr8811-a08.psr"), 8192), "a good copy was replaced by an unreadable source");

    test_reset(top, 1, 0, 0);
    test_reset(top, 1, 1, 0);
    test_reset(top, 0, 1, 0);
    test_reset(top, 0, 0, 0);
    test_reset(top, 1, 0, -1);   /* the partition did not mount again: nothing goes into RAM's / */

    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", top);
    if (system(cmd) != 0) return 1;
    if (s_fail) return 1;
    printf("[+] test_init_keep_pskeys: the PSKEY files are copied whole and survive a reset, nothing else\n");
    return 0;
}
