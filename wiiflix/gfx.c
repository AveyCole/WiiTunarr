#include "gfx.h"
#include "font8x8.h"
#include <malloc.h>
#include <string.h>
#include <stdio.h>

#define DEFAULT_FIFO_SIZE (256 * 1024)

static GXRModeObj *s_rmode = NULL;
static void *s_xfb[2] = {NULL, NULL};
static u32 s_fb_idx = 0;
static void *s_gp_fifo = NULL;

// 128x64 I8 font atlas (16x6 grid of 8x8 glyphs)
#define FONT_ATLAS_W 128
#define FONT_ATLAS_H 64
static u8 *s_font_tex_buf = NULL;
static GXTexObj s_font_tex;

static void build_font_atlas(void) {
    u8 linear[FONT_ATLAS_W * FONT_ATLAS_H];
    memset(linear, 0, sizeof(linear));

    for (int g = 0; g < 95; g++) {
        int gx = (g % 16) * 8;
        int gy = (g / 16) * 8;
        for (int row = 0; row < 8; row++) {
            uint8_t bits = FONT8X8_GLYPHS[g][row];
            for (int col = 0; col < 8; col++) {
                if (bits & (0x80 >> col)) {
                    linear[(gy + row) * FONT_ATLAS_W + (gx + col)] = 0xFF;
                }
            }
        }
    }

    s_font_tex_buf = (u8 *)memalign(32, FONT_ATLAS_W * FONT_ATLAS_H);
    gfx_swizzle_i8(linear, FONT_ATLAS_W, FONT_ATLAS_W, FONT_ATLAS_H, s_font_tex_buf);
    DCFlushRange(s_font_tex_buf, FONT_ATLAS_W * FONT_ATLAS_H);

    GX_InitTexObj(&s_font_tex, s_font_tex_buf, FONT_ATLAS_W, FONT_ATLAS_H,
                  GX_TF_I8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&s_font_tex, GX_NEAR, GX_NEAR);
}

void gfx_swizzle_i8(const u8 *src, int src_stride, int width, int height, u8 *dst) {
    // GX_TF_I8 stores pixels in 8x4 tiles (32 bytes per tile); fast 32-bit word copy
    int tiles_x = width >> 3;
    int tiles_y = height >> 2;
    u32 *out = (u32 *)dst;

    for (int ty = 0; ty < tiles_y; ty++) {
        const u32 *row0 = (const u32 *)(src + (ty * 4 + 0) * src_stride);
        const u32 *row1 = (const u32 *)(src + (ty * 4 + 1) * src_stride);
        const u32 *row2 = (const u32 *)(src + (ty * 4 + 2) * src_stride);
        const u32 *row3 = (const u32 *)(src + (ty * 4 + 3) * src_stride);
        for (int tx = 0; tx < tiles_x; tx++) {
            int x = tx << 1;
            out[0] = row0[x]; out[1] = row0[x + 1];
            out[2] = row1[x]; out[3] = row1[x + 1];
            out[4] = row2[x]; out[5] = row2[x + 1];
            out[6] = row3[x]; out[7] = row3[x + 1];
            out += 8;
        }
    }
}

static void setup_solid_state(void) {
    GX_SetNumChans(1);
    GX_SetNumTexGens(0);
    GX_SetNumTevStages(1);
    GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
    GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);

    GX_ClearVtxDesc();
    GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
}

static void setup_font_state(void) {
    GX_SetNumChans(1);
    GX_SetNumTexGens(1);
    GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
    GX_SetNumTevStages(1);
    GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
    GX_SetTevOp(GX_TEVSTAGE0, GX_MODULATE);
    GX_LoadTexObj(&s_font_tex, GX_TEXMAP0);
    GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);

    GX_ClearVtxDesc();
    GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
}

