#include "remote_rf_sync.h"
#include "remote_state.h"
#include "remote_fb.h"
#include "remote_power.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "remote_rf_ota.h"
#include "remote_plugin.h"
#include "remote_ui.h"
#include "remote_input.h"
#include "remote_ir.h"
#include "remote_blob.h"
#include "remote_ha.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <sys/time.h>
#include <errno.h>

static inline void sync_touch_chunk(void) {
    pthread_mutex_lock(&g_sync_lock);
    if (!g_is_syncing_config) {
        g_is_syncing_config = true;
        g_sync_start_ms = get_monotonic_ms();
        g_sync_chunk_count = 0;
        g_sync_total = 0;
    }
    g_sync_last_packet_ms = get_monotonic_ms();
    g_sync_chunk_count++;
    pthread_mutex_unlock(&g_sync_lock);
}

/* The Hub sent RF_ACT_SYNC_STARTING once: it announces every switch it shows to this remote */
static bool s_hub_sends_start = false;
/* When the last start or end notice arrived: a query answer for a query sent before it was
   built from the state before that notice */
static uint64_t s_last_notice_ms = 0;

static void sanitize_ascii(char *str, size_t max_len) {
    if (!str) return;
    for (size_t i = 0; i < max_len && str[i]; i++) {
        unsigned char c = (unsigned char)str[i];
        if (c < 0x20 || c > 0x7E) str[i] = ' ';
    }
    str[max_len - 1] = '\0';
}

/* Display strings travel as UTF-8 bytes. Keep high bytes intact, including
 * a partial codepoint awaiting a NAME_TAIL_CHUNK. IDs remain ASCII-only. */
static void sanitize_display(char *str, size_t size) {
    if (!str || !size) return;
    str[size - 1] = '\0';
    for (size_t i = 0; str[i]; ++i)
        if ((unsigned char)str[i] < 0x20 || (unsigned char)str[i] == 0x7f) str[i] = ' ';
}

/* Button labels have no tail packet: discard a truncated final codepoint. */
static void finish_display_label(char *str, size_t size) {
    sanitize_display(str, size);
    size_t len = strlen(str), i = 0;
    while (i < len) {
        unsigned char c = (unsigned char)str[i];
        size_t n = c < 0x80 ? 1 : (c >= 0xc2 && c <= 0xdf ? 2 :
                   (c >= 0xe0 && c <= 0xef ? 3 : (c >= 0xf0 && c <= 0xf4 ? 4 : 1)));
        if (i + n > len) { str[i] = '\0'; break; }
        i += n;
    }
}

/* Streamed config push (RF_CAP_STREAM_PUSH), set up by CONFIG_END clear: frames carry
 * RF_FLAG_STREAM and their index mod 16 in f->seq. One is handled only when it is the next in
 * order (go-back-N: the Hub resends from the first missing one); an ACK request is answered
 * with the count of frames received in order. Kept on after CONFIG_END complete so a resend
 * after a lost last ACK is answered; ended by remote_stream_tick() when the Hub goes quiet. */
#define STREAM_QUIET_MS 3000
static volatile bool s_stream_active;
static volatile uint16_t s_stream_contig;
static volatile uint64_t s_stream_last_ms;

static void stream_start(void) {
    s_stream_contig = 0;
    s_stream_last_ms = get_monotonic_ms();
    if (!s_stream_active) {
        s_stream_active = true;
        remote_rf_set_power_mode(RF_PM_TRANSFER);
    }
}

void remote_stream_tick(uint64_t now_ms) {
    if (!s_stream_active || ms_since(now_ms, s_stream_last_ms) < STREAM_QUIET_MS) return;
    s_stream_active = false;
    if (!g_is_ota_updating && !remote_blob_active() && !remote_plugin_blob_active()) remote_rf_set_power_mode(RF_PM_ACTIVE);
    printf("[*] Streamed config push ended (%u frames in order)\n", (unsigned)s_stream_contig);
}

static void handle_hub_frame_body(const rf_frame_t *f);

/* The blob frames (RF_MSG_BLOB_*) have two receivers: remote_plugin.c takes the plugin packages
 * (RF_BLOB_KIND_PLUGIN), remote_blob.c the IR kinds. A START goes by its kind, a CHUNK or an END
 * to the receiver with a blob open, else to the one of the last START (a repeated END after the
 * install). While one of them has a blob open, a START for the other is refused as busy: one
 * blob at a time. */
static bool s_blob_to_plugin;

static bool blob_frame_route(const rf_frame_t *f) {
    if (f->msg_type == RF_MSG_BLOB_START) {
        bool plugin = f->payload[0] == RF_BLOB_KIND_PLUGIN;
        if (plugin ? remote_blob_active() : remote_plugin_blob_active()) {
            if (f->flags & RF_FLAG_ACK_REQ) {
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, RF_BLOB_BUSY);
                rf_send_frame(&ack);
            }
            return true;
        }
        s_blob_to_plugin = plugin;
    } else if (f->msg_type != RF_MSG_BLOB_CHUNK && f->msg_type != RF_MSG_BLOB_END) {
        return false;
    } else if (remote_plugin_blob_active()) {
        s_blob_to_plugin = true; /* the receiver with a blob open takes its frames */
    } else if (remote_blob_active()) {
        s_blob_to_plugin = false;
    }
    return s_blob_to_plugin ? remote_plugin_handle_frame(f) : remote_blob_handle_frame(f);
}

void handle_hub_frame_remote(const rf_frame_t *f) {
    if (f->dev_slot & 0x0F) g_remote_slot = f->dev_slot & 0x0F;

    /* Handle OTA and custom Icon streaming frames via modular handler */
    pthread_mutex_lock(&g_ota_lock);
    bool ota_frame = handle_ota_frame(f);
    pthread_mutex_unlock(&g_ota_lock);
    if (ota_frame) return;
    if (handle_icon_frame(f)) return;
    if (blob_frame_route(f)) return; /* RF_MSG_BLOB_*: a plugin package or an IR kind */
    if (remote_ir_handle_frame(f)) return; /* IR_PLAY (remote_ir.h) */
    if (remote_plugin_handle_frame(f)) return; /* PLUGIN_CTRL, PLUGIN_DATA */

    if (f->flags & RF_FLAG_STREAM) {
        if (!s_stream_active) return; /* left over from a push that ended */
        s_stream_last_ms = get_monotonic_ms();
        if ((f->seq & 0x0F) == (s_stream_contig & 0x0F)) {
            s_stream_contig++;
            g_rf_mute_acks = true;
            handle_hub_frame_body(f);
            g_rf_mute_acks = false;
        }
        if (f->flags & RF_FLAG_ACK_REQ) {
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            ack.payload[2] = (uint8_t)(s_stream_contig & 0xFF);
            ack.payload[3] = (uint8_t)(s_stream_contig >> 8);
            ack.payload[4] = RF_PUSH_STREAMED;
            rf_send_frame(&ack);
        }
        return;
    }
    handle_hub_frame_body(f);
}

static void copy_text(char *dst, size_t dst_sz, const uint8_t *src, size_t max_bytes) {
    size_t n = 0;
    while (n < max_bytes && src[n] != '\0') n++;
    if (n >= dst_sz) n = dst_sz - 1;
    if (n) memcpy(dst, src, n);
    dst[n] = '\0';
}

static void np_copy_at(char *dst, size_t dst_sz, size_t off, const uint8_t *src, size_t max_bytes) {
    if (off >= dst_sz - 1) return;
    size_t n = 0;
    while (n < max_bytes && src[n] != '\0') n++;
    if (off + n >= dst_sz) n = dst_sz - 1 - off;
    if (n) memcpy(dst + off, src, n);
    dst[off + n] = '\0';
}

static uint32_t np_get_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool np_view_visible(void) {
    return g_screen_on &&
           (g_current_view == VIEW_DEVICES || g_current_view == VIEW_NUMPAD ||
            (g_current_view == VIEW_ACTIVITIES && home_layout_is_carousel()));
}

