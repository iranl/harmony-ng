/* HID report queue (hub_btstack/bt_hid_queue.c): a report the Bluetooth stack refuses is sent
 * later instead of being lost, reports keep their order, a full queue drops a press and never a
 * release, and a closed link clears its queue; a tagged report tells when it was sent or why it
 * was dropped (roadmap 3.3). The stack is a fake that refuses on request. */
#include <stdio.h>
#include <string.h>
#include "bt_hid_queue.h"

static int failed;
#define CHECK(c, name) do { if (c) printf("  PASS %s\n", name); else { printf("  FAIL %s\n", name); failed++; } } while (0)

/* Fake stack */
static int s_refuse;             /* refuse this many sends, then take them */
static int s_refuse_forever;
static uint8_t s_sent[64][16];
static uint16_t s_sent_cid[64];
static int s_nsent;
static int s_requests;

static uint8_t fake_send(uint16_t cid, const uint8_t *report, uint16_t len) {
    if (s_refuse_forever) return 0x57; /* BTSTACK_ACL_BUFFERS_FULL */
    if (s_refuse > 0) {
        s_refuse--;
        return 0x57;
    }
    if (s_nsent < 64) {
        memset(s_sent[s_nsent], 0, 16);
        memcpy(s_sent[s_nsent], report, len);
        s_sent_cid[s_nsent] = cid;
        s_nsent++;
    }
    return 0;
}
static void fake_request(uint16_t cid) { (void)cid; s_requests++; }
static void fake_log(const char *line) { printf("    log: %s\n", line); }
static uint32_t s_done_tag[8];
static int s_done_ok[8];
static char s_done_why[8][16];
static int s_ndone;
static void fake_done(uint32_t tag, int ok, const char *why) {
    if (s_ndone >= 8) return;
    s_done_tag[s_ndone] = tag;
    s_done_ok[s_ndone] = ok;
    snprintf(s_done_why[s_ndone], sizeof(s_done_why[0]), "%s", why ? why : "");
    s_ndone++;
}

static void reset(void) {
    hidq_init(fake_send, fake_request, fake_log);
    s_refuse = 0;
    s_refuse_forever = 0;
    s_nsent = 0;
    s_requests = 0;
}

