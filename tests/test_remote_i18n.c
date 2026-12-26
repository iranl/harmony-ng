#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <assert.h>
#include <stdbool.h>

#include "remote/remote_i18n.h"

static void extract_fmt_sig(const char *s, char *out, size_t cap) {
    size_t n = 0;
    for (size_t i = 0; s[i] && n + 4 < cap; i++) {
        if (s[i] != '%') continue;
        if (s[i + 1] == '%') {
            i++;
            continue;
        }
        out[n++] = '%';
        size_t j = i + 1;
        while (s[j] && strchr("-+ #0123456789.lh", s[j])) j++;
        if (s[j]) {
            out[n++] = s[j];
            i = j;
        }
    }
    out[n] = '\0';
}

static bool is_allowlisted_identical_to_en(remote_str_id_t id) {
    switch (id) {
        case STR_CAT_CONFIG:
        case STR_HUB_SILENT:
        case STR_SLEEP_MINUTES:
        case STR_DETAIL_FORMAT_SYNC:
        case STR_DETAIL_FORMAT_DS:
        case STR_DETAIL_FORMAT_DM:
        case STR_BADGE_OK:
        case STR_ORIGINAL_MENU:
        case STR_HOME_ASSISTANT:
            return true;
        default:
            return false;
    }
}

