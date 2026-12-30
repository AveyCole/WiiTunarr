#include "player.h"
#include "guide.h"
#include "gfx.h"

#define PLM_NO_STDIO
#include "pl_mpeg.h"

#include <ogc/audio.h>
#include <network.h>
#include <poll.h>
#include <ogc/lwp.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/mutex.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// 512 KB HTTP stream ring buffer (power of two)
#define NET_RING_SIZE (512 * 1024)
#define NET_RING_MASK (NET_RING_SIZE - 1)
#define PREBUFFER_BYTES (96 * 1024)

// 256 KB Stereo 16-bit 48kHz PCM ring buffer (~1.36s, power of two, SPSC lock-free)
#define PCM_RING_SIZE (256 * 1024)
#define PCM_RING_MASK (PCM_RING_SIZE - 1)
#define AI_DMA_BYTES     4096          // 1024 stereo 48kHz frames = 21.33 ms, 32-byte aligned
#define PCM_PREBUF_BYTES (48 * 1024)   // Exact 0.250s prebuffer (matches plm audio_lead_time = 0.25s)
#define PCM_LOW_WATER    (44 * 1024)   // ~0.23s target floor
#define PCM_HIGH_WATER   (68 * 1024)   // ~0.35s target ceiling

#define THREAD_STACK_SIZE (96 * 1024)

static bool s_inited = false;
static lwp_t s_control_thread = LWP_THREAD_NULL;
static mutex_t s_control_mtx;
static u8 s_control_stack[32 * 1024] __attribute__((aligned(32)));
static bool s_control_exit, s_want_play;
static u32 s_request_serial;
static AppConfig s_request_cfg;
static char s_request_id[64];
static int s_request_num;
static volatile bool s_decoder_done = false;
static void stop_session(void);
static void start_session(const AppConfig *cfg, const char *id, int number);
static void *control_thread_fn(void *arg);



// Thread management
static lwp_t s_net_thread = LWP_THREAD_NULL;
static lwp_t s_dec_thread = LWP_THREAD_NULL;
static u8 *s_net_stack = NULL;
static u8 *s_dec_stack = NULL;
static volatile bool s_stop_req = false;
static volatile bool s_net_eof = false;
static volatile bool s_complete;
static void remember_tail(u8 tail[8], const u8 *p, int n) {
    if(n>=8) memcpy(tail,p+n-8,8);
    else if(n>0) {memmove(tail,tail+n,8-n);memcpy(tail+8-n,p,n);}
}
static volatile int s_active_sock = -1;

// Active tune request
static AppConfig s_tune_cfg;
static char s_tune_ch_id[64];
static int s_tune_ch_num = 0;

// HTTP byte ring buffer (SPSC: net thread writes head, dec thread reads tail)
static u8 *s_net_ring = NULL;
static volatile u32 s_net_head = 0;
static volatile u32 s_net_tail = 0;

// PCM audio ring buffer (SPSC: dec thread writes head, AESND IRQ callback reads tail)
static u8 *s_pcm_ring = NULL;
static volatile u32 s_pcm_head = 0;
static volatile u32 s_pcm_tail = 0;
static volatile u64 s_audio_frames_played = 0; // Exact hardware 48kHz stereo frames sent to DAC
static volatile int s_av_sync_ms = 0;          // User fine-tune offset in ms
static volatile bool s_muted = false;
static volatile bool s_audio_ready = false;
static volatile bool s_has_audio_stream = true;

// Direct Hardware 48kHz AI DMA ping-pong buffers (32-byte aligned)
static u8 s_dma_buf[2][AI_DMA_BYTES] __attribute__((aligned(32)));
static volatile int s_dma_idx = 1;

// Double-buffered GX_TF_I8 YUV textures
static mutex_t s_video_mtx;
static u8 *s_tex_y[2]  = {NULL, NULL};
static u8 *s_tex_cb[2] = {NULL, NULL};
static u8 *s_tex_cr[2] = {NULL, NULL};
static int s_tex_alloc_w = 0;
static int s_tex_alloc_h = 0;
static int s_disp_w = 0;
static int s_disp_h = 0;
static int s_front_slot = 0;
static bool s_has_frame = false;

// Status protected by mutex
static mutex_t s_status_mtx;
static PlayerStatus s_status;

static inline void mem_barrier(void) {
    __asm__ __volatile__("sync" ::: "memory");
}

static inline u32 ring_avail(u32 head, u32 tail) {
    return head - tail;
}

static void set_status(PlayerState st, const char *msg, int buf_pct) {
    LWP_MutexLock(s_status_mtx);
    s_status.state = st;
    if (msg) snprintf(s_status.status_text, sizeof(s_status.status_text), "%s", msg);
    if (buf_pct >= 0) s_status.buffer_pct = buf_pct;
    LWP_MutexUnlock(s_status_mtx);
}

// ---------------------------------------------------------------------------
// Direct Hardware 48kHz AI DMA Callback (Interrupt Context - Lock-Free!)
// ---------------------------------------------------------------------------

