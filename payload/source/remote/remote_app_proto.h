#ifndef HARMONY_REMOTE_APP_PROTO_H
#define HARMONY_REMOTE_APP_PROTO_H

/* The protocol between remote_ui and an app of a remote plugin (docs/REMOTE_PLUGINS.md, "App
 * runtime"). Plain C, no remote_ui types: the SDK (tools/remote_plugin_sdk/hng_app.h) includes it.
 *
 * remote_ui starts the app with:
 *   fd 3  a SOCK_SEQPACKET socket: one packet is one message, its first byte the type
 *   fd 4  (draw "canvas") the canvas: HNG_CANVAS_BUFFERS images of HNG_SCREEN_W x HNG_SCREEN_H
 *         RGB565 pixels, mmap() it shared, read and write
 *   environment HNG_APP_FD=3, HNG_CANVAS_FD=4, HNG_APP_ID, HNG_DATA_DIR (its own folder, the
 *   working directory), HNG_LANG (en, de, fr, nl, es, it, he), HNG_ENTRY (apps, settings, device,
 *   activity), HNG_ARGS (what the entry passes: a device id, an activity id)
 *   stdout and stderr go to /tmp/rplugin-<id>.log; nothing else is open
 *
 * The app sends HNG_APP_HELLO first, then at least one message every HNG_HEARTBEAT_MS while it
 * is not paused (HNG_APP_PING when it has nothing else to say): remote_ui stops an app that is
 * silent for HNG_HEARTBEAT_TIMEOUT_MS. While paused (screen off) the app is stopped with SIGSTOP
 * right after HNG_UI_PAUSE, and continued before HNG_UI_RESUME. HNG_UI_STOP asks it to exit; it
 * gets SIGTERM, then SIGKILL, HNG_STOP_GRACE_MS later.
 */

#include <stdint.h>

#define HNG_APP_PROTO           1
#define HNG_SCREEN_W            240
#define HNG_SCREEN_H            320
#define HNG_CANVAS_BUFFERS      2
#define HNG_CANVAS_BYTES        (HNG_SCREEN_W * HNG_SCREEN_H * 2 * HNG_CANVAS_BUFFERS)
#define HNG_MSG_MAX             4096   /* the largest message, either way, type byte included */
#define HNG_HEARTBEAT_MS        1000
#define HNG_HEARTBEAT_TIMEOUT_MS 5000
#define HNG_STOP_GRACE_MS       2000
#define HNG_PAUSED_MAX_MS       (10 * 60 * 1000) /* paused longer: stopped */
#define HNG_APP_FD              3
#define HNG_CANVAS_FD           4

/* app -> remote_ui */
#define HNG_APP_HELLO           0x01   /* [1] HNG_APP_PROTO */
#define HNG_APP_FRAME           0x02   /* [1] canvas buffer the app finished drawing (0 or 1) */
#define HNG_APP_HUB             0x03   /* [1..] JSON text: a gateway request to the Hub */
#define HNG_APP_PING            0x04
#define HNG_APP_EXIT            0x05   /* the app is done: remote_ui goes back to where it was */
#define HNG_APP_VIEW            0x06   /* [1..] JSON text: a screen description (draw "view") */

/* remote_ui -> app */
#define HNG_UI_START            0x81   /* [1] proto, [2..3] width, [4..5] height (LE), [6] 1 = RGB565,
                                          [7] 1 = right-to-left language */
#define HNG_UI_KEY              0x82   /* [1] HNG_KEY_*, [2..3] Linux key code, [4..5] Harmony RF code (LE) */
#define HNG_UI_TOUCH            0x83   /* [1] HNG_TOUCH_*, [2..3] x, [4..5] y (LE) */
#define HNG_UI_HUB              0x84   /* [1..] JSON text: a gateway answer or event from the Hub */
#define HNG_UI_PAUSE            0x85
#define HNG_UI_RESUME           0x86   /* the screen was redrawn by remote_ui: send a frame */
#define HNG_UI_STOP             0x87
#define HNG_UI_FRAME_DONE       0x88   /* [1] buffer remote_ui has copied: the app may draw in it again */
#define HNG_UI_VIEW_EVENT       0x89   /* [1..] JSON text: what the user did in a view */

#define HNG_KEY_RELEASE         0
#define HNG_KEY_PRESS           1
#define HNG_KEY_REPEAT          2

#define HNG_TOUCH_UP            0
#define HNG_TOUCH_DOWN          1
#define HNG_TOUCH_MOVE          2

/* RGB565 from 8-bit channels */
#define HNG_RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#endif
