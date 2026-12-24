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
static unsigned s_seq, s_macro;

/* One scenario: "off@0 =on@2 ?-/-@3": the command off at 0 s, the source says on at 2 s, at 3 s the
 * machine may use no power and no input.
 *   on@T off@T toggle@T <Input>!@T   a command (Input "any!": no entry of "inputs" names it)
 *   undo@T                           the last command did not reach the device
 *   macro@T end@T                    the commands between them are the keys of one macro
 *   =power/input@T                   the source gives this value ("-" unknown)
 *   ^=power@T                        a Bluetooth link: up since T, or down
 *   ?power/input@T                   what the machine may use
 *   ~T@T2                            when a value set aside counts again (~0: nothing is)
 *   #T@T2                            the last power on went out at T (#0: none) */
static int key(const char *w) {
    return strcmp(w, "on") == 0 ? 1 : strcmp(w, "off") == 0 ? 0 : -1;
}
static void play(const char *what, const char *line) {
    char buf[512], *save = NULL;
    int ok = 1;
    s_macro = 0;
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
        } else if (t[0] == '#') {
            long long want = atof(t + 1) > 0 ? 1000000 + (long long)(atof(t + 1) * 1000 + 0.5) : 0;
            if (sr_on_ms(&s_r) != want) {
                printf("      at %s s: a power on at %lld expected, %lld\n", at + 1, want, sr_on_ms(&s_r));
                ok = 0;
            }
        } else if (strcmp(t, "undo") == 0) {
            sr_undo(&s_r, s_seq, &s_s);
        } else if (strcmp(t, "macro") == 0 || strcmp(t, "end") == 0) {
            s_macro = t[0] == 'm' ? s_seq + 1 : 0;
        } else {
            char *mark = strchr(t, '!');
            if (mark) *mark = '\0';
            sr_kind_t kind = mark ? SR_CMD_INPUT : key(t) == 1 ? SR_CMD_ON : key(t) == 0 ? SR_CMD_OFF : SR_CMD_TOGGLE;
            sr_command(&s_r, kind, mark && strcmp(t, "any") != 0 ? sr_input_key(t) : 0, &s_s, now, ++s_seq, s_macro);
        }
    }
    printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fails++;
}

/* whether the last power command found the state late (sr_cmd_t) */
static void late(const char *what, const char *line, int want) {
    char text[160];
    snprintf(text, sizeof(text), "late %d: %s", want, what);
    play(text, line);
    if (s_r.power.late == want) return;
    printf("  FAIL %s\n", text);
    g_fails++;
}

