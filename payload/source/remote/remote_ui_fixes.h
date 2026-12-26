#ifndef REMOTE_UI_FIXES_H
#define REMOTE_UI_FIXES_H

#include "remote_ui.h"

/* The list of single fixes, the first page of Help (remote_ui_help.c, which holds its lock around
 * every call): "Everything" and, per device of the running activity, its power and its input, with
 * what the device's state says. The Hub makes the list and runs a fix (RF_MSG_FIX_*). */

typedef enum {
    FIXES_STAY,       /* the list, or the wait for it */
    FIXES_EVERYTHING, /* the user picked "Everything", or the Hub does not know the fixes: the whole Help */
    FIXES_CLOSE,
} fixes_next_t;

void fixes_open(const char *act_id, uint64_t now); /* asks the Hub for the list */
fixes_next_t fixes_on_status(const uint8_t *payload, uint64_t now);
fixes_next_t fixes_tick(uint64_t now);
void fixes_move(int rows, uint64_t now);
void fixes_page(int pages, uint64_t now);
fixes_next_t fixes_pick(uint64_t now);             /* the selected row */
fixes_next_t fixes_tap(int x, int y, uint64_t now);
void fixes_render(void);

#endif
