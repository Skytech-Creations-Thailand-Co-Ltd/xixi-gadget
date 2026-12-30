// Included by og_voice.c. The capture task owns the mic. A separate bounded
// queue keeps network stalls out of I2S and never silently drops a segment.
#include <stdatomic.h>
enum { MODE_IDLE, MODE_STARTING, MODE_MEETING, MODE_STOPPING };
enum { K_MODE=27, K_RECORD=28, K_EXIT=29 };
static atomic_int mode;
static atomic_bool stop_requested;
extern bool og_board_recording_visible(void) __attribute__((weak));
static atomic_bool mode_support, transfer_failed, mode_pending, button_request;
static int64_t request_deadline; // capture task only
static atomic_uint session_id;
static atomic_bool controls_supported, awaiting_proposal;
static atomic_uint proposal;
static atomic_uint expires_ms;
extern uint8_t og_board_mode_flags(void) __attribute__((weak));
extern bool og_board_mode_save(unsigned index, bool voice) __attribute__((weak));

static uint8_t trigger_flags(void) {
    return controls_supported && og_board_mode_flags ? og_board_mode_flags() & 3u : 0;
}

bool og_voice_confirming(void) { return proposal!=0; }

typedef struct {
    unsigned epoch;
    uint16_t len;
    bool finish, failed;
    uint8_t ptt_kind;
    uint8_t data[OG_BULK_BYTES];
} meeting_packet_t;
static QueueHandle_t recording_queue;
static meeting_packet_t *record_packet, *send_packet;
bool og_voice_mode_active(void) { return proposal || button_request || mode_pending || mode != MODE_IDLE; }
bool og_voice_double_press(void) {
    if (!og_voice_mode_active()) return false;
    stop_requested = true;
    return true;
}
static void reset_modes(void) {
    session_id++;
    controls_supported=false; awaiting_proposal=false; proposal=0;
    mode_pending = false;
    button_request = false;
    mode_support = false;
    mode = MODE_IDLE;
    stop_requested = false;
    if (recording_queue) xQueueReset(recording_queue);
}
// Called only by the board after the full physical gesture. No PTT audio
// or speech-recognition result can authorize continuous capture.
void og_voice_request_meeting(void) {
    if (!g_ctx.ready || g_ctx.ptt_held || og_voice_mode_active()) return;
    if (!mode_support || !recording_queue) {
        og_set_state("mode_error");
        return;
    }
    g_ctx.mic_failed=false;
    stop_requested=false;
    g_ctx.ready=false;
    og_set_state("requesting");
    button_request=true;
}

static bool proposal_expired(int64_t now) {
    return (int32_t)((uint32_t)(now/1000)-expires_ms)>=0;
}

void og_voice_confirm(void) {
    unsigned action=atomic_exchange(&proposal,0);
    if (!action) return;
    if (!controls_supported || proposal_expired(esp_timer_get_time())) {
        if (controls_supported) { g_ctx.ready=true; og_set_state("ready"); }
        return;
    }
    if (action==2) {
        g_ctx.ready=true;
        if (trigger_flags()&1) og_voice_request_meeting();
        else og_set_state("mode_error");
    } else {
        bool ok=og_board_mode_save && og_board_mode_save((action-3)/2, !(action&1));
        g_ctx.ready=true;
        og_set_state(ok?"modes_saved":"mode_error");
    }
}

static void poll_meeting_request(int64_t now) {
    if (proposal && proposal_expired(now) && atomic_exchange(&proposal,0)) {
        g_ctx.ready=true;
        og_set_state("ready");
    }
    if (atomic_exchange(&button_request,false)) {
        if (!mode_support || stop_requested) {
            if (mode_support) { g_ctx.ready=true; og_set_state("ready"); }
            return;
        }
        const uint8_t start=1;
        request_deadline=now+5000000;
        mode_pending=true;
        if (og_tx(K_MODE,0,&start,1)!=ESP_OK && atomic_exchange(&mode_pending,false)) {
            g_ctx.ready=true;
            og_set_state("link_error");
        }
    } else if (mode_pending && (stop_requested || now>=request_deadline) &&
               atomic_exchange(&mode_pending,false)) {
        // Close the remote store even if its acknowledgement is late.
        og_tx(K_EXIT,1,NULL,0);
        g_ctx.ready=true;
        og_set_state("mode_error");
    }
}

static void send_meeting_packet(const meeting_packet_t *packet) {
    if (packet->epoch != session_id || (mode != MODE_MEETING && mode != MODE_STOPPING)) return;
    if (packet->len && !transfer_failed &&
        og_tx(K_RECORD, 0, packet->data, packet->len) != ESP_OK &&
        packet->epoch == session_id) transfer_failed = true;
    if (packet->finish && packet->epoch == session_id && mode == MODE_STOPPING) {
        if (og_tx(K_EXIT, packet->failed || transfer_failed, NULL, 0) != ESP_OK)
            og_set_state("link_error");
    }
}

// One producer, one FIFO. Release must never overtake the last PCM frame.
static bool enqueue_ptt(unsigned epoch, uint8_t kind, const void *pcm, uint16_t len) {
    if (epoch != session_id || len > OG_BULK_BYTES) return false;
    if (!recording_queue) return og_tx(kind,0,pcm,len)==ESP_OK;
    record_packet->epoch=epoch;
    record_packet->ptt_kind=kind;
    record_packet->len=len;
    if (len) memcpy(record_packet->data,pcm,len);
    return xQueueSend(recording_queue,record_packet,
                      kind==OG_K_CANCEL ? pdMS_TO_TICKS(3500) : 0)==pdTRUE;
}