int main(void) {
    printf("[-] what the source says, no command of the Hub\n");
    play("any state counts, however old", "=on/Tv@0 ?on/Tv@1 ?on/Tv@90000 ~0@1");
    play("unknown is unknown", "=-@0 ?-@1");
    play("an input whose power is unknown", "=-/Tv@0 ?-/Tv@1");

    printf("[-] a state older than the command\n");
    play("a state from before a power command: power and input are unknown, for good",
         "=on/Tv@0 off@1 ?-@2 ?-@46 ?-@900 ~0@2");
    play("one read at the same moment too", "=on@1 off@1 ?-@900");

    printf("[-] a command that leads where the state is already: the state still counts\n");
    play("a power on to a device that is on", "=on/Tv@0 on@1 ?on/Tv@1 ?on/Tv@900 ~0@2");
    play("a power off to one that is off", "=off@0 off@1 ?off@2");
    play("the input that is selected", "=on/Tv@0 Tv!@1 ?on/Tv@2 =on/Tv@3 ?on/Tv@3");
    play("another input", "=on/Tv@0 Hdmi!@1 ?on@2");
    play("a second one, after that", "=on@0 on@1 on@2 ?on@3");
    play("not when the state did not count: set aside", "=on@0 off@1 =on@2 on@3 ?-@4 =on@5 ?on@5");
    play("nor when it is unknown", "=-@0 on@1 ?-@2");
    play("the state was late: off after it is set aside, on after that counts", "=on@0 on@1 =off@2 ?-@2 ~46@2 =on@5 ?on@5");
    play("off for 45 s: the device did not go on", "=on@0 on@1 =off@2 ?-@45.9 ?off@46");
    play("the input was late", "=on/Tv@0 Tv!@1 =on/Hdmi@2 ?on@2 =on/Tv@3 ?on/Tv@3");
    play("a toggle after it goes by the state", "=on@0 on@1 toggle@2 =off@3 ?off@3");
    play("undone", "=on@0 on@1 undo@2 ?on@2 #0@2");
    play("it switches nothing on", "=on@0 on@1 #0@2");
    play("the power on before it does", "=off@0 on@1 =on@2 on@3 #1@4 =on@5 #1@6");
    play("unless the state was late", "=on@0 on@1 =off@2 #1@3 =on@4 #1@5");
    late("the state agrees", "=on@0 on@1 =on@2", 0);
    late("the state was late", "=on@0 on@1 =off@2", 1);
    late("and still was, once it is on", "=on@0 on@1 =off@2 =on@3", 1);
    late("two power ons, the off comes after both", "=on@0 on@1 on@2 =off@3 =on@4", 1);
    late("between them", "=on@0 on@1 =off@1.5 on@2 =on@4", 1);
    late("a power on later, after the state has agreed", "=on@0 on@1 =off@2 =on@3 on@60", 0);
    late("a device that was off", "=off@0 on@1 =off@2 =on@3", 0);
    late("also when the source repeats its old on first", "=on@0 on@1 =on@2 =off@3 =on@4", 1);
    play("that off does not count, the on after it does", "=on@0 on@1 =on@2 =off@3 ?-@3 =on@4 ?on@4");
    play("nor does an off that a probe dates before the power on", "=on@0 on@2 =off@1.9 ?-@3 =on@4 ?on@4");
    late("an off much later is a new one", "=on@0 on@1 =on@2 =off@47 =on@48", 0);
    late("a power off after it", "=on@0 on@1 =off@2 off@3", 0);
    play("before an input command only the input is unknown", "=on/Tv@0 Hdmi!@1 ?on@2 ?on@900");

    printf("[-] the table: a state after the command\n");
    play("power off, off: counts", "=on@0 off@1 =off@2 ?off@2 ~0@2");
    play("power off, on: set aside for 45 s", "=on@0 off@1 =on@2 ?-@2 ~46@2 ?-@45.999 ?on@46 ~0@46");
    play("the same on again does not count sooner", "=on@0 off@1 =on@2 =on@20 ?-@20 ?on@46");
    play("power off, off, then on: counts", "=on@0 off@1 =off@2 =on@3 ?on@3");
    play("an off that nobody looked at counts as seen", "=on@0 off@1 =off@2 =on@2.1 ?on@2.1");
    play("power on, off: set aside for 45 s", "=off@0 on@1 =off@2 ?-@3 ?off@46");
    play("power on, on: counts, with its input", "=off@0 on@1 =on/Tv@2 ?on/Tv@2");
    play("input Hdmi, Tv: set aside for 45 s, the power counts", "=on/Tv@0 Hdmi!@1 =on/Tv@2 ?on@2 ~46@2 ?on/Tv@46");
    play("input Hdmi, Hdmi: counts, and Tv after it", "=on/Tv@0 Hdmi!@1 =on/Hdmi@2 ?on/Hdmi@2 =on/Tv@3 ?on/Tv@3");
    play("a toggle, state known before, the same as before: set aside", "=on@0 toggle@1 =on@2 ?-@2 ?on@46");
    play("the other one: counts", "=on@0 toggle@1 =off@2 ?off@2 =on@3 ?on@3");
    play("a toggle, state unknown before, any state: set aside", "=-@0 toggle@1 =on@2 ?-@2 =on@15 ?-@15 ?on@46");
    play("until it changes", "=-@0 toggle@1 =on@2 ?-@2 =off@3 ?off@3");
    play("a toggle while the state is set aside: it takes back the power command before it",
         "=on@0 off@1 =on@2 toggle@3 =on@4 ?on@4 =off@5 ?off@5");
    play("an old value that comes late does not count: two toggles, and the on between them",
         "=off@0 toggle@1 toggle@3 =on@4 ?-@4 ~48@4 =off@5 ?off@5");
    play("also when the first one was sent with the state unknown and the machine knew its way",
         "on@1 toggle@3 =on@4 ?-@4 =off@6 ?off@6");
    play("after a toggle that nobody knows the way of, the next one is not known either",
         "toggle@1 toggle@3 =on@4 ?-@4 =off@5 ?off@5");
    play("a toggle after a power command that the state has confirmed: by the state",
         "=off@0 on@1 =on@2 toggle@3 =on@4 ?-@4 =off@5 ?off@5");
    play("confirmed, and then nothing said: not known", "=off@0 on@1 =on@2 =-@3 toggle@4 =on@5 ?-@5 =off@6 ?off@6");
    play("an input command no entry names: set aside until it changes", "=on/Tv@0 any!@1 =on/Tv@2 ?on@2 =on/Hdmi@3 ?on/Hdmi@3");
    play("or for 45 s", "=on/Tv@0 any!@1 =on/Tv@2 ?on@45.9 ?on/Tv@46");

    printf("[-] where the Hub thinks a toggle leads is no agreement, only what the source says\n");
    play("the source says nothing: unknown, however long", "off@1 toggle@2 ?-@3 =-@4 ?-@4 ?-@900");
    play("then the other value: set aside", "=-@0 off@1 toggle@2 =-@3 =off@4 ?-@4 ~47@4 ?-@46.9 ?off@47");
    play("then the value it leads to: that agrees", "=-@0 off@1 toggle@2 =-@3 =on@4 ?on@4");

    printf("[-] power and input together\n");
    play("while the power is set aside, so is the input", "=on/Tv@0 off@1 =on/Tv@2 ?-@2 ?on/Tv@46");
    play("the input is judged by the last input command", "=on/Tv@0 Hdmi!@1 off@20 on@21 =on/Tv@22 ?on@22 ?on/Tv@46");
    play("the last power command counts, not the one before", "=off@0 on@1 off@20 =on@21 ?-@46 ?on@65");

    printf("[-] a Bluetooth link\n");
    play("up after Sleep: set aside for 45 s", "^=on@0 off@1 ?-@2 ?-@45.9 ?on@46 ~46@2");
    play("down after Sleep, also when the Hub closed it: off", "^=on@0 off@1 ^=-@3 ?off@3 ?off@900");
    play("and up again: on", "^=on@0 off@1 ^=-@3 ^=on@5 ?on@5");
    play("live: a link up since before the wake key is on", "^=on@0 on@1 ?on@1");
    play("down, no power off of the Hub: unknown", "^=on@0 ^=-@3 ?-@3");
    play("off since before the wake key: set aside", "^=off@0 on@1 ?-@2 ?off@46");
    play("down before a toggle, up after it: that is a change", "^=-@0 toggle@1 ?-@1 ^=on@2 ?on@2");
    play("never seen before a toggle, up after it: too", "toggle@1 ^=on@2 ?-@2 ^=-@3 toggle@4 ^=on@5 ?on@5");

    printf("[-] the keys of one macro are one command\n");
    play("a state between two power commands of a macro counts", "=off@0 macro@1 on@1 =on@1.5 on@2 ?on@2 end@2");
    play("without a macro it is older than the second one", "=off@0 on@1 =on@1.5 off@2 ?-@2");
    play("a macro that switches off and on again: the last one counts", "=on@0 macro@1 off@1 =off@2 on@3 ?-@3 =on@4 ?on@4 end@4");
    play("another macro is another command", "=off@0 macro@1 on@1 end@1 =on@1.5 macro@2 off@2 ?-@2 end@2");
    play("an input a key of a macro names, and the keys after it",
         "=on/Tv@0 macro@1 Hdmi!@1 =on/Hdmi@1.5 any!@2 Hdmi!@3 ?on/Hdmi@3 end@3");
    play("the keys on the way to an input: the last one names it", "=on/Tv@0 macro@1 any!@1 =on/Tv@1.5 Hdmi!@2 =on/Tv@3 ?on@3 ~47@3 end@3");

    printf("[-] when the Hub last sent a power on\n");
    play("the power on", "=off@0 on@1 =on@2 #1@3");
    play("a toggle that the state took for one", "toggle@1 =off@2 =on@3 #1@4");
    play("a macro: its last key", "macro@1 on@1 on@4 =on@5 ?on@5 end@5 #4@6");
    play("not after a power off", "on@1 off@2 #0@3");
    play("none", "=on@0 Hdmi!@1 #0@2");
    play("one that did not go out does not count", "on@1 off@2 on@5 undo@6 #0@6");

    printf("[-] a command that did not reach the device\n");
    play("the state from before it counts again", "=on/Tv@0 off@1 undo@2 ?on/Tv@2");
    play("a value that came meanwhile too", "=on@0 off@1 =on@2 ?-@2 undo@3 ?on@3");
    play("the command before it is the last one again", "=on@0 off@1 on@5 undo@6 =on@7 ?-@7 =off@8 ?off@8");
    play("an input command", "=on/Tv@0 Hdmi!@1 undo@2 ?on/Tv@2");
    memset(&s_r, 0, sizeof(s_r));
    s_s = (sr_state_t){.power = 1, .read_ms = 1};
    sr_command(&s_r, SR_CMD_OFF, 0, &s_s, 1000, 7, 0);
    sr_command(&s_r, SR_CMD_ON, 0, &s_s, 2000, 8, 0);
    sr_undo(&s_r, 7, &s_s);
    int ok = s_r.power.seq == 8;
    printf("  %s a late no about an older command changes nothing\n", ok ? "PASS" : "FAIL");
    if (!ok) g_fails++;
    ok = STATE_RULE_ASIDE_MS == 45000 && sr_input_key("") == 0 && sr_input_key("Tv") != sr_input_key("TV");
    printf("  %s 45 s; names are compared as they are written\n", ok ? "PASS" : "FAIL");
    if (!ok) g_fails++;
    printf(g_fails ? "[!] %d check(s) failed\n" : "[+] The rule on old device states: all checks passed\n", g_fails);
    return g_fails != 0;
}
