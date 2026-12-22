#ifndef REMOTE_PLUGIN_VIEW_H
#define REMOTE_PLUGIN_VIEW_H

/* View mode of remote plugin apps: remote_ui draws the screen an app describes
 * (remote_plugin_view.c has the format). Called by remote_plugin_app.c under its lock. */

#include <stdbool.h>
#include <stddef.h>

/* A new view from the app; texts "@key" from pkg_dir/locale/<lang>.json. False: not a view. */
bool rview_set(const char *pkg_dir, const char *lang, const char *json, size_t len);
void rview_clear(void);
bool rview_active(void);
void rview_draw(void);
/* A key press or repeat: true when the view used it; ev gets the event for the app, or "" */
bool rview_key(int code, char *ev, size_t sz);
/* A tap: 1 used (ev maybe set), -1 the heading's back arrow, 0 not on the view */
int rview_tap(int x, int y, char *ev, size_t sz);

#endif
