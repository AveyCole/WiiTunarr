#include "ui.h"
#include "gfx.h"
#include "player.h"

#include <wiiuse/wpad.h>
#include <ogc/pad.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COL_BG_TOP      RGBA( 10,  28,  72, 255)
#define COL_BG_BOT      RGBA(  4,  11,  30, 255)
#define COL_HDR_TOP     RGBA( 18,  48, 114, 255)
#define COL_HDR_BOT     RGBA(  9,  24,  64, 255)
#define COL_PANEL_BG    RGBA( 11,  30,  76, 240)
#define COL_PANEL_BDR   RGBA( 66, 118, 214, 255)
#define COL_GOLD        RGBA(246, 192,  48, 255)
#define COL_CYAN        RGBA(120, 218, 255, 255)
#define COL_WHITE       RGBA(248, 250, 255, 255)
#define COL_SOFT        RGBA(198, 216, 244, 255)
#define COL_MUTED_TXT   RGBA(136, 162, 202, 255)
#define COL_CELL_EVEN   RGBA( 14,  38,  92, 255)
#define COL_CELL_ODD    RGBA( 11,  31,  78, 255)
#define COL_CELL_SEL    RGBA( 36,  92, 196, 255)
#define COL_CH_BG       RGBA( 18,  52, 118, 255)
#define COL_CH_TUNED    RGBA( 40,  74, 146, 255)
#define COL_RED         RGBA(225,  54,  54, 255)
#define COL_GREEN       RGBA( 60, 210, 112, 255)

#define GRID_VISIBLE_ROWS 5
#define GRID_WINDOW_SECS  5400

static void show_toast(AppState *app, const char *msg, int frames) {
    snprintf(app->toast_msg, sizeof(app->toast_msg), "%s", msg);
    app->toast_frames = frames;
}

static void reset_grid_to_now(AppState *app) {
    int64_t now = guide_current_unix_time(&app->guide);
    int64_t local = now + (int64_t)app->guide.tz_offset;
    int64_t rem = local % 1800;
    if (rem < 0) rem += 1800;
    app->grid_start_time = now - rem;
    app->sel_time = now;
}

static void tune_channel_index(AppState *app, int idx, bool show_osd) {
    if (!app->guide.loaded || idx < 0 || idx >= app->guide.channel_count) return;
    app->tuned_ch = idx;
    app->sel_ch = idx;

    if (app->sel_ch < app->scroll_ch) app->scroll_ch = app->sel_ch;
    if (app->sel_ch >= app->scroll_ch + GRID_VISIBLE_ROWS) {
        app->scroll_ch = app->sel_ch - GRID_VISIBLE_ROWS + 1;
    }

    const ChannelInfo *ch = &app->guide.channels[idx];
    snprintf(app->cfg.last_channel_id, sizeof(app->cfg.last_channel_id), "%s", ch->id);
    config_save(&app->cfg);

    player_tune(&app->cfg, ch->id, ch->number);
    if (show_osd) app->osd_frames = 300;
}

static void draw_loading_overlay(const char *status) {
    gfx_begin_frame();
    gfx_grad_rect(0, 0, SCREEN_W, SCREEN_H, COL_BG_TOP, COL_BG_BOT);
    gfx_fill_rect(96, 175, 448, 124, COL_PANEL_BG);
    gfx_outline_rect(96, 175, 448, 124, 3, COL_GOLD);
    gfx_text_shadow(150, 196, 2.2f, COL_GOLD, "WiiTUNARR DIRECT");
    gfx_text_clipped(116, 240, 408, 1.15f, COL_CYAN, status ? status : "CONNECTING...");
    gfx_text_shadow(162, 270, 0.9f, COL_MUTED_TXT, "MPEG-TS + MPEG2VIDEO + MP3/MP2");
    gfx_end_frame();
}

static void connect_and_load_guide(AppState *app) {
    if (!app->net_ok) {
        draw_loading_overlay("INITIALIZING WII NETWORK...");
        app->net_ok = net_ensure_initialized(app->wii_ip, sizeof(app->wii_ip),
                                             app->net_err, sizeof(app->net_err));
        if (!app->net_ok) {
            app->view = VIEW_SETTINGS;
            app->edit_cfg = app->cfg;
            return;
        }
    }

    char ip_str[32], msg[96];
    config_format_ip(&app->cfg, ip_str, sizeof(ip_str));
    snprintf(msg, sizeof(msg), "CONNECTING TO %s:%u...", ip_str, (unsigned)app->cfg.port);
    draw_loading_overlay(msg);

    if (guide_fetch_direct(&app->cfg, &app->guide, draw_loading_overlay)) {
        reset_grid_to_now(app);
        int start_idx = guide_find_channel_by_id(&app->guide, app->cfg.last_channel_id);
        if (start_idx < 0) start_idx = 0;
        app->sel_ch = start_idx;
        app->scroll_ch = (start_idx >= GRID_VISIBLE_ROWS) ? (start_idx - GRID_VISIBLE_ROWS + 1) : 0;
        tune_channel_index(app, start_idx, true);
        app->view = VIEW_GUIDE;
        show_toast(app, "DIRECT TUNARR GUIDE LOADED", 120);
    } else {
        app->view = VIEW_SETTINGS;
        app->edit_cfg = app->cfg;
        show_toast(app, app->guide.error_msg, 240);
    }
}

