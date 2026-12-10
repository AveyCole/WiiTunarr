#include "player.h"
#include "guide.h"
#include "gfx.h"
#include "libmpeg2/mpeg2.h"

#include <aesndlib.h>
#include <mad.h>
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

// Elementary stream ring buffers (powers of two, lock-free SPSC)
#define VID_RING_SIZE (512 * 1024)
#define VID_RING_MASK (VID_RING_SIZE - 1)
#define AUD_RING_SIZE (128 * 1024)
#define AUD_RING_MASK (AUD_RING_SIZE - 1)

// PCM ring buffer (256 KB = ~1.36s @ 48kHz stereo 16-bit)
#define PCM_RING_SIZE (256 * 1024)
#define PCM_RING_MASK (PCM_RING_SIZE - 1)
#define AESND_DMA_BYTES  3840          // Exact 10 x SND_BUFFERSIZE (384) = 20.0ms @ 48kHz, 32-byte aligned
#define PCM_PREBUF_BYTES (48 * 1024)
#define PCM_HIGH_WATER   (96 * 1024)

#define NET_STACK_SIZE (64 * 1024)
#define VID_STACK_SIZE (96 * 1024)
#define AUD_STACK_SIZE (64 * 1024)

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



static lwp_t s_net_thread = LWP_THREAD_NULL;
static lwp_t s_vid_thread = LWP_THREAD_NULL;
static lwp_t s_aud_thread = LWP_THREAD_NULL;
static u8 *s_net_stack = NULL;
static u8 *s_vid_stack = NULL;
static u8 *s_aud_stack = NULL;

static volatile bool s_stop_req = false;
static volatile bool s_net_eof = false;
static volatile int s_active_sock = -1;

static AppConfig s_tune_cfg;
static char s_tune_ch_id[64];
static int s_tune_ch_num = 0;

// SPSC Ring Buffers
static u8 *s_vid_ring = NULL;
static volatile u32 s_vid_head = 0, s_vid_tail = 0;

static u8 *s_aud_ring = NULL;
static volatile u32 s_aud_head = 0, s_aud_tail = 0;

static u8 *s_pcm_ring = NULL;
static volatile u32 s_pcm_head = 0, s_pcm_tail = 0;
static volatile bool s_muted = false;
static volatile bool s_audio_ready = false;

// AESND streaming voice
static AESNDPB *s_voice = NULL;
static u8 s_dma_buf[2][AESND_DMA_BYTES] __attribute__((aligned(32)));
static volatile int s_dma_idx = 0;

// Double-buffered GX YUV textures
static mutex_t s_video_mtx;
static u8 *s_tex_y[2]  = {NULL, NULL};
static u8 *s_tex_cb[2] = {NULL, NULL};
static u8 *s_tex_cr[2] = {NULL, NULL};
static int s_tex_alloc_w = 0, s_tex_alloc_h = 0;
static int s_disp_w = 0, s_disp_h = 0;
static f32 s_dar = 4.0f / 3.0f;
static int s_front_slot = 0;
static bool s_has_frame = false;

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

static void set_audio_note(const char *note) {
    LWP_MutexLock(s_status_mtx);
    snprintf(s_status.audio_note, sizeof(s_status.audio_note), "%s", note ? note : "");
    LWP_MutexUnlock(s_status_mtx);
}

static void ring_push(u8 *ring, u32 size, u32 mask, volatile u32 *head_p, volatile u32 *tail_p,
                      const u8 *data, u32 len) {
    u32 off = 0;
    while (off < len && !s_stop_req) {
        u32 head = *head_p;
        u32 tail = *tail_p;
        u32 space = size - (head - tail);
        if (space == 0) {
            usleep(2000);
            continue;
        }
        u32 chunk = len - off;
        if (chunk > space) chunk = space;
        u32 idx = head & mask;
        u32 first = size - idx;
        if (first >= chunk) {
            memcpy(ring + idx, data + off, chunk);
        } else {
            memcpy(ring + idx, data + off, first);
            memcpy(ring, data + off + first, chunk - first);
        }
        mem_barrier();
        *head_p = head + chunk;
        off += chunk;
    }
}

static u32 ring_pop(u8 *ring, u32 size, u32 mask, volatile u32 *head_p, volatile u32 *tail_p,
                    u8 *out, u32 max_len) {
    u32 head = *head_p;
    u32 tail = *tail_p;
    u32 avail = head - tail;
    if (avail == 0) return 0;
    u32 take = (avail < max_len) ? avail : max_len;
    u32 idx = tail & mask;
    u32 first = size - idx;
    if (first >= take) {
        memcpy(out, ring + idx, take);
    } else {
        memcpy(out, ring + idx, first);
        memcpy(out + first, ring, take - first);
    }
    mem_barrier();
    *tail_p = tail + take;
    return take;
}