static void audio_dma_cb(void) {
    u8 *dst = s_dma_buf[s_dma_idx];
    s_dma_idx ^= 1;

    u32 head = s_pcm_head;
    u32 tail = s_pcm_tail;
    u32 avail = head - tail;

    if (!s_audio_ready || s_muted || avail < AI_DMA_BYTES) {
        memset(dst, 0, AI_DMA_BYTES);
        if (s_audio_ready && !s_muted && avail < AI_DMA_BYTES) {
            s_audio_ready = false;
        }
        if (s_muted && avail >= AI_DMA_BYTES) {
            s_pcm_tail = tail + AI_DMA_BYTES;
            s_audio_frames_played += (AI_DMA_BYTES / 4);
        }
    } else {
        u32 idx = tail & PCM_RING_MASK;
        u32 first = PCM_RING_SIZE - idx;
        if (first >= AI_DMA_BYTES) {
            memcpy(dst, s_pcm_ring + idx, AI_DMA_BYTES);
        } else {
            memcpy(dst, s_pcm_ring + idx, first);
            memcpy(dst + first, s_pcm_ring, AI_DMA_BYTES - first);
        }
        mem_barrier();
        s_pcm_tail = tail + AI_DMA_BYTES;
        s_audio_frames_played += (AI_DMA_BYTES / 4);
    }

    DCFlushRange(dst, AI_DMA_BYTES);
    AUDIO_InitDMA((u32)dst, AI_DMA_BYTES);
}

// ---------------------------------------------------------------------------
// URL-encode helper for channel IDs
// ---------------------------------------------------------------------------

static void url_encode(const char *src, char *dst, int dst_size) {
    static const char hex[] = "0123456789ABCDEF";
    int o = 0;
    for (int i = 0; src[i] && o < dst_size - 4; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[o++] = (char)c;
        } else {
            dst[o++] = '%';
            dst[o++] = hex[c >> 4];
            dst[o++] = hex[c & 0xF];
        }
    }
    dst[o] = '\0';
}

// ---------------------------------------------------------------------------
// Network Reader Thread
// ---------------------------------------------------------------------------

static void net_ring_push(const u8 *data, u32 len) {
    u32 off = 0;
    while (off < len && !s_stop_req) {
        u32 head = s_net_head;
        u32 tail = s_net_tail;
        u32 space = NET_RING_SIZE - (head - tail);
        if (space == 0) {
            usleep(2000);
            continue;
        }
        u32 chunk = len - off;
        if (chunk > space) chunk = space;
        u32 idx = head & NET_RING_MASK;
        u32 first = NET_RING_SIZE - idx;
        if (first >= chunk) {
            memcpy(s_net_ring + idx, data + off, chunk);
        } else {
            memcpy(s_net_ring + idx, data + off, first);
            memcpy(s_net_ring, data + off + first, chunk - first);
        }
        mem_barrier();
        s_net_head = head + chunk;
        off += chunk;
    }
}

static void close_stream_socket(int sock) {
    // Serialize descriptor retirement with supervisor shutdown. A descriptor
    // must not be reused by a guide fetch between reading it and shutting down.
    LWP_MutexLock(s_control_mtx);
    if (s_active_sock == sock) s_active_sock = -1;
    net_close(sock);
    LWP_MutexUnlock(s_control_mtx);
}