void ui_init(AppState *app) {
    memset(app, 0, sizeof(*app));
    config_load(&app->cfg);
    app->edit_cfg = app->cfg;
    app->tuned_ch = -1;
    app->view = VIEW_GUIDE;
    app->prev_view = VIEW_GUIDE;

    gfx_begin_frame();
    gfx_grad_rect(0, 0, SCREEN_W, SCREEN_H, COL_BG_TOP, COL_BG_BOT);
    gfx_fill_rect(100, 170, 440, 130, COL_PANEL_BG);
    gfx_outline_rect(100, 170, 440, 130, 3, COL_GOLD);
    gfx_text_shadow(150, 192, 2.2f, COL_GOLD, "WiiTUNARR DIRECT");
    gfx_text_shadow(156, 228, 1.0f, COL_WHITE, "BRIDGELESS 4:3 CRT TUNARR CLIENT");
    char ip_str[32], msg[96];
    config_format_ip(&app->cfg, ip_str, sizeof(ip_str));
    snprintf(msg, sizeof(msg), "CONNECTING TO TUNARR %s:%u...", ip_str, (unsigned)app->cfg.port);
    gfx_text_shadow(142, 256, 1.0f, COL_CYAN, msg);
    gfx_text_shadow(160, 276, 0.9f, COL_MUTED_TXT, "MPEG-TS + MPEG2VIDEO + MP3/MP2");
    gfx_end_frame();

    connect_and_load_guide(app);
}

typedef struct {
    bool up, down, left, right;
    bool ok, back;
    bool ch_up, ch_down;
    bool settings, aspect, mute, exit_app;
} InputState;

static void read_inputs(InputState *in) {
    memset(in, 0, sizeof(*in));
    WPAD_ScanPads();
    PAD_ScanPads();

    u32 wd = WPAD_ButtonsDown(0);
    u32 gd = PAD_ButtonsDown(0);

    if (wd & (WPAD_BUTTON_UP    | WPAD_CLASSIC_BUTTON_UP))    in->up = true;
    if (wd & (WPAD_BUTTON_DOWN  | WPAD_CLASSIC_BUTTON_DOWN))  in->down = true;
    if (wd & (WPAD_BUTTON_LEFT  | WPAD_CLASSIC_BUTTON_LEFT))  in->left = true;
    if (wd & (WPAD_BUTTON_RIGHT | WPAD_CLASSIC_BUTTON_RIGHT)) in->right = true;
    if (wd & (WPAD_BUTTON_A     | WPAD_CLASSIC_BUTTON_A))     in->ok = true;
    if (wd & (WPAD_BUTTON_B     | WPAD_CLASSIC_BUTTON_B))     in->back = true;
    if (wd & (WPAD_BUTTON_PLUS  | WPAD_CLASSIC_BUTTON_PLUS  | WPAD_CLASSIC_BUTTON_FULL_R)) in->ch_up = true;
    if (wd & (WPAD_BUTTON_MINUS | WPAD_CLASSIC_BUTTON_MINUS | WPAD_CLASSIC_BUTTON_FULL_L)) in->ch_down = true;
    if (wd & (WPAD_BUTTON_1     | WPAD_CLASSIC_BUTTON_X))     in->settings = true;
    if (wd & (WPAD_BUTTON_2     | WPAD_CLASSIC_BUTTON_Y))     in->aspect = true;
    if (wd & (WPAD_CLASSIC_BUTTON_ZR | WPAD_CLASSIC_BUTTON_ZL)) in->mute = true;
    if (wd & (WPAD_BUTTON_HOME  | WPAD_CLASSIC_BUTTON_HOME))  in->exit_app = true;

    if (gd & PAD_BUTTON_UP)    in->up = true;
    if (gd & PAD_BUTTON_DOWN)  in->down = true;
    if (gd & PAD_BUTTON_LEFT)  in->left = true;
    if (gd & PAD_BUTTON_RIGHT) in->right = true;
    if (gd & PAD_BUTTON_A)     in->ok = true;
    if (gd & PAD_BUTTON_B)     in->back = true;
    if (gd & PAD_TRIGGER_R)    in->ch_up = true;
    if (gd & PAD_TRIGGER_L)    in->ch_down = true;
    if (gd & PAD_BUTTON_X)     in->settings = true;
    if (gd & PAD_BUTTON_Y)     in->aspect = true;
    if (gd & PAD_TRIGGER_Z)    in->mute = true;
    if (gd & PAD_BUTTON_START) {
        u32 gh = PAD_ButtonsHeld(0);
        if ((gh & PAD_TRIGGER_L) && (gh & PAD_TRIGGER_R)) in->exit_app = true;
        else in->back = true;
    }
}

static void cycle_aspect_mode(AppState *app) {
    app->cfg.aspect = (AspectMode)((app->cfg.aspect + 1) % ASPECT_COUNT);
    config_save(&app->cfg);
    char msg[64];
    snprintf(msg, sizeof(msg), "ASPECT: %s", config_aspect_label(app->cfg.aspect));
    show_toast(app, msg, 120);
}