int main(void) {
    g_language = REMOTE_LANG_HE;
    assert(remote_lang_is_rtl()); /* embedded-assets build */
    assert(strcmp(tr(STR_HOME_KEY), tr_lang(STR_HOME_KEY, REMOTE_LANG_EN)) != 0);
    assert(strcmp(tr(STR_KEY_HINT_HOME_ACTIVITIES), tr_lang(STR_KEY_HINT_HOME_ACTIVITIES, REMOTE_LANG_EN)) != 0);
    /* The Elite family's names for the same keys are their own strings, translated too */
    assert(strcmp(tr(STR_DEVICES_KEY), tr_lang(STR_DEVICES_KEY, REMOTE_LANG_EN)) != 0);
    assert(strcmp(tr(STR_KEY_HINT_DEVICES_ACTIVITIES), tr_lang(STR_KEY_HINT_DEVICES_ACTIVITIES, REMOTE_LANG_EN)) != 0);
    assert(strcmp(tr_lang(STR_DEVICES_KEY, REMOTE_LANG_EN), "Devices key") == 0);
    assert(strcmp(tr_lang(STR_HOME_KEY, REMOTE_LANG_EN), "Home key") == 0);
    g_language = REMOTE_LANG_EN;
    assert(!remote_lang_is_rtl());

    printf("[*] Running remote i18n tests...\n");

    /* 1. Verify language code mapping */
    assert(strcmp(remote_lang_code(REMOTE_LANG_EN), "en") == 0);
    assert(strcmp(remote_lang_code(REMOTE_LANG_DE), "de") == 0);
    assert(strcmp(remote_lang_code(REMOTE_LANG_FR), "fr") == 0);
    assert(strcmp(remote_lang_code(REMOTE_LANG_NL), "nl") == 0);
    assert(strcmp(remote_lang_code(REMOTE_LANG_ES), "es") == 0);
    assert(strcmp(remote_lang_code(REMOTE_LANG_IT), "it") == 0);

    /* 2. Verify language from code parser */
    assert(remote_lang_from_code("en") == REMOTE_LANG_EN);
    assert(remote_lang_from_code("de") == REMOTE_LANG_DE);
    assert(remote_lang_from_code("DE") == REMOTE_LANG_DE);
    assert(remote_lang_from_code("fr") == REMOTE_LANG_FR);
    assert(remote_lang_from_code("nl") == REMOTE_LANG_NL);
    assert(remote_lang_from_code("es") == REMOTE_LANG_ES);
    assert(remote_lang_from_code("it") == REMOTE_LANG_IT);
    assert(remote_lang_from_code("invalid") == REMOTE_LANG_EN);
    assert(remote_lang_from_code(NULL) == REMOTE_LANG_EN);

    /* 3. Verify cycling through languages */
    g_language = REMOTE_LANG_EN;
    remote_lang_cycle();
    assert(g_language == REMOTE_LANG_DE);
    remote_lang_cycle();
    assert(g_language == REMOTE_LANG_FR);
    remote_lang_cycle();
    assert(g_language == REMOTE_LANG_NL);
    remote_lang_cycle();
    assert(g_language == REMOTE_LANG_ES);
    remote_lang_cycle();
    assert(g_language == REMOTE_LANG_IT);
    remote_lang_cycle();
    assert(g_language == REMOTE_LANG_HE);
    assert(strcmp(tr(STR_ACTIVITIES), "פעילויות") == 0);
    remote_lang_cycle();
    assert(g_language == REMOTE_LANG_EN);

    /* 4. Verify all strings across all languages are non-empty, ASCII-safe (except HE),
     * match EN printf format specifiers, and are not left copy-pasted from EN. */
    for (int s = 0; s < STR_COUNT; s++) {
        remote_str_id_t id = (remote_str_id_t)s;
        const char *en = tr_lang(id, REMOTE_LANG_EN);
        char en_sig[32];
        extract_fmt_sig(en, en_sig, sizeof(en_sig));
        int same_as_en = 0;

        for (int l = 0; l < REMOTE_LANG_COUNT; l++) {
            remote_lang_t lang = (remote_lang_t)l;
            const char *str = tr_lang(id, lang);
            assert(str != NULL);
            assert(strlen(str) > 0);

            for (size_t i = 0; i < strlen(str); i++) {
                unsigned char c = (unsigned char)str[i];
                if (lang != REMOTE_LANG_HE && (c < 32 || c > 126)) {
                    fprintf(stderr, "[-] Non-ASCII character 0x%02X at pos %zu in lang %s (str_id %d): '%s'\n",
                            c, i, remote_lang_code(lang), s, str);
                    assert(false);
                }
            }

            if (lang != REMOTE_LANG_EN) {
                char lang_sig[32];
                extract_fmt_sig(str, lang_sig, sizeof(lang_sig));
                if (strcmp(en_sig, lang_sig) != 0) {
                    fprintf(stderr, "[-] Format mismatch for str_id %d lang %s: EN='%s' (%s) vs '%s' (%s)\n",
                            s, remote_lang_code(lang), en, en_sig, str, lang_sig);
                    assert(false);
                }
                if (lang != REMOTE_LANG_HE && strcasecmp(str, en) == 0) {
                    same_as_en++;
                }
            }
        }

        if (same_as_en == 5 && !is_allowlisted_identical_to_en(id)) {
            fprintf(stderr, "[-] Untranslated string (all 5 non-HE langs match EN) str_id %d: '%s'\n", s, en);
            assert(false);
        }
    }

    /* 5. Verify basic translations & ON/OFF regression checks */
    assert(strcmp(tr_lang(STR_DETAIL_ON, REMOTE_LANG_EN), "On") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_ON, REMOTE_LANG_DE), "EIN") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_ON, REMOTE_LANG_FR), "ACTIF") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_ON, REMOTE_LANG_NL), "AAN") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_ON, REMOTE_LANG_ES), "SI") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_ON, REMOTE_LANG_IT), "SI") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_ON, REMOTE_LANG_HE), "פעיל") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_OFF, REMOTE_LANG_EN), "Off") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_OFF, REMOTE_LANG_DE), "AUS") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_OFF, REMOTE_LANG_FR), "INACTIF") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_OFF, REMOTE_LANG_NL), "UIT") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_OFF, REMOTE_LANG_ES), "NO") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_OFF, REMOTE_LANG_IT), "NO") == 0);
    assert(strcmp(tr_lang(STR_DETAIL_OFF, REMOTE_LANG_HE), "כבוי") == 0);

    g_language = REMOTE_LANG_EN;
    assert(strcmp(tr(STR_ACTIVITIES), "Activities") == 0);
    assert(strcmp(tr(STR_LANGUAGE), "Language") == 0);

    g_language = REMOTE_LANG_DE;
    assert(strcmp(tr(STR_ACTIVITIES), "Aktivitaeten") == 0);
    assert(strcmp(tr(STR_LANGUAGE), "Sprache") == 0);

    g_language = REMOTE_LANG_FR;
    assert(strcmp(tr(STR_ACTIVITIES), "Activites") == 0);
    assert(strcmp(tr(STR_LANGUAGE), "Langue") == 0);

    g_language = REMOTE_LANG_NL;
    assert(strcmp(tr(STR_ACTIVITIES), "Activiteiten") == 0);
    assert(strcmp(tr(STR_LANGUAGE), "Taal") == 0);

    g_language = REMOTE_LANG_ES;
    assert(strcmp(tr(STR_ACTIVITIES), "Actividades") == 0);
    assert(strcmp(tr(STR_LANGUAGE), "Idioma") == 0);

    g_language = REMOTE_LANG_IT;
    assert(strcmp(tr(STR_ACTIVITIES), "Attivita") == 0);
    assert(strcmp(tr(STR_LANGUAGE), "Lingua") == 0);

    printf("[+] All remote i18n tests passed successfully!\n");
    return 0;
}
