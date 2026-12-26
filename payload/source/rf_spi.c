#define _GNU_SOURCE
#include "rf_spi.h"
#include "rf_pairing.h"
#include "rf_keymap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include "mono_cond.h"
#include <poll.h>
#include <sys/time.h>
#include <time.h>

uint8_t g_tx_seq = 0;
/* The status and payload of the last ACK this thread waited for (rf_send_frame_acked): one copy
 * per thread, so a caller reads its own ACK even when another thread sent in the meantime */
__thread int g_ack_status = 0;
__thread uint8_t g_ack_payload[25] = {0};
/* One ACKed send at a time: the frame waited for is described by one slot and one sequence
 * number, and several threads send ACKed frames (config push, icon push, settings, sleep, wake,
 * Help, OTA). Set (under g_ack_mutex) from before the pending number is set until the result is
 * copied; a second sender waits on g_ack_free until it is clear. */
static int g_acked_tx_busy = 0;
static uint8_t g_pending_ack_seq = 0;
static uint8_t g_pending_ack_slot = 0;
static int g_ack_received = 0;
static int g_ack_result_status = 0;
static uint8_t g_ack_result_payload[25];
static pthread_mutex_t g_ack_mutex = PTHREAD_MUTEX_INITIALIZER;
/* g_ack_cv: the receive thread set g_ack_received (CLOCK_MONOTONIC, for the timed wait);
 * g_ack_free: g_acked_tx_busy was cleared */
static pthread_cond_t g_ack_cv;
static pthread_cond_t g_ack_free = PTHREAD_COND_INITIALIZER;
static pthread_once_t g_ack_once = PTHREAD_ONCE_INIT;

static void ack_cv_init(void) {
    mono_cond_init(&g_ack_cv);
}

/* CC2544 NAKs in a row (logged; senders retry on their own ACK timeouts) */
static int g_nak_count = 0;

/* Per pipe, so a frame and its report meet whatever the slot map does in between */
static uint32_t s_radio_sent[16], s_radio_done[16];

static void radio_note_done(uint8_t pipe) {
    pipe &= 0x0F;
    uint32_t done = __atomic_load_n(&s_radio_done[pipe], __ATOMIC_RELAXED);
    /* a report for a frame forgotten by rf_radio_queue_reset() must not open a second place */
    if (done != __atomic_load_n(&s_radio_sent[pipe], __ATOMIC_RELAXED))
        __atomic_store_n(&s_radio_done[pipe], done + 1, __ATOMIC_RELAXED);
}

unsigned rf_radio_queued(uint8_t slot, uint32_t *reports) {
    uint8_t pipe = rf_slot_to_pipe(slot & 0x0F) & 0x0F;
    uint32_t done = __atomic_load_n(&s_radio_done[pipe], __ATOMIC_RELAXED);
    if (reports) *reports = done;
    return __atomic_load_n(&s_radio_sent[pipe], __ATOMIC_RELAXED) - done;
}

