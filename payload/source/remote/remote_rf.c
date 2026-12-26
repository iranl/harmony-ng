#include "remote_rf.h"
#include "remote_ui.h"
#include "remote_i18n.h"
#include "remote_power.h"
#include "remote_config.h"
#include "remote_battery.h"
#include "remote_plugin.h"
#include "mono_cond.h"
#include "remote_ir.h"
#include "remote_ha.h"
#include <sys/utsname.h>

/* Each start of pairing gets a generation; a worker ends as soon as a newer start exists, so a
 * stop and a new start within its 1 s sleep no longer leave two workers sending requests */
static volatile unsigned s_pairing_gen;

/* Set by the RF receive thread while it handles a frame of a streamed config push: the frame
 * handlers' own ACKs are dropped, the stream ACK goes out after the frame */
bool g_rf_mute_acks = false;

int rf_send_frame(rf_frame_t *frame) {
    if (g_rf_fd < 0 || !frame) return -1;
    if (g_rf_mute_acks && frame->msg_type == RF_MSG_ACK) return 0;
    uint8_t out[32];
    memset(out, 0, sizeof(out));
    uint8_t slot = (g_remote_slot >= 1 && g_remote_slot <= 15) ? g_remote_slot : 0x01;
    out[0] = 0x20; /* Remote CC2544 uplink Report 0x20 (Device mode) */
    out[1] = g_rf_pm | (slot & 0x0F); /* power mode | pipe (Hub connection) */
    out[2] = 0x12; /* Sub-ID 0x12 */
    out[3] = (slot & 0x0F); /* Host sequence/pipe */
    out[4] = frame->hdr_flag ? frame->hdr_flag : (0x50 | (frame->seq & 0x0F));
    out[5] = frame->msg_type;
    out[6] = frame->flags;
    memcpy(&out[7], frame->payload, 25);

    if (g_log_level >= LOG_LEVEL_DEBUG) {
        printf("[*] RF TX (32 bytes Report 0x20): ");
        for (int i = 0; i < 32; i++) printf("%02X ", out[i]);
        printf("\n");
        fflush(stdout);
    }

    pthread_mutex_lock(&g_rf_write_mutex);
    int ret = write(g_rf_fd, out, 32);
    pthread_mutex_unlock(&g_rf_write_mutex);
    return ret;
}

void rf_send_sync_query(void) {
    if (g_rf_fd < 0) return;
    rf_frame_t f;
    uint8_t payload[25] = {0};
    payload[0] = 0x01; /* activity only */
    rf_build_frame(&f, g_remote_slot, RF_MSG_SYNC_REQUEST, ++g_tx_seq, 0, payload, 1);
    rf_send_frame(&f);
    link_note_query(f.seq, get_monotonic_ms());
    /* Every 800 ms with the screen on: only with debug logging, the log lives in RAM */
    if (g_log_level >= LOG_LEVEL_DEBUG) {
        printf("[*] RF TX SYNC_REQUEST seq=%d slot=%d (byte1=0x%02X)\n", f.seq, f.dev_slot & 0x0F, f.dev_slot);
        fflush(stdout);
    }
}

void rf_send_full_sync_request(void) {
    if (g_rf_fd < 0 || g_is_syncing_config || g_is_ota_updating) return;
    uint64_t now = get_monotonic_ms();
    static uint64_t last_sync_req_ms = 0;
    if (now - last_sync_req_ms < 5000) return;
    last_sync_req_ms = now;

    /* A Hub that restarted may not know this remote's capabilities; it builds the push from them */
    send_version_report_rf();

    rf_frame_t f;
    uint8_t payload[25] = {0};
    payload[0] = 0x02; /* full config */
    rf_build_frame(&f, g_remote_slot, RF_MSG_SYNC_REQUEST, ++g_tx_seq, 0, payload, 1);
    rf_send_frame(&f);
    printf("[*] RF TX FULL_SYNC_REQUEST seq=%d slot=%d (byte1=0x%02X)\n", f.seq, f.dev_slot & 0x0F, f.dev_slot);
    fflush(stdout);
}

/* After rf_wake_for_key() no other re-sync for this long: its caller sends a key frame right
 * behind the re-sync, and a second re-sync written while that frame is still in the CC2544 can
 * drop it. The screen wake that follows the key and, after a suspend, the power thread both ask
 * for a re-sync within these milliseconds; the one for the key already did what they want. */
#define RF_KEY_RESYNC_HOLD_MS 100
static pthread_mutex_t s_resync_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t s_resync_hold_until_ms = 0;