static const uint8_t PRESS_RIGHT[10] = {0xa1, 0x01, 0, 0, 0x4f, 0, 0, 0, 0, 0};
static const uint8_t PRESS_LEFT[10] = {0xa1, 0x01, 0, 0, 0x50, 0, 0, 0, 0, 0};
static const uint8_t RELEASE[10] = {0xa1, 0x01, 0, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t CONSUMER_RELEASE[4] = {0xa1, 0x02, 0, 0};

static int sent_is(int i, const uint8_t *r, uint16_t len) {
    return i < s_nsent && memcmp(s_sent[i], r, len) == 0;
}

int main(void) {
    const uint16_t SHIELD = 0x0006, TV = 0x0004;
    printf("[-] HID report queue\n");

    reset();
    hidq_send(SHIELD, PRESS_RIGHT, sizeof(PRESS_RIGHT), 1000);
    hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 1100);
    CHECK(s_nsent == 2 && sent_is(0, PRESS_RIGHT, 10) && sent_is(1, RELEASE, 10) && s_requests == 0 &&
          hidq_pending(SHIELD) == 0 && hidq_waits() == 0,
          "free stack: press and release go out at once, nothing waits");

    /* The case that left keys stuck: the stack refuses the release */
    reset();
    hidq_send(SHIELD, PRESS_RIGHT, sizeof(PRESS_RIGHT), 1000);
    s_refuse = 1;
    hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 1100);
    CHECK(s_nsent == 1 && hidq_pending(SHIELD) == 1 && s_requests == 1,
          "refused release waits and a can-send-now notice is asked for");
    hidq_service(SHIELD, 1105);
    CHECK(s_nsent == 2 && sent_is(1, RELEASE, 10) && hidq_pending(SHIELD) == 0,
          "the release goes out on the notice");

    /* Order: a press refused, more keys behind it */
    reset();
    s_refuse = 1;
    hidq_send(SHIELD, PRESS_RIGHT, sizeof(PRESS_RIGHT), 1000);
    hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 1001);
    hidq_send(SHIELD, PRESS_LEFT, sizeof(PRESS_LEFT), 1002);
    hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 1003);
    CHECK(s_nsent == 4 && sent_is(0, PRESS_RIGHT, 10) && sent_is(1, RELEASE, 10) && sent_is(2, PRESS_LEFT, 10) &&
          sent_is(3, RELEASE, 10),
          "reports keep their order: the next send flushes what waits first");

    /* A notice that never comes: the retry timer path sends it */
    reset();
    s_refuse = 3;
    hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 2000);
    CHECK(hidq_pending_any() && hidq_pending(SHIELD) == 1, "release waits while the stack refuses");
    hidq_service_all(2020);
    hidq_service_all(2040);
    CHECK(hidq_pending(SHIELD) == 1, "still waiting while refused (two retries)");
    hidq_service_all(2060);
    CHECK(s_nsent == 1 && sent_is(0, RELEASE, 10) && !hidq_pending_any(), "sent by a retry without any notice");

    /* Hosts are separate: a busy Shield does not hold the TV's reports */
    reset();
    s_refuse = 1;
    hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 3000);
    hidq_send(TV, CONSUMER_RELEASE, sizeof(CONSUMER_RELEASE), 3001);
    CHECK(s_nsent == 1 && s_sent_cid[0] == TV && hidq_pending(SHIELD) == 1 && hidq_pending(TV) == 0,
          "one host waiting does not hold another host's reports");

    /* Full queue: presses go, releases stay */
    reset();
    s_refuse_forever = 1;
    for (int i = 0; i < HIDQ_DEPTH; i++) {
        hidq_send(SHIELD, (i % 2) ? RELEASE : PRESS_RIGHT, 10, 4000 + i);
    }
    hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 4100);
    CHECK(hidq_pending(SHIELD) == HIDQ_DEPTH && hidq_dropped() == 1, "full queue: one report dropped for the new one");
    s_refuse_forever = 0;
    hidq_service(SHIELD, 4200);
    int releases = 0;
    for (int i = 0; i < s_nsent; i++) releases += hidq_is_release(s_sent[i], 10);
    CHECK(s_nsent == HIDQ_DEPTH && releases == HIDQ_DEPTH / 2 + 1 && sent_is(s_nsent - 1, RELEASE, 10),
          "the dropped report was a press: every release went out, the last report is a release");

    /* Closed link: its queue goes */
    reset();
    s_refuse_forever = 1;
    hidq_send(SHIELD, PRESS_RIGHT, sizeof(PRESS_RIGHT), 5000);
    hidq_drop(SHIELD);
    s_refuse_forever = 0;
    hidq_service_all(5100);
    CHECK(s_nsent == 0 && !hidq_pending_any(), "a closed link's waiting reports are dropped, not sent to a later link");

    CHECK(hidq_is_release(RELEASE, 10) && hidq_is_release(CONSUMER_RELEASE, 4) && !hidq_is_release(PRESS_RIGHT, 10),
          "release reports are recognised");

    /* Tags (roadmap 3.3, bt_reply.c): the done callback tells what became of a tagged report */
    printf("[-] tagged reports\n");
    reset();
    hidq_set_done(fake_done);
    s_ndone = 0;
    hidq_send_tagged(SHIELD, PRESS_RIGHT, sizeof(PRESS_RIGHT), 6000, 11);
    CHECK(s_ndone == 1 && s_done_tag[0] == 11 && s_done_ok[0] == 1, "taken at once: done(ok) right away");
    s_refuse = 1;
    hidq_send_tagged(SHIELD, PRESS_LEFT, sizeof(PRESS_LEFT), 6100, 12);
    CHECK(s_ndone == 1, "refused: no done while it waits in the queue");
    hidq_service(SHIELD, 6200);
    CHECK(s_ndone == 2 && s_done_tag[1] == 12 && s_done_ok[1] == 1, "done(ok) when the queue sends it");
    hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 6300);
    CHECK(s_ndone == 2, "an untagged report calls nothing");

    reset();
    s_ndone = 0;
    s_refuse_forever = 1;
    hidq_send_tagged(SHIELD, PRESS_RIGHT, sizeof(PRESS_RIGHT), 7000, 21);
    for (int i = 0; i < HIDQ_DEPTH - 1; i++) hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 7001 + i);
    hidq_send(SHIELD, RELEASE, sizeof(RELEASE), 7100);
    CHECK(s_ndone == 1 && s_done_tag[0] == 21 && s_done_ok[0] == 0 && strcmp(s_done_why[0], "queue_full") == 0,
          "a tagged press dropped from the full queue: done(queue_full)");
    hidq_send_tagged(TV, PRESS_LEFT, sizeof(PRESS_LEFT), 7200, 22);
    hidq_drop(TV);
    CHECK(s_ndone == 2 && s_done_tag[1] == 22 && s_done_ok[1] == 0 && strcmp(s_done_why[1], "link_closed") == 0,
          "the link closed with it waiting: done(link_closed)");
    uint8_t big[HIDQ_REPORT_MAX + 4] = {0xa1, 0x01, 0, 0, 0x4f};
    hidq_send_tagged(SHIELD, big, sizeof(big), 7300, 23);
    CHECK(s_ndone == 3 && s_done_tag[2] == 23 && s_done_ok[2] == 0 && strcmp(s_done_why[2], "refused") == 0,
          "a report too large to queue, refused: done(refused)");
    s_refuse_forever = 0;
    hidq_send_tagged(SHIELD, big, sizeof(big), 7400, 24);
    CHECK(s_ndone == 4 && s_done_tag[3] == 24 && s_done_ok[3] == 1, "one too large to queue, taken: done(ok)");
    hidq_set_done(NULL);

    if (failed) {
        printf("[-] %d check(s) failed\n", failed);
        return 1;
    }
    printf("[+] HID report queue: all checks passed\n");
    return 0;
}
