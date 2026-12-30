#include "guide.h"
#include <network.h>
#include <poll.h>
#include <fcntl.h>
#include <errno.h>
#include <ogc/lwp_watchdog.h>
#include <errno.h>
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
        // Fallback: direct net_init() + net_gethostip()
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

static bool discover(u8 out_ip[4], u16 *out_port, int timeout_ms, bool library) {
    s32 sock = net_socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) return false;

    u32 one = 1;
    net_setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));

    struct sockaddr_in bind_sa;
    memset(&bind_sa, 0, sizeof(bind_sa));
    bind_sa.sin_family = AF_INET;
    bind_sa.sin_port = htons(0);
    bind_sa.sin_addr.s_addr = htonl(INADDR_ANY);
    net_bind(sock, (struct sockaddr *)&bind_sa, sizeof(bind_sa));

    // Build broadcast targets: global broadcast, directed /24 subnet broadcast, and loopback (Dolphin)
    u32 targets[3];
    int ntargets = 0;
    targets[ntargets++] = htonl(0xFFFFFFFFu);

    u32 my_ip = net_gethostip();
    if (my_ip != 0) {
        u32 host_be = ntohl(my_ip);
        u32 sub_bcast = (host_be & 0xFFFFFF00u) | 0x000000FFu;
        targets[ntargets++] = htonl(sub_bcast);
    }
    targets[ntargets++] = htonl(0x7F000001u); // 127.0.0.1 for Dolphin

    const char *ping = library?"WIISHELF_DISCOVER":"WIITUNARR_DISCOVER";
    u16 probe_port = (*out_port > 0) ? *out_port : 8099;
    int max_ms = (timeout_ms > 0) ? timeout_ms : 2000;
    int elapsed = 0;
    bool found = false;

    for (int attempt = 0; attempt < 2 && !found && elapsed < max_ms; attempt++) {
        for (int t = 0; t < ntargets; t++) {
            struct sockaddr_in dst;
            memset(&dst, 0, sizeof(dst));
            dst.sin_family = AF_INET;
            dst.sin_port = htons(probe_port);
            dst.sin_addr.s_addr = targets[t];
            net_sendto(sock, ping, (s32)strlen(ping), 0, (struct sockaddr *)&dst, sizeof(dst));
        }

        int wait_slice = (max_ms / 2);
        int slice_spent = 0;
        while (slice_spent < wait_slice) {
            struct pollsd pfd;
            pfd.socket = sock;
            pfd.events = POLLIN;
            pfd.revents = 0;
            s32 pr = net_poll(&pfd, 1, 200);
            slice_spent += 200;
            elapsed += 200;
            if (pr <= 0) continue;

            char resp[128];
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            memset(&from, 0, sizeof(from));
            s32 r = net_recvfrom(sock, resp, (s32)sizeof(resp) - 1, 0,
                                 (struct sockaddr *)&from, &from_len);
            if (r > 0) {
                resp[r] = '\0';
                if (strncmp(resp, library?"WIISHELF_SERVER1":"WIITUNARR_BRIDGE", 16) == 0) {
                    u32 addr_h = ntohl(from.sin_addr.s_addr);
                    out_ip[0] = (u8)((addr_h >> 24) & 0xFF);
                    out_ip[1] = (u8)((addr_h >> 16) & 0xFF);
                    out_ip[2] = (u8)((addr_h >> 8)  & 0xFF);
                    out_ip[3] = (u8)(addr_h & 0xFF);
                    char *tab = strchr(resp, '\t');
                    if (tab) {
                        int p = atoi(tab + 1);
                        if (p > 0 && p <= 65535) *out_port = (u16)p;
                    }
                    found = true;
                    break;
                }
            }
        }
    }

    net_close(sock);
    return found;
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
    if (pr <= 0) return pr; // 0 = timeout, <0 = error
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        // Still try reading remaining buffered bytes
        s32 r = net_recv(sock, buf, max_len, 0);
        return (r > 0) ? (int)r : 0;
    }
    return (int)net_recv(sock, buf, max_len, 0);
}

static int split_tsv_fields(char *line, char **fields, int max_fields) {
    int count = 0;
    char *p = line;
    while (count < max_fields) {
        fields[count++] = p;
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = '\0';
        p = tab + 1;
    }
    return count;
}

