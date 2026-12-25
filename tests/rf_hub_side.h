/* hub_rf's side of a test of the remote (tests/rf_hub_side.c) */
#ifndef RF_HUB_SIDE_H
#define RF_HUB_SIDE_H
#include "rf_proto.h"

void hubside_start(const char *step_file);
/* a switch begins; a step of it, as the orchestrator reports it, goes to the remote in slot 1 */
void hubside_begin(const char *activity);
void hubside_step(const char *activity, int step, const char *result, const char *reason, const char *device,
                  const char *command, unsigned ask_ms);
/* a frame of an If step: "waiting", "decided" (branch: the one that runs), "not_taken" (last: its last step) */
void hubside_if(const char *activity, int step, const char *result, const char *device, const char *branch, int last);
void hubside_asked(void); /* the remote's query was answered: the switch still runs */
/* the daemon's answer of GET /api/activity/help; the running activity is 12 */
void hubside_help(const char *json);
int hubside_fixes(void); /* fixes the daemon was asked to send */
void hubside_no_answer(bool on); /* it takes a fix and does not answer in time */
void hubside_request(const rf_frame_t *f);
int hubside_frames(void);
int hubside_take(rf_frame_t *out, int max);

#endif
