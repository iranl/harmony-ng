#ifndef HARMONY_STATE_RULE_H
#define HARMONY_STATE_RULE_H

/*
 * Which device state the activity machine may use (docs/ACTIVITY_FSM_DESIGN.md 5.3). A state can be
 * older than the Hub's last command to the device, or still show the old value after it (a player
 * that is polled every 30 s, a probe that needs two failures, a Bluetooth link that stays up for 20 s
 * after Sleep). Such a state counts as unknown for the machine:
 *   - read before the last power command: power and input; before the last input command: input;
 *   - after the command, a value that contradicts it, for STATE_RULE_ASIDE_MS or until the state has
 *     once agreed. When the Hub cannot tell what the command leads to, every value, for that time or
 *     until it changes. While the power is set aside, so is the input.
 * Only what the source says agrees, never what the Hub itself thinks a command did: a source that says
 * nothing has not agreed, and a device without a source has no state here at all.
 * A toggle leads to the opposite of the state, or of what the last power command leads to while the
 * state does not count; the activity machine says itself which way its own go.
 * A Bluetooth link is live: never older than a command.
 * A command that leads where a state that counts already is (a power on to a device that is on) changes
 * nothing: the state still counts (sr_cmd_t.kept). When the source then says the opposite, it was late:
 * the device was not there, and the command did switch it (sr_cmd_t.late). After a power on an "off"
 * says so for STATE_RULE_ASIDE_MS, also when the source has repeated its "on" meanwhile.
 *
 * Pure: the caller holds the lock and gives the time (CLOCK_MONOTONIC ms). device_state.c keeps one
 * state_rule_t per device, in RAM; device_state_view() is what the machine reads.
 */

#include <stdint.h>
#include <string.h>

#ifndef STATE_RULE_ASIDE_MS /* a test may shorten it */
#define STATE_RULE_ASIDE_MS 45000
#endif

/* What the source of a device says. input: sr_input_key(), 0 unknown */
typedef struct {
    int power;         /* 1 on, 0 off, -1 unknown */
    uint32_t input;
    long long read_ms; /* since when it can say so */
    int link;          /* a Bluetooth link: live, whatever read_ms says */
} sr_state_t;

typedef struct {
    long long ms;  /* when it went out, 0: none */
    long long last_ms; /* the last key of its macro, a single command: ms */
    unsigned seq;  /* its number, for sr_undo() */
    uint32_t want; /* what it leads to: a power (SR_OFF, SR_ON) or an input key; 0: cannot tell */
    uint32_t was;  /* cannot tell: the value it is compared with, 0 while none was seen */
    uint8_t done;  /* the state has agreed (or changed) since */
    uint8_t kept;  /* the state said so already: it still counts */
    uint8_t late;  /* it did not: a value read after the command said the opposite */
    long long kept_on_ms; /* kept: sr_on_ms() before it */
} sr_cmd_t;
enum { SR_OFF = 1, SR_ON = 2 };

typedef struct {
    sr_cmd_t power, input;           /* the last ones */
    sr_cmd_t power_was, input_was;   /* those before them */
} state_rule_t;

/* What a command does (state_rule_t's caller finds it out: hw_action.c) */
typedef enum { SR_CMD_NONE = 0, SR_CMD_ON, SR_CMD_OFF, SR_CMD_TOGGLE, SR_CMD_INPUT } sr_kind_t;

/* A key for an input's name (FNV-1a); never 0 for a name. The names of a device's "inputs" and the
 * reported one are spelled alike (device_state.c) */
static inline uint32_t sr_input_key(const char *name) {
    uint32_t h = 2166136261u;
    if (!name || !name[0]) return 0;
    for (; *name; name++) h = (h ^ (unsigned char)*name) * 16777619u;
    return h ? h : 1;
}

static inline uint32_t sr_power_key(int power) { return power < 0 ? 0 : power ? SR_ON : SR_OFF; }

/* The value read after cmd: 1 when it counts, 0 while it is set aside */
static inline int sr_counts(const sr_cmd_t *cmd, long long now) {
    return !cmd->ms || cmd->done || now - cmd->ms >= STATE_RULE_ASIDE_MS;
}

static inline void sr_seen_value(sr_cmd_t *cmd, uint32_t value) {
    if (!cmd->ms || cmd->done || !value) return;
    if (cmd->kept && value != cmd->want) {
        cmd->kept = 0;
        cmd->late = 1;
    }
    if (cmd->want) cmd->done = value == cmd->want;
    else if (!cmd->was) cmd->was = value;
    else cmd->done = value != cmd->was;
}

/* The source gave a value, also the same one again: whether the state has agreed must not depend on
 * somebody reading it at that moment */
static inline void sr_seen(state_rule_t *r, const sr_state_t *s) {
    if (s->link && s->power < 0) { /* down, also when the Hub closed it: that is what a power off leads to */
        if (r->power.want == SR_OFF) r->power.done = 1;
        return;
    }
    if (!s->link && s->power == 0 && r->power.want == SR_ON && r->power.kept && s->read_ms - r->power.ms < STATE_RULE_ASIDE_MS) {
        /* the old "on" can come once more before the "off", and the "off" be dated before the command */
        r->power.kept = r->power.done = 0;
        r->power.late = 1;
    }
    if (!s->link && s->read_ms <= r->power.ms) return;
    sr_seen_value(&r->power, sr_power_key(s->power));
    if (s->read_ms > r->input.ms) sr_seen_value(&r->input, s->input);
}