// ---------------------------------------------------------------------------
// AESND Audio Callback (Interrupt Context - Lock-Free!)
// ---------------------------------------------------------------------------

static void aesnd_voice_cb(AESNDPB *pb, u32 state, void *cb_arg) {
    (void)cb_arg;
    if (state != VOICE_STATE_STREAM) return;

    u8 *dst = s_dma_buf[s_dma_idx];
    s_dma_idx ^= 1;

    u32 head = s_pcm_head;
    u32 tail = s_pcm_tail;
    u32 avail = head - tail;

    if (!s_audio_ready || s_muted || avail < AESND_DMA_BYTES) {
        memset(dst, 0, AESND_DMA_BYTES);
        if (s_audio_ready && !s_muted && avail < AESND_DMA_BYTES) {
            s_audio_ready = false;
        }
        if (s_muted && avail >= AESND_DMA_BYTES) {
            s_pcm_tail = tail + AESND_DMA_BYTES;
        }
    } else {
        u32 idx = tail & PCM_RING_MASK;
        u32 first = PCM_RING_SIZE - idx;
        if (first >= AESND_DMA_BYTES) {
            memcpy(dst, s_pcm_ring + idx, AESND_DMA_BYTES);
        } else {
            memcpy(dst, s_pcm_ring + idx, first);
            memcpy(dst + first, s_pcm_ring, AESND_DMA_BYTES - first);
        }
        mem_barrier();
        s_pcm_tail = tail + AESND_DMA_BYTES;
    }

    DCFlushRange(dst, AESND_DMA_BYTES);
    AESND_SetVoiceBuffer(pb, dst, AESND_DMA_BYTES);
}

// ---------------------------------------------------------------------------
// Native 188-byte MPEG-TS + PES Demuxer
// ---------------------------------------------------------------------------

typedef struct {
    int pmt_pid;
    int video_pid;
    int audio_pid;
    u8 video_type;
    u8 audio_type;
    bool video_started;
    bool audio_started;
    bool codec_error_reported;

    // Sync accumulation buffer
    u8 buf[188 * 16];
    int buf_len;
} TsDemuxer;

static void ts_parse_pat(TsDemuxer *ts, const u8 *p, int len, bool pusi) {
    if (!pusi || len < 1) return;
    int ptr = p[0];
    p += 1 + ptr;
    len -= 1 + ptr;
    if (len < 12 || p[0] != 0x00) return; // table_id 0 = PAT

    int sec_len = ((p[1] & 0x0F) << 8) | p[2];
    int end = 3 + sec_len - 4; // exclude CRC32
    if (end > len) end = len;

    for (int off = 8; off + 4 <= end; off += 4) {
        int prog_num = (p[off] << 8) | p[off + 1];
        int pid = ((p[off + 2] & 0x1F) << 8) | p[off + 3];
        if (prog_num != 0 && pid != 0) {
            ts->pmt_pid = pid;
            break;
        }
    }
}

static void ts_parse_pmt(TsDemuxer *ts, const u8 *p, int len, bool pusi) {
    if (!pusi || len < 1) return;
    int ptr = p[0];
    p += 1 + ptr;
    len -= 1 + ptr;
    if (len < 12 || p[0] != 0x02) return; // table_id 2 = PMT

    int sec_len = ((p[1] & 0x0F) << 8) | p[2];
    int end = 3 + sec_len - 4;
    if (end > len) end = len;
    if (end < 12) return;

    int prog_info_len = ((p[10] & 0x0F) << 8) | p[11];
    int off = 12 + prog_info_len;

    int found_vid = -1, found_aud = -1;
    u8 found_vtype = 0, found_atype = 0;

    while (off + 5 <= end) {
        u8 stype = p[off];
        int epid = ((p[off + 1] & 0x1F) << 8) | p[off + 2];
        int es_info_len = ((p[off + 3] & 0x0F) << 8) | p[off + 4];
        off += 5 + es_info_len;

        if (stype == 0x01 || stype == 0x02) { // MPEG-1 / MPEG-2 Video
            if (found_vid < 0) { found_vid = epid; found_vtype = stype; }
        } else if (stype == 0x1B || stype == 0x24) { // H.264 / HEVC
            if (found_vtype == 0) found_vtype = stype;
        } else if (stype == 0x03 || stype == 0x04) { // MPEG-1/2 Audio (MP1/MP2/MP3)
            if (found_aud < 0) { found_aud = epid; found_atype = stype; }
        } else if (stype == 0x0F || stype == 0x11 || stype == 0x81) { // AAC / LATM / AC3
            if (found_atype == 0) found_atype = stype;
        }
    }

    ts->video_pid  = found_vid;
    ts->video_type = found_vtype;
    ts->audio_pid  = found_aud;
    ts->audio_type = found_atype;

    if (found_vid < 0 && !ts->codec_error_reported) {
        ts->codec_error_reported = true;
        if (found_vtype == 0x1B) {
            set_status(PLAYER_ERROR, "H.264 STREAM: SET TUNARR TO MPEG2VIDEO + MP3", 0);
        } else if (found_vtype == 0x24) {
            set_status(PLAYER_ERROR, "HEVC STREAM: SET TUNARR TO MPEG2VIDEO + MP3", 0);
        } else if (found_vtype != 0) {
            char msg[96];
            snprintf(msg, sizeof(msg), "UNSUPPORTED VIDEO (0x%02X): USE MPEG2VIDEO", found_vtype);
            set_status(PLAYER_ERROR, msg, 0);
        }
    }

    if (found_aud < 0) {
        if (found_atype == 0x0F || found_atype == 0x11) {
            set_audio_note("AAC AUDIO (SET TUNARR AUDIO TO MP3)");
        } else if (found_atype == 0x81) {
            set_audio_note("AC3 AUDIO (SET TUNARR AUDIO TO MP3)");
        }
    } else {
        set_audio_note("");
    }
}