static void *net_thread_fn(void *arg) {
    (void)arg;
    char msg[96];
    char ip_str[32];
    char enc_id[192];

    config_format_ip(&s_tune_cfg, ip_str, sizeof(ip_str));
    url_encode(s_tune_ch_id, enc_id, sizeof(enc_id));

    snprintf(msg, sizeof(msg), "TUNING CH %d...", s_tune_ch_num);
    set_status(PLAYER_CONNECTING, msg, 0);

    int sock = net_connect_tcp(&s_tune_cfg, 5000);
    if (sock < 0 || s_stop_req) {
        if (sock >= 0) net_close(sock);
        if (!s_stop_req) {
            snprintf(msg, sizeof(msg), "CANNOT REACH %s:%u", ip_str, (unsigned)s_tune_cfg.port);
            set_status(PLAYER_ERROR, msg, 0);
        }
        s_net_eof = true;
        return NULL;
    }

    LWP_MutexLock(s_control_mtx);
    s_active_sock = sock;
    LWP_MutexUnlock(s_control_mtx);

    char req[512];
    int req_len = snprintf(
        req, sizeof(req),
        "GET /stream/%s.mpg?aspect=%s&res=%s HTTP/1.0\r\n"
        "Host: %s:%u\r\n"
        "User-Agent: WiiTunarr/1.0\r\n"
        "%sConnection: close\r\n\r\n",
        enc_id,
        config_aspect_str(s_tune_cfg.aspect),
        config_res_str(s_tune_cfg.res),
        ip_str, (unsigned)s_tune_cfg.port, s_tune_ch_num==-1?"X-Wii-Continue: 1\r\n":""
    );

    int sent = 0;
    while (sent < req_len && !s_stop_req) {
        struct pollsd pfd = { .socket = sock, .events = POLLOUT, .revents = 0 };
        if (net_poll(&pfd, 1, 1000) <= 0) break;
        int n = net_send(sock, req + sent, req_len - sent, 0);
        if (n <= 0) break;
        sent += n;
    }
    if (sent != req_len) {
        close_stream_socket(sock);
        if (!s_stop_req) set_status(PLAYER_ERROR, "STREAM REQUEST FAILED", 0);
        s_net_eof = true;
        return NULL;
    }

    // Read HTTP header up to \r\n\r\n
    char hdr[1024];
    int hdr_len = 0;
    char *body_start = NULL;

    u64 header_start = gettime();
    while (!s_stop_req && hdr_len < (int)sizeof(hdr) - 1) {
        if (ticks_to_millisecs(gettime() - header_start) >= 35000) break;
        struct pollsd pfd;
        pfd.socket = sock;
        pfd.events = POLLIN;
        pfd.revents = 0;
        s32 pr = net_poll(&pfd, 1, 200);
        if (pr < 0) break;
        if (pr == 0) continue;

        s32 r = net_recv(sock, hdr + hdr_len, (int)sizeof(hdr) - 1 - hdr_len, 0);
        if (r <= 0) break;
        hdr_len += r;
        hdr[hdr_len] = '\0';
        body_start = strstr(hdr, "\r\n\r\n");
        if (body_start) break;
    }

    if (s_stop_req || !body_start) {
        close_stream_socket(sock);
        if (!s_stop_req) set_status(PLAYER_ERROR, "NO STREAM RESPONSE", 0);
        s_net_eof = true;
        return NULL;
    }

    if (strncmp(hdr, "HTTP/1.", 7) == 0 && atoi(hdr + 9) != 200) {
        int code = atoi(hdr + 9);
        close_stream_socket(sock);
        snprintf(msg, sizeof(msg), "STREAM HTTP ERROR %d", code);
        set_status(PLAYER_ERROR, msg, 0);
        s_net_eof = true;
        return NULL;
    }

    u8 tail[8]={0};
    if(s_tune_ch_num==-1) {
        const char *link=strstr(hdr,"\r\nX-Wii-Next: ");
        if(link && link<body_start){
            link+=strlen("\r\nX-Wii-Next: ");
            const char *end=strstr(link,"\r\n");
            if(end && end<=body_start && end>link && end-link<96){
                LWP_MutexLock(s_status_mtx);
                memcpy(s_status.next_item,link,end-link);
                s_status.next_item[end-link]=0;
                LWP_MutexUnlock(s_status_mtx);
            }
        }
    }
    int body_off = (int)((body_start + 4) - hdr);
    if (hdr_len > body_off) {
        remember_tail(tail,(const u8 *)(hdr+body_off),hdr_len-body_off);
        net_ring_push((const u8 *)(hdr + body_off), (u32)(hdr_len - body_off));
    }

    snprintf(msg, sizeof(msg), "BUFFERING CH %d...", s_tune_ch_num);
    set_status(PLAYER_BUFFERING, msg, 5);

    u8 rx[8192];
    int idle_polls = 0;
    bool got_any_data = (hdr_len > body_off);

    while (!s_stop_req) {
        struct pollsd pfd;
        pfd.socket = sock;
        pfd.events = POLLIN;
        pfd.revents = 0;

        s32 pr = net_poll(&pfd, 1, 100);
        if (pr < 0) break;
        if (pr == 0) {
            idle_polls++;
            // Allow up to 30s on cold channel start (while Tunarr seeks/starts transcoding),
            // and 15s once data is flowing.
            int limit = got_any_data ? 150 : 300;
            if (!got_any_data && (idle_polls % 10) == 0) {
                snprintf(msg, sizeof(msg), "WAITING FOR TUNARR CH %d (%ds)...", s_tune_ch_num, idle_polls / 10);
                set_status(PLAYER_BUFFERING, msg, 5);
            }
            if (idle_polls > limit) {
                set_status(PLAYER_ERROR, "STREAM TIMED OUT", 0);
                break;
            }
            continue;
        }
        idle_polls = 0;

        s32 r = net_recv(sock, rx, sizeof(rx), 0);
        if (r <= 0) {
            if (!s_stop_req && r==0 && s_tune_ch_num==-1 && !memcmp(tail,"WFXDONE1",8)) {
                s_complete=true;
                mem_barrier();
            } else if (!s_stop_req) set_status(PLAYER_ERROR, "SIGNAL LOST", 0);
            break;
        }
        got_any_data = true;

        if(s_tune_ch_num==-1)remember_tail(tail,rx,r);
        net_ring_push(rx, (u32)r);
    }

    close_stream_socket(sock);
    s_net_eof = true;
    return NULL;
}

// ---------------------------------------------------------------------------
// pl_mpeg Callbacks
// ---------------------------------------------------------------------------

