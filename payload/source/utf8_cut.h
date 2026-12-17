#ifndef UTF8_CUT_H
#define UTF8_CUT_H
/* Cuts of UTF-8 text to a byte limit that never split a character: a character that does not
 * fit whole is left out. A split character makes the text invalid UTF-8 (a browser closes a
 * WebSocket that gets such a text frame). Bytes that are not UTF-8 are left as they are, except a
 * first byte whose character is missing bytes at the end of a cut. */
#include <stddef.h>
#include <string.h>

/* Length of s[0..n) without a character cut at its end: n, or the start of that character */
static inline size_t utf8_cut_len(const char *s, size_t n) {
    size_t lead = n, cont = 0;
    while (lead > 0 && cont < 3 && ((unsigned char)s[lead - 1] & 0xC0) == 0x80) {
        lead--;
        cont++;
    }
    if (lead == 0) return n;
    unsigned char c = (unsigned char)s[lead - 1];
    size_t want = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
    return (want && cont + 1 < want) ? lead - 1 : n;
}

/* snprintf(dst, size, "%s", src) that cuts src on a character boundary; returns the length. A
 * text that fills dst exactly also loses a split character at its end (an older byte cut). */
static inline size_t utf8_copy(char *dst, size_t size, const char *src) {
    if (!dst || size == 0) return 0;
    size_t n = src ? strlen(src) : 0;
    if (n + 1 >= size) n = utf8_cut_len(src, size - 1);
    if (n) memmove(dst, src, n);
    dst[n] = '\0';
    return n;
}

#endif
