#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_config.h"
#include "remote/remote_rf_sync.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_command_text.h"
static rf_frame_t sent;
static int have_sent, seen_he, seen_en, seen_trunc;
int __wrap_rf_send_frame(rf_frame_t *f) {
    if (f->msg_type == RF_MSG_DEVICE_CMD_INDEX) { sent = *f; have_sent++; }
    return 0;
}
void __wrap_fb_draw_text_aa(int x, int y, const char *text, uint16_t color, const font_aa_t *font) {
    (void)y; (void)color;
    size_t n = text ? strlen(text) : 0;
    assert(n == 0 || (unsigned char)text[n - 1] < 0xc0);
    if (text && !strcmp(text, "מאור כניסה")) {
        assert(x == (FB_WIDTH - fb_text_width_aa(text, font)) / 2); seen_he++;
    }
    if (text && !strcmp(text, "Entry Light")) {
        assert(x == (FB_WIDTH - fb_text_width_aa(text, font)) / 2); seen_en++;
    }
    if (text && !strcmp(text, "Aאבגדהוזחטי")) seen_trunc++;
}
bool __wrap_resolve_button_icon(const char *key, const char *label, char *path, size_t size) {
    (void)key; (void)label; (void)path; (void)size; return false;
}
int main(int argc, char **argv) {
    assert(argc == 2);
    const char *names[] = {"מאור_כניסה", "EntryLight", "אבגדהוזחטיכלמנסעפצקרשת", "Aאבגדהוזחטיכלמנסעפצקרשת", "1234567890123456789😀suffix", "12345678901234567890€suffix"};
    g_rf_fd = -1; g_rf_link_connected = false; g_rf_device_count = 1;
    strcpy(g_rf_devices[0].id,"18"); strcpy(g_rf_devices[0].name,"Home Assistant");
    for (int i=0; i<6; i++) {
        rf_frame_t f = {0}; f.msg_type = RF_MSG_DEVICE_CMD_CHUNK;
        f.payload[1] = i; f.payload[2] = 6;
        size_t n = strlen(names[i]); if (n>22) n=22;
        memcpy(f.payload+3,names[i],n);
        handle_hub_frame_remote(&f); handle_hub_frame_remote(&f);
        assert(g_rf_dev_cmd_count == i+1);
        assert(!memcmp(g_rf_dev_cmds[i].name,names[i],n));
        assert(g_rf_dev_cmds[i].name[n] == 0);
    }
    save_rf_config(); g_rf_dev_cmd_count = 0; load_rf_config();
    assert(g_rf_dev_cmd_count == 6);
    FILE *out = fopen(argv[1],"wb"); assert(out);
    g_rf_fd = 42; g_browse_dev=0;
    for (int i=0; i<6; i++) {
        device_browser_activate(i);
        assert(have_sent == i+1 && sent.payload[4] == i);
        assert(!memcmp(sent.payload,"18\0\0",4));
        size_t n = strlen(names[i]); if(n>20)n=20;
        assert(!memcmp(sent.payload+5,names[i],n));
        assert(fwrite(sent.payload,1,25,out)==25);
    }
    fclose(out);
    char display[23];
    remote_command_display_copy(display,sizeof(display),g_rf_dev_cmds[3].name);
    assert(!strcmp(display,"Aאבגדהוזחטי"));
    remote_command_display_copy(display,sizeof(display),g_rf_dev_cmds[4].name);
    assert(!strcmp(display,"1234567890123456789"));
    remote_command_display_copy(display,sizeof(display),g_rf_dev_cmds[5].name);
    assert(!strcmp(display,"12345678901234567890"));
    for (size_t size=1; size<=23; size++) {
        remote_command_display_copy(display,size,"מאור_כניסה");
        assert(strlen(display)<size);
        size_t n=strlen(display);
        assert(n==0 || (unsigned char)display[n-1] < 0xc0);
    }
    g_rf_fd=-1; g_fb_size=FB_SIZE; g_fb_mem=calloc(1,FB_SIZE); assert(g_fb_mem);
    g_current_view=VIEW_DEVICE_BROWSER; g_browse_dev=0; g_browse_sel=0;
    render_device_browser_view(); assert(seen_he && seen_en && seen_trunc);
    g_theme.flat_rows = true;
    render_device_browser_view();
    assert(seen_he == 2 && seen_en == 2 && seen_trunc == 2);
    free(g_fb_mem);
    puts("PASS: real RF receive, retry, save/reload, Hebrew RTL and English LTR drawing, actual outgoing command bytes and truncated UTF-8 display");
}