/* The reconnect packet to the CC2544, 5 ms for the chip to take it, then a sync query */
static void rf_resync(void) {
    uint8_t pkt_dongle[10] = {0x12, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    pthread_mutex_lock(&g_rf_write_mutex);
    if (write(g_rf_fd, pkt_dongle, sizeof(pkt_dongle)) < 0) {}
    pthread_mutex_unlock(&g_rf_write_mutex);
    usleep(5000);
    rf_send_sync_query();
}

void rf_wake_and_reconnect(void) {
    /* Re-syncing the CC2544 mid-transfer drops frames, and a sync or OTA proves the link is up */
    if (g_rf_fd < 0 || g_is_syncing_config || g_is_ota_updating) return;
    pthread_mutex_lock(&s_resync_lock);
    bool held = get_monotonic_ms() < s_resync_hold_until_ms;
    pthread_mutex_unlock(&s_resync_lock);
    if (held) return;
    rf_resync();
}

void rf_wake_for_key(void) {
    if (g_rf_fd < 0 || g_is_syncing_config || g_is_ota_updating) return;
    /* The hold starts before the re-sync: a wake from another thread must not land between this
     * re-sync and the key frame either */
    pthread_mutex_lock(&s_resync_lock);
    s_resync_hold_until_ms = get_monotonic_ms() + 5 + RF_KEY_RESYNC_HOLD_MS;
    pthread_mutex_unlock(&s_resync_lock);
    rf_resync();
}

static void *rf_pairing_worker(void *arg) {
    unsigned gen = (unsigned)(uintptr_t)arg;
    int attempts = 0;
    while (g_running && g_pairing_state == 1 && gen == s_pairing_gen && attempts < 30) {
        uint8_t pkt_pair[7] = {0x10, 0xFF, 0x80, 0xB2, 0x01, 0x01, 0x00};
        pthread_mutex_lock(&g_rf_write_mutex);
        if (write(g_rf_fd, pkt_pair, sizeof(pkt_pair)) < 0) {
            perror("write pkt_pair");
        }
        pthread_mutex_unlock(&g_rf_write_mutex);

        sleep(1);
        attempts++;
        if (g_pairing_state != 1 || gen != s_pairing_gen) break;

        uint8_t q_hub[7] = {0x10, 0xFF, 0x83, 0xB5, 0x20, 0x00, 0x00};
        pthread_mutex_lock(&g_rf_write_mutex);
        if (write(g_rf_fd, q_hub, sizeof(q_hub)) < 0) {}
        pthread_mutex_unlock(&g_rf_write_mutex);
    }
    if (g_pairing_state == 1 && gen == s_pairing_gen) {
        printf("[-] Pairing timed out after 30s\n");
        g_pairing_state = 3;
        render_screen();
    }
    return NULL;
}

int rf_open_device(const char *path, int tries) {
    for (int i = 0; i < tries; i++) {
        if (i) usleep(100000);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            g_rf_open_errno = 0;
            if (i) printf("[+] %s opened after %d tries\n", path, i + 1);
            return fd;
        }
        g_rf_open_errno = errno;
    }
    printf("[-] Failed to open %s in %d tries: %s (errno %d)\n", path, tries, strerror(g_rf_open_errno), g_rf_open_errno);
    return -1;
}

static uint64_t s_info_query_ms; /* the last rf_query_device_info() */

void rf_retry_device_info(uint64_t now_ms) {
    if (g_rf_fd < 0 || now_ms - s_info_query_ms < 2000) return;
    if (g_remote_own_addr[0] || g_remote_own_addr[1] || g_remote_own_addr[2] || g_remote_own_addr[3]) return;
    rf_query_device_info();
}

void rf_query_device_info(void) {
    if (g_rf_fd < 0) return;
    s_info_query_ms = get_monotonic_ms();
    uint8_t q_own[7] = {0x10, 0xFF, 0x83, 0xB5, 0x03, 0x00, 0x00};
    pthread_mutex_lock(&g_rf_write_mutex);
    if (write(g_rf_fd, q_own, sizeof(q_own)) < 0) {}
    pthread_mutex_unlock(&g_rf_write_mutex);
    usleep(10000);
    uint8_t q_hub[7] = {0x10, 0xFF, 0x83, 0xB5, 0x20, 0x00, 0x00};
    pthread_mutex_lock(&g_rf_write_mutex);
    if (write(g_rf_fd, q_hub, sizeof(q_hub)) < 0) {}
    pthread_mutex_unlock(&g_rf_write_mutex);
}

void rf_start_pairing(void) {
    if (g_rf_fd < 0) {
        printf("[-] Cannot start pairing: RF device is not open\n");
        show_notice(tr(STR_NOTICE_RF_UNAVAILABLE), 2500);
        return;
    }
    g_pairing_state = 1;
    g_rf_link_connected = false;

    printf("[*] Initiating RF Pairing to Hub...\n");
    pthread_t th;
    unsigned gen = ++s_pairing_gen;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 128 * 1024);
    int th_rc = pthread_create(&th, &attr, rf_pairing_worker, (void *)(uintptr_t)gen);
    pthread_attr_destroy(&attr);
    if (th_rc == 0) {
        pthread_detach(th);
    } else {
        /* No worker: "pairing" would hold back the sync queries and suspends for good */
        printf("[-] Pairing could not start: no thread\n");
        g_pairing_state = 3;
    }
    fflush(stdout);
}

void rf_stop_pairing(void) {
    if (g_rf_fd < 0) return;
    printf("[*] Stopping pairing mode on Remote...\n");
    uint8_t pkt_close[7] = {0x10, 0xFF, 0x80, 0xB2, 0x02, 0x00, 0x00};
    pthread_mutex_lock(&g_rf_write_mutex);
    if (write(g_rf_fd, pkt_close, sizeof(pkt_close)) < 0) {}
    pthread_mutex_unlock(&g_rf_write_mutex);
    g_pairing_state = 0;
    render_screen();
}

/* The Hub address this remote was last unpaired from. The CC2544 does not always take the zeroed
 * pipe entries (cc2544_clear_bonding()): it then goes on reporting the old Hub, and the pairing
 * screen took that for a pairing and offered "Unpair" in place of "Start pairing". */
static uint8_t s_unpaired_hub_addr[4];

bool rf_hub_addr_is_stale(const uint8_t addr[4]) {
    static const uint8_t none[4];
    if (memcmp(s_unpaired_hub_addr, none, 4) == 0) return false;
    /* paired again, possibly with the same Hub: the address is the live one */
    if (g_rf_link_connected || g_pairing_state == 2) return false;
    return memcmp(s_unpaired_hub_addr, addr, 4) == 0;
}

void rf_forget_unpaired_hub(void) {
    memset(s_unpaired_hub_addr, 0, sizeof(s_unpaired_hub_addr));
}

