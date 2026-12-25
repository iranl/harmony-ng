/* Run in an empty temporary directory, once per meminfo fixture. */
#define STATIC_CACHE_MEMINFO "meminfo"
#define HARMONY_TMP_WWW "."
#include "../payload/source/http_server.c"
#include <assert.h>
#include <utime.h>

void http_ensure_icons_extracted(void) {}
unsigned char *icon_pack_read(const char *name, size_t *len) { return NULL; }
const char *icon_trim_alias(const char *file) { (void)file; return NULL; }

static size_t sent, largest;
int http_send_all(int fd, const void *buf, size_t len) {
    if (len >= 5 && !memcmp(buf, "HTTP/", 5)) return 0;
    sent += len;
    if (len > largest) largest = len;
    return 0;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    int small = !strcmp(argv[1], "small");
    size_t limit = small ? 64 * 1024 : 384 * 1024;
    assert(static_cache_fits(limit) && !static_cache_fits(limit + 1));
    static char data[210 * 1024];
    FILE *f = fopen("bundle.js", "wb");
    assert(f && fclose(f) == 0);
    f = fopen("bundle.js.gz", "wb");
    assert(f && fwrite(data, 1, sizeof(data), f) == sizeof(data));
    assert(fclose(f) == 0);
    assert(serve_static_file(-1, "GET /bundle.js HTTP/1.1\r\nAccept-Encoding: gzip\r\n\r\n", "/bundle.js", 0));
    assert(sent == sizeof(data));
    assert(largest == (small ? 16384 : sizeof(data)));
    assert(g_static_cache_count == (small ? 0 : 1));
    static_cache_flush();
    struct stat st = {0};
    assert(stat("bundle.js", &st) == 0);
    for (int i = 0; i < 5; ++i) {
        char key[8];
        snprintf(key, sizeof(key), "/%d", i);
        static_cache_insert(key, 0, "text/plain", data, 65536, "bundle.js", &st);
    }
    assert(g_static_cache_count == (small ? 4 : 5));
    struct static_cache_entry *held = static_cache_find("/0", 0);
    assert(held);
    static_cache_flush();
    assert(held->stale);
    for (int i = 0; i < 4; ++i) {
        char key[8];
        snprintf(key, sizeof(key), "/%d", i);
        static_cache_insert(key, 0, "text/plain", data, 65536, "bundle.js", &st);
    }
    if (small) assert(!static_cache_find("/3", 0));
    static_cache_release(held);
    static_cache_insert("/3", 0, "text/plain", data, 65536, "bundle.js", &st);
    held = static_cache_find("/3", 0);
    assert(held);
    static_cache_release(held);
    static_cache_flush();

    if (small) {
        /* A page over 64 KB is streamed on a small Hub, yet replacing it still drops old bundles. */
        f = fopen("index.html", "wb");
        assert(f && fclose(f) == 0);
        f = fopen("index.html.gz", "wb");
        assert(f && fwrite(data, 1, 66000, f) == 66000 && fclose(f) == 0);
        assert(serve_static_file(-1, "GET /index.html HTTP/1.1\r\nAccept-Encoding: gzip\r\n\r\n", "/index.html", 0));
        assert(!static_cache_find("/index.html", 1));
        static_cache_insert("/assets/old.js", 0, "application/javascript", data, 40000, "bundle.js", &st);
        held = static_cache_find("/assets/old.js", 0);
        assert(held);
        static_cache_release(held);
        f = fopen("index.html.gz", "wb");
        assert(f && fwrite(data, 1, 66100, f) == 66100 && fclose(f) == 0);
        assert(serve_static_file(-1, "GET /index.html HTTP/1.1\r\nAccept-Encoding: gzip\r\n\r\n", "/index.html", 0));
        assert(!static_cache_find("/assets/old.js", 0));

        /* A page of the same size with a later time is a change too. */
        static_cache_insert("/assets/b.js", 0, "application/javascript", data, 40000, "bundle.js", &st);
        f = fopen("index.html.gz", "wb");
        assert(f && fwrite(data, 1, 66100, f) == 66100 && fclose(f) == 0);
        struct stat page;
        assert(stat("index.html.gz", &page) == 0);
        struct utimbuf later = {page.st_mtime + 10, page.st_mtime + 10};
        assert(utime("index.html.gz", &later) == 0);
        assert(serve_static_file(-1, "GET /index.html HTTP/1.1\r\nAccept-Encoding: gzip\r\n\r\n", "/index.html", 0));
        assert(!static_cache_find("/assets/b.js", 0));

        /* Unchanged after that: loads by gzip and plain clients drop nothing. */
        static_cache_insert("/assets/c.js", 0, "application/javascript", data, 40000, "bundle.js", &st);
        assert(serve_static_file(-1, "GET /index.html HTTP/1.1\r\nAccept-Encoding: gzip\r\n\r\n", "/index.html", 0));
        assert(serve_static_file(-1, "GET /index.html HTTP/1.1\r\n\r\n", "/index.html", 0));
        assert(serve_static_file(-1, "GET /index.html HTTP/1.1\r\nAccept-Encoding: gzip\r\n\r\n", "/index.html", 0));
        held = static_cache_find("/assets/c.js", 0);
        assert(held);
        static_cache_release(held);
        static_cache_flush();

        /* Same for APP_PAGE when the 256 KB total cap keeps a smaller page streamed out of the cache. */
        for (int i = 0; i < 4; ++i) {
            char key[8];
            snprintf(key, sizeof(key), "/%d", i);
            static_cache_insert(key, 0, "text/plain", data, 65536, "bundle.js", &st);
        }
        assert(mkdir("app", 0755) == 0);
        f = fopen("app/index.html", "wb");
        assert(f && fclose(f) == 0);
        f = fopen("app/index.html.gz", "wb");
        assert(f && fwrite(data, 1, 40000, f) == 40000 && fclose(f) == 0);
        assert(serve_static_file(-1, "GET /app/index.html HTTP/1.1\r\nAccept-Encoding: gzip\r\n\r\n", "/app/index.html", 0));
        assert(!static_cache_find("/app/index.html", 1));
        held = static_cache_find("/0", 0);
        assert(held);
        static_cache_release(held);
        f = fopen("app/index.html.gz", "wb");
        assert(f && fwrite(data, 1, 40100, f) == 40100 && fclose(f) == 0);
        assert(serve_static_file(-1, "GET /app/index.html HTTP/1.1\r\nAccept-Encoding: gzip\r\n\r\n", "/app/index.html", 0));
        assert(!static_cache_find("/0", 0));
    }
    return 0;
}
