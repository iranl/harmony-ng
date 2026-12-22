/* Real Hub config push: UTF-8 labels, capability gating and language round trips.
 * A mock RF socket ACKs each frame; no hardware is used. */
#undef main
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "rf_config_push.h"
#include "rf_label.h"
#include "rf_spi.h"
#include "rf_state.h"
#include "rf_sync.h"

static char labels[3][256][RF_BUTTON_LABEL_SIZE];
static char names[3][2][RF_NAME_SIZE];
#include "long_command_cases.h"
static int tails[3], command_tails[3];
static FILE *capture;
static int languages[3];
static int s_radio_fd = -1;
static volatile int s_stop;

static void *radio_worker(void *arg) {
    (void)arg;
    uint8_t buf[64];
    while (!s_stop) {
        ssize_t n = recv(s_radio_fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        if (n >= 30 && buf[0] == 0x12) {
            const uint8_t *p = &buf[5];
            int slot = buf[1] & 0x0F;
            if (slot >= 1 && slot <= 2) {
                int tail = buf[3] == RF_MSG_NAME_TAIL_CHUNK && p[0] == RF_CMD_TAIL_KIND;
                if (tail) command_tails[slot]++;
                if (slot == 1 && capture && (tail || buf[3] == RF_MSG_DEVICE_CMD_CHUNK)) {
                    fputc(buf[3], capture);
                    fwrite(p, 1, 25, capture);
                }
                if (buf[3] == RF_MSG_ACTIVITY_LIST_CHUNK) memcpy(names[slot][0], p + 6, 17);
                if (buf[3] == RF_MSG_DEVICE_LIST_CHUNK) memcpy(names[slot][1], p + 7, 16);
                if (buf[3] == RF_MSG_NAME_TAIL_CHUNK && p[0] < 2 && p[2] < RF_NAME_SIZE - 1) {
                    size_t length = RF_NAME_SIZE - 1 - p[2];
                    if (length > 22) length = 22;
                    memcpy(names[slot][p[0]] + p[2], p + 3, length);
                }
            }
            if (slot >= 1 && slot <= 2 && buf[3] == RF_MSG_NAME_TAIL_CHUNK && p[0] == 2) {
                size_t off = p[2];
                if (off < RF_BUTTON_LABEL_SIZE - 1) {
                    size_t n = RF_BUTTON_LABEL_SIZE - 1 - off;
                    if (n > 22) n = 22;
                    memcpy(labels[slot][p[1]] + off, p + 3, n);
                    tails[slot]++;
                }
            }
            if (slot >= 1 && slot <= 2 && buf[3] == RF_MSG_SETTINGS_PUSH) languages[slot] = p[20];
            usleep(1000);
            rf_signal_ack(buf[2] & 0x0F, 0, NULL);
        }
    }
    return NULL;
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) {
        perror(path);
        exit(1);
    }
    fputs(text, f);
    fclose(f);
}

static void run_push(void) {
    s_stop = 0;
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) {
        perror("socketpair");
        exit(1);
    }
    g_rf_fd = sv[0];
    s_radio_fd = sv[1];
    pthread_t th;
    pthread_create(&th, NULL, radio_worker, NULL);
    config_push_worker(NULL);
    s_stop = 1;
    shutdown(sv[0], SHUT_RDWR);
    pthread_join(th, NULL);
    close(sv[0]);
    close(sv[1]);
}

static int s_fail;
#define CHECK(cond, msg)                                                                                     \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            printf("[-] %s\n", msg);                                                                         \
            s_fail = 1;                                                                                      \
        } else                                                                                               \
            printf("[+] %s\n", msg);                                                                         \
    } while (0)

int main(int argc, char **argv) {
    if (argc == 2 && !(capture = fopen(argv[1], "wb"))) return 1;
    write_file("/data/harmony/config/devices.json",
               "{\"devices\": [{\"id\": \"4\", \"name\": \"אבגדהוזחטיכלמנסעפצקר\", \"commands\": " LONG_COMMAND_JSON "}]}");
    write_file(
        "/data/harmony/config/activities.json",
        "{\"activities\": [{\"id\": \"1\", \"name\": \"אבגדהוזחטיכלמנסעפצקר\", \"deviceIds\": [\"4\"]}]}");
    const char *map =
        "{\"activities\": {\"1\": {\"screen_buttons\": ["
        "{\"label\": \"Salon\", \"deviceId\": \"4\", \"command\": \"PowerToggle\"},"
        "{\"label\": \"מצב סרט סאונד עם כפתור ארוך\", \"deviceId\": \"4\", \"command\": \"PowerToggle\"},"
        "{\"label\": \"Odd\", \"icon\": \"no-such-icon.png\", \"deviceId\": \"4\", \"command\": "
        "\"PowerToggle\"},"
        "{\"label\": \"Table\", \"deviceId\": \"4\", \"command\": \"PowerToggle\"}"
        "]}}}";
    write_file("/data/harmony/remote_slot1_map.json", map);
    write_file("/data/harmony/remote_slot2_map.json", map);

    for (int i = 0; i < 2; i++) {
        g_paired_remotes[i].slot = (uint8_t)(i + 1);
        g_paired_remotes[i].active = true;
        g_paired_remotes[i].heard = true; /* both reported their capabilities */
        g_paired_remotes[i].model = REMOTE_MODEL_JUNIPER;
        g_paired_remotes[i].equad_id = RF_EQUAD_JUNIPER;
    }
    g_remote_versions[0].caps = RF_CAP_LONG_NAMES; /* slot 1: new remote */
    g_remote_versions[1].caps = RF_CAP_LONG_NAMES; /* slot 2: older remote */
    g_remote_versions[0].caps |= RF_CAP_BUTTON_LABELS | RF_CAP_DEVICE_CMDS;
    g_remote_versions[0].caps9 = RF_CAP9_DEVICE_ICONS | RF_CAP9_CMD_LABELS;
    g_has_paired_device = true;
    g_remote_slot = 1;
    g_config_version = 7;

    uint8_t settings[25] = {0};
    settings[19] = 6;
    save_remote_config_backup(1, settings);
    run_push();
    if (capture) fclose(capture);
    CHECK(command_tails[1] && !command_tails[2], "only the upgraded remote gets command tails");

    CHECK(!strcmp(names[1][0], "אבגדהוזחטיכלמנסעפצק") && !strcmp(names[1][1], "אבגדהוזחטיכלמנסעפצק"),
          "39-byte activity/device name limit keeps 19 complete Hebrew letters");
    CHECK(languages[1] == 6, "Hub settings push preserves Hebrew language id");
    CHECK(tails[1] >= 2 && tails[2] == 0, "long label fragments only sent to a capable remote");
    int found = 0;
    for (int i = 0; i < 256; i++)
        if (!strcmp(labels[1][i], "מצב סרט סאונד עם כפתור ארוך")) found++;
    CHECK(found == 1, "actual Hub push reconstructs complete multi-frame Hebrew label");
    rf_state_save_version_file(1);
    g_remote_versions[0].caps = 0;
    g_remote_versions[0].caps9 = 0;
    rf_state_load_version_file(1);
    CHECK((g_remote_versions[0].caps & RF_CAP_BUTTON_LABELS) != 0,
          "extended capabilities survive Hub RF restart");
    CHECK(g_remote_versions[0].caps9 & RF_CAP9_CMD_LABELS, "long command support survives Hub RF restart");
    if (s_fail) {
        printf("[-] test_rf_push_hebrew_labels: FAILED\n");
        return 1;
    }
    printf("[+] test_rf_push_hebrew_labels: all checks passed\n");
    return 0;
}
