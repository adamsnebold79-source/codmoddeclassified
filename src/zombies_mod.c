#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/io/fcntl.h>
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
#define OFF_FN_WPG_VT9          0x0b35e0u
#define OFF_FN_GET_INV_SLOT     0x1b1f30u
#define OFF_FN_GET_INV          0x1b9cfcu
#define OFF_FN_FE_ELEM_ALPHA    0x249064u

/* Relocated MOVW r0 / MOVT r0 pair loading &g_hud_mgr (0x8192e02c) */
#define OFF_INS_HUD_MGR_MOVW    0x07ebeau

/* Display import (SceDisplayUser::sceDisplaySetFrameBuf) */
#define NID_LIB_DISPLAY_USER    0x4FAACD11u
#define NID_FN_SET_FRAMEBUF     0x7A410B64u

/* Struct offsets */
#define MGR_OFF_STATE           0x00000cu
#define MGR_OFF_WAVE            0x000908u
#define MGR_SCAN_WORDS          (0x0920u / 4u)

#define HUD_OFF_HOSTILES_ROOT   0x010658u
#define HUD_OFF_HOSTILES_WAVE   0x01077cu
#define HUD_OFF_HOSTILES_DESC   0x0109fcu

#define INV_OFF_CUR_WEP         0x000a90u
#define SLOT_OFF_WEP_ID         0x000004u

/* ---- Economy Tuning ---- */
#define START_POINTS            500
#define KILL_POINTS             100
#define ROUND_BONUS             250
#define BOX_COST                950

/* Temporary test/prototype controls until live kill diff & swap test confirm */
#define KEY_TEST_KILL           (SCE_CTRL_RTRIGGER | SCE_CTRL_UP)
#define KEY_CYCLE_WALLBUY       (SCE_CTRL_RTRIGGER | SCE_CTRL_LEFT)
#define KEY_BUY_WALLBUY         (SCE_CTRL_RTRIGGER | SCE_CTRL_RIGHT)
#define KEY_ROLL_BOX            (SCE_CTRL_RTRIGGER | SCE_CTRL_DOWN)
#define KEY_PROBE_SLOT_SWAP     (SCE_CTRL_LTRIGGER | SCE_CTRL_RIGHT)

typedef void     *(*fn_get_hud_t)(void *hud_mgr);
typedef void      (*fn_hud_set_text_t)(void *elem, const char *str, int a2, int localize);
typedef void      (*fn_fe_elem_alpha_t)(void *elem, float alpha);
typedef void     *(*fn_get_inv_t)(void *wpg);
typedef void     *(*fn_get_inv_slot_t)(void *inv, int slot);

typedef struct {
    int32_t     id;
    const char *name;
    int32_t     cost;
} WepEntry;

/* Verified kWeapon_ IDs (0..46) from eboot_v8_final */
static const WepEntry g_wallbuys[] = {
    {  1, "ASP",      500  },
    { 12, "MP5K",     1000 },
    { 14, "AK74U",    1200 },
    {  8, "M16",      1200 },
    { 16, "STAKEOUT", 1500 },
    { 17, "SPAS-12",  1500 },
    {  7, "GALIL",    1500 },
    { 10, "AK-47",    1500 },
};
#define NUM_WALLBUYS ((int)(sizeof(g_wallbuys) / sizeof(g_wallbuys[0])))

static const WepEntry g_box_pool[] = {
    {  6, "COMMANDO",        BOX_COST },
    {  7, "GALIL",           BOX_COST },
    { 10, "AK-47",           BOX_COST },
    { 11, "FAMAS",           BOX_COST },
    { 15, "PP90",            BOX_COST },
    { 17, "SPAS-12",         BOX_COST },
    { 18, "STRIKER",         BOX_COST },
    { 19, "RPK",             BOX_COST },
    { 20, "M60",             BOX_COST },
    { 21, "STONER63",        BOX_COST },
    { 22, "L96A1",           BOX_COST },
    { 23, "DRAGUNOV",        BOX_COST },
    { 25, "CHINA LAKE",      BOX_COST },
    { 26, "RPG",             BOX_COST },
    { 28, "BALLISTIC KNIFE", BOX_COST },
    { 30, "CROSSBOW",        BOX_COST },
};
#define NUM_BOX_POOL ((int)(sizeof(g_box_pool) / sizeof(g_box_pool[0])))

