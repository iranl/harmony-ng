#include "cJSON.h"
#include "config_sanitize.h"
#include "step_condition.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

/* No plugins installed: the sanitizer only asks which device types belong to a plugin */

/* ---- the If step (docs/API.md 4.6c) ---- */

#define LEAF "{\"deviceId\":\"3\",\"is\":\"on\"}"
#define OFF "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Mute\"}"
#define IF(when, branches) "{\"type\":\"If\",\"when\":" when ",\"on_unknown\":\"else\"," branches "}"
#define THEN(steps) "\"then\":[" steps "],\"else\":[]"

/* What a save says of a start sequence, "" nothing */
static const char *problem_of(const char *steps_json) {
    static char why[256];
    cJSON *steps = cJSON_Parse(steps_json);
    assert(steps);
    sanitize_activity_steps(steps);
    int rc = config_sequence_problem(steps, "startSequence", why, sizeof(why));
    assert((rc != 0) == (why[0] != 0));
    cJSON_Delete(steps);
    return why;
}

static void expect(const char *steps_json, const char *want) {
    const char *why = problem_of(steps_json);
    if (strcmp(why, want) == 0) return;
    printf("[-] %s\n    says  \"%s\"\n    wants \"%s\"\n", steps_json, why, want);
    exit(1);
}

/* One condition, as the first step's */
static void expect_when(const char *when, const char *want) {
    char json[4000], text[300] = "";
    snprintf(json, sizeof(json), "[{\"type\":\"If\",\"when\":%s,\"on_unknown\":\"else\"," THEN(OFF) "}]", when);
    if (want[0]) snprintf(text, sizeof(text), "startSequence[0]: %s", want);
    expect(json, text);
}