#define PLM_BUF_CAPACITY (64 * 1024)

static void plm_load_cb(plm_buffer_t *buf, void *user) {
    (void)user;
    size_t rem = plm_buffer_get_remaining(buf);
    if (rem >= PLM_BUF_CAPACITY) return;
    size_t want = PLM_BUF_CAPACITY - rem;
    if (want > 32768) want = 32768;

    static u8 tmp[8192];
    size_t fed = 0;

    while (fed < want && !s_stop_req) {
        u32 head = s_net_head;
        u32 tail = s_net_tail;
        u32 avail = head - tail;
        if (avail == 0) {
            if (s_net_eof) {
                plm_buffer_signal_end(buf);
                break;
            }
            if (fed > 0) break; // Return what we already have
            usleep(2000);
            continue;
        }

        u32 take = avail;
        if (take > sizeof(tmp)) take = sizeof(tmp);
        if (take > want - fed) take = (u32)(want - fed);

        u32 idx = tail & NET_RING_MASK;
        u32 first = NET_RING_SIZE - idx;
        if (first >= take) {
            memcpy(tmp, s_net_ring + idx, take);
        } else {
            memcpy(tmp, s_net_ring + idx, first);
            memcpy(tmp + first, s_net_ring, take - first);
        }
        mem_barrier();
        s_net_tail = tail + take;

        plm_buffer_write(buf, tmp, take);
        fed += take;
    }

    if (s_stop_req) {
        plm_buffer_signal_end(buf);
    }
}

static bool ensure_video_textures(int tex_w, int tex_h) {
    if (tex_w <= 0 || tex_h <= 0 || tex_w > 1024 || tex_h > 576) {
        set_status(PLAYER_ERROR, "VIDEO RESOLUTION TOO LARGE FOR WII", 0);
        return false;
    }
    if (s_tex_alloc_w == tex_w && s_tex_alloc_h == tex_h && s_tex_y[0]) return true;
    // Commit the entire set together. A failed allocation must never leave
    // new buffers paired with old dimensions or half-null chroma planes.
    u8 *y[2] = {NULL, NULL}, *cb[2] = {NULL, NULL}, *cr[2] = {NULL, NULL};
    int y_bytes = tex_w * tex_h, c_bytes = (tex_w / 2) * (tex_h / 2);
    for (int i = 0; i < 2; i++) {
        y[i] = memalign(32, y_bytes);
        cb[i] = memalign(32, c_bytes);
        cr[i] = memalign(32, c_bytes);
        if (!y[i] || !cb[i] || !cr[i]) {
            for (int j = 0; j < 2; j++) { free(y[j]); free(cb[j]); free(cr[j]); }
            set_status(PLAYER_ERROR, "NOT ENOUGH VIDEO MEMORY", 0);
            return false;
        }
    }
    LWP_MutexLock(s_video_mtx);
    s_has_frame = false;
    for (int i = 0; i < 2; i++) {
        free(s_tex_y[i]); free(s_tex_cb[i]); free(s_tex_cr[i]);
        s_tex_y[i] = y[i]; s_tex_cb[i] = cb[i]; s_tex_cr[i] = cr[i];
    }
    s_tex_alloc_w = tex_w;
    s_tex_alloc_h = tex_h;
    LWP_MutexUnlock(s_video_mtx);
    return true;
}

static void upload_video_frame(plm_frame_t *frame) {
    if (!frame || s_stop_req) return;

    int tw = (int)frame->y.width;
    int th = (int)frame->y.height;
    int cw = (int)frame->cb.width;
    int ch = (int)frame->cb.height;
    if (tw <= 0 || th <= 0 || (tw & 7) != 0 || (th & 3) != 0) return;
    if (!ensure_video_textures(tw, th)) return;

    int back = s_front_slot ^ 1;
    gfx_swizzle_i8(frame->y.data,  tw, tw, th, s_tex_y[back]);
    gfx_swizzle_i8(frame->cb.data, cw, cw, ch, s_tex_cb[back]);
    gfx_swizzle_i8(frame->cr.data, cw, cw, ch, s_tex_cr[back]);

    DCFlushRange(s_tex_y[back],  tw * th);
    DCFlushRange(s_tex_cb[back], cw * ch);
    DCFlushRange(s_tex_cr[back], cw * ch);

    LWP_MutexLock(s_video_mtx);
    s_front_slot = back;
    s_disp_w = (int)frame->width;
    s_disp_h = (int)frame->height;
    s_has_frame = true;
    LWP_MutexUnlock(s_video_mtx);

    LWP_MutexLock(s_status_mtx);
    s_status.has_video = true;
    s_status.video_w = (int)frame->width;
    s_status.video_h = (int)frame->height;
    if(s_tune_ch_num==-1)s_status.frames_decoded=1+(u32)(frame->time*25.0+0.5);else s_status.frames_decoded++;
    if (s_status.state != PLAYER_PLAYING) {
        s_status.state = PLAYER_PLAYING;
        s_status.status_text[0] = '\0';
    }
    LWP_MutexUnlock(s_status_mtx);
}