bool guide_fetch(const AppConfig *cfg, GuideData *guide, bool force_refresh) {
    char ip_str[32];
    config_format_ip(cfg, ip_str, sizeof(ip_str));

    int sock = net_connect_tcp(cfg, 4000);
    if (sock < 0) {
        snprintf(guide->error_msg, sizeof(guide->error_msg),
                 "Cannot connect to %s:%u", ip_str, (unsigned)cfg->port);
        return false;
    }

    char req[256];
    int req_len = snprintf(
        req, sizeof(req),
        "GET /api/guide.tsv%s HTTP/1.0\r\nHost: %s:%u\r\nUser-Agent: WiiTunarr/1.0\r\nConnection: close\r\n\r\n",
        force_refresh ? "?refresh=1" : "",
        ip_str, (unsigned)cfg->port
    );

    if (net_send(sock, req, req_len, 0) < 0) {
        net_close(sock);
        snprintf(guide->error_msg, sizeof(guide->error_msg), "HTTP send failed");
        return false;
    }

    // Read full guide response (capped at 192 KB)
    const int MAX_RESP = 196608;
    char *buf = (char *)malloc(MAX_RESP + 1);
    if (!buf) {
        net_close(sock);
        snprintf(guide->error_msg, sizeof(guide->error_msg), "Out of memory");
        return false;
    }

    int total = 0;
    const u64 receive_start = gettime();
    while (total < MAX_RESP && ticks_to_secs(gettime()-receive_start) < 12) {
        int r = recv_with_timeout(sock, buf + total, MAX_RESP - total, 5000);
        if (r <= 0) break;
        total += r;
    }
    net_close(sock);
    buf[total] = '\0';

    if (total == 0) {
        free(buf);
        snprintf(guide->error_msg, sizeof(guide->error_msg), "Empty response from bridge");
        return false;
    }

    char *body = strstr(buf, "\r\n\r\n");
    if (!body) {
        free(buf);
        snprintf(guide->error_msg, sizeof(guide->error_msg), "Invalid HTTP response");
        return false;
    }
    body += 4;
    const char *len_hdr = strstr(buf, "\r\nContent-Length: ");
    if (len_hdr && len_hdr < body && strtoul(len_hdr + 18, NULL, 10) != (size_t)(total - (body - buf))) {
        free(buf);
        snprintf(guide->error_msg, sizeof(guide->error_msg), "Incomplete guide response");
        return false;
    }

    if (strncmp(buf, "HTTP/1.", 7) == 0) {
        int http_code = atoi(buf + 9);
        if (http_code != 200) {
            snprintf(guide->error_msg, sizeof(guide->error_msg), "Bridge HTTP %d: %.64s", http_code, body);
            free(buf);
            return false;
        }
    }

    GuideData *fresh = (GuideData *)calloc(1, sizeof(GuideData));
    if (!fresh) {
        free(buf);
        snprintf(guide->error_msg, sizeof(guide->error_msg), "Out of memory for guide");
        return false;
    }
    fresh->sync_tick = gettime();
    snprintf(fresh->mode, sizeof(fresh->mode), "tunarr");

    char *cursor = body;
    int current_ch_idx = -1, expected = 0;

    while (*cursor) {
        char *eol = strchr(cursor, '\n');
        if (eol) *eol = '\0';
        int len = (int)strlen(cursor);
        if (len > 0 && cursor[len - 1] == '\r') cursor[len - 1] = '\0';

        if (cursor[0] != '\0') {
            char *f[8];
            int nf = split_tsv_fields(cursor, f, 8);
            if (nf >= 5 && strcmp(f[0], "HEADER") == 0) {
                expected = atoi(f[4]);
                fresh->base_server_time = strtoll(f[1], NULL, 10);
                fresh->tz_offset = (int32_t)strtol(f[2], NULL, 10);
                snprintf(fresh->mode, sizeof(fresh->mode), "%s", f[3]);
            } else if (nf >= 5 && strcmp(f[0], "CH") == 0) {
                if (fresh->channel_count < MAX_CHANNELS) {
                    current_ch_idx = fresh->channel_count++;
                    ChannelInfo *ch = &fresh->channels[current_ch_idx];
                    snprintf(ch->id, sizeof(ch->id), "%s", f[1]);
                    ch->number = atoi(f[2]);
                    snprintf(ch->name, sizeof(ch->name), "%s", f[3]);
                    snprintf(ch->group, sizeof(ch->group), "%s", f[4]);
                    ch->prog_start = fresh->program_count;
                    ch->prog_count = 0;
                } else {
                    current_ch_idx = -1;
                }
            } else if (nf >= 7 && strcmp(f[0], "PROG") == 0) {
                if (current_ch_idx >= 0 && fresh->program_count < MAX_PROGRAMS) {
                    ChannelInfo *ch = &fresh->channels[current_ch_idx];
                    if (strcmp(ch->id, f[1]) == 0) {
                        ProgramInfo *p = &fresh->programs[fresh->program_count++];
                        p->start = strtoll(f[2], NULL, 10);
                        p->stop = strtoll(f[3], NULL, 10);
                        snprintf(p->title, sizeof(p->title), "%s", f[4]);
                        snprintf(p->subtitle, sizeof(p->subtitle), "%s", f[5]);
                        snprintf(p->desc, sizeof(p->desc), "%s", f[6]);
                        ch->prog_count++;
                    }
                }
            } else if (nf >= 2 && strcmp(f[0], "ERROR") == 0) {
                snprintf(guide->error_msg, sizeof(guide->error_msg), "%s", f[1]);
                free(fresh);
                free(buf);
                return false;
            }
        }

        if (!eol) break;
        cursor = eol + 1;
    }

    free(buf);

    if (!fresh->program_count || !fresh->channel_count || fresh->base_server_time <= 0 || (expected > 0 && expected <= MAX_CHANNELS && expected != fresh->channel_count)) {
        free(fresh);
        snprintf(guide->error_msg, sizeof(guide->error_msg), "No channels returned by Tunarr");
        return false;
    }

    fresh->loaded = true;
    fresh->error_msg[0] = '\0';
    memcpy(guide, fresh, sizeof(GuideData));
    free(fresh);
    return true;
}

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
    // Civil date from days since 1970-01-01 (Howard Hinnant algorithm)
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
    // An expired or missing slot has no current program.
    if (prog_idx_out) *prog_idx_out = -1;
    return NULL;
}

