/*
 * test_remote_png_cache.c - fb_invalidate_png_cache() runs after every custom icon the remote
 * receives. It cleared the key of the matching cache entries but kept their pixels and their
 * slots: the cache has 192 slots and never reuses one, so after enough icon updates nothing new
 * could be cached and the icon was decoded and scaled again on every frame (and every update
 * leaked the old copies). Draws a custom icon at 40x40 (original + scaled copy), invalidates it,
 * many times over, then checks that a second frame is served from the cache.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "remote/remote_state.h"
#include "remote/remote_fb.h"

#include "remote_test_icon.h"

int main(void) {
    char dir[64], path[128];
    snprintf(dir, sizeof(dir), "/tmp/remote_png_cache_test_%d", (int)getpid());
    mkdir(dir, 0755);
    snprintf(path, sizeof(path), "%s/activity_12.png", dir);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(k_png, 1, sizeof(k_png), f) != sizeof(k_png)) {
        printf("[-] test_remote_png_cache: cannot write %s\n", path);
        return 1;
    }
    fclose(f);

    int decodes, scales, fail = 0;
    for (int update = 0; update < 300 && !fail; update++) {
        fb_png_work_take(&decodes, &scales);
        if (!blit_png_file(0, 0, 40, 40, path)) {
            printf("[-] test_remote_png_cache: the icon did not draw\n");
            fail = 1;
            break;
        }
        blit_png_file(0, 0, 40, 40, path); /* the next frame */
        fb_png_work_take(&decodes, &scales);
        if (decodes != 1 || scales != 1) {
            printf("[-] test_remote_png_cache: after %d icon updates two frames took %d decode(s) and %d scaling(s), expected 1 and 1\n",
                   update, decodes, scales);
            fail = 1;
        }
        fb_invalidate_png_cache("activity_12"); /* what the remote does when the icon is updated */
    }
    unlink(path);
    rmdir(dir);
    if (fail) return 1;
    printf("[+] test_remote_png_cache: 300 icon updates, the cache still keeps the icon between frames\n");
    return 0;
}