static void push_audio_samples(plm_samples_t *samples) {
    if (!samples || s_stop_req) return;

    int total_samples = (int)samples->count * 2; // stereo interleaved
    u32 byte_len = (u32)(total_samples * 2);

    u32 head = s_pcm_head;
    u32 tail = s_pcm_tail;
    u32 space = PCM_RING_SIZE - (head - tail);
    if (space < byte_len) {
        // Drop oldest if audio consumer fell behind (live TV stays synced)
        return;
    }

    static s16 pcm_tmp[PLM_AUDIO_SAMPLES_PER_FRAME * 2];
    for (int i = 0; i < total_samples; i++) {
        float v = samples->interleaved[i] * 32767.0f;
        if (v > 32767.0f) v = 32767.0f;
        else if (v < -32768.0f) v = -32768.0f;
        pcm_tmp[i] = (s16)v;
    }

    const u8 *src = (const u8 *)pcm_tmp;
    u32 idx = head & PCM_RING_MASK;
    u32 first = PCM_RING_SIZE - idx;
    if (first >= byte_len) {
        memcpy(s_pcm_ring + idx, src, byte_len);
    } else {
        memcpy(s_pcm_ring + idx, src, first);
        memcpy(s_pcm_ring, src + first, byte_len - first);
    }
    mem_barrier();
    s_pcm_head = head + byte_len;

    if (!s_audio_ready && (s_pcm_head - s_pcm_tail) >= PCM_PREBUF_BYTES) {
        s_audio_ready = true;
    }
}

// ---------------------------------------------------------------------------
// Decoder Thread
// ---------------------------------------------------------------------------

static void *decode_session(void *arg) {
    (void)arg;

    // Wait for initial pre-buffer
    while (!s_stop_req) {
        u32 avail = ring_avail(s_net_head, s_net_tail);
        int pct = (int)((avail * 100) / PREBUFFER_BYTES);
        if (pct > 100) pct = 100;
        if (avail >= PREBUFFER_BYTES || (s_net_eof && avail > 4096)) {
            break;
        }
        if (s_net_eof) {
            return NULL;
        }
        if (avail > 0) {
            char msg[96];
            snprintf(msg, sizeof(msg), "BUFFERING CH %d (%d%%)...", s_tune_ch_num, pct);
            set_status(PLAYER_BUFFERING, msg, pct);
        }
        usleep(10000);
    }

    if (s_stop_req) return NULL;

    plm_buffer_t *pbuf = plm_buffer_create_with_capacity(PLM_BUF_CAPACITY);
    if (!pbuf) {
        set_status(PLAYER_ERROR, "DECODER ALLOC FAILED", 0);
        return NULL;
    }
    plm_buffer_set_load_callback(pbuf, plm_load_cb, NULL);

    plm_t *plm = plm_create_with_buffer(pbuf, 1);
    if (!plm) {
        plm_buffer_destroy(pbuf);
        set_status(PLAYER_ERROR, "MPEG INIT FAILED", 0);
        return NULL;
    }

    plm_set_loop(plm, 0);

    // Wait for MPEG headers
    int probe_tries = 0;
    while (!s_stop_req && !plm_has_headers(plm) && probe_tries < 150) {
        if (s_net_eof && ring_avail(s_net_head, s_net_tail) == 0) break;
        usleep(10000);
        probe_tries++;
    }

    if (s_stop_req || !plm_has_headers(plm)) {
        plm_destroy(plm);
        if (!s_stop_req) set_status(PLAYER_ERROR, "INVALID MPEG STREAM", 0);
        return NULL;
    }

    int has_audio = (plm_get_num_audio_streams(plm) > 0);
    s_has_audio_stream = has_audio;
    double sr = (double)plm_get_samplerate(plm);
    if (sr < 8000.0) sr = 48000.0;

    // Reset exact hardware DAC playback clock
    s_audio_frames_played = 0;
    double last_video_time = -1.0;
    u64 fallback_start_tick = gettime();

    // Hardware-Audio-Clocked Master Sync Loop:
    // Audio clock = exact stereo frames played by the Wii's 48kHz AI DMA hardware.
    // Video is decoded to match audio_clock_sec + av_sync_offset exactly, skipping
    // GX swizzle on any late frames so video can NEVER permanently lag behind audio!
    while (!s_stop_req && !plm_has_ended(plm)) {
        u32 net_avail = ring_avail(s_net_head, s_net_tail);
        if (net_avail < 8192 && !s_net_eof) {
            usleep(6000);
            continue;
        }

        // 1. Keep hardware AI DMA PCM ring buffer smoothly topped up (~250-350ms)
        bool did_work = false;
        if (has_audio) {
            int max_aud_burst = 6;
            while (!s_stop_req && max_aud_burst-- > 0 &&
                   ring_avail(s_pcm_head, s_pcm_tail) < PCM_HIGH_WATER) {
                plm_samples_t *s = plm_decode_audio(plm);
                if (!s) break;
                push_audio_samples(s);
                did_work = true;
            }
        }

        // 2. Compute true wall-clock timestamp currently leaving the TV speakers
        double target_v_time;
        if (has_audio && s_audio_ready) {
            target_v_time = ((double)s_audio_frames_played / sr) + ((double)s_av_sync_ms / 1000.0);
        } else if (!has_audio) {
            target_v_time = (double)ticks_to_microsecs(gettime() - fallback_start_tick) / 1000000.0;
        } else {
            // Audio still prebuffering: decode and stage frame 0 only, then wait
            if (last_video_time < 0.0) {
                plm_frame_t *f = plm_decode_video(plm);
                if (f) {
                    last_video_time = f->time;
                    upload_video_frame(f);
                    did_work = true;
                }
            }
            if (!did_work) usleep(4000);
            continue;
        }

        // 3. Catch up video to exact hardware audio clock!
        int max_vid_catchup = 4;
        while (!s_stop_req && max_vid_catchup-- > 0 && last_video_time < target_v_time) {
            plm_frame_t *f = plm_decode_video(plm);
            if (!f) break;
            last_video_time = f->time;
            did_work = true;

            // Only spend CPU swizzling to GX if this frame is within 45ms of live audio clock
            // (stale catch-up frames decode in place and immediately snap video back in sync!)
            if (last_video_time >= target_v_time - 0.045 || !s_has_frame) {
                upload_video_frame(f);
                break;
            }
        }

        if (!did_work) {
            usleep(3000);
        }
    }

    plm_destroy(plm);
    return NULL;
}

