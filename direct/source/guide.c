#include "guide.h"
#include <network.h>
#include <poll.h>
#include <fcntl.h>
#include <errno.h>
#include <ogc/lwp_watchdog.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static bool s_net_ready = false;
static char s_local_ip[32] = "0.0.0.0";

bool net_ensure_initialized(char *ip_out, int ip_out_size, char *err_out, int err_out_size) {
    if (s_net_ready) {
        if (ip_out) snprintf(ip_out, ip_out_size, "%s", s_local_ip);
        return true;
    }

    char ip[16] = {0}, gw[16] = {0}, mask[16] = {0};
    s32 ret = if_config(ip, mask, gw, true, 5);
    if (ret < 0) {
        ret = net_init();
        if (ret < 0) {
            if (err_out) snprintf(err_out, err_out_size, "Network init failed (%d)", (int)ret);
            return false;
        }
        u32 host_ip = net_gethostip();
        struct in_addr addr;
        addr.s_addr = host_ip;
        snprintf(s_local_ip, sizeof(s_local_ip), "%u.%u.%u.%u",
                 (unsigned)ip4_addr1(&addr), (unsigned)ip4_addr2(&addr),
                 (unsigned)ip4_addr3(&addr), (unsigned)ip4_addr4(&addr));
    } else {
        snprintf(s_local_ip, sizeof(s_local_ip), "%s", ip);
    }

    s_net_ready = true;
    if (ip_out) snprintf(ip_out, ip_out_size, "%s", s_local_ip);
    return true;
}

int net_connect_tcp(const AppConfig *cfg, int timeout_ms) {
    s32 sock = net_socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (sock < 0) return -1;

    // Wii IOS-safe non-blocking connect loop (max timeout_ms, default 3500ms)
    s32 flags = net_fcntl(sock, F_GETFL, 0);
    bool nonblock = false;
    if (flags >= 0 && net_fcntl(sock, F_SETFL, flags | O_NONBLOCK) >= 0) {
        nonblock = true;
    }

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(cfg->port);
    sa.sin_addr.s_addr = htonl(
        ((u32)cfg->ip[0] << 24) |
        ((u32)cfg->ip[1] << 16) |
        ((u32)cfg->ip[2] << 8)  |
        ((u32)cfg->ip[3])
    );

    int max_ms = (timeout_ms > 0) ? timeout_ms : 3500;
    int waited = 0;
    bool connected = false;

    while (waited <= max_ms) {
        s32 ret = net_connect(sock, (struct sockaddr *)&sa, sizeof(sa));
        if (ret == 0 || ret == -EISCONN) {
            connected = true;
            break;
        }
        if (!nonblock) {
            break;
        }
        if (ret == -EINPROGRESS || ret == -EALREADY || ret == -EAGAIN || ret == -115 || ret == -119) {
            usleep(50000);
            waited += 50;
            continue;
        }
        break;
    }

    if (!connected) {
        net_close(sock);
        return -1;
    }

    if (nonblock) {
        net_fcntl(sock, F_SETFL, flags & ~O_NONBLOCK);
    }
    return (int)sock;
}

static int recv_with_timeout(int sock, char *buf, int max_len, int timeout_ms) {
    struct pollsd pfd;
    pfd.socket = sock;
    pfd.events = POLLIN;
    pfd.revents = 0;

    s32 pr = net_poll(&pfd, 1, timeout_ms);
    if (pr <= 0) return pr;
    s32 r = net_recv(sock, buf, max_len, 0);
    return (r > 0) ? (int)r : 0;
}

// ---------------------------------------------------------------------------
// Date / Timestamp Parsing (HTTP Date header + XMLTV YYYYMMDDHHMMSS +ZZZZ)
// ---------------------------------------------------------------------------