const ProgramInfo *guide_find_next_program(const GuideData *guide, int ch_idx, int64_t unix_time) {
    if (ch_idx < 0 || ch_idx >= guide->channel_count) return NULL;
    const ChannelInfo *ch = &guide->channels[ch_idx];
    for (int i = 0; i < ch->prog_count; i++) {
        const ProgramInfo *p = &guide->programs[ch->prog_start + i];
        if (p->start > unix_time) {
            return p;
        }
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

// User-requested art lookup only. The server receives a six-character ID.
#include <sys/stat.h>
#include <ctype.h>
static bool art_fetch(const char *id,const char *country,const char *path) {
    struct hostent *host=net_gethostbyname("art.gametdb.com");
    if(!host || host->h_length!=4 || !host->h_addr_list[0])return false;
    AppConfig server={.port=80};
    memcpy(server.ip,host->h_addr_list[0],4);
    int sock=net_connect_tcp(&server,2500);
    if(sock<0)return false;
    char get[192];
    int size=snprintf(get,sizeof get,"GET /wii/cover/%s/%.6s.png HTTP/1.0\r\nHost: art.gametdb.com\r\nConnection: close\r\n\r\n",country,id);
    if(net_send(sock,get,size,0)!=size){net_close(sock);return false;}
    enum {LIMIT=350000};
    char *buf=malloc(LIMIT+1);
    if(!buf){net_close(sock);return false;}
    int total=0;
    u64 since=gettime();
    while(total<LIMIT && ticks_to_millisecs(gettime()-since)<6000) {
        int n=recv_with_timeout(sock,buf+total,LIMIT-total,2000);
        if(n<=0)break;
        total+=n;
    }
    net_close(sock);
    buf[total]=0;
    char *png=strstr(buf,"\r\n\r\n");
    bool ok=false;
    if(png && total>=12 && !memcmp(buf+9,"200",3)){
        png+=4;
        size_t bytes=buf+total-png;
        if(bytes>=45 && !memcmp(png,"\211PNG\r\n\032\n",8) &&
           !memcmp(png+bytes-8,"IEND\256B\140\202",8) &&
           !memcmp(png+16,"\0\0\0\240\0\0\0\340",8)){
            char tmp[112];snprintf(tmp,sizeof tmp,"%s.part",path);
            FILE *f=fopen(tmp,"wb");
            if(f){
                bool written=fwrite(png,1,bytes,f)==bytes;
                if(fclose(f)==0 && written)ok=rename(tmp,path)==0;
                if(!ok)remove(tmp);
            }
        }
    }
    free(buf);return ok;
}
const char *fetch_case(const char *id) {
    if(!s_net_ready)return "Network unavailable";
    if(strlen(id)!=6)return "Invalid game ID";
    for(int i=0;i<6;i++)if(!isalnum((unsigned char)id[i]))return "Unsupported game ID";
    char target[96];
    const char *root=access("sd:/",F_OK)==0?"sd":"usb";
    snprintf(target,sizeof target,"%s:/apps",root);mkdir(target,0777);
    snprintf(target,sizeof target,"%s:/apps/wiitunarr",root);mkdir(target,0777);
    snprintf(target,sizeof target,"%s:/apps/wiitunarr/covers",root);mkdir(target,0777);
    snprintf(target,sizeof target,"%s:/apps/wiitunarr/covers/%.6s.png",root,id);
    if(!access(target,F_OK))return "Cover already on file";
    const char *region=id[3]=='J'?"JA":id[3]=='E'?"US":"EN";
    return art_fetch(id,region,target)?"Cover saved":"Cover unavailable. Check network or storage";
}

bool net_discover_bridge(u8 ip[4],u16 *port,int ms){return discover(ip,port,ms,false);}

int shelf_get(AppConfig *c,const char *path,char *out,int size,char *ip){


 out[0]=0;
 if(!net_ensure_initialized(ip,32,NULL,0))return -1;
 int s=net_connect_tcp(c,4500);
 if(s<0)return -2;
 int n=snprintf(out,size,"GET /wfx/%s HTTP/1.0\r\nHost: wiiflix\r\nConnection: close\r\n\r\n",path);
 if(net_send(s,out,n,0)!=n){net_close(s);return -3;}
 int len=0;
 while(len<size-1){
  int chunk=size-1-len;
  if(chunk>4096)chunk=4096;
  int r=recv_with_timeout(s,out+len,chunk,len?5000:14000);
  if(r<=0)break;
  len+=r;
 }
 net_close(s);
 out[len]=0;
 return len?len:-4;
}