static void *dec_thread_fn(void *arg) {
    decode_session(arg);
    mem_barrier();
    s_decoder_done = true;
    return NULL;
}

// The supervisor is the sole owner of session teardown and retries. The UI
// only posts requests, so a failed connection cannot block channel surfing.
static void *control_thread_fn(void *arg) {
    (void)arg;
    u32 serial = 0;
    unsigned failures = 0;
    bool active = false;
    u64 retry_at = 0, healthy_since = 0, progress_at = 0;
    u32 last_frames = 0;
    unsigned countdown = 0;
    char failure_reason[96] = "";
    for (;;) {
        AppConfig cfg;
        char id[64];
        int number;
        LWP_MutexLock(s_control_mtx);
        bool quit = s_control_exit, wanted = s_want_play;
        u32 request = s_request_serial;
        cfg = s_request_cfg;
        snprintf(id, sizeof(id), "%s", s_request_id);
        number = s_request_num;
        LWP_MutexUnlock(s_control_mtx);
        if (quit) break;
        if (request != serial) {
            stop_session();
            serial = request;
            failures = 0;
            active = false;
            retry_at = 0;
            healthy_since = 0;
            // Teardown may have taken time. Re-read the mailbox before opening
            // anything: HOME or a newer channel may have arrived during joins.
            continue;
        }
        if (!wanted) { usleep(10000); continue; }
        u64 retry_check_tick = gettime();
        if (!active && retry_at > retry_check_tick) {
            unsigned remaining = (unsigned)((ticks_to_millisecs(retry_at - retry_check_tick) + 999) / 1000);
            if (remaining != countdown) {
                countdown = remaining;
                char msg[96];
                snprintf(msg, sizeof(msg), "RETRY IN %us: %.64s", countdown, failure_reason);
                set_status(PLAYER_RETRYING, msg, 0);
            }
        }
        if (!active && gettime() >= retry_at) {
            start_session(&cfg, id, number);
            active = true;
            healthy_since = 0;
            progress_at = gettime();
            last_frames = 0;
        }
        if (active) {
            PlayerStatus status;
            player_get_status(&status);
            if (status.frames_decoded != last_frames) {
                progress_at = gettime();
                last_frames = status.frames_decoded;
            }
            if (ticks_to_secs(gettime() - progress_at) >= (last_frames ? 30 : 60)) {
                set_status(PLAYER_ERROR, "NO VIDEO FROM CHANNEL", 0);
                player_get_status(&status);
            }
            if (status.state == PLAYER_ERROR || (number!=-1 && s_net_eof) || s_decoder_done) {
                bool complete=number==-1 && s_decoder_done && s_complete && last_frames && status.state!=PLAYER_ERROR;
                char reason[96];
                snprintf(reason, sizeof(reason), "%s", status.status_text[0] ? status.status_text : "SIGNAL LOST");
                stop_session();
                active = false;
                if(number==-1){
                    LWP_MutexLock(s_control_mtx);
                    if(request==s_request_serial)s_want_play=false;
                    LWP_MutexUnlock(s_control_mtx);
                    if(complete)set_status(PLAYER_FINISHED,"Finished - B to return",0);
                    else set_status(PLAYER_ERROR,last_frames?"Playback interrupted - B to return":"Cannot play - B to return",0);
                    continue;
                }
                // Back off indefinitely, capped at 15s. A different channel
                // request resets the delay immediately.
                if (failures < 4) failures++;
                unsigned delay = failures < 4 ? (1U << failures) : 15;
                retry_at = gettime() + millisecs_to_ticks(delay * 1000);
                countdown = delay;
                snprintf(failure_reason, sizeof(failure_reason), "%s", reason);
                char msg[96];
                snprintf(msg, sizeof(msg), "RETRY IN %us: %.64s", delay, reason);
                set_status(PLAYER_RETRYING, msg, 0);
            } else if (status.state == PLAYER_PLAYING) {
                if (!healthy_since) healthy_since = gettime();
                if (ticks_to_secs(gettime() - healthy_since) >= 30) failures = 0;
            }
        }
        usleep(10000);
    }
    stop_session();
    return NULL;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void player_init(void) {
    if (s_inited) return;

    LWP_MutexInit(&s_video_mtx, false);
    LWP_MutexInit(&s_status_mtx, false);
    memset(&s_status, 0, sizeof(s_status));

    s_net_ring = (u8 *)memalign(32, NET_RING_SIZE);
    s_pcm_ring = (u8 *)memalign(32, PCM_RING_SIZE);
    s_net_stack = (u8 *)memalign(32, THREAD_STACK_SIZE);
    s_dec_stack = (u8 *)memalign(32, THREAD_STACK_SIZE);

    AUDIO_Init(NULL);
    AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ);
    memset(s_dma_buf, 0, sizeof(s_dma_buf));
    DCFlushRange(s_dma_buf, sizeof(s_dma_buf));
    s_dma_idx = 1;
    AUDIO_RegisterDMACallback(audio_dma_cb);
    AUDIO_InitDMA((u32)s_dma_buf[0], AI_DMA_BYTES);
    AUDIO_StartDMA();

    s_inited = true;
    LWP_MutexInit(&s_control_mtx, false);
    s_control_exit = false;
    s_want_play = false;
    s_request_serial = 0;
    if (!s_net_ring || !s_pcm_ring || !s_net_stack || !s_dec_stack) {
        set_status(PLAYER_ERROR, "NOT ENOUGH MEMORY FOR PLAYBACK", 0);
        return;
    }
    if (LWP_CreateThread(&s_control_thread, control_thread_fn, NULL,
                         s_control_stack, sizeof(s_control_stack), 58) < 0) {
        s_control_thread = LWP_THREAD_NULL;
        set_status(PLAYER_ERROR, "PLAYBACK WORKER FAILED", 0);
    }
}

