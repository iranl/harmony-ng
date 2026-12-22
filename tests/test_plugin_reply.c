/* plugin_ipc_on_reply(): whoever waits for a plugin's reply is told exactly once: with the reply,
 * without one after PLUGIN_IPC_REPLY_MAX_MS, when 64 later requests need its slot, or when the hub
 * stops; and not at all once the request was taken back. A reply that is only good to know
 * (plugin_ipc_track_spare()) never takes a slot from another. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "cJSON.h"
#include "device_state.h"
#include "plugin_ipc.h"
#include "plugin_mgr.h"

int device_state_report(const cJSON *body, int sender, cJSON **answer) {
    (void)body; (void)sender; (void)answer;
    return 200;
}

static int g_fail;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_fail = 1; } } while (0)

static struct { int n, ok; char reason[PLUGIN_IPC_REASON_MAX]; } g_told[80];
static void told(void *arg, int ok, const char *reason) {
    int i = (int)(size_t)arg;
    g_told[i].n++;
    g_told[i].ok = ok;
    snprintf(g_told[i].reason, sizeof(g_told[i].reason), "%s", reason);
    CHECK(plugin_ipc_check_reply("none", NULL, NULL, 0) == -1); /* no lock of the file is held */
}

static void request(int i, char id[PLUGIN_IPC_REQ_ID_MAX]) {
    memset(&g_told[i], 0, sizeof(g_told[i]));
    plugin_ipc_track_begin();
    CHECK(plugin_ipc_alloc_req("p", "3", "Ok", id, PLUGIN_IPC_REQ_ID_MAX) == 0);
    plugin_ipc_track_end();
    CHECK(plugin_ipc_on_reply(id, told, (void *)(size_t)i) == 0);
}

static void reply(const char *id, const char *rest) {
    struct sockaddr_un sun = {.sun_family = AF_UNIX};
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s/%s", HARMONY_PLUGINS_RUN_DIR, PLUGIN_IPC_SOCK_NAME);
    char msg[256];
    snprintf(msg, sizeof(msg), "{\"id\":\"%s\",%s}", id, rest);
    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    CHECK(sendto(s, msg, strlen(msg), 0, (struct sockaddr *)&sun, sizeof(sun)) == (ssize_t)strlen(msg));
    close(s);
    plugin_ipc_poll();
}

int main(void) {
    char id[PLUGIN_IPC_REQ_ID_MAX], id2[PLUGIN_IPC_REQ_ID_MAX];
    CHECK(plugin_ipc_init() == 0);

    request(1, id);
    request(2, id2);
    reply(id2, "\"ok\":false,\"reason\":\"tv unreachable\"");
    CHECK(g_told[2].n == 1 && g_told[2].ok == 0 && strcmp(g_told[2].reason, "tv unreachable") == 0);
    CHECK(g_told[1].n == 0);
    reply(id, "\"ok\":true");
    CHECK(g_told[1].n == 1 && g_told[1].ok == 1 && !g_told[1].reason[0]);
    reply(id, "\"ok\":false"); /* a second reply */
    CHECK(g_told[1].n == 1);
    CHECK(plugin_ipc_take_back(id) == 0);

    /* no reply */
    request(1, id);
    plugin_ipc_tick();
    CHECK(g_told[1].n == 0);
    usleep(PLUGIN_IPC_REPLY_MAX_MS * 1000 + 20000);
    plugin_ipc_tick();
    CHECK(g_told[1].n == 1 && g_told[1].ok == -1);
    reply(id, "\"ok\":true"); /* too late */
    CHECK(g_told[1].n == 1);

    /* not sent after all */
    request(1, id);
    CHECK(plugin_ipc_take_back(id) == 1);
    reply(id, "\"ok\":true");
    CHECK(g_told[1].n == 0);

    /* a request nobody tracks */
    CHECK(plugin_ipc_alloc_req("p", "3", "Ok", id, sizeof(id)) == 0);
    CHECK(plugin_ipc_on_reply(id, told, NULL) == -1);
    CHECK(plugin_ipc_on_reply("", told, NULL) == -1);

    /* the oldest one gives up its slot */
    for (int i = 0; i < 65; i++) {
        request(i, id);
        usleep(1000);
    }
    CHECK(g_told[0].n == 1 && g_told[0].ok == -1);
    int n = 0;
    for (int i = 1; i < 65; i++) n += g_told[i].n;
    CHECK(n == 0);

    /* one that is only good to know takes a free slot, and none from the others */
    char spare[PLUGIN_IPC_REQ_ID_MAX];
    plugin_ipc_track_spare();
    CHECK(plugin_ipc_alloc_req("p", "3", "Ok", spare, sizeof(spare)) == 0 && spare[0]);
    CHECK(plugin_ipc_on_reply(spare, told, NULL) == -1);
    reply(id, "\"ok\":true"); /* the last one: its slot is free */
    CHECK(g_told[64].n == 1 && g_told[64].ok == 1);
    CHECK(plugin_ipc_alloc_req("p", "3", "Ok", spare, sizeof(spare)) == 0);
    plugin_ipc_track_end();
    CHECK(plugin_ipc_on_reply(spare, told, (void *)(size_t)65) == 0);
    reply(spare, "\"ok\":false,\"reason\":\"no\"");
    CHECK(g_told[65].n == 1 && g_told[65].ok == 0);
    for (int i = 1; i < 64; i++) n += g_told[i].n;
    CHECK(n == 0);

    /* and the hub's stop ends the rest */
    plugin_ipc_shutdown();
    for (int i = 0; i < 64; i++) CHECK(g_told[i].n == 1 && g_told[i].ok == -1);
    printf("[%s] plugin replies\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}
