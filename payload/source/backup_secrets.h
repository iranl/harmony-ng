#ifndef BACKUP_SECRETS_H
#define BACKUP_SECRETS_H

#include <stddef.h>
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The secrets of a backup (docs/API.md 9.1 "Secrets"). A secret is described by an entry:
 *   {"section": "devices", "id": "50", "name": "Amplifier", "command": "Mute", "field": "..."}
 * id and name for a device's secret, command for one of its commands, field for a secret inside
 * a section; a section that is left out as a whole (wifi, users, btstack_keys) has none. */

/* The root member of an exported file that lists what was left out. An export with the secrets
 * has no such member. */
#define BACKUP_LEFT_OUT_KEY "secrets_left_out"

/* What an import did with the secrets, arrays of entries: kept (blank in the file, taken from the
 * Hub), missing (left out of the file and not on the Hub: to be entered again) and removed (stored
 * before, in nothing the import wrote) */
struct backup_secrets_report {
    cJSON *kept, *missing, *removed;
};

/* Adds {"section": section} to list */
void backup_secrets_add_section(cJSON *list, const char *section);

/* Blanks the secrets of a devices.json tree (HTTP passwords and tokens, credential headers, the
 * password fields of plugins) and adds each to left_out */
void backup_secrets_strip_devices(cJSON *root, cJSON *left_out);
/* Takes the broker password out of an mqtt.json tree */
void backup_secrets_strip_mqtt(cJSON *mqtt, cJSON *left_out);

/* The tree an import is about to write against the stored one. With left_out (the file was
 * exported without secrets) a blank secret takes the stored value when it is for the same
 * address and user; one that cannot is missing when left_out lists it. Without left_out (NULL)
 * the file is written as it is, and only what goes away is reported. */
void backup_secrets_merge_devices(cJSON *root, const cJSON *stored, const cJSON *left_out,
                                  struct backup_secrets_report *report);
void backup_secrets_merge_mqtt(cJSON *mqtt, const cJSON *stored, const cJSON *left_out,
                               struct backup_secrets_report *report);

/* 1 when a Bluetooth key file (BTstack's TLV format) holds the keys of a paired device */
int backup_secrets_bt_paired(const unsigned char *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* BACKUP_SECRETS_H */
