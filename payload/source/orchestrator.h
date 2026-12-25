#ifndef HARMONY_ORCHESTRATOR_H
#define HARMONY_ORCHESTRATOR_H

#include <stddef.h>
#include <stdint.h>
#include "hw_action.h"
#include "cJSON.h"
#include "step_condition.h"

#define ORCH_MAX_STEPS 128
#define ORCH_POWEROFF_ID "-1"

typedef enum {
    ORCH_STATE_IDLE = 0,
    ORCH_STATE_STARTING,
    ORCH_STATE_RUNNING,
    ORCH_STATE_STOPPING
} orch_state_t;

typedef enum {
    STEP_ACT_DELAY = 0,
    STEP_ACT_IR_PRONTO,
    STEP_ACT_DEVICE_CMD,
    STEP_ACT_BTHID,
    STEP_ACT_SWITCHED,
    STEP_ACT_STOP_SWITCHED,
    STEP_ACT_INPUT_UNAVAILABLE,
    STEP_ACT_IF,         /* decides which of its two branches runs (docs/API.md 4.6c); sends nothing */
    STEP_ACT_INPUT_STAYS /* the place of an input walk that the plan has no command for: the device is on that
                          * input, but a step before it can change that (late_input) */
} step_action_type_t;

/* Who asked for a device-power job (3.13), for its Home Assistant steps (12.1, 12.4): a job is a
 * person's request, not an activity, so its steps go out with the request's origin, and the
 * request's route and broker login decide the refusals, as for a direct command from there.
 * set 0: an activity's step (origin activity, or repair for Help). */
typedef struct {
    uint8_t set;
    uint8_t origin;     /* HA_ORIGIN_API (REST, WebSocket) or HA_ORIGIN_MQTT (ha_command.h) */
    uint8_t route;      /* the request's route (ha_send_ctx_t.route) */
    uint8_t mqtt_login; /* the broker login when asked; over MQTT it counts again when a step goes out */
} orch_caller_t;

