#ifndef REMOTE_COMMAND_TEXT_H
#define REMOTE_COMMAND_TEXT_H
#include <stddef.h>
#include <string.h>

/* The RF name is a fixed-size byte prefix used for matching on the Hub.
 * Never shorten that stored prefix: trim only the copy used for drawing. */
static inline void remote_command_display_copy(char *dst, size_t size, const char *src) {
    if (!size) return;
    size_t len = strlen(src), pos = 0;
    while (pos < len && pos < size - 1) {
        unsigned char c = (unsigned char)src[pos];
        size_t n = c < 0x80 ? 1 : (c >= 0xc2 && c <= 0xdf ? 2 :
                   (c >= 0xe0 && c <= 0xef ? 3 : (c >= 0xf0 && c <= 0xf4 ? 4 : 1)));
        if (n > len - pos || n > size - 1 - pos) break;
        memcpy(dst + pos, src + pos, n);
        pos += n;
    }
    dst[pos] = '\0';
}
#endif
