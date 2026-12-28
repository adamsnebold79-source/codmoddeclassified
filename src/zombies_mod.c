#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/modulemgr.h>
#include <stdint.h>
#include <taihen.h>

#include "../round_tally.h"

/* ---- Verified PCSE00097 (patch eboot.bin) offsets ---- */
#define OFF_FN_GET_HUD          0x006dfcu
#define OFF_FN_WAVE_MSG         0x026e28u
#define OFF_FN_HUD_SET_TEXT     0x03f6eeu
#define OFF_FN_HOSTILES_UPDATE  0x07e804u
#define OFF_FN_HOSTILES_RESET   0x07f2b4u
#define OFF_FN_FE_ELEM_ALPHA    0x249064u

/* Relocated MOVW/MOVT pairs inside HostilesMgr */
#define OFF_INS_HUD_MGR_MOVW    0x07ebeau /* r0 -> &g_hud_mgr (0x8192e02c) */
#define OFF_INS_PLAYER_MGR_MOVW 0x07e5bau /* r1 -> g_player_mgr (0x8207bda0) */

/* Display import (SceDisplayUser::sceDisplaySetFrameBuf) */
#define NID_LIB_DISPLAY_USER    0x4FAACD11u
#define NID_FN_SET_FRAMEBUF     0x7A410B64u

/* HostilesMgr offsets (verified from eboot_unlock / eboot_final_offsets) */
#define MGR_OFF_STATE           0x00000cu
#define MGR_OFF_ACTIVE_FLAG     0x0005ffu
#define MGR_OFF_SPAWNED         0x000900u
#define MGR_OFF_TOTAL_KILLS     0x000904u
#define MGR_OFF_WAVE_IDX        0x000908u /* 0-based: 0 = Round 1, 1 = Round 2 */
#define MGR_OFF_WAVE_TARGET     0x000910u
#define MGR_OFF_ALIVE           0x000944u
#define MGR_OFF_WAVE_KILLS      0x000948u

/* Player manager / player object offsets */
#define PMGR_OFF_LOCAL_IDX      0x0004d0u
#define PMGR_OFF_ARRAY          0x000040u
#define PMGR_ENTRY_STRIDE       0x000090u
#define PMGR_ENTRY_PTR          0x000008u

#define PLR_OFF_FLAGS           0x00033cu
#define PLR_OFF_VALID_PTR       0x000674u
#define PLR_OFF_CUR_WEP         0x000a90u
#define PLR_OFF_SLOT0_WEP       0x000b00u /* 0xafc + 4 */
#define PLR_OFF_SLOT1_WEP       0x000bc4u /* 0xafc + 0xc4 + 4 */

/* HUD offsets */
#define HUD_OFF_HOSTILES_ROOT   0x010658u
#define HUD_OFF_HOSTILES_WAVE   0x01077cu
#define HUD_OFF_HOSTILES_DESC   0x0109fcu

/* ---- Economy ---- */
#define START_POINTS            500
#define KILL_POINTS             100
#define ROUND_BONUS             250
#define BOX_COST                950

typedef void *(*fn_get_hud_t)(void *hud_mgr);
typedef void  (*fn_hud_set_text_t)(void *elem, const char *str, int a2, int localize);
typedef void  (*fn_fe_elem_alpha_t)(void *elem, float alpha);

enum {
    CHALK_PISTOL = 0,
    CHALK_SMG,
    CHALK_RIFLE,
    CHALK_SHOTGUN,
    CHALK_BOX
};

typedef struct {
    int32_t     id;
    const char *name;
    int32_t     cost;
    uint8_t     shape;
} WepEntry;

/* Verified kWeapon_ IDs (0..46) */
static const WepEntry g_wallbuys[] = {
    {  1, "ASP",      500,  CHALK_PISTOL  },
    { 12, "MP5K",     1000, CHALK_SMG     },
    { 14, "AK74U",    1200, CHALK_SMG     },
    {  8, "M16",      1200, CHALK_RIFLE   },
    { 16, "STAKEOUT", 1500, CHALK_SHOTGUN },
    { 17, "SPAS-12",  1500, CHALK_SHOTGUN },
    {  7, "GALIL",    1500, CHALK_RIFLE   },
    { 10, "AK-47",    1500, CHALK_RIFLE   },
};
#define NUM_WALLBUYS ((int)(sizeof(g_wallbuys) / sizeof(g_wallbuys[0])))

static const WepEntry g_box_pool[] = {
    {  6, "COMMANDO",        BOX_COST, CHALK_RIFLE   },
    {  7, "GALIL",           BOX_COST, CHALK_RIFLE   },
    { 10, "AK-47",           BOX_COST, CHALK_RIFLE   },
    { 11, "FAMAS",           BOX_COST, CHALK_RIFLE   },
    { 15, "PP90",            BOX_COST, CHALK_SMG     },
    { 17, "SPAS-12",         BOX_COST, CHALK_SHOTGUN },
    { 18, "STRIKER",         BOX_COST, CHALK_SHOTGUN },
    { 19, "RPK",             BOX_COST, CHALK_RIFLE   },
    { 20, "M60",             BOX_COST, CHALK_RIFLE   },
    { 21, "STONER63",        BOX_COST, CHALK_RIFLE   },
    { 22, "L96A1",           BOX_COST, CHALK_RIFLE   },
    { 23, "DRAGUNOV",        BOX_COST, CHALK_RIFLE   },
    { 25, "CHINA LAKE",      BOX_COST, CHALK_SHOTGUN },
    { 26, "RPG",             BOX_COST, CHALK_RIFLE   },
    { 28, "BALLISTIC KNIFE", BOX_COST, CHALK_PISTOL  },
    { 30, "CROSSBOW",        BOX_COST, CHALK_SMG     },
};
#define NUM_BOX_POOL ((int)(sizeof(g_box_pool) / sizeof(g_box_pool[0])))

