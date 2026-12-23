/*
 * The rule on old device states (payload/source/state_rule.h, docs/ACTIVITY_FSM_DESIGN.md 5.3): which
 * state the activity machine may use after the Hub's last power and input command. Each scenario is a
 * line of events on a simulated clock and what the machine may use after each.
 */
#include <stdio.h>
#include <stdlib.h>

#include "../payload/source/state_rule.h"

static int g_fails;
static state_rule_t s_r;
static sr_state_t s_s;
static unsigned s_seq;

/* One scenario: "off@0 =on@2 ?-/-@3": the command off at 0 s, the source says on at 2 s, at 3 s the
 * machine may use no power and no input.
 *   on@T off@T toggle@T <Input>!@T   a command (Input "any!": no entry of "inputs" names it)
 *   undo@T                           the last command did not reach the device
 *   =power/input@T                   the source gives this value ("-" unknown)
 *   ^=power@T                        a Bluetooth link: up since T, or down
 *   ?power/input@T                   what the machine may use
 *   ~T@T2                            when a value set aside counts again (~0: nothing is) */
static int key(const char *w) {
    return strcmp(w, "on") == 0 ? 1 : strcmp(w, "off") == 0 ? 0 : -1;
}
static void play(const char *what, const char *line) {
    char buf[512], *save = NULL;
    int ok = 1;
    memset(&s_r, 0, sizeof(s_r));
    s_s = (sr_state_t){.power = -1};
    snprintf(buf, sizeof(buf), "%s", line);
    for (char *t = strtok_r(buf, " ", &save); t; t = strtok_r(NULL, " ", &save)) {
        char *at = strrchr(t, '@');
        long long now = 1000000 + (long long)(atof(at + 1) * 1000 + 0.5);
        *at = '\0';
        char *slash = strchr(t, '/');
        if (slash) *slash = '\0';
        const char *in = slash && strcmp(slash + 1, "-") != 0 ? slash + 1 : "";
        uint32_t input;
        long long until;
        if (t[0] == '=') {
            s_s = (sr_state_t){.power = key(t + 1), .input = sr_input_key(in), .read_ms = now};
            sr_seen(&s_r, &s_s);
        } else if (t[0] == '^') {
            s_s = (sr_state_t){.power = key(t + 2), .read_ms = now, .link = 1};
            sr_seen(&s_r, &s_s);
        } else if (t[0] == '?') {
            int p = sr_usable(&s_r, &s_s, now, &input, &until);
            if (p != key(t + 1) || input != sr_input_key(in)) {
                printf("      at %s s: %s/%s expected, the power is %d, the input %s\n", at + 1, t + 1, in[0] ? in : "-", p,
                       input ? "known" : "unknown");
                ok = 0;
            }
        } else if (t[0] == '~') {
            long long want = atof(t + 1) > 0 ? 1000000 + (long long)(atof(t + 1) * 1000 + 0.5) : 0;
            sr_usable(&s_r, &s_s, now, &input, &until);
            if (until != want) {
                printf("      at %s s: until %lld expected, %lld\n", at + 1, want, until);
                ok = 0;
            }
        } else if (strcmp(t, "undo") == 0) {
            sr_undo(&s_r, s_seq, &s_s);
        } else {
            char *mark = strchr(t, '!');
            if (mark) *mark = '\0';
            sr_kind_t kind = mark ? SR_CMD_INPUT : key(t) == 1 ? SR_CMD_ON : key(t) == 0 ? SR_CMD_OFF : SR_CMD_TOGGLE;
            sr_command(&s_r, kind, mark && strcmp(t, "any") != 0 ? sr_input_key(t) : 0, &s_s, now, ++s_seq);
        }
    }
    printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fails++;
}

