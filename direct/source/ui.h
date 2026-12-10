#ifndef WIITUNARR_DIRECT_UI_H
#define WIITUNARR_DIRECT_UI_H

#include "app_config.h"
#include "guide.h"
#include <stdbool.h>

typedef enum {
    VIEW_GUIDE = 0,
    VIEW_FULLSCREEN,
    VIEW_SETTINGS
} ViewMode;

typedef struct {
    AppConfig cfg;
    GuideData guide;
    ViewMode view;
    ViewMode prev_view;

    char wii_ip[32];
    bool net_ok;
    char net_err[96];

    int sel_ch;
    int scroll_ch;
    int tuned_ch;
    int64_t grid_start_time;
    int64_t sel_time;

    int osd_frames;

    int set_row;
    int set_octet;
    AppConfig edit_cfg;
    char toast_msg[136];
    int toast_frames;

    u32 frame_num;
    bool exit_requested;
} AppState;

void ui_init(AppState *app);
void ui_update_input(AppState *app);
void ui_render(AppState *app);

#endif