/* 24x9 chalk silhouettes (bit 23 = left, bit 0 = right) */
static const uint32_t g_chalk_shapes[4][9] = {
    /* CHALK_PISTOL */
    {
        0x000000u, 0x00FFC0u, 0x00FFF0u, 0x00FF80u,
        0x00EC00u, 0x01C000u, 0x01C000u, 0x038000u, 0x000000u
    },
    /* CHALK_SMG */
    {
        0x000000u, 0x004400u, 0x3FFFE0u, 0x7FFF80u,
        0x632600u, 0x060600u, 0x0C0700u, 0x000300u, 0x000000u
    },
    /* CHALK_RIFLE */
    {
        0x000000u, 0x00F020u, 0xFFFFFCu, 0xFFFF80u,
        0xC33600u, 0x060600u, 0x0C0E00u, 0x000C00u, 0x000000u
    },
    /* CHALK_SHOTGUN */
    {
        0x000000u, 0x000000u, 0x0FFFFEu, 0x7FFFC0u,
        0xFC0F00u, 0xE00000u, 0x000000u, 0x000000u, 0x000000u
    }
};

/* 5x7 font: 0-9 (0..9), A-Z (10..35), ':' (36), '-' (37), '/' (38), '?' (39), '+' (40), '.' (41) */
static const uint8_t g_font_5x7[42][7] = {
    { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E }, /* 0 */
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* 1 */
    { 0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F }, /* 2 */
    { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E }, /* 3 */
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 }, /* 4 */
    { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E }, /* 5 */
    { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E }, /* 6 */
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 }, /* 7 */
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E }, /* 8 */
    { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C }, /* 9 */
    { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, /* A */
    { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E }, /* B */
    { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E }, /* C */
    { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C }, /* D */
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F }, /* E */
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 }, /* F */
    { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F }, /* G */
    { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, /* H */
    { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* I */
    { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C }, /* J */
    { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 }, /* K */
    { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F }, /* L */
    { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 }, /* M */
    { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 }, /* N */
    { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, /* O */
    { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 }, /* P */
    { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D }, /* Q */
    { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 }, /* R */
    { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E }, /* S */
    { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 }, /* T */
    { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, /* U */
    { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 }, /* V */
    { 0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11 }, /* W */
    { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 }, /* X */
    { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 }, /* Y */
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F }, /* Z */
    { 0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00 }, /* : */
    { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 }, /* - */
    { 0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10 }, /* / */
    { 0x0E, 0x11, 0x02, 0x04, 0x04, 0x00, 0x04 }, /* ? */
    { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 }, /* + */
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C }, /* . */
};

static uintptr_t          g_seg0 = 0;
static void             **g_hud_mgr_slot = 0;
static uint8_t           *g_player_mgr = 0;
static int32_t            g_addrs_ready = 0;

static fn_get_hud_t       g_get_hud = 0;
static fn_hud_set_text_t  g_hud_set_text = 0;
static fn_fe_elem_alpha_t g_fe_elem_alpha = 0;

static SceUID             g_hook_uid[4] = { -1, -1, -1, -1 };
static tai_hook_ref_t     g_ref_update;
static tai_hook_ref_t     g_ref_reset;
static tai_hook_ref_t     g_ref_wave_msg;
static tai_hook_ref_t     g_ref_set_fb;

/* Render-shared state */
static volatile int32_t   g_in_hostiles = 0;
static volatile int32_t   g_update_watchdog = 0;
static volatile int32_t   g_display_round = 1;
static volatile uint32_t  g_round_pulse = 0;
static uint32_t           g_tally_color = 0xFF14189Cu;

static volatile int32_t   g_chalk_ticks = 0;
static volatile int32_t   g_chalk_shape = CHALK_SMG;
static char               g_chalk_label[48] = "";

static volatile int32_t   g_debug_hud = 0;
static char               g_dbg_line1[64] = "";
static char               g_dbg_line2[64] = "";

/* Gameplay state */
static int32_t            g_points = START_POINTS;
static int32_t            g_match_active = 0;
static int32_t            g_match_reset_seen = 0;
static int32_t            g_prev_wave_idx = 0;
static int32_t            g_prev_total_kills = 0;
static int32_t            g_hud_dirty = 1;
static uint32_t           g_tick = 0;
static int32_t            g_banner_ticks = 0;
static uint32_t           g_prev_btn = 0;
static uint32_t           g_rng = 0x51A7C39Du;
static char               g_banner[64] = "";

static int32_t            g_wb_idx = 1; /* default MP5K */
static int32_t            g_box_ticks = 0;
static int32_t            g_box_result_idx = 0;

static uint32_t next_rng(void) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng;
}

static int glyph_index(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return 10 + (c - 'A');
    if (c >= 'a' && c <= 'z') return 10 + (c - 'a');
    if (c == ':') return 36;
    if (c == '-') return 37;
    if (c == '/') return 38;
    if (c == '?') return 39;
    if (c == '+') return 40;
    if (c == '.') return 41;
    return -1;
}

