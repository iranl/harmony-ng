/* bt_pages.c: page names, the descriptor built from the pages (every page equals the composite
 * descriptor hub_btstack registers with hid_device_init, cut at its collections), class of device, key translation */
#include <stdio.h>
#include <string.h>
#include "../payload/source/hub_btstack/bt_pages.c"

#define composite hid_descriptor_composite

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    char buf[32];
    CHECK(bt_pages_from_str("keyboard") == BT_PAGES_ALL, "the old profile name 'keyboard' is every page");
    CHECK(bt_pages_from_str("kbd") == BT_PAGE_KBD && bt_pages_from_str("media") == BT_PAGE_MEDIA && bt_pages_from_str("mouse") == BT_PAGE_MOUSE,
          "single pages");
    CHECK(bt_pages_from_str("mouse+kbd") == (BT_PAGE_KBD | BT_PAGE_MOUSE) && bt_pages_from_str("media,mouse") == (BT_PAGE_MEDIA | BT_PAGE_MOUSE),
          "any order, '+' or ','");
    CHECK(bt_pages_from_str("") < 0 && bt_pages_from_str(NULL) < 0 && bt_pages_from_str("ps3") < 0 && bt_pages_from_str("kbd+") < 0 &&
          bt_pages_from_str("kbdx") < 0 && bt_pages_from_str("+") < 0, "empty, unknown or trailing names are refused");
    CHECK(strcmp(bt_pages_str(BT_PAGES_ALL, buf, sizeof(buf)), "kbd+media+mouse") == 0, "every page: kbd+media+mouse");
    CHECK(strlen(buf) <= 15, "fits the profile file's 15-character token");
    CHECK(strcmp(bt_pages_str(BT_PAGE_MEDIA | BT_PAGE_MOUSE, buf, sizeof(buf)), "media+mouse") == 0, "media+mouse");
    for (int p = 1; p <= BT_PAGES_ALL; p++) {
        if (bt_pages_from_str(bt_pages_str((uint8_t)p, buf, sizeof(buf))) != p) CHECK(0, "round trip of %d", p);
    }
    CHECK(1, "every set of pages reads back as written");

    uint8_t d[256];
    size_t all = bt_pages_descriptor(BT_PAGES_ALL, d, sizeof(d));
    CHECK(all == hid_descriptor_composite_len && memcmp(d, composite, all) == 0, "every page: the composite descriptor, byte for byte");
    CHECK(composite[BT_DESC_KBD_LEN - 1] == 0xc0 && composite[BT_DESC_KBD_LEN] == 0x05 && composite[BT_DESC_KBD_LEN + 1] == 0x0c &&
          composite[BT_DESC_KBD_LEN + BT_DESC_MEDIA_LEN - 1] == 0xc0 && composite[BT_DESC_KBD_LEN + BT_DESC_MEDIA_LEN + 3] == 0x02,
          "the cuts fall on the ends of the keyboard and consumer collections");
    size_t k = bt_pages_descriptor(BT_PAGE_KBD, d, sizeof(d));
    size_t m = bt_pages_descriptor(BT_PAGE_MEDIA, d, sizeof(d));
    size_t ms = bt_pages_descriptor(BT_PAGE_MOUSE, d, sizeof(d));
    CHECK(k + m + ms == all && d[0] == 0x05 && d[1] == 0x01 && d[3] == 0x02, "the parts add up; the mouse part is the mouse");
    bt_pages_descriptor(BT_PAGE_MEDIA | BT_PAGE_MOUSE, d, sizeof(d));
    CHECK(d[7] == 0x02 && memcmp(d, composite + k, m + ms) == 0, "media+mouse: the composite without the keyboard");
    CHECK(bt_pages_descriptor(BT_PAGES_ALL, d, 10) == 0, "too small a buffer: 0");

    CHECK(bt_pages_cod(BT_PAGES_ALL) == 0x0025C0, "every page: keyboard + pointing device (the old class)");
    CHECK(bt_pages_cod(BT_PAGE_KBD) == 0x002540 && bt_pages_cod(BT_PAGE_KBD | BT_PAGE_MEDIA) == 0x002540, "keyboard");
    CHECK(bt_pages_cod(BT_PAGE_MOUSE) == 0x002580, "pointing device");
    CHECK(bt_pages_cod(BT_PAGE_MEDIA) == 0x00250C, "media only: remote control");
    CHECK(bt_pages_boot_device(BT_PAGE_MEDIA) == 0 && bt_pages_boot_device(BT_PAGE_MOUSE) == 1, "boot device only with keyboard or mouse");

    CHECK(bt_pages_kbd_to_consumer(0x52) == 0x42 && bt_pages_kbd_to_consumer(0x28) == 0x41 && bt_pages_kbd_to_consumer(0x29) == 0x224,
          "Up, Enter, Escape as Menu Up, Menu Pick, AC Back");
    CHECK(bt_pages_kbd_to_consumer(0x04) == 0, "a letter has no media key");
    CHECK(bt_pages_consumer_to_kbd(0xE9) == 0x80 && bt_pages_consumer_to_kbd(0x224) == 0x29, "Volume Up, AC Back as keyboard keys");
    CHECK(bt_pages_consumer_to_kbd(0xCD) == 0, "Play/Pause has no keyboard key");

    if (s_fail) return 1;
    printf("[+] test_bt_pages: names, descriptor, class of device, key translation\n");
    return 0;
}