static void surf_channel(AppState *app, int delta) {
    if (!app->guide.loaded || app->guide.channel_count == 0) return;
    int base = (app->tuned_ch >= 0) ? app->tuned_ch : 0;
    int next = (base + delta + app->guide.channel_count) % app->guide.channel_count;
    tune_channel_index(app, next, true);
}

static void handle_settings_input(AppState *app, const InputState *in) {
    // Rows: 0=Tunarr IP, 1=Port, 2=Aspect, 3=Save&Connect, 4=Cancel
    const int NUM_ROWS = 5;
    if (in->up)   app->set_row = (app->set_row + NUM_ROWS - 1) % NUM_ROWS;
    if (in->down) app->set_row = (app->set_row + 1) % NUM_ROWS;

    if (app->set_row == 0) {
        if (in->left)    app->set_octet = (app->set_octet + 3) % 4;
        if (in->right)   app->set_octet = (app->set_octet + 1) % 4;
        if (in->ch_up)   app->edit_cfg.ip[app->set_octet] = (u8)((app->edit_cfg.ip[app->set_octet] + 10) & 0xFF);
        if (in->ch_down) app->edit_cfg.ip[app->set_octet] = (u8)((app->edit_cfg.ip[app->set_octet] + 246) & 0xFF);
        if (in->ok)      app->edit_cfg.ip[app->set_octet] = (u8)((app->edit_cfg.ip[app->set_octet] + 1) & 0xFF);
        if (in->aspect)  app->edit_cfg.ip[app->set_octet] = (u8)((app->edit_cfg.ip[app->set_octet] + 255) & 0xFF);
    } else if (app->set_row == 1) {
        if (in->left)    app->edit_cfg.port = (app->edit_cfg.port > 1) ? (u16)(app->edit_cfg.port - 1) : 65535;
        if (in->right)   app->edit_cfg.port = (app->edit_cfg.port < 65535) ? (u16)(app->edit_cfg.port + 1) : 1;
        if (in->ch_up)   app->edit_cfg.port = (u16)((app->edit_cfg.port + 100) % 65535);
        if (in->ch_down) app->edit_cfg.port = (u16)((app->edit_cfg.port + 65435) % 65535);
    } else if (app->set_row == 2) {
        if (in->left || in->right || in->ok) {
            app->edit_cfg.aspect = (AspectMode)((app->edit_cfg.aspect + 1) % ASPECT_COUNT);
        }
    } else if (app->set_row == 3 && in->ok) {
        app->cfg = app->edit_cfg;
        config_save(&app->cfg);
        connect_and_load_guide(app);
        return;
    } else if (app->set_row == 4 && in->ok) {
        if (app->guide.loaded) app->view = app->prev_view;
        return;
    }

    if (in->back || in->settings) {
        if (app->guide.loaded) app->view = app->prev_view;
    }
}

void ui_update_input(AppState *app) {
    InputState in;
    read_inputs(&in);

    app->frame_num++;
    if (app->osd_frames > 0) app->osd_frames--;
    if (app->toast_frames > 0) app->toast_frames--;

    if (in.exit_app) { app->exit_requested = true; return; }

    if (app->view == VIEW_SETTINGS) {
        handle_settings_input(app, &in);
        return;
    }

    if (in.mute) {
        bool m = !player_is_muted();
        player_set_muted(m);
        show_toast(app, m ? "AUDIO MUTED" : "AUDIO ON", 90);
    }

    if (in.settings) {
        app->prev_view = app->view;
        app->edit_cfg = app->cfg;
        app->set_row = 0;
        app->view = VIEW_SETTINGS;
        return;
    }

    if (in.aspect) {
        cycle_aspect_mode(app);
        return;
    }

    if (app->view == VIEW_FULLSCREEN) {
        if (in.back) { reset_grid_to_now(app); app->view = VIEW_GUIDE; return; }
        if (in.ok) { app->osd_frames = (app->osd_frames > 0) ? 0 : 300; return; }
        if (in.ch_up || in.up) surf_channel(app, +1);
        if (in.ch_down || in.down) surf_channel(app, -1);
        return;
    }

    if (in.back && app->tuned_ch >= 0) {
        app->view = VIEW_FULLSCREEN;
        app->osd_frames = 210;
        return;
    }

    if (in.ch_up) surf_channel(app, +1);
    if (in.ch_down) surf_channel(app, -1);

    if (app->guide.loaded && app->guide.channel_count > 0) {
        if (in.up) {
            app->sel_ch = (app->sel_ch + app->guide.channel_count - 1) % app->guide.channel_count;
            if (app->sel_ch < app->scroll_ch) app->scroll_ch = app->sel_ch;
            if (app->sel_ch >= app->scroll_ch + GRID_VISIBLE_ROWS) app->scroll_ch = app->sel_ch - GRID_VISIBLE_ROWS + 1;
        }
        if (in.down) {
            app->sel_ch = (app->sel_ch + 1) % app->guide.channel_count;
            if (app->sel_ch < app->scroll_ch) app->scroll_ch = app->sel_ch;
            if (app->sel_ch >= app->scroll_ch + GRID_VISIBLE_ROWS) app->scroll_ch = app->sel_ch - GRID_VISIBLE_ROWS + 1;
        }
        if (in.left) {
            int64_t now = guide_current_unix_time(&app->guide);
            app->sel_time -= 1800;
            if (app->sel_time < now - 1800) app->sel_time = now - 1800;
            if (app->sel_time < app->grid_start_time) app->grid_start_time -= 1800;
        }
        if (in.right) {
            int64_t now = guide_current_unix_time(&app->guide);
            app->sel_time += 1800;
            if (app->sel_time > now + 3 * 3600 + 1800) app->sel_time = now + 3 * 3600 + 1800;
            if (app->sel_time >= app->grid_start_time + GRID_WINDOW_SECS) app->grid_start_time += 1800;
        }
        if (in.ok) {
            if (app->sel_ch == app->tuned_ch) {
                app->view = VIEW_FULLSCREEN;
                app->osd_frames = 210;
            } else {
                tune_channel_index(app, app->sel_ch, true);
            }
        }
    }
}

