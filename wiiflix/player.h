#ifndef WIITUNARR_PLAYER_H
#define WIITUNARR_PLAYER_H

#include "config.h"
#include <gccore.h>
#include <stdbool.h>

typedef enum {
    PLAYER_IDLE = 0,
    PLAYER_CONNECTING,
    PLAYER_BUFFERING,
    PLAYER_PLAYING,
    PLAYER_RETRYING,
    PLAYER_FINISHED,
    PLAYER_ERROR
} PlayerState;

typedef struct {
    PlayerState state;
    bool has_video;
    bool muted;
    int buffer_pct;
    int video_w;
    int video_h;
    u32 frames_decoded;
    char channel_id[64];
    char status_text[96];
    char next_item[96];
} PlayerStatus;

void player_init(void);
void player_shutdown(void);

// Tune to a channel on the companion bridge (non-blocking; spawns/replaces stream threads)
void player_tune(const AppConfig *cfg, const char *channel_id, int channel_num);
void player_stop(void);

void player_set_muted(bool muted);
bool player_is_muted(void);
void player_set_av_sync_ms(int ms);
int  player_get_av_sync_ms(void);

void player_get_status(PlayerStatus *out);

// Draw latest decoded frame to GX quad; returns true if a video frame was drawn
bool player_draw_video(f32 x, f32 y, f32 w, f32 h);

#endif