static uint32_t sample_tally_color(void) {
    uint32_t best = 0xFF14189Cu;
    uint32_t best_score = 0;
    for (int i = 0; i < TALLY_W * TALLY_H; i++) {
        uint32_t p = g_tally_abgr[i];
        uint32_t a = (p >> 24) & 0xFFu;
        uint32_t r = p & 0xFFu;
        uint32_t g = (p >> 8) & 0xFFu;
        uint32_t b = (p >> 16) & 0xFFu;
        if (a > 220u && r > g + 30u && r > b + 30u) {
            uint32_t score = r - ((g + b) >> 1);
            if (score > best_score) {
                best_score = score;
                best = 0xFF000000u | (b << 16) | (g << 8) | r;
            }
        }
    }
    return best;
}

static inline uint32_t blend_abgr(uint32_t dst, uint32_t src, uint32_t boost) {
    uint32_t sa = (src >> 24) & 0xFFu;
    if (sa == 0u) return dst;
    uint32_t sr = src & 0xFFu;
    uint32_t sg = (src >> 8) & 0xFFu;
    uint32_t sb = (src >> 16) & 0xFFu;
    if (boost > 0u) {
        sr = (sr + boost > 255u) ? 255u : (sr + boost);
        sg = (sg + (boost >> 2) > 255u) ? 255u : (sg + (boost >> 2));
    }
    if (sa >= 254u) return 0xFF000000u | (sb << 16) | (sg << 8) | sr;
    uint32_t inv = 255u - sa;
    uint32_t dr = dst & 0xFFu;
    uint32_t dg = (dst >> 8) & 0xFFu;
    uint32_t db = (dst >> 16) & 0xFFu;
    uint32_t rr = (sr * sa + dr * inv) / 255u;
    uint32_t rg = (sg * sa + dg * inv) / 255u;
    uint32_t rb = (sb * sa + db * inv) / 255u;
    return 0xFF000000u | (rb << 16) | (rg << 8) | rr;
}

static inline void put_px(uint32_t *base, int pitch, int w, int h,
                          int x, int y, uint32_t col, uint32_t boost) {
    if (x >= 0 && x < w && y >= 0 && y < h) {
        uint32_t *p = &base[y * pitch + x];
        *p = blend_abgr(*p, col, boost);
    }
}

static void draw_rect_alpha(uint32_t *base, int pitch, int w, int h,
                            int x0, int y0, int rw, int rh, uint32_t col) {
    for (int y = y0; y < y0 + rh; y++) {
        if (y < 0 || y >= h) continue;
        uint32_t *row = base + y * pitch;
        for (int x = x0; x < x0 + rw; x++) {
            if (x >= 0 && x < w) {
                row[x] = blend_abgr(row[x], col, 0u);
            }
        }
    }
}

static void draw_tally_sprite(uint32_t *base, int pitch, int fb_w, int fb_h,
                              int dx, int dy, int dw, int dh, uint32_t boost) {
    for (int y = 0; y < dh; y++) {
        int py = dy + y;
        if (py < 0 || py >= fb_h) continue;
        int sy = (y * TALLY_H) / dh;
        uint32_t *row = base + py * pitch;
        for (int x = 0; x < dw; x++) {
            int px = dx + x;
            if (px < 0 || px >= fb_w) continue;
            int sx = (x * TALLY_W) / dw;
            uint32_t sp = g_tally_abgr[sy * TALLY_W + sx];
            if ((sp >> 24) != 0u) {
                row[px] = blend_abgr(row[px], sp, boost);
            }
        }
    }
}

static void draw_tally_slash(uint32_t *base, int pitch, int fb_w, int fb_h,
                             int x0, int y0, int x1, int y1, int thick, uint32_t boost) {
    int steps = x1 - x0;
    if (steps <= 0) return;
    int half = thick / 2;
    uint32_t shadow = 0xD20A0202u;
    for (int pass = 0; pass < 2; pass++) {
        int ox = (pass == 0) ? 2 : 0;
        int oy = (pass == 0) ? 2 : 0;
        uint32_t col = (pass == 0) ? shadow : g_tally_color;
        uint32_t b = (pass == 0) ? 0u : boost;
        for (int t = 0; t <= steps; t++) {
            int cx = x0 + t;
            int cy = y0 + ((y1 - y0) * t) / steps;
            int jit = (((t * 19) ^ (cy * 7)) & 3) == 0 ? 1 : 0;
            for (int d = -half; d <= half + jit; d++) {
                put_px(base, pitch, fb_w, fb_h, cx + ox, cy + d + oy, col, b);
            }
        }
    }
}

static void draw_group5(uint32_t *base, int pitch, int fb_w, int fb_h,
                        int gx, int gy, int dw, int dh, int stride, uint32_t boost) {
    static const int8_t yoff[4] = { 0, -2, 1, -1 };
    for (int i = 0; i < 4; i++) {
        draw_tally_sprite(base, pitch, fb_w, fb_h,
                          gx + i * stride, gy + yoff[i], dw, dh, boost);
    }
    int slash_thick = (dw / 2) + 1;
    if (slash_thick < 4) slash_thick = 4;
    draw_tally_slash(base, pitch, fb_w, fb_h,
                     gx - 2, gy + dh - (dh / 6),
                     gx + 3 * stride + dw + 2, gy + (dh / 6),
                     slash_thick, boost);
}