/* Compact 5x7 glyphs for Rounds 11+ */
static const uint8_t g_font_5x7[10][7] = {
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
};

static uintptr_t           g_seg0 = 0;
static void              **g_hud_mgr_slot = 0;
static int32_t             g_addrs_ready = 0;

static fn_get_hud_t        g_get_hud = 0;
static fn_hud_set_text_t   g_hud_set_text = 0;
static fn_fe_elem_alpha_t  g_fe_elem_alpha = 0;
static fn_get_inv_t        g_get_inv = 0;
static fn_get_inv_slot_t   g_get_inv_slot = 0;

static SceUID              g_hook_uid[5] = { -1, -1, -1, -1, -1 };
static tai_hook_ref_t      g_ref_update;
static tai_hook_ref_t      g_ref_reset;
static tai_hook_ref_t      g_ref_wave_msg;
static tai_hook_ref_t      g_ref_wpg_vt9;
static tai_hook_ref_t      g_ref_set_fb;

static volatile int32_t    g_in_hostiles = 0;
static volatile int32_t    g_display_round = 1;
static volatile uint32_t   g_round_pulse = 0;
static uint32_t            g_tally_color = 0xFF14189Cu;

static int32_t             g_points = START_POINTS;
static int32_t             g_last_wave = 0;
static int32_t             g_hud_dirty = 1;
static uint32_t            g_tick = 0;
static int32_t             g_banner_ticks = 0;
static uint32_t            g_prev_btn = 0;
static uint32_t            g_rng = 0x13572468u;
static char                g_banner[64] = "";

static int32_t             g_wb_idx = 1;          /* default MP5K */
static int32_t             g_staged_wep_id = 12;  /* last bought/rolled kWeapon_ id */
static int32_t             g_box_ticks = 0;
static int32_t             g_box_result_idx = 0;

static void               *g_player_inv = 0;
static int32_t             g_inv_logs = 0;

static uint32_t            g_mgr_snap[MGR_SCAN_WORDS];
static int32_t             g_mgr_snap_ready = 0;
static int32_t             g_mgr_diff_count = 0;

static void log_line(const char *msg) {
    SceUID fd = sceIoOpen("ux0:data/zombies_mod.log",
                          SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);
    if (fd >= 0) {
        int len = 0;
        while (msg[len] && len < 220) len++;
        sceIoWrite(fd, msg, len);
        sceIoClose(fd);
    }
}