static void test_if_steps(void) {
    /* kept: the condition as sent, the branches' steps cleaned like any other, a missing branch as [] */
    cJSON *steps = cJSON_Parse("[{\"id\":\"x\",\"order\":2,\"type\":\"if\",\"when\":{\"not\":{\"deviceId\":3,\"is\":\"on\",\"wait_ms\":500}},"
                               "\"on_unknown\":\"then\",\"then\":[{\"type\":\"Delay\",\"delay\":\"700\"},"
                               IF(LEAF, "\"else\":[{\"type\":\"Delay\"}]") "]}]");
    assert(steps);
    sanitize_activity_steps(steps);
    char *text = cJSON_PrintUnformatted(steps);
    const char *want = "[{\"type\":\"If\",\"when\":{\"not\":{\"deviceId\":3,\"is\":\"on\",\"wait_ms\":500}},\"on_unknown\":\"then\","
                       "\"then\":[{\"type\":\"Delay\",\"command\":\"\",\"deviceId\":\"0\",\"delay\":700},"
                       "{\"type\":\"If\",\"when\":" LEAF ",\"on_unknown\":\"else\",\"else\":[{\"type\":\"Delay\",\"command\":\"\","
                       "\"deviceId\":\"0\",\"delay\":1000}],\"then\":[]}],\"else\":[]}]";
    if (strcmp(text, want) != 0) printf("[-] got  %s\n    want %s\n", text, want);
    assert(strcmp(text, want) == 0);
    /* a second time changes nothing */
    sanitize_activity_steps(steps);
    char *again = cJSON_PrintUnformatted(steps);
    assert(strcmp(text, again) == 0);
    free(text);
    free(again);
    cJSON_Delete(steps);

    /* the steps of every branch are cleaned, at each of the 3 levels */
#define JUNK "{\"id\":\"x\",\"order\":4,\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Mute\",\"delay\":\"99999999\",\"hold\":99999999," \
             "\"plugin\":\"../../etc\",\"transport\":\"bogus\",\"nobody\":{}},{\"type\":\"Delay\"},{\"nothing\":1},7,\"text\""
#define CLEAN "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Mute\",\"delay\":120000,\"hold\":10000}," \
              "{\"type\":\"Delay\",\"command\":\"\",\"deviceId\":\"0\",\"delay\":1000}"
    static const char *const at[][2] = {
        {"[" IF(LEAF, THEN(JUNK)) "]", "[" IF(LEAF, THEN(CLEAN)) "]"},
        {"[" IF(LEAF, THEN(IF(LEAF, THEN(JUNK)))) "]", "[" IF(LEAF, THEN(IF(LEAF, THEN(CLEAN)))) "]"},
        {"[" IF(LEAF, THEN(IF(LEAF, THEN(IF(LEAF, THEN(JUNK)))))) "]", "[" IF(LEAF, THEN(IF(LEAF, THEN(IF(LEAF, THEN(CLEAN)))))) "]"}};
    for (int k = 0; k < 3; k++) {
        steps = cJSON_Parse(at[k][0]);
        cJSON *clean = cJSON_Parse(at[k][1]);
        sanitize_activity_steps(steps);
        text = cJSON_PrintUnformatted(steps);
        if (!cJSON_Compare(steps, clean, 1)) printf("[-] junk under %d If steps:\n    %s\n", k + 1, text);
        assert(cJSON_Compare(steps, clean, 1));
        free(text);
        cJSON_Delete(steps);
        cJSON_Delete(clean);
    }

    /* a device's power sequence has none; a type that nobody knows is a command there, as before */
    steps = cJSON_Parse("[" IF(LEAF, THEN(OFF)) "," OFF "]");
    sanitize_power_steps(steps);
    assert(cJSON_GetArraySize(steps) == 1);
    cJSON_Delete(steps);
    char why[256];
    steps = cJSON_Parse("[" OFF "," IF(LEAF, THEN(OFF)) "]");
    assert(no_if_steps(steps, "powerOnSequence", why, sizeof(why)) != 0);
    assert(strcmp(why, "powerOnSequence[1]: an If step is only for the start and stop sequence of an activity") == 0);
    cJSON_Delete(steps);

    /* what is right */
    expect("[" IF(LEAF, THEN(OFF)) "]", "");
    expect("[" IF("{\"all\":[" LEAF ",{\"any\":[" LEAF ",{\"deviceId\":\"3\",\"is\":\"link_up\"}]}]}", THEN(OFF)) "]", "");
    expect_when("{\"deviceId\":\"3\",\"is\":\"input\",\"value\":\"HDMI 1\",\"assumed\":true,\"wait_ms\":30000}", "");
    expect_when("{\"deviceId\":\"3\",\"is\":\"off\",\"at\":\"start\"}", "");
    expect_when("{\"deviceId\":\"3\",\"is\":\"available\",\"assumed\":false,\"wait_ms\":0}", "");

    /* the condition */
    expect_when("{\"is\":\"on\"}", "a condition needs a deviceId");
    expect_when("{\"deviceId\":\"0\",\"is\":\"on\"}", "a condition needs a deviceId");
    expect_when("{\"deviceId\":\"3\"}", "a condition needs \"is\"");
    expect_when("{\"deviceId\":\"3\",\"is\":\"warm\"}", "unknown condition \"is\": \"warm\"");
    expect_when("{\"deviceId\":\"3\",\"is\":\"input\"}", "\"is\": \"input\" needs a value, the name of an input");
    expect_when("{\"deviceId\":\"3\",\"is\":\"on\",\"value\":\"x\"}", "a condition takes a value only with \"is\": \"input\"");
    expect_when("{\"deviceId\":\"3\",\"is\":\"on\",\"at\":\"end\"}", "at must be start");
    expect_when("{\"deviceId\":\"3\",\"is\":\"on\",\"wait_ms\":30001}", "wait_ms must be a whole number from 0 to 30000");
    expect_when("{\"deviceId\":\"3\",\"is\":\"on\",\"wait_ms\":-1}", "wait_ms must be a whole number from 0 to 30000");
    expect_when("{\"deviceId\":\"3\",\"is\":\"on\",\"wait_ms\":1.5}", "wait_ms must be a whole number from 0 to 30000");
    expect_when("{\"deviceId\":\"3\",\"is\":\"on\",\"at\":\"start\",\"wait_ms\":5}", "wait_ms cannot be used with \"at\": \"start\"");
    expect_when("{\"deviceId\":\"3\",\"is\":\"on\",\"assumed\":1}", "assumed must be true or false");
    expect_when("{\"deviceId\":\"3\",\"is\":\"link_up\",\"assumed\":true}", "assumed is only for on, off and input");
    expect_when("{\"deviceId\":\"3\",\"is\":\"on\",\"volume\":3}", "unknown condition key \"volume\"");
    expect_when("[]", "a condition must be an object");
    expect_when("{\"all\":[]}", "\"all\" needs a list of conditions");
    expect_when("{\"any\":" LEAF "}", "\"any\" needs a list of conditions");
    expect_when("{\"all\":[" LEAF "],\"wait_ms\":5}", "\"all\" stands alone in a condition, not with \"wait_ms\"");
    expect_when("{\"not\":{\"all\":[{\"any\":[" LEAF "]}]}}", "a condition has more than 3 levels");
    expect_when("{\"all\":[" LEAF "," LEAF "," LEAF "," LEAF "," LEAF "," LEAF "," LEAF "," LEAF "]}", "");
    expect_when("{\"all\":[" LEAF "," LEAF "," LEAF "," LEAF ",{\"any\":[" LEAF "," LEAF "," LEAF "," LEAF "," LEAF "]}]}",
                "a condition has more than 8 parts");

    /* the step */
    expect("[{\"type\":\"If\",\"on_unknown\":\"else\"," THEN(OFF) "}]", "startSequence[0]: an If step needs a condition in \"when\"");
    expect("[{\"type\":\"If\",\"when\":" LEAF "," THEN(OFF) "}]", "startSequence[0]: on_unknown must be then or else");
    expect("[" OFF "," IF(LEAF, THEN("")) "]", "startSequence[1]: both branches of an If step are empty");
    expect("[" IF(LEAF, "\"then\":" OFF) "]", "startSequence[0]: then and else must be lists of steps");
    expect("[" IF(LEAF, "\"verify\":{\"is\":\"on\"}," THEN(OFF)) "]", "startSequence[0]: an If step takes no verify");
    expect("[" IF(LEAF, "\"on_fail\":\"stop\"," THEN(OFF)) "]", "startSequence[0]: an If step takes no on_fail");
    expect("[" IF(LEAF, "\"delay\":5," THEN(OFF)) "]", "startSequence[0]: unknown key \"delay\" in an If step");

    /* what a branch can hold; the path names the step in it */
    expect("[" OFF "," IF(LEAF, THEN(OFF "," "{\"type\":\"Switched\",\"command\":\"Switched\"}")) "]",
           "startSequence[1].then[1]: a Switched step cannot be in a branch");
    expect("[" IF(LEAF, "\"else\":[" IF(LEAF, THEN("{\"type\":\"Loop\",\"count\":3}")) "]") "]",
           "startSequence[0].else[0].then[0]: unknown step type \"Loop\"");
    expect("[{\"type\":\"Loop\"}]", "startSequence[0]: unknown step type \"Loop\"");
#define DEEP3 IF(LEAF, THEN(IF(LEAF, THEN(IF(LEAF, THEN(OFF))))))
    expect("[" DEEP3 "]", "");
    expect("[" IF(LEAF, THEN(DEEP3)) "]", "startSequence[0].then[0].then[0].then[0]: more than 3 If steps in each other");

    /* 64 steps with those of every branch; without an If step a long sequence is cut at its load, as before */
    for (int n = 63; n <= 65; n++) {
        cJSON *seq = cJSON_Parse("[" IF(LEAF, THEN("")) "]"), *plain = cJSON_CreateArray();
        cJSON *branch = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(seq, 0), "then");
        for (int i = 0; i < n; i++) {
            cJSON_AddItemToArray(branch, cJSON_Parse(OFF));
            cJSON_AddItemToArray(plain, cJSON_Parse(OFF));
        }
        assert((config_sequence_problem(seq, "stopSequence", why, sizeof(why)) != 0) == (n > 63));
        if (n > 63) assert(strcmp(why, "stopSequence: more than 64 steps with those of every branch") == 0);
        assert(config_sequence_problem(plain, "stopSequence", why, sizeof(why)) == 0);
        cJSON_Delete(seq);
        cJSON_Delete(plain);
    }

    /* a whole activity: either sequence */
    cJSON *act = cJSON_Parse("{\"startSequence\":[" OFF "],\"stopSequence\":[{\"type\":\"Loop\"}]}");
    assert(config_activity_problem(act, why, sizeof(why)) != 0);
    assert(strcmp(why, "stopSequence[0]: unknown step type \"Loop\"") == 0);
    cJSON_Delete(act);
    printf("[+] If steps: kept with their branches, and every refusal names its step\n");
}

