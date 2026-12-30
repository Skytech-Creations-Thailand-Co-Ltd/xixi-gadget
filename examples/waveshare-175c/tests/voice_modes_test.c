// Host-only simulation. No ESP-IDF, microphone or live network required.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "../../../sdk/components/og_voice/ima.h"
#define OG_PCM_SAMPLES 320
#define OG_BULK_BYTES 3840
#define OG_BUFFERED 10
#define OG_K_PTT_DOWN 16
#define OG_K_MIC 17
#define OG_K_PTT_UP 18
#define OG_K_CANCEL 25
#define OG_OK 0
#define ESP_OK 0
#define pdPASS 1
#define pdTRUE 1
#define pdMS_TO_TICKS(ms) (ms)
#define xQueueReset(q) ((void)0)
#define xQueueReceive(...) 0
#define heap_caps_calloc(n,s,c) calloc(n,s)
#define xQueueCreateWithCaps(...) ((void*)1)
#define xTaskCreateWithCaps(...) 1
#define vQueueDeleteWithCaps(q) ((void)0)
typedef void *QueueHandle_t; typedef int UBaseType_t;
typedef struct { int rate,channels,bits,period; } og_audio_format_t;
typedef struct { const uint8_t *payload; size_t payload_length; } og_frame_view_t;
static int start(void *,og_audio_format_t *);
static int capture(void *,int16_t *,size_t,size_t *,int);
static struct ops { int (*audio_start)(void *,og_audio_format_t *);
    int (*audio_read)(void *,int16_t *,size_t,size_t *,int); } ops={start,capture};