static void draw_progress_bar(f32 x, f32 y, f32 w, f32 h, int64_t now, int64_t start, int64_t stop) {
    gfx_fill_rect(x, y, w, h, RGBA(6, 16, 42, 255));
    if (stop > start && now >= start && now <= stop) {
        f32 frac = (f32)(now - start) / (f32)(stop - start);
        if (frac < 0.0f) frac = 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        gfx_fill_rect(x, y, w * frac, h, COL_GOLD);
    }
    gfx_outline_rect(x, y, w, h, 1, COL_PANEL_BDR);
}

static void render_video_or_status(AppState *app, f32 x, f32 y, f32 w, f32 h, bool is_pip) {
    PlayerStatus pst;
    player_get_status(&pst);

    if (pst.state == PLAYER_PLAYING && player_draw_video(x, y, w, h, app->cfg.aspect)) {
        if (is_pip) {
            gfx_fill_rect(x + 6, y + 6, 42, 13, RGBA(0, 0, 0, 175));
            gfx_fill_rect(x + 9, y + 9, 6, 6, COL_RED);
            gfx_text(x + 18, y + 9, 0.85f, COL_WHITE, "LIVE");
        } else if (pst.audio_note[0] && app->osd_frames > 0) {
            gfx_fill_rect(SAFE_X, SAFE_Y + 6, SAFE_W, 22, RGBA(40, 10, 10, 210));
            gfx_outline_rect(SAFE_X, SAFE_Y + 6, SAFE_W, 22, 1, COL_GOLD);
            gfx_text_clipped(SAFE_X + 10, SAFE_Y + 13, SAFE_W - 20, 1.0f, COL_GOLD, pst.audio_note);
        }
        return;
    }

    gfx_draw_tv_bars(x, y, w, h, app->frame_num);
    f32 bx = x + 10.0f, bw = w - 20.0f;
    f32 bh = is_pip ? 48.0f : 76.0f;
    f32 by = y + (h - bh) * 0.5f;

    gfx_fill_rect(bx, by, bw, bh, RGBA(6, 16, 40, 228));
    gfx_outline_rect(bx, by, bw, bh, 2, COL_GOLD);

    const char *txt = pst.status_text[0] ? pst.status_text : "SELECT A CHANNEL";
    f32 sc = is_pip ? 0.9f : 1.25f;
    gfx_text_wrapped(bx + 10, by + (is_pip ? 8 : 16), bw - 20, 3, sc, COL_GOLD, txt);

    if (pst.state == PLAYER_BUFFERING) {
        f32 pw = bw - 24, px = bx + 12, py = by + bh - (is_pip ? 12 : 18);
        gfx_fill_rect(px, py, pw, 6, RGBA(20, 40, 80, 255));
        gfx_fill_rect(px, py, pw * ((f32)pst.buffer_pct / 100.0f), 6, COL_CYAN);
    }
}