static void rf_write_logged(const uint8_t *pkt, size_t len, const char *what) {
    if (write(g_rf_fd, pkt, len) < 0)
        printf("[-] RF clear: %s write failed: %s\n", what, strerror(errno));
}

/* Clears still to check: set by cc2544_clear_bonding(), counted down by rf_note_pipe20_reply() */
static int s_clear_checks;
/* The Hub the clear takes out (0: not known); only that address in a reply means it did not take */
static uint8_t s_clear_hub[4];

/* The CC2544 has no unpair command (its 80 B2 takes only 01, start pairing). The pipes are NV
 * records written in test mode (80 D0 01): 82 B5 20 / 82 B5 30 with zeros, then 80 D0 00 reloads
 * them. The radio answers each write (10 FF 82 B5 2n 00 00). A write that did not reach it left
 * the old Hub in place: the next pairing failed with 10 FF 8F 80 B2 04 for 30 s, and the old
 * link came back after it. So pipe 0x20 is read back after each clear. */
static void cc2544_clear_once(void) {
    static const uint8_t enter_test[7] = {0x10, 0xFF, 0x80, 0xD0, 0x01, 0x00, 0x00};
    static const uint8_t clr_pipe20[20] = {0x11, 0xFF, 0x82, 0xB5, 0x20, 0};
    static const uint8_t clr_pipe30[20] = {0x11, 0xFF, 0x82, 0xB5, 0x30, 0};
    static const uint8_t exit_test[7] = {0x10, 0xFF, 0x80, 0xD0, 0x00, 0x00, 0x00};
    static const uint8_t q_hub[7] = {0x10, 0xFF, 0x83, 0xB5, 0x20, 0x00, 0x00};

    pthread_mutex_lock(&g_rf_write_mutex);
    rf_write_logged(enter_test, sizeof(enter_test), "test mode on");
    usleep(50000);
    rf_write_logged(clr_pipe20, sizeof(clr_pipe20), "pipe 0x20");
    usleep(50000);
    rf_write_logged(clr_pipe30, sizeof(clr_pipe30), "pipe 0x30");
    usleep(50000);
    rf_write_logged(exit_test, sizeof(exit_test), "test mode off");
    usleep(50000);
    rf_write_logged(q_hub, sizeof(q_hub), "pipe 0x20 read");
    pthread_mutex_unlock(&g_rf_write_mutex);
}

void cc2544_clear_bonding(void) {
    if (g_rf_fd < 0) return;
    printf("[*] Entering test mode and clearing CC2544 stored device pipes...\n");
    memcpy(s_clear_hub, g_paired_hub_addr, sizeof(s_clear_hub));
    __atomic_store_n(&s_clear_checks, 3, __ATOMIC_SEQ_CST);
    cc2544_clear_once();
}

static void *clear_again_worker(void *arg) {
    (void)arg;
    cc2544_clear_once();
    return NULL;
}

void rf_note_pipe20_reply(const uint8_t addr[4]) {
    int left = __atomic_load_n(&s_clear_checks, __ATOMIC_SEQ_CST);
    if (left <= 0) return;
    if (!(addr[0] | addr[1] | addr[2] | addr[3])) {
        __atomic_store_n(&s_clear_checks, 0, __ATOMIC_SEQ_CST);
        printf("[+] CC2544 stored pipes cleared (read back)\n");
        return;
    }
    /* a pairing since, or another Hub: a new pairing, nothing to clear */
    if (g_pairing_state == 1 || g_pairing_state == 2 || memcmp(addr, s_clear_hub, 4) != 0) {
        __atomic_store_n(&s_clear_checks, 0, __ATOMIC_SEQ_CST);
        return;
    }
    left = __atomic_sub_fetch(&s_clear_checks, 1, __ATOMIC_SEQ_CST);
    if (left <= 0 || g_rf_fd < 0) {
        printf("[-] CC2544 still holds Hub %02X%02X%02X%02X after 3 clears\n", addr[0], addr[1], addr[2], addr[3]);
        return;
    }
    printf("[*] CC2544 still holds Hub %02X%02X%02X%02X after a clear: clearing again\n", addr[0], addr[1], addr[2], addr[3]);
    /* not on the receive thread, which calls this: the clear takes 200 ms */
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    if (pthread_create(&th, &attr, clear_again_worker, NULL) != 0) {
        printf("[-] CC2544 clear not repeated: no thread\n");
        __atomic_store_n(&s_clear_checks, 0, __ATOMIC_SEQ_CST);
    }
    pthread_attr_destroy(&attr);
}

void rf_perform_unpair_cleanup(bool notify_hub) {
    if (g_rf_fd < 0) return;

    if (notify_hub) {
        rf_frame_t unpair_f;
        memset(&unpair_f, 0, sizeof(unpair_f));
        unpair_f.report_id = 0x20;
        unpair_f.sub_id = 0x12;
        unpair_f.msg_type = RF_MSG_UNPAIR_NOTIFY;
        unpair_f.hdr_flag = 0x50 | (g_tx_seq & 0x0F);
        unpair_f.seq = g_tx_seq++;
        rf_send_frame(&unpair_f);
        usleep(30000);
    }

    g_pairing_state = 0;
    g_rf_link_connected = false;

    cc2544_clear_bonding();

    unlink(RF_CONFIG_FILE);
    unlink(ACTIVITY_JSON_FILE);

    g_has_hub_config = false;
    g_activity_count = 0;
    g_rf_activity_count = 0;
    g_rf_device_count = 0;
    g_rf_dev_cmd_count = 0;
    g_rf_button_count = 0;
    memset(g_activities, 0, sizeof(g_activities));
    memset(g_rf_activities, 0, sizeof(g_rf_activities));
    memset(g_rf_devices, 0, sizeof(g_rf_devices));
    memset(g_rf_buttons, 0, sizeof(g_rf_buttons));
    if (g_paired_hub_addr[0] || g_paired_hub_addr[1] || g_paired_hub_addr[2] || g_paired_hub_addr[3])
        memcpy(s_unpaired_hub_addr, g_paired_hub_addr, sizeof(s_unpaired_hub_addr));
    memset(g_paired_hub_addr, 0, sizeof(g_paired_hub_addr));
    g_active_activity_id[0] = '\0';
    g_active_activity_name[0] = '\0';
    g_config_version = 0;
    g_unpair_confirm_active = false;
    /* A progress bar still running would put its target screen over "Not paired" when it ends */
    g_is_switching_activity = false;
    g_current_view = VIEW_NOT_PAIRED;

    printf("[+] Remote unpairing & bonding removal complete. Ready to pair to new hub.\n");
    render_screen();
}

