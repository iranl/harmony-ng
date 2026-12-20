/*
 * Device inputs (docs/API.md 3.2, docs/ACTIVITY_FSM_DESIGN.md section 5), the rules in
 * config_sanitize.c without a daemon:
 *  - device_inputs_check(): what a save or an import refuses, each rule naming the entry, and the
 *    stored form (the command's saved name, matched without case);
 *  - the loader (sanitize_devices_json): drops an entry it cannot store with one log line, never
 *    the file; a device without the field is unchanged; an entry of a deleted command goes;
 *  - the import form keeps the list as sent, config_devices_check_inputs() refuses or stores it;
 *  - device_inputs_follow_renames(): an entry follows its command to its new name, by id;
 *  - a HomeAssistant device: no stored list, its input select's options as the view, and
 *    device_inputs_find() on both kinds (the check of a reported input, docs/API.md 13.4, uses
 *    it);
 *  - utf8_text_ok(), the rule names share with a reported input;
 *  - hw_command_is_repeatable(): a command named in the list fires once while held (class auto).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

#include "cJSON.h"
#include "config_sanitize.h"
#include "cmd_class.h"

static int g_failures;
#define CHECK(cond, msg) do { if (!(cond)) { g_failures++; printf("  FAIL %s\n", msg); } else printf("  PASS %s\n", msg); } while (0)

static cJSON *tv(void) {
    return cJSON_Parse("{\"id\":\"3\",\"name\":\"TV\",\"type\":\"IR\",\"commands\":["
                       "{\"id\":\"c1\",\"name\":\"InputHdmi1\",\"keyCode\":\"x\"},"
                       "{\"id\":\"c2\",\"name\":\"InputHdmi2\",\"keyCode\":\"x\"},"
                       "{\"id\":\"c3\",\"name\":\"InputTv\",\"keyCode\":\"x\"},"
                       "{\"id\":\"c4\",\"name\":\"PowerOn\",\"keyCode\":\"x\"}]}");
}

/* device_inputs_check() on a list given as JSON text: rc, the stored form as text, the error */
static int check_text(const cJSON *dev, const char *list, char *canon_txt, size_t canon_sz, char *err, size_t err_sz) {
    cJSON *in = list ? cJSON_Parse(list) : NULL;
    cJSON *canon = NULL;
    err[0] = '\0';
    canon_txt[0] = '\0';
    int rc = device_inputs_check(in, dev, &canon, err, err_sz);
    if (canon) {
        char *t = cJSON_PrintUnformatted(canon);
        snprintf(canon_txt, canon_sz, "%s", t ? t : "");
        free(t);
    } else {
        snprintf(canon_txt, canon_sz, "NULL");
    }
    cJSON_Delete(canon);
    cJSON_Delete(in);
    return rc;
}

/* stderr of a sanitizer pass, read back to count its log lines */
static char g_log[8192];
static int sanitize_logged(cJSON *root) {
    char path[] = "/tmp/test_device_inputs_XXXXXX";
    int fd = mkstemp(path);
    fflush(stderr);
    int saved = dup(2);
    dup2(fd, 2);
    int changed = sanitize_devices_json_changed(root);
    fflush(stderr);
    dup2(saved, 2);
    close(saved);
    lseek(fd, 0, SEEK_SET);
    ssize_t n = read(fd, g_log, sizeof(g_log) - 1);
    g_log[n > 0 ? n : 0] = '\0';
    close(fd);
    unlink(path);
    return changed;
}

static int count_lines(const char *s, const char *needle) {
    int n = 0;
    for (const char *p = s; (p = strstr(p, needle)) != NULL; p++) n++;
    return n;
}