static void render_guide_view(AppState *app) {
    gfx_grad_rect(0, 0, SCREEN_W, SCREEN_H, COL_BG_TOP, COL_BG_BOT);

    int64_t now_utc = guide_current_unix_time(&app->guide);
    int64_t now_loc = now_utc + (int64_t)app->guide.tz_offset;

    gfx_grad_rect(SAFE_X, SAFE_Y, SAFE_W, 30, COL_HDR_TOP, COL_HDR_BOT);
    gfx_fill_rect(SAFE_X, SAFE_Y + 28, SAFE_W, 2, COL_GOLD);

    gfx_fill_rect(SAFE_X + 4, SAFE_Y + 4, 128, 20, COL_GOLD);
    gfx_text(SAFE_X + 10, SAFE_Y + 8, 1.5f, RGBA(8, 20, 52, 255), "WiiTUNARR");

    gfx_fill_rect(SAFE_X + 140, SAFE_Y + 6, 98, 16, RGBA(8, 22, 58, 220));
    gfx_outline_rect(SAFE_X + 140, SAFE_Y + 6, 98, 16, 1, COL_GREEN);
    gfx_text(SAFE_X + 148, SAFE_Y + 10, 1.0f, COL_GREEN, "DIRECT TS");

    char date_str[24], clock_str[24], hdr_clock[64];
    guide_format_date(now_loc, date_str, sizeof(date_str));
    guide_format_time_12h(now_loc, clock_str, sizeof(clock_str));
    snprintf(hdr_clock, sizeof(hdr_clock), "%s  %s", date_str, clock_str);
    f32 cw = gfx_text_width(1.25f, hdr_clock);
    gfx_text_shadow(SAFE_X + SAFE_W - cw - 8, SAFE_Y + 9, 1.25f, COL_GOLD, hdr_clock);

    // Info Panel
    f32 info_x = 34.0f, info_y = 60.0f, info_w = 354.0f, info_h = 156.0f;
    gfx_fill_rect(info_x, info_y, info_w, info_h, COL_PANEL_BG);
    gfx_outline_rect(info_x, info_y, info_w, info_h, 2, COL_PANEL_BDR);

    if (app->guide.loaded && app->guide.channel_count > 0) {
        const ChannelInfo *ch = &app->guide.channels[app->sel_ch];
        const ProgramInfo *prog = guide_find_program_at(&app->guide, app->sel_ch, app->sel_time, NULL);

        char ch_hdr[64];
        snprintf(ch_hdr, sizeof(ch_hdr), "CH %02d  %s", ch->number, ch->name);
        gfx_text_clipped(info_x + 10, info_y + 8, info_w - 86, 1.4f, COL_GOLD, ch_hdr);

        if (app->sel_ch == app->tuned_ch) {
            gfx_fill_rect(info_x + info_w - 72, info_y + 7, 62, 16, COL_GOLD);
            gfx_text(info_x + info_w - 66, info_y + 11, 1.0f, RGBA(10, 20, 50, 255), "ON AIR");
        }

        if (prog) {
            gfx_text_clipped(info_x + 10, info_y + 28, info_w - 20, 1.45f, COL_WHITE, prog->title);

            char t_start[16], t_stop[16], meta[96];
            guide_format_time_12h(prog->start + app->guide.tz_offset, t_start, sizeof(t_start));
            guide_format_time_12h(prog->stop  + app->guide.tz_offset, t_stop,  sizeof(t_stop));
            if (prog->subtitle[0]) snprintf(meta, sizeof(meta), "%s-%s | %s", t_start, t_stop, prog->subtitle);
            else snprintf(meta, sizeof(meta), "%s - %s", t_start, t_stop);
            gfx_text_clipped(info_x + 10, info_y + 48, info_w - 20, 1.0f, COL_CYAN, meta);

            draw_progress_bar(info_x + 10, info_y + 62, info_w - 20, 6, now_utc, prog->start, prog->stop);
            gfx_text_wrapped(info_x + 10, info_y + 74, info_w - 20, 5, 1.0f, COL_SOFT, prog->desc);
        }

        PlayerStatus pst;
        player_get_status(&pst);
        char st_line[128];
        if (pst.has_video) {
            if (pst.audio_note[0]) {
                snprintf(st_line, sizeof(st_line), "%dx%d MPEG2 | %s", pst.video_w, pst.video_h, pst.audio_note);
            } else {
                snprintf(st_line, sizeof(st_line), "DIRECT: %dx%d MPEG2 | %s%s",
                         pst.video_w, pst.video_h, config_aspect_label(app->cfg.aspect),
                         pst.muted ? " [MUTED]" : "");
            }
        } else {
            snprintf(st_line, sizeof(st_line), "TUNER: %s", pst.status_text[0] ? pst.status_text : "READY");
        }
        gfx_text_clipped(info_x + 10, info_y + info_h - 16, info_w - 20, 0.95f, COL_MUTED_TXT, st_line);
    }

    // Live 4:3 PiP Window
    f32 pip_x = 398.0f, pip_y = 60.0f, pip_w = 208.0f, pip_h = 156.0f;
    gfx_fill_rect(pip_x, pip_y, pip_w, pip_h, RGBA(0, 0, 0, 255));
    render_video_or_status(app, pip_x + 2, pip_y + 2, pip_w - 4, pip_h - 4, true);
    gfx_outline_rect(pip_x, pip_y, pip_w, pip_h, 2, COL_GOLD);

    // EPG Grid
    f32 gx = 34.0f, gy = 224.0f, gw = 572.0f, ch_col_w = 132.0f;
    f32 prog_x = gx + ch_col_w + 2.0f, prog_w = gw - ch_col_w - 2.0f;

    gfx_grad_rect(gx, gy, gw, 24, COL_HDR_TOP, COL_HDR_BOT);
    gfx_outline_rect(gx, gy, gw, 24, 2, COL_PANEL_BDR);
    gfx_text_shadow(gx + 10, gy + 8, 1.0f, COL_GOLD, "CHANNELS");

    for (int col = 0; col < 3; col++) {
        f32 cx = prog_x + (prog_w * (f32)col / 3.0f);
        int64_t slot_loc = app->grid_start_time + col * 1800 + (int64_t)app->guide.tz_offset;
        char tbuf[16];
        guide_format_time_12h(slot_loc, tbuf, sizeof(tbuf));
        gfx_fill_rect(cx, gy + 2, 2, 20, COL_PANEL_BDR);
        gfx_text_shadow(cx + 8, gy + 8, 1.0f, COL_WHITE, tbuf);
    }

    f32 row_y0 = gy + 26.0f, row_h = 35.0f;
    int64_t grid_end_time = app->grid_start_time + GRID_WINDOW_SECS;

    for (int r = 0; r < GRID_VISIBLE_ROWS; r++) {
        int ch_idx = app->scroll_ch + r;
        f32 ry = row_y0 + (f32)r * row_h;

        if (!app->guide.loaded || ch_idx >= app->guide.channel_count) {
            gfx_fill_rect(gx, ry, gw, row_h - 2, RGBA(8, 20, 48, 180));
            continue;
        }

        const ChannelInfo *ch = &app->guide.channels[ch_idx];
        bool is_sel_row = (ch_idx == app->sel_ch);
        bool is_tuned   = (ch_idx == app->tuned_ch);

        GXColor ch_bg = is_sel_row ? COL_CELL_SEL : (is_tuned ? COL_CH_TUNED : COL_CH_BG);
        gfx_fill_rect(gx, ry, ch_col_w, row_h - 2, ch_bg);
        if (is_tuned) gfx_fill_rect(gx, ry, 4, row_h - 2, COL_GOLD);
        gfx_outline_rect(gx, ry, ch_col_w, row_h - 2, 1, is_sel_row ? COL_GOLD : COL_PANEL_BDR);

        char num_str[12];
        snprintf(num_str, sizeof(num_str), "%02d", ch->number);
        gfx_text_shadow(gx + 8, ry + 6, 1.35f, COL_GOLD, num_str);
        gfx_text_clipped(gx + 34, ry + 11, ch_col_w - 38, 1.0f, COL_WHITE, ch->name);

        GXColor row_bg = (r & 1) ? COL_CELL_ODD : COL_CELL_EVEN;
        gfx_fill_rect(prog_x, ry, prog_w, row_h - 2, row_bg);

        bool drew_any = false;
        for (int p_i = 0; p_i < ch->prog_count; p_i++) {
            const ProgramInfo *p = &app->guide.programs[ch->prog_start + p_i];
            if (p->stop <= app->grid_start_time || p->start >= grid_end_time) continue;

            int64_t vs = (p->start < app->grid_start_time) ? app->grid_start_time : p->start;
            int64_t ve = (p->stop  > grid_end_time) ? grid_end_time : p->stop;
            f32 x0 = prog_x + prog_w * ((f32)(vs - app->grid_start_time) / (f32)GRID_WINDOW_SECS);
            f32 x1 = prog_x + prog_w * ((f32)(ve - app->grid_start_time) / (f32)GRID_WINDOW_SECS);
            f32 cw_cell = x1 - x0;
            if (cw_cell < 6.0f) continue;

            bool is_sel_cell = is_sel_row && (app->sel_time >= p->start && app->sel_time < p->stop);
            gfx_fill_rect(x0 + 1, ry, cw_cell - 2, row_h - 2, is_sel_cell ? COL_CELL_SEL : row_bg);
            gfx_outline_rect(x0 + 1, ry, cw_cell - 2, row_h - 2, is_sel_cell ? 2 : 1,
                             is_sel_cell ? COL_GOLD : COL_PANEL_BDR);

            if (cw_cell >= 26.0f) {
                gfx_text_clipped(x0 + 6, ry + 6, cw_cell - 10, 1.0f,
                                 is_sel_cell ? COL_GOLD : COL_WHITE, p->title);
                if (p->subtitle[0] && cw_cell >= 64.0f) {
                    gfx_text_clipped(x0 + 6, ry + 19, cw_cell - 10, 0.85f, COL_CYAN, p->subtitle);
                }
            }
            drew_any = true;
        }

        if (!drew_any) {
            gfx_outline_rect(prog_x, ry, prog_w, row_h - 2, 1, is_sel_row ? COL_GOLD : COL_PANEL_BDR);
            gfx_text_shadow(prog_x + 8, ry + 11, 1.0f, COL_MUTED_TXT, "No schedule data");
        }
    }

    if (now_utc >= app->grid_start_time && now_utc <= grid_end_time) {
        f32 now_x = prog_x + prog_w * ((f32)(now_utc - app->grid_start_time) / (f32)GRID_WINDOW_SECS);
        gfx_fill_rect(now_x - 1, row_y0, 2, row_h * GRID_VISIBLE_ROWS - 2, COL_GOLD);
    }

    if (app->guide.channel_count > GRID_VISIBLE_ROWS) {
        char sc_buf[24];
        snprintf(sc_buf, sizeof(sc_buf), "%d/%d", app->sel_ch + 1, app->guide.channel_count);
        gfx_text_shadow(gx + 78, gy + 8, 1.0f, COL_CYAN, sc_buf);
    }

    gfx_fill_rect(SAFE_X, 432, SAFE_W, 22, RGBA(8, 20, 52, 240));
    gfx_outline_rect(SAFE_X, 432, SAFE_W, 22, 1, COL_PANEL_BDR);
    gfx_text_shadow(SAFE_X + 8, 439, 0.95f, COL_SOFT,
                    "[A] Watch  [B] Fullscreen  [+/-] Surf  [1] Tunarr  [2] Aspect  [HOME] Exit");
}