/* The result of a condition: strong Kleene logic, and what each "is" says of a device */
static void test_conditions(void) {
    static const struct { const char *when; int a, b, want; } t[] = {
        {"{\"all\":[%s,%s]}", 1, 1, 1},  {"{\"all\":[%s,%s]}", 1, -1, -1}, {"{\"all\":[%s,%s]}", -1, 0, 0},
        {"{\"all\":[%s,%s]}", 0, -1, 0}, {"{\"any\":[%s,%s]}", 0, 0, 0},   {"{\"any\":[%s,%s]}", -1, 1, 1},
        {"{\"any\":[%s,%s]}", 1, -1, 1}, {"{\"any\":[%s,%s]}", 0, -1, -1},
        {"{\"not\":{\"all\":[%s,%s]}}", 1, 1, 0}, {"{\"not\":{\"all\":[%s,%s]}}", 1, -1, -1},
        {"{\"not\":{\"any\":[%s,%s]}}", 0, 0, 1}, {"{\"all\":[{\"not\":%s},%s]}", 0, 1, 1},
        {"{\"any\":[{\"not\":%s},%s]}", -1, 0, -1}, {"{\"all\":[{\"any\":[%s]},%s]}", 1, 0, 0}};
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        char json[600] = "{\"on_unknown\":\"then\",\"when\":";
        size_t n = strlen(json);
        snprintf(json + n, sizeof(json) - n, t[i].when, LEAF, LEAF);
        strcat(json, "}");
        cJSON *st = cJSON_Parse(json);
        step_cond_t c;
        assert(st && step_cond_load(st, &c) == 0 && c.nleaves == 2);
        const int8_t v[STEP_COND_LEAVES] = {(int8_t)t[i].a, (int8_t)t[i].b};
        if (step_cond_value(&c, v) != t[i].want) printf("[-] %s of %d and %d is not %d\n", t[i].when, t[i].a, t[i].b, t[i].want);
        assert(step_cond_value(&c, v) == t[i].want);
        assert(step_cond_branch(&c, t[i].want) == (t[i].want ? STEP_BRANCH_THEN : STEP_BRANCH_ELSE)); /* unknown: then */
        cJSON_Delete(st);
    }
    static const struct { int is, power, available, link; const char *input; int want; } l[] = {
        {COND_IS_ON, 1, 1, -1, "", 1},      {COND_IS_ON, 0, 1, -1, "", 0},      {COND_IS_ON, -1, 1, -1, "HDMI 1", -1},
        {COND_IS_OFF, 1, 1, -1, "", 0},     {COND_IS_OFF, 0, 1, -1, "", 1},     {COND_IS_OFF, -1, 0, -1, "", -1},
        {COND_IS_AVAILABLE, -1, 0, -1, "", 0}, {COND_IS_AVAILABLE, 1, -1, -1, "", -1},
        {COND_IS_LINK, 1, 1, 0, "", 0},     {COND_IS_LINK, -1, -1, 1, "", 1},
        {COND_IS_INPUT, 1, 1, -1, "HDMI 1", 1}, {COND_IS_INPUT, 1, 1, -1, "HDMI 2", 0}, {COND_IS_INPUT, 1, 1, -1, "", -1},
        {COND_IS_INPUT, 0, 1, -1, "HDMI 1", 0}, {COND_IS_INPUT, -1, 1, -1, "HDMI 1", -1}, {COND_IS_INPUT, -1, 1, -1, "TV", 0}};
    for (size_t i = 0; i < sizeof(l) / sizeof(l[0]); i++) {
        step_leaf_t leaf = {.is = (uint8_t)l[i].is, .input = sr_input_key("HDMI 1")};
        cond_read_t r = {.available = (int8_t)l[i].available, .power = (int8_t)l[i].power, .link = (int8_t)l[i].link};
        snprintf(r.input, sizeof(r.input), "%s", l[i].input);
        if (cond_leaf_value(&leaf, &r) != l[i].want) printf("[-] leaf case %zu is not %d\n", i, l[i].want);
        assert(cond_leaf_value(&leaf, &r) == l[i].want);
    }
    printf("[+] conditions: three results, by the devices' states\n");
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    test_if_steps();
    test_conditions();
    printf("[*] Testing sanitize_activity_steps (canonical single 'delay' key, no duplicates)...\n");

    /* 1. Test delay with canonical "delay": 2500 */
    cJSON *steps1 = cJSON_Parse("[{\"type\":\"Delay\",\"deviceId\":\"0\",\"command\":\"\",\"delay\":2500}]");
    assert(steps1 != NULL);
    sanitize_activity_steps(steps1);
    cJSON *s0 = cJSON_GetArrayItem(steps1, 0);
    assert(s0 != NULL);
    cJSON *t0 = cJSON_GetObjectItemCaseSensitive(s0, "type");
    cJSON *d0 = cJSON_GetObjectItemCaseSensitive(s0, "delay");
    assert(t0 && strcmp(t0->valuestring, "Delay") == 0);
    assert(d0 && d0->valueint == 2500);
    /* Verify NO duplicate legacy keys */
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delayMs") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "Delay") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "Duration") == NULL);
    cJSON_Delete(steps1);

    /* 2. Test delay with string representation "delay": "3500" */
    cJSON *steps2 = cJSON_Parse("[{\"type\":\"Delay\",\"delay\":\"3500\"}]");
    assert(steps2 != NULL);
    sanitize_activity_steps(steps2);
    s0 = cJSON_GetArrayItem(steps2, 0);
    assert(s0 != NULL);
    d0 = cJSON_GetObjectItemCaseSensitive(s0, "delay");
    assert(d0 && d0->valueint == 3500);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delayMs") == NULL);
    cJSON_Delete(steps2);

    /* 3. Test Delay type step with default delay when delay is 0 */
    cJSON *steps3 = cJSON_Parse("[{\"type\":\"Delay\"}]");
    assert(steps3 != NULL);
    sanitize_activity_steps(steps3);
    s0 = cJSON_GetArrayItem(steps3, 0);
    assert(s0 != NULL);
    d0 = cJSON_GetObjectItemCaseSensitive(s0, "delay");
    assert(d0 && d0->valueint == 1000);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "Duration") == NULL);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    cJSON_Delete(steps3);

    /* 4. Test Switched pseudo-step is preserved */
    cJSON *steps4 = cJSON_Parse("[{\"type\":\"Switched\",\"deviceId\":\"0\",\"command\":\"Switched\",\"delay\":0}]");
    assert(steps4 != NULL);
    sanitize_activity_steps(steps4);
    s0 = cJSON_GetArrayItem(steps4, 0);
    assert(s0 != NULL);
    t0 = cJSON_GetObjectItemCaseSensitive(s0, "type");
    cJSON *cmd0 = cJSON_GetObjectItemCaseSensitive(s0, "command");
    assert(t0 && strcmp(t0->valuestring, "Switched") == 0);
    assert(cmd0 && strcmp(cmd0->valuestring, "Switched") == 0);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    cJSON_Delete(steps4);

    /* 5. Test Command step */
    cJSON *steps5 = cJSON_Parse("[{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"PowerOn\"}]");
    assert(steps5 != NULL);
    sanitize_activity_steps(steps5);
    s0 = cJSON_GetArrayItem(steps5, 0);
    assert(s0 != NULL);
    t0 = cJSON_GetObjectItemCaseSensitive(s0, "type");
    cmd0 = cJSON_GetObjectItemCaseSensitive(s0, "command");
    cJSON *dev0 = cJSON_GetObjectItemCaseSensitive(s0, "deviceId");
    assert(t0 && strcmp(t0->valuestring, "Command") == 0);
    assert(cmd0 && strcmp(cmd0->valuestring, "PowerOn") == 0);
    assert(dev0 && strcmp(dev0->valuestring, "3") == 0);
    assert(cJSON_GetObjectItemCaseSensitive(s0, "delay_ms") == NULL);
    cJSON_Delete(steps5);

    /* 6. Non-string type/command (null, number, array): no crash, step without a command dropped */
    cJSON *steps6 = cJSON_Parse("[{\"command\":2},{\"type\":null},{\"type\":[],\"command\":{}},"
                                "{\"type\":null,\"command\":\"Mute\",\"deviceId\":\"4\"}]");
    assert(steps6 != NULL);
    sanitize_activity_steps(steps6);
    assert(cJSON_GetArraySize(steps6) == 1);
    s0 = cJSON_GetArrayItem(steps6, 0);
    cmd0 = cJSON_GetObjectItemCaseSensitive(s0, "command");
    assert(cmd0 && strcmp(cmd0->valuestring, "Mute") == 0);
    cJSON_Delete(steps6);

    /* 7. Numeric deviceId is kept as its string form, not replaced by "0" */
    cJSON *steps7 = cJSON_Parse("[{\"type\":\"Command\",\"command\":\"PowerOn\",\"deviceId\":3}]");
    assert(steps7 != NULL);
    sanitize_activity_steps(steps7);
    s0 = cJSON_GetArrayItem(steps7, 0);
    dev0 = cJSON_GetObjectItemCaseSensitive(s0, "deviceId");
    assert(dev0 && cJSON_IsString(dev0) && strcmp(dev0->valuestring, "3") == 0);
    cJSON_Delete(steps7);

    /* 8. Activities are sorted by Display Order (stable; no order goes last) */
    cJSON *acts = cJSON_Parse("{\"activities\":[{\"id\":\"a\",\"name\":\"A\",\"order\":3},{\"id\":\"b\",\"name\":\"B\"},"
                              "{\"id\":\"c\",\"name\":\"C\",\"order\":1},{\"id\":\"d\",\"name\":\"D\",\"order\":3}]}");
    assert(acts != NULL);
    sanitize_activities_json(acts);
    const char *want[] = { "c", "a", "d", "b" };
    cJSON *arr = cJSON_GetObjectItemCaseSensitive(acts, "activities");
    assert(cJSON_GetArraySize(arr) == 4);
    for (int i = 0; i < 4; i++) {
        cJSON *id = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(arr, i), "id");
        assert(id && strcmp(id->valuestring, want[i]) == 0);
    }
    cJSON_Delete(acts);

    /* The fixed value of a step (12.4): a number or a text that fits a stored step is kept, a
     * longer text, an object or a boolean becomes false (the save's check refuses it), null and a
     * Bluetooth step's value go; nothing large is stored */
    {
        char big[4200];
        memset(big, 'z', sizeof(big) - 1);
        big[sizeof(big) - 1] = '\0';
        char json[5000];
        snprintf(json, sizeof(json),
                 "[{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":\"HDMI 2\"},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Dim\",\"value\":0.5},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":\"%s\"},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":{\"a\":1}},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":null},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":\"%.31s\"},"
                 "{\"type\":\"Command\",\"deviceId\":\"3\",\"command\":\"Input\",\"value\":\"%.32s\"}]",
                 big, big, big);
        cJSON *steps = cJSON_Parse(json);
        assert(steps);
        sanitize_activity_steps(steps);
        assert(cJSON_GetArraySize(steps) == 7);
        const cJSON *v;
        v = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 0), "value");
        assert(cJSON_IsString(v) && strcmp(v->valuestring, "HDMI 2") == 0);
        v = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 1), "value");
        assert(cJSON_IsNumber(v) && v->valuedouble == 0.5);
        assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 2), "value")));
        assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 3), "value")));
        assert(!cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 4), "value"));
        v = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 5), "value");
        assert(cJSON_IsString(v) && strlen(v->valuestring) == 31);
        assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(steps, 6), "value")));
        char *out = cJSON_PrintUnformatted(steps);
        assert(out && strlen(out) < 1000);
        free(out);
        cJSON_Delete(steps);
        printf("[+] step values: kept when they fit a stored step, else false, never large\n");
    }
    printf("[+] ALL sanitize_activity_steps tests passed (100%% canonical, zero duplicate keys)!\n");
    return 0;
}
