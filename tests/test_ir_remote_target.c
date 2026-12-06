#include "ir_remote_target.h"
#include <assert.h>
#include <stdio.h>

static void check(const char *json, int expected, int expected_slot) {
    cJSON *obj = cJSON_Parse(json);
    assert(obj);
    int slot = -1;
    const char *id = NULL;
    assert(ir_remote_target(obj, &slot, &id) == expected);
    if (expected == 1) assert(slot == expected_slot);
    cJSON_Delete(obj);
}
int main(void) {
    check("{}", 0, 0);
    check("{\"irRemoteSlot\":0,\"irRemoteId\":\"\"}", 1, 0);
    check("{\"irRemoteSlot\":6,\"irRemoteId\":\"ELITE-6\"}", 1, 6);
    check("{\"irRemoteSlot\":\"1\",\"irRemoteId\":\"TOUCH-1\"}", 1, 1);
    check("{\"irRemoteSlot\":7,\"irRemoteId\":\"A\"}", -1, 0);
    check("{\"irRemoteSlot\":1.5,\"irRemoteId\":\"A\"}", -1, 0);
    check("{\"irRemoteSlot\":1,\"irRemoteId\":\"\"}", -1, 0);
    check("{\"irRemoteSlot\":0,\"irRemoteId\":\"A\"}", -1, 0);
    check("{\"irRemoteSlot\":1,\"irRemoteId\":\"../x\"}", -1, 0);
    check("{\"irRemoteSlot\":1}", -1, 0);
    check("{\"irRemoteSlot\":\"1junk\",\"irRemoteId\":\"A\"}", -1, 0);
    puts("PASS: IR handset slot/identity validation");
    return 0;
}
