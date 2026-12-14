/* Manifest and device-only fixtures. No plugin process or Hub needed. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../payload/source/plugin_config.h"

#define OLD "{\"id\":\"projector\",\"device_definition\":{\"config_fields\":[" \
            "{\"key\":\"adress\",\"type\":\"string\"},{\"key\":\"mode\",\"type\":\"number\"}," \
            "{\"key\":\"legacy_login\",\"type\":\"password\"},{\"key\":\"power\",\"type\":\"boolean\"}]}}"
#define HEAD "{\"id\":\"projector\",\"needs\":[\"config-migrations-v1\"],\"config_schema\":2," \
             "\"device_definition\":{\"config_fields\":[{\"key\":\"address\",\"type\":\"string\"}," \
             "{\"key\":\"mode\",\"type\":\"number\"},{\"key\":\"power\",\"type\":\"boolean\"}]}," \
             "\"config_migrations\":["
#define RENAME "{\"key\":\"adress\",\"rename_to\":\"address\"}"
#define SWAP "{\"key\":\"mode\",\"remap\":[{\"from\":1,\"to\":2},{\"from\":2,\"to\":1}]}"
#define FIX "{\"key\":\"power\",\"remap\":[{\"from\":false,\"to\":true}]}"
#define GOOD HEAD "{\"from\":0,\"changes\":[" RENAME "," SWAP "," FIX "]}," \
                  "{\"from\":1,\"changes\":[" SWAP "]}]}"
#define BAD(rule) HEAD "{\"from\":0,\"changes\":[" rule "]}]}"
#define CFG "{\"adress\":\"demo\",\"mode\":1,\"power\":false,\"extra\":3}"
#define NEW "{\"address\":\"demo\",\"mode\":2,\"power\":true,\"extra\":3}"
#define OTH "{\"plugin\":\"other\",\"config\":" CFG ",\"plugins\":{\"other\":" CFG
#define MATCH "{\"type\":\"plugin:projector\",\"config\":"
#define BOTH "{\"plugin\":\"projector\",\"config\":" CFG ",\"plugins\":{\"projector\":"

static cJSON *parse(const char *s) {
    cJSON *j = cJSON_Parse(s);
    assert(j);
    return j;
}

static void invalid(const char *s) {
    cJSON *m = parse(s);
    assert(!pc_valid_manifest(m));
    cJSON_Delete(m);
}

int main(void) {
    cJSON *old = parse(OLD), *m = parse(GOOD);
    const cJSON *rules;
    assert(pc_valid_manifest(old) && pc_valid_manifest(m));
    assert(!pc_select(old, m, &rules) && rules);
    cJSON *d = parse("{\"devices\":["
                     MATCH CFG "},"
                     BOTH CFG "},\"id\":7,\"learned\":[17,19]},"
                     OTH ",\"projector\":{\"mode\":2}}},"
                     OTH "}},"
                     MATCH "{\"mode\":\"\"}},"
                     MATCH "{\"mode\":99}},"
                     MATCH "{\"adress\":\"x\",\"address\":\"x\"}}]}");
    assert(pc_apply(d, "projector", rules, m) == 4);
    cJSON *expected = parse("{\"devices\":["
                            MATCH NEW "},"
                            "{\"plugin\":\"projector\",\"config\":" NEW ",\"plugins\":{\"projector\":"
                            NEW "},\"id\":7,\"learned\":[17,19]},"
                            OTH ",\"projector\":{\"mode\":1}}},"
                            OTH "}},"
                            MATCH "{\"mode\":\"\"}},"
                     MATCH "{\"mode\":99}},"
                            MATCH "{\"address\":\"x\"}}]}");
    assert(cJSON_Compare(d, expected, 1));
    cJSON_Delete(d);
    cJSON_Delete(expected);

    const char *bad[] = {
        MATCH "{\"adress\":\"x\",\"address\":\"y\"}}",
        MATCH "{\"mode\":\"2\"}}",
        MATCH "{\"mode\":1,\"mode\":2}}",
        MATCH "{\"mode\":1.5}}",
        MATCH "{\"power\":0}}",
        MATCH "{\"adress\":{}}}",
        BOTH "{\"mode\":2}}}",
        MATCH "42}",
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        char buf[512];
        snprintf(buf, sizeof(buf), "{\"devices\":[" MATCH CFG "},%s]}", bad[i]);
        d = parse(buf);
        assert(pc_apply(d, "projector", rules, m) < 0);
        cJSON_Delete(d);
    }
    /* A value correction must not redirect a command that used the setting
     * to choose between IR and the network. */
    d = parse("{\"devices\":[" MATCH CFG ",\"commands\":[{\"irWhen\":\"power\","
              "\"irKeyCode\":\"stored-code\",\"keyCode\":\"PLUGIN:projector:Play\"}]}]}");
    assert(pc_apply(d, "projector", rules, m) < 0);
    cJSON_Delete(d);

    cJSON *renamed = parse("{\"needs\":[\"config-migrations-v1\"],\"config_schema\":1,"
                           "\"device_definition\":{\"config_fields\":[{\"key\":\"via_ir\",\"type\":\"boolean\"}]},"
                           "\"config_migrations\":[{\"from\":0,\"changes\":[{\"key\":\"power\","
                           "\"rename_to\":\"via_ir\"}]}]}");
    assert(pc_valid_manifest(renamed) && !pc_select(old, renamed, &rules));
