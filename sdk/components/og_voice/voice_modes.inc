// Included by og_voice.c. The capture task owns the mic. A separate bounded
// queue keeps network stalls out of I2S and never silently drops a segment.
#include <stdatomic.h>
enum { MODE_IDLE, MODE_STARTING, MODE_MEETING, MODE_STOPPING };
enum { K_MODE=27, K_RECORD=28, K_EXIT=29 };
static atomic_int mode;
static atomic_bool stop_requested;
extern bool og_board_recording_visible(void) __attribute__((weak));
static atomic_bool mode_support, transfer_failed, mode_pending;
static atomic_uint session_id;
typedef struct {
    unsigned epoch;
    uint16_t len;
    bool finish, failed;
    uint8_t ptt_kind;
    uint8_t data[OG_BULK_BYTES];
} meeting_packet_t;
static QueueHandle_t recording_queue;
static meeting_packet_t *record_packet, *send_packet;
bool og_voice_mode_active(void) { return mode != MODE_IDLE; }
bool og_voice_double_press(void) {
    if (!og_voice_mode_active()) return false;
    stop_requested = true;
    return true;
}
static void reset_modes(void) {
    session_id++;
    mode_pending = false;
    mode_support = false;
    mode = MODE_IDLE;
    stop_requested = false;
    if (recording_queue) xQueueReset(recording_queue);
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
    if (og_tx(kind,0,packet->data,packet->len)!=ESP_OK && packet->epoch==session_id) {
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
    if (!mode_support || v->payload_length!=1) return;
    if (v->payload[0] > 1 || (v->payload[0] && (g_ctx.ready || !atomic_exchange(&mode_pending,false)))) return;
    if (v->payload[0]==1 && mode==MODE_IDLE && recording_queue) {
        stop_requested=false; transfer_failed=false;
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
