/* The night window of the Hub's front light (hub_led.h): HH:MM parsing and the window test,
 * including windows that pass midnight. */
#include <stdio.h>

#include "hub_led.h"

static int failures = 0;

static void check(int cond, const char *name) {
    printf("  %s %s\n", cond ? "PASS" : "FAIL", name);
    if (!cond) failures++;
}

int main(void) {
    check(hub_led_hhmm("00:00") == 0, "00:00 is minute 0");
    check(hub_led_hhmm("22:30") == 22 * 60 + 30, "22:30");
    check(hub_led_hhmm("23:59") == 23 * 60 + 59, "23:59");
    check(hub_led_hhmm("24:00") == -1, "24:00 refused");
    check(hub_led_hhmm("12:60") == -1, "12:60 refused");
    check(hub_led_hhmm("7:00") == -1, "7:00 refused (HH:MM)");
    check(hub_led_hhmm("07:00:00") == -1, "seconds refused");
    check(hub_led_hhmm("ab:cd") == -1, "letters refused");
    check(hub_led_hhmm("") == -1 && hub_led_hhmm(NULL) == -1, "empty and NULL refused");

    int s = 22 * 60, e = 7 * 60; /* 22:00 to 07:00, over midnight */
    check(hub_led_in_window(s, e, 22 * 60), "over midnight: the start minute is in");
    check(hub_led_in_window(s, e, 23 * 60 + 59), "over midnight: 23:59 in");
    check(hub_led_in_window(s, e, 0), "over midnight: 00:00 in");
    check(hub_led_in_window(s, e, 6 * 60 + 59), "over midnight: 06:59 in");
    check(!hub_led_in_window(s, e, 7 * 60), "over midnight: the end minute is out");
    check(!hub_led_in_window(s, e, 12 * 60), "over midnight: noon out");
    check(!hub_led_in_window(s, e, 21 * 60 + 59), "over midnight: 21:59 out");

    s = 1 * 60, e = 5 * 60; /* 01:00 to 05:00, the same day */
    check(hub_led_in_window(s, e, 1 * 60) && hub_led_in_window(s, e, 4 * 60 + 59), "same day: 01:00 and 04:59 in");
    check(!hub_led_in_window(s, e, 5 * 60) && !hub_led_in_window(s, e, 0), "same day: 05:00 and 00:00 out");

    check(!hub_led_in_window(600, 600, 600), "start == end: never");
    check(!hub_led_in_window(-1, 600, 0) && !hub_led_in_window(600, -1, 700), "an invalid time: never");

    printf("%s: %d failure(s)\n", failures ? "FAIL" : "OK", failures);
    return failures ? 1 : 0;
}