typedef struct {
    step_action_type_t type;
    char device_id[32];
    char command_name[64];
    char command_id[32];
    char transport[16];
    char plugin[64];
    char value[33]; /* STEP_VALUE_MAX (step_value.h): the step's fixed value (12.4), "" none */
    union {
        char pronto_hex[512]; /* STEP_ACT_IR_PRONTO */
        step_cond_t cond;     /* STEP_ACT_IF */
    };
    uint8_t ir_ports;
    uint8_t ir_repeats;
    uint32_t delay_ms;
    uint32_t hold_ms; /* STEP_ACT_DEVICE_CMD: the key is held this long (0 = a tap), then the delay */
    char description[128];
    unsigned input_revision; /* generated input commands only */
    int input_end;           /* final command carries the one-based destination */
    uint8_t repair;   /* a Help step (4.11): a Home Assistant command goes out with origin repair */
    uint8_t rerun;    /* a restart's or an Off re-send's step (#534): not a switch, as Help */
    uint8_t if_again; /* a step of Help's or a restart's start sequence: an If step takes the branch it took */
    /* a device-power job's step (3.13) that is a power command of the job's direction: by name,
     * and for a HomeAssistant device by its class (cmd_is_power() in orchestrator_queue.c) */
    uint8_t power_cmd;
    orch_caller_t caller; /* a device-power job's step: who asked for the job */
    /* a step of a device macro the builder sent in place of the macro (orchestrator_queue.c):
     * the steps of one macro share a group (never 0), and go out as the macro runner sends
     * them (g_macro_step); macro_stop: the macro step had stopOnError, and when it cannot be
     * sent the rest of its group is not sent either */
    uint16_t macro_group;
    uint8_t macro_stop;
    /* what the step changes at a device, for a transition that takes over from this one: power_dev
     * is on, or off, once the step went out, or its Bluetooth link is closed (ORCH_DIR_*); "" for
     * any other step. on: the device is up ready_ms after the step went out. */
    char power_dev[32];
    uint8_t power_dir;
    uint8_t power_toggle; /* a toggle, not a discrete power command */
    uint8_t off_again; /* the second send of a power off that went out while the device was starting
                        * (off_again_steps() in orchestrator_queue.c): the device counts as off already */
    uint8_t held; /* a tail step of a power off that waits for the end of its device's warm-up, off_again
                   * too: not part of the start's sequence, so an If step there does not hold it up */
    uint32_t ready_ms;
    uint16_t stop_idx; /* a step of the leaving activity's stop sequence: its place there, from 1 */
    /* the step contract (docs/ACTIVITY_FSM_DESIGN.md 4): STEP_COMPLETE_*, STEP_ON_FAIL_*
     * (step_contract.h); of a macro sent inline, each of its commands has the macro step's */
    uint8_t complete;
    uint8_t on_fail;
    uint8_t retry;   /* ORCH_RETRY_*: whether the command's class allows a second send */
    uint8_t retried; /* how often it was sent again: on_fail retry does not send it a third time */
    uint8_t verify;  /* a verified step: what the device state has to show (STEP_VERIFY_*) */
    uint32_t verify_input; /* sr_input_key() (state_rule.h) */
    uint32_t verify_ms;
    /* the skip table (design 5.3): ORCH_SKIP_*, on the first command of a macro or of an input menu
     * walk for all of it. input_key: the input that is selected then (sr_input_key()) */
    uint8_t skip;
    uint8_t always; /* sent all the same (a discrete command): what goes is the warm-up of a power on */
    uint8_t was_on; /* such a power on went out to a device that the state shows on */
    uint32_t input_key;
    uint8_t input_part; /* a command of a macro that selects input_key: 1, its last command: 2 */
    uint8_t left_out;   /* the device state left it out, also as a part of its macro or menu walk */
    uint8_t start_part; /* a main step of the start part of the plan (orch_seq_t), 0: of the stop part */
    uint32_t plan_ms;   /* a main step's hold and delay as planned, 0 for a marker */
    uint64_t on_ms;     /* then, of a power on: when the Hub last sent the device one, 0 never */
    /* the warm-up a start waits before its own steps: its length is that of the devices that were not
     * on (their power steps' warm_ms), at least the wait's own warm_ms */
    uint8_t warmup;
    uint32_t warm_ms;
    /* An If step and its branches follow each other in the queue, depth first: the If, its then steps, its
     * else steps, each one level deeper. A decision takes the branch that runs one level up, to its If,
     * and leaves the other one out (not_taken): it gives no wait, no event and no frame of its own. */
    uint8_t level;     /* in how many If steps not decided yet the step is */
    uint8_t branch;    /* STEP_BRANCH_*: in which branch of the innermost one */
    uint8_t not_taken;
    uint8_t if_leaf;   /* STEP_ACT_IF that waits: the leaf of cond that it waits for */
    uint8_t if_nr;     /* STEP_ACT_IF: its place in its sequence (struct activity_step), from 1 */
    uint32_t branch_ms[2]; /* on a tail: how long its then and its else steps take, without those of If steps in them */
    /* the first step of an input walk whose begin a step before it can change: the input it goes to, and the one
     * it is planned from (sr_input_key(); 0: that is not known before the step is reached). The machine works the
     * walk out again when the device is on another one then. */
    uint32_t late_input, late_from;
} orch_step_t;

/* orch_step_t.skip: the step is left out when the device state shows its result */
enum {
    ORCH_SKIP_NO = 0,
    ORCH_SKIP_NEVER,      /* a discrete power off: always sent, what follows it is judged after it */
    ORCH_SKIP_ON,         /* a discrete power on, a wake key, or a toggle that is to switch on: it is on */
    ORCH_SKIP_TOGGLE_OFF, /* a toggle that is to switch off: it is off */
    ORCH_SKIP_INPUT       /* it is on, and on that input */
};

/* orch_step_t.retry, from the class of the step's command (design section 6) */
enum {
    ORCH_RETRY_NO = 0, /* a toggle, a step, an action: sent twice it does something else */
    ORCH_RETRY_YES,    /* a discrete power command, an input, a wake key */
    ORCH_RETRY_STATE   /* a power toggle: only when the device state says it did not switch */
};

typedef struct {
    orch_step_t step;
    uint64_t target_time_ms;
    uint32_t relative_offset_ms;
    uint32_t plan_offset_ms; /* the offset it had when its tail got its times: later shifts do not count */
    int anchor_step; /* 1 = Step 1 stop switched, 4 = Step 4 start switched */
    int executed;
    uint64_t began_ms; /* its command first began to go out */
} orch_bg_step_t;

