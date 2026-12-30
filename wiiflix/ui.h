#ifndef WIITUNARR_UI_H
#define WIITUNARR_UI_H

#include "config.h"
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

    // Guide navigation
    int sel_ch;
    int scroll_ch;
    int tuned_ch;
    int64_t grid_start_time; // Unix UTC aligned to 30-min block
    int64_t sel_time;        // Highlighted time cursor

    // Fullscreen OSD timer
    int osd_frames;

    // Settings editor state
    int set_row;
    int set_octet;
    AppConfig edit_cfg;
    char toast_msg[136];
    int toast_frames;

    u32 frame_num;
    bool exit_requested;
} AppState;

void ui_finish_refresh(void);
void ui_init(AppState *app);
void ui_update_input(AppState *app);
void ui_render(AppState *app);

#endif