static void draw_glyph(uint32_t *base, int pitch, int fb_w, int fb_h,
                       int x0, int y0, int gi, int scale, uint32_t col, uint32_t boost, int jag_on) {
    if (gi < 0 || gi >= 42) return;
    for (int ry = 0; ry < 7; ry++) {
        uint8_t bits = g_font_5x7[gi][ry];
        for (int rx = 0; rx < 5; rx++) {
            if ((bits & (1u << (4 - rx))) == 0u) continue;
            int jag = (jag_on && (((ry * 11 + rx * 7) & 3) == 0)) ? 1 : 0;
            for (int sy = 0; sy < scale; sy++) {
                for (int sx = 0; sx < scale + jag; sx++) {
                    put_px(base, pitch, fb_w, fb_h,
                           x0 + rx * scale + sx,
                           y0 + ry * scale + sy, col, boost);
                }
            }
        }
    }
}

static void draw_text_line(uint32_t *base, int pitch, int fb_w, int fb_h,
                           int x0, int y0, const char *str, int scale, uint32_t col) {
    int step = scale * 6;
    uint32_t shadow = 0xC8000000u;
    for (int i = 0; str[i]; i++) {
        int gi = glyph_index(str[i]);
        if (gi < 0) continue;
        draw_glyph(base, pitch, fb_w, fb_h, x0 + i * step + 1, y0 + 1, gi, scale, shadow, 0u, 0);
        draw_glyph(base, pitch, fb_w, fb_h, x0 + i * step, y0, gi, scale, col, 0u, 0);
    }
}

static int text_len_chars(const char *s) {
    int n = 0;
    while (s[n] && n < 63) n++;
    return n;
}

static void draw_chalk_overlay(uint32_t *base, int pitch, int fb_w, int fb_h,
                               int shape, const char *label, int ticks_left) {
    /* Subtle chalk fade-out on last 20 frames */
    uint32_t alpha_scale = (ticks_left < 20) ? (uint32_t)(ticks_left * 12) : 235u;
    uint32_t chalk_col = (alpha_scale << 24) | 0x00F2F4F8u;
    uint32_t box_col   = ((alpha_scale * 2u / 3u) << 24) | 0x00C8F4FFu;
    uint32_t bg_col    = (((alpha_scale * 4u) / 9u) << 24) | 0x000A0A0Cu;
    uint32_t shadow    = ((alpha_scale / 2u) << 24) | 0x00050505u;

    int ps = (fb_h >= 480) ? 4 : 3; /* silhouette pixel scale */
    int sw = 24 * ps;
    int sh = 9 * ps;
    int cx = fb_w / 2;
    int y_top = fb_h - (fb_h / 4) - sh;

    int tscale = (fb_h >= 480) ? 2 : 1;
    int tlen = text_len_chars(label);
    int tw = tlen * (tscale * 6);
    int box_w = (sw > tw ? sw : tw) + 28;
    int box_h = sh + (tscale * 7) + 26;
    int bx = cx - box_w / 2;
    int by = y_top - 10;

    draw_rect_alpha(base, pitch, fb_w, fb_h, bx, by, box_w, box_h, bg_col);
    draw_rect_alpha(base, pitch, fb_w, fb_h, bx, by, box_w, 2, box_col);
    draw_rect_alpha(base, pitch, fb_w, fb_h, bx, by + box_h - 2, box_w, 2, box_col);

    int gx = cx - sw / 2;
    int gy = by + 8;

    if (shape == CHALK_BOX) {
        int qscale = (fb_h >= 480) ? 4 : 3;
        int qx = cx - (5 * qscale) / 2;
        int qy = gy + (sh - 7 * qscale) / 2;
        draw_glyph(base, pitch, fb_w, fb_h, qx + 2, qy + 2, 39, qscale, shadow, 0u, 1);
        draw_glyph(base, pitch, fb_w, fb_h, qx, qy, 39, qscale, chalk_col, 0u, 1);
    } else if (shape >= 0 && shape < 4) {
        for (int ry = 0; ry < 9; ry++) {
            uint32_t bits = g_chalk_shapes[shape][ry];
            for (int rx = 0; rx < 24; rx++) {
                if ((bits & (1u << (23 - rx))) == 0u) continue;
                for (int sy = 0; sy < ps; sy++) {
                    for (int sx = 0; sx < ps; sx++) {
                        int px = gx + rx * ps + sx;
                        int py = gy + ry * ps + sy;
                        /* Light chalk stipple texture */
                        uint32_t h = (uint32_t)((px * 73u) ^ (py * 151u));
                        uint32_t a = alpha_scale;
                        if ((h & 7u) == 0u) a = (a * 3u) / 5u;
                        uint32_t c = (a << 24) | 0x00F2F4F8u;
                        put_px(base, pitch, fb_w, fb_h, px + 2, py + 2, shadow, 0u);
                        put_px(base, pitch, fb_w, fb_h, px, py, c, 0u);
                    }
                }
            }
        }
    }

    if (tlen > 0) {
        int tx = cx - tw / 2;
        int ty = gy + sh + 6;
        draw_text_line(base, pitch, fb_w, fb_h, tx, ty, label, tscale, chalk_col);
    }
}

