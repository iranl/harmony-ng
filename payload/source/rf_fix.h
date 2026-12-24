#ifndef RF_FIX_H
#define RF_FIX_H

#include "rf_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The single fixes of Help for a remote: an RF_MSG_FIX_REQUEST frame asks for the list, or sends
 * one fix, through the daemon (/api/activity/help, /api/activity/help/fix); the remote gets
 * RF_MSG_FIX_STATUS frames back. */
void rf_fix_request(const rf_frame_t *f);

typedef struct {
    uint8_t flags;    /* RF_FIXF_* */
    char device[9];
    char text[13];    /* the device's name, or the input wanted */
    char on_input[23]; /* an input fix: the input the device is on, "" when that is not known or the wanted one */
} rf_fix_entry_t;

/* The fixes of a GET /api/activity/help answer, in its order, a device's power before its input;
 * returns their number, -1 when it is no such answer (separate for the tests) */
int rf_fix_entries(const cJSON *help, rf_fix_entry_t *out, int max);

#ifdef __cplusplus
}
#endif

#endif /* RF_FIX_H */