/* A device whose power control is a toggle, which Help asks about instead of sending */
typedef struct {
    char device_id[32];
    char command[64];
} orch_toggle_t;

/* orch_step_t.power_dir */
enum { ORCH_DIR_NONE = 0, ORCH_DIR_ON, ORCH_DIR_OFF, ORCH_DIR_LINK };

/* How a step or a device powers on: not at all, a discrete power on, a toggle */
enum { ORCH_POWER_NONE = 0, ORCH_POWER_ON = 1, ORCH_POWER_TOGGLE = 2 };

/* What Help did with a device's power-on step, from its state (docs/ACTIVITY_FSM_DESIGN.md 10
 * and 5.3) */
typedef enum {
    ORCH_HELP_SENT = 0,    /* sent: a discrete power on without a known "on", a toggle known "off" */
    ORCH_HELP_SKIPPED = 1, /* left out: the state says the device is on */
    ORCH_HELP_ASK = 2      /* a toggle without a known state: left out, the caller asks */
} orch_help_action_t;

typedef struct {
    char device_id[32];
    char command[64];
    char power[8]; /* the device state (docs/API.md 13.5): on, off, unknown; "" without a state source */
    orch_help_action_t action;
} orch_help_device_t;

/* A request to power one device (orch_power_device, POST /api/device-power, roadmap 3.13) */
typedef struct {
    char name[128];
    /* "" or why steps are left out: power_always_on, no_power_commands, already_on, already_off */
    char reason[32];
    /* the device state (docs/API.md 13.5): on, off, unknown; "" without a state source */
    char power_state[8];
    uint32_t duration_ms; /* the steps' delays and holds together; for a running job, the time
                           * it still runs */
    size_t step_count;    /* 0: nothing to send */
    uint32_t warmup_ms;   /* the device's own warm-up at the end of the steps, 0 when none */
    size_t power_steps;   /* the first steps that are the device's power commands and their waits
                           * (before the warm-up and the close of the Bluetooth link) */
    int toggles;          /* one of them is a power toggle, or a macro with one in it */
    int discrete;         /* one of them is a discrete power command that way */
    int state_other;      /* the device state, one that counts, says the device is the other way */
    uint32_t power_on_delay; /* the device's warm-up, also for a power off */
    /* the job that runs the request: a new one ("started"), or, when the device already goes that
     * way in the running job or a job it took over, the running job (running = 1, nothing new is
     * sent). 0: no job. */
    uint32_t job_id;
    int running;
    /* when refused as busy: "activity_switch" (an activity switch or Help, or the commands of one
     * still going out) or "device_power" (another device's job), and that activity or device */
    char busy[16];
    char busy_id[32];
    /* refused (-6): a Home Assistant step the request may not send, as a direct command from its
     * route would be refused (12.1: authentication off, MQTT without a broker login): the
     * sender's result (HW_ERR_HA_*, hw_send_result_http() gives the answer) */
    int refused;
} orch_device_power_info_t;

/* Progress callback for WebSocket broadcasts. step_error: 0, or the negative result of the step
 * the frame reports (its command could not be sent). failed_steps: -1 when the frame does not
 * report it, else the number of steps of the transition that could not be sent (on the
 * "Transition completed" frame). */
typedef void (*orch_progress_cb)(const char *activity_id, orch_state_t state,
                                 int current_step, int total_steps,
                                 const char *step_desc, int step_error, int failed_steps,
                                 void *user_data);

/* What a step's frame says besides the callback's arguments (docs/API.md 10.9) */
typedef struct {
    const char *result;   /* "sent", "acked", "verified", "skipped", "failed", "waiting"; NULL: the step sends nothing */
    const char *complete; /* the step's criterion, "" none */
    const char *reason;   /* "" none */
    uint32_t elapsed_ms;  /* since the step's command began to go out */
    uint32_t ask_ms;      /* the step waits this long at most for orch_step_answer(), 0: no question */
    int tail;             /* a step after a Switched marker: numbered after the main steps */
    const char *device;   /* the step's device id and command, "" none (activity_step_file.h) */
    const char *command;
    /* an If step (docs/API.md 10.9), result "decided" or "not_taken"; NULL for any other step */
    const char *branch;    /* the branch that runs, or for "not_taken" the one that does not */
    const char *condition; /* "true", "false", "unknown" */
    const cJSON *read;     /* the states it was decided by */
    int last_step;         /* "not_taken": the last number of that branch's steps, 0 none */
} orch_frame_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Inside the progress callback: the frame's step fields, NULL when the frame is about no step */
const orch_frame_t *orch_progress_frame(void);