static int hook_set_framebuf(const SceDisplayFrameBuf *pParam, int sync) {
    int32_t wd = g_update_watchdog;
    if (wd > 0) {
        g_update_watchdog = wd - 1;
    }

    if (g_in_hostiles && wd > 0 && pParam && pParam->base && pParam->pixelformat == 0 &&
        pParam->width >= 200u && pParam->height >= 120u &&
        pParam->pitch >= pParam->width && pParam->pitch <= 2048u) {

        uint32_t *base = (uint32_t *)pParam->base;
        int pitch = (int)pParam->pitch;
        int fb_w = (int)pParam->width;
        int fb_h = (int)pParam->height;

        int dh = (fb_h >= 480) ? TALLY_H : (TALLY_H * fb_h) / 544;
        if (dh < 40) dh = 40;
        int dw = (TALLY_W * dh) / TALLY_H;
        if (dw < 8) dw = 8;
        int gap = (dw / 3) + 3;
        int stride = dw + gap;

        int base_x = fb_w / 32;
        int base_y = fb_h - dh - (fb_h / 28);
        if (base_y < 4) base_y = 4;

        uint32_t pulse = g_round_pulse;
        uint32_t boost = 0u;
        if (pulse > 0u) {
            boost = (pulse > 60u) ? 90u : (pulse * 3u) / 2u;
            g_round_pulse = pulse - 1u;
        }

        int round = g_display_round;
        if (round < 1) round = 1;

        static const int8_t yoff[4] = { 0, -2, 1, -1 };
        if (round <= 4) {
            for (int i = 0; i < round; i++) {
                draw_tally_sprite(base, pitch, fb_w, fb_h,
                                  base_x + i * stride, base_y + yoff[i], dw, dh, boost);
            }
        } else if (round == 5) {
            draw_group5(base, pitch, fb_w, fb_h, base_x, base_y, dw, dh, stride, boost);
        } else if (round <= 9) {
            draw_group5(base, pitch, fb_w, fb_h, base_x, base_y, dw, dh, stride, boost);
            int gx2 = base_x + 4 * stride + gap * 2;
            for (int i = 0; i < (round - 5); i++) {
                draw_tally_sprite(base, pitch, fb_w, fb_h,
                                  gx2 + i * stride, base_y + yoff[i], dw, dh, boost);
            }
        } else if (round == 10) {
            draw_group5(base, pitch, fb_w, fb_h, base_x, base_y, dw, dh, stride, boost);
            int gx2 = base_x + 4 * stride + gap * 2;
            draw_group5(base, pitch, fb_w, fb_h, gx2, base_y, dw, dh, stride, boost);
        } else {
            char num[12];
            sceClibSnprintf(num, sizeof(num), "%d", round);
            int scale = dh / 8;
            if (scale < 5) scale = 5;
            int step = scale * 6 + 2;
            for (int i = 0; num[i]; i++) {
                int gi = num[i] - '0';
                draw_glyph(base, pitch, fb_w, fb_h,
                           base_x + i * step + 2, base_y + (dh - scale * 7) / 2 + 2,
                           gi, scale, 0xDC080202u, 0u, 1);
                draw_glyph(base, pitch, fb_w, fb_h,
                           base_x + i * step, base_y + (dh - scale * 7) / 2,
                           gi, scale, g_tally_color, boost, 1);
            }
        }

        int32_t ct = g_chalk_ticks;
        if (ct > 0) {
            draw_chalk_overlay(base, pitch, fb_w, fb_h, g_chalk_shape, g_chalk_label, ct);
            g_chalk_ticks = ct - 1;
        }

        if (g_debug_hud) {
            int ds = (fb_h >= 480) ? 2 : 1;
            draw_rect_alpha(base, pitch, fb_w, fb_h, 8, 8, fb_w - 16, ds * 18 + 10, 0xAA080A0Cu);
            draw_text_line(base, pitch, fb_w, fb_h, 14, 12, g_dbg_line1, ds, 0xFFE8F8FFu);
            draw_text_line(base, pitch, fb_w, fb_h, 14, 14 + ds * 8, g_dbg_line2, ds, 0xFFB8FFD8u);
        }

        __sync_synchronize();
    }
    return TAI_CONTINUE(int, g_ref_set_fb, pParam, sync);
}

static uint32_t dec_mov16(uint16_t h0, uint16_t h1) {
    return ((uint32_t)(h0 & 0xFu) << 12) |
           (((uint32_t)(h0 >> 10) & 1u) << 11) |
           (((uint32_t)(h1 >> 12) & 7u) << 8) |
           (uint32_t)(h1 & 0xFFu);
}

static uintptr_t decode_movw_movt(uintptr_t addr, uint32_t expected_rd) {
    const uint16_t *p = (const uint16_t *)addr;
    uint16_t h0 = p[0], h1 = p[1], h2 = p[2], h3 = p[3];
    if ((h0 & 0xFBF0u) != 0xF240u || (h1 & 0x8000u) != 0u || ((h1 >> 8) & 0xFu) != expected_rd ||
        (h2 & 0xFBF0u) != 0xF2C0u || (h3 & 0x8000u) != 0u || ((h3 >> 8) & 0xFu) != expected_rd) {
        return 0;
    }
    return ((uintptr_t)dec_mov16(h2, h3) << 16) | (uintptr_t)dec_mov16(h0, h1);
}