void rf_unpair(void) {
    rf_perform_unpair_cleanup(true);
}

static pthread_mutex_t s_key_ack_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_key_ack_cv;
static int s_key_ack_init = 0;
static bool s_key_ack_waiting = false;
static uint8_t s_key_ack_seq = 0;
static bool s_key_ack_got = false;
/* The retry of a key frame is not waited for: its acknowledgement only ends the send indicator */
static bool s_key_ack_retry = false;

void remote_rf_note_key_ack(uint8_t seq) {
    bool retry_acked = false;
    pthread_mutex_lock(&s_key_ack_lock);
    if (s_key_ack_waiting && ((seq ^ s_key_ack_seq) & 0x0F) == 0) { /* a frame carries 4 bits of it */
        s_key_ack_got = true;
        pthread_cond_signal(&s_key_ack_cv);
        if (s_key_ack_retry) {
            retry_acked = true;
            s_key_ack_retry = false;
            s_key_ack_waiting = false;
        }
    }
    pthread_mutex_unlock(&s_key_ack_lock);
    if (retry_acked) link_tx_acked(get_monotonic_ms());
}

void rf_send_button_event(uint16_t key_code, int value) {
    if (key_code == 0 || g_rf_fd < 0) return;
    if (value < 0 || value > 2) return;
    if (value == 1) remote_ha_command_follows(-1); /* a hold comes from the repeat thread, after its press */

    const char *short_name = rf_short_button_name(key_code);
    uint8_t state = (value == 1) ? 0x01 : ((value == 2) ? 0x02 : 0x00);

    rf_frame_t f;
    uint8_t payload[25] = {0};
    payload[0] = (uint8_t)(key_code >> 8);
    payload[1] = (uint8_t)(key_code & 0xFF);
    payload[2] = state;
    strncpy((char *)&payload[3], short_name, 16);

    const char *dev_ctx = "";
    if (g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev >= 0 && g_browse_dev < g_rf_device_count) {
        dev_ctx = g_rf_devices[g_browse_dev].id;
        strncpy((char *)&payload[20], dev_ctx, 5);
    }

    /* Key event counter (rf_proto.h RF_KEY_COUNTER_OFF): one step per key frame, never reset
     * while remote_ui runs (a resume from suspend keeps it). Key frames are sent once and not
     * acknowledged; the Hub counts the gaps. The number and the write stay under one lock: the
     * main loop sends presses and releases, the repeat thread sends holds, and two frames
     * written out of order would be counted as lost. */
    static pthread_mutex_t s_key_lock = PTHREAD_MUTEX_INITIALIZER;

    static uint8_t s_key_counter = 0;
    /* a key the IR config binds goes out from the remote's emitter now; the frame tells the Hub
     * (RF_FLAG_IR_SENT), which then sends only its own outputs of the command */
    uint8_t ir_flags = remote_ir_key(key_code, value);
    bool want_ack = g_key_ack_enabled && g_rf_link_connected && (value == 1 || value == 0);
    pthread_mutex_lock(&s_key_lock);
    s_key_counter = rf_key_counter_next(s_key_counter);
    uint8_t counter = s_key_counter;
    payload[RF_KEY_COUNTER_OFF] = counter;
    uint8_t seq = ++g_tx_seq;
    rf_build_frame(&f, g_remote_slot, RF_MSG_BUTTON_PRESS, seq, (uint8_t)((want_ack ? RF_FLAG_ACK_REQ : 0) | ir_flags),
                   payload, sizeof(payload));
    if (want_ack) {
        pthread_mutex_lock(&s_key_ack_lock);
        if (!s_key_ack_init) { mono_cond_init(&s_key_ack_cv); s_key_ack_init = 1; }
        s_key_ack_seq = seq;
        s_key_ack_got = false;
        s_key_ack_retry = false;
        s_key_ack_waiting = true;
        pthread_mutex_unlock(&s_key_ack_lock);
    }
    /* The bars light now; the UI loop draws them, the frame doesn't wait for that */
    link_tx_sent(value, want_ack, get_monotonic_ms());
    rf_send_frame(&f);
    if (want_ack) {
        pthread_mutex_lock(&s_key_ack_lock);
        struct timespec dl = mono_deadline(LINK_TX_ACK_MS);
        while (!s_key_ack_got) {
            if (pthread_cond_timedwait(&s_key_ack_cv, &s_key_ack_lock, &dl) == ETIMEDOUT) break;
        }
        bool got = s_key_ack_got;
        /* Still waiting for the retry's acknowledgement, without blocking: remote_rf_note_key_ack().
           A retry that is never acknowledged leaves s_key_ack_waiting set until the next key frame
           resets it; harmless, as an ACK that matches then only ends the send indicator. */
        s_key_ack_waiting = !got;
        s_key_ack_retry = !got;
        pthread_mutex_unlock(&s_key_ack_lock);
        if (got) {
            link_tx_acked(get_monotonic_ms());
        } else {
            rf_send_frame(&f); /* 1 retry with same seq and RF_KEY_COUNTER_OFF */
            /* the retry's wait starts once it is out: rf_send_frame() can wait for the write lock
               (a sync or OTA chunk). An ACK that came during the send already ended the wait, and
               this does nothing then. */
            link_tx_ack_retry(get_monotonic_ms());
        }
    }
    pthread_mutex_unlock(&s_key_lock);

    printf("[*] RF TX BUTTON_PRESS: 0x%04X %s %s dev=%s #%u\n", key_code,
           state == 0x01 ? "press" : (state == 0x02 ? "hold" : "release"), short_name, dev_ctx[0] ? dev_ctx : "none",
           counter);
}