/* The result of a sequence step's command (dcmd_step_fn, device_command.h), from any thread */
void orch_step_result(unsigned token, const char *result, const char *reason);

/* The device states have changed (device_state_set_change_listener()): a verified step may be over */
void orch_state_changed(void);

/* The user's answer to a failed step with "on_fail": "ask": send it again, go on without it, or
 * end the transition. activity: where the transition asked about goes, NULL for whichever runs;
 * step: the number of the step. 0, -3 when no such step waits for an answer. */
typedef enum { ORCH_ANSWER_RETRY, ORCH_ANSWER_SKIP, ORCH_ANSWER_ABORT } orch_answer_t;
int orch_step_answer(const char *activity, int step, orch_answer_t answer);

/* Initialize the orchestrator */
int orch_init(void);

/* Register progress notification callback */
void orch_set_progress_callback(orch_progress_cb cb, void *user_data);

/* Check if an activity transition is currently executing (interlock) */
int orch_is_busy(void);
/* Steps of the last switch or Help still to send, including background steps */
int orch_is_sending(void);

/* No command sent. Returns an HTTP status. NULL reads the estimate, "" forgets it. */
int orch_input_position(const char *id, const char *set, char current[64]);

/* Current activity ID string ("-1" = PowerOff): a per-thread copy, valid until the same
 * thread calls again */
const char *orch_get_current_activity(void);

/* Get current state enum */
orch_state_t orch_get_state(void);

/*
 * Switch activity. A transition that runs is taken over at the next step boundary, the moment the
 * command of its step is out, with a plan built from the devices that are on; until then the request
 * is queued (a later request replaces it; the running transition's own target is not queued). An
 * input menu walk and the commands of a device-power job are never cut. If dry_run != 0, does not execute; populates preview_json with the step list
 * (dry runs are refused while busy).
 * Returns 0 when started (or already in that activity), 1 when queued, -2 when a dry run finds the
 * orchestrator busy, ORCH_ERR_UNKNOWN_ACTIVITY when no activity has that id (nothing is sent or
 * queued; a dry run does not check it), -1 on error.
 */
#define ORCH_ERR_UNKNOWN_ACTIVITY (-4)
/* ... or ORCH_ERR_SEQUENCE when the Hub cannot run a step of the activity's sequences
 * (config_activity_problem()): nothing is sent or queued. Never for a power off. */
#define ORCH_ERR_SEQUENCE (-7)
int orch_switch_activity(const char *target_activity_id, int dry_run,
                         char *preview_json, size_t preview_len);
#define ORCH_SEQUENCE_WHY 192
/* Why ORCH_ERR_SEQUENCE: "startSequence[3]: unknown step type \"Loop\"", "" when there is nothing */
void orch_sequence_problem(const char *activity_id, char *why, size_t len);

/* The branch an If step of an activity's start sequence took, for Help's list: nr is its place in the
 * sequence (struct activity_step.parent), cond its condition. The branch the running activity took, or, when
 * the Hub has not decided it since it started, the one that Help would take now (*kept 0). acts: the activities, loaded
 * by the caller (the machine waits meanwhile). */
struct activity_inventory;
int orch_branch_of(const struct activity_inventory *acts, const char *activity_id, int nr, const step_cond_t *cond, int *kept);

/* Copies the activity id that waits for the next step boundary into buf; returns 1 when there
 * is one, 0 when the queue is empty (buf is then ""). */
int orch_get_queued_activity(char *buf, size_t len);

/* The activity, state, busy, sending and queued request read together, in one hold of the
 * orchestrator's lock. Read one by one, a reader could take "not busy" from the end of one
 * transition and "nothing queued" from the start of the queued one, and report an idle Hub
 * that was about to switch. */
/* A step the user has to know about: it waits for an answer (ask), or it ended its transition
 * (failed), until the next transition or a cancel */
typedef struct {
    enum { ORCH_PROBLEM_NONE = 0, ORCH_PROBLEM_ASK, ORCH_PROBLEM_FAILED } kind;
    char activity[32]; /* where the transition goes, or went */
    int step;          /* the number of its activity_progress frame */
    char device[32];
    char command[64];
    char reason[96];
} orch_problem_t;

