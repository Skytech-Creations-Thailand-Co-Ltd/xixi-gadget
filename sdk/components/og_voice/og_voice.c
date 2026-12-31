/* og_voice.c — ESP-IDF 5.5.2 WSS PTT voice client (og bridge device side).
 * Component: sdk/components/og_voice. Public API declared in og_voice.h:
 *   esp_err_t og_voice_start(const og_device_profile_t *, const char *wss_url,
 *                            const char *secret_hex, void (*state)(const char *),
 *                            void (*progress)(uint8_t, uint16_t));
 *   void og_voice_button(bool held);
 * Protocol frames come from og_protocol.h (og_frame_encode_header / og_frame_decode).
 * No blocking work in websocket callbacks: capture and playback run in own tasks.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_crt_bundle.h"
#include "esp_sntp.h"
#include "esp_websocket_client.h"
#include "mbedtls/md.h"

#include "og_protocol.h"
#include "og_voice.h"
#include "ima.h"
#define OG_IMA_LIMIT 480000u
#define OG_IMA_START 0xffffu
#ifdef OG_J26
extern bool j26_active(void);
extern bool j26_begin_mic(void);
extern void j26_end_mic(void);
extern bool j26_read(int16_t *,size_t *);
extern bool j26_play(const int16_t *,size_t);
extern void j26_finish(void);
#endif

static const char *TAG = "og_voice";

#ifndef OG_OK
#define OG_OK 0
#endif

#define OG_HDR_LEN            12u
#define OG_PCM_SAMPLES        320u
#define OG_PCM_BYTES          (OG_PCM_SAMPLES * 2u)
#define OG_MAX_CAPTURE_MS     29000u
#define OG_PONG_TIMEOUT_MS    120000LL
#define OG_PING_INTERVAL_SEC  30
#if CONFIG_SPIRAM && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
#define OG_PLAY_QUEUE_LEN     160
#define OG_BUFFERED           10u
#else
#define OG_PLAY_QUEUE_LEN     24
#define OG_BUFFERED           0u
#endif
extern int og_board_speaker_volume(uint8_t command) __attribute__((weak));
#define OG_K_VOLUME 26u
#define OG_BULK_BYTES (6u * OG_PCM_BYTES)
#define OG_FLAG_ERROR         0x0001u

#define OG_K_HELLO      1u
#define OG_K_CHALLENGE  2u
#define OG_K_AUTH       3u
#define OG_K_READY      4u
#define OG_K_PTT_DOWN   16u
#define OG_K_MIC        17u
#define OG_K_PTT_UP     18u
#define OG_K_TURN_BEGIN 21u
#define OG_K_OUTPUT     23u
#define OG_K_TURN_END   24u
#define OG_K_CANCEL     25u

/* Bit 0 remains the legacy error flag. Only the high byte carries a stage. */
static const char *turn_error(uint16_t flags)
{
    switch (flags >> 8) {
    case 1: return "asr_error";
    case 2: return "turn_timeout";
    case 3: return "agent_error";
    case 4: return "tts_error";
    case 5: return "capture_error";
    case 6: return "agent_timeout";
    case 7: return "no_speech";
    case 8: return "mode_error";
    case 9: return "meeting_error";
    case 13: return "notes_busy";
    default: return "error";
    }
}

typedef struct {
    uint8_t  pcm[OG_PCM_BYTES];
    uint16_t len;
} og_pcm_t;

typedef struct {
    const og_device_profile_t *profile;
    char      profile_id[96];          /* copied at start */
    uint8_t   secret[32];              /* decoded secret */
    char      url[256];                /* copied at start */
    esp_websocket_client_handle_t ws;
    void (*state_cb)(const char *);
    void (*progress_cb)(uint8_t, uint16_t);
    SemaphoreHandle_t lock;
    QueueHandle_t    play_q;
    uint32_t   tx_seq;                 /* network order, starts at 1 per direction */
    uint8_t    *rxbuf, *mic_frame, *mic_pcm;
    volatile bool batch;
    uint8_t *compressed;
    uint32_t received;
    volatile bool ima;
    int64_t download_us;
    size_t     rxlen;
    int64_t    last_rx_us;
    int64_t    capture_start_us;
    volatile bool ptt_held;
    volatile bool ptt_capped;
    volatile bool headset;
    volatile bool ready;
    volatile bool mic_failed, playback_failed;
    int64_t last_chunk; unsigned max_chunk_gap;
    uint32_t total, played, rx_seq;
} og_ctx_t;

