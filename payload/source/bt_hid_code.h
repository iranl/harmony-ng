#ifndef HARMONY_BT_HID_CODE_H
#define HARMONY_BT_HID_CODE_H

/* The HID codes a saved Bluetooth command carries, read the same way by hub_daemon (hw_action.c)
 * and hub_btstack (bt_hid.c): "HID:<page>:<usage>" and Logitech's "G:HID 16 Bit:()(PP00UUUU)():1". */

#include <stdio.h>
#include <string.h>
#include <strings.h>

/* 1 when code is one hub_btstack can send: its descriptor has a keyboard (0x07) and a consumer
 * (0x0C) page only. 0 for any other code: the command is then sent by its name. Text after the
 * usage is ignored. */
static inline int bt_hid_code_parse(const char *code, unsigned int *page, unsigned int *usage) {
    unsigned int p = 0, u = 0;
    if (!code) return 0;
    if (strncasecmp(code, "HID:", 4) == 0) {
        if (sscanf(code + 4, "%x:%x", &p, &u) != 2) return 0;
    } else if (strncasecmp(code, "G:HID", 5) == 0) {
        /* the first bracket with six or more hex digits: PPUUUU or PP00UUUU */
        const char *open_p = strchr(code, '(');
        while (open_p) {
            const char *close_p = strchr(open_p, ')');
            if (!close_p) return 0;
            size_t len = (size_t)(close_p - open_p - 1);
            char hex[32] = {0};
            unsigned long v = 0;
            if (len >= 6 && len < sizeof(hex)) {
                memcpy(hex, open_p + 1, len);
                if (sscanf(hex, "%lx", &v) == 1) {
                    p = (unsigned int)((v >> 24) & 0xFF ? (v >> 24) & 0xFF : (v >> 16) & 0xFF);
                    u = (unsigned int)(v & 0xFFFF);
                    break;
                }
            }
            open_p = strchr(close_p, '(');
        }
    }
    if (!((p == 0x07 && u > 0 && u <= 0xFF) || (p == 0x0C && u > 0 && u <= 0x3FF))) return 0;
    *page = p;
    *usage = u;
    return 1;
}

#endif /* HARMONY_BT_HID_CODE_H */