void rf_radio_queue_reset(uint8_t slot) {
    uint8_t pipe = rf_slot_to_pipe(slot & 0x0F) & 0x0F;
    pthread_mutex_lock(&g_rf_mutex);
    __atomic_store_n(&s_radio_sent[pipe], __atomic_load_n(&s_radio_done[pipe], __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    pthread_mutex_unlock(&g_rf_mutex);
}

int rf_write_cmd(const uint8_t *cmd, size_t len) {
    if (g_rf_fd < 0) return -1;
    pthread_mutex_lock(&g_rf_mutex);
    /* before the write: the report can arrive before write() returns */
    if (len >= 2 && cmd[0] == 0x12) __atomic_add_fetch(&s_radio_sent[cmd[1] & 0x0F], 1, __ATOMIC_RELAXED);
    ssize_t w = write(g_rf_fd, cmd, len);
    pthread_mutex_unlock(&g_rf_mutex);
    /* Only a negative result is an error: the CC2544 driver (/dev/rfspi) returns 0 for a
     * complete write (measured on the Hub), so a length check would fail every send */
    if (w < 0) {
        perror("write /dev/rfspi");
        return -1;
    }
    if (g_debug_logging) {
        printf("[*] TX (%zu bytes): ", len);
        for (size_t i = 0; i < len; i++) printf("%02X ", cmd[i]);
        printf("\n");
    }
    return 0;
}

int rf_send_frame(rf_frame_t *frame) {
    uint8_t out[30];
    memset(out, 0, sizeof(out));
    out[0] = 0x12; /* Hub Report 0x12 (Host/Dongle mode) */
    uint8_t slot = frame->dev_slot ? (frame->dev_slot & 0x0F) : (g_remote_slot ? (g_remote_slot & 0x0F) : 0x01);
    out[1] = rf_slot_to_pipe(slot); /* the CC2544 pipe of the slot */
    out[2] = frame->hdr_flag ? frame->hdr_flag : (0x50 | (frame->seq & 0x0F));
    out[3] = frame->msg_type;
    out[4] = frame->flags;
    memcpy(&out[5], frame->payload, 25);
    return rf_write_cmd(out, sizeof(out));
}

int rf_send_ota_data(uint8_t slot, uint32_t idx, bool ack_req, const uint8_t *data, size_t len) {
    uint8_t out[30];
    memset(out, 0, sizeof(out));
    out[0] = 0x12;
    out[1] = rf_slot_to_pipe(slot ? (slot & 0x0F) : (g_remote_slot ? (g_remote_slot & 0x0F) : 0x01));
    out[2] = (uint8_t)(RF_OTA_HDR_DATA | (idx & 0x0F) | (ack_req ? RF_OTA_HDR_ACK : 0));
    out[3] = (uint8_t)((idx >> 4) & 0xFF);
    if (len > RF_OTA_DATA_BYTES) len = RF_OTA_DATA_BYTES;
    if (data && len) memcpy(&out[4], data, len);
    return rf_write_cmd(out, sizeof(out));
}

static uint8_t s_power_mode = RF_PM_ACTIVE;
int rf_set_power_mode(uint8_t mode) {
    if (mode == s_power_mode) return 0;
    uint8_t cmd[7] = {0x20, mode, 0x00, 0x00, 0x00, 0x00, 0x00};
    int r = rf_write_cmd(cmd, sizeof(cmd));
    if (r == 0) {
        s_power_mode = mode;
        printf("[*] CC2544 power mode 0x%02X\n", mode);
    }
    return r;
}

/* Index into g_remote_link for a slot byte, or -1 */
static int link_idx(uint8_t slot) {
    slot &= 0x0F;
    return (slot >= 1 && slot <= MAX_PAIRED_REMOTES) ? slot - 1 : -1;
}

int rf_send_frame_acked(rf_frame_t *frame, int timeout_ms) {
    /* A send of the same frame as this thread's last one to this remote is a retry. Kept per
     * thread: each sender resends only its own frames, and with one shared record another
     * thread's send in between (even one still waiting for the busy flag) hid the retry. */
    static __thread struct { uint8_t seq, type; bool valid; } s_last[MAX_PAIRED_REMOTES];
    int li = link_idx(frame->dev_slot ? frame->dev_slot : (g_remote_slot ? g_remote_slot : 0x01));
    bool retry = false;
    if (li >= 0) {
        retry = s_last[li].valid && s_last[li].seq == frame->seq && s_last[li].type == frame->msg_type;
        s_last[li].seq = frame->seq;
        s_last[li].type = frame->msg_type;
        s_last[li].valid = true;
    }

    pthread_once(&g_ack_once, ack_cv_init);
    pthread_mutex_lock(&g_ack_mutex);
    while (g_acked_tx_busy) pthread_cond_wait(&g_ack_free, &g_ack_mutex);
    g_acked_tx_busy = 1;
    /* the link counters change under g_ack_mutex: several threads send */
    if (li >= 0) {
        g_remote_link[li].acked_sent++;
        if (retry) g_remote_link[li].retries++;
    }
    g_pending_ack_seq = frame->seq;
    /* the slot rf_send_frame() sends to */
    g_pending_ack_slot = frame->dev_slot ? (frame->dev_slot & 0x0F) : (g_remote_slot ? (g_remote_slot & 0x0F) : 0x01);
    g_ack_received = 0;
    pthread_mutex_unlock(&g_ack_mutex);

    if (rf_send_frame(frame) < 0) {
        pthread_mutex_lock(&g_ack_mutex);
        g_pending_ack_slot = 0;
        g_acked_tx_busy = 0;
        pthread_cond_signal(&g_ack_free);
        pthread_mutex_unlock(&g_ack_mutex);
        return -1;
    }

    struct timespec deadline = mono_deadline(timeout_ms);
    pthread_mutex_lock(&g_ack_mutex);
    while (!g_ack_received && pthread_cond_timedwait(&g_ack_cv, &g_ack_mutex, &deadline) != ETIMEDOUT) {}
    int ok = g_ack_received;
    g_ack_received = 0;
    g_pending_ack_slot = 0; /* nothing waits: a late ACK matches no one */
    if (ok) {
        g_ack_status = g_ack_result_status;
        memcpy(g_ack_payload, g_ack_result_payload, sizeof(g_ack_payload));
        if (li >= 0) g_remote_link[li].acked_ok++;
    }
    g_acked_tx_busy = 0;
    pthread_cond_signal(&g_ack_free);
    pthread_mutex_unlock(&g_ack_mutex);
    return ok ? 0 : -1;
}

/* Ask a remote to turn its screen on; returns the attempt that was ACKed, or 0 if none was */
int rf_wake_remote(uint8_t slot, int attempts) {
    for (int i = 1; i <= attempts && g_running; i++) {
        rf_frame_t f;
        uint8_t pl[1] = {0};
        rf_build_frame(&f, slot, RF_MSG_WAKE, ++g_tx_seq, RF_FLAG_ACK_REQ, pl, 1);
        if (rf_send_frame_acked(&f, 600) == 0) return i;
        usleep(100000);
    }
    return 0;
}

void rf_signal_ack_from(uint8_t slot, uint8_t seq, uint8_t status, const uint8_t *payload) {
    pthread_mutex_lock(&g_ack_mutex);
    /* The frame carries 4 bits of the sequence number; the ACK must also come from the slot the
     * frame went to (slot 0 = not known, as from older callers): an ACK of the other remote for
     * its own frame with the same low bits is not this one */
    slot &= 0x0F;
    if (g_pending_ack_slot != 0 && !g_ack_received && (slot == 0 || slot == g_pending_ack_slot) &&
        ((seq & 0x0F) == (g_pending_ack_seq & 0x0F) || seq == g_pending_ack_seq)) {
        g_ack_received = 1;
        g_ack_result_status = status;
        if (payload) {
            memcpy(g_ack_result_payload, payload, sizeof(g_ack_result_payload));
        } else {
            memset(g_ack_result_payload, 0, sizeof(g_ack_result_payload));
        }
        pthread_once(&g_ack_once, ack_cv_init);
        pthread_cond_signal(&g_ack_cv);
    }
    pthread_mutex_unlock(&g_ack_mutex);
}

void rf_signal_ack(uint8_t seq, uint8_t status, const uint8_t *payload) {
    rf_signal_ack_from(0, seq, status, payload);
}

void rf_query_fw_version(void) {
    uint8_t pkt_ver[7] = {0x10, 0xFF, 0x81, 0xF1, 0x01, 0x00, 0x00};
    rf_write_cmd(pkt_ver, sizeof(pkt_ver));
}

void query_paired_devices(void) {
    /* per slot: EquadID (0x20 + n), address (0x30 + n), name (0x40 + n); then the Hub's own address */
    for (int n = 0; n <= MAX_PAIRED_REMOTES && g_running; n++) {
        for (int k = 0; k < 3 && g_running; k++) {
            uint8_t pipe = (n < MAX_PAIRED_REMOTES) ? (uint8_t)(0x20 + 0x10 * k + n) : 0x03;
            uint8_t q[7] = {0x10, 0xFF, 0x83, 0xB5, pipe, 0x00, 0x00};
            rf_write_cmd(q, sizeof(q));
            usleep(50000);
            if (n == MAX_PAIRED_REMOTES) break;
        }
    }
}

static pthread_mutex_t g_paired_query_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_paired_query_active = 0;

static void *query_paired_devices_worker(void *arg) {
    (void)arg;
    query_paired_devices();
    pthread_mutex_lock(&g_paired_query_lock);
    g_paired_query_active = 0;
    pthread_mutex_unlock(&g_paired_query_lock);
    return NULL;
}

void rf_request_paired_devices_query(void) {
    pthread_mutex_lock(&g_paired_query_lock);
    if (g_paired_query_active) {
        pthread_mutex_unlock(&g_paired_query_lock);
        return;
    }
    g_paired_query_active = 1;
    pthread_mutex_unlock(&g_paired_query_lock);

    pthread_t th;
    if (rf_create_thread(&th, 64 * 1024, query_paired_devices_worker, NULL) == 0) {
        pthread_detach(th);
    } else {
        pthread_mutex_lock(&g_paired_query_lock);
        g_paired_query_active = 0;
        pthread_mutex_unlock(&g_paired_query_lock);
    }
}

/* Takes a slot's old pairing out of the CC2544's table and out of hub_rf */
static void drop_old_pairing(uint8_t slot) {
    uint8_t pipe = rf_slot_to_pipe(slot);
    uint8_t unpair[7] = {0x10, 0xFF, 0x80, 0xB2, 0x03, pipe, 0x00};
    printf("[*] The remote of slot %d paired again into another slot: slot %d (pipe %d) is free\n", slot, slot, pipe);
    rf_slot_map_note_table(pipe, false);
    rf_write_cmd(unpair, sizeof(unpair));
    rf_slot_release(slot);
}

/* An address reply for <pipe> (<slot>): another slot with the same address is the same remote,
 * paired again. The pipe of the last pairing is the live one, whatever order the replies come in;
 * the other pairing goes. With no pairing since the start nothing tells them apart, and both stay
 * (the web UI can unpair one). True when the reply was the old pairing's. */
static bool release_moved_remote(uint8_t pipe, uint8_t slot, const uint8_t *addr) {
    for (uint8_t other = 1; other <= MAX_PAIRED_REMOTES; other++) {
        if (other == slot || memcmp(g_paired_remotes[other - 1].rf_addr, addr, 4) != 0) continue;
        if (rf_slot_map_is_new_pipe(pipe)) {
            drop_old_pairing(other);
        } else if (rf_slot_map_is_new_pipe(rf_slot_to_pipe(other))) {
            drop_old_pairing(slot);
            return true;
        }
    }
    return false;
}

static void handle_rf_packet(const uint8_t *raw, size_t len) {
    if (len < 7) return;
    /* Byte 1 names the CC2544 pipe; everything after this sees the slot instead (rf_state.h) */
    uint8_t pkt[64];
    if (len > sizeof(pkt)) len = sizeof(pkt);
    memcpy(pkt, raw, len);
    if (pkt[0] == 0x20) {
        /* a TX completion report (42) answers the Hub's own send: it does not show a remote */
        uint8_t pipe = pkt[1] & 0x0F;
        uint8_t slot = pkt[2] == 0x42 ? rf_pipe_to_slot(pipe) : rf_slot_map_claim_pipe(pipe, false);
        pkt[1] = (uint8_t)((pkt[1] & 0xF0) | slot);
    } else if (pkt[0] == 0x12) {
        pkt[1] = rf_slot_map_claim_pipe(pkt[1], false);
    } else if (pkt[0] == 0x10 && pkt[2] == 0x41) {
        pkt[1] = rf_slot_map_claim_pipe(pkt[1], false);
    } else if (pkt[0] == 0x10 && pkt[2] != 0x4A) {
        pkt[1] = rf_pipe_to_slot(pkt[1]);
    }

    /* The CC2544's own report for a pipe it just took out (20 <pipe> 40 00 .. 00, right after an
     * unpair) names the slot but comes from no remote (#935) */
    bool empty_report = false;
    if (pkt[0] == 0x20 && pkt[2] == 0x40) {
        empty_report = true;
        for (size_t i = 3; i < len; i++) if (pkt[i]) { empty_report = false; break; }
    }
    if (empty_report) {
        if (g_debug_logging) printf("[*] RF empty report for slot %d: not a remote\n", pkt[1] & 0x0F);
        return;
    }
    /* A frame for a released slot outside a pairing window: the pipe holds no remote */
    if ((pkt[0] == 0x20 && pkt[2] != 0x42) || pkt[0] == 0x12) {
        uint8_t fslot = pkt[0] == 0x20 ? (pkt[1] & 0x0F) : pkt[1];
        if (fslot >= 1 && fslot <= MAX_PAIRED_REMOTES && !rf_slot_takes_frames(fslot)) {
            if (g_debug_logging) printf("[*] RF frame for released slot %d dropped\n", fslot);
            return;
        }
    }

    uint8_t active_slot = 0;
    if (pkt[0] == 0x20 && pkt[2] != 0x42 && (pkt[1] & 0x0F) > 0 && (pkt[1] & 0x0F) <= MAX_PAIRED_REMOTES) {
        active_slot = pkt[1] & 0x0F;
        mark_remote_slot_active(active_slot);
    } else if (pkt[0] == 0x12 && pkt[1] >= 1 && pkt[1] <= MAX_PAIRED_REMOTES) {
        active_slot = pkt[1];
        mark_remote_slot_active(active_slot);
    }
    if (active_slot >= 1 && active_slot <= MAX_PAIRED_REMOTES) {
        paired_remote_t *pr = &g_paired_remotes[active_slot - 1];
        bool need_addr = !pr->rf_addr[0] && !pr->rf_addr[1] && !pr->rf_addr[2] && !pr->rf_addr[3];
        bool need_equad = !pr->equad_id;
        if (need_addr || need_equad) {
            static uint32_t s_last_info_req_ms[MAX_PAIRED_REMOTES] = {0};
            uint32_t now_ms = (uint32_t)get_monotonic_ms();
            if (now_ms - s_last_info_req_ms[active_slot - 1] > 2000) {
                s_last_info_req_ms[active_slot - 1] = now_ms;
                uint8_t pipe = rf_slot_to_pipe(active_slot);
                if (need_equad) {
                    uint8_t q[7] = {0x10, 0xFF, 0x83, 0xB5, (uint8_t)(0x20 + pipe - 1), 0x00, 0x00};
                    rf_write_cmd(q, sizeof(q));
                }
                if (need_addr) {
                    uint8_t q[7] = {0x10, 0xFF, 0x83, 0xB5, (uint8_t)(0x30 + pipe - 1), 0x00, 0x00};
                    rf_write_cmd(q, sizeof(q));
                }
            }
        }
    }

    if (g_debug_logging) {
        printf("[*] RX (len=%zd): ", len);
        for (size_t i = 0; i < len; i++) printf("%02X ", pkt[i]);
        printf("\n");
    }

    /* Route Companion / eQuad HID keyboard & consumer reports (Report 0x20, Sub-ID 0x01 or 0x03) */
    if (len >= 5 && pkt[0] == 0x20 && (pkt[2] == 0x01 || pkt[2] == 0x03)) {
        /* a key report from a CC2544 slot above MAX_PAIRED_REMOTES would be handled as a key of
           the remote in slot 1 */
        uint8_t kslot = pkt[1] & 0x0F;
        if (kslot < 1 || kslot > MAX_PAIRED_REMOTES) {
            static uint16_t s_logged; /* one line per slot */
            if (!(s_logged & (1u << kslot))) {
                s_logged |= (uint16_t)(1u << kslot);
                printf("[-] RF key report from slot %u ignored: only slots 1 to %d hold a remote\n", kslot, MAX_PAIRED_REMOTES);
            }
            return;
        }
        handle_companion_packet(pkt, len);
        return;
    }

    /* Route RF protocol frames */
    if (rf_is_valid_frame(pkt, len)) {
        rf_frame_t f;
        memset(&f, 0, sizeof(f));
        if (pkt[0] == 0x20 && len >= 32) {
            if ((pkt[4] & 0xE0) == 0x40 || (pkt[4] & 0xE0) == 0x60) {
                f.report_id = 0x20;
                f.dev_slot = pkt[1] & 0x0F;
                f.sub_id = 0x12;
                f.seq = pkt[4] & 0x0F;
                f.hdr_flag = pkt[4];
                f.msg_type = pkt[5];
                f.flags = pkt[6];
                memcpy(f.payload, &pkt[7], sizeof(f.payload));
            } else {
                memcpy(&f, pkt, sizeof(f));
            }
        } else if (pkt[0] == 0x12 && len >= 30) {
            if (pkt[1] >= 1 && pkt[1] <= MAX_PAIRED_REMOTES) {
                g_remote_slot = pkt[1];
            }
            if ((pkt[2] & 0xE0) == 0x40 || (pkt[2] & 0xE0) == 0x60) {
                f.report_id = 0x20;
                f.dev_slot = pkt[1] ? pkt[1] : (g_remote_slot ? g_remote_slot : 0x01);
                f.sub_id = 0x12;
                f.seq = pkt[2] & 0x0F;
                f.hdr_flag = pkt[2];
                f.msg_type = pkt[3];
                f.flags = pkt[4];
                memcpy(f.payload, &pkt[5], sizeof(f.payload));
            } else {
                f.report_id = 0x20;
                f.dev_slot = pkt[1] ? pkt[1] : (g_remote_slot ? g_remote_slot : 0x01);
                f.sub_id = 0x12;
                f.seq = pkt[2] & 0x0F;
                f.hdr_flag = 0x40;
                f.msg_type = pkt[2];
                f.flags = pkt[3];
                memcpy(f.payload, &pkt[4], sizeof(f.payload));
            }
            g_nak_count = 0;
        }
        if (link_idx(f.dev_slot) >= 0) g_remote_link[link_idx(f.dev_slot)].frames_rx++;
        handle_rf_frame(&f);
        return;
    }

    /* 0x42: CC2544 hardware TX completion report: 20 <slot> 42 <status> ...
       Status 0 only means the remote's radio took the frame; remote_ui can still drop it,
       so a frame counts as delivered only when the remote sends RF_MSG_ACK. */
    if (len >= 4 && pkt[0] == 0x20 && pkt[2] == 0x42) {
        uint8_t status = pkt[3];
        radio_note_done(raw[1]);
        if (status == 0x00) {
            if (g_debug_logging)
                printf("[+] CC2544 hardware TX OK (0x42) for seq=%d\n", g_pending_ack_seq);
        } else if (status != 0x01) {
            if (g_debug_logging)
                printf("[-] CC2544 Hardware TX status=0x%02X\n", status);
        }
        return;
    }

    /* 0x41: Link status notification: 10 <slot> 41 04 <status> ... */
    if (len == 7 && pkt[0] == 0x10 && pkt[2] == 0x41) {
        /* the default slot for sends without one: only a slot that can hold a remote */
        if (pkt[1] >= 1 && pkt[1] <= MAX_PAIRED_REMOTES) {
            g_remote_slot = pkt[1];
        }
        bool link_lost = (pkt[4] & 0x40) != 0;
        if (pkt[1] >= 1 && pkt[1] <= MAX_PAIRED_REMOTES) {
            g_paired_remotes[pkt[1] - 1].link_lost = link_lost;
            if (!link_lost) rf_key_note_restart_hint(pkt[1]); /* a remote that started links again */
        }
        if (g_debug_logging)
            printf("[*] Hub RF Link Status: %s (slot=%d byte4=0x%02X)\n",
                   link_lost ? "LOST" : "ESTABLISHED", pkt[1], pkt[4]);
        return;
    }

    /* Any valid non-error response from the CC2544 ends a run of NAKs */
    if (!(pkt[0] == 0x10 && len >= 3 && pkt[2] == 0x8F)) {
        if (g_nak_count > 0 && g_debug_logging)
            printf("[+] CC2544 answers again after %d NAKs\n", g_nak_count);
        g_nak_count = 0;
    }

    uint8_t report_id = pkt[0];

    /* Short Report: 7 bytes */
    if (report_id == 0x10) {
        uint8_t sub_id = pkt[2];

        /* Firmware Version Reply */
        if (sub_id == 0x81 && pkt[3] == 0xF1) {
            g_fw_version = pkt[5];
            printf("[+] CC2544 FW Version: v%d.00 (0x%02X)\n", g_fw_version, g_fw_version);
            return;
        }

        /* 0x4A: Pairing Notification / Status */
        if (sub_id == 0x4A) {
            uint8_t pair_code = pkt[3];
            uint8_t pair_status = pkt[4];
            /* 4A 00 00 is a pairing only while one is awaited; otherwise it answers a close lock
             * (every hub_rf start sends one) and is logged at debug level only */
            bool pair_done = (pair_code == 0x00 && pair_status == 0x00);
            bool pair_awaited = pair_done && (g_pairing_mode || rf_slot_map_awaits_pair_success());
            if (!pair_done || pair_awaited || g_debug_logging)
                printf("[*] CC2544 Pairing event: code=0x%02X status=0x%02X (pkt: %02X %02X %02X %02X %02X %02X %02X)\n",
                       pair_code, pair_status, pkt[0], pkt[1], pkt[2], pkt[3], pkt[4], pkt[5], pkt[6]);
            if (pair_done) {
                if (pair_awaited) {
                    printf("[+] CC2544 Pairing SUCCESS! Remote paired to Hub!\n");
                    rf_slot_map_note_pair_success();
                    /* Query off rx_worker so 19x50 ms sleeps never stall /dev/rfspi reads */
                    rf_request_paired_devices_query();
                    /* the chosen slot stays until the table replies above are read */
                    stop_pairing_after_success();
                } else if (g_debug_logging) {
                    printf("[*] CC2544 Pairing lock closed (no pairing active)\n");
                }
            } else if (pair_code >= 0x01 && pair_status == 0x00) {
                printf("[+] CC2544 Pairing lock is OPEN (listening for remotes on slot=%d)...\n", pair_code);
            } else {
                printf("[*] CC2544 Pairing in-progress / event: code=0x%02X status=0x%02X\n", pair_code, pair_status);
            }
            return;
        }

        /* 0x8F: Error / NAK */
        if (sub_id == 0x8F) {
            /* 10 <slot> 8F <report of the refused send> ... */
            if (pkt[3] == 0x12) radio_note_done(raw[1]);
            if (link_idx(pkt[1]) >= 0) g_remote_link[link_idx(pkt[1])].naks++;
            g_nak_count++;
            if (g_debug_logging || g_nak_count <= 5)
                printf("[-] CC2544 NAK: SubID=0x%02X err=0x%02X (count=%d)\n",
                       pkt[3], pkt[5], g_nak_count);
            return;
        }
    }

    /* Long Report: 20 bytes */
    if (report_id == 0x11) {
        uint8_t sub_id = pkt[2];

        if (sub_id == 0x83 && pkt[3] == 0xB5) {
            uint8_t pipe = pkt[4];
            if (pipe == 0x03) {
                memcpy(g_hub_rf_addr, &pkt[5], 4);
                if (g_debug_logging)
                    printf("[+] Hub CC2544 Own RF Address: %02X %02X %02X %02X\n",
                           pkt[5], pkt[6], pkt[7], pkt[8]);
                return;
            }
            if (pipe >= 0x20 && pipe <= 0x25) {
                uint16_t equad_id = ((uint16_t)pkt[7] << 8) | pkt[8];
                rf_slot_map_note_table((uint8_t)(pipe - 0x20 + 1), equad_id != 0);
                int sidx = (equad_id != 0 ? rf_slot_map_claim_pipe((uint8_t)(pipe - 0x20 + 1), true)
                                          : rf_pipe_to_slot((uint8_t)(pipe - 0x20 + 1))) - 1;
                if (sidx < MAX_PAIRED_REMOTES && equad_id != 0) {
                    g_paired_remotes[sidx].active = true;
                    g_has_paired_device = true;
                    g_paired_remotes[sidx].equad_id = equad_id;
                    /* the EquadID names the family; a Juniper product comes from its skin id */
                    if (equad_id == RF_EQUAD_SMART_CONTROL) {
                        g_paired_remotes[sidx].model = REMOTE_MODEL_SMART_CONTROL;
                    } else if (equad_id == RF_EQUAD_SMART_KEYBOARD) {
                        g_paired_remotes[sidx].model = REMOTE_MODEL_SMART_KEYBOARD;
                    } else if (equad_id == RF_EQUAD_SPRITE_A || equad_id == RF_EQUAD_SPRITE_B) {
                        g_paired_remotes[sidx].model = REMOTE_MODEL_COMPANION;
                    } else if (equad_id == RF_EQUAD_JUNIPER) {
                        g_paired_remotes[sidx].model = REMOTE_MODEL_JUNIPER;
                    } else if (equad_id == RF_EQUAD_USB_DONGLE) {
                        g_paired_remotes[sidx].model = REMOTE_MODEL_USB_DONGLE;
                    }
                    printf("[+] Slot %d identified: EquadID=0x%04X (family=%s)\n",
                           sidx + 1, equad_id, get_remote_model_name(g_paired_remotes[sidx].model));
                }
                return;
            }
            if (pipe >= 0x30 && pipe <= 0x35) {
                uint8_t pnum = (uint8_t)(pipe - 0x30 + 1);
                int sidx = rf_pipe_to_slot(pnum) - 1;
                if (sidx < MAX_PAIRED_REMOTES) {
                    bool addr_changed = (memcmp(g_paired_remotes[sidx].rf_addr, &pkt[5], 4) != 0);
                    bool has_addr = (pkt[5] != 0 || pkt[6] != 0 || pkt[7] != 0 || pkt[8] != 0);
                    if (has_addr) {
                        if (release_moved_remote(pnum, (uint8_t)(sidx + 1), &pkt[5])) return;
                        rf_slot_unrelease((uint8_t)(sidx + 1)); /* the pipe holds a remote */
                        memcpy(g_paired_remotes[sidx].rf_addr, &pkt[5], 4);
                        g_paired_remotes[sidx].active = true;
                        g_has_paired_device = true;
                        if (sidx == 0) memcpy(g_paired_addr, &pkt[5], 4);
                        printf("[+] Slot %d RF Address: %02X %02X %02X %02X (active=1)\n",
                               sidx + 1, pkt[5], pkt[6], pkt[7], pkt[8]);
                        if (addr_changed) rf_state_save_version_file(sidx + 1);
                    } else {
                        rf_slot_map_note_table(pnum, false);
                        if (g_paired_remotes[sidx].active || addr_changed ||
                            g_paired_remotes[sidx].equad_id != 0 ||
                            g_paired_remotes[sidx].model != REMOTE_MODEL_UNKNOWN ||
                            g_paired_remotes[sidx].name[0] != '\0') {
                            rf_slot_release((uint8_t)(sidx + 1));
                        }
                        printf("[+] Slot %d RF Address: 00 00 00 00 (active=0)\n", sidx + 1);
                    }
                }
                return;
            }
            if (pipe >= 0x40 && pipe <= 0x45) {
                int sidx = rf_pipe_to_slot((uint8_t)(pipe - 0x40 + 1)) - 1;
                uint8_t nlen = pkt[5];
                if (sidx < MAX_PAIRED_REMOTES && nlen > 0) {
                    if (nlen > 15) nlen = 15;
                    /* printable ASCII without quote and backslash: the name goes into the RF
                       status object, which is JSON built with "%s" */
                    for (uint8_t i = 0; i < nlen; i++) {
                        uint8_t c = pkt[6 + i];
                        g_paired_remotes[sidx].name[i] = (c >= 0x20 && c < 0x7F && c != '"' && c != '\\') ? (char)c : '?';
                    }
                    g_paired_remotes[sidx].name[nlen] = '\0';
                    /* the name hints at a Sprite remote only while the EquadID is unknown; it
                     * never replaces an identified family (is_companion_slot applies it) */
                    is_companion_slot((uint8_t)(sidx + 1));
                    printf("[+] Slot %d Device Name: '%s' (family=%s)\n",
                           sidx + 1, g_paired_remotes[sidx].name, get_remote_model_name(g_paired_remotes[sidx].model));
                }
                return;
            }
        }
    }

    if (g_debug_logging) {
        printf("[*] RX (%zd bytes): ", len);
        for (size_t i = 0; i < len; i++) printf("%02X ", pkt[i]);
        printf("\n");
    }
}

volatile bool g_rf_read_failed = false;

void *rx_worker(void *arg) {
    (void)arg;
    uint8_t buf[64];
    int read_errors = 0;

    while (g_running) {
        memset(buf, 0, sizeof(buf));
        ssize_t n = read(g_rf_fd, buf, sizeof(buf));
        if (n > 0) {
            read_errors = 0;
            g_radio_heard = true;
            g_rf_key_rx_ms = get_monotonic_ms(); /* a key's arrival, as close to the read as it gets */
            handle_rf_packet(buf, (size_t)n);
            g_rf_key_rx_ms = 0;
        } else if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN) { usleep(100000); continue; }
            if (++read_errors <= 3) perror("read /dev/rfspi");
            if (read_errors >= RF_READ_ERRORS_MAX) {
                /* The radio does not answer any more: hub_rf ends, its supervisor starts it again
                 * and the start sets the CC2544 up anew. It used to log ten lines a second for as
                 * long as it ran, with the remotes on "No Hub". */
                fprintf(stderr, "[-] /dev/rfspi: %d read errors in a row, hub_rf stops for a restart\n", read_errors);
                g_rf_read_failed = true;
                g_running = false;
                break;
            }
            usleep(100000);
        } else {
            usleep(50000);
        }
    }
    return NULL;
}

/* The radio's device: the Hub's CC2544 driver, or on another Linux system a USB radio that
 * gives the same frames, such as a /dev/hidrawN node (RF_SPI_DEV) */
const char *rf_spi_dev(void) {
    const char *dev = getenv("RF_SPI_DEV");
    return (dev && dev[0]) ? dev : RFSPI_DEV;
}

int rf_spi_open(void) {
    g_rf_fd = open(rf_spi_dev(), O_RDWR);
    if (g_rf_fd < 0) {
        perror(rf_spi_dev());
        return -1;
    }
    fcntl(g_rf_fd, F_SETFD, FD_CLOEXEC); /* one user of /dev/rfspi: no helper may keep it */
    return 0;
}

void rf_spi_close(void) {
    if (g_rf_fd >= 0) {
        close(g_rf_fd);
        g_rf_fd = -1;
    }
}