void rf_send_activity_request(const char *act_id, uint8_t flags) {
    if (g_rf_fd < 0) return;
    remote_ha_command_follows(-1);

    rf_frame_t f;
    uint8_t payload[25] = {0};
    strncpy((char *)payload, act_id, 12);
    payload[RF_ACT_REQ_FLAGS_OFF] = flags;
    rf_build_frame(&f, g_remote_slot, RF_MSG_ACTIVITY_REQUEST, ++g_tx_seq, 0, payload, RF_ACT_REQ_FLAGS_OFF + 1);

    rf_send_frame(&f);

    printf("[*] RF TX ACTIVITY_REQUEST: %s%s\n", act_id,
           (flags & RF_ACT_REQ_RESTART) ? " (restart)" : (flags & RF_ACT_REQ_RESEND_OFF) ? " (resend off)" : "");
}

void rf_send_activity_start(const char *act_id) {
    rf_send_activity_request(act_id, 0);
}

void rf_send_help_request(const char *act_id) {
    if (g_rf_fd < 0) return;
    rf_frame_t f;
    uint8_t payload[25] = {0};
    strncpy((char *)payload, act_id, 12);
    rf_build_frame(&f, g_remote_slot, RF_MSG_HELP_REQUEST, ++g_tx_seq, 0, payload, 12);
    rf_send_frame(&f);
    printf("[*] RF TX HELP_REQUEST: %s\n", act_id);
}

void rf_send_help_answer(const char *dev_id, bool on) {
    if (g_rf_fd < 0) return;
    rf_frame_t f;
    uint8_t payload[25] = {0};
    payload[0] = on ? 1 : 0;
    strncpy((char *)&payload[1], dev_id, 8);
    rf_build_frame(&f, g_remote_slot, RF_MSG_HELP_ANSWER, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 9);
    rf_send_frame(&f);
    printf("[*] RF TX HELP_ANSWER: %s is %s\n", dev_id, on ? "on" : "off");
}

void rf_send_fix_request(uint8_t op, const char *act_id, const char *dev_id, uint8_t nr) {
    if (g_rf_fd < 0) return;
    rf_frame_t f;
    uint8_t payload[25] = {0};
    payload[0] = op;
    strncpy((char *)&payload[1], act_id, 12);
    strncpy((char *)&payload[13], dev_id, 8);
    payload[21] = nr;
    rf_build_frame(&f, g_remote_slot, RF_MSG_FIX_REQUEST, ++g_tx_seq, 0, payload, 22);
    rf_send_frame(&f);
    printf("[*] RF TX FIX_REQUEST: op=%u act=%s dev=%s nr=%u\n", op, act_id, dev_id, nr);
}

void rf_send_sleep_request(const char *act_id, uint16_t minutes) {
    if (g_rf_fd < 0) return;
    rf_frame_t f;
    uint8_t payload[25] = {0};
    payload[0] = (uint8_t)(minutes & 0xFF);
    payload[1] = (uint8_t)(minutes >> 8);
    strncpy((char *)&payload[2], act_id, 12);
    rf_build_frame(&f, g_remote_slot, RF_MSG_SLEEP_REQUEST, ++g_tx_seq, 0, payload, 14);
    rf_send_frame(&f);
    if (minutes == RF_SLEEP_QUERY) printf("[*] RF TX SLEEP_REQUEST: state (%s)\n", act_id);
    else printf("[*] RF TX SLEEP_REQUEST: %u min (%s)\n", (unsigned)minutes, act_id);
}

static void send_act_btn_press(const char *act_id, uint8_t btn_idx, const char *label, uint8_t cmd_flags) {
    if (g_rf_fd < 0) return;
    if (!(cmd_flags & (RF_CMD_FLAG_HOLD | RF_CMD_FLAG_RELEASE))) remote_ha_command_follows(-1);
    rf_frame_t f;
    uint8_t payload[25] = {0};
    strncpy((char *)&payload[0], act_id, 10);
    payload[10] = btn_idx;
    strncpy((char *)&payload[11], label, 12);
    payload[23] = cmd_flags;
    int ir_value = (cmd_flags & RF_CMD_FLAG_PRESS) ? 1 : (cmd_flags & RF_CMD_FLAG_HOLD) ? 2 :
                   (cmd_flags & RF_CMD_FLAG_RELEASE) ? 0 : -1;
    uint8_t ir_flags = remote_ir_screen_button(act_id, btn_idx, (cmd_flags & RF_CMD_FLAG_FAVORITE) != 0, ir_value);
    rf_build_frame(&f, g_remote_slot, RF_MSG_DEVICE_CMD_REQUEST, ++g_tx_seq, (uint8_t)(0x01 | ir_flags), payload,
                   sizeof(payload));
    /* Flag 0x01 here only says that payload[23] holds the command flags: the Hub sends no ACK */
    int value = (cmd_flags & RF_CMD_FLAG_PRESS) ? 1 : (cmd_flags & RF_CMD_FLAG_HOLD) ? 2 :
                (cmd_flags & RF_CMD_FLAG_RELEASE) ? 0 : -1;
    link_tx_sent(value, false, get_monotonic_ms());
    rf_send_frame(&f);
    printf("[*] RF TX %s: act=%s idx=%d label=%s\n",
           (cmd_flags & RF_CMD_FLAG_FAVORITE) ? "FAV_BTN" : "SCREEN_BTN", act_id, btn_idx, label);
}

