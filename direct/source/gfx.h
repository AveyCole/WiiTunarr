#ifndef WIITUNARR_GFX_H
#define WIITUNARR_GFX_H

#include <gccore.h>
#include <stdbool.h>

#define SCREEN_W 640
#define SCREEN_H 480

// 4:3 CRT title-safe margins
#define SAFE_X 32
#define SAFE_Y 24
#define SAFE_W (SCREEN_W - SAFE_X * 2)
#define SAFE_H (SCREEN_H - SAFE_Y * 2)

#define RGBA(r, g, b, a) ((GXColor){ (u8)(r), (u8)(g), (u8)(b), (u8)(a) })

void gfx_init(void);
void gfx_begin_frame(void);
void gfx_end_frame(void);

void gfx_fill_rect(f32 x, f32 y, f32 w, f32 h, GXColor c);
void gfx_grad_rect(f32 x, f32 y, f32 w, f32 h, GXColor top, GXColor bottom);
void gfx_outline_rect(f32 x, f32 y, f32 w, f32 h, f32 thickness, GXColor c);

void gfx_text(f32 x, f32 y, f32 scale, GXColor c, const char *str);
void gfx_text_shadow(f32 x, f32 y, f32 scale, GXColor c, const char *str);
void gfx_text_clipped(f32 x, f32 y, f32 max_w, f32 scale, GXColor c, const char *str);
void gfx_text_wrapped(f32 x, f32 y, f32 max_w, int max_lines, f32 scale, GXColor c, const char *str);
f32  gfx_text_width(f32 scale, const char *str);

// Hardware BT.601 YUV420p -> RGB renderer using GX TEV stages
void gfx_draw_yuv_quad(f32 x, f32 y, f32 w, f32 h,
                       GXTexObj *tex_y, GXTexObj *tex_cb, GXTexObj *tex_cr,
                       f32 u0, f32 v0, f32 u1, f32 v1);

// Retro CRT test/static screen when tuning or offline
void gfx_draw_tv_bars(f32 x, f32 y, f32 w, f32 h, u32 frame_num);

// Swizzle linear 8-bit plane into Wii GX_TF_I8 (8x4 tile blocks)
void gfx_swizzle_i8(const u8 *src, int src_stride, int width, int height, u8 *dst);

#endif
