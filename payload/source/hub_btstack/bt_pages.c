#include "bt_pages.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* Every page the Hub offers a keyboard-profile host, one application collection per page
 * (registered whole with hid_device_init: the report IDs stay the same whatever the pages) */
const uint8_t hid_descriptor_composite[] = {
    // Report ID 1: Standard Keyboard
    0x05, 0x01,                    // Usage Page (Generic Desktop)
    0x09, 0x06,                    // Usage (Keyboard)
    0xa1, 0x01,                    // Collection (Application)
    0x85, 0x01,                    //   Report ID (1)
    0x05, 0x07,                    //   Usage Page (Key Codes)
    0x19, 0xe0,                    //   Usage Minimum (Left Control)
    0x29, 0xe7,                    //   Usage Maximum (Right GUI)
    0x15, 0x00,                    //   Logical Minimum (0)
    0x25, 0x01,                    //   Logical Maximum (1)
    0x75, 0x01,                    //   Report Size (1)
    0x95, 0x08,                    //   Report Count (8)
    0x81, 0x02,                    //   Input (Data, Variable, Absolute) - Modifier byte
    0x95, 0x01,                    //   Report Count (1)
    0x75, 0x08,                    //   Report Size (8)
    0x81, 0x03,                    //   Input (Constant, Variable, Absolute) - Reserved byte
    0x95, 0x05,                    //   Report Count (5)
    0x75, 0x01,                    //   Report Size (1)
    0x05, 0x08,                    //   Usage Page (LEDs)
    0x19, 0x01,                    //   Usage Minimum (Num Lock)
    0x29, 0x05,                    //   Usage Maximum (Kana)
    0x91, 0x02,                    //   Output (Data, Variable, Absolute) - LEDs
    0x95, 0x01,                    //   Report Count (1)
    0x75, 0x03,                    //   Report Size (3)
    0x91, 0x03,                    //   Output (Constant, Variable, Absolute) - LED Padding
    0x95, 0x06,                    //   Report Count (6)
    0x75, 0x08,                    //   Report Size (8)
    0x15, 0x00,                    //   Logical Minimum (0)
    0x25, 0xff,                    //   Logical Maximum (255)
    0x05, 0x07,                    //   Usage Page (Key Codes)
    0x19, 0x00,                    //   Usage Minimum (0)
    0x29, 0xff,                    //   Usage Maximum (255)
    0x81, 0x00,                    //   Input (Data, Array) - 6 Keycodes
    0xc0,                          // End Collection (BT_DESC_KBD_LEN bytes up to here)

    // Report ID 2: Consumer Control (Media, Volume, Android TV Nav)
    0x05, 0x0c,                    // Usage Page (Consumer)
    0x09, 0x01,                    // Usage (Consumer Control)
    0xa1, 0x01,                    // Collection (Application)
    0x85, 0x02,                    //   Report ID (2)
    0x15, 0x00,                    //   Logical Minimum (0)
    0x26, 0xff, 0x03,              //   Logical Maximum (1023)
    0x19, 0x00,                    //   Usage Minimum (0)
    0x2a, 0xff, 0x03,              //   Usage Maximum (1023)
    0x75, 0x10,                    //   Report Size (16)
    0x95, 0x01,                    //   Report Count (1)
    0x81, 0x00,                    //   Input (Data, Array) - 16-bit Consumer Code
    0xc0,                          // End Collection (BT_DESC_MEDIA_LEN bytes from the keyboard's end)

    // Report ID 3: Mouse (Buttons + Relative dX, dY + Wheel)
    0x05, 0x01,                    // Usage Page (Generic Desktop)
    0x09, 0x02,                    // Usage (Mouse)
    0xa1, 0x01,                    // Collection (Application)
    0x85, 0x03,                    //   Report ID (3)
    0x09, 0x01,                    //   Usage (Pointer)
    0xa1, 0x00,                    //   Collection (Physical)
    0x05, 0x09,                    //     Usage Page (Button)
    0x19, 0x01,                    //     Usage Minimum (Button 1)
    0x29, 0x03,                    //     Usage Maximum (Button 3: Left, Right, Middle)
    0x15, 0x00,                    //     Logical Minimum (0)
    0x25, 0x01,                    //     Logical Maximum (1)
    0x95, 0x03,                    //     Report Count (3)
    0x75, 0x01,                    //     Report Size (1)
    0x81, 0x02,                    //     Input (Data, Variable, Absolute) - 3 Buttons
    0x95, 0x01,                    //     Report Count (1)
    0x75, 0x05,                    //     Report Size (5)
    0x81, 0x03,                    //     Input (Constant, Variable, Absolute) - Padding
    0x05, 0x01,                    //     Usage Page (Generic Desktop)
    0x09, 0x30,                    //     Usage (X)
    0x09, 0x31,                    //     Usage (Y)
    0x09, 0x38,                    //     Usage (Wheel)
    0x15, 0x81,                    //     Logical Minimum (-127)
    0x25, 0x7f,                    //     Logical Maximum (127)
    0x75, 0x08,                    //     Report Size (8)
    0x95, 0x03,                    //     Report Count (3)
    0x81, 0x06,                    //     Input (Data, Variable, Relative) - dX, dY, Wheel
    0xc0,                          //   End Collection (Physical)
    0xc0                           // End Collection (Application)
};
const size_t hid_descriptor_composite_len = sizeof(hid_descriptor_composite);