void rf_send_screen_button_action(const char *act_id, uint8_t btn_idx, const char *label, bool is_fav, uint8_t action_flag) {
    uint8_t flags = (uint8_t)((is_fav ? RF_CMD_FLAG_FAVORITE : 0) | action_flag);
    send_act_btn_press(act_id, btn_idx, label, flags);
}

void rf_send_screen_button_press(const char *act_id, uint8_t btn_idx, const char *label) {
    send_act_btn_press(act_id, btn_idx, label, 0);
}

void rf_send_favorite_button_press(const char *act_id, uint8_t btn_idx, const char *label) {
    send_act_btn_press(act_id, btn_idx, label, RF_CMD_FLAG_FAVORITE);
}

/* The Hub waits only for devices it powers on: a device the leaving activity uses is on already */
static bool device_on_in_activity(const char *act_id, uint8_t dev_idx) {
    if (!act_id || strcmp(act_id, "-1") == 0) return false;
    for (int a = 0; a < g_rf_activity_count; a++) {
        if (strcmp(g_rf_activities[a].id, act_id) != 0) continue;
        for (int k = 0; k < g_rf_activities[a].dev_count; k++) {
            if (g_rf_activities[a].devs[k] == dev_idx) return true;
        }
        return false;
    }
    return false;
}

int build_combined_activity_sequence(const char *from_id, const char *to_id,
                                    rf_act_step_t *out_steps, int max_steps,
                                    uint32_t *out_total_ms) {
    int count = 0;
    uint32_t total = 0;

    if (from_id && from_id[0] && (!to_id || strcmp(from_id, to_id) != 0)) {
        int found_stop = 0;
        for (int i = 0; i < g_rf_step_count && count < max_steps; i++) {
            if (strcmp(g_rf_steps[i].act_id, from_id) == 0 && (g_rf_steps[i].step_idx & 0x80)) {
                if (strcasecmp(g_rf_steps[i].name, "Switched") == 0 ||
                    strcasecmp(g_rf_steps[i].name, "Activity switched") == 0) {
                    /* Handover point in leaving activity: tail steps run in background */
                    found_stop = 1;
                    break;
                }
                out_steps[count] = g_rf_steps[i];
                if (strncmp(out_steps[count].name, "Power Off O", 11) == 0 ||
                    strcmp(out_steps[count].name, "Power Off Old") == 0) {
                    strncpy(out_steps[count].name, "Stop old act", sizeof(out_steps[count].name) - 1);
                }
                total += out_steps[count].delay_ms;
                count++;
                found_stop = 1;
            }
        }
        if (!found_stop && count < max_steps && strcmp(from_id, "-1") != 0) {
            /* the callers' arrays are not zeroed: terminate what is copied */
            strncpy(out_steps[count].act_id, from_id, sizeof(out_steps[count].act_id) - 1);
            out_steps[count].act_id[sizeof(out_steps[count].act_id) - 1] = '\0';
            out_steps[count].step_idx = 0x80;
            out_steps[count].delay_ms = 1500;
            strncpy(out_steps[count].name, "Stop old act", sizeof(out_steps[count].name) - 1);
            out_steps[count].name[sizeof(out_steps[count].name) - 1] = '\0';
            total += 1500;
            count++;
        }
    }

    if (to_id && to_id[0]) {
        int found_start = 0;
        int found_switched = 0;
        bool warm_done = false;
        for (int i = 0; i < g_rf_step_count && count < max_steps; i++) {
            if (strcmp(g_rf_steps[i].act_id, to_id) == 0 && !(g_rf_steps[i].step_idx & 0x80)) {
                found_start = 1;
                if (g_rf_steps[i].warm_dev) {
                    /* One Warmup step: the longest of the devices that are off before the switch */
                    if (warm_done) continue;
                    warm_done = true;
                    int best = -1;
                    for (int w = i; w < g_rf_step_count; w++) {
                        if (!g_rf_steps[w].warm_dev || strcmp(g_rf_steps[w].act_id, to_id) != 0) continue;
                        if (device_on_in_activity(from_id, (uint8_t)(g_rf_steps[w].warm_dev - 1))) continue;
                        if (best < 0 || g_rf_steps[w].delay_ms > g_rf_steps[best].delay_ms) best = w;
                    }
                    if (best < 0) continue;
                    out_steps[count] = g_rf_steps[best];
                    total += out_steps[count].delay_ms;
                    count++;
                    continue;
                }
                if (strcasecmp(g_rf_steps[i].name, "Switched") == 0 ||
                    strcasecmp(g_rf_steps[i].name, "Activity switched") == 0) {
                    out_steps[count] = g_rf_steps[i];
                    strncpy(out_steps[count].name, "Activity switched", sizeof(out_steps[count].name) - 1);
                    out_steps[count].delay_ms = 0;
                    count++;
                    found_switched = 1;
                    break;
                }
                out_steps[count] = g_rf_steps[i];
                total += out_steps[count].delay_ms;
                count++;
            }
        }
        if (found_start && !found_switched && count < max_steps) {
            strncpy(out_steps[count].act_id, to_id, sizeof(out_steps[count].act_id) - 1);
            out_steps[count].act_id[sizeof(out_steps[count].act_id) - 1] = '\0';
            out_steps[count].step_idx = (uint8_t)count;
            out_steps[count].delay_ms = 0;
            strncpy(out_steps[count].name, "Activity switched", sizeof(out_steps[count].name) - 1);
            out_steps[count].name[sizeof(out_steps[count].name) - 1] = '\0';
            count++;
        }
    }

    if (total < 1500) total = 2000;
    if (out_total_ms) *out_total_ms = total;
    return count;
}