static void render_fullscreen_view(AppState *app) {
    gfx_fill_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 255));
    render_video_or_status(app, 0, 0, SCREEN_W, SCREEN_H, false);

    if (app->osd_frames > 0 && app->guide.loaded && app->tuned_ch >= 0) {
        const ChannelInfo *ch = &app->guide.channels[app->tuned_ch];
        int64_t now_utc = guide_current_unix_time(&app->guide);
        int64_t now_loc = now_utc + (int64_t)app->guide.tz_offset;
        const ProgramInfo *cur  = guide_find_program_at(&app->guide, app->tuned_ch, now_utc, NULL);
        const ProgramInfo *next = guide_find_next_program(&app->guide, app->tuned_ch, now_utc);

        f32 bx = SAFE_X, by = 352.0f, bw = SAFE_W, bh = 100.0f;
        gfx_grad_rect(bx, by, bw, bh, RGBA(10, 30, 78, 232), RGBA(4, 14, 40, 240));
        gfx_outline_rect(bx, by, bw, bh, 2, COL_GOLD);

        char ch_str[64];
        snprintf(ch_str, sizeof(ch_str), "CH %02d  %s", ch->number, ch->name);
        gfx_text_shadow(bx + 12, by + 10, 1.75f, COL_GOLD, ch_str);

        char clk[24], right_hdr[48];
        guide_format_time_12h(now_loc, clk, sizeof(clk));
        snprintf(right_hdr, sizeof(right_hdr), "%s  %s", config_aspect_label(app->cfg.aspect), clk);
        f32 rw = gfx_text_width(1.1f, right_hdr);
        gfx_text_shadow(bx + bw - rw - 12, by + 14, 1.1f, COL_CYAN, right_hdr);

        if (cur) {
            char t0[16], t1[16], title_line[96];
            guide_format_time_12h(cur->start + app->guide.tz_offset, t0, sizeof(t0));
            guide_format_time_12h(cur->stop  + app->guide.tz_offset, t1, sizeof(t1));
            snprintf(title_line, sizeof(title_line), "%s  (%s - %s)", cur->title, t0, t1);
            gfx_text_clipped(bx + 12, by + 36, bw - 24, 1.3f, COL_WHITE, title_line);
            draw_progress_bar(bx + 12, by + 56, bw - 24, 6, now_utc, cur->start, cur->stop);
        }

        if (next) {
            char nt[16], next_line[96];
            guide_format_time_12h(next->start + app->guide.tz_offset, nt, sizeof(nt));
            snprintf(next_line, sizeof(next_line), "UP NEXT (%s): %s", nt, next->title);
            gfx_text_clipped(bx + 12, by + 68, bw - 24, 1.0f, COL_SOFT, next_line);
        }

        gfx_text_shadow(bx + 12, by + 84, 0.9f, COL_MUTED_TXT,
                        "[B] Guide   [+/-] Channel   [A] Info   [2] Aspect   [1] Tunarr");
    }
}

