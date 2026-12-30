#ifndef WIITUNARR_GUIDE_H
#define WIITUNARR_GUIDE_H

#include "config.h"
#include <gccore.h>
#include <stdbool.h>
#include <stdint.h>

#define MAX_CHANNELS 64
#define MAX_PROGRAMS 512

typedef struct {
    int64_t start;
    int64_t stop;
    char title[56];
    char subtitle[48];
    char desc[148];
} ProgramInfo;

typedef struct {
    char id[64];
    int number;
    char name[32];
    char group[24];
    int prog_start;
    int prog_count;
} ChannelInfo;

typedef struct {
    bool loaded;
    char mode[16];           // "tunarr" or "demo"
    char error_msg[128];
    int64_t base_server_time;
    int32_t tz_offset;
    u64 sync_tick;

    int channel_count;
    ChannelInfo channels[MAX_CHANNELS];

    int program_count;
    ProgramInfo programs[MAX_PROGRAMS];
} GuideData;

bool net_ensure_initialized(char *ip_out, int ip_out_size, char *err_out, int err_out_size);
bool net_discover_bridge(u8 out_ip[4], u16 *out_port, int timeout_ms);
int net_connect_tcp(const AppConfig *cfg, int timeout_ms);
bool guide_fetch(const AppConfig *cfg, GuideData *guide, bool force_refresh);

int64_t guide_current_unix_time(const GuideData *guide);
int64_t guide_current_local_time(const GuideData *guide);
void guide_format_time_12h(int64_t local_unix, char *out, int out_size);
void guide_format_date(int64_t local_unix, char *out, int out_size);

const ProgramInfo *guide_find_program_at(const GuideData *guide, int ch_idx, int64_t unix_time, int *prog_idx_out);
const ProgramInfo *guide_find_next_program(const GuideData *guide, int ch_idx, int64_t unix_time);
int guide_find_channel_by_id(const GuideData *guide, const char *id);

#endif