static void resolve_game_addrs(void *mgr) {
    if (g_addrs_ready != 0 || !mgr) return;

    uint32_t *vt = *(uint32_t **)mgr;
    if (!vt) return;

    uintptr_t fn_upd = (uintptr_t)(vt[3] & ~1u);
    uintptr_t fn_rst = (uintptr_t)(vt[5] & ~1u);
    if ((fn_rst - fn_upd) != (OFF_FN_HOSTILES_RESET - OFF_FN_HOSTILES_UPDATE)) {
        g_addrs_ready = -1;
        return;
    }

    g_seg0 = fn_upd - OFF_FN_HOSTILES_UPDATE;
    uintptr_t hud_slot = decode_movw_movt(g_seg0 + OFF_INS_HUD_MGR_MOVW, 0u);
    uintptr_t plr_mgr  = decode_movw_movt(g_seg0 + OFF_INS_PLAYER_MGR_MOVW, 1u);
    if (!hud_slot || !plr_mgr) {
        g_addrs_ready = -1;
        return;
    }

    g_hud_mgr_slot  = (void **)hud_slot;
    g_player_mgr    = (uint8_t *)plr_mgr;
    g_get_hud       = (fn_get_hud_t)(g_seg0 + OFF_FN_GET_HUD + 1u);
    g_hud_set_text  = (fn_hud_set_text_t)(g_seg0 + OFF_FN_HUD_SET_TEXT + 1u);
    g_fe_elem_alpha = (fn_fe_elem_alpha_t)(g_seg0 + OFF_FN_FE_ELEM_ALPHA + 1u);
    g_addrs_ready   = 1;
}

static void *get_local_player(void) {
    if (!g_player_mgr) return 0;
    uint32_t idx = *(const volatile uint32_t *)(g_player_mgr + PMGR_OFF_LOCAL_IDX);
    if (idx >= 8u) return 0;
    const uint8_t *entry = g_player_mgr + PMGR_OFF_ARRAY + (idx * PMGR_ENTRY_STRIDE);
    return *(void *const *)(entry + PMGR_ENTRY_PTR);
}

static int is_player_valid(void *player) {
    if (!player) return 0;
    const uint8_t *p = (const uint8_t *)player;
    uint32_t flags = *(const volatile uint32_t *)(p + PLR_OFF_FLAGS);
    if ((flags & 1u) == 0u) return 0;
    if (*(void *const *)(p + PLR_OFF_VALID_PTR) == 0) return 0;
    return 1;
}

static int try_grant_weapon(int32_t wep_id) {
    void *player = get_local_player();
    if (!player) return 0;
    uint8_t *p = (uint8_t *)player;
    uint32_t flags = *(const volatile uint32_t *)(p + PLR_OFF_FLAGS);
    if ((flags & 0x20u) == 0u) return 0;

    volatile int32_t *slot0 = (volatile int32_t *)(p + PLR_OFF_SLOT0_WEP);
    int32_t old_id = *slot0;
    if (old_id < 0 || old_id >= 47) return 0;

    *slot0 = wep_id;
    return 1;
}

static void set_banner(const char *text, int ticks) {
    sceClibSnprintf(g_banner, sizeof(g_banner), "%s", text);
    g_banner_ticks = ticks;
    g_hud_dirty = 1;
}

static void show_chalk(int shape, const char *label, int frames) {
    sceClibSnprintf(g_chalk_label, sizeof(g_chalk_label), "%s", label);
    g_chalk_shape = shape;
    g_chalk_ticks = frames;
}

static void add_points(int32_t delta, const char *label) {
    g_points += delta;
    if (g_points < 0) g_points = 0;
    if (label && label[0]) {
        set_banner(label, 90);
    } else {
        g_hud_dirty = 1;
    }
}

static void render_hud_now(void *hud) {
    if (!hud || !g_hud_set_text || !g_fe_elem_alpha) return;

    char line1[64];
    sceClibSnprintf(line1, sizeof(line1), "%d PTS", g_points);

    uint8_t *h = (uint8_t *)hud;
    g_hud_set_text(h + HUD_OFF_HOSTILES_WAVE, line1, 0, 0);
    g_hud_set_text(h + HUD_OFF_HOSTILES_DESC, (g_banner_ticks > 0) ? g_banner : "", 0, 0);
    g_fe_elem_alpha(h + HUD_OFF_HOSTILES_ROOT, 100.0f);
    g_fe_elem_alpha(h + HUD_OFF_HOSTILES_WAVE, 100.0f);
    g_fe_elem_alpha(h + HUD_OFF_HOSTILES_DESC, 100.0f);
    g_hud_dirty = 0;
}

static void update_debug_strings(void *mgr, void *player) {
    const uint8_t *m = (const uint8_t *)mgr;
    int32_t st  = *(const volatile int32_t *)(m + MGR_OFF_STATE);
    int32_t fl  = (int32_t)(*(const volatile uint8_t *)(m + MGR_OFF_ACTIVE_FLAG));
    int32_t w   = *(const volatile int32_t *)(m + MGR_OFF_WAVE_IDX);
    int32_t tk  = *(const volatile int32_t *)(m + MGR_OFF_TOTAL_KILLS);
    int32_t wk  = *(const volatile int32_t *)(m + MGR_OFF_WAVE_KILLS);
    int32_t wt  = *(const volatile int32_t *)(m + MGR_OFF_WAVE_TARGET);
    int32_t alv = *(const volatile int32_t *)(m + MGR_OFF_ALIVE);

    sceClibSnprintf(g_dbg_line1, sizeof(g_dbg_line1),
                    "ST:%d F:%d W:%d R:%d K:%d WK:%d/%d A:%d",
                    (int)st, (int)fl, (int)w, (int)g_display_round,
                    (int)tk, (int)wk, (int)wt, (int)alv);

    if (player) {
        const uint8_t *p = (const uint8_t *)player;
        uint32_t pf = *(const volatile uint32_t *)(p + PLR_OFF_FLAGS);
        int32_t a90 = *(const volatile int32_t *)(p + PLR_OFF_CUR_WEP);
        int32_t s0  = *(const volatile int32_t *)(p + PLR_OFF_SLOT0_WEP);
        int32_t s1  = *(const volatile int32_t *)(p + PLR_OFF_SLOT1_WEP);
        sceClibSnprintf(g_dbg_line2, sizeof(g_dbg_line2),
                        "FLG:%02X A90:%d S0:%d S1:%d PTS:%d",
                        (unsigned)(pf & 0xFFu), (int)a90, (int)s0, (int)s1, (int)g_points);
    } else {
        sceClibSnprintf(g_dbg_line2, sizeof(g_dbg_line2), "PLR:NULL AR:%d PTS:%d",
                        (int)g_addrs_ready, (int)g_points);
    }
}