#define COMBINED "{\"devices\":[{\"type\":\"Combined\",\"transports\":[\"ir\",\"plugin\"]," \
                 "\"plugins\":{\"other\":{\"power\":true},\"projector\":"
#define COMMANDS "},\"commands\":[{\"plugin\":\"other\",\"irWhen\":\"power\"}," \
                 "{\"transport\":\"ir\",\"irWhen\":\"power\"}," \
                 "{\"transport\":\"plugin\",\"keyCode\":\"PLUGIN:projector:On\",\"irKeyCode\":\"saved-raw\",\"irWhen\":"
    d = parse(COMBINED "{\"power\":true}" COMMANDS "\"power\"}]}]}");
    expected = parse(COMBINED "{\"via_ir\":true}" COMMANDS "\"via_ir\"}]}]}");
    assert(pc_apply(d, "projector", rules, renamed) == 1);
    assert(cJSON_Compare(d, expected, 1));
    cJSON_Delete(d);
    cJSON_Delete(expected);
    cJSON_Delete(renamed);

    assert(!pc_select(m, m, &rules) && !rules);
    assert(pc_select(m, old, &rules) < 0);
    cJSON *no_path = parse(HEAD "]}");
    assert(pc_select(old, no_path, &rules) < 0);
    cJSON_Delete(no_path);
    cJSON *sensitive = parse(BAD("{\"key\":\"legacy_login\",\"rename_to\":\"address\"}"));
    assert(pc_valid_manifest(sensitive) && pc_select(old, sensitive, &rules) < 0);
    cJSON_Delete(sensitive);
    cJSON_AddNumberToObject(old, "config_schema", 1);
    assert(!pc_select(old, m, &rules) && cJSON_GetArraySize(rules) == 1);
    cJSON_Delete(old);
    cJSON_Delete(m);

    invalid("{\"id\":\"a\",\"id\":\"b\"}");
    invalid("{\"version\":\"2\",\"version\":\"1\"}");
    invalid("{\"needs\":[],\"needs\":[\"config-migrations-v1\"]}");
    invalid(BAD("{\"key\":\"regist_key\",\"rename_to\":\"address\"}"));
    invalid(BAD("{\"key\":\"Access_TOKEN\",\"rename_to\":\"address\"}"));
    invalid(BAD("{\"key\":\"adress\",\"rename_to\":\"link_pin\"}"));
    cJSON *field = cJSON_Parse(GOOD);
    assert(field);
    cJSON *first = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(field, "device_definition"), "config_fields")->child;
    cJSON_AddBoolToObject(first, "sensitive", 1);
    assert(!pc_valid_manifest(field));
    cJSON_Delete(field);
    invalid("{\"config_schema\":1}");
    invalid("{\"config_migrations\":[]}");
    invalid(HEAD "{\"from\":2,\"changes\":[]}]}");
    invalid(HEAD "{\"from\":0,\"changes\":[]},{\"from\":0,\"changes\":[]}]}");
    invalid(HEAD "{\"from\":0.5,\"changes\":[]}]}");
    invalid(HEAD "{\"from\":0,\"changes\":[],\"extra\":true}]}");
    invalid(BAD(RENAME "," RENAME));
    invalid(BAD(RENAME ",{\"key\":\"addr\",\"rename_to\":\"address\"}"));
    invalid(BAD("{\"key\":\"a\",\"rename_to\":\"not_declared\"}"));
    invalid(BAD("{\"key\":\"../a\",\"rename_to\":\"address\"}"));
    invalid(BAD("{\"key\":\"a\",\"rename_to\":\"address\",\"extra\":0}"));
    invalid(BAD("{\"key\":\"mode\",\"remap\":[{\"from\":1,\"to\":true}]}"));
    invalid(BAD("{\"key\":\"mode\",\"remap\":[{\"from\":1,\"to\":2},{\"from\":1,\"to\":3}]}"));
    invalid(BAD("{\"key\":\"mode\",\"remap\":[{\"from\":1,\"to\":1}]}"));
    invalid(BAD("{\"key\":\"power\",\"remap\":[]}"));
    invalid(BAD("{\"key\":\"power\",\"delete\":true}"));
    puts("[+] Config schemas, direct upgrade paths, renames, typed non-cascading remaps, conflicts and device isolation.");
    return 0;
}
