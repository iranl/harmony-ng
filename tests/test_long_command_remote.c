#include <assert.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_config.h"
#include "remote/remote_theme.h"
#include "remote/remote_ui_scroll.h"
#include "remote/remote_rf_sync.h"
#include "remote/remote_rf.h"
#include "long_command_cases.h"

static uint64_t now = 10000;
uint64_t __wrap_get_monotonic_ms(void) { return now; }
static FILE *out;
static int sent, drawn;
int __wrap_rf_send_frame(rf_frame_t *f) {
    if (f->msg_type == RF_MSG_DEVICE_CMD_INDEX) {
        assert(f->payload[4] == sent && f->payload[0] == '4');
        assert(fwrite(f->payload,1,25,out)==25);
        sent++;
    }
    return 0;
}
void __wrap_ui_label(int x, int y, int w, int h, const char *s, const font_aa_t *font, uint16_t color, bool center) {
    (void)x; (void)y; (void)w; (void)h; (void)font; (void)color; (void)center;
    if (!strcmp(s, LONG_A)) drawn++;
}
int main(int argc, char **argv) {
    assert(argc==3);
    const char *names[]={LONG_A,LONG_B,LONG_C,LONG_D,"PowerOn"};
    assert(!memcmp(LONG_A,LONG_B,22));
    g_rf_fd=-1;
    for (int stream=0;stream<=1;stream++) {
        rf_frame_t clear={.msg_type=RF_MSG_CONFIG_END,.dev_slot=1};
        clear.payload[1]=7;
        clear.payload[4]=stream;
        handle_hub_frame_remote(&clear);
        g_rf_device_count=1;
        strcpy(g_rf_devices[0].name,"Home Assistant");
        strcpy(g_rf_devices[0].id,"4");
        FILE *in=fopen(argv[1],"rb"); assert(in);
        int t,seq=0;
        while ((t=fgetc(in))!=EOF) {
            rf_frame_t f={.msg_type=t,.dev_slot=1,.flags=stream?RF_FLAG_STREAM:0,.seq=seq++ & 15};
            assert(fread(f.payload,1,25,in)==25);
            if (seq==2 && !stream) {
                rf_frame_t gap=f;
                gap.payload[3]+=21;
                handle_hub_frame_remote(&gap);
                assert(strlen(g_rf_dev_cmds[0].name)==22);
            }
            handle_hub_frame_remote(&f);
            handle_hub_frame_remote(&f);
        }
        fclose(in);
        assert(seq>16 && g_rf_dev_cmd_count==5);
        clear.payload[0]=1;
        handle_hub_frame_remote(&clear);
        assert(!g_is_syncing_config);
        memset(g_rf_dev_cmds,0,sizeof(g_rf_dev_cmds));
        g_rf_dev_cmd_count=0;
        load_rf_config();
        assert(g_rf_dev_cmd_count==5);
        for(int i=0;i<5;i++){
            char expected[RF_CMD_LABEL_SIZE];
            rf_label_copy(expected,sizeof expected,names[i]);
            assert(!strcmp(expected,cmd_display_name(&g_rf_dev_cmds[i])));
            if(i!=3)assert(!strcmp(names[i],expected));
        }
    }
    g_fb_mem=calloc(1,FB_SIZE); assert(g_fb_mem); g_fb_size=FB_SIZE;
    g_current_view=VIEW_DEVICE_BROWSER; g_browse_dev=0; g_browse_sel=0;
    list_scroll_to(0);
    render_device_browser_view();
    assert(drawn > 0);
    puts("PASS: full command reaches current upstream device-page label renderer");
    out=fopen(argv[2],"wb");assert(out);
    g_rf_fd=42;
    for(int i=0;i<5;i++)if(i!=3) {
        sent=i;
        device_browser_activate(i);
        assert(sent==i+1);
    }
    fclose(out);free(g_fb_mem);
    puts("PASS: normal and streamed delivery, retries, gap rejection, UTF-8 limit and reload");
}
