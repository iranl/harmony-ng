#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "remote/remote_fb.h"
#include "remote/remote_i18n.h"

static void visual(const char *s,const uint32_t *expected,size_t n) {
    uint32_t out[512]; size_t got=fb_text_visual(s,out,512);
    if (got!=n || memcmp(out,expected,n*sizeof(*out))) {
        fprintf(stderr,"Bidi failed for %s:",s);
        for(size_t i=0;i<got;i++) fprintf(stderr," %04x",out[i]);
        fputc('\n',stderr); assert(0);
    }
}
int main(void) {
    const uint32_t heb[]={0x5DD,0x5D5,0x5DC,0x5E9};
    visual("שלום",heb,4);
    const uint32_t mixed[]={'N','V','I','D','I','A',' ','1','2','3',' ',0x5DD,0x5D5,0x5DC,0x5E9};
    visual("שלום NVIDIA 123",mixed,15);
    const uint32_t paren[]={'(','1','2',':','3','4',')',' ',0x5DD,0x5D5,0x5DC,0x5E9};
    visual("שלום (12:34)",paren,12);
    const uint32_t ascii[]={'H','D','M','I',' ','2'};
    visual("HDMI 2",ascii,6);
    const uint32_t malformed[]={0xfffd};
    visual("\xd7",malformed,1);
    char out[64];
    for(size_t n=1;n<sizeof(out);n++) {
        memset(out,0x7f,sizeof(out));
        fb_fit_text_aa(out,n,"פעילויות ומכשירים NVIDIA 123",&g_font_main,100);
        assert(memchr(out,0,n));
        if(n<sizeof(out)) assert((unsigned char)out[n]==0x7f);
        uint32_t cp[512];size_t k=fb_text_visual(out,cp,512);
        for(size_t j=0;j<k;j++) assert(cp[j]!=0xfffd);
        assert(fb_text_width_aa(out,&g_font_main)<=100);
    }
    /* Unknown Unicode and malformed UTF-8: no reads after the terminating NUL. */
    for(int b=128;b<256;b++) {
        char bad[]={(char)b,0}; uint32_t cp[512];
        fb_text_visual(bad,cp,512);
        fb_draw_text_aa(0,0,bad,0xffff,&g_font_main);
    }
    assert(remote_lang_from_code("he")==REMOTE_LANG_HE);
    memset(g_backbuffer,0,sizeof(g_backbuffer));
    fb_draw_text_aa(5,5,"עברית",0xffff,&g_font_main);
    int lit=0;for(int i=0;i<FB_WIDTH*FB_HEIGHT;i++) if(g_backbuffer[i]) lit++;
    assert(lit>20);
    puts("PASS: Hebrew glyph rendering, bidi, mixed numbers/Latin, parentheses, UTF-8 fitting, malformed input, Hebrew UTF-8 rendering");
}