static struct profile {struct ops *ops; void *driver_ctx;} profile={&ops,NULL};
static struct {struct profile *profile; bool ready,ptt_held,mic_failed;} g_ctx={&profile};
static bool visible=true, hide, overflow, disconnect;
static int reads, packets;
static bool xQueueSend(void *,void *,int);
static void og_set_state(const char *s) {}
static int tx_bytes, exits, failed_exit;
static bool tx_error;
static int last_kind, sends;
static int og_tx(int k,int f,const void *p,int n) {
    if (k==27) { assert(n==1 && *(const uint8_t*)p==1); return 0; }
    if (k<=25) {
        last_kind=k; sends++;
        if (k==17) assert(n==640 && ((const uint8_t*)p)[0]==42);
        return tx_error ? -1 : 0;
    }
    if (k==28) {
        assert(n>0 && n<=3840 && p);
        if (tx_error) return -1;
        tx_bytes+=n;
    } else {
        assert(k==29 && n==0);
        exits++;
        failed_exit=f;
    }
    return 0;
}
static int64_t now_us;
static int64_t esp_timer_get_time(void) {return now_us;}
#include "../../../sdk/components/og_voice/voice_modes.inc"
static uint8_t prefs;
uint8_t og_board_mode_flags(void) {return prefs;}
bool og_board_mode_save(unsigned index,bool value) {
    prefs=(prefs&~(1u<<index))|((unsigned)value<<index);
    return true;
}
bool og_board_recording_visible(void) {return visible;}
static int start(void *ctx,og_audio_format_t *fmt) {
    assert(visible && fmt->rate==16000 && fmt->channels==1);
    return 0;
}
static int capture(void *ctx,int16_t *samples,size_t n,size_t *count,int timeout) {
    *count=n;
    memset(samples,1,n*sizeof(*samples));
    assert(++reads<=26);
    if (hide && reads==3) visible=false;
    if (disconnect) reset_modes();
    else if (reads==26) assert(og_voice_double_press());
    return 0;
}
static meeting_packet_t sent[2];
static bool xQueueSend(void * q,void *data,int wait) {
    if (overflow && !wait) return false;
    assert(packets<2);
    sent[packets++]=*(meeting_packet_t*)data;
    return true;
}
static void simulate(bool display,bool full,bool dropped) {
    reset_modes(); reads=packets=0;
    visible=display; overflow=full; disconnect=dropped;
    g_ctx.ready=false; mode_support=true;
    og_frame_view_t begin={(const uint8_t*)"\1",1}, done={(const uint8_t*)"\0",1};
    mode_frame(&begin);
    assert(mode==MODE_IDLE && !og_voice_double_press());
    g_ctx.ready=true;
    og_voice_request_meeting();
    assert(!g_ctx.ready && button_request && !mode_pending);
    poll_meeting_request(100);
    assert(mode_pending && mode==MODE_IDLE);
    mode_frame(&begin);
    assert(mode==MODE_MEETING);
    record_meeting();
    if (dropped) {assert(reads==1 && !packets && mode==MODE_IDLE);return;}
    assert(mode==MODE_STOPPING);
    if (hide) {assert(reads==9 && packets==1 && sent[0].failed);}
    else if (full || !display) {
        assert(reads==(display?24:0) && packets==1 && sent[0].failed && sent[0].finish);
    } else {
        assert(reads==26 && packets==2 && sent[0].len==3840 && !sent[0].finish);
        assert(sent[1].finish && !sent[1].failed && sent[1].len==320);
    }
    tx_bytes=exits=failed_exit=0;
    for (int i=0; i<packets; i++) send_audio_packet(&sent[i]);
    assert(exits==1);
    if (full || !display || hide || tx_error) assert(failed_exit);
    else assert(!failed_exit && tx_bytes==4160);
    mode_frame(&done);
    send_audio_packet(&sent[0]);
    assert(exits==1);
    assert(mode==MODE_IDLE && g_ctx.ready);
}
int main(void) {
    init_modes(0);
    uint8_t pcm[640]={42};
    assert(enqueue_ptt(session_id,16,NULL,0));
    assert(enqueue_ptt(session_id,17,pcm,sizeof(pcm)));
    pcm[0]=0;
    assert(!sends);
    send_audio_packet(&sent[0]); assert(last_kind==16);
    send_audio_packet(&sent[1]); assert(last_kind==17);
    packets=0;
    assert(enqueue_ptt(session_id,18,NULL,0));
    send_audio_packet(&sent[0]); assert(last_kind==18);
    tx_error=true; send_audio_packet(&sent[1]); tx_error=false;
    send_audio_packet(&sent[0]); assert(last_kind==25);
    reset_modes();
    send_audio_packet(&sent[0]); assert(sends==5);
    overflow=true;
    assert(!enqueue_ptt(session_id,17,pcm,sizeof(pcm)));
    g_ctx.ready=true;
    og_voice_request_meeting();
    assert(!button_request && g_ctx.ready);
    mode_support=true;
    og_voice_request_meeting();
    poll_meeting_request(0);
    poll_meeting_request(5000000);
    assert(!mode_pending && g_ctx.ready && failed_exit);
    og_frame_view_t late={(const uint8_t*)"\1",1};
    mode_frame(&late);
    assert(mode==MODE_IDLE);
    controls_supported=true;
    og_frame_view_t offer={(const uint8_t*)"\2",1};
    g_ctx.ready=false; awaiting_proposal=true;
    mode_frame(&offer);
    assert(!proposal && g_ctx.ready); // buttons only
    for (unsigned a=3;a<=6;a++) {
        uint8_t byte=a;
        og_frame_view_t preference={&byte,1};
        g_ctx.ready=false; awaiting_proposal=true;
        mode_frame(&preference);
        assert(proposal==a && !button_request);
        og_voice_confirm();
        assert(g_ctx.ready && !proposal);
    }
    assert(prefs==3);
    awaiting_proposal=true; g_ctx.ready=false; mode_frame(&offer);
    assert(og_voice_confirming() && !button_request && !mode_pending);
    poll_meeting_request(10000000);
    og_voice_confirm(); assert(!button_request && g_ctx.ready);
    awaiting_proposal=true; g_ctx.ready=false; mode_frame(&offer);
    og_voice_confirm(); assert(button_request && !g_ctx.ready);
    simulate(true,false,false);
    simulate(false,false,false);
    simulate(true,true,false);
    simulate(true,false,true);
    tx_error=true; simulate(true,false,false); tx_error=false;
    hide=true; simulate(true,false,false);
    free(send_packet); free(record_packet);
    puts("Voice mode simulations passed");
}
