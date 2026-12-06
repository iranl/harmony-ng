#include "remote_local_ir.h"
#include "remote_ui.h"
#include "remote_rf.h"
#include "ir_remote_target.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LOCAL_IR_DIR "/data/local-ir"
static pthread_mutex_t send_lock = PTHREAD_MUTEX_INITIALIZER;
static bool send_busy;

static void *send_frame(void *argument) {
    char *frame = argument;
    char shell_command[192];
    /* frame consists solely of the constant prefix and hex-encoded names. */
    snprintf(shell_command, sizeof(shell_command), LOCAL_IR_DIR "/send < %s", frame);
    int status = system(shell_command);
    if (status != 0) fprintf(stderr, "Local IR send failed (status=%d)\n", status);
    free(frame);
    pthread_mutex_lock(&send_lock);
    send_busy = false;
    pthread_mutex_unlock(&send_lock);
    return NULL;
}

static void hex_name(char *out, const char *name) {
    static const char digits[] = "0123456789abcdef";
    for (; *name; ++name) {
        unsigned char byte = (unsigned char)*name;
        *out++ = digits[byte >> 4];
        *out++ = digits[byte & 15];
    }
    *out = '\0';
}

bool local_ir_device_command(const char *device_id, const char *command) {
    char device[15], name[45], path[128];
    if (!device_id[0] || strlen(device_id) > 7) return false;
    hex_name(device, device_id);
    snprintf(path, sizeof(path), LOCAL_IR_DIR "/devices/%s/enabled", device);
    if (access(path, F_OK) != 0) return false;

    /* Old manually enabled profiles remain usable. New slot-bound profiles must
     * match this handset, even if a directory was copied to another handset. */
    snprintf(path, sizeof(path), LOCAL_IR_DIR "/devices/%s/target.json", device);
    if (access(path, F_OK) == 0) {
        char data[256] = {0};
        FILE *file = fopen(path, "r");
        size_t length = file ? fread(data, 1, sizeof(data) - 1, file) : 0;
        if (file) fclose(file);
        cJSON *target = length && length < sizeof(data) - 1 ? cJSON_Parse(data) : NULL;
        int slot = 0;
        const char *id = NULL;
        bool matches = target && ir_remote_target(target, &slot, &id) == 1 &&
                       slot == g_remote_slot && strcmp(id, g_remote_unit_id) == 0;
        cJSON_Delete(target);
        if (!matches) {
            show_notice("IR handset assignment changed", 2500);
            return true; /* Never silently send from the Hub instead. */
        }
    }

    if (!command[0] || strlen(command) > 22) {
        show_notice("Local IR command unavailable", 2500);
        return true;
    }
    hex_name(name, command);
    snprintf(path, sizeof(path), LOCAL_IR_DIR "/devices/%s/%s.bin", device, name);
    if (access(path, R_OK) != 0 || access(LOCAL_IR_DIR "/send", X_OK) != 0) {
        show_notice("Local IR command unavailable", 2500);
        return true;
    }
    pthread_mutex_lock(&send_lock);
    if (send_busy) {
        pthread_mutex_unlock(&send_lock);
        show_notice("Local IR busy", 1500);
        return true;
    }
    char *frame = strdup(path);
    pthread_t worker;
    send_busy = frame && pthread_create(&worker, NULL, send_frame, frame) == 0;
    bool started = send_busy;
    if (started) pthread_detach(worker);
    else free(frame);
    pthread_mutex_unlock(&send_lock);
    if (!started) show_notice("Local IR could not start", 2500);
    return true;
}