void gfx_init(void) {
    VIDEO_Init();
    s_rmode = VIDEO_GetPreferredMode(NULL);

    s_xfb[0] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(s_rmode));
    s_xfb[1] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(s_rmode));
    VIDEO_ClearFrameBuffer(s_rmode, s_xfb[0], COLOR_BLACK);
    VIDEO_ClearFrameBuffer(s_rmode, s_xfb[1], COLOR_BLACK);

    VIDEO_Configure(s_rmode);
    VIDEO_SetNextFramebuffer(s_xfb[s_fb_idx]);
    VIDEO_SetBlack(TRUE);
    VIDEO_Flush();
    VIDEO_WaitVSync();
    if (s_rmode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();

    s_fb_idx ^= 1;

    s_gp_fifo = memalign(32, DEFAULT_FIFO_SIZE);
    memset(s_gp_fifo, 0, DEFAULT_FIFO_SIZE);
    GX_Init(s_gp_fifo, DEFAULT_FIFO_SIZE);

    GXColor bg = {6, 14, 34, 255};
    GX_SetCopyClear(bg, GX_MAX_Z24);

    GX_SetViewport(0, 0, s_rmode->fbWidth, s_rmode->efbHeight, 0, 1);
    f32 yscale = GX_GetYScaleFactor(s_rmode->efbHeight, s_rmode->xfbHeight);
    u32 xfb_h = GX_SetDispCopyYScale(yscale);
    GX_SetScissor(0, 0, s_rmode->fbWidth, s_rmode->efbHeight);
    GX_SetDispCopySrc(0, 0, s_rmode->fbWidth, s_rmode->efbHeight);
    GX_SetDispCopyDst(s_rmode->fbWidth, xfb_h);
    GX_SetCopyFilter(s_rmode->aa, s_rmode->sample_pattern, GX_TRUE, s_rmode->vfilter);
    GX_SetFieldMode(s_rmode->field_rendering,
                    ((s_rmode->viHeight == 2 * s_rmode->xfbHeight) ? GX_ENABLE : GX_DISABLE));

    if (s_rmode->aa) {
        GX_SetPixelFmt(GX_PF_RGB565_Z16, GX_ZC_LINEAR);
    } else {
        GX_SetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);
    }

    GX_SetCullMode(GX_CULL_NONE);
    GX_CopyDisp(s_xfb[s_fb_idx], GX_TRUE);
    GX_SetDispCopyGamma(GX_GM_1_0);

    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

    GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GX_SetColorUpdate(GX_TRUE);
    GX_SetAlphaUpdate(GX_TRUE);

    Mtx44 ortho;
    guOrtho(ortho, 0.0f, (f32)SCREEN_H, 0.0f, (f32)SCREEN_W, 0.0f, 300.0f);
    GX_LoadProjectionMtx(ortho, GX_ORTHOGRAPHIC);

    Mtx mv;
    guMtxIdentity(mv);
    guMtxTransApply(mv, mv, 0.0f, 0.0f, -5.0f);
    GX_LoadPosMtxImm(mv, GX_PNMTX0);
    GX_SetCurrentMtx(GX_PNMTX0);

    GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_VTX, GX_SRC_VTX, 0, GX_DF_NONE, GX_AF_NONE);

    build_font_atlas();
    GX_DrawDone();
    VIDEO_SetBlack(FALSE);
    VIDEO_Flush();
}

void gfx_begin_frame(void) {
    GX_SetViewport(0, 0, s_rmode->fbWidth, s_rmode->efbHeight, 0, 1);
    GX_InvVtxCache();
    GX_InvalidateTexAll();

    Mtx mv;
    guMtxIdentity(mv);
    guMtxTransApply(mv, mv, 0.0f, 0.0f, -5.0f);
    GX_LoadPosMtxImm(mv, GX_PNMTX0);
    GX_SetCurrentMtx(GX_PNMTX0);
}

void gfx_end_frame(void) {
    GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GX_SetColorUpdate(GX_TRUE);
    GX_SetAlphaUpdate(GX_TRUE);
    GX_CopyDisp(s_xfb[s_fb_idx], GX_TRUE);
    GX_DrawDone();

    VIDEO_SetNextFramebuffer(s_xfb[s_fb_idx]);
    VIDEO_Flush();
    VIDEO_WaitVSync();
    s_fb_idx ^= 1;
}