static void hook_hostiles_reset(void *mgr) {
    TAI_CONTINUE(void, g_ref_reset, mgr);
    resolve_game_addrs(mgr);
    /* Do NOT force g_in_hostiles=1 or wipe g_points here: reset fires during boot/menus */
    g_in_hostiles = 0;
    g_update_watchdog = 0;
    g_chalk_ticks = 0;
    g_box_ticks = 0;
    g_match_reset_seen = 1;
}

static void hook_wave_msg(void *hud, int wave_idx) {
    TAI_CONTINUE(void, g_ref_wave_msg, hud, wave_idx);
    if (!g_in_hostiles) return;

    int32_t new_round = wave_idx + 1; /* 0-based wave_idx -> 1-based Round */
    if (new_round < 1) new_round = 1;
    if (new_round > g_display_round) {
        g_display_round = new_round;
        g_round_pulse = 80u;
    }
    if (wave_idx > g_prev_wave_idx && g_match_active) {
        char b[64];
        sceClibSnprintf(b, sizeof(b), "ROUND %d  +%d PTS", (int)new_round, ROUND_BONUS);
        g_prev_wave_idx = wave_idx;
        add_points(ROUND_BONUS, b);
    }
    render_hud_now(hud);
}

static void handle_controls(void) {
    SceCtrlData pad;
    if (sceCtrlPeekBufferPositive(0, &pad, 1) < 0) return;

    uint32_t btn = pad.buttons;
    uint32_t pressed = btn & ~g_prev_btn;
    g_prev_btn = btn;

    /* SELECT + D-Pad Up: toggle live on-screen debug strip */
    if ((btn & SCE_CTRL_SELECT) && (pressed & SCE_CTRL_UP)) {
        g_debug_hud = g_debug_hud ? 0 : 1;
        return;
    }

    /* R + D-Pad Left: cycle wall-buy chalk outline */
    if ((btn & SCE_CTRL_RTRIGGER) && (pressed & SCE_CTRL_LEFT)) {
        g_wb_idx = (g_wb_idx + 1) % NUM_WALLBUYS;
        const WepEntry *w = &g_wallbuys[g_wb_idx];
        char lbl[48];
        sceClibSnprintf(lbl, sizeof(lbl), "%s - %d PTS", w->name, (int)w->cost);
        show_chalk(w->shape, lbl, 180);
    }

    /* R + D-Pad Right: buy shown wall weapon */
    if ((btn & SCE_CTRL_RTRIGGER) && (pressed & SCE_CTRL_RIGHT)) {
        const WepEntry *w = &g_wallbuys[g_wb_idx];
        char lbl[48];
        if (g_points < w->cost) {
            sceClibSnprintf(lbl, sizeof(lbl), "NEED %d PTS", (int)w->cost);
            show_chalk(w->shape, lbl, 90);
        } else {
            int ok = try_grant_weapon(w->id);
            add_points(-w->cost, ok ? w->name : "BOUGHT (CHECK S0)");
            sceClibSnprintf(lbl, sizeof(lbl), "%s %s", w->name, ok ? "EQUIPPED" : "STAGED");
            show_chalk(w->shape, lbl, 120);
        }
    }

    /* R + D-Pad Down: 950 PTS Mystery Box roll */
    if ((btn & SCE_CTRL_RTRIGGER) && (pressed & SCE_CTRL_DOWN) && g_box_ticks == 0) {
        if (g_points < BOX_COST) {
            show_chalk(CHALK_BOX, "NEED 950 PTS", 90);
        } else {
            g_rng ^= pad.timeStamp ^ (g_tick << 5);
            g_box_result_idx = (int)(next_rng() % NUM_BOX_POOL);
            g_box_ticks = 64;
            add_points(-BOX_COST, "");
            show_chalk(CHALK_BOX, "ROLLING...", 90);
        }
    }
}