static og_ctx_t g_ctx;
#include <stdatomic.h>
static atomic_bool chirp;
extern void companion_answered(void) __attribute__((weak));
void companion_chirp(void){
    if(g_ctx.ready)atomic_store(&chirp,true);
}
static void soft_chirp(void){
#ifdef OG_J26
    extern bool j26_active(void);
    if(j26_active())return;
#endif
    og_audio_format_t fmt={16000,1,16,20000};
    if(g_ctx.profile->ops->audio_start(g_ctx.profile->driver_ctx,&fmt)!=OG_OK)return;
    int16_t pcm[320];
    for(unsigned k=0;k<4 && !g_ctx.ptt_held && g_ctx.ready;k++){
        for(int i=0;i<320;i++){
            int phase=i%(k<2?20:16);
            int wave=phase<8?phase-4:phase<16?12-phase:-4;
            pcm[i]=(int16_t)(wave*35*(i<160?i:319-i)/160);
        }
        if(g_ctx.profile->ops->audio_write(g_ctx.profile->driver_ctx,pcm,320,30)!=OG_OK)break;
    }
}

/* ---------------------------------------------------------------- helpers */

static void og_set_state(const char *s)
{
    if (g_ctx.state_cb) {
        g_ctx.state_cb(s);
    }
    ESP_LOGI(TAG, "state=%s", s);
}

static void og_report(uint8_t kind, uint16_t bytes)
{
    if (g_ctx.progress_cb) {
        g_ctx.progress_cb(kind, bytes);
    }
}

