#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_config.h"
#include "remote/remote_rf_sync.h"
int main(void) {
    g_rf_fd=-1; g_rf_link_connected=false;
    g_language=REMOTE_LANG_HE;
    save_settings_conf();
    g_language=REMOTE_LANG_EN;
    load_settings_conf();
    assert(g_language==REMOTE_LANG_HE);
    rf_frame_t f={0}; f.msg_type=RF_MSG_SETTINGS_PUSH;
    f.payload[0]=3; f.payload[1]=1; f.payload[2]=1; f.payload[4]=30;
    f.payload[9]=2; f.payload[20]=6; /* Hub sends Hebrew */
    handle_hub_frame_remote(&f);
    assert(g_language==REMOTE_LANG_HE);
    assert(g_brightness_val==3 && g_touch_enabled && g_timeout_seconds==30);
    g_language=REMOTE_LANG_EN; load_settings_conf();
    assert(g_language==REMOTE_LANG_HE);
    remote_lang_cycle(); /* cycle wraps normally */
    assert(g_language==REMOTE_LANG_EN);
    f.payload[20]=1; handle_hub_frame_remote(&f);
    assert(g_language==REMOTE_LANG_DE);
    memset(&f, 0, sizeof(f));
    f.msg_type=RF_MSG_BUTTON_LIST_CHUNK;
    f.payload[0]=0; f.payload[2]=1;
    memcpy(&f.payload[3], "123", 3);
    memcpy(&f.payload[12], "סרט", 6);
    handle_hub_frame_remote(&f);
    assert(strcmp(g_rf_buttons[0].label, "סרט")==0);
    memset(&f.payload[12], 0, 12);
    memcpy(&f.payload[12], "מצב סרט סאונד", 12);
    handle_hub_frame_remote(&f);
    assert(strcmp(g_rf_buttons[0].label, "מצב סר")==0);
    memset(&f.payload[12], 0, 12);
    memcpy(&f.payload[12], "VolumeUp", 8);
    handle_hub_frame_remote(&f);
    assert(strcmp(g_rf_buttons[0].label, "VolumeUp")==0);
    const char *long_label="מצב סרט סאונד עם כפתור ארוך";
    memset(&f, 0, sizeof(f)); f.msg_type=RF_MSG_NAME_TAIL_CHUNK;
    f.payload[0]=2; f.payload[1]=0;
    for (size_t off=0; off<strlen(long_label); off+=22) {
        f.payload[2]=off; memset(&f.payload[3],0,22);
        size_t n=strlen(long_label)-off; if(n>22)n=22;
        memcpy(&f.payload[3],long_label+off,n);
        handle_hub_frame_remote(&f);
        handle_hub_frame_remote(&f); /* duplicate ACK retry must be idempotent */
    }
    assert(strcmp(g_rf_buttons[0].label,long_label)==0);
    save_rf_config();
    g_rf_buttons[0].label[0]=0;
    load_rf_config();
    assert(strcmp(g_rf_buttons[0].label,long_label)==0);
    char limit[RF_BUTTON_LABEL_SIZE];
    rf_label_copy(limit,sizeof(limit),"אבגדהוזחטיכלמנסעפצקרשתאבגדהוזחטיכלמנסעפצקרשת");
    assert(strlen(limit)==64);
    memset(&f,0,sizeof(f)); f.msg_type=RF_MSG_NAME_TAIL_CHUNK; f.payload[0]=2;
    for(size_t off=0;off<strlen(limit);off+=22){
        f.payload[2]=off;memset(f.payload+3,0,22);
        size_t n=strlen(limit)-off;if(n>22)n=22;memcpy(f.payload+3,limit+off,n);
        handle_hub_frame_remote(&f);
    }
    assert(!strcmp(g_rf_buttons[0].label,limit));
    f.payload[2]=250;handle_hub_frame_remote(&f); /* invalid offset ignored */
    assert(!strcmp(g_rf_buttons[0].label,limit));
    char odd[65];memset(odd,'A',63);odd[63]=0;
    char mixed[68];snprintf(mixed,sizeof(mixed),"%sא",odd);
    rf_label_copy(limit,sizeof(limit),mixed);assert(strlen(limit)==63);
    puts("PASS: Hebrew labels survive RF fragmentation/retries/save/reload and language settings round-trip");
}