static void stop_session(void) {
    if (!s_inited) return;

    s_stop_req = true;
    s_audio_ready = false;

    LWP_MutexLock(s_control_mtx);
    int sock = s_active_sock;
    if (sock >= 0) net_shutdown(sock, SHUT_RDWR);
    LWP_MutexUnlock(s_control_mtx);

    if (s_net_thread != LWP_THREAD_NULL) {
        LWP_JoinThread(s_net_thread, NULL);
        s_net_thread = LWP_THREAD_NULL;
    }
    if (s_dec_thread != LWP_THREAD_NULL) {
        LWP_JoinThread(s_dec_thread, NULL);
        s_dec_thread = LWP_THREAD_NULL;
    }

    s_net_head = s_net_tail = 0;
    s_pcm_head = s_pcm_tail = 0;
    s_audio_frames_played = 0;
    s_net_eof = false;
    s_decoder_done = false;
    s_stop_req = false;

    LWP_MutexLock(s_video_mtx);
    s_has_frame = false;
    LWP_MutexUnlock(s_video_mtx);

    LWP_MutexLock(s_status_mtx);
    s_status.state = PLAYER_IDLE;
    s_status.has_video = false;
    s_status.buffer_pct = 0;
    s_status.frames_decoded = 0;
    s_status.status_text[0] = '\0';
    LWP_MutexUnlock(s_status_mtx);
}

void player_shutdown(void) {
    if (!s_inited) return;
    LWP_MutexLock(s_control_mtx);
    s_control_exit = true;
    LWP_MutexUnlock(s_control_mtx);
    if (s_control_thread != LWP_THREAD_NULL) {
        LWP_JoinThread(s_control_thread, NULL);
        s_control_thread = LWP_THREAD_NULL;
    } else {
        stop_session();
    }



    AUDIO_StopDMA();
    AUDIO_RegisterDMACallback(NULL);

    for (int i = 0; i < 2; i++) {
        free(s_tex_y[i]);  s_tex_y[i]  = NULL;
        free(s_tex_cb[i]); s_tex_cb[i] = NULL;
        free(s_tex_cr[i]); s_tex_cr[i] = NULL;
    }
    free(s_net_ring);  s_net_ring  = NULL;
    free(s_pcm_ring);  s_pcm_ring  = NULL;
    free(s_net_stack); s_net_stack = NULL;
    free(s_dec_stack); s_dec_stack = NULL;

    LWP_MutexDestroy(s_control_mtx);
    LWP_MutexDestroy(s_video_mtx);
    LWP_MutexDestroy(s_status_mtx);
    s_inited = false;
}

