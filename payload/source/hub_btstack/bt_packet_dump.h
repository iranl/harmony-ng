#ifndef HARMONY_BT_PACKET_DUMP_H
#define HARMONY_BT_PACKET_DUMP_H

/* ACL fragments can carry ATT notifications or HID output in either direction.
 * The dump runs before input dispatch, so even the first packet after a map
 * replacement must be protected. Keep controller commands and events. */
static void bt_dump_control_packet(uint8_t type, uint8_t in, uint8_t *packet, uint16_t len) {
    if (type != HCI_ACL_DATA_PACKET)
        hci_dump_posix_stdout_get_instance()->log_packet(type, in, packet, len);
}

#endif