static void handle_now_playing_frame(const rf_frame_t *f) {
    static remote_now_playing_t s_np_stage;
    static uint8_t s_np_got = 0;

    uint8_t part = (uint8_t)(f->payload[0] >> 4);
    uint8_t state = (uint8_t)(f->payload[0] & 0x03);
    uint8_t seq = f->payload[1];
    if (state > RF_NP_PAUSED) state = RF_NP_STOPPED;

    if (part == RF_NP_PART_TITLE) {
        if (state == RF_NP_STOPPED) {
            memset(&s_np_stage, 0, sizeof(s_np_stage));
            memset(&g_now_playing, 0, sizeof(g_now_playing));
            s_np_got = 0;
            if (np_view_visible()) g_screen_dirty = true;
            return;
        }
        memset(&s_np_stage, 0, sizeof(s_np_stage));
        s_np_stage.state = state;
        s_np_stage.seq = seq;
        s_np_stage.flags = f->payload[2];
        copy_text(s_np_stage.title, sizeof(s_np_stage.title), &f->payload[3], 22);
        s_np_got = 0;
    } else if (part == RF_NP_PART_TIME && (f->payload[2] & RF_NP_TIME_ONLY)) {
        if (g_now_playing.state != RF_NP_STOPPED && g_now_playing.seq == seq) {
            g_now_playing.state = state;
            g_now_playing.elapsed_s = np_get_u32_le(&f->payload[3]);
            g_now_playing.duration_s = np_get_u32_le(&f->payload[7]);
            g_now_playing.updated_ms = get_monotonic_ms();
            if (np_view_visible()) g_screen_dirty = true;
        }
        return;
    } else {
        if (s_np_stage.seq != seq || s_np_stage.state == RF_NP_STOPPED) return;
        if (part == RF_NP_PART_TITLE2) {
            if (!(s_np_got & RF_NP_FLAG_HAS_TITLE2)) {
                np_copy_at(s_np_stage.title, sizeof(s_np_stage.title),
                           strnlen(s_np_stage.title, sizeof(s_np_stage.title) - 1), &f->payload[2], 23);
                s_np_got |= RF_NP_FLAG_HAS_TITLE2;
            }
        } else if (part == RF_NP_PART_ARTIST) {
            copy_text(s_np_stage.artist, sizeof(s_np_stage.artist), &f->payload[2], 23);
            s_np_got |= RF_NP_FLAG_HAS_ARTIST;
        } else if (part == RF_NP_PART_ARTIST2) {
            if (!(s_np_got & RF_NP_FLAG_HAS_ARTIST2)) {
                np_copy_at(s_np_stage.artist, sizeof(s_np_stage.artist),
                           strnlen(s_np_stage.artist, sizeof(s_np_stage.artist) - 1), &f->payload[2], 23);
                s_np_got |= RF_NP_FLAG_HAS_ARTIST2;
            }
        } else if (part == RF_NP_PART_APP) {
            copy_text(s_np_stage.device_id, sizeof(s_np_stage.device_id), &f->payload[2], 6);
            sanitize_ascii(s_np_stage.device_id, sizeof(s_np_stage.device_id));
            copy_text(s_np_stage.app, sizeof(s_np_stage.app), &f->payload[8], 17);
            s_np_got |= RF_NP_FLAG_HAS_APP;
        } else if (part == RF_NP_PART_TIME) {
            s_np_stage.elapsed_s = np_get_u32_le(&f->payload[3]);
            s_np_stage.duration_s = np_get_u32_le(&f->payload[7]);
            s_np_got |= RF_NP_FLAG_HAS_TIME;
        }
    }

    if ((s_np_got & s_np_stage.flags) == s_np_stage.flags) {
        finish_display_label(s_np_stage.title, sizeof(s_np_stage.title));
        finish_display_label(s_np_stage.artist, sizeof(s_np_stage.artist));
        finish_display_label(s_np_stage.app, sizeof(s_np_stage.app));
        s_np_stage.updated_ms = get_monotonic_ms();
        g_now_playing = s_np_stage;
        if (np_view_visible()) g_screen_dirty = true;
    }
}

/* RF_MSG_RECEIVER_INFO: shown once every part its first frame announces is there */
static void handle_receiver_frame(const rf_frame_t *f) {
    static remote_receiver_t stage;
    static uint8_t seq, missing;
    static bool open;
    const uint8_t *p = f->payload;
    if (p[0] == RF_RCV_PART_LEVEL) {
        memset(&stage, 0, sizeof(stage));
        seq = p[1];
        open = true;
        missing = p[2] & (RF_RCV_HAS_MODE | RF_RCV_HAS_SIGNAL | RF_RCV_HAS_INPUT);
        stage.shown = (p[2] & RF_RCV_SHOWN) != 0;
        stage.muted = (p[2] & RF_RCV_MUTED) != 0;
        stage.percent = p[3] <= 100 ? p[3] : RF_RCV_NO_VOLUME;
        copy_text(stage.device_id, sizeof(stage.device_id), &p[4], RF_RCV_ID_LEN);
        copy_text(stage.level, sizeof(stage.level), &p[4 + RF_RCV_ID_LEN], RF_RCV_LEVEL_LEN);
        if (p[2] & RF_RCV_SAME_TEXTS) {
            memcpy(stage.mode, g_receiver.mode, sizeof(stage.mode));
            memcpy(stage.signal, g_receiver.signal, sizeof(stage.signal));
            memcpy(stage.input, g_receiver.input, sizeof(stage.input));
        }
    } else if (!open || p[1] != seq) {
        return;
    } else if (p[0] == RF_RCV_PART_MODE) {
        copy_text(stage.mode, sizeof(stage.mode), &p[2], RF_RCV_TEXT_LEN);
        missing &= (uint8_t)~RF_RCV_HAS_MODE;
    } else if (p[0] == RF_RCV_PART_SIGNAL) {
        copy_text(stage.signal, sizeof(stage.signal), &p[2], RF_RCV_TEXT_LEN);
        missing &= (uint8_t)~RF_RCV_HAS_SIGNAL;
    } else if (p[0] == RF_RCV_PART_INPUT) {
        copy_text(stage.input, sizeof(stage.input), &p[2], RF_RCV_TEXT_LEN);
        missing &= (uint8_t)~RF_RCV_HAS_INPUT;
    }
    if (missing || !open) return;
    open = false;
    g_receiver = stage;
    if (g_screen_on) g_screen_dirty = true;
}