void gfx_fill_rect(f32 x, f32 y, f32 w, f32 h, GXColor c) {
    setup_solid_state();
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
        GX_Position3f32(x,     y,     0.0f); GX_Color4u8(c.r, c.g, c.b, c.a);
        GX_Position3f32(x + w, y,     0.0f); GX_Color4u8(c.r, c.g, c.b, c.a);
        GX_Position3f32(x + w, y + h, 0.0f); GX_Color4u8(c.r, c.g, c.b, c.a);
        GX_Position3f32(x,     y + h, 0.0f); GX_Color4u8(c.r, c.g, c.b, c.a);
    GX_End();
}

void gfx_grad_rect(f32 x, f32 y, f32 w, f32 h, GXColor top, GXColor bottom) {
    setup_solid_state();
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
        GX_Position3f32(x,     y,     0.0f); GX_Color4u8(top.r, top.g, top.b, top.a);
        GX_Position3f32(x + w, y,     0.0f); GX_Color4u8(top.r, top.g, top.b, top.a);
        GX_Position3f32(x + w, y + h, 0.0f); GX_Color4u8(bottom.r, bottom.g, bottom.b, bottom.a);
        GX_Position3f32(x,     y + h, 0.0f); GX_Color4u8(bottom.r, bottom.g, bottom.b, bottom.a);
    GX_End();
}

void gfx_outline_rect(f32 x, f32 y, f32 w, f32 h, f32 t, GXColor c) {
    gfx_fill_rect(x,         y,         w, t, c);
    gfx_fill_rect(x,         y + h - t, w, t, c);
    gfx_fill_rect(x,         y,         t, h, c);
    gfx_fill_rect(x + w - t, y,         t, h, c);
}

f32 gfx_text_width(f32 scale, const char *str) {
    if (!str) return 0.0f;
    return (f32)strlen(str) * 8.0f * scale;
}

void gfx_text(f32 x, f32 y, f32 scale, GXColor c, const char *str) {
    if (!str || !str[0]) return;
    int len = (int)strlen(str);
    setup_font_state();

    f32 cw = 8.0f * scale;
    f32 ch = 8.0f * scale;
    const f32 du = 8.0f / (f32)FONT_ATLAS_W;
    const f32 dv = 8.0f / (f32)FONT_ATLAS_H;

    GX_Begin(GX_QUADS, GX_VTXFMT0, (u16)(len * 4));
    for (int i = 0; i < len; i++) {
        unsigned char ch_code = (unsigned char)str[i];
        int g = (ch_code >= 32 && ch_code <= 126) ? (ch_code - 32) : 0;
        f32 u0 = (f32)(g % 16) * du;
        f32 v0 = (f32)(g / 16) * dv;
        f32 u1 = u0 + du;
        f32 v1 = v0 + dv;
        f32 px = x + (f32)i * cw;

        GX_Position3f32(px,      y,      0.0f); GX_Color4u8(c.r, c.g, c.b, c.a); GX_TexCoord2f32(u0, v0);
        GX_Position3f32(px + cw, y,      0.0f); GX_Color4u8(c.r, c.g, c.b, c.a); GX_TexCoord2f32(u1, v0);
        GX_Position3f32(px + cw, y + ch, 0.0f); GX_Color4u8(c.r, c.g, c.b, c.a); GX_TexCoord2f32(u1, v1);
        GX_Position3f32(px,      y + ch, 0.0f); GX_Color4u8(c.r, c.g, c.b, c.a); GX_TexCoord2f32(u0, v1);
    }
    GX_End();
}

void gfx_text_shadow(f32 x, f32 y, f32 scale, GXColor c, const char *str) {
    GXColor sh = RGBA(0, 0, 0, (c.a > 200) ? 200 : c.a);
    f32 off = (scale >= 1.5f) ? 2.0f : 1.0f;
    gfx_text(x + off, y + off, scale, sh, str);
    gfx_text(x, y, scale, c, str);
}