void send_battery_status_rf(void) {
    if (g_rf_fd < 0) return;
    read_remote_battery();
    rf_frame_t f;
    uint8_t payload[25] = {0};
    payload[0] = g_battery_info.percent;
    payload[1] = g_battery_info.charging;
    payload[2] = (uint8_t)(g_battery_info.voltage_mv & 0xFF);
    payload[3] = (uint8_t)((g_battery_info.voltage_mv >> 8) & 0xFF);
    rf_build_frame(&f, g_remote_slot, RF_MSG_BATTERY_STATUS, ++g_tx_seq, 0, payload, 4);
    rf_send_frame(&f);
    printf("[*] Sent Battery Status over RF: %d%%, chg=%d, %umV\n",
           g_battery_info.percent, g_battery_info.charging, g_battery_info.voltage_mv);
}

void send_remote_config_backup_rf(void) {
    if (g_rf_fd < 0) return;
    rf_frame_t f;
    uint8_t payload[25] = {0};
    payload[0] = (uint8_t)g_brightness_val;
    payload[1] = (uint8_t)(g_timeout_seconds & 0xFF);
    payload[2] = (uint8_t)(g_touch_enabled ? 1 : 0);
    /* payload[3..5]: the NAV toggle key and mode of older firmware, sent as 0 */
    payload[6] = (uint8_t)(g_usb_connected ? 1 : 0);
    payload[7] = (uint8_t)(g_confirm_activity ? 1 : 0);
    payload[8] = (uint8_t)g_config_version;
    payload[9] = (uint8_t)g_touch_sensitivity;
    payload[10] = 0; /* remote_mode: always 0 = activity mode */
    payload[11] = (uint8_t)(g_gyro_enabled ? 1 : 0);
    payload[12] = 0; /* was the accelerometer rate */
    payload[13] = (uint8_t)g_btn_backlight_mode;
    payload[14] = (uint8_t)g_night_start_hour;
    payload[15] = (uint8_t)g_night_end_hour;
    payload[16] = (uint8_t)((g_timeout_seconds >> 8) & 0xFF);
    payload[17] = (uint8_t)(g_cap_buttons_enabled ? 1 : 0);
    payload[18] = 0;
    payload[19] = (uint8_t)(g_language & 0xFF);
    payload[20] = rf_theme_id(g_theme_auto ? g_theme_manual : g_theme.name); /* 0 for a theme the Hub has no id for */
    payload[21] = (uint8_t)(g_home_layout + 1); /* rf_layout_name() order */
    payload[22] = (uint8_t)(g_physical_nav_enabled ? RF_NAV_KEYS_LEGACY
                            : g_nav_keys_per_activity ? RF_NAV_KEYS_PER_ACTIVITY : RF_NAV_KEYS_NONE);
    payload[23] = (uint8_t)((g_font_size & RF_SET_FONT_MASK) | (g_numpad_enabled ? 0 : RF_SET_NUMPAD_DISABLED) |
                            (g_key_ack_enabled ? RF_SET_KEY_ACK_ENABLED : 0));
    rf_build_frame(&f, g_remote_slot, RF_MSG_REMOTE_CONFIG_BACKUP, ++g_tx_seq, 0, payload, 24);
    rf_send_frame(&f);
    printf("[*] Sent remote config backup over RF to Hub (slot %d): bright=%d touch=%d cap=%d gyro=%d timeout=%d lang=%d\n",
           g_remote_slot, g_brightness_val, g_touch_enabled, g_cap_buttons_enabled, g_gyro_enabled, g_timeout_seconds, (int)g_language);
}

char g_remote_unit_id[32] = "";
uint8_t g_remote_skin_id = 0;

void send_unit_id_rf(void) {
    if (g_rf_fd < 0 || (!g_remote_unit_id[0] && !g_remote_skin_id)) return;
    rf_frame_t f;
    uint8_t payload[25] = {0};
    size_t n = strlen(g_remote_unit_id);
    if (n > RF_UNIT_ID_MAX) n = RF_UNIT_ID_MAX;
    payload[0] = (uint8_t)n;
    memcpy(payload + 1, g_remote_unit_id, n);
    /* the skin id rides in the last byte when the id leaves room (21 characters today) */
    if (n < RF_UNIT_ID_SKIN_OFF) payload[RF_UNIT_ID_SKIN_OFF] = g_remote_skin_id;
    rf_build_frame(&f, g_remote_slot, RF_MSG_UNIT_ID, ++g_tx_seq, 0, payload, RF_UNIT_ID_SKIN_OFF + 1);
    rf_send_frame(&f);
    printf("[*] Sent unit id over RF: %.*s (skin 0x%02X)\n", (int)n, g_remote_unit_id, g_remote_skin_id);
}

/* A kernel release (uname -r) with the 64-bit time system calls: 5 or newer (the stock remote runs
 * 2.6.37, the Linux 6.18 system 6.18) */