static void handle_hub_frame_body(const rf_frame_t *f) {
    switch (f->msg_type) {
        case RF_MSG_NOW_PLAYING:
            handle_now_playing_frame(f);
            break;
        case RF_MSG_RECEIVER_INFO: {
            handle_receiver_frame(f);
            if (f->flags & RF_FLAG_ACK_REQ) {
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
                rf_send_frame(&ack);
            }
            break;
        }

        case RF_MSG_ACTIVITY_SYNC: {
            if (f->payload[24] == RF_ACT_SYNC_QUERY || f->payload[24] == RF_ACT_SYNC_QUERY_SWITCHING) {
                uint64_t asked_ms = link_note_reply(f->seq, get_monotonic_ms()); /* answer to a sync query */
                /* The Hub reads the state, then sends; a notice can go out in between */
                if (asked_ms && asked_ms < s_last_notice_ms) {
                    printf("[*] Sync answer older than the last switch notice: ignored\n");
                    break;
                }
            } else {
                s_last_notice_ms = get_monotonic_ms();
            }
            char act_id[13] = {0};
            char act_name[24] = {0};
            /* The name ends before payload[24], the query-reply flag (rf_send_hub_activity_sync_slot()
               writes at most 21 name bytes after a short id and 14 after a long one) */
            if (f->payload[1] == '\0' || f->payload[2] == '\0' || f->payload[0] == '-') {
                /* Short ID format (1-2 byte ID, up to 21 byte name) */
                strncpy(act_id, (const char *)&f->payload[0], sizeof(act_id) - 1);
                memcpy(act_name, &f->payload[3], 21);
            } else if (f->payload[10] >= 0x20) {
                memcpy(act_id, f->payload, 10);
                memcpy(act_name, &f->payload[10], 14);
            } else {
                memcpy(act_id, f->payload, 12);
                memcpy(act_name, &f->payload[12], 12);
            }

            uint64_t now_ms = get_monotonic_ms();

            /* While config sync or OTA update is running, do not clobber sync screen with activity view */
            if (g_is_syncing_config || g_is_ota_updating) {
                if (f->payload[24] == RF_ACT_SYNC_STARTING || f->payload[24] == RF_ACT_SYNC_QUERY_SWITCHING) break; /* not running yet */
                strncpy(g_active_activity_id, act_id, sizeof(g_active_activity_id) - 1);
                strncpy(g_active_activity_name, act_name, sizeof(g_active_activity_name) - 1);
                /* The pad, the favourites grid or the gesture screen of another activity (or of none)
                   is not left up under the sync screen: its keys would act in the reported activity,
                   and later reports of it return early */
                if ((g_current_view == VIEW_NUMPAD && !numpad_is_for(act_id)) ||
                    (g_current_view == VIEW_FAVORITES && !favorites_is_for(act_id)) ||
                    (g_current_view == VIEW_GESTURES && !gestures_is_for(act_id))) remote_follow_hub_activity(act_id);
                break;
            }

            uint8_t sync_state = f->payload[24];

            /* The Hub started a switch: the switch screen follows it until its end notice. A sync
               query answered mid-switch says the same (a remote that woke or restarted). */
            if (sync_state == RF_ACT_SYNC_STARTING || sync_state == RF_ACT_SYNC_QUERY_SWITCHING) {
                s_hub_sends_start = true;
                /* A query sent while the screen is off (background poll or alarm wake): no switch
                   state, it would block the suspend, and no queries go out to end it. The first
                   query with the screen on shows the switch. */
                if (sync_state == RF_ACT_SYNC_QUERY_SWITCHING && !g_screen_on) break;
                g_switch_hub_heard_ms = now_ms;
                if (g_is_switching_activity && strcmp(act_id, g_switching_target_id) == 0) {
                    g_switch_hub_started = true; /* the switch this remote asked for */
                } else if (g_is_switching_activity || remote_view_follows_hub()) {
                    printf("[*] Hub started a switch to '%s' (%s)\n", act_name, act_id);
                    trigger_activity_switch_external(act_id, act_name);
                    g_switch_hub_started = true;
                } else if (sync_state == RF_ACT_SYNC_STARTING) {
                    printf("[*] Hub started a switch while view %d is open: screen kept\n", (int)g_current_view);
                }
                break;
            }

            /* The end of the shown switch: its target, or any activity once the Hub announced it
               (a switch that failed ends on the old one). That Hub answers a sync query with
               RF_ACT_SYNC_QUERY_SWITCHING while the switch runs: a plain answer means it is over,
               also when the end notice was lost. */
            if (g_is_switching_activity && (strcmp(act_id, g_switching_target_id) == 0 ||
                                            (g_switch_hub_started && (sync_state == RF_ACT_SYNC_COMPLETE ||
                                                                      sync_state == RF_ACT_SYNC_QUERY)))) {
                if (strcmp(act_id, "-1") == 0 || strcmp(g_active_activity_id, act_id) != 0)
                    memset(&g_now_playing, 0, sizeof(g_now_playing));
                strncpy(g_active_activity_id, act_id, sizeof(g_active_activity_id) - 1);
                strncpy(g_active_activity_name, act_name, sizeof(g_active_activity_name) - 1);
                printf("[*] Hub confirmed switch complete to '%s' (%s), unlocking screen\n", act_name, act_id);
                g_is_switching_activity = false;
                g_switch_hub_started = false;
                g_last_switch_completed_ms = now_ms;
                snprintf(g_switching_target_id, sizeof(g_switching_target_id), "%s", act_id);
                strncpy(g_last_switch_target_id, g_switching_target_id, sizeof(g_last_switch_target_id) - 1);
                remote_show_switch_target();
                g_selected_device_cmd = 0;
                if (g_screen_on) reset_idle_timer();
                g_screen_dirty = true;
                break;
            }

            if (g_initial_sync_received && strcmp(g_active_activity_id, act_id) == 0) {
                break;
            }

            uint8_t is_query_reply = f->payload[24];
            /* The wake is stamped with get_boot_ms() (fb_set_blank), which counts the time suspended */
            uint64_t time_since_wake = (s_last_wake_ms > 0) ? ms_since(get_boot_ms(), s_last_wake_ms) : 999999;
            uint64_t time_since_reconnect = (s_last_reconnect_ms > 0) ? (now_ms - s_last_reconnect_ms) : 999999;
            bool is_wake_or_reconnect = (time_since_wake < 6000 || time_since_reconnect < 6000);
            bool is_state_catchup = (!g_initial_sync_received || is_query_reply == 0x01 || is_wake_or_reconnect);

            if (is_state_catchup) {
                g_initial_sync_received = true;
                printf("[*] Hub Activity Sync (catch-up: wake=%llums rec=%llums qreply=%d): id=%s name=%s (already running, no switch overlay)\n",
                       (unsigned long long)time_since_wake, (unsigned long long)time_since_reconnect, is_query_reply, act_id, act_name);
                if (strcmp(act_id, "-1") == 0 || strcmp(g_active_activity_id, act_id) != 0)
                    memset(&g_now_playing, 0, sizeof(g_now_playing));
                strncpy(g_active_activity_id, act_id, sizeof(g_active_activity_id) - 1);
                strncpy(g_active_activity_name, act_name, sizeof(g_active_activity_name) - 1);
                strncpy(g_last_switch_target_id, act_id, sizeof(g_last_switch_target_id) - 1);
                g_last_switch_completed_ms = now_ms;
                remote_follow_hub_activity(act_id); /* the user's page stays outside home and activity screens */
                g_selected_device_cmd = 0;
                if (g_screen_on) reset_idle_timer();
                g_screen_dirty = true;
                break;
            }

            printf("[*] Hub Activity Sync (live change): id=%s name=%s\n", act_id, act_name);
            bool is_recent_same_switch = (strcmp(g_last_switch_target_id, act_id) == 0 && (now_ms - g_last_switch_completed_ms < 20000));
            if (!g_is_switching_activity && !is_recent_same_switch) {
                if (s_hub_sends_start) {
                    /* This Hub announces its switches: one that was not shown is over now */
                    strncpy(g_last_switch_target_id, act_id, sizeof(g_last_switch_target_id) - 1);
                    g_last_switch_completed_ms = now_ms;
                    remote_follow_hub_activity(act_id);
                } else if (remote_view_follows_hub()) {
                    trigger_activity_switch_external(act_id, act_name);
                } else {
                    /* Settings, pairing or the device browser stay on screen: no progress bar over
                       them, the new activity is there when the user goes back */
                    printf("[*] Hub changed the activity while view %d is open: screen kept\n", (int)g_current_view);
                    strncpy(g_last_switch_target_id, act_id, sizeof(g_last_switch_target_id) - 1);
                    g_last_switch_completed_ms = now_ms;
                }
            }
            if (strcmp(act_id, "-1") == 0 || strcmp(g_active_activity_id, act_id) != 0)
                memset(&g_now_playing, 0, sizeof(g_now_playing));
            strncpy(g_active_activity_id, act_id, sizeof(g_active_activity_id) - 1);
            strncpy(g_active_activity_name, act_name, sizeof(g_active_activity_name) - 1);
            g_selected_device_cmd = 0;
            if (g_screen_on) reset_idle_timer();
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_CONFIG_END: {
            bool start_stream = false;
            uint8_t phase = f->payload[0];
            uint8_t version = f->payload[1];
            printf("[*] CONFIG_END: phase=%s version=%d\n", phase == 0 ? "clear" : "complete", version);
            if (phase == 0x00) {
                pthread_mutex_lock(&g_sync_lock);
                g_is_syncing_config = true;
                g_sync_start_ms = get_monotonic_ms();
                g_sync_last_packet_ms = g_sync_start_ms;
                g_sync_chunk_count = 0;
                g_sync_total = f->payload[2] | (f->payload[3] << 8); /* 0 from older Hubs */
                g_rf_activity_count = 0;
                g_rf_device_count = 0;
                g_rf_dev_cmd_count = 0;
                g_rf_button_count = 0;
                g_rf_step_count = 0;
                g_confirm_key_count = 0;
                memset(g_off_nav_keys, 0, sizeof(g_off_nav_keys));
                remote_ha_clear();
                init_act_triggers();
                pthread_mutex_unlock(&g_sync_lock);
                g_screen_dirty = true;
                start_stream = (f->payload[4] == 1); /* the rest of the push comes streamed */
            } else {
                /* Tested under the lock: the main loop gives up on a stalled sync under it too,
                   and then restores the saved config; the new version must not be stamped on it */
                pthread_mutex_lock(&g_sync_lock);
                bool in_sync = g_is_syncing_config;
                if (in_sync) {
                    g_is_syncing_config = false;
                    g_config_version = version;
                    g_has_hub_config = true;
                    g_update_config_available = false;
                    save_rf_config();
                    build_activity_list();
                    if (!has_configured_activities() && g_current_view == VIEW_ACTIVITIES) {
                        open_device_browser();
                    }
                }
                pthread_mutex_unlock(&g_sync_lock);
                /* A resend after our ACK was lost is fine to ACK again. Any other "complete"
                   arrived after this remote gave up on the sync; don't stamp its version on
                   the restored config, and leave it unACKed so the Hub reports the failure. */
                if (!in_sync && version != g_config_version) {
                    printf("[-] Ignoring CONFIG_END complete v%d outside a sync\n", version);
                    break;
                }
                g_screen_dirty = true;
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            if (start_stream) stream_start(); /* after the ACK: the Hub waits for it in RF_PM_ACTIVE */
            break;
        }

        case RF_MSG_ACTIVITY_LIST_CHUNK: {
            sync_touch_chunk();
            uint8_t idx = f->payload[0];
            if (idx < MAX_RF_ACTIVITIES) {
                uint8_t itype = 0;
                uint16_t icon_id = (uint16_t)f->payload[23] | ((uint16_t)f->payload[24] << 8);
                if (f->payload[2] < 0x20) {
                    itype = f->payload[2];
                    if (f->payload[4] == '\0' || f->payload[5] == '\0' || f->payload[3] == '-') {
                        /* Short ID format (1-2 byte ID + null terminator): up to 17 bytes for activity name */
                        strncpy(g_rf_activities[idx].id, (const char *)&f->payload[3], sizeof(g_rf_activities[0].id) - 1);
                        g_rf_activities[idx].id[sizeof(g_rf_activities[0].id) - 1] = '\0';
                        char tmp_name[18] = {0};
                        memcpy(tmp_name, &f->payload[6], 17);
                        strncpy(g_rf_activities[idx].name, tmp_name, sizeof(g_rf_activities[0].name) - 1);
                        g_rf_activities[idx].name[sizeof(g_rf_activities[0].name) - 1] = '\0';
                    } else if (f->payload[11] >= 0x20) {
                        memcpy(g_rf_activities[idx].id, &f->payload[3], 8);
                        g_rf_activities[idx].id[8] = '\0';
                        char tmp_name[13] = {0};
                        memcpy(tmp_name, &f->payload[11], 12);
                        strncpy(g_rf_activities[idx].name, tmp_name, sizeof(g_rf_activities[0].name) - 1);
                        g_rf_activities[idx].name[sizeof(g_rf_activities[0].name) - 1] = '\0';
                    } else {
                        memcpy(g_rf_activities[idx].id, &f->payload[3], 10);
                        g_rf_activities[idx].id[10] = '\0';
                        char tmp_name[11] = {0};
                        memcpy(tmp_name, &f->payload[13], 10);
                        strncpy(g_rf_activities[idx].name, tmp_name, sizeof(g_rf_activities[0].name) - 1);
                        g_rf_activities[idx].name[sizeof(g_rf_activities[0].name) - 1] = '\0';
                    }
                } else {
                    memcpy(g_rf_activities[idx].id, &f->payload[2], 10);
                    g_rf_activities[idx].id[10] = '\0';
                    char tmp_name[12] = {0};
                    memcpy(tmp_name, &f->payload[12], 11);
                    strncpy(g_rf_activities[idx].name, tmp_name, sizeof(g_rf_activities[0].name) - 1);
                    g_rf_activities[idx].name[sizeof(g_rf_activities[0].name) - 1] = '\0';
                }
                sanitize_ascii(g_rf_activities[idx].id, sizeof(g_rf_activities[idx].id));
                sanitize_display(g_rf_activities[idx].name, sizeof(g_rf_activities[idx].name));
                g_rf_activities[idx].icon_id = icon_id;
                g_rf_activities[idx].dev_count = 0; /* RF_MSG_ACT_DEVICES_CHUNK follows on Hubs that send it */
                g_rf_activities[idx].ui_flags = 0;
                memset(g_rf_activities[idx].nav_keys, 0, sizeof(g_rf_activities[idx].nav_keys));
                map_icon_type_to_str(itype, g_rf_activities[idx].name, g_rf_activities[idx].icon, sizeof(g_rf_activities[idx].icon));
                if (idx >= g_rf_activity_count) g_rf_activity_count = idx + 1;
                printf("[*] Activity chunk %d: %s (%s, icon=%s, icon_id=0x%04X)\n", idx, g_rf_activities[idx].name, g_rf_activities[idx].id, g_rf_activities[idx].icon, icon_id);
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_DEVICE_LIST_CHUNK: {
            sync_touch_chunk();
            uint8_t idx = f->payload[0];
            if (idx < MAX_RF_DEVICES) {
                uint8_t itype = 0;
                uint16_t icon_id = (uint16_t)f->payload[23] | ((uint16_t)f->payload[24] << 8);
                if (f->payload[2] < 0x20) {
                    itype = f->payload[2];
                    memcpy(g_rf_devices[idx].id, &f->payload[3], 4);
                    g_rf_devices[idx].id[4] = '\0';
                    char tmp_name[17] = {0};
                    memcpy(tmp_name, &f->payload[7], 16);
                    strncpy(g_rf_devices[idx].name, tmp_name, sizeof(g_rf_devices[0].name) - 1);
                    g_rf_devices[idx].name[sizeof(g_rf_devices[0].name) - 1] = '\0';
                } else {
                    memcpy(g_rf_devices[idx].id, &f->payload[2], 4);
                    g_rf_devices[idx].id[4] = '\0';
                    char tmp_name[18] = {0};
                    memcpy(tmp_name, &f->payload[6], 17);
                    strncpy(g_rf_devices[idx].name, tmp_name, sizeof(g_rf_devices[0].name) - 1);
                    g_rf_devices[idx].name[sizeof(g_rf_devices[0].name) - 1] = '\0';
                }
                sanitize_ascii(g_rf_devices[idx].id, sizeof(g_rf_devices[idx].id));
                sanitize_display(g_rf_devices[idx].name, sizeof(g_rf_devices[idx].name));
                g_rf_devices[idx].icon_id = icon_id;
                map_icon_type_to_str(itype, g_rf_devices[idx].name, g_rf_devices[idx].icon, sizeof(g_rf_devices[idx].icon));
                if (idx >= g_rf_device_count) g_rf_device_count = idx + 1;
                printf("[*] Device chunk %d: %s (%s, icon=%s, icon_id=0x%04X)\n", idx, g_rf_devices[idx].name, g_rf_devices[idx].id, g_rf_devices[idx].icon, icon_id);
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_ACT_DEVICES_CHUNK: {
            /* [0] activity index, [1] activity total, [2] bit 7=append, bits 0..6=device count, [3..24] device indexes */
            sync_touch_chunk();
            uint8_t idx = f->payload[0];
            if (idx < MAX_RF_ACTIVITIES) {
                int append = (f->payload[2] & 0x80) != 0;
                int n = f->payload[2] & 0x7F;
                if (n > 22) n = 22;
                if (!append) g_rf_activities[idx].dev_count = 0;
                for (int i = 0; i < n && g_rf_activities[idx].dev_count < MAX_RF_DEVICES; i++) {
                    if (f->payload[3 + i] < MAX_RF_DEVICES) {
                        g_rf_activities[idx].devs[g_rf_activities[idx].dev_count++] = f->payload[3 + i];
                    }
                }
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        case RF_MSG_BUTTON_ICON: {
            /* [0] index in the button list, [1..2] icon id (little endian), [3] layout/confirm flags */
            sync_touch_chunk();
            uint8_t idx = f->payload[0];
            if (idx < MAX_RF_BUTTONS) {
                uint16_t icid = (uint16_t)(f->payload[1] | (f->payload[2] << 8));
                if (icid) g_rf_buttons[idx].icon_id = icid;
                uint8_t bf = f->payload[3];
                g_rf_buttons[idx].width = bf & RF_BTN_WIDTH_MASK;
                g_rf_buttons[idx].icon_only = (bf & RF_BTN_FLAG_ICON_ONLY) ? 1 : 0;
                g_rf_buttons[idx].confirm = (bf & RF_BTN_FLAG_CONFIRM) ? 1 : 0;
                g_rf_buttons[idx].has_long = (bf & RF_BTN_FLAG_HAS_LONG) ? 1 : 0;
                g_rf_buttons[idx].has_double = (bf & RF_BTN_FLAG_HAS_DOUBLE) ? 1 : 0;
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        case RF_MSG_NAME_TAIL_CHUNK: {
            /* [0] 0 = activity, 1 = device, [1] index, [2] offset in the name, [3..24] name bytes */
            sync_touch_chunk();
            char *name = NULL;
            size_t size = 0;
            if (f->payload[0] == 0 && f->payload[1] < MAX_RF_ACTIVITIES) {
                name = g_rf_activities[f->payload[1]].name;
                size = sizeof(g_rf_activities[0].name);
            } else if (f->payload[0] == 1 && f->payload[1] < MAX_RF_DEVICES) {
                name = g_rf_devices[f->payload[1]].name;
                size = sizeof(g_rf_devices[0].name);
            }
            if (f->payload[0] == 2 && f->payload[1] < g_rf_button_count &&
                (g_rf_buttons[f->payload[1]].context_type == RF_CTYPE_SCREEN_BTN ||
                 g_rf_buttons[f->payload[1]].context_type == RF_CTYPE_FAVORITE)) {
                name = g_rf_buttons[f->payload[1]].label;
                size = sizeof(g_rf_buttons[0].label);
                /* Never concatenate out-of-order label fragments into corrupt text. */
                if (f->payload[2] > strlen(name)) name = NULL;
            }
            if (name) {
                size_t off = f->payload[2];
                size_t len = strlen(name);
                if (off > len) off = len; /* never leave a gap if an earlier part was lost */
                if (off < size - 1) {
                    size_t n = size - 1 - off;
                    if (n > 22) n = 22;
                    memcpy(name + off, &f->payload[3], n);
                    name[off + n] = '\0';
                    sanitize_display(name, size);
                }
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_DEVICE_CMD_CHUNK: {
            /* [0] device index, [1] command index, [2] command total, [3..24] name */
            sync_touch_chunk();
            char cname[23] = {0};
            memcpy(cname, &f->payload[3], 22);
            if (f->payload[0] < MAX_RF_DEVICES && cname[0]) {
                /* Keep the byte prefix used by the Hub to resolve this command.
                 * A final partial UTF-8 character is removed only for drawing. */
                sanitize_display(cname, sizeof(cname));
                store_rf_dev_cmd(f->payload[0], f->payload[1], cname);
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        case RF_MSG_DEVICE_CMD_ICONS: {
            /* [0] device index, [1] first command index, [2] count (1..7),
             * [3+3k..5+3k] icon_id LE, flags (RF_BTN_FLAG_ICON_ONLY | RF_BTN_FLAG_CONFIRM) */
            sync_touch_chunk();
            uint8_t dev_idx = f->payload[0];
            uint8_t first = f->payload[1];
            uint8_t count = f->payload[2];
            if (dev_idx < MAX_RF_DEVICES && count >= 1 && count <= RF_DEVICE_CMD_ICONS_MAX &&
                (int)first + (int)count <= 256) {
                for (int k = 0; k < count; k++) {
                    uint8_t cidx = (uint8_t)(first + k);
                    uint16_t icid = (uint16_t)(f->payload[3 + 3 * k] | (f->payload[4 + 3 * k] << 8));
                    uint8_t dflags = (uint8_t)(f->payload[5 + 3 * k] & (RF_BTN_FLAG_ICON_ONLY | RF_BTN_FLAG_CONFIRM));
                    for (int j = 0; j < g_rf_dev_cmd_count; j++) {
                        if (g_rf_dev_cmds[j].dev_idx == dev_idx && g_rf_dev_cmds[j].cmd_idx == cidx) {
                            g_rf_dev_cmds[j].icon_id = icid;
                            g_rf_dev_cmds[j].flags = dflags;
                            break;
                        }
                    }
                }
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        case RF_MSG_BUTTON_LIST_CHUNK: {
            sync_touch_chunk();
            uint8_t idx = f->payload[0];
            if (idx < MAX_RF_BUTTONS) {
                g_rf_buttons[idx].context_type = f->payload[2];
                memcpy(g_rf_buttons[idx].context_id, &f->payload[3], 9);
                g_rf_buttons[idx].context_id[9] = '\0';
                memcpy(g_rf_buttons[idx].label, &f->payload[12], 12);
                g_rf_buttons[idx].label[12] = '\0';
                sanitize_ascii(g_rf_buttons[idx].context_id, sizeof(g_rf_buttons[idx].context_id));
                finish_display_label(g_rf_buttons[idx].label, sizeof(g_rf_buttons[idx].label));
                g_rf_buttons[idx].btn_index = f->payload[1];
                g_rf_buttons[idx].action_type = f->payload[24];
                g_rf_buttons[idx].icon_id = 0; /* its RF_MSG_BUTTON_ICON, if any, comes next */
                g_rf_buttons[idx].width = RF_BTN_WIDTH_FULL;
                g_rf_buttons[idx].icon_only = 0;
                g_rf_buttons[idx].confirm = 0;
                g_rf_buttons[idx].has_long = 0;
                g_rf_buttons[idx].has_double = 0;
                if (idx >= g_rf_button_count) g_rf_button_count = idx + 1;

                add_act_trigger(&g_rf_buttons[idx]);
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_ACT_FLAGS: {
            sync_touch_chunk();
            char ctx[13] = {0};
            memcpy(ctx, f->payload, 12);
            sanitize_ascii(ctx, sizeof(ctx));
            uint16_t *nav = NULL;
            if (strcmp(ctx, "-1") == 0) nav = g_off_nav_keys;
            for (int i = 0; !nav && i < g_rf_activity_count; i++) {
                if (strcmp(g_rf_activities[i].id, ctx) == 0) {
                    g_rf_activities[i].ui_flags = f->payload[12];
                    nav = g_rf_activities[i].nav_keys;
                }
            }
            if (nav) {
                bool has_nav = (f->payload[12] & RF_ACT_FLAG_NAV_KEYS) != 0;
                for (int r = 0; r < RF_NAV_ROLE_COUNT; r++) {
                    nav[r] = has_nav ? (uint16_t)((f->payload[13 + 2 * r] << 8) | f->payload[14 + 2 * r]) : 0;
                }
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_KEY_FEEDBACK:
            /* no ACK: the Hub sends it once. A kind this version does not know gives no pulse */
            if (f->payload[0] == RF_KEY_FEEDBACK_LONG) remote_haptic_tap();
            break;

        case RF_MSG_CONFIRM_KEY: {
            sync_touch_chunk();
            uint8_t cnt = f->payload[0];
            if (cnt > 2) cnt = 2;
            for (int k = 0; k < cnt; k++) {
                int off = 1 + k * 12;
                char ctx[13] = {0};
                memcpy(ctx, &f->payload[off], 9);
                sanitize_ascii(ctx, sizeof(ctx));
                bool ck_off = (f->payload[off + 9] & RF_CONFIRM_KEY_OFF) != 0;
                uint16_t code = (uint16_t)(f->payload[off + 10] | (f->payload[off + 11] << 8));
                if (!code || !ctx[0]) continue;
                bool dup = false;
                for (int i = 0; i < g_confirm_key_count; i++) {
                    if (g_confirm_keys[i].code == code && strcmp(g_confirm_keys[i].ctx, ctx) == 0) {
                        dup = true;
                        break;
                    }
                }
                if (!dup && g_confirm_key_count < MAX_CONFIRM_KEYS) {
                    copy_str(g_confirm_keys[g_confirm_key_count].ctx, sizeof(g_confirm_keys[0].ctx), ctx);
                    g_confirm_keys[g_confirm_key_count].code = code;
                    g_confirm_keys[g_confirm_key_count].off = ck_off;
                    g_confirm_key_count++;
                }
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        case RF_MSG_STEP_LIST_CHUNK: {
            sync_touch_chunk();
            uint8_t chunk_idx = f->payload[0];
            if (chunk_idx == 0) {
                g_rf_step_count = 0;
            }
            /* Stored at its index: a chunk the Hub sends again after a lost ACK replaces itself
             * instead of adding the step a second time */
            if (chunk_idx < MAX_RF_STEPS) {
                rf_act_step_t *st = &g_rf_steps[chunk_idx];
                st->step_idx = f->payload[1];
                st->total_steps = f->payload[2];
                strncpy(st->act_id, (char *)&f->payload[3], 9);
                st->act_id[9] = '\0';
                st->delay_ms = (uint16_t)f->payload[12] | ((uint16_t)f->payload[13] << 8);
                strncpy(st->name, (char *)&f->payload[14], 11);
                st->name[11] = '\0';
                st->warm_dev = strcmp(st->name, "Warmup") == 0 ? f->payload[21] : 0;
                if (chunk_idx >= g_rf_step_count) g_rf_step_count = chunk_idx + 1;
                printf("[*] Step chunk %d: act=%s step=%d/%d del=%d name='%s'\n",
                       chunk_idx, st->act_id, st->step_idx, st->total_steps, st->delay_ms, st->name);
            }
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_SETTINGS_PUSH: {
            g_brightness_val = f->payload[0];
            if (g_brightness_val < 1) g_brightness_val = 1;
            if (g_brightness_val > 5) g_brightness_val = 5;
            g_touch_enabled = (f->payload[1] != 0);
            bool prev_gyro = g_gyro_enabled;
            g_gyro_enabled = (f->payload[2] != 0);
            if (g_gyro_enabled != prev_gyro && g_gyro_fd >= 0) init_gyro_interrupt();
            g_timeout_seconds = rf_clamp_screen_timeout(((int)f->payload[3] << 8) | f->payload[4]);
            /* payload[5..7]: the NAV toggle key and mode of older firmware, ignored */
            g_confirm_activity = (f->payload[8] != 0);
            if (f->payload[9] >= 1 && f->payload[9] <= 3) g_touch_sensitivity = f->payload[9];

            /* Extended settings fields */
            /* payload[11]: the accelerometer rate of older Hubs, ignored (the stock rate is fixed) */
            if (f->payload[12] <= 2) g_btn_backlight_mode = f->payload[12];
            if (f->payload[13] <= 23) g_night_start_hour = f->payload[13];
            if (f->payload[14] <= 23) g_night_end_hour = f->payload[14];
            /* f->payload[15] was usbeth (now automatic on USB connection) */
            bool prev_no_screen = g_no_screen_mode;
            g_no_screen_mode = (f->payload[17] != 0);
            if (f->payload[18] == 1) g_cap_buttons_enabled = true;
            else if (f->payload[18] == 2) g_cap_buttons_enabled = false;
            if (f->payload[19] == 1) g_power_debug = true;
            else if (f->payload[19] == 2) g_power_debug = false;
            if (f->payload[20] < REMOTE_LANG_COUNT) {
                g_language = (remote_lang_t)f->payload[20];
            }
            if (rf_theme_name(f->payload[21])) apply_theme(rf_theme_name(f->payload[21]));
            g_physical_nav_enabled = (f->payload[23] == RF_NAV_KEYS_LEGACY);
            g_nav_keys_per_activity = (f->payload[23] == RF_NAV_KEYS_PER_ACTIVITY);
            if (nav_keys_lock_list()) {
                g_home_layout = HOME_LAYOUT_LIST;
                g_selected_activity = 0;
                home_select_running();
            } else if (rf_layout_name(f->payload[22]) && f->payload[22] - 1 != g_home_layout) {
                g_home_layout = f->payload[22] - 1; /* HOME_LAYOUT_* in rf_layout_name() order */
                g_selected_activity = 0;
                home_select_running();
            }
            /* an older Hub sends 0 here: the remote's own Font Size and Number Pad stay */
            bool ui_opts = (f->payload[24] & RF_SET_UI_OPTS_VALID) != 0;
            int new_font = f->payload[24] & RF_SET_FONT_MASK;
            if (ui_opts && new_font <= RF_FONT_XLARGE && new_font != g_font_size) {
                g_font_size = new_font;
                pthread_mutex_lock(&g_render_mutex); /* frees the scaled fonts the renderer may draw with */
                theme_apply_font_size(g_font_size);
                pthread_mutex_unlock(&g_render_mutex);
            }
            if (ui_opts) {
                g_numpad_enabled = (f->payload[24] & RF_SET_NUMPAD_DISABLED) == 0;
                g_key_ack_enabled = (f->payload[24] & RF_SET_KEY_ACK_ENABLED) != 0;
            }

            if (g_no_screen_mode) {
                set_backlight_level(0);
                g_screen_on = false;
            } else if (g_screen_on) {
                /* Keep screen state during silent background syncs; new brightness applies on wake. */
                set_backlight_level(g_brightness_val);
            }
            save_settings_conf();
            printf("[*] Settings push: bright=%d touch=%d cap=%d gyro=%d timeout=%d confirm=%d sens=%d bl=%d night=%02d-%02d no_screen=%d pwrdbg=%d lang=%d\n",
                   g_brightness_val, g_touch_enabled, g_cap_buttons_enabled, g_gyro_enabled, g_timeout_seconds,
                   g_confirm_activity, g_touch_sensitivity,
                   g_btn_backlight_mode, g_night_start_hour, g_night_end_hour, g_no_screen_mode, g_power_debug, (int)g_language);
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);

            if (prev_no_screen && !g_no_screen_mode && !g_fb_mem) {
                /* Remote booted in headless mode; restart via watchdog to cleanly init framebuffer and touch */
                printf("[*] Screen re-enabled from WebUI. Restarting remote_ui to initialize display...\n");
                usleep(150000);
                _exit(0);
            }

            if (!g_no_screen_mode) {
                render_screen();
            }
            break;
        }

        case RF_MSG_TIME_SYNC: {
            uint32_t epoch = (uint32_t)f->payload[0] |
                            ((uint32_t)f->payload[1] << 8) |
                            ((uint32_t)f->payload[2] << 16) |
                            ((uint32_t)f->payload[3] << 24);
            uint8_t tz_len = f->payload[4];
            if (tz_len > 14) tz_len = 14;
            char tz_str[32] = {0};
            if (tz_len > 0) {
                memcpy(tz_str, &f->payload[5], tz_len);
                tz_str[tz_len] = '\0';
            }

            printf("[*] Remote RF TIME_SYNC received: epoch=%u tz=%s\n", epoch, tz_str);
            if (epoch > 1500000000U) {
                /* Only touch the clock and the RTC (an I2C write) when they are off */
                long drift = (long)time(NULL) - (long)epoch;
                if (drift > 1 || drift < -1) {
                    remote_set_clock((time_t)epoch);
                    set_msp430_rtc(epoch);
                }
            }
            if (tz_str[0]) {
                char full_tz[64] = {0};
                expand_timezone(tz_str, full_tz, sizeof(full_tz));
                if (full_tz[0]) {
                    bool tz_changed = (strcmp(g_timezone_str, full_tz) != 0);
                    strncpy(g_timezone_str, full_tz, sizeof(g_timezone_str) - 1);
                    g_timezone_str[sizeof(g_timezone_str) - 1] = '\0';
                    setenv("TZ", g_timezone_str, 1);
                    tzset();
                    /* /etc is on flash: write it only when something changed */
                    if (tz_changed || access("/etc/TZ", F_OK) != 0) {
                        FILE *ftz = fopen("/etc/TZ", "w");
                        if (ftz) {
                            fprintf(ftz, "%s\n", full_tz);
                            fclose(ftz);
                        }
                    }
                    if (tz_changed) {
                        save_settings_conf();
                        printf("[+] Timezone updated to: %s\n", g_timezone_str);
                    }
                }
            }

            /* Hub config version & update flags embedded at bytes 19..20 */
            uint8_t uflags = f->payload[19];
            uint8_t hub_ver = f->payload[20];
            g_hub_config_version = hub_ver;
            /* Any difference means the Hub has another config: its 8-bit version wraps from 255
             * to 1 and starts at 1 again when its file is lost, so "higher" missed those pushes.
             * 0 = the Hub reports no version. */
            g_update_config_available = (hub_ver != 0 && hub_ver != g_config_version);
            if ((uflags & 0x02) && g_hub_ota_version[0]) {
                g_update_ota_available = (harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0);
            } else if (!(uflags & 0x02)) {
                g_update_ota_available = false;
            }
            if (hub_ver != 0 && hub_ver != g_config_version && !g_is_syncing_config && !g_is_ota_updating) {
                static uint64_t last_ver_check_ms = 0;
                uint64_t now_ms = get_monotonic_ms();
                if (!sync_backoff_active(now_ms) && now_ms - last_ver_check_ms > 8000) {
                    last_ver_check_ms = now_ms;
                    printf("[*] Remote detected Hub config version mismatch (hub=%d, local=%d). Requesting full sync...\n",
                           hub_ver, g_config_version);
                    rf_send_full_sync_request();
                }
            }

            /* Hub RF Address embedded in payload bytes 21..24 */
            if (tz_len <= 16 && (f->payload[21] || f->payload[22] || f->payload[23] || f->payload[24])) {
                memcpy(g_paired_hub_addr, &f->payload[21], 4);
                printf("[+] Remote learned Hub RF Address from TIME_SYNC: %02X%02X%02X%02X\n",
                       g_paired_hub_addr[0], g_paired_hub_addr[1], g_paired_hub_addr[2], g_paired_hub_addr[3]);
            }
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_UPDATE_NOTIFY: {
            uint8_t uflags = f->payload[0];
            uint8_t hub_ver = f->payload[1];
            g_hub_config_version = hub_ver;
            if (uflags & 0x01) {
                g_update_config_available = (hub_ver != 0 && hub_ver != g_config_version);
            } else {
                g_update_config_available = false;
            }
            if (uflags & 0x02) {
                char ota_v[16];
                snprintf(ota_v, sizeof(ota_v), "%d.%d.%d",
                         f->payload[2], f->payload[3], f->payload[4]);
                if (harmony_version_compare(ota_v, HARMONY_REMOTE_VERSION) > 0) {
                    g_update_ota_available = true;
                    snprintf(g_hub_ota_version, sizeof(g_hub_ota_version), "v%s", ota_v);
                } else {
                    g_update_ota_available = false;
                    g_hub_ota_version[0] = '\0';
                }
            } else {
                g_update_ota_available = false;
            }
            printf("[*] Remote received UPDATE_NOTIFY: flags=0x%02X, cfg_ver=%d, ota_ver=%s (ota_avail=%d)\n",
                   uflags, hub_ver, g_hub_ota_version, g_update_ota_available);
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_UNPAIR_NOTIFY: {
            printf("[*] Remote: received UNPAIR_NOTIFY from Hub! Unpairing...\n");
            rf_perform_unpair_cleanup(false);
            show_notice("Hub unpaired this remote", 4000);
            break;
        }

        case RF_MSG_CONFIG_PULL_REQ: {
            printf("[*] Remote: received CONFIG_PULL_REQ from Hub, sending config backup...\n");
            send_remote_config_backup_rf();
            break;
        }

        case RF_MSG_SLEEP_REQ: {
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            /* Not in the middle of a config sync or an update (the transfer would be lost), a
             * pairing or an activity switch: the same gates as every other suspend */
            if (remote_suspend_blocked()) {
                printf("[*] Remote: SLEEP_REQ from Hub ignored: a sync, update, pairing or switch is running, or a key is held\n");
                break;
            }
            printf("[*] Remote: received SLEEP_REQ from Hub. Suspending to RAM...\n");
            usleep(50000); /* allow RF ACK TX to complete before suspend */
            fb_set_blank(true);
            read_remote_battery();
            if (strcmp(g_battery_info.powersource, "battery") == 0) {
                enter_kernel_suspend();
            }
            break;
        }

        case RF_MSG_SLEEP_STATUS: {
            ui_sleep_on_status(f);
            if (f->flags & RF_FLAG_ACK_REQ) {
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
                rf_send_frame(&ack);
            }
            break;
        }

        case RF_MSG_HELP_STATUS: {
            ui_help_on_status(f);
            if (f->flags & RF_FLAG_ACK_REQ) {
                rf_frame_t ack;
                rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
                rf_send_frame(&ack);
            }
            break;
        }

        case RF_MSG_ACK:
            remote_rf_note_key_ack(f->payload[0]);
            remote_blob_note_ack(f); /* a blob to the Hub (a learned code) */
            remote_ha_note_ack(f->payload[0], f->payload[1]);
            break;

        /* Home Assistant devices (docs/HARMONY_RF_PROTOCOL.md 5.3) */
        case RF_MSG_HA_DEVICE:
        case RF_MSG_HA_TEXT: {
            sync_touch_chunk(); /* counted in CONFIG_END clear's total */
            if (f->msg_type == RF_MSG_HA_DEVICE) remote_ha_device_frame(f->payload);
            else remote_ha_text_frame(f->payload);
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            g_screen_dirty = true;
            break;
        }

        case RF_MSG_HA_STATE: {
            remote_ha_state_frame(f->payload);
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        case RF_MSG_HA_BRIDGE: {
            remote_ha_bridge_frame(f->payload);
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        case RF_MSG_PING: {
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            break;
        }

        case RF_MSG_WAKE: {
            rf_frame_t ack;
            rf_build_ack(&ack, g_remote_slot, f->seq, 0x00);
            rf_send_frame(&ack);
            if (!g_screen_on) printf("[*] Wake request from the Hub: turning the screen on\n");
            /* the power manager wakes the screen, as for a cradle change; with the screen already
             * on it restarts the idle timeout, so the screen does not go off right after */
            g_wake_requested = 1;
            break;
        }

        default:
            if (g_log_level >= LOG_LEVEL_DEBUG) {
                printf("[*] Remote: unknown Hub frame type 0x%02X\n", f->msg_type);
            }
            break;
    }
}

static void rf_pairing_succeeded(void) {
    g_pairing_state = 2;
    rf_forget_unpaired_hub();
    s_hub_sends_start = false; /* a new Hub: learnt again from its first start notice */
    if (g_current_view == VIEW_PAIRING || g_current_view == VIEW_NOT_PAIRED) g_current_view = VIEW_ACTIVITIES;
    rf_send_full_sync_request();
}

/* The radio's answer to 80 B2 01 (start pairing). The CC2544 runs the whole pairing before it
 * answers: the echo 10 FF 80 B2 01 .. is a completed pairing, 10 FF 8F 80 B2 04 a failed one. The
 * remote's radio sends no 4A event. Missed, the worker sent 80 B2 01 again a second later, which
 * took the radio back into pairing: the new link stayed down until the worker gave up after 30 s,
 * the screen said "pairing failed", and the link came up right after. */
static void rf_handle_pair_start_reply(void) {
    if (g_pairing_state != 1) return;
    printf("[+] Remote RF Pairing SUCCESS (radio answered start pairing)\n");
    rf_pairing_succeeded();
    rf_query_device_info(); /* the new Hub's address, for the pairing screen */
    render_screen();
}

void rf_handle_pairing_event(const uint8_t pkt[7]) {
    uint8_t pair_status = pkt[4];
    printf("[*] Remote RF CC2544 Pairing Event: status=0x%02X slot=%d\n", pair_status, pkt[1]);
    if (pkt[1] >= 1 && pkt[1] <= 15) {
        g_remote_slot = pkt[1];
    }
    if (pair_status == 0x00) {
        printf("[+] Remote RF Pairing SUCCESS! Paired to Hub on Slot %d\n", g_remote_slot);
        g_rf_link_connected = true;
        rf_pairing_succeeded();
    } else if (pair_status == 0x01) {
        printf("[*] Remote RF Pairing still in progress on Slot %d\n", g_remote_slot);
    } else {
        printf("[-] Remote RF Pairing failed / closed (status=0x%02X)\n", pair_status);
        g_pairing_state = 3;
    }
    render_screen();
}

void rf_handle_link_status(const uint8_t pkt[7]) {
    uint16_t wpid = (uint16_t)pkt[5] | ((uint16_t)pkt[6] << 8);
    /* Unpaired/empty slots (e.g. 0x0000 on Harmony Touch) can emit status 0x00 without a Hub peer */
    bool cc2544_lost = (pkt[4] & 0x40) != 0 || wpid == 0;
    link_note_status(!cc2544_lost, get_monotonic_ms());
    static uint64_t s_last_link_ok_ms = 0;
    if (!cc2544_lost) {
        s_last_link_ok_ms = get_monotonic_ms();
        if (!g_rf_link_connected) {
            g_rf_link_connected = true;
            g_screen_dirty = true;
        }
        if (g_pairing_state == 1) {
            g_pairing_state = 2;
            if (g_current_view == VIEW_PAIRING) {
                if (has_configured_activities()) {
                    g_current_view = VIEW_ACTIVITIES;
                } else {
                    open_device_browser();
                }
                render_screen();
            }
        } else if (g_pairing_state == 0) {
            g_pairing_state = 2;
        }
        if (g_activity_count <= 1 && !g_has_hub_config && !sync_backoff_active(get_monotonic_ms())) {
            rf_send_full_sync_request();
            render_screen();
        }
    } else if (g_screen_on) {
        if (get_monotonic_ms() - s_last_link_ok_ms > 6000) {
            if (g_rf_link_connected) {
                g_rf_link_connected = false;
                g_screen_dirty = true;
            }
        }
    }
    static bool s_prev_cc2544_lost = true;
    if (cc2544_lost != s_prev_cc2544_lost || g_log_level >= LOG_LEVEL_DEBUG) {
        s_prev_cc2544_lost = cc2544_lost;
        printf("[*] Remote RF CC2544 Link Status: %s (byte4=0x%02X byte5=0x%02X byte6=0x%02X, connected=%d)\n",
               cc2544_lost ? "LOST" : "ESTABLISHED", pkt[4], pkt[5], pkt[6], g_rf_link_connected);
        fflush(stdout);
    }
}

void *rf_rx_worker(void *arg) {
    (void)arg;
    uint8_t pkt[64];

    while (g_running) {
        if (g_rf_fd < 0) { usleep(100000); continue; }
        ssize_t n = read(g_rf_fd, pkt, sizeof(pkt));
        if (n <= 0) {
            if (n < 0 && errno != EINTR) usleep(50000);
            continue;
        }

        if (n == 7 && pkt[0] == 0x10 && pkt[2] == 0x41) {
            rf_handle_link_status(pkt);
            continue;
        }

        /* Pipe Device Info replies (11 FF 83 B5 <pipe> <data...>) */
        if (n >= 16 && pkt[0] == 0x11 && pkt[2] == 0x83 && pkt[3] == 0xB5) {
            uint8_t pipe = pkt[4];
            if (pipe == 0x03) {
                memcpy(g_remote_own_addr, &pkt[5], 4);
                printf("[+] Remote Own RF Address (pipe 0x03): %02X%02X%02X%02X\n",
                       g_remote_own_addr[0], g_remote_own_addr[1], g_remote_own_addr[2], g_remote_own_addr[3]);
            } else if (pipe == 0x20 || pipe == 0x30) {
                if (pipe == 0x20) rf_note_pipe20_reply(&pkt[12]);
                if (rf_hub_addr_is_stale(&pkt[12])) {
                    printf("[*] Remote radio still holds the unpaired Hub %02X%02X%02X%02X (pipe 0x%02X): ignored\n",
                           pkt[12], pkt[13], pkt[14], pkt[15], pipe);
                } else if (pkt[12] != 0 || pkt[13] != 0 || pkt[14] != 0 || pkt[15] != 0) {
                    memcpy(g_paired_hub_addr, &pkt[12], 4);
                    printf("[+] Remote Paired Hub Address (pipe 0x%02X): %02X%02X%02X%02X\n",
                           pipe, g_paired_hub_addr[0], g_paired_hub_addr[1], g_paired_hub_addr[2], g_paired_hub_addr[3]);
                }
            }
            if (g_current_view == VIEW_PAIRING) render_screen();
            continue;
        }

        if (n == 7 && pkt[0] == 0x10 && pkt[1] == 0xFF && pkt[2] == 0x80 && pkt[3] == 0xB2 && pkt[4] == 0x01) {
            rf_handle_pair_start_reply();
            continue;
        }

        if (n >= 5 && pkt[0] == 0x10 && pkt[2] == 0x4A) {
            rf_handle_pairing_event(pkt);
            continue;
        }

        /* Windowed OTA data frames have no message type (header 0x60, see rf_proto.h). Outside OTA
           mode (remote_ui restarted while the Hub still sends a transfer) one is dropped: the byte
           where a typed frame has its type is part of the chunk index, and rf_is_valid_frame()
           below would take it for an unpair notice, a settings push or a sleep request. */
        if (n >= 32 && pkt[0] == 0x20 && RF_IS_HUB_SUBID(pkt[2]) && (pkt[4] & 0xE0) == RF_OTA_HDR_DATA) {
            if (!g_is_ota_updating && (remote_blob_active() || remote_plugin_blob_active())) {
                /* the same frames carry a blob (RF_MSG_BLOB_START): to the receiver that has it open */
                g_last_hub_frame_ms = get_monotonic_ms();
                if (remote_plugin_blob_active()) remote_plugin_blob_data(pkt);
                else remote_blob_data(pkt);
            } else if (g_is_ota_updating) {
                g_last_hub_frame_ms = get_monotonic_ms();
                pthread_mutex_lock(&g_ota_lock);
                handle_ota_data_frame(pkt);
                pthread_mutex_unlock(&g_ota_lock);
            }
            continue;
        }

        if (rf_is_valid_frame(pkt, (size_t)n)) {
            g_last_hub_frame_ms = get_monotonic_ms();
            rf_forget_unpaired_hub(); /* a Hub talks to us: paired again */
            if (!g_rf_link_connected) {
                g_rf_link_connected = true;
                g_screen_dirty = true;
            }
            if (g_pairing_state == 1) {
                g_pairing_state = 2;
                if (g_current_view == VIEW_PAIRING || g_current_view == VIEW_NOT_PAIRED) {
                    g_current_view = VIEW_ACTIVITIES;
                    g_screen_dirty = true;
                }
            } else if (g_pairing_state == 0) {
                g_pairing_state = 2;
            }
            rf_frame_t f;
            memset(&f, 0, sizeof(f));
            if (pkt[0] == 0x20 && n >= 32) {
                if ((pkt[1] & 0x0F) >= 1 && (pkt[1] & 0x0F) <= 15) {
                    g_remote_slot = pkt[1] & 0x0F;
                }
                if ((pkt[4] & 0xE0) == 0x40 || (pkt[4] & 0xE0) == 0x60) {
                    f.report_id = 0x20;
                    f.dev_slot = pkt[1] & 0x0F;
                    f.sub_id = 0x12;
                    f.seq = (pkt[4] & 0x0F);
                    f.hdr_flag = pkt[4];
                    f.msg_type = pkt[5];
                    f.flags = pkt[6];
                    memcpy(f.payload, &pkt[7], sizeof(f.payload));
                } else {
                    memcpy(&f, pkt, sizeof(f));
                }
            } else if (pkt[0] == 0x12 && n >= 30) {
                if (pkt[1] >= 1 && pkt[1] <= 15) {
                    g_remote_slot = pkt[1];
                }
                if ((pkt[2] & 0xE0) == 0x40 || (pkt[2] & 0xE0) == 0x60) {
                    f.report_id = 0x20;
                    f.dev_slot = g_remote_slot;
                    f.sub_id = 0x12;
                    f.seq = (pkt[2] & 0x0F);
                    f.hdr_flag = pkt[2];
                    f.msg_type = pkt[3];
                    f.flags = pkt[4];
                    memcpy(f.payload, &pkt[5], sizeof(f.payload));
                } else {
                    f.report_id = 0x20;
                    f.dev_slot = g_remote_slot;
                    f.sub_id = 0x12;
                    f.seq = pkt[1];
                    f.hdr_flag = 0x40;
                    f.msg_type = pkt[2];
                    f.flags = pkt[3];
                    memcpy(f.payload, &pkt[4], sizeof(f.payload));
                }
            }
            /* One line per frame (every sync query is answered) only with debug logging: the log
               lives in RAM until remote_ui restarts */
            if (g_log_level >= LOG_LEVEL_DEBUG && !(g_is_ota_updating && f.msg_type == RF_MSG_OTA_CHUNK)) {
                printf("[*] RF RX -> Hub frame type=0x%02X seq=%d\n", f.msg_type, f.seq);
                fflush(stdout);
            }
            handle_hub_frame_remote(&f);
        } else {
            /* Not a standard frame — check if it's a 0x42 container with embedded data */
            if (n >= 32 && pkt[0] == 0x20 && pkt[2] == 0x42) {
                if (g_log_level >= LOG_LEVEL_DEBUG) printf("[*] RF RX eQuad container (0x42): parsing payload at offset 3\n");
                rf_frame_t f;
                memset(&f, 0, sizeof(f));
                f.report_id = 0x20;
                f.dev_slot = pkt[1];
                f.sub_id = 0x12;
                if ((pkt[4] & 0xE0) == 0x40 || (pkt[4] & 0xE0) == 0x60) {
                    f.seq = pkt[3];
                    f.hdr_flag = pkt[4];
                    f.msg_type = pkt[5];
                    f.flags = pkt[6];
                    memcpy(f.payload, &pkt[7], sizeof(f.payload));
                } else {
                    f.seq = pkt[3];
                    f.msg_type = pkt[4];
                    f.flags = pkt[5];
                    memcpy(f.payload, &pkt[6], sizeof(f.payload));
                }
                if ((f.msg_type >= RF_MSG_ACTIVITY_SYNC && f.msg_type <= RF_MSG_STEP_LIST_CHUNK) ||
                    (f.msg_type >= RF_MSG_BUTTON_PRESS && f.msg_type <= RF_MSG_SLEEP_REQ) ||
                    (f.msg_type >= RF_MSG_OTA_START && f.msg_type <= RF_MSG_ICON_END) ||
                    f.msg_type == RF_MSG_RECEIVER_INFO ||
                    (f.msg_type >= RF_MSG_BLOB_START && f.msg_type <= RF_MSG_PLUGIN_DATA) ||
                    f.msg_type == RF_MSG_ACK || f.msg_type == RF_MSG_PING) {
                    g_last_hub_frame_ms = get_monotonic_ms();
                    if (!g_rf_link_connected) {
                        g_rf_link_connected = true;
                        g_screen_dirty = true;
                    }
                    if (g_log_level >= LOG_LEVEL_DEBUG) {
                        printf("[*] RF RX 0x42 -> Hub frame type=0x%02X seq=%d\n", f.msg_type, f.seq);
                        fflush(stdout);
                    }
                    handle_hub_frame_remote(&f);
                }
            }
            if (pkt[0] != 0x20 || pkt[2] != 0x42) {
                printf("[*] Remote RF RX legacy (%zd bytes): ", n);
                for (ssize_t i = 0; i < n; i++) printf("%02X ", pkt[i]);
                printf("\n");
                fflush(stdout);
            }
        }
    }
    return NULL;
}