int main(void) {
    printf("[-] what the source says, no command of the Hub\n");
    play("any state counts, however old", "=on/Tv@0 ?on/Tv@1 ?on/Tv@90000 ~0@1");
    play("unknown is unknown", "=-@0 ?-@1");
    play("an input whose power is unknown", "=-/Tv@0 ?-/Tv@1");

    printf("[-] a state older than the command\n");
    play("a state from before a power command: power and input are unknown, for good",
         "=on/Tv@0 off@1 ?-@2 ?-@31 ?-@900 ~0@2");
    play("one read at the same moment too", "=on@1 off@1 ?-@900");
    play("one that agrees with the command as well: it was read before it", "=on@0 on@1 ?-@900");
    play("before an input command only the input is unknown", "=on/Tv@0 Hdmi!@1 ?on@2 ?on@900");

    printf("[-] the table: a state after the command\n");
    play("power off, off: counts", "=on@0 off@1 =off@2 ?off@2 ~0@2");
    play("power off, on: set aside for 30 s", "=on@0 off@1 =on@2 ?-@2 ~31@2 ?-@30.999 ?on@31 ~0@31");
    play("the same on again does not count sooner", "=on@0 off@1 =on@2 =on@20 ?-@20 ?on@31");
    play("power off, off, then on: counts", "=on@0 off@1 =off@2 =on@3 ?on@3");
    play("an off that nobody looked at counts as seen", "=on@0 off@1 =off@2 =on@2.1 ?on@2.1");
    play("power on, off: set aside for 30 s", "=off@0 on@1 =off@2 ?-@3 ?off@31");
    play("power on, on: counts, with its input", "=off@0 on@1 =on/Tv@2 ?on/Tv@2");
    play("input Hdmi, Tv: set aside for 30 s, the power counts", "=on/Tv@0 Hdmi!@1 =on/Tv@2 ?on@2 ~31@2 ?on/Tv@31");
    play("input Hdmi, Hdmi: counts, and Tv after it", "=on/Tv@0 Hdmi!@1 =on/Hdmi@2 ?on/Hdmi@2 =on/Tv@3 ?on/Tv@3");
    play("a toggle, state known before, the same as before: set aside", "=on@0 toggle@1 =on@2 ?-@2 ?on@31");
    play("the other one: counts", "=on@0 toggle@1 =off@2 ?off@2 =on@3 ?on@3");
    play("a toggle, state unknown before, any state: set aside", "=-@0 toggle@1 =on@2 ?-@2 =on@15 ?-@15 ?on@31");
    play("until it changes", "=-@0 toggle@1 =on@2 ?-@2 =off@3 ?off@3");
    play("a toggle while the state is set aside: nobody knows what it leads to",
         "=on@0 off@1 =on@2 toggle@3 =on@4 ?-@4 =off@5 ?off@5");
    play("and a value shown before it is no change", "=on@0 off@1 =on@2 toggle@3 =on@4 ?-@32 ?on@33");
    play("an input command no entry names: set aside until it changes", "=on/Tv@0 any!@1 =on/Tv@2 ?on@2 =on/Hdmi@3 ?on/Hdmi@3");
    play("or for 30 s", "=on/Tv@0 any!@1 =on/Tv@2 ?on@30.9 ?on/Tv@31");

    printf("[-] power and input together\n");
    play("while the power is set aside, so is the input", "=on/Tv@0 off@1 =on/Tv@2 ?-@2 ?on/Tv@31");
    play("the input is judged by the last input command", "=on/Tv@0 Hdmi!@1 off@20 on@21 =on/Tv@22 ?on@22 ?on/Tv@31");
    play("the last power command counts, not the one before", "=off@0 on@1 off@20 =on@21 ?-@31 ?on@50");

    printf("[-] a Bluetooth link\n");
    play("up after Sleep: set aside for 30 s", "^=on@0 off@1 ?-@2 ?-@30.9 ?on@31 ~31@2");
    play("down after Sleep, also when the Hub closed it: off", "^=on@0 off@1 ^=-@3 ?off@3 ?off@900");
    play("and up again: on", "^=on@0 off@1 ^=-@3 ^=on@5 ?on@5");
    play("live: a link up since before the wake key is on", "^=on@0 on@1 ?on@1");
    play("down, no power off of the Hub: unknown", "^=on@0 ^=-@3 ?-@3");
    play("off since before the wake key: set aside", "^=off@0 on@1 ?-@2 ?off@31");

    printf("[-] a command that did not reach the device\n");
    play("the state from before it counts again", "=on/Tv@0 off@1 undo@2 ?on/Tv@2");
    play("a value that came meanwhile too", "=on@0 off@1 =on@2 ?-@2 undo@3 ?on@3");
    play("the command before it is the last one again", "=on@0 off@1 on@5 undo@6 =on@7 ?-@7 =off@8 ?off@8");
    play("an input command", "=on/Tv@0 Hdmi!@1 undo@2 ?on/Tv@2");
    memset(&s_r, 0, sizeof(s_r));
    s_s = (sr_state_t){.power = 1, .read_ms = 1};
    sr_command(&s_r, SR_CMD_OFF, 0, &s_s, 1000, 7);
    sr_command(&s_r, SR_CMD_ON, 0, &s_s, 2000, 8);
    sr_undo(&s_r, 7, &s_s);
    int ok = s_r.power.seq == 8;
    printf("  %s a late no about an older command changes nothing\n", ok ? "PASS" : "FAIL");
    if (!ok) g_fails++;
    ok = STATE_RULE_ASIDE_MS == 30000 && sr_input_key("") == 0 && sr_input_key("Tv") != sr_input_key("TV");
    printf("  %s 30 s; names are compared as they are written\n", ok ? "PASS" : "FAIL");
    if (!ok) g_fails++;
    printf(g_fails ? "[!] %d check(s) failed\n" : "[+] The rule on old device states: all checks passed\n", g_fails);
    return g_fails != 0;
}