bool rf_kernel_has_time64(const char *release) {
    return release && atoi(release) >= 5;
}

/* The directory of the shared C library of the Linux 6.18 root file system (tests move it) */
const char *g_rf_libc_dir = "/lib";

/* The shared C library of the root file system (build/build_rootfs6_remote.sh) as RF_LIBC_ID:
 * the loader under both names uClibc-ng 1.0.59 programs use (ld-uClibc.so.0, and
 * ld-uClibc.so.1 as a library), and libc.so.0, whose link names the version
 * (libuClibc-1.0.59.so). RF_LIBC_NONE when one is missing or the version is not a uClibc-ng 1.0
 * one: the stock system's /lib (uClibc 0.9.30.1), a library copied without its link. */
uint8_t rf_rootfs_libc_id(void) {
    static const char *const loaders[] = { "ld-uClibc.so.0", "ld-uClibc.so.1" };
    char p[256];
    for (size_t i = 0; i < sizeof(loaders) / sizeof(loaders[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", g_rf_libc_dir, loaders[i]);
        if (access(p, R_OK) != 0) return RF_LIBC_NONE;
    }
    snprintf(p, sizeof(p), "%s/libc.so.0", g_rf_libc_dir);
    if (access(p, R_OK) != 0) return RF_LIBC_NONE;
    char target[128];
    ssize_t n = readlink(p, target, sizeof(target) - 1);
    if (n <= 0) return RF_LIBC_NONE;
    target[n] = '\0';
    const char *base = strrchr(target, '/');
    base = base ? base + 1 : target;
    unsigned int maj, min, sub;
    char tail[8];
    if (sscanf(base, "libuClibc-%u.%u.%u%7s", &maj, &min, &sub, tail) != 4 || strcmp(tail, ".so") != 0)
        return RF_LIBC_NONE;
    return (uint8_t)RF_LIBC_ID(maj, min, sub);
}

void send_version_report_rf(void) {
    if (g_rf_fd < 0) return;
    rf_frame_t f;
    uint8_t payload[25] = {0};
    unsigned int maj = 1, min = 3, pat = 0;
    sscanf(HARMONY_VERSION, "%u.%u.%u", &maj, &min, &pat);
    payload[0] = (uint8_t)maj;
    payload[1] = (uint8_t)min;
    payload[2] = (uint8_t)pat;
    payload[3] = (uint8_t)g_config_version;
    payload[4] = RF_CAP_ACT_DEVICES | RF_CAP_LONG_NAMES | RF_CAP_UNIT_ID | RF_CAP_DEVICE_CMDS | RF_CAP_SWITCH_START |
                 RF_CAP_HELP_KEY | RF_CAP_STREAM_PUSH | RF_CAP_BUTTON_ICONS;
    payload[5] = (uint8_t)((RF_CAP_SLEEP_TIMER | RF_CAP_GESTURES | RF_CAP_BUTTON_LAYOUT | RF_CAP_ACT_UI_OPTS |
                            RF_CAP_LONG_PRESS | RF_CAP_KEY_ACK | RF_CAP_BUTTON_LABELS) >> 8); /* the second byte of the capabilities */
    /* RF_CAP_TIME64_KERNEL tells the Hub this remote's kernel has the 64-bit time system calls
     * (release 5 or newer), so it may send a "v4-time64" remote_ui over RF (the stock 2.6.37
     * kernel cannot run one). From the running kernel, not the build: a remote back on stock
     * never claims it. */
    struct utsname un;
    if (uname(&un) == 0 && rf_kernel_has_time64(un.release)) {
        payload[5] |= (uint8_t)(RF_CAP_TIME64_KERNEL >> 8);
        /* payload[6]: the root file system's shared C library (RF_LIBC_ID), so the Hub may send
         * the remote image that links it (smaller over RF) when it is the one that image was
         * built with. Only with the Linux 6.18 kernel: the stock system's /lib has another C
         * library. */
        payload[6] = rf_rootfs_libc_id();
    }
    /* payload[7]: bits 16 to 23 of the capabilities: navigation keys, the reported state of
     * commands, Home Assistant devices, the
     * long-press pulse, and IR sending and learning (remote_ir.h, set at run time); payload[9]:
     * RF_CAP9_*; payload[10]: the remote plugin (app) API, payload[11]: the theme package API (0 on
     * the stock kernel).
     * payload[8] belongs to another capability (HARMONY_RF_PROTOCOL.md 5.1) and stays 0. */
    payload[7] = (uint8_t)((RF_CAP_NAV_KEYS | RF_CAP_UI_STATE | RF_CAP_HA_DEVICES | RF_CAP_KEY_FEEDBACK | remote_ir_caps()) >> 16);
    payload[9] = RF_CAP9_DEVICE_ICONS | RF_CAP9_STEP_STATE | RF_CAP9_HA_LIGHT_COLOR | RF_CAP9_HA_OWN_ORDER |
                 RF_CAP9_HA_CLIMATE;
    payload[10] = remote_plugin_api_version();
    payload[11] = remote_theme_api_version();
    rf_build_frame(&f, g_remote_slot, RF_MSG_VERSION_REPORT, ++g_tx_seq, 0, payload, 12);
    rf_send_frame(&f);
    printf("[*] Sent 24h version report over RF: v%u.%u.%u (cfg=%u, libc %u, caps9=0x%02X)\n", maj, min, pat,
           g_config_version, payload[6], payload[9]);
    /* A Hub without RF_MSG_UNIT_ID drops the frame like any unknown type: no cost */
    send_unit_id_rf();
    /* and the battery right after: a Hub that restarted asks for the version first */
    remote_battery_request_report(&g_batt_report);
}