#define BT_DESC_KBD_LEN   65
#define BT_DESC_MEDIA_LEN 25

static const struct { uint8_t bit; const char *name; } s_names[] = {
    { BT_PAGE_KBD, "kbd" }, { BT_PAGE_MEDIA, "media" }, { BT_PAGE_MOUSE, "mouse" },
};

int bt_pages_from_str(const char *s) {
    if (!s || !s[0]) return -1;
    if (strcasecmp(s, "keyboard") == 0) return BT_PAGES_ALL;
    int pages = 0;
    while (*s) {
        size_t n = strcspn(s, "+,");
        size_t i;
        for (i = 0; i < sizeof(s_names) / sizeof(s_names[0]); i++) {
            if (strlen(s_names[i].name) == n && strncasecmp(s, s_names[i].name, n) == 0) break;
        }
        if (i == sizeof(s_names) / sizeof(s_names[0])) return -1;
        pages |= s_names[i].bit;
        s += n;
        if (*s && !*++s) return -1; /* a separator with no name after it */
    }
    return pages ? pages : -1;
}

const char *bt_pages_str(uint8_t pages, char *buf, size_t n) {
    size_t used = 0;
    if (!n) return buf;
    buf[0] = 0;
    for (size_t i = 0; i < sizeof(s_names) / sizeof(s_names[0]); i++) {
        if (!(pages & s_names[i].bit)) continue;
        int w = snprintf(buf + used, n - used, "%s%s", used ? "+" : "", s_names[i].name);
        if (w < 0 || (size_t)w >= n - used) break;
        used += (size_t)w;
    }
    return buf;
}

size_t bt_pages_descriptor(uint8_t pages, uint8_t *out, size_t max) {
    const struct { uint8_t bit; size_t off, len; } parts[] = {
        { BT_PAGE_KBD, 0, BT_DESC_KBD_LEN },
        { BT_PAGE_MEDIA, BT_DESC_KBD_LEN, BT_DESC_MEDIA_LEN },
        { BT_PAGE_MOUSE, BT_DESC_KBD_LEN + BT_DESC_MEDIA_LEN, sizeof(hid_descriptor_composite) - BT_DESC_KBD_LEN - BT_DESC_MEDIA_LEN },
    };
    size_t len = 0;
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        if (!(pages & parts[i].bit)) continue;
        if (len + parts[i].len > max) return 0;
        memcpy(out + len, hid_descriptor_composite + parts[i].off, parts[i].len);
        len += parts[i].len;
    }
    return len;
}

uint32_t bt_pages_cod(uint8_t pages) {
    /* 0x2000 limited discoverable, 0x0500 peripheral; minor 0x40 keyboard, 0x80 pointing,
     * 0x0C remote control */
    uint32_t minor = 0;
    if (pages & BT_PAGE_KBD) minor |= 0x40;
    if (pages & BT_PAGE_MOUSE) minor |= 0x80;
    if (!minor) minor = 0x0C;
    return 0x002500 | minor;
}

int bt_pages_boot_device(uint8_t pages) {
    return (pages & (BT_PAGE_KBD | BT_PAGE_MOUSE)) ? 1 : 0;
}

/* Keyboard usage (page 0x07) and consumer usage (page 0x0C) of the same key. Linux (so Android)
 * maps consumer 0x41..0x45 to KEY_SELECT/UP/DOWN/LEFT/RIGHT and 0x224 to KEY_BACK. */
static const struct { uint8_t kbd; uint16_t consumer; } s_key_map[] = {
    { 0x52, 0x0042 }, /* Up */
    { 0x51, 0x0043 }, /* Down */
    { 0x50, 0x0044 }, /* Left */
    { 0x4f, 0x0045 }, /* Right */
    { 0x28, 0x0041 }, /* Enter / Menu Pick */
    { 0x29, 0x0224 }, /* Escape / AC Back */
    { 0x80, 0x00E9 }, /* Volume Up */
    { 0x81, 0x00EA }, /* Volume Down */
    { 0x7F, 0x00E2 }, /* Mute */
};

uint16_t bt_pages_kbd_to_consumer(uint8_t keycode) {
    for (size_t i = 0; i < sizeof(s_key_map) / sizeof(s_key_map[0]); i++) {
        if (s_key_map[i].kbd == keycode) return s_key_map[i].consumer;
    }
    return 0;
}

uint8_t bt_pages_consumer_to_kbd(uint16_t usage) {
    for (size_t i = 0; i < sizeof(s_key_map) / sizeof(s_key_map[0]); i++) {
        if (s_key_map[i].consumer == usage) return s_key_map[i].kbd;
    }
    return 0;
}