static int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= (m <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

static int64_t parse_http_date(const char *hdr) {
    // e.g. "Date: Wed, 09 Dec 2026 23:58:12 GMT"
    const char *p = strstr(hdr, "\r\nDate:");
    if (!p) p = strstr(hdr, "\r\ndate:");
    if (!p) return 0;
    p += 7;
    while (*p == ' ') p++;

    char wday[8], mon_s[8];
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    if (sscanf(p, "%7[^,], %d %7s %d %d:%d:%d", wday, &day, mon_s, &year, &hh, &mm, &ss) != 7) {
        return 0;
    }

    static const char *MONS[12] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    int mon = 0;
    for (int i = 0; i < 12; i++) {
        if (strncasecmp(mon_s, MONS[i], 3) == 0) { mon = i + 1; break; }
    }
    if (mon == 0 || year < 2000) return 0;

    int64_t days = days_from_civil(year, (unsigned)mon, (unsigned)day);
    return days * 86400 + hh * 3600 + mm * 60 + ss;
}

static bool parse_xmltv_ts(const char *s, int64_t *utc_out, int32_t *tz_out) {
    if (!s || strlen(s) < 14) return false;
    int y = 0, mo = 0, d = 0, hh = 0, mm = 0, ss = 0;
    if (sscanf(s, "%4d%2d%2d%2d%2d%2d", &y, &mo, &d, &hh, &mm, &ss) != 6) return false;
    if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31) return false;

    int32_t tz_sec = 0;
    const char *p = s + 14;
    while (*p == ' ') p++;
    if (*p == '+' || *p == '-') {
        int sign = (*p == '-') ? -1 : 1;
        int tzh = 0, tzm = 0;
        if (sscanf(p + 1, "%2d%2d", &tzh, &tzm) == 2) {
            tz_sec = sign * (tzh * 3600 + tzm * 60);
            if (tz_out) *tz_out = tz_sec;
        }
    }

    int64_t days = days_from_civil(y, (unsigned)mo, (unsigned)d);
    int64_t local_sec = days * 86400 + hh * 3600 + mm * 60 + ss;
    *utc_out = local_sec - (int64_t)tz_sec;
    return true;
}

// ---------------------------------------------------------------------------
// Clean ASCII & XML entity unescaping
// ---------------------------------------------------------------------------

static void copy_clean_xml(const char *src, int src_len, char *dst, int dst_size) {
    int o = 0;
    for (int i = 0; i < src_len && o < dst_size - 1; ) {
        if (src[i] == '&') {
            if (i + 5 <= src_len && strncmp(src + i, "&amp;", 5) == 0)       { dst[o++] = '&'; i += 5; continue; }
            if (i + 4 <= src_len && strncmp(src + i, "&lt;", 4) == 0)        { dst[o++] = '<'; i += 4; continue; }
            if (i + 4 <= src_len && strncmp(src + i, "&gt;", 4) == 0)        { dst[o++] = '>'; i += 4; continue; }
            if (i + 6 <= src_len && strncmp(src + i, "&quot;", 6) == 0)      { dst[o++] = '"'; i += 6; continue; }
            if (i + 6 <= src_len && strncmp(src + i, "&apos;", 6) == 0)      { dst[o++] = '\''; i += 6; continue; }
            if (i + 5 <= src_len && strncmp(src + i, "&#39;", 5) == 0)       { dst[o++] = '\''; i += 5; continue; }
            if (i + 6 <= src_len && strncmp(src + i, "&#x27;", 6) == 0)      { dst[o++] = '\''; i += 6; continue; }
            // Skip unknown numeric entity cleanly
            const char *semi = memchr(src + i, ';', (size_t)(src_len - i > 10 ? 10 : src_len - i));
            if (semi) { dst[o++] = ' '; i = (int)(semi - src) + 1; continue; }
        }
        unsigned char c = (unsigned char)src[i++];
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c >= 32 && c <= 126) {
            if (c == ' ' && o > 0 && dst[o - 1] == ' ') continue;
            dst[o++] = (char)c;
        } else if (c == 0xE2 && i + 1 < src_len && (unsigned char)src[i] == 0x80) {
            // Common UTF-8 smart quotes/dashes
            unsigned char b2 = (unsigned char)src[i + 1];
            i += 2;
            if (b2 == 0x98 || b2 == 0x99) dst[o++] = '\'';
            else if (b2 == 0x9C || b2 == 0x9D) dst[o++] = '"';
            else if (b2 == 0x93 || b2 == 0x94) dst[o++] = '-';
        }
    }
    while (o > 0 && dst[o - 1] == ' ') o--;
    dst[o] = '\0';
}