typedef struct {
    char activity[32];
    char target[32];  /* where a running transition goes ("-1": a power off); activity when not busy */
    orch_state_t state;
    int busy;
    int sending;
    char queued[32]; /* "" when nothing is queued */
    orch_problem_t problem;
    int parallel;     /* activities may run side by side (orch_set_parallel()) */
    char beside[32];  /* the activity that runs beside the current one, "" none */
} orch_status_t;
void orch_get_status(orch_status_t *st);
/* Adds "running", the ids of the activities that run, the current one first; nothing while
 * activities cannot run side by side (docs/API.md 4.3b) */
void orch_running_json(const orch_status_t *st, cJSON *to);
/* Adds the problem as "ask" or "failed" to the activity's state (docs/API.md 4.3a) */
void orch_problem_json(const orch_problem_t *pr, cJSON *to);

/*
 * Activities side by side (#815, the setting parallel_activities, off by default): two activities that
 * share no device (deviceIds) can run at the same time. The current activity is the selected one: keys
 * and everything else that asks for "the" activity take it. The other one runs beside it.
 * - An activity that shares no device with the running one starts beside it: only its own devices
 *   are switched. It becomes the current one, the other one stays on.
 * - A request for the activity beside selects it: nothing is sent.
 * - An activity that shares a device with a running one replaces that one, as a switch does; the other
 *   stays. With both: both end. With none while two run: the current one is replaced.
 * - A power off ends the current activity, and the one beside becomes current. One more, also while the
 *   first runs, ends that one too; orch_power_off_all() ends both at once.
 * Such a request waits (queued) for the end of a transition of the other activity and of its tail.
 */
void orch_set_parallel(int on);

/*
 * Power off all devices in current activity. While the Hub is already off: nothing (an empty
 * transition, no switch).
 */
int orch_power_off(int dry_run, char *preview_json, size_t preview_len);
/* As orch_power_off; resend_off 1 (an explicit, confirmed request, #534): while the Hub is already
 * off and nothing runs, the discrete power offs of the activities' devices go out again
 * (orch_build_off_resend): no switch, the activity stays Power Off. */
int orch_power_off_ex(int dry_run, int resend_off, char *preview_json, size_t preview_len);

/* Every running activity ends (orch_set_parallel()); as orch_power_off() with one */
int orch_power_off_all(void);

/* Power off, only while the Hub is in act_id or going to it (a Help re-send) with no other
 * activity queued: the check and the start are one step, so a switch that begins at the same
 * moment is not followed by a power off that takes over from it. Returns as orch_power_off(), or -3
 * when the Hub is elsewhere (nothing done). The sleep timer's expiry. */
int orch_power_off_if_in(const char *act_id);

/*
 * Help: re-send the running activity's start sequence as if starting from Power Off. Its power-on
 * steps follow the device state (docs/ACTIVITY_FSM_DESIGN.md 10 and 5.3): a device the state
 * shows on keeps none (toggle or discrete power on); a toggle the state shows off is sent; a
 * toggle without a known state (no state source, or unknown) is left out, since it could turn the
 * device off, and toggles receives it for the caller to ask about. devices (may be NULL) receives
 * one entry per device with a power-on step: its state and what was done. With dry_run, nothing
 * is sent, preview_json gets the steps, and act_id need not be running. Returns 0, -2 if busy,
 * -3 if act_id is not the running activity, -1 on error.
 */
int orch_repair_activity(const char *act_id, int dry_run, orch_toggle_t *toggles, size_t max_toggles,
                         size_t *toggle_count, orch_help_device_t *devices, size_t max_devices,
                         size_t *device_count, char *preview_json, size_t preview_len);

/* The user's answer to Help's question about a device (orch_toggle_t). on 1, "it is on": nothing is
 * sent. on 0: its toggle goes out, with the calling thread's context (g_ha_ctx); returns the result
 * of the send. Either way the machine then knows the device as on, also after a switch that ended on
 * the way; a refusal of the toggle, now or later, leaves it off. */
int orch_help_answer(const char *device_id, const char *command, int on);

