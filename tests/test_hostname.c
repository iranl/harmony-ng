/* Hostname sanitization unit tests for net_sanitize_hostname(). */

#include <stdio.h>
#include <string.h>

#include "hub_network_util.h"

/* Stubs required by hub_network_util.c / wifi_config.c */
const char *config_store_path(const char *name) { return name; }
int write_file_content(const char *p, const char *c) { (void)p; (void)c; return -1; }
char *read_file_text_alloc(const char *p, size_t m, size_t *l) { (void)p; (void)m; if (l) *l = 0; return NULL; }

static int g_fails = 0;

static void check(const char *input, const char *expected, const char *label) {
    char out[64];
    memset(out, 'X', sizeof(out));
    net_sanitize_hostname(input, out, sizeof(out));
    if (strcmp(out, expected) != 0) {
        fprintf(stderr, "FAIL [%s]: input=%s got=%s expected=%s\n",
                label, input ? input : "(null)", out, expected);
        g_fails++;
    }
}

int main(void) {
    check(NULL, "HarmonyHub", "null");
    check("", "HarmonyHub", "empty");
    check("Harmony Hub", "HarmonyHub", "default");
    check("Living Room Hub", "Living-Room-Hub", "spaces");
    check("Living/Room: Hub #1", "Living-Room-Hub-1", "punctuation");
    check("  --My Hub--  ", "My-Hub", "leading_trailing_dashes");
    check("!!!", "HarmonyHub", "only_punctuation");
    check("Bedroom-1", "Bedroom-1", "alnum_dash");
    check("\xc3\xa4\xc3\xb6\xc3\xbc", "HarmonyHub", "only_utf8");
    check("K\xc3\xbc" "che Hub", "K-che-Hub", "mixed_utf8");

    /* 70 chars -> 63 chars */
    char long70[71];
    memset(long70, 'a', 70);
    long70[70] = '\0';
    char exp63[64];
    memset(exp63, 'a', 63);
    exp63[63] = '\0';
    check(long70, exp63, "max_63_chars");

    /* 62 'a's + " b" -> space becomes '-' at index 62, which is trailing so stripped -> 62 'a's */
    char edge62[66];
    memset(edge62, 'a', 62);
    edge62[62] = ' ';
    edge62[63] = 'b';
    edge62[64] = '\0';
    char exp62[63];
    memset(exp62, 'a', 62);
    exp62[62] = '\0';
    check(edge62, exp62, "trailing_dash_after_truncation");

    /* Small output buffer */
    char small[8];
    net_sanitize_hostname("Living Room", small, sizeof(small));
    if (strcmp(small, "Living") != 0) {
        fprintf(stderr, "FAIL [small_buf]: got=%s expected=Living\n", small);
        g_fails++;
    }

    if (g_fails == 0) {
        printf("test_hostname: all passed\n");
    }
    return g_fails ? 1 : 0;
}
