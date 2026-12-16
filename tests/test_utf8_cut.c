/* utf8_cut.h: a cut to a byte limit never splits a UTF-8 character, and leaves text that is not
 * UTF-8 as it is */
#include "utf8_cut.h"

#include <stdio.h>
#include <string.h>

static int g_failed;

static void check(int cond, const char *name) {
    printf("  %s %s\n", cond ? "PASS" : "FAIL", name);
    if (!cond) g_failed++;
}

/* utf8_copy of src into a buffer of size bytes gives want */
static void copy_case(const char *src, size_t size, const char *want, const char *name) {
    char buf[16];
    memset(buf, 'Z', sizeof(buf));
    size_t n = utf8_copy(buf, size, src);
    check(n == strlen(want) && strcmp(buf, want) == 0 && buf[size] == 'Z', name);
}

int main(void) {
    printf("[-] utf8_cut_len\n");
    check(utf8_cut_len("abc", 3) == 3, "ASCII is kept");
    check(utf8_cut_len("", 0) == 0, "empty text");
    check(utf8_cut_len("a\xC3\xA9", 3) == 3, "a whole 2-byte character is kept");
    check(utf8_cut_len("a\xC3\xA9", 2) == 1, "a 2-byte character cut after its first byte goes");
    check(utf8_cut_len("a\xE2\x82\xAC", 2) == 1, "a 3-byte character cut after 1 byte goes");
    check(utf8_cut_len("a\xE2\x82\xAC", 3) == 1, "a 3-byte character cut after 2 bytes goes");
    check(utf8_cut_len("a\xE2\x82\xAC", 4) == 4, "a whole 3-byte character is kept");
    check(utf8_cut_len("a\xF0\x9F\x98\x80", 2) == 1, "a 4-byte character cut after 1 byte goes");
    check(utf8_cut_len("a\xF0\x9F\x98\x80", 4) == 1, "a 4-byte character cut after 3 bytes goes");
    check(utf8_cut_len("a\xF0\x9F\x98\x80", 5) == 5, "a whole 4-byte character is kept");
    check(utf8_cut_len("\xC3", 1) == 0, "a lone first byte at the start goes");
    check(utf8_cut_len("\x80\x80", 2) == 2, "continuation bytes alone are left as they are");
    check(utf8_cut_len("a\x80\x80\x80\x80", 5) == 5, "a run of 4 continuation bytes is left as it is");
    check(utf8_cut_len("a\xFF", 2) == 2, "a byte that starts no character is left as it is");
    check(utf8_cut_len("\xC3\xA9\x80", 3) == 3, "a whole character followed by a stray byte is left as it is");

    printf("[-] utf8_copy\n");
    copy_case("abcdef", 4, "abc", "ASCII cut at the limit");
    copy_case("ab", 4, "ab", "a short text is copied whole");
    copy_case("ab\xC3\xA9", 4, "ab", "a 2-byte character across the limit goes");
    copy_case("a\xC3\xA9x", 4, "a\xC3\xA9", "a 2-byte character that ends on the limit stays");
    copy_case("a\xE2\x82\xACx", 5, "a\xE2\x82\xAC", "a 3-byte character that ends on the limit stays");
    copy_case("ab\xE2\x82\xAC", 4, "ab", "a 3-byte character across the limit goes");
    copy_case("\xF0\x9F\x98\x80", 4, "", "a 4-byte character that does not fit leaves an empty text");
    copy_case("abc", 1, "", "a buffer of 1 byte holds the empty text");
    copy_case("ab\xC3", 4, "ab", "a text that fills the buffer loses a split character at its end");
    copy_case("a\xC3", 4, "a\xC3", "a shorter text is copied as it is");
    check(utf8_copy(NULL, 4, "x") == 0, "no buffer");
    {
        char b[2] = "q";
        check(utf8_copy(b, 0, "x") == 0 && b[0] == 'q', "size 0 writes nothing");
        check(utf8_copy(b, sizeof(b), NULL) == 0 && b[0] == '\0', "no text copies the empty text");
    }

    if (g_failed) {
        printf("[-] %d check(s) failed\n", g_failed);
        return 1;
    }
    printf("[+] all checks passed\n");
    return 0;
}