/* What the machine may use: the power (1, 0, -1 unknown) and the input's key (0 unknown). *until: when
 * a value set aside now counts by the time alone, 0 when nothing is */
static inline int sr_usable(const state_rule_t *r, const sr_state_t *s, long long now, uint32_t *input, long long *until) {
    int power = s->power, power_ok = sr_counts(&r->power, now);
    *input = 0;
    *until = 0;
    if (s->link) {
        if (power < 0 && r->power.ms && r->power.want == SR_OFF && r->power.done) return 0;
    } else if (s->read_ms <= r->power.ms) {
        if (!r->power.kept) return -1;
        power_ok = 1;
    }
    if (!power_ok) {
        if (power >= 0 || s->input) *until = r->power.ms + STATE_RULE_ASIDE_MS;
        return -1;
    }
    if (s->input && (s->read_ms > r->input.ms || r->input.kept)) {
        if (s->read_ms <= r->input.ms || sr_counts(&r->input, now)) *input = s->input;
        else *until = r->input.ms + STATE_RULE_ASIDE_MS;
    }
    return power;
}

/* The last command is of the same macro (whose first one had the number macro, 0: no macro) and leads
 * there already: a state that came after it is not older than the macro's other keys */
static inline int sr_same_macro(const sr_cmd_t *last, uint32_t want, unsigned macro) {
    return macro && last->ms && last->want && (!want || want == last->want) && (int)(last->seq - macro) >= 0;
}

/* When the Hub last switched the device on, or may have (the last key of a macro): 0 after a power off. A
 * power on to a device that was on is none. */
static inline long long sr_on_ms(const state_rule_t *r) {
    return r->power.want == SR_OFF ? 0 : r->power.kept ? r->power.kept_on_ms : r->power.last_ms;
}

/* The last time the Hub switched any device on, or may have: also one without a state source */
typedef struct {
    long long ms, ms_was; /* 0 never */
    unsigned seq;         /* the command's number, for sr_last_on_undo() */
} sr_last_on_t;
static inline void sr_last_on(sr_last_on_t *l, long long now, unsigned seq) {
    l->ms_was = l->ms;
    l->ms = now;
    l->seq = seq;
}
static inline void sr_last_on_undo(sr_last_on_t *l, unsigned seq) {
    if (!seq || l->seq != seq) return;
    l->ms = l->ms_was;
    l->seq = 0;
}

/* A command goes out now (before the send: a device can show its new state while it lasts). s: what
 * the source says now. input: the key of the input it selects, 0 when no entry of "inputs" names the
 * command. seq: its number, for sr_undo(). macro: the number of the first command of the macro it
 * belongs to, 0 none. 0 when it counts with one before it (sr_same_macro()): seq is not used then. */
static inline int sr_command(state_rule_t *r, sr_kind_t kind, uint32_t input, const sr_state_t *s, long long now,
                             unsigned seq, unsigned macro) {
    if (kind == SR_CMD_NONE) return 0;
    sr_cmd_t c;
    uint32_t in;
    long long until;
    int known = sr_usable(r, s, now, &in, &until);
    memset(&c, 0, sizeof(c));
    c.ms = c.last_ms = now;
    c.seq = seq;
    if (kind == SR_CMD_INPUT) {
        if (sr_same_macro(&r->input, input, macro)) return 0;
        c.want = input;
        c.kept = input && in == input;
        if (!input) c.was = s->input;
        r->input_was = r->input;
        r->input = c;
        return 1;
    }
    if (kind == SR_CMD_TOGGLE) {
        if (known >= 0) c.want = known ? SR_OFF : SR_ON;
        else if (r->power.want && !r->power.done) c.want = r->power.want == SR_ON ? SR_OFF : SR_ON;
        else c.was = s->link && s->power < 0 ? SR_OFF : sr_power_key(s->power);
    } else {
        c.want = kind == SR_CMD_ON ? SR_ON : SR_OFF;
        c.kept = known == (kind == SR_CMD_ON);
        c.kept_on_ms = c.kept ? sr_on_ms(r) : 0;
        /* one after the other to a device whose state was late: neither has been seen to arrive */
        c.late = r->power.late && !r->power.done && r->power.want == c.want;
    }
    if (sr_same_macro(&r->power, c.want, macro)) {
        r->power.last_ms = now;
        return 0;
    }
    r->power_was = r->power;
    r->power = c;
    if (s->link) sr_seen(r, s); /* live: what it says now is no older than the command */
    return 1;
}

/* The command with this number did not reach the device: the one before it is the last one again. Not
 * when another one of its kind has gone out since. */
static inline void sr_undo(state_rule_t *r, unsigned seq, const sr_state_t *s) {
    if (!seq) return;
    if (r->power.seq == seq) r->power = r->power_was;
    else if (r->input.seq == seq) r->input = r->input_was;
    else return;
    sr_seen(r, s);
}

#endif /* HARMONY_STATE_RULE_H */