static uint32_t next_rng(void) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng;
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
    /* Shadow pass first */
    for (int t = 0; t <= steps; t++) {
        int cx = x0 + t;
        int cy = y0 + ((y1 - y0) * t) / steps;
        int jit = (((t * 19) ^ (cy * 7)) & 3) == 0 ? 1 : 0;
        for (int d = -half; d <= half + jit; d++) {
            put_px(base, pitch, fb_w, fb_h, cx + 2, cy + d + 2, shadow, 0u);
        }
    }
    /* Crimson core pass */
    for (int t = 0; t <= steps; t++) {
        int cx = x0 + t;
        int cy = y0 + ((y1 - y0) * t) / steps;
        int jit = (((t * 19) ^ (cy * 7)) & 3) == 0 ? 1 : 0;
        for (int d = -half; d <= half + jit; d++) {
            put_px(base, pitch, fb_w, fb_h, cx, cy + d, g_tally_color, boost);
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

static void draw_digit(uint32_t *base, int pitch, int fb_w, int fb_h,
                       int x0, int y0, int digit, int scale, uint32_t boost) {
    if (digit < 0 || digit > 9) return;
    uint32_t shadow = 0xDC080202u;
    for (int pass = 0; pass < 2; pass++) {
        int ox = (pass == 0) ? 2 : 0;
        int oy = (pass == 0) ? 2 : 0;
        uint32_t col = (pass == 0) ? shadow : g_tally_color;
        uint32_t b = (pass == 0) ? 0u : boost;
        for (int ry = 0; ry < 7; ry++) {
            uint8_t bits = g_font_5x7[digit][ry];
            for (int rx = 0; rx < 5; rx++) {
                if ((bits & (1u << (4 - rx))) == 0u) continue;
                int jag = (((ry * 11 + rx * 7) & 3) == 0) ? 1 : 0;
                for (int sy = 0; sy < scale; sy++) {
                    for (int sx = 0; sx < scale + jag; sx++) {
                        put_px(base, pitch, fb_w, fb_h,
                               x0 + rx * scale + sx + ox,
                               y0 + ry * scale + sy + oy,
                               col, b);
                    }
                }
            }
        }
    }
}

static int hook_set_framebuf(const SceDisplayFrameBuf *pParam, int sync) {
    if (g_in_hostiles && pParam && pParam->base && pParam->pixelformat == 0 &&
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
                draw_digit(base, pitch, fb_w, fb_h,
                           base_x + i * step, base_y + (dh - scale * 7) / 2,
                           num[i] - '0', scale, boost);
            }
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

static void resolve_game_addrs(void *mgr) {
    if (g_addrs_ready != 0 || !mgr) return;

    uint32_t *vt = *(uint32_t **)mgr;
    if (!vt) return;

    uintptr_t fn_upd = (uintptr_t)(vt[3] & ~1u);
    uintptr_t fn_rst = (uintptr_t)(vt[5] & ~1u);
    if ((fn_rst - fn_upd) != (OFF_FN_HOSTILES_RESET - OFF_FN_HOSTILES_UPDATE)) {
        log_line("ERR: HostilesMgr vtable mismatch\n");
        g_addrs_ready = -1;
        return;
    }

    g_seg0 = fn_upd - OFF_FN_HOSTILES_UPDATE;

    const uint16_t *p = (const uint16_t *)(g_seg0 + OFF_INS_HUD_MGR_MOVW);
    uint16_t h0 = p[0], h1 = p[1], h2 = p[2], h3 = p[3];
    if ((h0 & 0xFBF0u) != 0xF240u || (h1 & 0x8000u) != 0u || ((h1 >> 8) & 0xFu) != 0u ||
        (h2 & 0xFBF0u) != 0xF2C0u || (h3 & 0x8000u) != 0u || ((h3 >> 8) & 0xFu) != 0u) {
        log_line("ERR: MOVW/MOVT mismatch at 0x07ebea\n");
        g_addrs_ready = -1;
        return;
    }

    uintptr_t slot_addr = ((uintptr_t)dec_mov16(h2, h3) << 16) | (uintptr_t)dec_mov16(h0, h1);
    g_hud_mgr_slot  = (void **)slot_addr;
    g_get_hud       = (fn_get_hud_t)(g_seg0 + OFF_FN_GET_HUD + 1u);
    g_hud_set_text  = (fn_hud_set_text_t)(g_seg0 + OFF_FN_HUD_SET_TEXT + 1u);
    g_fe_elem_alpha = (fn_fe_elem_alpha_t)(g_seg0 + OFF_FN_FE_ELEM_ALPHA + 1u);
    g_get_inv       = (fn_get_inv_t)(g_seg0 + OFF_FN_GET_INV + 1u);
    g_get_inv_slot  = (fn_get_inv_slot_t)(g_seg0 + OFF_FN_GET_INV_SLOT + 1u);
    g_addrs_ready   = 1;

    char msg[128];
    sceClibSnprintf(msg, sizeof(msg), "v2 Resolved seg0=0x%08x hud_slot=0x%08x\n",
                    (unsigned)g_seg0, (unsigned)slot_addr);
    log_line(msg);
}

static void log_inv_snapshot(const char *tag, void *inv) {
    if (!inv || !g_get_inv_slot) return;
    int32_t cur = *(int32_t *)((uint8_t *)inv + INV_OFF_CUR_WEP);
    int32_t s[5];
    for (int i = 0; i < 5; i++) {
        uint8_t *sp = (uint8_t *)g_get_inv_slot(inv, i);
        s[i] = sp ? *(int32_t *)(sp + SLOT_OFF_WEP_ID) : -1;
    }
    char msg[160];
    sceClibSnprintf(msg, sizeof(msg), "%s inv=0x%08x a90=%d slots=[%d,%d,%d,%d,%d]\n",
                    tag, (unsigned)(uintptr_t)inv, (int)cur,
                    (int)s[0], (int)s[1], (int)s[2], (int)s[3], (int)s[4]);
    log_line(msg);
}

static void set_banner(const char *text, int ticks) {
    sceClibSnprintf(g_banner, sizeof(g_banner), "%s", text);
    g_banner_ticks = ticks;
    g_hud_dirty = 1;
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

static void scan_mgr_diffs(void *mgr) {
    if (!mgr || g_mgr_diff_count >= 80) return;
    /* volatile prevents GCC from rewriting the copy loop into an unlinked memcpy call */
    const volatile uint32_t *cur = (const volatile uint32_t *)mgr;
    volatile uint32_t *snap = g_mgr_snap;
    if (!g_mgr_snap_ready) {
        for (uint32_t i = 0; i < MGR_SCAN_WORDS; i++) snap[i] = cur[i];
        g_mgr_snap_ready = 1;
        return;
    }
    for (uint32_t i = 0; i < MGR_SCAN_WORDS; i++) {
        uint32_t off = i * 4u;
        if (off == MGR_OFF_STATE || off == MGR_OFF_WAVE) continue;
        uint32_t old_v = snap[i];
        uint32_t new_v = cur[i];
        if (old_v != new_v) {
            snap[i] = new_v;
            if (old_v <= 500u && new_v <= 500u && g_mgr_diff_count < 80) {
                char msg[96];
                sceClibSnprintf(msg, sizeof(msg), "MGR +0x%03x: %u -> %u (w=%d)\n",
                                (unsigned)off, (unsigned)old_v, (unsigned)new_v,
                                (int)g_last_wave);
                log_line(msg);
                g_mgr_diff_count++;
            }
        }
    }
}

static uint32_t hook_wpg_vt9(void *wpg, uint32_t a1, uint32_t a2, uint32_t a3) {
    uint32_t ret = TAI_CONTINUE(uint32_t, g_ref_wpg_vt9, wpg, a1, a2, a3);
    if (g_in_hostiles && g_addrs_ready == 1 && wpg && g_get_inv) {
        void *inv = g_get_inv(wpg);
        if (inv && inv != g_player_inv) {
            g_player_inv = inv;
            if (g_inv_logs < 12) {
                log_inv_snapshot("WPG", inv);
                g_inv_logs++;
            }
        }
    }
    return ret;
}

static void hook_hostiles_reset(void *mgr) {
    TAI_CONTINUE(void, g_ref_reset, mgr);
    resolve_game_addrs(mgr);
    g_points = START_POINTS;
    g_last_wave = 0;
    g_display_round = 1;
    g_round_pulse = 80u;
    g_in_hostiles = 1;
    g_tick = 0;
    g_box_ticks = 0;
    g_player_inv = 0;
    g_inv_logs = 0;
    g_mgr_snap_ready = 0;
    g_mgr_diff_count = 0;
    set_banner("ZOMBIES V2  |  R+LEFT SHOP  R+DOWN BOX", 180);
    log_line("--- Hostiles reset (v2) -> 500 PTS ---\n");
}

static void hook_wave_msg(void *hud, int wave) {
    TAI_CONTINUE(void, g_ref_wave_msg, hud, wave);
    if (wave > 0) g_display_round = wave;
    if (wave > g_last_wave && g_last_wave > 0) {
        char b[64];
        sceClibSnprintf(b, sizeof(b), "ROUND %d  +%d PTS", wave, ROUND_BONUS);
        g_last_wave = wave;
        g_round_pulse = 80u;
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

    /* R + D-Pad Up: temporary kill-point test until MGR diff confirms offset */
    if ((btn & SCE_CTRL_RTRIGGER) && (pressed & SCE_CTRL_UP)) {
        char b[48];
        sceClibSnprintf(b, sizeof(b), "+%d PTS", KILL_POINTS);
        add_points(KILL_POINTS, b);
        log_line("MARK +100\n");
    }

    /* R + D-Pad Left: cycle wall-buy weapon */
    if ((btn & SCE_CTRL_RTRIGGER) && (pressed & SCE_CTRL_LEFT)) {
        g_wb_idx = (g_wb_idx + 1) % NUM_WALLBUYS;
        char b[64];
        sceClibSnprintf(b, sizeof(b), "WALL: %s [%d PTS]  R+RIGHT BUY",
                        g_wallbuys[g_wb_idx].name, g_wallbuys[g_wb_idx].cost);
        set_banner(b, 150);
    }

    /* R + D-Pad Right: buy selected wall-buy weapon */
    if ((btn & SCE_CTRL_RTRIGGER) && (pressed & SCE_CTRL_RIGHT)) {
        const WepEntry *w = &g_wallbuys[g_wb_idx];
        char b[64];
        if (g_points < w->cost) {
            sceClibSnprintf(b, sizeof(b), "NEED %d PTS FOR %s", w->cost, w->name);
            set_banner(b, 90);
        } else {
            g_staged_wep_id = w->id;
            sceClibSnprintf(b, sizeof(b), "BOUGHT %s  (L+RIGHT SWAP)", w->name);
            add_points(-w->cost, b);
            char lm[96];
            sceClibSnprintf(lm, sizeof(lm), "BUY WALL %s id=%d pts=%d\n",
                            w->name, (int)w->id, (int)g_points);
            log_line(lm);
            log_inv_snapshot("BUY_INV", g_player_inv);
        }
    }

    /* R + D-Pad Down: 950 PTS Mystery Box roll */
    if ((btn & SCE_CTRL_RTRIGGER) && (pressed & SCE_CTRL_DOWN) && g_box_ticks == 0) {
        if (g_points < BOX_COST) {
            char b[48];
            sceClibSnprintf(b, sizeof(b), "MYSTERY BOX: NEED %d PTS", BOX_COST);
            set_banner(b, 90);
        } else {
            g_rng ^= pad.timeStamp ^ (g_tick << 5);
            g_box_result_idx = (int)(next_rng() % NUM_BOX_POOL);
            g_box_ticks = 64;
            add_points(-BOX_COST, "BOX ROLLING...");
        }
    }

    /* L + D-Pad Right: opt-in live weapon slot0 probe for staged weapon */
    if ((btn & SCE_CTRL_LTRIGGER) && (pressed & SCE_CTRL_RIGHT)) {
        if (!g_player_inv || !g_get_inv_slot) {
            set_banner("NO PLAYER INV CAPTURED YET", 90);
            log_line("SWAP_PROBE: g_player_inv is NULL\n");
        } else {
            log_inv_snapshot("SWAP_BEFORE", g_player_inv);
            uint8_t *sp0 = (uint8_t *)g_get_inv_slot(g_player_inv, 0);
            if (sp0) {
                int32_t *id_ptr = (int32_t *)(sp0 + SLOT_OFF_WEP_ID);
                int32_t old_id = *id_ptr;
                if (old_id >= 0 && old_id < 47) {
                    *id_ptr = g_staged_wep_id;
                    char b[64];
                    sceClibSnprintf(b, sizeof(b), "SLOT0 %d -> %d (SWAP WEAPON)",
                                    (int)old_id, (int)g_staged_wep_id);
                    set_banner(b, 120);
                    log_inv_snapshot("SWAP_AFTER", g_player_inv);
                } else {
                    char msg[96];
                    sceClibSnprintf(msg, sizeof(msg),
                                    "SWAP_ABORT: slot0_id=%d out of 0..46\n", (int)old_id);
                    log_line(msg);
                    set_banner("SLOT0 UNEXPECTED (CHECK LOG)", 90);
                }
            }
        }
    }
}

static void hook_hostiles_update(void *mgr) {
    TAI_CONTINUE(void, g_ref_update, mgr);
    resolve_game_addrs(mgr);

    int32_t state = *(int32_t *)((uint8_t *)mgr + MGR_OFF_STATE);
    if (state <= 0 || state > 2) {
        g_in_hostiles = 0;
        g_player_inv = 0;
        g_mgr_snap_ready = 0;
        return;
    }

    g_in_hostiles = 1;
    g_tick++;

    int32_t wave = *(int32_t *)((uint8_t *)mgr + MGR_OFF_WAVE);
    if (wave > 0) {
        g_display_round = wave;
        if (g_last_wave == 0) {
            g_last_wave = wave;
            g_hud_dirty = 1;
        } else if (wave > g_last_wave) {
            char b[64];
            sceClibSnprintf(b, sizeof(b), "ROUND %d  +%d PTS", wave, ROUND_BONUS);
            g_last_wave = wave;
            g_round_pulse = 80u;
            add_points(ROUND_BONUS, b);
        }
    }

    if ((g_tick & 1u) == 0u) {
        handle_controls();
    }

    /* Mystery Box visual roll animation */
    if (g_box_ticks > 0) {
        g_box_ticks--;
        if (g_box_ticks == 0) {
            const WepEntry *won = &g_box_pool[g_box_result_idx];
            g_staged_wep_id = won->id;
            char b[64];
            sceClibSnprintf(b, sizeof(b), "BOX: %s  (L+RIGHT SWAP)", won->name);
            set_banner(b, 180);
            char lm[96];
            sceClibSnprintf(lm, sizeof(lm), "BOX WON %s id=%d\n", won->name, (int)won->id);
            log_line(lm);
        } else if ((g_box_ticks > 20 && (g_box_ticks % 4) == 0) ||
                   (g_box_ticks <= 20 && (g_box_ticks % 8) == 0)) {
            int show = (int)(next_rng() % NUM_BOX_POOL);
            char b[48];
            sceClibSnprintf(b, sizeof(b), "BOX: [ %s ]", g_box_pool[show].name);
            set_banner(b, 16);
        }
    }

    if ((g_tick % 15u) == 0u) {
        scan_mgr_diffs(mgr);
    }

    if (g_banner_ticks > 0) {
        g_banner_ticks--;
        if (g_banner_ticks == 0) g_hud_dirty = 1;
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
        log_line("ERR: taiGetModuleInfo failed\n");
        return SCE_KERNEL_START_FAILED;
    }

    g_hook_uid[0] = taiHookFunctionOffset(&g_ref_update,   info.modid, 0, OFF_FN_HOSTILES_UPDATE, 1, hook_hostiles_update);
    g_hook_uid[1] = taiHookFunctionOffset(&g_ref_reset,    info.modid, 0, OFF_FN_HOSTILES_RESET,  1, hook_hostiles_reset);
    g_hook_uid[2] = taiHookFunctionOffset(&g_ref_wave_msg, info.modid, 0, OFF_FN_WAVE_MSG,        1, hook_wave_msg);
    g_hook_uid[3] = taiHookFunctionOffset(&g_ref_wpg_vt9,  info.modid, 0, OFF_FN_WPG_VT9,         1, hook_wpg_vt9);
    g_hook_uid[4] = taiHookFunctionImport(&g_ref_set_fb,   TAI_MAIN_MODULE,
                                          NID_LIB_DISPLAY_USER, NID_FN_SET_FRAMEBUF,
                                          hook_set_framebuf);

    char msg[160];
    sceClibSnprintf(msg, sizeof(msg),
        "zombies_mod v2 started hooks=%d,%d,%d,%d,%d col=0x%08x\n",
        (int)g_hook_uid[0], (int)g_hook_uid[1], (int)g_hook_uid[2],
        (int)g_hook_uid[3], (int)g_hook_uid[4], (unsigned)g_tally_color);
    log_line(msg);
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args) {
    (void)argc;
    (void)args;
    if (g_hook_uid[0] >= 0) taiHookRelease(g_hook_uid[0], g_ref_update);
    if (g_hook_uid[1] >= 0) taiHookRelease(g_hook_uid[1], g_ref_reset);
    if (g_hook_uid[2] >= 0) taiHookRelease(g_hook_uid[2], g_ref_wave_msg);
    if (g_hook_uid[3] >= 0) taiHookRelease(g_hook_uid[3], g_ref_wpg_vt9);
    if (g_hook_uid[4] >= 0) taiHookRelease(g_hook_uid[4], g_ref_set_fb);
    return SCE_KERNEL_STOP_SUCCESS;
}