static void render_settings_view(AppState *app) {
    if (app->guide.loaded) {
        render_guide_view(app);
        gfx_fill_rect(0, 0, SCREEN_W, SCREEN_H, RGBA(0, 0, 0, 155));
    } else {
        gfx_grad_rect(0, 0, SCREEN_W, SCREEN_H, COL_BG_TOP, COL_BG_BOT);
    }

    f32 mx = 72.0f, my = 66.0f, mw = 496.0f, mh = 348.0f;
    gfx_grad_rect(mx, my, mw, mh, RGBA(12, 34, 84, 248), RGBA(6, 18, 48, 250));
    gfx_outline_rect(mx, my, mw, mh, 3, COL_GOLD);

    gfx_fill_rect(mx, my, mw, 34, COL_HDR_TOP);
    gfx_fill_rect(mx, my + 32, mw, 2, COL_GOLD);
    gfx_text_shadow(mx + 16, my + 10, 1.5f, COL_GOLD, "WiiTUNARR DIRECT SETUP");

    char net_line[96];
    snprintf(net_line, sizeof(net_line), "WII IP: %s   |   SD CARD: %s",
             app->net_ok ? app->wii_ip : "NOT CONNECTED",
             app->cfg.sd_available ? "READY" : "NONE (RAM ONLY)");
    gfx_text_clipped(mx + 16, my + 44, mw - 32, 1.0f, COL_CYAN, net_line);

    if (app->guide.error_msg[0]) {
        gfx_text_clipped(mx + 16, my + 60, mw - 32, 1.0f, COL_RED, app->guide.error_msg);
    }

    f32 ry = my + 86.0f, rh = 36.0f;

    // Row 0: Tunarr IP
    bool s0 = (app->set_row == 0);
    gfx_fill_rect(mx + 16, ry, mw - 32, rh - 4, s0 ? COL_CELL_SEL : COL_CELL_EVEN);
    gfx_outline_rect(mx + 16, ry, mw - 32, rh - 4, s0 ? 2 : 1, s0 ? COL_GOLD : COL_PANEL_BDR);
    gfx_text_shadow(mx + 26, ry + 10, 1.15f, COL_WHITE, "TUNARR IP:");
    for (int i = 0; i < 4; i++) {
        f32 ox = mx + 170.0f + (f32)i * 66.0f;
        bool sel_oct = (s0 && app->set_octet == i);
        gfx_fill_rect(ox, ry + 5, 52, 22, sel_oct ? COL_GOLD : RGBA(8, 22, 56, 255));
        char obuf[8];
        snprintf(obuf, sizeof(obuf), "%3u", (unsigned)app->edit_cfg.ip[i]);
        gfx_text(ox + 10, ry + 10, 1.25f, sel_oct ? RGBA(8, 18, 44, 255) : COL_WHITE, obuf);
        if (i < 3) gfx_text(ox + 56, ry + 11, 1.25f, COL_GOLD, ".");
    }

    // Row 1: Port
    ry += rh;
    bool s1 = (app->set_row == 1);
    gfx_fill_rect(mx + 16, ry, mw - 32, rh - 4, s1 ? COL_CELL_SEL : COL_CELL_ODD);
    gfx_outline_rect(mx + 16, ry, mw - 32, rh - 4, s1 ? 2 : 1, s1 ? COL_GOLD : COL_PANEL_BDR);
    char pbuf[32];
    snprintf(pbuf, sizeof(pbuf), "%u", (unsigned)app->edit_cfg.port);
    gfx_text_shadow(mx + 26, ry + 10, 1.15f, COL_WHITE, "TUNARR PORT:");
    gfx_text_shadow(mx + 180, ry + 10, 1.25f, COL_GOLD, pbuf);

    // Row 2: Aspect
    ry += rh;
    bool s2 = (app->set_row == 2);
    gfx_fill_rect(mx + 16, ry, mw - 32, rh - 4, s2 ? COL_CELL_SEL : COL_CELL_EVEN);
    gfx_outline_rect(mx + 16, ry, mw - 32, rh - 4, s2 ? 2 : 1, s2 ? COL_GOLD : COL_PANEL_BDR);
    gfx_text_shadow(mx + 26, ry + 10, 1.15f, COL_WHITE, "4:3 ASPECT:");
    gfx_text_shadow(mx + 180, ry + 10, 1.25f, COL_GOLD, config_aspect_label(app->edit_cfg.aspect));

    // Row 3: Save & Connect
    ry += rh + 12.0f;
    bool s3 = (app->set_row == 3);
    gfx_fill_rect(mx + 16, ry, mw - 32, 34, s3 ? COL_GOLD : RGBA(24, 96, 58, 255));
    gfx_outline_rect(mx + 16, ry, mw - 32, 34, 2, s3 ? COL_WHITE : COL_GREEN);
    gfx_text(mx + 120, ry + 11, 1.3f, s3 ? RGBA(8, 20, 48, 255) : COL_WHITE, "SAVE & CONNECT TO TUNARR");

    // Row 4: Cancel
    ry += 42.0f;
    bool s4 = (app->set_row == 4);
    gfx_fill_rect(mx + 16, ry, mw - 32, 28, s4 ? COL_CELL_SEL : COL_CELL_ODD);
    gfx_outline_rect(mx + 16, ry, mw - 32, 28, s4 ? 2 : 1, s4 ? COL_GOLD : COL_PANEL_BDR);
    gfx_text_shadow(mx + 206, ry + 9, 1.15f, COL_SOFT, "CANCEL");

    gfx_text_shadow(mx + 16, my + mh - 50, 0.9f, COL_GOLD,
                    "TUNARR TRANSCODE: mpeg2video (640x480 or 480x360) + mp3");
    gfx_text_shadow(mx + 16, my + mh - 34, 0.9f, COL_CYAN,
                    "IP EDIT: [LEFT/RIGHT] Octet  [A/2] +1/-1  [+/-] +10/-10");
    gfx_text_shadow(mx + 16, my + mh - 18, 0.9f, COL_MUTED_TXT,
                    "Dolphin: 127.0.0.1:8000 | Real Wii: Tunarr LAN IP:8000");
}

void ui_render(AppState *app) {
    gfx_begin_frame();

    if (app->view == VIEW_FULLSCREEN) render_fullscreen_view(app);
    else if (app->view == VIEW_SETTINGS) render_settings_view(app);
    else render_guide_view(app);

    if (app->toast_frames > 0 && app->toast_msg[0]) {
        f32 tw = gfx_text_width(1.1f, app->toast_msg) + 24.0f;
        if (tw > SAFE_W - 20) tw = SAFE_W - 20;
        f32 tx = (SCREEN_W - tw) * 0.5f;
        gfx_fill_rect(tx, SAFE_Y + 34, tw, 24, RGBA(8, 22, 58, 238));
        gfx_outline_rect(tx, SAFE_Y + 34, tw, 24, 2, COL_GOLD);
        gfx_text_clipped(tx + 12, SAFE_Y + 41, tw - 24, 1.1f, COL_GOLD, app->toast_msg);
    }

    gfx_end_frame();
}
