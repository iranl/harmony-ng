#ifndef HARMONY_ACTIVITY_STEP_FILE_H
#define HARMONY_ACTIVITY_STEP_FILE_H

/* The step an activity switch is at, for hub_rf (the remotes' switch screen,
 * docs/HARMONY_RF_PROTOCOL.md 5.2). hub_rf follows a switch by the files in /tmp that hub_daemon
 * writes (activity_state, activity_target); this is one more of them, written whole at every step:
 *
 *   serial \t activity \t step \t total \t result \t ask \t device \t command \t reason \n
 *
 * serial: another number at every write, so a step reported twice is seen twice. activity: where
 * the switch goes. result: as in the activity_progress frame (docs/API.md 10.9), "" for a step
 * that sends nothing (a delay, an If step that has decided: only one that waits names its device);
 * a step left out with an error is "failed" here. The steps of a branch that does not run are not
 * reported. ask: 1 while the step waits
 * for the user's answer. A second line of the same form is the last step of this switch that
 * failed, so a failure is not lost when the next step, or the end of the switch, follows at once. */
#define ACTIVITY_STEP_FILE "/tmp/activity_step"

#include "orchestrator.h"

#ifdef __cplusplus
extern "C" {
#endif

/* From the progress callback, with its arguments and orch_progress_frame(). Steps that go on after
 * the switch (tail) are left out: the remote's switch screen is closed by then. */
void activity_step_note(const char *activity_id, orch_state_t state, int step, int total, int step_error,
                        const orch_frame_t *frame);

/* Another file (tests), NULL for ACTIVITY_STEP_FILE */
void activity_step_set_file(const char *path);

/* No switch: removes the file (at the daemon's start) */
void activity_step_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_ACTIVITY_STEP_FILE_H */