static void start_session(const AppConfig *cfg, const char *channel_id, int channel_num) {
    s_decoder_done = false;
    s_has_audio_stream = true;

    s_tune_cfg = *cfg;
    snprintf(s_tune_ch_id, sizeof(s_tune_ch_id), "%s", channel_id);
    s_tune_ch_num = channel_num;
    s_complete=false;

    LWP_MutexLock(s_status_mtx);
    s_status.next_item[0]=0;
    snprintf(s_status.channel_id, sizeof(s_status.channel_id), "%s", channel_id);
    s_status.state = PLAYER_CONNECTING;
    s_status.has_video = false;
    s_status.buffer_pct = 0;
    s_status.frames_decoded = 0;
    LWP_MutexUnlock(s_status_mtx);

    s_stop_req = false;
    s_net_eof = false;
    s_net_head = s_net_tail = 0;
    s_pcm_head = s_pcm_tail = 0;
    s_audio_frames_played = 0;
    s_av_sync_ms = cfg->av_sync_ms;
    s_audio_ready = false;

    // Network reader slightly higher priority than decoder, both below main GX UI (64)
    if (LWP_CreateThread(&s_net_thread, net_thread_fn, NULL, s_net_stack, THREAD_STACK_SIZE, 56) < 0) {
        s_net_thread = LWP_THREAD_NULL;
        set_status(PLAYER_ERROR, "PLAYBACK WORKER FAILED", 0);
        return;
    }
    if (LWP_CreateThread(&s_dec_thread, dec_thread_fn, NULL, s_dec_stack, THREAD_STACK_SIZE, 50) < 0) {
        s_dec_thread = LWP_THREAD_NULL;
        set_status(PLAYER_ERROR, "PLAYBACK WORKER FAILED", 0);
        return;
    }
}

void player_tune(const AppConfig *cfg, const char *channel_id, int channel_num) {
    if (!s_inited || !cfg || !channel_id || !channel_id[0] || s_control_thread == LWP_THREAD_NULL) return;
    LWP_MutexLock(s_control_mtx);
    s_request_cfg = *cfg;
    snprintf(s_request_id, sizeof(s_request_id), "%s", channel_id);
    s_request_num = channel_num;
    s_want_play = true;
    s_request_serial++;
    LWP_MutexUnlock(s_control_mtx);
}

void player_stop(void) {
    if (!s_inited) return;
    LWP_MutexLock(s_control_mtx);
    s_want_play = false;
    s_request_serial++;
    LWP_MutexUnlock(s_control_mtx);
}

void player_set_muted(bool muted) {
    s_muted = muted;
    LWP_MutexLock(s_status_mtx);
    s_status.muted = muted;
    LWP_MutexUnlock(s_status_mtx);
}

bool player_is_muted(void) {
    return s_muted;
}

void player_set_av_sync_ms(int ms) {
    if (ms < -1000) ms = -1000;
    if (ms > 1000) ms = 1000;
    s_av_sync_ms = ms;
}

int player_get_av_sync_ms(void) {
    return s_av_sync_ms;
}

void player_get_status(PlayerStatus *out) {
    LWP_MutexLock(s_status_mtx);
    *out = s_status;
    out->muted = s_muted;
    LWP_MutexUnlock(s_status_mtx);
}

bool player_draw_video(f32 x, f32 y, f32 w, f32 h) {
    LWP_MutexLock(s_video_mtx);
    // Hold first video frame until audio prebuffer is ready so A/V start together cleanly
    if (!s_has_frame || !s_tex_y[s_front_slot] || (s_has_audio_stream && !s_audio_ready && s_status.frames_decoded < 10)) {
        LWP_MutexUnlock(s_video_mtx);
        return false;
    }

    int slot = s_front_slot;
    int tw = s_tex_alloc_w;
    int th = s_tex_alloc_h;
    int cw = tw / 2;
    int ch = th / 2;
    f32 u_max = (f32)s_disp_w / (f32)tw;
    f32 v_max = (f32)s_disp_h / (f32)th;

    GXTexObj ty, tcb, tcr;
    GX_InitTexObj(&ty,  s_tex_y[slot],  (u16)tw, (u16)th, GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObj(&tcb, s_tex_cb[slot], (u16)cw, (u16)ch, GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObj(&tcr, s_tex_cr[slot], (u16)cw, (u16)ch, GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&ty,  GX_LINEAR, GX_LINEAR);
    GX_InitTexObjFilterMode(&tcb, GX_LINEAR, GX_LINEAR);
    GX_InitTexObjFilterMode(&tcr, GX_LINEAR, GX_LINEAR);

    gfx_draw_yuv_quad(x, y, w, h, &ty, &tcb, &tcr, u_max, v_max);
    LWP_MutexUnlock(s_video_mtx);
    return true;
}