static void hook_hostiles_update(void *mgr) {
    TAI_CONTINUE(void, g_ref_update, mgr);
    resolve_game_addrs(mgr);

    uint8_t *m = (uint8_t *)mgr;
    int32_t state = *(const volatile int32_t *)(m + MGR_OFF_STATE);
    uint8_t active_flag = *(const volatile uint8_t *)(m + MGR_OFF_ACTIVE_FLAG);
    void *player = get_local_player();

    int active_now = (g_addrs_ready == 1) &&
                     ((state == 1) || (state == 2 && active_flag != 0u)) &&
                     is_player_valid(player);

    if (!active_now) {
        g_in_hostiles = 0;
        g_update_watchdog = 0;
        if (state <= 0 || state > 2) {
            g_match_active = 0;
            g_chalk_ticks = 0;
            g_box_ticks = 0;
        }
        return;
    }

    g_in_hostiles = 1;
    g_update_watchdog = 30;
    g_tick++;

    int32_t wave_idx    = *(const volatile int32_t *)(m + MGR_OFF_WAVE_IDX);
    int32_t total_kills = *(const volatile int32_t *)(m + MGR_OFF_TOTAL_KILLS);
    if (wave_idx < 0 || wave_idx > 999) wave_idx = 0;
    if (total_kills < 0) total_kills = 0;

    /* Reset points ONLY on a genuine fresh match (wave 0 + kills 0) */
    int fresh_restart = (wave_idx == 0 && total_kills == 0) &&
                        (g_match_reset_seen || g_prev_wave_idx > 0 || g_prev_total_kills > 0);
    if (!g_match_active || fresh_restart) {
        if (!g_match_active && !fresh_restart && g_points < START_POINTS) {
            g_points = START_POINTS;
        }
        if (fresh_restart) {
            g_points = START_POINTS;
        }
        g_match_active = 1;
        g_match_reset_seen = 0;
        g_prev_wave_idx = wave_idx;
        g_prev_total_kills = total_kills;
        g_display_round = wave_idx + 1;
        g_round_pulse = 80u;
        g_hud_dirty = 1;
    } else {
        /* Automatic kill points from verified HostilesMgr +0x904 counter */
        if (total_kills > g_prev_total_kills) {
            int32_t dk = total_kills - g_prev_total_kills;
            if (dk <= 10) {
                char b[32];
                sceClibSnprintf(b, sizeof(b), "+%d", (int)(dk * KILL_POINTS));
                add_points(dk * KILL_POINTS, b);
            }
        }
        g_prev_total_kills = total_kills;

        /* Round advancement (0-based wave_idx -> 1-based Round) */
        int32_t cur_round = wave_idx + 1;
        if (wave_idx > g_prev_wave_idx) {
            g_prev_wave_idx = wave_idx;
            g_display_round = cur_round;
            g_round_pulse = 80u;
            char b[64];
            sceClibSnprintf(b, sizeof(b), "ROUND %d  +%d PTS", (int)cur_round, ROUND_BONUS);
            add_points(ROUND_BONUS, b);
        } else if (cur_round > g_display_round) {
            g_display_round = cur_round;
            g_round_pulse = 80u;
        }
    }

    if ((g_tick & 1u) == 0u) {
        handle_controls();
    }

    /* Mystery Box roll animation */
    if (g_box_ticks > 0) {
        g_box_ticks--;
        if (g_box_ticks == 0) {
            const WepEntry *won = &g_box_pool[g_box_result_idx];
            int ok = try_grant_weapon(won->id);
            char lbl[48];
            sceClibSnprintf(lbl, sizeof(lbl), "%s", won->name);
            show_chalk(won->shape, lbl, 180);
            set_banner(ok ? won->name : "BOX READY (CHECK S0)", 120);
        } else if ((g_box_ticks > 20 && (g_box_ticks % 4) == 0) ||
                   (g_box_ticks <= 20 && (g_box_ticks % 8) == 0)) {
            int show = (int)(next_rng() % NUM_BOX_POOL);
            show_chalk(CHALK_BOX, g_box_pool[show].name, 20);
        }
    }

    if (g_banner_ticks > 0) {
        g_banner_ticks--;
        if (g_banner_ticks == 0) g_hud_dirty = 1;
    }

    if (g_debug_hud && (g_tick % 6u) == 0u) {
        update_debug_strings(mgr, player);
    }

    if ((g_hud_dirty || (g_tick % 20u) == 0u) && g_hud_mgr_slot && g_get_hud) {
        void *hud_mgr = *g_hud_mgr_slot;
        if (hud_mgr) {
            void *hud = g_get_hud(hud_mgr);
            if (hud) {
                render_hud_now(hud);
            }
        }
    }
}

void _start() __attribute__((weak, alias("module_start")));

int module_start(SceSize argc, const void *args) {
    (void)argc;
    (void)args;

    g_tally_color = sample_tally_color();

    tai_module_info_t info;
    info.size = sizeof(info);
    if (taiGetModuleInfo(TAI_MAIN_MODULE, &info) < 0) {
        return SCE_KERNEL_START_FAILED;
    }

    g_hook_uid[0] = taiHookFunctionOffset(&g_ref_update,   info.modid, 0, OFF_FN_HOSTILES_UPDATE, 1, hook_hostiles_update);
    g_hook_uid[1] = taiHookFunctionOffset(&g_ref_reset,    info.modid, 0, OFF_FN_HOSTILES_RESET,  1, hook_hostiles_reset);
    g_hook_uid[2] = taiHookFunctionOffset(&g_ref_wave_msg, info.modid, 0, OFF_FN_WAVE_MSG,        1, hook_wave_msg);
    g_hook_uid[3] = taiHookFunctionImport(&g_ref_set_fb,   TAI_MAIN_MODULE,
                                          NID_LIB_DISPLAY_USER, NID_FN_SET_FRAMEBUF,
                                          hook_set_framebuf);

    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args) {
    (void)argc;
    (void)args;
    if (g_hook_uid[0] >= 0) taiHookRelease(g_hook_uid[0], g_ref_update);
    if (g_hook_uid[1] >= 0) taiHookRelease(g_hook_uid[1], g_ref_reset);
    if (g_hook_uid[2] >= 0) taiHookRelease(g_hook_uid[2], g_ref_wave_msg);
    if (g_hook_uid[3] >= 0) taiHookRelease(g_hook_uid[3], g_ref_set_fb);
    return SCE_KERNEL_STOP_SUCCESS;
}