static void send_audio_packet(const meeting_packet_t *packet) {
    if (!packet->ptt_kind) { send_meeting_packet(packet); return; }
    if (packet->epoch!=session_id) return;
    static bool failed;
    uint8_t kind=packet->ptt_kind;
    if (kind==OG_K_PTT_DOWN) failed=false;
    if (failed && kind==OG_K_MIC) return;
    if (failed && kind==OG_K_PTT_UP) kind=OG_K_CANCEL;
    if (kind==OG_K_CANCEL) mode_pending=false;
    uint16_t flags=kind==OG_K_PTT_DOWN ? trigger_flags() : 0;
    if (kind==OG_K_PTT_UP) awaiting_proposal=controls_supported;
    if (og_tx(kind,flags,packet->data,packet->len)!=ESP_OK && packet->epoch==session_id) {
        failed=true;
        g_ctx.ptt_held=false;
        mode_pending=false;
        og_set_state("link_error");
    }
}

static void meeting_sender(void *arg) {
    (void)arg;
    for (;;) {
        if (xQueueReceive(recording_queue, send_packet, portMAX_DELAY) == pdTRUE)
            send_audio_packet(send_packet);
    }
}

static void init_modes(UBaseType_t caps) {
    if (!OG_BUFFERED) return;
    record_packet = heap_caps_calloc(1,sizeof(*record_packet),caps);
    send_packet = heap_caps_calloc(1,sizeof(*send_packet),caps);
    if (!record_packet || !send_packet) return;
    recording_queue = xQueueCreateWithCaps(64,sizeof(meeting_packet_t),caps);
    if (!recording_queue) recording_queue = xQueueCreateWithCaps(16,sizeof(meeting_packet_t),caps);
    if (recording_queue && xTaskCreateWithCaps(meeting_sender,"meeting_tx",8192,NULL,5,NULL,caps)!=pdPASS) {
        vQueueDeleteWithCaps(recording_queue);
        recording_queue=NULL;
    }
}
static void record_meeting(void) {
    const unsigned epoch = session_id;
    og_audio_format_t fmt={16000,1,16,20000};
    bool fail = transfer_failed || stop_requested || g_ctx.profile->ops->audio_start(g_ctx.profile->driver_ctx,&fmt)!=OG_OK;
    og_ima_t encoder={0};
    size_t n=0;
    unsigned reads=0;
    int16_t samples[OG_PCM_SAMPLES];
    record_packet->epoch=epoch;
    record_packet->ptt_kind=0;
    record_packet->finish=false;
    while (!fail && !stop_requested && !transfer_failed && epoch==session_id && mode==MODE_MEETING) {
        // Never keep listening after the recording indicator disappears.
        if ((++reads % 10)==0 && !og_board_recording_visible()) { fail=true; break; }
        size_t count=0;
        if (g_ctx.profile->ops->audio_read(g_ctx.profile->driver_ctx,samples,OG_PCM_SAMPLES,&count,100)!=OG_OK ||
            !count || count>OG_PCM_SAMPLES) { fail=true; break; }
        for (size_t i=0; i<count; i++) {
            uint8_t code=og_ima_encode(&encoder,samples[i]);
            if (n&1) record_packet->data[n/2] |= code<<4;
            else record_packet->data[n/2] = code;
            if (++n == 2*OG_BULK_BYTES) {
                record_packet->len=OG_BULK_BYTES;
                if (!xQueueSend(recording_queue,record_packet,0)) {fail=true;break;}
                n=0; encoder=(og_ima_t){0};
            }
        }
    }
    if (epoch!=session_id || mode!=MODE_MEETING) return;
    mode=MODE_STOPPING;
    og_set_state("saving");
    record_packet->finish=true;
    record_packet->failed=fail || transfer_failed;
    record_packet->len=fail ? 0 : (n+1)/2;
    if (!xQueueSend(recording_queue,record_packet,pdMS_TO_TICKS(4000))) {
        transfer_failed=true;
        xQueueReset(recording_queue);
        og_set_state("meeting_error");
        og_tx(K_EXIT,1,NULL,0);
    }
}
static void mode_frame(const og_frame_view_t *v) {
    if (v->payload_length!=1) return;
    unsigned action=v->payload[0];
    if (action>=2) {
        if (!controls_supported || g_ctx.ready || mode!=MODE_IDLE ||
            !atomic_exchange(&awaiting_proposal,false)) return;
        if (action>6 || (action==2 && (!mode_support || !(trigger_flags()&1)))) {
            g_ctx.ready=true; og_set_state("mode_error"); return;
        }
        static const char *names[]={"confirm_rec","confirm_m0","confirm_m1","confirm_t0","confirm_t1"};
        og_set_state(names[action-2]);
        expires_ms=(uint32_t)(esp_timer_get_time()/1000)+10000u;
        proposal=action;
        return;
    }
    if (!mode_support) return;
    if (v->payload[0] > 1 || (v->payload[0] && (g_ctx.ready || !atomic_exchange(&mode_pending,false)))) return;
    if (v->payload[0]==1 && mode==MODE_IDLE && recording_queue) {
        transfer_failed=stop_requested;
        mode=MODE_STARTING; // Block power and settings while enabling the indicator.
        og_set_state("meeting");
        if (!og_board_recording_visible || !og_board_recording_visible()) transfer_failed=true;
        mode=MODE_MEETING;
    } else if (v->payload[0]==0 && mode==MODE_STOPPING) {
        mode=MODE_IDLE;
        stop_requested=false;
        g_ctx.ready=true; og_set_state("ready");
    }
}
