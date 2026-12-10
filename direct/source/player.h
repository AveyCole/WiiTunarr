#ifndef WIITUNARR_DIRECT_PLAYER_H
#define WIITUNARR_DIRECT_PLAYER_H

#include "app_config.h"
#include <gccore.h>
#include <stdbool.h>

typedef enum {
    PLAYER_IDLE = 0,
    PLAYER_CONNECTING,
    PLAYER_BUFFERING,
    PLAYER_PLAYING,
    PLAYER_RETRYING,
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
    char audio_note[64];
} PlayerStatus;

void player_init(void);
void player_shutdown(void);

void player_tune(const AppConfig *cfg, const char *channel_id, int channel_num);
void player_stop(void);

void player_set_muted(bool muted);
bool player_is_muted(void);

void player_get_status(PlayerStatus *out);

// Draw latest decoded frame with 4:3 CRT aspect handling (FIT / CROP / STRETCH)
bool player_draw_video(f32 x, f32 y, f32 w, f32 h, AspectMode aspect);

#endif
