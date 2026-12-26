/* The names of an icon's variants share one stem (icon_trim.c): the configuration naming one of
 * them keeps the others, and a name that is not an image keeps nothing. */
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "icon_trim.h"

static int failures = 0;

static void check(int cond, const char *name) {
    printf("  %s %s\n", cond ? "PASS" : "FAIL", name);
    if (!cond) failures++;
}

static int stem_is(const char *name, const char *want) {
    char out[64];
    icon_trim_stem(name, out, sizeof(out));
    return strcmp(out, want) == 0;
}

int main(void) {
    check(stem_is("tv.png", "tv"), "tv.png");
    check(stem_is("BAB09C4A-E61D-4284-B1F3-84135F562217_small.png", "bab09c4a-e61d-4284-b1f3-84135f562217"), "GUID _small");
    check(stem_is("bulb_on.png", "bulb") && stem_is("bulb_off.png", "bulb"), "_on and _off");
    check(stem_is("x_smallon.png", "x"), "_smallon");
    check(stem_is("/assets/icons/Power_Off.png?v=3", "power"), "a path with a query, the variant cut");
    check(stem_is("_small.png", "_small"), "a name that is only the suffix stays");
    check(stem_is("", "") && stem_is(NULL, ""), "empty");

    icon_refs_t r;
    icon_refs_init(&r);
    cJSON *root = cJSON_Parse("{\"devices\":[{\"icon\":\"heos.png\",\"name\":\"heos\"}],"
                              "\"tv.png\":1,\"label\":\"not an image\",\"n\":3}");
    icon_refs_from_json(&r, root);
    cJSON_Delete(root);
    check(icon_refs_has(&r, "heos_small.png") && icon_refs_has(&r, "HEOS.png"), "a value names an icon, any variant");
    check(icon_refs_has(&r, "tv.png"), "a key names an icon");
    check(r.count == 2, "a name without .png names none");
    check(icon_archive_installed(NULL) == 0, "no archive here: the list of archives has an end");
    icon_refs_add(&r, "/assets/icons/movie.png?v=1");
    check(icon_refs_has(&r, "movie.png") && icon_refs_has(&r, "BAB09C4A-E61D-4284-B1F3-84135F562217_small.png"),
          "a name served from another file keeps that one");
    check(icon_trim_alias("tv.png") == NULL && icon_trim_alias(NULL) == NULL && !r.failed, "the others have no other file");
    icon_refs_add_standard(&r);
    check(icon_refs_has(&r, "home.png") && icon_refs_has(&r, "bulb.png"), "the Home Assistant standard images");
    for (int i = 0; i < 200; i++) {
        char n[32];
        snprintf(n, sizeof(n), "icon%d.png", i);
        icon_refs_add(&r, n);
    }
    check(icon_refs_has(&r, "icon199.png") && icon_refs_has(&r, "tv.png"), "the list grows");
    icon_refs_free(&r);

    printf("%s: %d failure(s)\n", failures ? "FAIL" : "OK", failures);
    return failures ? 1 : 0;
}