void gfx_text_clipped(f32 x, f32 y, f32 max_w, f32 scale, GXColor c, const char *str) {
    if (!str || !str[0]) return;
    int max_chars = (int)(max_w / (8.0f * scale));
    if (max_chars <= 0) return;

    int len = (int)strlen(str);
    if (len <= max_chars) {
        gfx_text_shadow(x, y, scale, c, str);
        return;
    }

    char tmp[128];
    if (max_chars >= (int)sizeof(tmp)) max_chars = (int)sizeof(tmp) - 1;
    if (max_chars > 2) {
        memcpy(tmp, str, max_chars - 2);
        tmp[max_chars - 2] = '.';
        tmp[max_chars - 1] = '.';
        tmp[max_chars] = '\0';
    } else {
        memcpy(tmp, str, max_chars);
        tmp[max_chars] = '\0';
    }
    gfx_text_shadow(x, y, scale, c, tmp);
}

void gfx_text_wrapped(f32 x, f32 y, f32 max_w, int max_lines, f32 scale, GXColor c, const char *str) {
    if (!str || !str[0] || max_lines <= 0) return;
    int max_chars = (int)(max_w / (8.0f * scale));
    if (max_chars <= 1) return;

    const char *p = str;
    f32 line_h = 10.0f * scale;

    for (int line = 0; line < max_lines && *p; line++) {
        while (*p == ' ') p++;
        if (!*p) break;

        int rem = (int)strlen(p);
        int take = rem;
        if (take > max_chars) {
            take = max_chars;
            // Try breaking at a space
            int sp = take;
            while (sp > max_chars / 2 && p[sp] != ' ') sp--;
            if (p[sp] == ' ') take = sp;
        }

        char buf[128];
        if (take >= (int)sizeof(buf)) take = (int)sizeof(buf) - 1;
        memcpy(buf, p, take);
        buf[take] = '\0';

        // If this is the last allowed line and more text remains, add "..."
        if (line == max_lines - 1 && p[take] != '\0' && take >= 3) {
            buf[take - 3] = '.';
            buf[take - 2] = '.';
            buf[take - 1] = '.';
        }

        gfx_text_shadow(x, y + (f32)line * line_h, scale, c, buf);
        p += take;
    }
}