// ---------------------------------------------------------------------------
// Minimal Tunarr /api/channels JSON Parser
// ---------------------------------------------------------------------------

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *parse_json_string(const char *p, char *out, int out_size) {
    if (*p != '"') return p;
    p++;
    int o = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p++;
            if (c == 'n' || c == 'r' || c == 't') c = ' ';
            else if (c == 'u' && p[0] && p[1] && p[2] && p[3]) { p += 4; c = ' '; }
            if (out && o < out_size - 1 && (unsigned char)c >= 32 && (unsigned char)c <= 126) {
                out[o++] = c;
            }
        } else {
            unsigned char c = (unsigned char)*p++;
            if (out && o < out_size - 1 && c >= 32 && c <= 126) {
                out[o++] = (char)c;
            }
        }
    }
    if (out) out[o] = '\0';
    if (*p == '"') p++;
    return p;
}

static const char *skip_json_value(const char *p) {
    p = skip_ws(p);
    if (*p == '"') return parse_json_string(p, NULL, 0);
    if (*p == '{' || *p == '[') {
        char open = *p, close = (open == '{') ? '}' : ']';
        int depth = 1;
        p++;
        while (*p && depth > 0) {
            if (*p == '"') { p = parse_json_string(p, NULL, 0); continue; }
            if (*p == open) depth++;
            else if (*p == close) depth--;
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\r' && *p != '\n') p++;
    return p;
}

static int cmp_channel_num(const void *a, const void *b) {
    const ChannelInfo *ca = (const ChannelInfo *)a;
    const ChannelInfo *cb = (const ChannelInfo *)b;
    if (ca->number != cb->number) return ca->number - cb->number;
    return strcmp(ca->name, cb->name);
}

static int cmp_prog_start(const void *a, const void *b) {
    const ProgramInfo *pa = (const ProgramInfo *)a;
    const ProgramInfo *pb = (const ProgramInfo *)b;
    if (pa->start < pb->start) return -1;
    if (pa->start > pb->start) return 1;
    return 0;
}

static bool fetch_channels_json(const AppConfig *cfg, GuideData *fresh, char *err_out, int err_size) {
    char ip_str[32];
    config_format_ip(cfg, ip_str, sizeof(ip_str));

    int sock = net_connect_tcp(cfg, 4000);
    if (sock < 0) {
        snprintf(err_out, err_size, "Cannot connect to Tunarr %s:%u", ip_str, (unsigned)cfg->port);
        return false;
    }

    char req[256];
    int req_len = snprintf(
        req, sizeof(req),
        "GET /api/channels HTTP/1.0\r\nHost: %s:%u\r\nUser-Agent: WiiTunarrDirect/1.0\r\nConnection: close\r\n\r\n",
        ip_str, (unsigned)cfg->port
    );

    if (net_send(sock, req, req_len, 0) < 0) {
        net_close(sock);
        snprintf(err_out, err_size, "HTTP send failed");
        return false;
    }

    const int MAX_JSON = 512 * 1024;
    char *buf = (char *)malloc(MAX_JSON + 1);
    if (!buf) {
        net_close(sock);
        snprintf(err_out, err_size, "Out of memory");
        return false;
    }

    int total = 0;
    while (total < MAX_JSON) {
        int r = recv_with_timeout(sock, buf + total, MAX_JSON - total, 5000);
        if (r <= 0) break;
        total += r;
    }
    net_close(sock);
    buf[total] = '\0';

    char *body = strstr(buf, "\r\n\r\n");
    if (!body) {
        free(buf);
        snprintf(err_out, err_size, "Invalid HTTP response from Tunarr");
        return false;
    }

    int64_t hdr_time = parse_http_date(buf);
    if (hdr_time > 0) {
        fresh->base_server_time = hdr_time;
        fresh->sync_tick = gettime();
    } else {
        fresh->base_server_time = (int64_t)time(NULL);
        fresh->sync_tick = gettime();
    }

    if (strncmp(buf, "HTTP/1.", 7) == 0 && atoi(buf + 9) != 200) {
        snprintf(err_out, err_size, "Tunarr /api/channels HTTP %d", atoi(buf + 9));
        free(buf);
        return false;
    }

    const char *p = skip_ws(body + 4);
    if (*p != '[') {
        // Find '[' if wrapped in an object
        p = strchr(p, '[');
        if (!p) {
            free(buf);
            snprintf(err_out, err_size, "Unexpected /api/channels JSON");
            return false;
        }
    }
    p++;

    while (*p && fresh->channel_count < MAX_CHANNELS) {
        p = skip_ws(p);
        if (*p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') break;
        p++;

        ChannelInfo ch;
        memset(&ch, 0, sizeof(ch));
        snprintf(ch.group, sizeof(ch.group), "TV");

        while (*p) {
            p = skip_ws(p);
            if (*p == '}') { p++; break; }
            if (*p == ',') { p++; continue; }
            if (*p != '"') { p++; continue; }

            char key[48];
            p = parse_json_string(p, key, sizeof(key));
            p = skip_ws(p);
            if (*p == ':') p++;
            p = skip_ws(p);

            if (strcmp(key, "id") == 0 && *p == '"') {
                p = parse_json_string(p, ch.id, sizeof(ch.id));
            } else if (strcmp(key, "name") == 0 && *p == '"') {
                p = parse_json_string(p, ch.name, sizeof(ch.name));
            } else if (strcmp(key, "groupTitle") == 0 && *p == '"') {
                p = parse_json_string(p, ch.group, sizeof(ch.group));
            } else if (strcmp(key, "number") == 0 && (*p == '-' || isdigit((unsigned char)*p))) {
                ch.number = atoi(p);
                p = skip_json_value(p);
            } else {
                p = skip_json_value(p);
            }
        }

        if (ch.id[0] != '\0') {
            if (!ch.name[0]) snprintf(ch.name, sizeof(ch.name), "CH %d", ch.number);
            fresh->channels[fresh->channel_count++] = ch;
        }
    }

    free(buf);

    if (fresh->channel_count == 0) {
        snprintf(err_out, err_size, "Tunarr returned 0 channels");
        return false;
    }

    qsort(fresh->channels, (size_t)fresh->channel_count, sizeof(ChannelInfo), cmp_channel_num);
    return true;
}

// ---------------------------------------------------------------------------
// Streaming XMLTV Parser (low RAM, works even with multi-MB Tunarr guides!)
// ---------------------------------------------------------------------------

typedef struct {
    ProgramInfo progs[MAX_CHANNELS][MAX_PROGS_PER_CH];
    int counts[MAX_CHANNELS];
} TempProgTable;

static int match_xmltv_channel(const GuideData *g, const char *xch) {
    for (int i = 0; i < g->channel_count; i++) {
        if (strcmp(g->channels[i].id, xch) == 0) return i;
        char alt1[32], alt2[32], alt3[32];
        snprintf(alt1, sizeof(alt1), "%d", g->channels[i].number);
        snprintf(alt2, sizeof(alt2), "%d.tunarr", g->channels[i].number);
        snprintf(alt3, sizeof(alt3), "C%d.tunarr", g->channels[i].number);
        if (strcmp(xch, alt1) == 0 || strcmp(xch, alt2) == 0 || strcmp(xch, alt3) == 0) return i;
    }
    return -1;
}

static bool extract_attr(const char *tag, int tag_len, const char *attr, char *out, int out_size) {
    char needle[40];
    int nlen = snprintf(needle, sizeof(needle), "%s=\"", attr);
    for (int i = 0; i <= tag_len - nlen; i++) {
        if (memcmp(tag + i, needle, (size_t)nlen) == 0) {
            const char *v = tag + i + nlen;
            const char *end = memchr(v, '"', (size_t)(tag_len - (i + nlen)));
            if (!end) return false;
            int vlen = (int)(end - v);
            if (vlen >= out_size) vlen = out_size - 1;
            memcpy(out, v, (size_t)vlen);
            out[vlen] = '\0';
            return true;
        }
    }
    return false;
}

static void extract_tag_text(const char *block, const char *tag_name, char *out, int out_size) {
    out[0] = '\0';
    char open_pat[32], close_pat[32];
    snprintf(open_pat, sizeof(open_pat), "<%s", tag_name);
    snprintf(close_pat, sizeof(close_pat), "</%s>", tag_name);

    const char *s = strstr(block, open_pat);
    if (!s) return;
    s = strchr(s, '>');
    if (!s) return;
    s++;
    const char *e = strstr(s, close_pat);
    if (!e || e <= s) return;

    copy_clean_xml(s, (int)(e - s), out, out_size);
}

static void fetch_xmltv_streaming(const AppConfig *cfg, GuideData *fresh, GuideProgressCb progress_cb) {
    TempProgTable *tbl = (TempProgTable *)calloc(1, sizeof(TempProgTable));
    if (!tbl) return;

    char ip_str[32];
    config_format_ip(cfg, ip_str, sizeof(ip_str));

    if (progress_cb) progress_cb("LOADING XMLTV GUIDE...");

    int sock = net_connect_tcp(cfg, 4000);
    if (sock < 0) {
        free(tbl);
        return;
    }

    char req[256];
    int req_len = snprintf(
        req, sizeof(req),
        "GET /api/xmltv.xml HTTP/1.0\r\nHost: %s:%u\r\nUser-Agent: WiiTunarrDirect/1.0\r\nConnection: close\r\n\r\n",
        ip_str, (unsigned)cfg->port
    );

    if (net_send(sock, req, req_len, 0) < 0) {
        net_close(sock);
        free(tbl);
        return;
    }

    int64_t now_utc = fresh->base_server_time;
    int64_t win_start = now_utc - 1800;       // 30 min ago
    int64_t win_end   = now_utc + 4 * 3600;   // 4 hours ahead
    bool got_tz = false;

    const int BUF_CAP = 32768;
    char *buf = (char *)malloc(BUF_CAP + 1);
    if (!buf) {
        net_close(sock);
        free(tbl);
        return;
    }

    int len = 0;
    u32 total_rx = 0;
    u32 next_ui_rx = 65536;
    u64 start_tick = gettime();
    bool headers_skipped = false;
    bool eof = false;

    while (!eof) {
        if (len < BUF_CAP) {
            int r = recv_with_timeout(sock, buf + len, BUF_CAP - len, 3500);
            if (r > 0) {
                len += r;
                total_rx += (u32)r;
                buf[len] = '\0';
            } else {
                eof = true;
            }
        }

        if (progress_cb && total_rx >= next_ui_rx) {
            char pmsg[64];
            snprintf(pmsg, sizeof(pmsg), "LOADING GUIDE (%u KB)...", (unsigned)(total_rx / 1024));
            progress_cb(pmsg);
            next_ui_rx = total_rx + 65536;
        }

        // Safety cap: don't spend more than 12s or 6 MB scanning huge multi-week XMLTV
        if (total_rx > (6 * 1024 * 1024) || ticks_to_secs(gettime() - start_tick) > 12) {
            eof = true;
        }

        if (!headers_skipped) {
            char *hdr_end = strstr(buf, "\r\n\r\n");
            if (!hdr_end) {
                if (len >= 4096 || eof) break;
                continue;
            }
            int64_t dt = parse_http_date(buf);
            if (dt > 0) {
                fresh->base_server_time = dt;
                fresh->sync_tick = gettime();
                now_utc = dt;
                win_start = now_utc - 1800;
                win_end   = now_utc + 4 * 3600;
            }
            int shift = (int)((hdr_end + 4) - buf);
            len -= shift;
            memmove(buf, hdr_end + 4, (size_t)len);
            buf[len] = '\0';
            headers_skipped = true;
        }

        // Parse every complete <programme ...>...</programme> in buffer
        char *cursor = buf;
        while (1) {
            char *p_open = strstr(cursor, "<programme ");
            if (!p_open) {
                // Keep only tail up to 11 bytes in case "<programme " straddles a chunk
                int rem = (int)((buf + len) - cursor);
                int keep = (rem > 11) ? 11 : rem;
                if (keep > 0) memmove(buf, buf + len - keep, (size_t)keep);
                len = keep;
                buf[len] = '\0';
                break;
            }
            char *p_close = strstr(p_open, "</programme>");
            if (!p_close) {
                int rem = (int)((buf + len) - p_open);
                if (rem >= BUF_CAP - 64) {
                    len = 0;
                    buf[0] = '\0';
                } else {
                    memmove(buf, p_open, (size_t)rem);
                    len = rem;
                    buf[len] = '\0';
                }
                break;
            }

            char *tag_end = strchr(p_open, '>');
            if (tag_end && tag_end < p_close) {
                char ch_attr[64] = {0}, start_attr[32] = {0}, stop_attr[32] = {0};
                int tag_len = (int)(tag_end - p_open);
                if (extract_attr(p_open, tag_len, "channel", ch_attr, sizeof(ch_attr)) &&
                    extract_attr(p_open, tag_len, "start",   start_attr, sizeof(start_attr)) &&
                    extract_attr(p_open, tag_len, "stop",    stop_attr,  sizeof(stop_attr))) {

                    int64_t ts0 = 0, ts1 = 0;
                    int32_t tz = 0;
                    if (parse_xmltv_ts(start_attr, &ts0, &tz) && parse_xmltv_ts(stop_attr, &ts1, NULL)) {
                        if (!got_tz) {
                            fresh->tz_offset = tz;
                            got_tz = true;
                        }
                        if (ts1 > win_start && ts0 < win_end) {
                            int ch_idx = match_xmltv_channel(fresh, ch_attr);
                            if (ch_idx >= 0 && tbl->counts[ch_idx] < MAX_PROGS_PER_CH) {
                                char saved = *p_close;
                                *p_close = '\0';
                                ProgramInfo *pi = &tbl->progs[ch_idx][tbl->counts[ch_idx]++];
                                memset(pi, 0, sizeof(*pi));
                                pi->start = ts0;
                                pi->stop = ts1;
                                extract_tag_text(tag_end + 1, "title", pi->title, sizeof(pi->title));
                                extract_tag_text(tag_end + 1, "sub-title", pi->subtitle, sizeof(pi->subtitle));
                                extract_tag_text(tag_end + 1, "desc", pi->desc, sizeof(pi->desc));
                                if (!pi->title[0]) snprintf(pi->title, sizeof(pi->title), "%s", fresh->channels[ch_idx].name);
                                *p_close = saved;
                            }
                        }
                    }
                }
            }
            cursor = p_close + 12; // strlen("</programme>")
        }
    }

    free(buf);
    net_close(sock);

    // Sort & pack programs into fresh->programs
    for (int i = 0; i < fresh->channel_count; i++) {
        ChannelInfo *ch = &fresh->channels[i];
        ch->prog_start = fresh->program_count;
        ch->prog_count = 0;
        int cnt = tbl->counts[i];
        if (cnt > 1) {
            qsort(tbl->progs[i], (size_t)cnt, sizeof(ProgramInfo), cmp_prog_start);
        }
        if (cnt == 0 && fresh->program_count < MAX_PROGRAMS) {
            ProgramInfo *p = &fresh->programs[fresh->program_count++];
            memset(p, 0, sizeof(*p));
            p->start = now_utc - (now_utc % 1800);
            p->stop  = p->start + 3600;
            snprintf(p->title, sizeof(p->title), "%s", ch->name);
            snprintf(p->subtitle, sizeof(p->subtitle), "Live Broadcast");
            snprintf(p->desc, sizeof(p->desc), "Direct Tunarr live channel.");
            ch->prog_count = 1;
        } else {
            for (int j = 0; j < cnt && fresh->program_count < MAX_PROGRAMS; j++) {
                fresh->programs[fresh->program_count++] = tbl->progs[i][j];
                ch->prog_count++;
            }
        }
    }

    free(tbl);
}

bool guide_fetch_direct(const AppConfig *cfg, GuideData *guide, GuideProgressCb progress_cb) {
    GuideData *fresh = (GuideData *)calloc(1, sizeof(GuideData));
    if (!fresh) {
        snprintf(guide->error_msg, sizeof(guide->error_msg), "Out of memory");
        return false;
    }

    if (progress_cb) progress_cb("FETCHING CHANNELS FROM TUNARR...");
    if (!fetch_channels_json(cfg, fresh, guide->error_msg, sizeof(guide->error_msg))) {
        free(fresh);
        return false;
    }

    fetch_xmltv_streaming(cfg, fresh, progress_cb);

    fresh->loaded = true;
    fresh->error_msg[0] = '\0';
    memcpy(guide, fresh, sizeof(GuideData));
    free(fresh);
    return true;
}

// ---------------------------------------------------------------------------
// Clock & Program Lookup Helpers
// ---------------------------------------------------------------------------

int64_t guide_current_unix_time(const GuideData *guide) {
    if (!guide->loaded || guide->base_server_time <= 0) {
        return (int64_t)time(NULL);
    }
    u64 now_tick = gettime();
    u64 elapsed_sec = ticks_to_secs(now_tick - guide->sync_tick);
    return guide->base_server_time + (int64_t)elapsed_sec;
}

int64_t guide_current_local_time(const GuideData *guide) {
    return guide_current_unix_time(guide) + (int64_t)guide->tz_offset;
}

void guide_format_time_12h(int64_t local_unix, char *out, int out_size) {
    int64_t sec_of_day = local_unix % 86400;
    if (sec_of_day < 0) sec_of_day += 86400;
    int hour24 = (int)(sec_of_day / 3600);
    int minute = (int)((sec_of_day % 3600) / 60);
    const char *ampm = (hour24 >= 12) ? "PM" : "AM";
    int hour12 = hour24 % 12;
    if (hour12 == 0) hour12 = 12;
    snprintf(out, out_size, "%d:%02d %s", hour12, minute, ampm);
}

void guide_format_date(int64_t local_unix, char *out, int out_size) {
    int64_t z = local_unix / 86400;
    if (local_unix < 0 && (local_unix % 86400) != 0) z--;
    int wday = (int)((z + 4) % 7);
    if (wday < 0) wday += 7;

    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp < 10 ? mp + 3 : mp - 9;

    static const char *DAYS[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    static const char *MONS[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                   "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    snprintf(out, out_size, "%s %s %u", DAYS[wday], MONS[(m - 1) % 12], d);
}

const ProgramInfo *guide_find_program_at(const GuideData *guide, int ch_idx, int64_t unix_time, int *prog_idx_out) {
    if (ch_idx < 0 || ch_idx >= guide->channel_count) return NULL;
    const ChannelInfo *ch = &guide->channels[ch_idx];
    for (int i = 0; i < ch->prog_count; i++) {
        const ProgramInfo *p = &guide->programs[ch->prog_start + i];
        if (unix_time >= p->start && unix_time < p->stop) {
            if (prog_idx_out) *prog_idx_out = i;
            return p;
        }
    }
    if (ch->prog_count > 0) {
        if (prog_idx_out) *prog_idx_out = 0;
        return &guide->programs[ch->prog_start];
    }
    return NULL;
}

const ProgramInfo *guide_find_next_program(const GuideData *guide, int ch_idx, int64_t unix_time) {
    if (ch_idx < 0 || ch_idx >= guide->channel_count) return NULL;
    const ChannelInfo *ch = &guide->channels[ch_idx];
    for (int i = 0; i < ch->prog_count; i++) {
        const ProgramInfo *p = &guide->programs[ch->prog_start + i];
        if (p->start > unix_time) return p;
    }
    return NULL;
}

int guide_find_channel_by_id(const GuideData *guide, const char *id) {
    if (!id || id[0] == '\0') return -1;
    for (int i = 0; i < guide->channel_count; i++) {
        if (strcmp(guide->channels[i].id, id) == 0) return i;
    }
    return -1;
}
