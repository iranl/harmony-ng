#ifndef HARMONY_BT_SOCKETS_H
#define HARMONY_BT_SOCKETS_H

/* The two local sockets between hub_daemon and hub_btstack, defined once for both programs
 * (docs/API.md 6.9):
 *   HUB_BTSTACK_SOCK   hub_btstack's command socket: hub_daemon's commands (connect_host,
 *                      link_sync, ...)
 *   HUB_BT_REPLY_SOCK  hub_daemon's reply socket: hub_btstack's ACK, NACK, HELLO and link events
 * The key pipe (/tmp/bthid_input) is the third channel, hub_daemon to hub_btstack. */

#ifndef HUB_BTSTACK_SOCK
#define HUB_BTSTACK_SOCK "/tmp/hub_btstack.sock"
#endif
#define HUB_BT_REPLY_SOCK "/tmp/hub_daemon_bt.sock"

#endif