void gfx_draw_yuv_quad(f32 x, f32 y, f32 w, f32 h,
                       GXTexObj *tex_y, GXTexObj *tex_cb, GXTexObj *tex_cr,
                       f32 u_max, f32 v_max) {
    // Load Y (TEXMAP0, full res), Cb (TEXMAP1, half res), Cr (TEXMAP2, half res)
    GX_LoadTexObj(tex_y,  GX_TEXMAP0);
    GX_LoadTexObj(tex_cb, GX_TEXMAP1);
    GX_LoadTexObj(tex_cr, GX_TEXMAP2);

    // Separate TEXCOORD slots per TEXMAP so GX scales UVs by each plane's exact dimensions!
    GX_SetNumChans(1);
    GX_SetNumTexGens(3);
    GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
    GX_SetTexCoordGen(GX_TEXCOORD1, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
    GX_SetTexCoordGen(GX_TEXCOORD2, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
    GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);

    // Unsigned-safe BT.601 studio-range YUV420p -> RGB in 7 GX TEV stages
    // (all a/b/c inputs stay in [0,1]; only d=CPREV holds signed 11-bit sums):
    //   R/2 = 0.5804*Y + 0.8000*Cr - 0.4353
    //   G/2 = 0.5804*Y - 0.4078*Cr - 0.1961*Cb + 0.2667
    //   B/2 = 0.5804*Y + 1.0000*Cb - 0.5373
    // Final stage scales by 2x and clamps RGB to [0,1].
    GX_SetTevKColor(GX_KCOLOR0, RGBA(148, 148, 148, 255)); // 0.5804 * Y
    GX_SetTevKColor(GX_KCOLOR1, RGBA(204,   0,   0, 255)); // +0.8000 * Cr -> R
    GX_SetTevKColor(GX_KCOLOR2, RGBA(  0, 104,   0, 255)); // -0.4078 * Cr -> G
    GX_SetTevKColor(GX_KCOLOR3, RGBA(  0,  50,   0, 255)); // -0.1961 * Cb -> G
    GX_SetTevColor(GX_TEVREG0,  RGBA(111,   0, 137, 255)); // -offset for R & B
    GX_SetTevColor(GX_TEVREG1,  RGBA(  0,  68,   0, 255)); // +offset for G

    GX_SetNumTevStages(7);

    // Stage 0: PREV = 0.5804 * Y
    GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLORNULL);
    GX_SetTevKColorSel(GX_TEVSTAGE0, GX_TEV_KCSEL_K0);
    GX_SetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_TEXC, GX_CC_KONST, GX_CC_ZERO);
    GX_SetTevColorOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
    GX_SetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO);
    GX_SetTevAlphaOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);

    // Stage 1: PREV.r += 0.8000 * Cr
    GX_SetTevOrder(GX_TEVSTAGE1, GX_TEXCOORD2, GX_TEXMAP2, GX_COLORNULL);
    GX_SetTevKColorSel(GX_TEVSTAGE1, GX_TEV_KCSEL_K1);
    GX_SetTevColorIn(GX_TEVSTAGE1, GX_CC_ZERO, GX_CC_TEXC, GX_CC_KONST, GX_CC_CPREV);
    GX_SetTevColorOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
    GX_SetTevAlphaIn(GX_TEVSTAGE1, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO);
    GX_SetTevAlphaOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);

    // Stage 2: PREV.g -= 0.4078 * Cr
    GX_SetTevOrder(GX_TEVSTAGE2, GX_TEXCOORD2, GX_TEXMAP2, GX_COLORNULL);
    GX_SetTevKColorSel(GX_TEVSTAGE2, GX_TEV_KCSEL_K2);
    GX_SetTevColorIn(GX_TEVSTAGE2, GX_CC_ZERO, GX_CC_TEXC, GX_CC_KONST, GX_CC_CPREV);
    GX_SetTevColorOp(GX_TEVSTAGE2, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
    GX_SetTevAlphaIn(GX_TEVSTAGE2, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO);
    GX_SetTevAlphaOp(GX_TEVSTAGE2, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);

    // Stage 3: PREV.b += 1.0000 * Cb (via vertex color RASC = (0, 0, 255, 255))
    GX_SetTevOrder(GX_TEVSTAGE3, GX_TEXCOORD1, GX_TEXMAP1, GX_COLOR0A0);
    GX_SetTevColorIn(GX_TEVSTAGE3, GX_CC_ZERO, GX_CC_TEXC, GX_CC_RASC, GX_CC_CPREV);
    GX_SetTevColorOp(GX_TEVSTAGE3, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
    GX_SetTevAlphaIn(GX_TEVSTAGE3, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO);
    GX_SetTevAlphaOp(GX_TEVSTAGE3, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);

    // Stage 4: PREV.g -= 0.1961 * Cb
    GX_SetTevOrder(GX_TEVSTAGE4, GX_TEXCOORD1, GX_TEXMAP1, GX_COLORNULL);
    GX_SetTevKColorSel(GX_TEVSTAGE4, GX_TEV_KCSEL_K3);
    GX_SetTevColorIn(GX_TEVSTAGE4, GX_CC_ZERO, GX_CC_TEXC, GX_CC_KONST, GX_CC_CPREV);
    GX_SetTevColorOp(GX_TEVSTAGE4, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
    GX_SetTevAlphaIn(GX_TEVSTAGE4, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO);
    GX_SetTevAlphaOp(GX_TEVSTAGE4, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);

    // Stage 5: PREV -= C0 ({111, 0, 137}/255)
    GX_SetTevOrder(GX_TEVSTAGE5, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
    GX_SetTevColorIn(GX_TEVSTAGE5, GX_CC_C0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_CPREV);
    GX_SetTevColorOp(GX_TEVSTAGE5, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
    GX_SetTevAlphaIn(GX_TEVSTAGE5, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO);
    GX_SetTevAlphaOp(GX_TEVSTAGE5, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);

    // Stage 6: PREV = clamp(2 * (PREV + C1 ({0, 68, 0}/255))), alpha = 1.0
    GX_SetTevOrder(GX_TEVSTAGE6, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLORNULL);
    GX_SetTevKAlphaSel(GX_TEVSTAGE6, GX_TEV_KASEL_1);
    GX_SetTevColorIn(GX_TEVSTAGE6, GX_CC_C1, GX_CC_ZERO, GX_CC_ZERO, GX_CC_CPREV);
    GX_SetTevColorOp(GX_TEVSTAGE6, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_2, GX_TRUE, GX_TEVPREV);
    GX_SetTevAlphaIn(GX_TEVSTAGE6, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_KONST);
    GX_SetTevAlphaOp(GX_TEVSTAGE6, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);

    GX_ClearVtxDesc();
    GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);

    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
        GX_Position3f32(x,     y,     0.0f); GX_Color4u8(0, 0, 255, 255); GX_TexCoord2f32(0.0f,  0.0f);
        GX_Position3f32(x + w, y,     0.0f); GX_Color4u8(0, 0, 255, 255); GX_TexCoord2f32(u_max, 0.0f);
        GX_Position3f32(x + w, y + h, 0.0f); GX_Color4u8(0, 0, 255, 255); GX_TexCoord2f32(u_max, v_max);
        GX_Position3f32(x,     y + h, 0.0f); GX_Color4u8(0, 0, 255, 255); GX_TexCoord2f32(0.0f,  v_max);
    GX_End();
}

void gfx_draw_tv_bars(f32 x, f32 y, f32 w, f32 h, u32 frame_num) {
    static const GXColor bars[7] = {
        {192, 192, 192, 255},
        {192, 192,   0, 255},
        {  0, 192, 192, 255},
        {  0, 192,   0, 255},
        {192,   0, 192, 255},
        {192,   0,   0, 255},
        {  0,   0, 192, 255}
    };
    f32 bw = w / 7.0f;
    f32 top_h = h * 0.72f;
    for (int i = 0; i < 7; i++) {
        gfx_fill_rect(x + i * bw, y, bw + 1.0f, top_h, bars[i]);
    }
    gfx_fill_rect(x, y + top_h, w, h - top_h, RGBA(18, 22, 36, 255));
    // Subtle moving scanline bar to show live tuning
    f32 scan_y = y + (f32)((frame_num * 3) % (u32)(h > 8.0f ? h : 8.0f));
    gfx_fill_rect(x, scan_y, w, 4.0f, RGBA(255, 255, 255, 45));
}

void gfx_banner(void *pixels,float x,float y,float w,float h) {
    GXTexObj t;
    GX_InitTexObj(&t,pixels,96,32,GX_TF_RGB5A3,GX_CLAMP,GX_CLAMP,GX_FALSE);
    setup_font_state();
    GX_LoadTexObj(&t,GX_TEXMAP0);
    GX_Begin(GX_QUADS,GX_VTXFMT0,4);
    for(int i=0;i<4;i++) {
        int u=i==1 || i==2,v=i>=2;
        GX_Position3f32(x+w*u,y+h*v,0); GX_Color4u8(255,255,255,255); GX_TexCoord2f32(u,v);
    }
    GX_End();
}

void gfx_cover(void *pixels,float x,float y,float w,float h,int orientation) {
    GXTexObj t;
    GX_InitTexObj(&t,pixels,160,224,GX_TF_RGB565,GX_CLAMP,GX_CLAMP,GX_FALSE);
    setup_font_state();
    GX_LoadTexObj(&t,GX_TEXMAP0);
    GX_Begin(GX_QUADS,GX_VTXFMT0,4);
    for(int i=0;i<4;i++) {
        int u=i==1 || i==2,v=i>=2;
        GX_Position3f32(x+w*u,y+h*v,0); GX_Color4u8(255,255,255,255); GX_TexCoord2f32(orientation==2?1-u:u,orientation?1-v:v);
    }
    GX_End();
}
void shelf_cover(u8 *data,int x,int y){
 GXTexObj tex;
 GX_InitTexObj(&tex,data,112,168,GX_TF_RGB565,GX_CLAMP,GX_CLAMP,GX_FALSE);
 GX_InitTexObjFilterMode(&tex,GX_LINEAR,GX_LINEAR);
 setup_font_state();
 GX_LoadTexObj(&tex,GX_TEXMAP0);
 GX_Begin(GX_QUADS,GX_VTXFMT0,4);
 for(int i=0;i<4;i++){
  int u=i==1||i==2,v=i>1;
  GX_Position3f32(x+112*u,y+168*v,0);
  GX_Color4u8(255,255,255,255);
  GX_TexCoord2f32(u,v);
 }
 GX_End();
}