static int og_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int og_hex2bin(const char *hex, uint8_t *out, size_t outlen)
{
    size_t i;
    if (!hex || !out) return -1;
    if (strlen(hex) != outlen * 2) return -1;
    for (i = 0; i < outlen; i++) {
        int hi = og_nibble(hex[2 * i]);
        int lo = og_nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static void og_sntp_init_once(void)
{
    static bool done = false;
    if (done) return;
    done = true;
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();                    /* needed for TLS certificate date validation */
}

static esp_err_t og_tx(uint8_t kind, uint16_t flags, const uint8_t *payload, uint16_t len)
{
    // One capture task owns the larger microphone frame. Control messages
    // stay on their own stack because the WebSocket callback also uses og_tx.
    uint8_t ctrl_frame[OG_HDR_LEN + 128];
    uint8_t *frame = (kind == OG_K_MIC || kind == 28) ? g_ctx.mic_frame : ctrl_frame;
    const size_t capacity = (kind == OG_K_MIC || kind == 28) ? (OG_HDR_LEN + (OG_BUFFERED ? OG_BULK_BYTES : OG_PCM_BYTES)) : sizeof(ctrl_frame);
    esp_err_t err;
    uint32_t seq;

    if ((size_t)len + OG_HDR_LEN > capacity) {
        return ESP_ERR_INVALID_SIZE;
    }
    xSemaphoreTake(g_ctx.lock, portMAX_DELAY);
    seq = ++g_ctx.tx_seq;               /* first frame of a session is sequence 1 */
    xSemaphoreGive(g_ctx.lock);

    if (og_frame_encode_header(frame, capacity, kind, flags, seq, len) != 0) {
        ESP_LOGE(TAG, "header encode failed kind=%u len=%u", kind, len);
        return ESP_ERR_INVALID_SIZE;
    }
    if (len && payload) {
        memcpy(frame + OG_HDR_LEN, payload, len);
    }
    int sent = esp_websocket_client_send_bin(g_ctx.ws,(const char*)frame,OG_HDR_LEN+len,pdMS_TO_TICKS(3000));
    err = sent == (int)(OG_HDR_LEN+len) ? ESP_OK : ESP_FAIL;
    return err;
}

static void og_hmac_sha256(const uint8_t *msg, size_t len, uint8_t out[32])
{
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if(mbedtls_md_hmac(info,g_ctx.secret,sizeof(g_ctx.secret),msg,len,out)) memset(out,0,32);
}

#include "voice_modes.inc"

/* --------------------------------------------------------------- playback */

static void og_play_enqueue(const uint8_t *pcm, uint16_t len)
{
    og_pcm_t item;

    if (!pcm || len == 0) return;
    if (len > OG_PCM_BYTES) len = OG_PCM_BYTES;
    memcpy(item.pcm, pcm, len);
    item.len = len;
    if (xQueueSend(g_ctx.play_q, &item, pdMS_TO_TICKS(1000)) != pdTRUE) {
        g_ctx.playback_failed = true;
        ESP_LOGW(TAG, "playback queue full, dropping %u bytes", len);
    }
}

static void og_play_task(void *arg)
{
    og_pcm_t item;
    int peak = 0;
    int64_t playback_start = 0;
    unsigned gaps = 0, worst_write=0, slow_writes=0;
    og_ima_t decoder = {0};
    bool local = false;
    uint32_t offset = 0;

    (void)arg;
    for (;;) {
        if (local && !g_ctx.ima) local = false;
        if (!local && xQueueReceive(g_ctx.play_q, &item, playback_start ? pdMS_TO_TICKS(35) : portMAX_DELAY) != pdTRUE) {
            ++gaps;
            continue;
        }
        if (!local && item.len == OG_IMA_START) {
            local = true;
            decoder = (og_ima_t){0};
            offset = 0;
        }
        if (local) {
            unsigned remaining = g_ctx.total - offset;
            item.len = remaining < OG_PCM_BYTES ? remaining : OG_PCM_BYTES;
            for (unsigned i = 0; i < item.len; i += 2) {
                unsigned at = offset + i;
                uint8_t packed = g_ctx.compressed[at / 4];
                int16_t value = og_ima_sample(&decoder, (at & 2) ? packed >> 4 : packed & 15);
                memcpy(&item.pcm[i], &value, sizeof(value));
            }
            offset += item.len;
            if (!item.len) { local = false; g_ctx.ima = false; }
        }
        if (!item.len) {
            ESP_LOGI(TAG, "playback bytes=%u peak=%d ms=%d", (unsigned)g_ctx.played,
                     peak, playback_start ? (int)((esp_timer_get_time() - playback_start) / 1000) : 0);
            ESP_LOGI(TAG, "playback gaps=%u write_max_ms=%u over20ms=%u", gaps,worst_write,slow_writes);
            worst_write=slow_writes=0;
            gaps = 0;
            if (peak == 0) g_ctx.playback_failed = true;
            peak = 0;
            playback_start = 0;
#ifdef OG_J26
            if (g_ctx.headset) j26_finish();
#endif
            if (esp_websocket_client_is_connected(g_ctx.ws)) {
                if(!g_ctx.playback_failed && g_ctx.played && g_ctx.played==g_ctx.total && companion_answered)companion_answered();
                g_ctx.ready=true;
                og_set_state(g_ctx.playback_failed ? "speaker_error" : "ready");
            }
            continue;
        }
        if (!g_ctx.played) {
            // Buffer up to 1200 ms before starting I2S. Never wait indefinitely.
            unsigned frames = (g_ctx.total + OG_PCM_BYTES - 1) / OG_PCM_BYTES;
            unsigned target = frames > 60 ? 60 : frames;
            int64_t limit = esp_timer_get_time() + 1800000;
            while (!local && OG_BUFFERED && uxQueueMessagesWaiting(g_ctx.play_q) + 1 < target &&
                   esp_timer_get_time() < limit && esp_websocket_client_is_connected(g_ctx.ws))
                vTaskDelay(1);
            playback_start = esp_timer_get_time();
            peak = 0;
        }
        size_t samples = item.len / 2;
        for (size_t i = 0; i < samples; ++i) {
            int val = (int16_t)(item.pcm[2*i] | (item.pcm[2*i+1] << 8));
            if (val < 0) val = -val;
            if (val > peak) peak = val;
        }
        int64_t write_start=esp_timer_get_time();
        esp_err_t err =
#ifdef OG_J26
            g_ctx.headset ? (j26_play((const int16_t*)item.pcm,samples) ? OG_OK : OG_ERR_IO) :
#endif
            g_ctx.profile->ops->audio_write(g_ctx.profile->driver_ctx,
                                                        (const int16_t *)item.pcm,
                                                        samples, 100);
        unsigned write_ms=(unsigned)((esp_timer_get_time()-write_start)/1000);
        if(write_ms>worst_write) worst_write=write_ms;
        if(write_ms>20) ++slow_writes;
        if (err != OG_OK) {
            ESP_LOGE(TAG, "audio_write failed: %s", esp_err_to_name(err));
            g_ctx.playback_failed = true;
            og_set_state("speaker_error");
            continue;
        }
        // Compressed and PCM replies both wait for the first successful write.
        if (!g_ctx.played && !g_ctx.playback_failed && esp_websocket_client_is_connected(g_ctx.ws))
            og_set_state("speaking");
        g_ctx.played += item.len;
        if (g_ctx.total && g_ctx.played <= g_ctx.total && (g_ctx.played % 3200 == 640 || g_ctx.played == g_ctx.total))
            og_report((g_ctx.played * 100u) / g_ctx.total,(g_ctx.total-g_ctx.played+31999u)/32000u);

    }
}

/* ---------------------------------------------------------------- capture */

static void og_capture_task(void *arg)
{
    int16_t samples[OG_PCM_SAMPLES];
    uint8_t *pcm = g_ctx.mic_pcm;
    size_t packet = OG_PCM_BYTES;
    size_t   fill = 0;
    bool     capturing = false;
    unsigned epoch=0, frames=0, peak=0, max_read=0, clips=0;
    bool congested=false;

    (void)arg;
    for (;;) {
        if (!capturing) {
            poll_meeting_request(esp_timer_get_time());
            if (mode == MODE_MEETING) {
                record_meeting();
                continue;
            }
            if(atomic_exchange(&chirp,false) && !g_ctx.ptt_held && g_ctx.ready)soft_chirp();
            if (!g_ctx.ptt_held || !g_ctx.ready) {
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }
            {
                og_audio_format_t fmt = {16000, 1, 16, 20000};
#ifdef OG_J26
                g_ctx.headset=j26_active();
                esp_err_t err=g_ctx.headset ? (j26_begin_mic() ? OG_OK : OG_ERR_IO) :
#else
                esp_err_t err =
#endif
                g_ctx.profile->ops->audio_start(g_ctx.profile->driver_ctx, &fmt);
                if (err != OG_OK) {
                    ESP_LOGE(TAG, "audio_start failed: %s", esp_err_to_name(err));
                    og_set_state("mic_error");
                    g_ctx.ptt_held = false;
                    continue;
                }
            }
            g_ctx.ready=false;
            g_ctx.mic_failed=false;
            capturing = true;
            packet = g_ctx.batch ? OG_BULK_BYTES : OG_PCM_BYTES;
            fill = 0;
            epoch=session_id;
            frames=peak=max_read=clips=0;
            congested=false;
            g_ctx.capture_start_us = esp_timer_get_time();
            og_set_state("listening");
            if (!enqueue_ptt(epoch,OG_K_PTT_DOWN,NULL,0)) {
                capturing=false;
                g_ctx.ptt_held=false;
                og_set_state("link_error");
                continue;
            }
        }

        {
            size_t count = 0;
            int64_t before=esp_timer_get_time();
            esp_err_t err =
#ifdef OG_J26
                g_ctx.headset ? (j26_read(samples,&count) ? OG_OK : OG_ERR_IO) :
#endif
                g_ctx.profile->ops->audio_read(g_ctx.profile->driver_ctx,
                                                           samples, OG_PCM_SAMPLES, &count, 100);
            if (err != OG_OK) {
                ESP_LOGE(TAG, "audio_read failed: %s", esp_err_to_name(err));
                g_ctx.mic_failed = true;
                og_set_state("mic_error");
                g_ctx.ptt_held = false;
            } else if (count > 0) {
                if(count > (packet-fill)/2) count=(packet-fill)/2;
                unsigned elapsed=(unsigned)((esp_timer_get_time()-before)/1000);
                if (elapsed>max_read) max_read=elapsed;
                frames+=count;
                for (size_t i=0;i<count;i++) {
                    unsigned level=abs((int)samples[i]);
                    if (level>peak) peak=level;
                    if (level>=32767) clips++;
                }
                memcpy(pcm + fill, samples, count * 2);
                fill += count * 2;
                if (fill >= packet) {
                    fill = 0;
                    if (!enqueue_ptt(epoch,OG_K_MIC,pcm,packet)) {
                        congested=true;
                        g_ctx.ptt_held=false;
                    }
                }
            }
        }

        {
            bool timed_out = (esp_timer_get_time() - g_ctx.capture_start_us) >
                             ((int64_t)OG_MAX_CAPTURE_MS * 1000);
            if (!g_ctx.ptt_held || timed_out) {
                if (timed_out) {
                    ESP_LOGW(TAG, "capture cap %u ms reached, releasing PTT", OG_MAX_CAPTURE_MS);
                    g_ctx.ptt_held = false;
                    g_ctx.ptt_capped = true;
                }
                if (fill > 0) {                       /* pad the tail to a full 640-byte frame */
                    size_t padded = ((fill + OG_PCM_BYTES - 1) / OG_PCM_BYTES) * OG_PCM_BYTES;
                    memset(pcm + fill, 0, padded - fill);
                    if (!enqueue_ptt(epoch,OG_K_MIC,pcm,padded)) congested=true;
                    fill = 0;
                }
#ifdef OG_J26
                if (g_ctx.headset) j26_end_mic();
#endif
                capturing = false;
                ESP_LOGI(TAG,"ptt stats elapsed=%u pcm=%u max_read=%u peak=%u clips=%u blocked=%u",
                    (unsigned)((esp_timer_get_time()-g_ctx.capture_start_us)/1000),
                    frames/16,max_read,peak,clips,(unsigned)congested);
                if (epoch!=session_id) continue;
                if (congested) g_ctx.mic_failed=true;
                if (!g_ctx.mic_failed) og_set_state("thinking");
                if (congested) og_set_state("link_error");
                if (!enqueue_ptt(epoch,g_ctx.mic_failed ? OG_K_CANCEL : OG_K_PTT_UP,NULL,0)) {
                    if (!g_ctx.mic_failed) enqueue_ptt(epoch,OG_K_CANCEL,NULL,0);
                    awaiting_proposal=false; mode_pending=false;
                    og_set_state("link_error");
                }
            }
        }
    }
}

/* ----------------------------------------------------------- rx handling */

static void og_handle_frame(const og_frame_view_t *v)
{
    switch (v->kind) {
    case OG_K_CHALLENGE:
        if (v->payload && v->payload_length == 32) {
            uint8_t mac[32];
            og_hmac_sha256(v->payload, 32, mac);
            og_tx(OG_K_AUTH, 0, mac, sizeof(mac));   /* raw HMAC-SHA256 over the challenge */
        } else {
            ESP_LOGE(TAG, "bad challenge length %u", v->payload_length);
            og_set_state("link_error");
        }
        break;
    case K_MODE:
        mode_frame(v);
        break;
    case OG_K_READY:
        controls_supported = (v->flags & 128u)!=0;
        mode_support = (v->flags & 64u)!=0;
        g_ctx.batch = OG_BUFFERED && (v->flags & 8u) != 0;
        ESP_LOGI(TAG, "audio batch=%u", (unsigned)g_ctx.batch);
        g_ctx.ready=true; og_set_state("ready");
        break;
    case OG_K_VOLUME: {
        awaiting_proposal=false; mode_pending=false;
        if (g_ctx.ready || v->payload_length != 1 || !og_board_speaker_volume) break;
        int level = og_board_speaker_volume(v->payload[0]);
        g_ctx.ready = true;
        if (level < 0) {
            og_set_state("speaker_error");
        } else {
            char message[20];
            if (level==101 || level==102) snprintf(message,sizeof(message),"Volume %c sent",level==101?'+':'-');
            else snprintf(message, sizeof(message), "Volume %d%%", level);
            og_set_state(message);
        }
        break;
    }
    case OG_K_TURN_BEGIN:
        awaiting_proposal=false; mode_pending=false;
        if(v->payload_length!=4) return;
        g_ctx.total=((uint32_t)v->payload[0]<<24)|((uint32_t)v->payload[1]<<16)|(v->payload[2]<<8)|v->payload[3];
        g_ctx.played=0;
        g_ctx.playback_failed=false;
        g_ctx.received=0;
        g_ctx.last_chunk=0; g_ctx.max_chunk_gap=0;
        g_ctx.ima = (v->flags & 16u) != 0;
        if (g_ctx.ima) {
            g_ctx.download_us = esp_timer_get_time();
            if (!g_ctx.compressed || g_ctx.total == 0 || (g_ctx.total & 1) ||
                g_ctx.total > OG_IMA_LIMIT * 4u) g_ctx.playback_failed = true;
        }
        og_set_state("buffering");
        break;
    case OG_K_OUTPUT: {
        int64_t stamp=esp_timer_get_time();
        if(g_ctx.last_chunk) {
            unsigned ms=(unsigned)((stamp-g_ctx.last_chunk)/1000);
            if(ms>g_ctx.max_chunk_gap) g_ctx.max_chunk_gap=ms;
        }
        g_ctx.last_chunk=stamp;
    }
        if (g_ctx.ima) {
            if (!g_ctx.playback_failed && v->payload_length <= OG_IMA_LIMIT - g_ctx.received) {
                memcpy(g_ctx.compressed + g_ctx.received, v->payload, v->payload_length);
                g_ctx.received += v->payload_length;
            } else g_ctx.playback_failed = true;
            break;
        }
        if (!v->payload_length || v->payload_length % OG_PCM_BYTES ||
            v->payload_length > (g_ctx.batch ? OG_BULK_BYTES : OG_PCM_BYTES)) {
            g_ctx.playback_failed = true;
            break;
        }
        for (unsigned i = 0; i < v->payload_length; i += OG_PCM_BYTES)
            og_play_enqueue(v->payload + i, OG_PCM_BYTES);
        break;
    case OG_K_TURN_END:
        awaiting_proposal=false; mode_pending=false;
        if (v->flags & OG_FLAG_ERROR) {
            if (mode==MODE_MEETING || mode==MODE_STOPPING) {
                mode=MODE_IDLE;
                stop_requested=false;
            }
            g_ctx.ima=false;
            g_ctx.ready=true;
            og_set_state(g_ctx.mic_failed ? "mic_error" : turn_error(v->flags));
        } else {
            og_pcm_t end={0};
            if (g_ctx.ima) {
                ESP_LOGI(TAG,"reply max_chunk_gap_ms=%u",g_ctx.max_chunk_gap);
                ESP_LOGI(TAG, "reply packed=%u ms=%d", (unsigned)g_ctx.received,
                         (int)((esp_timer_get_time() - g_ctx.download_us) / 1000));
                if (g_ctx.playback_failed || g_ctx.received != (g_ctx.total+3u)/4u) {
                    g_ctx.ima=false;
                    g_ctx.ready=true;
                    og_set_state("link_error");
                    break;
                }
                end.len = OG_IMA_START;
            }
            if(!xQueueSend(g_ctx.play_q,&end,pdMS_TO_TICKS(250))) {
                og_set_state("speaker_error");
                g_ctx.ready=true;
            }
        }
        break;
    default:
        ESP_LOGD(TAG, "unhandled frame kind=%u", v->kind);
        break;
    }
}

static void og_rx_push(const uint8_t *data, int len)
{
    if (!data || len <= 0) return;
    if ((size_t)len > ((OG_FRAME_MAX_PAYLOAD + OG_HDR_LEN) - g_ctx.rxlen)) {
        ESP_LOGW(TAG, "rx overflow, dropping buffer");
        g_ctx.rxlen = 0;
        return;
    }
    memcpy(g_ctx.rxbuf + g_ctx.rxlen, data, (size_t)len);
    g_ctx.rxlen += (size_t)len;
    g_ctx.last_rx_us = esp_timer_get_time();

    for (;;) {
        og_frame_view_t v;
        size_t total;
        if (g_ctx.rxlen < OG_HDR_LEN) break;
        if (og_frame_decode(g_ctx.rxbuf, g_ctx.rxlen, &v) != 0) break;   /* need more bytes */
        total = OG_HDR_LEN + (size_t)v.payload_length;
        if (g_ctx.rxlen < total) break;
        if (v.sequence == g_ctx.rx_seq+1) {g_ctx.rx_seq++; og_handle_frame(&v);}
        memmove(g_ctx.rxbuf, g_ctx.rxbuf + total, g_ctx.rxlen - total);
        g_ctx.rxlen -= total;
    }
}

static void og_ws_event(void *arg, esp_event_base_t base, int32_t event_id, void *event_data)
{
    esp_websocket_event_data_t *ev = (esp_websocket_event_data_t *)event_data;

    (void)arg; (void)base;
    switch (event_id) {
    case WEBSOCKET_EVENT_CONNECTED:
        reset_modes();
        g_ctx.rxlen = 0;
        g_ctx.last_rx_us = esp_timer_get_time();
        xSemaphoreTake(g_ctx.lock, portMAX_DELAY);
        g_ctx.tx_seq = g_ctx.rx_seq = 0;
        xSemaphoreGive(g_ctx.lock);
        og_set_state("connecting");
        og_tx(OG_K_HELLO, (recording_queue ? 192u : 0u) | OG_BUFFERED | (g_ctx.compressed ? 16u : 0u) | (og_board_speaker_volume ? 4u : 0u), (const uint8_t *)g_ctx.profile_id,
              (uint16_t)strlen(g_ctx.profile_id));      /* HELLO: raw UTF-8 profile id */
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
        reset_modes();
        g_ctx.ptt_held=false;
        g_ctx.ready=false;
        g_ctx.ima=false;
        xQueueReset(g_ctx.play_q);
        og_pcm_t end={0};
        xQueueSend(g_ctx.play_q,&end,0);
        og_set_state("offline");
        break;
    case WEBSOCKET_EVENT_DATA:
        if (ev && (ev->op_code==2 || ev->op_code==0)) og_rx_push((const uint8_t *)ev->data_ptr, ev->data_len);
        break;
    case WEBSOCKET_EVENT_ERROR:
        ESP_LOGW(TAG, "websocket error event");
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------ public API */

esp_err_t og_voice_start(const og_device_profile_t *profile, const char *wss_url,
                         const char *secret_hex,
                         void (*state)(const char *), void (*progress)(uint8_t, uint16_t))
{
    esp_websocket_client_config_t cfg;
    esp_err_t err;

    if (!profile || !profile->ops || !wss_url || !secret_hex) {
        return ESP_ERR_INVALID_ARG;
    }
    if (strncmp(wss_url, "wss://", 6) != 0) {
        ESP_LOGE(TAG, "wss:// required");
        return ESP_ERR_INVALID_ARG;
    }
    if (g_ctx.ws != NULL) {
        return ESP_ERR_INVALID_STATE;                  /* single session per device */
    }

    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.profile    = profile;
    g_ctx.state_cb   = state;
    g_ctx.progress_cb = progress;
    snprintf(g_ctx.url, sizeof(g_ctx.url), "%s", wss_url);
    snprintf(g_ctx.profile_id, sizeof(g_ctx.profile_id), "%s",
             profile->profile_id ? profile->profile_id : "");
    if (og_hex2bin(secret_hex, g_ctx.secret, sizeof(g_ctx.secret)) != 0) {
        ESP_LOGE(TAG, "secret_hex must be 64 hex chars (32 byte key)");
        return ESP_ERR_INVALID_ARG;
    }

    g_ctx.lock = xSemaphoreCreateMutex();
    // Keep audio buffers out of the internal DMA heap used by LCD and radio.
#if CONFIG_SPIRAM && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
    const UBaseType_t audio_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#else
    const UBaseType_t audio_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
#endif
    // Avoid reserving internal RAM needed by the TLS and WebSocket tasks.
    const size_t cap = OG_BUFFERED ? OG_BULK_BYTES : OG_PCM_BYTES;
    g_ctx.rxbuf = heap_caps_malloc(OG_FRAME_MAX_PAYLOAD + OG_HDR_LEN, audio_caps);
    g_ctx.mic_frame = heap_caps_malloc(OG_HDR_LEN + cap, audio_caps);
    g_ctx.mic_pcm = heap_caps_malloc(cap, audio_caps);
    if (!g_ctx.rxbuf || !g_ctx.mic_frame || !g_ctx.mic_pcm) return ESP_ERR_NO_MEM;
    if (OG_BUFFERED) g_ctx.compressed = heap_caps_malloc(OG_IMA_LIMIT, audio_caps);
    ESP_LOGI(TAG, "reply storage=%d", g_ctx.compressed != NULL);
    g_ctx.play_q = xQueueCreateWithCaps(OG_PLAY_QUEUE_LEN, sizeof(og_pcm_t), audio_caps);
    if (!g_ctx.lock || !g_ctx.play_q) {
        ESP_LOGE(TAG, "voice allocation failed at line %d", __LINE__);
        return ESP_ERR_NO_MEM;
    }
    g_ctx.last_rx_us = esp_timer_get_time();

    og_sntp_init_once();

    memset(&cfg, 0, sizeof(cfg));
    cfg.uri                       = g_ctx.url;
    cfg.crt_bundle_attach         = esp_crt_bundle_attach;   /* CA bundle, verified chain */
    cfg.skip_cert_common_name_check = false;
    cfg.network_timeout_ms        = 15000;
    cfg.reconnect_timeout_ms      = 5000;
    cfg.disable_auto_reconnect    = false;                   /* library handles reconnects */
    cfg.buffer_size               = OG_BUFFERED ? 4096 : 1024;                    /* >= 652 byte frames */
    cfg.pingpong_timeout_sec = 120;
    cfg.task_stack = 8192;
    cfg.task_prio             = 5;
    cfg.ping_interval_sec         = OG_PING_INTERVAL_SEC;     /* keepalive ping */

    g_ctx.ws = esp_websocket_client_init(&cfg);
    if (!g_ctx.ws) {
        ESP_LOGE(TAG, "voice allocation failed at line %d", __LINE__);
        return ESP_ERR_NO_MEM;
    }
    esp_websocket_register_events(g_ctx.ws, WEBSOCKET_EVENT_ANY, og_ws_event, NULL);

    init_modes(audio_caps);
#if CONFIG_SPIRAM
    ESP_LOGI(TAG, "PSRAM free=%u largest=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
#endif
    if (xTaskCreateWithCaps(og_capture_task, "og_cap", 8192, NULL, 5, NULL, audio_caps) != pdPASS) {
        ESP_LOGE(TAG, "voice allocation failed at line %d", __LINE__);
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreateWithCaps(og_play_task, "og_play", 8192, NULL, 5, NULL, audio_caps) != pdPASS) {
        ESP_LOGE(TAG, "voice allocation failed at line %d", __LINE__);
        return ESP_ERR_NO_MEM;
    }

    og_set_state("connecting");
    err = esp_websocket_client_start(g_ctx.ws);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "websocket start failed: %s", esp_err_to_name(err));
        og_set_state("link_error");
        return err;
    }
    return ESP_OK;
}

void og_voice_button(bool held)
{
    if (held && og_voice_mode_active()) return;
    if (held && !g_ctx.ready) return;
    if (held) {
        if (!g_ctx.ptt_held && !g_ctx.ptt_capped) {
            g_ctx.ptt_held = true;
        }
    } else {
        g_ctx.ptt_held = false;
        g_ctx.ptt_capped = false;      /* re-arm after the 29 s cap released the button */
    }
}