/*
 * Restart (#534): run the running activity's start sequence again as if starting from Power Off
 * (the discrete power ons, the warm-up, the inputs, the start steps and their tail), without its
 * stop sequence. Not a switch: the activity stays, the switch count (/tmp/activity_target,
 * /tmp/activity_switches) is not touched, the state goes starting and back to running. A power
 * toggle is left out unless the device state shows the device off (it would switch it off); a
 * discrete power on is always sent. With dry_run, nothing is sent, preview_json gets the steps,
 * and act_id need not be running. Returns 0, -2 if busy (a transition, Help, a restart or a
 * device-power job runs), -3 if act_id is not the running activity (or is Power Off), -1 on error.
 */
int orch_restart_activity(const char *act_id, int dry_run, char *preview_json, size_t preview_len);

/*
 * Power one device on (on = 1) or off with the steps an activity switch would send for it
 * (orch_build_device_power: its power sequence or the fallback commands, the warm-up, the close
 * of a Bluetooth link). The steps run through the main queue in the activity the Hub is in: the
 * activity and the state do not change, and no activity_progress frames are sent for them. An
 * activity switch requested meanwhile waits until the job's commands are out, then takes over its
 * waits (its warm-up counts for the switch).
 * With dry_run nothing is sent, at any time. steps_out (may be NULL) receives the steps as the
 * dry runs list them (the caller deletes it).
 * Returns 0 (queued, or nothing to send: info->step_count 0, info->reason), -5 unknown device,
 * -2 refused: an activity switch or Help runs or its commands are still going out, or another
 * device-power job runs (info->busy, info->busy_id), -6 refused: a Home Assistant step the caller
 * may not send (info->refused; not for a dry run), -1 on error.
 * The caller is the calling thread's Home Assistant context (g_ha_ctx: REST and WebSocket origin
 * api, MQTT origin mqtt with its broker login; none: api): the job's Home Assistant steps go out
 * with it (12.4 origin), not as an activity's.
 */
int orch_power_device(const char *device_id, int on, int dry_run, orch_device_power_info_t *info,
                      cJSON **steps_out);
/* As orch_power_device; use_state 0: the device state leaves no power step out (it is still
 * reported in info). Help's power fix for one device (roadmap 3.8): the user says the device is
 * off, which overrides a state that says on (it can lag the device or be wrong). */
int orch_power_device_ex(const char *device_id, int on, int dry_run, orch_device_power_info_t *info,
                         cJSON **steps_out, int use_state);

/* How the device's own power-on steps (its power-on sequence, else PowerOn, else the toggle)
 * switch it on, for the Help list (roadmap 3.8): ORCH_POWER_TOGGLE when one of them is a toggle,
 * ORCH_POWER_ON when one is a discrete power on, else ORCH_POWER_NONE (orchestrator_queue.h);
 * -1 for an unknown device or on error. inv: the IR inventory already loaded (load_ir_inventory),
 * so the Help list loads it once per request, not once per device */
struct ir_inventory;
int orch_device_power_on_kind_inv(const struct ir_inventory *inv, const char *device_id);

/* Whether the Hub logs in to the broker now (hub_mqtt_broker_has_login): read when each step of
 * a device-power job asked over MQTT goes out, as for a queued MQTT job and a macro. NULL (the
 * unit tests): the login when the job was asked. */
void orch_set_mqtt_login(int (*fn)(void));

/*
 * Directly enqueue a step sequence for execution.
 */
int orch_enqueue_steps(const orch_step_t *steps, size_t count);

/*
 * One pass of the machine: what is due goes out (the calling thread sends it), nothing is waited
 * for. Returns 1 while something is still to be sent, else 0. hub_daemon runs the passes on the
 * machine's own thread (orch_thread_start); a test calls it itself. One caller at a time.
 */
int orch_tick(void);

/*
 * Starts and stops the thread that runs the passes: at the time of each step, and at once after a
 * request. bus_waiting (hub_events_waiting, or NULL) tells how many events wait on the bus: the
 * machine lets the main loop take them before it adds more than the bus' ring holds. The stop waits
 * for the send in progress and leaves no key held (orch_cancel() first: the steps end there).
 * Start returns 0, or -1 when there is no thread.
 */
int orch_thread_start(unsigned (*bus_waiting)(void));
void orch_thread_stop(void);

/*
 * Cancel running sequence immediately. What a transition had switched stays known: the next one is
 * built from the devices that are on.
 */
void orch_cancel(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_ORCHESTRATOR_H */