int main(void) {
    char canon[2048], err[256];
    cJSON *dev = tv();

    printf("[-] device_inputs_check: what a save refuses\n");
    CHECK(check_text(dev, "[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"},{\"name\":\"TV\",\"command\":\"InputTv\"}]",
                     canon, sizeof(canon), err, sizeof(err)) == 0 &&
          strcmp(canon, "[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"},{\"name\":\"TV\",\"command\":\"InputTv\"}]") == 0,
          "a valid list is stored as sent");
    CHECK(check_text(dev, "[{\"name\":\"HDMI 2\",\"command\":\"inputhdmi2\"}]", canon, sizeof(canon), err, sizeof(err)) == 0 &&
          strstr(canon, "\"command\":\"InputHdmi2\"") != NULL,
          "the command is matched without case and stored as the command's saved name");
    {
        /* an input reached by a sequence names a device macro (the stock migration makes one for
         * an input of several commands, tools/migrate_hub_configs.py): a command like any other */
        cJSON *amp = cJSON_Parse("{\"id\":\"4\",\"name\":\"Receiver\",\"type\":\"IR\",\"commands\":["
                                 "{\"id\":\"a1\",\"name\":\"InputTuner\",\"keyCode\":\"x\"},"
                                 "{\"id\":\"a2\",\"name\":\"InputFm\",\"keyCode\":\"x\"},"
                                 "{\"id\":\"a3\",\"name\":\"Input FM\",\"transport\":\"macro\",\"macroSteps\":["
                                 "{\"type\":\"command\",\"command\":\"InputTuner\"},{\"type\":\"delay\",\"delay\":300},"
                                 "{\"type\":\"command\",\"command\":\"InputFm\"}]}]}");
        CHECK(check_text(amp, "[{\"name\":\"FM\",\"command\":\"input fm\"}]", canon, sizeof(canon), err, sizeof(err)) == 0 &&
                  strcmp(canon, "[{\"name\":\"FM\",\"command\":\"Input FM\"}]") == 0,
              "an input may name a device macro (an input of several commands)");
        cJSON_Delete(amp);
    }
    CHECK(check_text(dev, "[{\"name\":\"HDMI 9\",\"command\":\"InputHdmi9\"}]", canon, sizeof(canon), err, sizeof(err)) != 0 &&
          strcmp(err, "inputs[0] \"HDMI 9\": command \"InputHdmi9\" is not a command of the device") == 0,
          "a command the device does not have: 400 naming the entry");
    CHECK(check_text(dev, "[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"},{\"name\":\"hdmi 1\",\"command\":\"InputHdmi2\"}]",
                     canon, sizeof(canon), err, sizeof(err)) != 0 &&
          strcmp(err, "inputs[1] \"hdmi 1\": the name is used twice (case ignored)") == 0,
          "two names equal without case: the second is refused");
    CHECK(check_text(dev, "[{\"name\":\"\",\"command\":\"InputTv\"}]", canon, sizeof(canon), err, sizeof(err)) != 0 &&
          strstr(err, "inputs[0]: name must be 1 to 63 bytes") == err,
          "an empty name is refused");
    {
        char list[256], name64[65];
        memset(name64, 'a', 64);
        name64[64] = '\0';
        snprintf(list, sizeof(list), "[{\"name\":\"%.63s\",\"command\":\"InputTv\"}]", name64);
        CHECK(check_text(dev, list, canon, sizeof(canon), err, sizeof(err)) == 0, "a 63-byte name is taken");
        snprintf(list, sizeof(list), "[{\"name\":\"%s\",\"command\":\"InputTv\"}]", name64);
        CHECK(check_text(dev, list, canon, sizeof(canon), err, sizeof(err)) != 0 && strstr(err, "1 to 63 bytes") != NULL,
              "a 64-byte name is refused");
    }
    CHECK(check_text(dev, "[{\"name\":\"HDMI\\u0001\",\"command\":\"InputTv\"}]", canon, sizeof(canon), err, sizeof(err)) != 0 &&
          strstr(err, "without control characters") != NULL, "a name with a control character is refused");
    CHECK(check_text(dev, "[{\"name\":\"HDMI\\u0085\",\"command\":\"InputTv\"}]", canon, sizeof(canon), err, sizeof(err)) != 0,
          "a name with a C1 control character (U+0085) is refused");
    CHECK(check_text(dev, "[{\"name\":\"Télé <1>\",\"command\":\"InputTv\"}]", canon, sizeof(canon), err, sizeof(err)) == 0,
          "UTF-8 text and markup characters are names (the reader escapes them)");
    CHECK(check_text(dev, "[{\"name\":\" TV\",\"command\":\"InputTv\"}]", canon, sizeof(canon), err, sizeof(err)) != 0 &&
          strstr(err, "not start or end with a space") != NULL &&
          check_text(dev, "[{\"name\":\"TV \",\"command\":\"InputTv\"}]", canon, sizeof(canon), err, sizeof(err)) != 0 &&
          check_text(dev, "[{\"name\":\"   \",\"command\":\"InputTv\"}]", canon, sizeof(canon), err, sizeof(err)) != 0 &&
          check_text(dev, "[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"}]", canon, sizeof(canon), err, sizeof(err)) == 0,
          "a name that starts or ends with a space (or is only spaces) is refused; inner spaces are fine");
    {
        /* the command named in the error is cut at a character boundary: the 400 text stays UTF-8 */
        char list[512], cmd[80];
        memset(cmd, 'a', 62);
        memcpy(cmd + 62, "\xc3\xa9\xc3\xa9", 5); /* "é" across byte 63 */
        snprintf(list, sizeof(list), "[{\"name\":\"X\",\"command\":\"%s\"}]", cmd);
        CHECK(check_text(dev, list, canon, sizeof(canon), err, sizeof(err)) != 0 && utf8_text_ok(err) &&
              strstr(err, "command \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\" is not") != NULL,
              "a long command name in the error is cut before a cut character (the text stays UTF-8)");
        CHECK(check_text(dev, "[{\"name\":\"X\",\"command\":\"No\\u0001pe\"}]", canon, sizeof(canon), err, sizeof(err)) != 0 &&
              strcmp(err, "inputs[0] \"X\": command \"?\" is not a command of the device") == 0,
              "a command text with a control character is shown as ?");
    }
    CHECK(check_text(dev, "[{\"name\":\"TV\"}]", canon, sizeof(canon), err, sizeof(err)) != 0 &&
          strcmp(err, "inputs[0] \"TV\": command must name a command of the device") == 0, "an entry without a command");
    {
        cJSON *pdev = cJSON_Duplicate(dev, 1);
        cJSON_AddItemToObject(pdev, "inputSwitching", cJSON_Parse("{\"mode\":\"cycle\",\"next\":\"InputTv\"}"));
        CHECK(check_text(pdev, "[{\"name\":\"TV\"}]", canon, sizeof(canon), err, sizeof(err)) == 0 &&
              strcmp(canon, "[{\"name\":\"TV\"}]") == 0,
              "an entry without a command is accepted when inputSwitching is set");
        cJSON_Delete(pdev);
    }
    CHECK(check_text(dev, "[\"TV\"]", canon, sizeof(canon), err, sizeof(err)) != 0 &&
          strcmp(err, "inputs[0]: must be an object with name and command") == 0, "an entry that is not an object");
    CHECK(check_text(dev, "{\"name\":\"TV\"}", canon, sizeof(canon), err, sizeof(err)) != 0 &&
          strstr(err, "inputs must be a list") == err, "inputs that is not a list");
    CHECK(check_text(dev, "null", canon, sizeof(canon), err, sizeof(err)) == 0 && strcmp(canon, "NULL") == 0,
          "null removes the list");
    CHECK(check_text(dev, "[]", canon, sizeof(canon), err, sizeof(err)) == 0 && strcmp(canon, "[]") == 0,
          "[] gives an empty list (the save removes the field)");
    {
        char list[4096];
        size_t o = 0;
        o += snprintf(list + o, sizeof(list) - o, "[");
        for (int i = 0; i < 33; i++)
            o += snprintf(list + o, sizeof(list) - o, "%s{\"name\":\"In %d\",\"command\":\"InputTv\"}", i ? "," : "", i);
        snprintf(list + o, sizeof(list) - o, "]");
        CHECK(check_text(dev, list, canon, sizeof(canon), err, sizeof(err)) != 0 &&
              strcmp(err, "inputs: at most 32 entries (this list has 33)") == 0, "33 entries are refused");
        /* the same with 32 */
        o = 0;
        o += snprintf(list + o, sizeof(list) - o, "[");
        for (int i = 0; i < 32; i++)
            o += snprintf(list + o, sizeof(list) - o, "%s{\"name\":\"In %d\",\"command\":\"InputTv\"}", i ? "," : "", i);
        snprintf(list + o, sizeof(list) - o, "]");
        CHECK(check_text(dev, list, canon, sizeof(canon), err, sizeof(err)) == 0, "32 entries are taken");
    }

    printf("[-] the loader (sanitize_devices_json)\n");
    {
        cJSON *root = cJSON_Parse("{\"commandPorts\":1,\"devices\":[{\"id\":\"1\",\"name\":\"Soundbar\",\"type\":\"IR\","
                                  "\"commands\":[{\"id\":\"s1\",\"name\":\"PowerToggle\",\"keyCode\":\"x\"}]}]}");
        sanitize_logged(root);
        CHECK(!cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0), "inputs"),
              "a device without inputs gets none");
        cJSON_Delete(root);
    }
    {
        cJSON *root = cJSON_Parse("{\"commandPorts\":1,\"devices\":[{\"id\":\"3\",\"name\":\"TV\",\"type\":\"IR\",\"commands\":["
                                  "{\"id\":\"c1\",\"name\":\"InputHdmi1\",\"keyCode\":\"x\"},{\"id\":\"c3\",\"name\":\"InputTv\",\"keyCode\":\"x\"}],"
                                  "\"inputs\":[{\"name\":\"HDMI 1\",\"command\":\"inputhdmi1\"},"
                                  "{\"name\":\"HDMI 5\",\"command\":\"InputHdmi5\"},"
                                  "{\"name\":\"hdmi 1\",\"command\":\"InputTv\"},"
                                  "{\"name\":\"\",\"command\":\"InputTv\"},"
                                  "{\"name\":\"TV\",\"command\":\"InputTv\"}]}]}");
        int changed = sanitize_logged(root);
        cJSON *d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0);
        char *t = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(d, "inputs"));
        CHECK(t && strcmp(t, "[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"},{\"name\":\"TV\",\"command\":\"InputTv\"}]") == 0,
              "the loader keeps the valid entries, in the stored form, and drops the others");
        free(t);
        CHECK(changed, "and says the file changed (written again, so each drop is logged once)");
        CHECK(count_lines(g_log, "left out") == 3, "one log line per dropped entry");
        CHECK(strstr(g_log, "device 3: inputs[1] \"HDMI 5\": command \"InputHdmi5\" is not a command of the device, left out") != NULL,
              "the line names the device, the entry and the reason");
        /* a second pass: nothing more to drop, nothing logged */
        changed = sanitize_logged(root);
        CHECK(count_lines(g_log, "inputs") == 0, "a second load logs nothing");
        /* the command of an entry is deleted: the entry goes with the next save (each pass
         * rebuilds the device objects: look them up again) */
        d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0);
        cJSON_DeleteItemFromArray(cJSON_GetObjectItemCaseSensitive(d, "commands"), 1); /* InputTv */
        sanitize_logged(root);
        d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0);
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(d, "inputs")) == 1 &&
              strstr(g_log, "inputs[1] \"TV\": command \"InputTv\" is not a command of the device, left out") != NULL,
              "an entry of a deleted command is left out, logged");
        cJSON_DeleteItemFromArray(cJSON_GetObjectItemCaseSensitive(d, "commands"), 0);
        sanitize_logged(root);
        d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0);
        CHECK(!cJSON_GetObjectItemCaseSensitive(d, "inputs"), "a list left empty is removed");
        cJSON_Delete(root);
    }
    {
        cJSON *root = cJSON_Parse("{\"commandPorts\":1,\"devices\":[{\"id\":\"3\",\"name\":\"TV\",\"type\":\"IR\","
                                  "\"commands\":[{\"id\":\"c3\",\"name\":\"InputTv\",\"keyCode\":\"x\"}],\"inputs\":\"TV\"}]}");
        sanitize_logged(root);
        CHECK(!cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0), "inputs") &&
              strstr(g_log, "inputs is not a list, left out") != NULL, "inputs that is not a list is left out, logged");
        /* the file is written back: a pass over the clean file changes nothing, one with the bad field does */
        CHECK(sanitize_logged(root) == 0, "a second pass over the clean file changes nothing");
        cJSON_AddStringToObject(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0), "inputs", "TV");
        CHECK(sanitize_logged(root) != 0, "the pass that leaves out inputs that is not a list counts as a change");
        cJSON_Delete(root);
    }
    {
        char json[8192];
        size_t o = snprintf(json, sizeof(json), "{\"commandPorts\":1,\"devices\":[{\"id\":\"3\",\"name\":\"TV\",\"type\":\"IR\","
                            "\"commands\":[{\"id\":\"c3\",\"name\":\"InputTv\",\"keyCode\":\"x\"}],\"inputs\":[");
        for (int i = 0; i < 34; i++)
            o += snprintf(json + o, sizeof(json) - o, "%s{\"name\":\"In %d\",\"command\":\"InputTv\"}", i ? "," : "", i);
        snprintf(json + o, sizeof(json) - o, "]}]}");
        cJSON *root = cJSON_Parse(json);
        sanitize_logged(root);
        cJSON *d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0);
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(d, "inputs")) == 32 &&
              count_lines(g_log, "more than 32 entries, left out") == 2, "the loader keeps the first 32 entries");
        cJSON_Delete(root);
    }

    printf("[-] an import keeps the list as sent, then it is checked whole\n");
    {
        const char *file = "{\"devices\":[{\"id\":\"3\",\"name\":\"TV\",\"type\":\"IR\",\"commands\":["
                           "{\"id\":\"c3\",\"name\":\"InputTv\",\"keyCode\":\"x\"}],"
                           "\"inputs\":[{\"name\":\"TV\",\"command\":\"inputtv\"},{\"name\":\"HDMI\",\"command\":\"Nope\"}]}]}";
        cJSON *root = cJSON_Parse(file);
        sanitize_devices_json_for_import(root);
        cJSON *d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0);
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(d, "inputs")) == 2, "the import form drops nothing");
        CHECK(config_devices_check_inputs(root, err, sizeof(err)) != 0 &&
              strcmp(err, "device 3: inputs[1] \"HDMI\": command \"Nope\" is not a command of the device") == 0,
              "config_devices_check_inputs() refuses it, naming the device and the entry");
        cJSON_Delete(root);
        root = cJSON_Parse("{\"devices\":[{\"id\":\"3\",\"name\":\"TV\",\"type\":\"IR\",\"commands\":["
                           "{\"id\":\"c3\",\"name\":\"InputTv\",\"keyCode\":\"x\"}],\"inputs\":[{\"name\":\"TV\",\"command\":\"inputtv\"}]},"
                           "{\"id\":\"4\",\"name\":\"Box\",\"type\":\"IR\",\"commands\":[],\"inputs\":[]}]}");
        sanitize_devices_json_for_import(root);
        CHECK(config_devices_check_inputs(root, err, sizeof(err)) == 0, "a valid file passes");
        char *t = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0), "inputs"));
        CHECK(t && strcmp(t, "[{\"name\":\"TV\",\"command\":\"InputTv\"}]") == 0, "and is stored in the checked form");
        free(t);
        CHECK(!cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 1), "inputs"),
              "an empty list is removed");
        cJSON_Delete(root);
    }

    printf("[-] a renamed command keeps its inputs\n");
    {
        cJSON *d = tv();
        cJSON_AddItemToObject(d, "inputs", cJSON_Parse("[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"},"
                                                       "{\"name\":\"TV\",\"command\":\"InputTv\"}]"));
        cJSON *before = cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(d, "commands"), 1);
        /* InputHdmi1 (c1) renamed to "HDMI1 Input"; InputTv (c3) removed */
        cJSON *c1 = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(d, "commands"), 0);
        cJSON_ReplaceItemInObjectCaseSensitive(c1, "name", cJSON_CreateString("HDMI1 Input"));
        cJSON_DeleteItemFromArray(cJSON_GetObjectItemCaseSensitive(d, "commands"), 2);
        int n = device_inputs_follow_renames(d, before);
        char *t = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(d, "inputs"));
        CHECK(n == 1 && t && strcmp(t, "[{\"name\":\"HDMI 1\",\"command\":\"HDMI1 Input\"},{\"name\":\"TV\",\"command\":\"InputTv\"}]") == 0,
              "the entry follows the command id to the new name; the removed command's entry is left as it is");
        free(t);
        cJSON_Delete(before);
        cJSON_Delete(d);
    }
    {
        /* two names swapped in one save: each entry stays on its command (by id, not by name) */
        cJSON *d = tv();
        cJSON_AddItemToObject(d, "inputs", cJSON_Parse("[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"},"
                                                       "{\"name\":\"HDMI 2\",\"command\":\"InputHdmi2\"}]"));
        cJSON *before = cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(d, "commands"), 1);
        cJSON *cmds = cJSON_GetObjectItemCaseSensitive(d, "commands");
        cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetArrayItem(cmds, 0), "name", cJSON_CreateString("InputHdmi2"));
        cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetArrayItem(cmds, 1), "name", cJSON_CreateString("InputHdmi1"));
        int n = device_inputs_follow_renames(d, before);
        char *t = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(d, "inputs"));
        CHECK(n == 2 && t && strcmp(t, "[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi2\"},{\"name\":\"HDMI 2\",\"command\":\"InputHdmi1\"}]") == 0,
              "a swap of two command names: each entry follows its command id");
        free(t);
        cJSON_Delete(before);
        cJSON_Delete(d);
    }

    printf("[-] HomeAssistant devices: the options of the input select\n");
    {
        const char *ha_file =
            "{\"commandPorts\":1,\"devices\":[{\"id\":\"21\",\"name\":\"Living TV\",\"type\":\"HomeAssistant\",\"source\":\"ha\","
            "\"group\":\"media_player\",\"ha\":{\"key\":\"k1\",\"exported\":true},"
            "\"inputs\":[{\"name\":\"X\",\"command\":\"PowerOn\"}],\"commands\":["
            "{\"id\":\"h1\",\"name\":\"PowerOn\",\"label\":\"On\",\"transport\":\"ha\",\"kind\":\"button\",\"class\":\"power_on\",\"ha\":{\"key\":\"on\",\"exported\":true}},"
            "{\"id\":\"h2\",\"name\":\"Source\",\"label\":\"Source\",\"transport\":\"ha\",\"kind\":\"select\",\"class\":\"input\","
            "\"stateField\":\"input\",\"options\":[\"HDMI 1\",\"Netflix\"],\"ha\":{\"key\":\"src\",\"exported\":true}}]}]}";
        cJSON *root = cJSON_Parse(ha_file);
        sanitize_logged(root);
        cJSON *d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "devices"), 0);
        CHECK(!cJSON_GetObjectItemCaseSensitive(d, "inputs"), "a HomeAssistant device stores no list");
        cJSON *v = device_inputs_view(d);
        char *t = cJSON_PrintUnformatted(v);
        CHECK(t && strcmp(t, "[{\"name\":\"HDMI 1\",\"command\":\"Source\"},{\"name\":\"Netflix\",\"command\":\"Source\"}]") == 0,
              "its view is the select's options, each with the select command");
        free(t);
        cJSON_Delete(v);
        CHECK(config_devices_have_input_views(root) == 1, "the read routes know they must add views");
        cJSON *copy = cJSON_Duplicate(root, 1);
        CHECK(config_devices_add_input_views(copy) == 1 &&
              cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(copy, "devices"), 0), "inputs")) == 2,
              "and add the list to the copy only");
        {
            /* the read routes send a tree of references instead of a copy: same text, root untouched */
            char *before = cJSON_PrintUnformatted(root);
            cJSON *refs = config_devices_with_input_views(root);
            char *a = cJSON_PrintUnformatted(copy), *b = refs ? cJSON_PrintUnformatted(refs) : NULL;
            cJSON_Delete(refs);
            char *after = cJSON_PrintUnformatted(root);
            CHECK(a && b && strcmp(a, b) == 0 && before && after && strcmp(before, after) == 0,
                  "config_devices_with_input_views(): the same answer as copy + views, the shared tree unchanged");
            free(before);
            free(after);
            free(a);
            free(b);
        }
        cJSON_Delete(copy);
        CHECK(device_inputs_find(d, "netflix") != NULL && device_inputs_find(d, "HDMI 2") == NULL,
              "device_inputs_find() on its options (case ignored)");
        {
            /* options that differ only in case: the exact one is found first */
            cJSON *s2 = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(d, "commands"), 1);
            cJSON_ReplaceItemInObjectCaseSensitive(s2, "options", cJSON_Parse("[\"hdmi\",\"HDMI\"]"));
            const char *f = device_inputs_find(d, "HDMI");
            const char *g = device_inputs_find(d, "Hdmi");
            CHECK(f && strcmp(f, "HDMI") == 0 && g && strcmp(g, "hdmi") == 0,
                  "options equal without case: the exact name first, else the first without case");
            /* no option is a string: no list (not []) */
            cJSON_ReplaceItemInObjectCaseSensitive(s2, "options", cJSON_Parse("[1, true]"));
            CHECK(device_inputs_view(d) == NULL, "a select whose options are no strings gives no list");
            cJSON_ReplaceItemInObjectCaseSensitive(s2, "options", cJSON_Parse("[\"HDMI 1\",\"Netflix\"]"));
        }
        /* the select leaves the export: no list */
        cJSON *sel = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(d, "commands"), 1);
        cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(sel, "ha"), "exported", cJSON_CreateFalse());
        CHECK(device_inputs_view(d) == NULL && config_devices_have_input_views(root) == 0 && device_inputs_find(d, "Netflix") == NULL,
              "a select that is not exported gives no list");
        /* without a class, stateField input still marks it */
        cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(sel, "ha"), "exported", cJSON_CreateTrue());
        cJSON_DeleteItemFromObjectCaseSensitive(sel, "class");
        v = device_inputs_view(d);
        CHECK(v && cJSON_GetArraySize(v) == 2, "a select without a class and with stateField input is the input select");
        cJSON_Delete(v);
        cJSON_AddStringToObject(sel, "class", "action");
        CHECK(device_inputs_view(d) == NULL, "a select of another class is not");
        cJSON_Delete(root);
    }

    printf("[-] device_inputs_find on a plain device\n");
    {
        cJSON *d = tv();
        cJSON_AddItemToObject(d, "inputs", cJSON_Parse("[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"}]"));
        const char *f = device_inputs_find(d, "hdmi 1");
        CHECK(f && strcmp(f, "HDMI 1") == 0, "a name is found without case, as stored");
        CHECK(device_inputs_find(d, "HDMI 2") == NULL && device_inputs_find(d, "") == NULL && device_inputs_find(d, NULL) == NULL,
              "another name, an empty name: not found");
        CHECK(device_inputs_find(dev, "HDMI 1") == NULL, "a device without a list has no names");
        cJSON_Delete(d);
    }

    printf("[-] a command named in inputs fires once while held (design section 6)\n");
    {
        cJSON *d = cJSON_Parse("{\"id\":\"3\",\"name\":\"TV\",\"type\":\"IR\",\"commands\":["
                               "{\"id\":\"c1\",\"name\":\"InputHdmi1\",\"keyCode\":\"x\"},"
                               "{\"id\":\"c2\",\"name\":\"Netflix\",\"keyCode\":\"x\"},"
                               "{\"id\":\"c3\",\"name\":\"HDMI3\",\"keyCode\":\"x\"},"
                               "{\"id\":\"c4\",\"name\":\"VolumeUp\",\"keyCode\":\"x\"},"
                               "{\"id\":\"c5\",\"name\":\"Amazon\",\"keyCode\":\"x\",\"commandClass\":\"repeatable\"}],"
                               "\"inputs\":[{\"name\":\"HDMI 1\",\"command\":\"InputHdmi1\"},"
                               "{\"name\":\"Netflix\",\"command\":\"netflix\"},{\"name\":\"HDMI 3\",\"command\":\"HDMI3\"},"
                               "{\"name\":\"Amazon\",\"command\":\"Amazon\"}]}");
        const cJSON *cmds = cJSON_GetObjectItemCaseSensitive(d, "commands");
        CHECK(!hw_command_is_repeatable(d, cJSON_GetArrayItem(cmds, 1)) && !hw_command_is_repeatable(d, cJSON_GetArrayItem(cmds, 2)),
              "Netflix and HDMI3, named in the list (one without case), fire once");
        CHECK(!hw_command_is_repeatable(d, cJSON_GetArrayItem(cmds, 0)), "InputHdmi1 fires once, as before");
        CHECK(hw_command_is_repeatable(d, cJSON_GetArrayItem(cmds, 3)), "VolumeUp, not in the list, repeats");
        CHECK(hw_command_is_repeatable(d, cJSON_GetArrayItem(cmds, 4)), "an explicit class repeatable wins over the list");
        cJSON_DeleteItemFromObjectCaseSensitive(d, "inputs");
        CHECK(hw_command_is_repeatable(d, cJSON_GetArrayItem(cmds, 1)), "without the list Netflix repeats, as on main");
        cJSON_Delete(d);
    }

    printf("[-] utf8_text_ok\n");
    CHECK(utf8_text_ok("HDMI 2") && utf8_text_ok("\xc3\xa9") && !utf8_text_ok("\xc3") && !utf8_text_ok("\xc0\x80") &&
          !utf8_text_ok("\xed\xa0\x80") && !utf8_text_ok("a\x7f") && !utf8_text_ok("\xc2\x9f"),
          "UTF-8 without control characters; cut, overlong, surrogate, DEL and C1 refused");

    cJSON_Delete(dev);
    if (g_failures) {
        printf("[-] test_device_inputs: %d failed\n", g_failures);
        return 1;
    }
    printf("[+] test_device_inputs: all passed\n");
    return 0;
}
