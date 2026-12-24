#ifndef RF_STEP_STATE_H
#define RF_STEP_STATE_H

#include "rf_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The step a running switch is at, on the remotes' switch screens (RF_MSG_STEP_STATE). hub_daemon
 * writes it to activity_step_file.h ACTIVITY_STEP_FILE; the loop that tells the remotes about the
 * switch itself (activity_sync_worker) reads it. */

/* From that loop, after the start notice: target is the activity the running switch goes to, ""
 * when that is not known (yet). A change goes to every remote that shows steps and was heard lately. */
void rf_step_poll(const char *target);

/* The switch is over, before the remotes are told: its last failure goes out */
void rf_step_end(void);

/* A remote asked for the activity (rf_send_hub_activity_query_reply()).
 * Before the plain answer, which closes its switch screen: as rf_step_end(), for a switch that
 * ended since the loop's last look.
 * After the answer that a switch runs: the step once more, for a lost frame or a remote that woke
 * up; the last failure with it once. */
void rf_step_before_plain_answer(uint8_t slot);
void rf_step_after_switch_answer(uint8_t slot);

typedef struct {
    unsigned long long serial; /* 0: none */
    char activity[32];
    uint8_t state, why;        /* RF_STEP_*, RF_STEP_WHY_* */
    int step, total;
    char device[RF_STEP_DEV_LEN + 1];
    char command[RF_STEP_CMD_LEN + 1];
} rf_step_t;

/* One line of the step file; 0 when it is one. The frame's payload of a step. */
int rf_step_parse(const char *line, rf_step_t *out);
void rf_step_payload(const rf_step_t *s, uint8_t payload[25]);

/* Another file (tests), and all that was sent forgotten */
void rf_step_set_file(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* RF_STEP_STATE_H */