static void ts_handle_pes(TsDemuxer *ts, const u8 *payload, int len, bool pusi, bool is_video) {
    if (len <= 0) return;

    if (pusi) {
        if (len >= 9 && payload[0] == 0x00 && payload[1] == 0x00 && payload[2] == 0x01) {
            int pes_hdr_len = 9 + payload[8];
            if (pes_hdr_len <= len) {
                payload += pes_hdr_len;
                len -= pes_hdr_len;
                if (is_video) ts->video_started = true;
                else ts->audio_started = true;
            } else {
                return;
            }
        }
    }

    if (is_video) {
        if (!ts->video_started || len <= 0) return;
        ring_push(s_vid_ring, VID_RING_SIZE, VID_RING_MASK, &s_vid_head, &s_vid_tail, payload, (u32)len);
    } else {
        if (!ts->audio_started || len <= 0) return;
        ring_push(s_aud_ring, AUD_RING_SIZE, AUD_RING_MASK, &s_aud_head, &s_aud_tail, payload, (u32)len);
    }
}

static void ts_process_packet(TsDemuxer *ts, const u8 *pkt) {
    if (pkt[0] != 0x47) return;
    if (pkt[1] & 0x80) return; // transport_error_indicator

    bool pusi = (pkt[1] & 0x40) != 0;
    int pid = ((pkt[1] & 0x1F) << 8) | pkt[2];
    int afc = (pkt[3] >> 4) & 0x03;
    if (!(afc & 1)) return; // no payload

    int off = 4;
    if (afc & 2) {
        int af_len = pkt[4];
        off = 5 + af_len;
        if (off >= 188) return;
    }

    const u8 *payload = pkt + off;
    int plen = 188 - off;

    if (pid == 0x0000) {
        ts_parse_pat(ts, payload, plen, pusi);
    } else if (ts->pmt_pid > 0 && pid == ts->pmt_pid) {
        ts_parse_pmt(ts, payload, plen, pusi);
    } else if (ts->video_pid > 0 && pid == ts->video_pid) {
        ts_handle_pes(ts, payload, plen, pusi, true);
    } else if (ts->audio_pid > 0 && pid == ts->audio_pid) {
        ts_handle_pes(ts, payload, plen, pusi, false);
    }
}

static void ts_feed_bytes(TsDemuxer *ts, const u8 *data, int len) {
    int pos = 0;
    while (pos < len && !s_stop_req) {
        int space = (int)sizeof(ts->buf) - ts->buf_len;
        int copy = (len - pos < space) ? (len - pos) : space;
        memcpy(ts->buf + ts->buf_len, data + pos, (size_t)copy);
        ts->buf_len += copy;
        pos += copy;

        int i = 0;
        while (i + 188 * 2 <= ts->buf_len && !s_stop_req) {
            if (ts->buf[i] == 0x47 && ts->buf[i + 188] == 0x47) {
                ts_process_packet(ts, ts->buf + i);
                i += 188;
            } else {
                i++;
            }
        }
        if (i > 0) {
            ts->buf_len -= i;
            if (ts->buf_len > 0) memmove(ts->buf, ts->buf + i, (size_t)ts->buf_len);
        }
    }
}

// ---------------------------------------------------------------------------
// HTTP Chunked-Encoding-Aware Stream Reader Thread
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

typedef struct {
    bool chunked;
    int chunk_rem;
    char line[32];
    int line_len;
    int skip_crlf;
} ChunkDecoder;

