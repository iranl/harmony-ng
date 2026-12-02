#ifndef HARMONY_BT_PAGES_H
#define HARMONY_BT_PAGES_H

/* HID pages a keyboard-profile host sees: the keyboard (report ID 1), consumer control
 * (media and remote keys, ID 2) and the mouse (ID 3). Chosen per host at pairing and when a
 * connect is requested; the Hub serves the matching SDP record and only sends reports of these
 * pages. A host reads the record at pairing and usually keeps it, so a host shows a new choice
 * only after it pairs again. Pure code: no BTstack calls. */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BT_PAGE_KBD   0x01
#define BT_PAGE_MEDIA 0x02
#define BT_PAGE_MOUSE 0x04
#define BT_PAGES_ALL  (BT_PAGE_KBD | BT_PAGE_MEDIA | BT_PAGE_MOUSE)

/* The keyboard, consumer and mouse collections, in this order (report IDs 1, 2, 3) */
extern const uint8_t hid_descriptor_composite[];
extern const size_t hid_descriptor_composite_len;

/* "kbd+media+mouse" (any order, '+' or ',' between; "keyboard" alone, the old profile name, is
 * every page) to BT_PAGE_* bits; -1 when empty or a name is unknown */
int bt_pages_from_str(const char *s);
/* "kbd+media+mouse" for the bits set; "" for none */
const char *bt_pages_str(uint8_t pages, char *buf, size_t n);
/* The report descriptor with only these pages (IDs unchanged); its length, 0 when it does not fit */
size_t bt_pages_descriptor(uint8_t pages, uint8_t *out, size_t max);
/* Class of device: keyboard and/or pointing device, or a remote control for media only */
uint32_t bt_pages_cod(uint8_t pages);
/* A boot keyboard or boot mouse is offered (HIDBootDevice) */
int bt_pages_boot_device(uint8_t pages);
/* A key of one page as the other page's key of the same meaning; 0 when there is none */
uint16_t bt_pages_kbd_to_consumer(uint8_t keycode);
uint8_t bt_pages_consumer_to_kbd(uint16_t usage);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_BT_PAGES_H */