static void feed_http_body(ChunkDecoder *cd, TsDemuxer *ts, const u8 *data, int len) {
    if (!cd->chunked) {
        ts_feed_bytes(ts, data, len);
        return;
    }

    int i = 0;
    while (i < len && !s_stop_req) {
        if (cd->skip_crlf > 0) {
            if (data[i] == '\r' || data[i] == '\n') {
                cd->skip_crlf--;
                i++;
                continue;
            }
            cd->skip_crlf = 0;
        }
        if (cd->chunk_rem > 0) {
            int take = len - i;
            if (take > cd->chunk_rem) take = cd->chunk_rem;
            ts_feed_bytes(ts, data + i, take);
            i += take;
            cd->chunk_rem -= take;
            if (cd->chunk_rem == 0) cd->skip_crlf = 2;
        } else {
            char c = (char)data[i++];
            if (c == '\n') {
                cd->line[cd->line_len] = '\0';
                cd->chunk_rem = (int)strtol(cd->line, NULL, 16);
                cd->line_len = 0;
                if (cd->chunk_rem <= 0) cd->chunk_rem = 0;
            } else if (c != '\r' && cd->line_len < (int)sizeof(cd->line) - 1) {
                cd->line[cd->line_len++] = c;
            }
        }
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

static int open_tunarr_stream(const char *ip_str, const char *enc_id, bool use_dot_ts,
                              char *hdr_out, int hdr_cap, int *hdr_len_out, char **body_out) {
    int sock = net_connect_tcp(&s_tune_cfg, 5000);
    if (sock < 0 || s_stop_req) {
        if (sock >= 0) net_close(sock);
        return -1;
    }

    char req[512];
    int req_len;
    if (!use_dot_ts) {
        req_len = snprintf(
            req, sizeof(req),
            "GET /stream/channels/%s?streamMode=mpegts HTTP/1.0\r\n"
            "Host: %s:%u\r\nUser-Agent: WiiTunarrDirect/1.0\r\nConnection: close\r\n\r\n",
            enc_id, ip_str, (unsigned)s_tune_cfg.port
        );
    } else {
        req_len = snprintf(
            req, sizeof(req),
            "GET /stream/channels/%s.ts HTTP/1.0\r\n"
            "Host: %s:%u\r\nUser-Agent: WiiTunarrDirect/1.0\r\nConnection: close\r\n\r\n",
            enc_id, ip_str, (unsigned)s_tune_cfg.port
        );
    }

    int sent = 0;
    while (sent < req_len && !s_stop_req) {
        struct pollsd pfd = { .socket = sock, .events = POLLOUT, .revents = 0 };
        if (net_poll(&pfd, 1, 1000) <= 0) break;
        int n = net_send(sock, req + sent, req_len - sent, 0);
        if (n <= 0) break;
        sent += n;
    }
    if (sent != req_len) {
        net_close(sock);
        return -1;
    }

    LWP_MutexLock(s_control_mtx);
    s_active_sock = sock;
    LWP_MutexUnlock(s_control_mtx);
    int hlen = 0;
    char *bstart = NULL;

    u64 header_start = gettime();
    while (!s_stop_req && hlen < hdr_cap - 1) {
        if (ticks_to_millisecs(gettime() - header_start) >= 20000) break;
        struct pollsd pfd;
        pfd.socket = sock;
        pfd.events = POLLIN;
        pfd.revents = 0;
        s32 pr = net_poll(&pfd, 1, 250);
        if (pr < 0) break;
        if (pr == 0) continue;

        s32 r = net_recv(sock, hdr_out + hlen, hdr_cap - 1 - hlen, 0);
        if (r <= 0) break;
        hlen += r;
        hdr_out[hlen] = '\0';
        bstart = strstr(hdr_out, "\r\n\r\n");
        if (bstart) break;
    }

    if (s_stop_req || !bstart) {
        close_stream_socket(sock);
        return -1;
    }

    int code = (strncmp(hdr_out, "HTTP/1.", 7) == 0) ? atoi(hdr_out + 9) : 200;
    if (code != 200) {
        close_stream_socket(sock);
        return -code;
    }

    *hdr_len_out = hlen;
    *body_out = bstart + 4;
    return sock;
}

static void *net_thread_fn(void *arg) {
    (void)arg;
    char msg[96], ip_str[32], enc_id[192];
    config_format_ip(&s_tune_cfg, ip_str, sizeof(ip_str));
    url_encode(s_tune_ch_id, enc_id, sizeof(enc_id));

    snprintf(msg, sizeof(msg), "TUNING CH %d...", s_tune_ch_num);
    set_status(PLAYER_CONNECTING, msg, 0);

    static char hdr[1536];
    int hlen = 0;
    char *body_start = NULL;

    int sock = open_tunarr_stream(ip_str, enc_id, false, hdr, sizeof(hdr), &hlen, &body_start);
    if (sock < 0 && !s_stop_req) {
        sock = open_tunarr_stream(ip_str, enc_id, true, hdr, sizeof(hdr), &hlen, &body_start);
    }

    if (sock < 0 || s_stop_req) {
        if (sock >= 0) close_stream_socket(sock);
        if (!s_stop_req) {
            if (sock < -1) snprintf(msg, sizeof(msg), "TUNARR STREAM HTTP %d", -sock);
            else snprintf(msg, sizeof(msg), "CANNOT REACH TUNARR %s:%u", ip_str, (unsigned)s_tune_cfg.port);
            set_status(PLAYER_ERROR, msg, 0);
        }
        s_net_eof = true;
        return NULL;
    }

    static TsDemuxer ts;
    memset(&ts, 0, sizeof(ts));
    ts.pmt_pid = ts.video_pid = ts.audio_pid = -1;

    ChunkDecoder cd;
    memset(&cd, 0, sizeof(cd));
    if (strstr(hdr, "chunked") != NULL || strstr(hdr, "Chunked") != NULL) {
        cd.chunked = true;
    }

    snprintf(msg, sizeof(msg), "BUFFERING CH %d...", s_tune_ch_num);
    set_status(PLAYER_BUFFERING, msg, 15);

    int body_off = (int)(body_start - hdr);
    if (hlen > body_off) {
        feed_http_body(&cd, &ts, (const u8 *)(hdr + body_off), hlen - body_off);
    }

    static u8 rx[8192];
    int idle_polls = 0;

    while (!s_stop_req) {
        struct pollsd pfd;
        pfd.socket = sock;
        pfd.events = POLLIN;
        pfd.revents = 0;
        s32 pr = net_poll(&pfd, 1, 100);
        if (pr < 0) break;
        if (pr == 0) {
            idle_polls++;
            if (idle_polls > 150) {
                set_status(PLAYER_ERROR, "TUNARR STREAM TIMED OUT", 0);
                break;
            }
            continue;
        }
        idle_polls = 0;

        s32 r = net_recv(sock, rx, sizeof(rx), 0);
        if (r <= 0) {
            if (!s_stop_req) set_status(PLAYER_ERROR, "SIGNAL LOST", 0);
            break;
        }

        feed_http_body(&cd, &ts, rx, (int)r);
    }

    close_stream_socket(sock);
    s_net_eof = true;
    return NULL;
}

// ---------------------------------------------------------------------------
// libmpeg2 Video Decode Thread (MPEG-1 & MPEG-2 -> GX_TF_I8 Textures)
// ---------------------------------------------------------------------------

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

static void *decode_video_session(void *arg) {
    (void)arg;

    // Wait for initial video ES data
    while (!s_stop_req && !s_net_eof) {
        u32 avail = ring_avail(s_vid_head, s_vid_tail);
        if (avail >= 32768) break;
        if (avail > 0) {
            int pct = (int)((avail * 100) / 32768);
            if (pct > 99) pct = 99;
            char msg[96];
            snprintf(msg, sizeof(msg), "BUFFERING CH %d (%d%%)...", s_tune_ch_num, pct);
            set_status(PLAYER_BUFFERING, msg, pct);
        }
        usleep(10000);
    }
    if (s_stop_req) return NULL;

    mpeg2dec_t *dec = mpeg2_init();
    if (!dec) {
        set_status(PLAYER_ERROR, "MPEG2 INIT FAILED", 0);
        return NULL;
    }

    const mpeg2_info_t *info = mpeg2_info(dec);
    static u8 es_chunk[16384];
    u64 next_frame_tick = gettime();

    while (!s_stop_req) {
        mpeg2_state_t st = mpeg2_parse(dec);

        if (st == STATE_BUFFER) {
            u32 got = ring_pop(s_vid_ring, VID_RING_SIZE, VID_RING_MASK, &s_vid_head, &s_vid_tail,
                               es_chunk, sizeof(es_chunk));
            if (got == 0) {
                if (s_net_eof) break;
                usleep(4000);
                continue;
            }
            mpeg2_buffer(dec, es_chunk, es_chunk + got);
        } else if (st == STATE_SLICE || st == STATE_END || st == STATE_INVALID_END) {
            if (info->display_fbuf && info->sequence) {
                int tw = (int)info->sequence->width;
                int th = (int)info->sequence->height;
                int cw = (int)info->sequence->chroma_width;
                int ch = (int)info->sequence->chroma_height;
                int pw = (int)info->sequence->picture_width;
                int ph = (int)info->sequence->picture_height;

                if (tw > 0 && th > 0 && cw == tw / 2 && ch == th / 2 &&
                    (tw & 7) == 0 && (th & 3) == 0 && ensure_video_textures(tw, th)) {

                    int back = s_front_slot ^ 1;
                    gfx_swizzle_i8(info->display_fbuf->buf[0], tw, tw, th, s_tex_y[back]);
                    gfx_swizzle_i8(info->display_fbuf->buf[1], cw, cw, ch, s_tex_cb[back]);
                    gfx_swizzle_i8(info->display_fbuf->buf[2], cw, cw, ch, s_tex_cr[back]);

                    DCFlushRange(s_tex_y[back],  tw * th);
                    DCFlushRange(s_tex_cb[back], cw * ch);
                    DCFlushRange(s_tex_cr[back], cw * ch);

                    f32 dar = (ph > 0) ? ((f32)pw / (f32)ph) : (4.0f / 3.0f);
                    if (info->sequence->pixel_width > 0 && info->sequence->pixel_height > 0) {
                        dar *= (f32)info->sequence->pixel_width / (f32)info->sequence->pixel_height;
                    }

                    // Frame pacing from MPEG-2 sequence frame_period (27MHz ticks)
                    u64 frame_us = 33367; // default 29.97fps
                    if (info->sequence->frame_period > 0) {
                        frame_us = (u64)info->sequence->frame_period / 27ULL;
                        if (frame_us < 15000) frame_us = 16667;
                        if (frame_us > 60000) frame_us = 41667;
                    }
                    // Gently speed up if video ES buffer is filling up (> 60%)
                    u32 vid_q = ring_avail(s_vid_head, s_vid_tail);
                    if (vid_q > (VID_RING_SIZE * 60 / 100)) {
                        frame_us = (frame_us * 92) / 100;
                    }

                    u64 now = gettime();
                    if (now < next_frame_tick) {
                        u64 wait_us = ticks_to_microsecs(next_frame_tick - now);
                        if (wait_us > 1000 && wait_us < 50000) {
                            usleep((useconds_t)wait_us);
                        }
                        next_frame_tick += microsecs_to_ticks(frame_us);
                    } else {
                        next_frame_tick = now + microsecs_to_ticks(frame_us);
                    }

                    LWP_MutexLock(s_video_mtx);
                    s_front_slot = back;
                    s_disp_w = pw;
                    s_disp_h = ph;
                    s_dar = dar;
                    s_has_frame = true;
                    LWP_MutexUnlock(s_video_mtx);

                    LWP_MutexLock(s_status_mtx);
                    s_status.has_video = true;
                    s_status.video_w = pw;
                    s_status.video_h = ph;
                    s_status.frames_decoded++;
                    if (s_status.state != PLAYER_PLAYING) {
                        s_status.state = PLAYER_PLAYING;
                        s_status.status_text[0] = '\0';
                    }
                    LWP_MutexUnlock(s_status_mtx);
                }
            }
        }
    }

    mpeg2_close(dec);
    return NULL;
}

// ---------------------------------------------------------------------------
// libmad Audio Decode Thread (MP1 / MP2 / MP3 -> AESND PCM Ring)
// ---------------------------------------------------------------------------

static inline s16 mad_scale_s16(mad_fixed_t sample) {
    sample += (1L << (MAD_F_FRACBITS - 16));
    if (sample >= MAD_F_ONE) sample = MAD_F_ONE - 1;
    else if (sample < -MAD_F_ONE) sample = -MAD_F_ONE;
    return (s16)(sample >> (MAD_F_FRACBITS + 1 - 16));
}

static void *aud_thread_fn(void *arg) {
    (void)arg;

    struct mad_stream stream;
    struct mad_frame frame;
    struct mad_synth synth;
    mad_stream_init(&stream);
    mad_frame_init(&frame);
    mad_synth_init(&synth);

    static u8 in_buf[16384 + MAD_BUFFER_GUARD];
    static s16 pcm_out[1152 * 2];
    int in_len = 0;
    unsigned int last_sr = 0;

    while (!s_stop_req) {
        // Pace against AESND PCM buffer ceiling
        if (ring_avail(s_pcm_head, s_pcm_tail) > PCM_HIGH_WATER) {
            usleep(6000);
            continue;
        }

        // Refill MAD input buffer
        if (in_len < 4096) {
            u32 got = ring_pop(s_aud_ring, AUD_RING_SIZE, AUD_RING_MASK, &s_aud_head, &s_aud_tail,
                               in_buf + in_len, (u32)(16384 - in_len));
            if (got == 0) {
                if (s_net_eof && in_len == 0) break;
                if (in_len < 512) {
                    usleep(5000);
                    continue;
                }
            }
            in_len += (int)got;
        }

        mad_stream_buffer(&stream, in_buf, (unsigned long)in_len);

        while (!s_stop_req) {
            if (ring_avail(s_pcm_head, s_pcm_tail) > PCM_HIGH_WATER) break;

            if (mad_frame_decode(&frame, &stream) == -1) {
                if (stream.error == MAD_ERROR_BUFLEN) break;
                if (MAD_RECOVERABLE(stream.error)) continue;
                break;
            }

            if (frame.header.samplerate != last_sr && frame.header.samplerate >= 8000 &&
                frame.header.samplerate <= 48000 && s_voice) {
                last_sr = frame.header.samplerate;
                AESND_SetVoiceFrequency(s_voice, (f32)last_sr);
            }

            mad_synth_frame(&synth, &frame);
            int nsamples = synth.pcm.length;
            if (nsamples > 1152) nsamples = 1152;
            bool stereo = (synth.pcm.channels >= 2);

            for (int i = 0; i < nsamples; i++) {
                s16 l = mad_scale_s16(synth.pcm.samples[0][i]);
                s16 r = stereo ? mad_scale_s16(synth.pcm.samples[1][i]) : l;
                pcm_out[i * 2 + 0] = l;
                pcm_out[i * 2 + 1] = r;
            }

            u32 bytes = (u32)(nsamples * 4);
            u32 space = PCM_RING_SIZE - ring_avail(s_pcm_head, s_pcm_tail);
            if (space >= bytes) {
                ring_push(s_pcm_ring, PCM_RING_SIZE, PCM_RING_MASK, &s_pcm_head, &s_pcm_tail,
                          (const u8 *)pcm_out, bytes);
                if (!s_audio_ready && ring_avail(s_pcm_head, s_pcm_tail) >= PCM_PREBUF_BYTES) {
                    s_audio_ready = true;
                }
            }
        }

        // Preserve unconsumed tail bytes in in_buf
        if (stream.next_frame && stream.next_frame > in_buf && stream.next_frame <= in_buf + in_len) {
            int rem = (int)((in_buf + in_len) - stream.next_frame);
            if (rem > 0) memmove(in_buf, stream.next_frame, (size_t)rem);
            in_len = rem;
        } else if (stream.error != MAD_ERROR_BUFLEN) {
            in_len = 0;
        }
    }

    mad_synth_finish(&synth);
    mad_frame_finish(&frame);
    mad_stream_finish(&stream);
    return NULL;
}

static void *vid_thread_fn(void *arg) {
    decode_video_session(arg);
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
            if (status.state == PLAYER_ERROR || s_net_eof || s_decoder_done) {
                char reason[96];
                snprintf(reason, sizeof(reason), "%s", status.status_text[0] ? status.status_text : "SIGNAL LOST");
                stop_session();
                active = false;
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

    s_vid_ring  = (u8 *)memalign(32, VID_RING_SIZE);
    s_aud_ring  = (u8 *)memalign(32, AUD_RING_SIZE);
    s_pcm_ring  = (u8 *)memalign(32, PCM_RING_SIZE);
    s_net_stack = (u8 *)memalign(32, NET_STACK_SIZE);
    s_vid_stack = (u8 *)memalign(32, VID_STACK_SIZE);
    s_aud_stack = (u8 *)memalign(32, AUD_STACK_SIZE);

    AESND_Init();
    memset(s_dma_buf, 0, sizeof(s_dma_buf));
    DCFlushRange(s_dma_buf, sizeof(s_dma_buf));

    s_voice = AESND_AllocateVoiceWithArg(aesnd_voice_cb, NULL);
    if (s_voice) {
        AESND_SetVoiceFormat(s_voice, VOICE_STEREO16);
        AESND_SetVoiceFrequency(s_voice, 48000);
        AESND_SetVoiceVolume(s_voice, 255, 255);
        AESND_SetVoiceStream(s_voice, true);
        AESND_SetVoiceBuffer(s_voice, s_dma_buf[0], AESND_DMA_BYTES);
        AESND_SetVoiceStop(s_voice, false);
    }

    s_inited = true;
    LWP_MutexInit(&s_control_mtx, false);
    s_control_exit = false;
    s_want_play = false;
    s_request_serial = 0;
    if (!s_vid_ring || !s_aud_ring || !s_pcm_ring || !s_net_stack || !s_vid_stack || !s_aud_stack) {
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

    if (s_net_thread != LWP_THREAD_NULL) { LWP_JoinThread(s_net_thread, NULL); s_net_thread = LWP_THREAD_NULL; }
    if (s_vid_thread != LWP_THREAD_NULL) { LWP_JoinThread(s_vid_thread, NULL); s_vid_thread = LWP_THREAD_NULL; }
    if (s_aud_thread != LWP_THREAD_NULL) { LWP_JoinThread(s_aud_thread, NULL); s_aud_thread = LWP_THREAD_NULL; }

    s_vid_head = s_vid_tail = 0;
    s_aud_head = s_aud_tail = 0;
    s_pcm_head = s_pcm_tail = 0;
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
    s_status.audio_note[0] = '\0';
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



    if (s_voice) {
        AESND_SetVoiceStop(s_voice, true);
        AESND_FreeVoice(s_voice);
        s_voice = NULL;
    }

    for (int i = 0; i < 2; i++) {
        free(s_tex_y[i]);  s_tex_y[i]  = NULL;
        free(s_tex_cb[i]); s_tex_cb[i] = NULL;
        free(s_tex_cr[i]); s_tex_cr[i] = NULL;
    }
    free(s_vid_ring);  s_vid_ring  = NULL;
    free(s_aud_ring);  s_aud_ring  = NULL;
    free(s_pcm_ring);  s_pcm_ring  = NULL;
    free(s_net_stack); s_net_stack = NULL;
    free(s_vid_stack); s_vid_stack = NULL;
    free(s_aud_stack); s_aud_stack = NULL;

    LWP_MutexDestroy(s_control_mtx);
    LWP_MutexDestroy(s_video_mtx);
    LWP_MutexDestroy(s_status_mtx);
    s_inited = false;
}

static void start_session(const AppConfig *cfg, const char *channel_id, int channel_num) {
    s_decoder_done = false;

    s_tune_cfg = *cfg;
    snprintf(s_tune_ch_id, sizeof(s_tune_ch_id), "%s", channel_id);
    s_tune_ch_num = channel_num;

    LWP_MutexLock(s_status_mtx);
    snprintf(s_status.channel_id, sizeof(s_status.channel_id), "%s", channel_id);
    s_status.state = PLAYER_CONNECTING;
    s_status.has_video = false;
    s_status.buffer_pct = 0;
    s_status.frames_decoded = 0;
    s_status.audio_note[0] = '\0';
    LWP_MutexUnlock(s_status_mtx);

    s_stop_req = false;
    s_net_eof = false;
    s_vid_head = s_vid_tail = 0;
    s_aud_head = s_aud_tail = 0;
    s_pcm_head = s_pcm_tail = 0;
    s_audio_ready = false;

    if (LWP_CreateThread(&s_net_thread, net_thread_fn, NULL, s_net_stack, NET_STACK_SIZE, 56) < 0) {
        s_net_thread = LWP_THREAD_NULL;
        set_status(PLAYER_ERROR, "PLAYBACK WORKER FAILED", 0);
        return;
    }
    if (LWP_CreateThread(&s_aud_thread, aud_thread_fn, NULL, s_aud_stack, AUD_STACK_SIZE, 54) < 0) {
        s_aud_thread = LWP_THREAD_NULL;
        set_status(PLAYER_ERROR, "PLAYBACK WORKER FAILED", 0);
        return;
    }
    if (LWP_CreateThread(&s_vid_thread, vid_thread_fn, NULL, s_vid_stack, VID_STACK_SIZE, 48) < 0) {
        s_vid_thread = LWP_THREAD_NULL;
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

void player_get_status(PlayerStatus *out) {
    LWP_MutexLock(s_status_mtx);
    *out = s_status;
    out->muted = s_muted;
    LWP_MutexUnlock(s_status_mtx);
}

bool player_draw_video(f32 x, f32 y, f32 w, f32 h, AspectMode aspect) {
    LWP_MutexLock(s_video_mtx);
    if (!s_has_frame || !s_tex_y[s_front_slot]) {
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
    f32 src_ar = (s_dar > 0.5f && s_dar < 3.0f) ? s_dar : (4.0f / 3.0f);
    f32 dst_ar = (h > 0.0f) ? (w / h) : (4.0f / 3.0f);

    f32 dx = x, dy = y, dw = w, dh = h;
    f32 u0 = 0.0f, v0 = 0.0f, u1 = u_max, v1 = v_max;

    if (aspect == ASPECT_FIT) {
        if (src_ar > dst_ar + 0.02f) {
            // Letterbox top & bottom
            dh = w / src_ar;
            dy = y + (h - dh) * 0.5f;
        } else if (src_ar < dst_ar - 0.02f) {
            // Pillarbox left & right
            dw = h * src_ar;
            dx = x + (w - dw) * 0.5f;
        }
    } else if (aspect == ASPECT_CROP) {
        if (src_ar > dst_ar + 0.02f) {
            // Center-crop horizontal edges to fill 4:3 CRT
            f32 keep = dst_ar / src_ar;
            f32 trim = (1.0f - keep) * 0.5f * u_max;
            u0 = trim;
            u1 = u_max - trim;
        } else if (src_ar < dst_ar - 0.02f) {
            f32 keep = src_ar / dst_ar;
            f32 trim = (1.0f - keep) * 0.5f * v_max;
            v0 = trim;
            v1 = v_max - trim;
        }
    }

    GXTexObj ty, tcb, tcr;
    GX_InitTexObj(&ty,  s_tex_y[slot],  (u16)tw, (u16)th, GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObj(&tcb, s_tex_cb[slot], (u16)cw, (u16)ch, GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObj(&tcr, s_tex_cr[slot], (u16)cw, (u16)ch, GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&ty,  GX_LINEAR, GX_LINEAR);
    GX_InitTexObjFilterMode(&tcb, GX_LINEAR, GX_LINEAR);
    GX_InitTexObjFilterMode(&tcr, GX_LINEAR, GX_LINEAR);

    gfx_draw_yuv_quad(dx, dy, dw, dh, &ty, &tcb, &tcr, u0, v0, u1, v1);
    LWP_MutexUnlock(s_video_mtx);
    return true;
}
