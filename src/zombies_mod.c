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
#define OFF_FN_UNIFORM_MAT4     0x14affcu
#define OFF_FN_GIVE_WEP         0x1dad08u /* give_wep(wep_mgr, a1, a2, WepDesc*, flag) */
#define OFF_FN_FE_ELEM_ALPHA    0x249064u
#define OFF_FN_HASH_STR         0x37fc72u /* uint32_t hash_str(const char *name) */

/* Relocated MOVW/MOVT pairs */
#define OFF_INS_HUD_MGR_MOVW    0x07ebeau /* r0 -> &g_hud_mgr (0x8192e02c) */
#define OFF_INS_PLAYER_MGR_MOVW 0x07e5bau /* r1 -> g_player_mgr (0x8207bda0) */
#define OFF_INS_RENDER_CB_MOVW  0x13f06cu /* movw r7, #0x2a48 */
#define OFF_INS_RENDER_CB_MOVT  0x13f07cu /* movt r7, #0x8193 */
#define OFF_INS_ITEM_TBL_MOVW   0x37aeb2u /* movw r1, #0xa34c */
#define OFF_INS_ITEM_TBL_MOVT   0x37aeb6u /* movt r1, #0x8194 */

/* cShaderUniform descriptors inside *g_render_cb */
#define RENDER_CB_OFF_CAM_DESC  0x246cu   /* g_mCamera */
#define RENDER_CB_OFF_WVP_DESC  0x3530u   /* g_mWorldViewProjection */

/* Display import (SceDisplayUser::sceDisplaySetFrameBuf) */
#define NID_LIB_DISPLAY_USER    0x4FAACD11u
#define NID_FN_SET_FRAMEBUF     0x7A410B64u

/* HostilesMgr offsets */
#define MGR_OFF_STATE           0x00000cu
#define MGR_OFF_ACTIVE_FLAG     0x0005ffu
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
#define PLR_OFF_SUBOBJ          0x00056cu /* *(player + 0x56c) */
#define SUBOBJ_OFF_WEP_MGR      0x001a64u /* *(subobj + 0x1a64) -> wep_mgr */
#define PLR_OFF_VALID_PTR       0x000674u

/* HUD offsets */
#define HUD_OFF_HOSTILES_ROOT   0x010658u
#define HUD_OFF_HOSTILES_WAVE   0x01077cu
#define HUD_OFF_HOSTILES_DESC   0x0109fcu

/* ItemTable layout (via 0x8137aeb2) */
#define ITEM_TBL_OFF_COUNT      0x28u
#define ITEM_TBL_OFF_ARRAY      0x2cu
#define ITEM_DEF_STRIDE         0x2cu

/* ---- Economy ---- */
#define START_POINTS            500
#define KILL_POINTS             100
#define ROUND_BONUS             250
#define BOX_COST                950

/* Exact 0x24-byte descriptor verified in 0x811db3fa & callers 0x810aea30 / 0x810c4da0 */
typedef struct {
    uint32_t hash;      /* +0x00: returned by 0x8137fc72(name) */
    char     name[32];  /* +0x04: null-terminated ASCII name (<= 31 chars) */
} WepDesc;

typedef void    *(*fn_get_hud_t)(void *hud_mgr);
typedef void     (*fn_hud_set_text_t)(void *elem, const char *str, int a2, int localize);
typedef void     (*fn_fe_elem_alpha_t)(void *elem, float alpha);
typedef uint32_t (*fn_hash_str_t)(const char *name);
typedef void    *(*fn_give_wep_t)(void *wep_mgr, int32_t a1, int32_t a2, const WepDesc *desc, int32_t flag);

typedef struct {
    int32_t     wep_id;
    const char *key;
    const char *name;
    int32_t     cost;
    uint8_t     is_box;
    float       x, y, z;
    float       sx, sy, sz;
} BakedWallSpot;

/* Ground-floor upright surfaces only (matches bake_wall_chalk_v7.py) */
static const BakedWallSpot g_baked_spots[] = {
    /* p_jun_ammo_crate -> Mystery Box ('? 950') */
    {  0, "",         "MYSTERY BOX", 950, 1,  36.770f, -31.790f, -2.350f,  2.250f, 4.740f, 1.970f },
    {  0, "",         "MYSTERY BOX", 950, 1,  26.510f,   3.000f, -2.600f,  1.680f, 4.210f, 1.470f },
    {  0, "",         "MYSTERY BOX", 950, 1,  -0.210f,  15.570f, -2.550f,  1.810f, 4.210f, 1.470f },

    /* jun_art_door_wood_heavy -> STAKEOUT 1500 */
    { 16, "stakeout", "STAKEOUT",   1500, 0,  30.450f, -14.550f, -2.030f,  1.620f, 0.000f, 2.570f },
    { 16, "stakeout", "STAKEOUT",   1500, 0,  32.130f,  -9.650f, -1.990f,  1.640f, 0.050f, 2.570f },
    { 16, "stakeout", "STAKEOUT",   1500, 0,  35.840f,  -5.240f, -1.520f,  0.050f, 2.470f, 3.540f },
    { 16, "stakeout", "STAKEOUT",   1500, 0,  23.950f, -14.650f, -2.020f,  1.450f, 0.090f, 2.600f },
    { 16, "stakeout", "STAKEOUT",   1500, 0,   6.780f, -19.670f, -2.020f,  3.290f, 2.930f, 2.600f },
    { 16, "stakeout", "STAKEOUT",   1500, 0,  12.660f,  27.890f, -1.950f,  1.530f, 6.410f, 2.600f },

    /* eb_art_door_wood_white -> MP5K 1000 */
    { 12, "mp5",      "MP5K",       1000, 0,  44.130f, -33.840f, -0.960f,  0.000f, 1.350f, 2.760f },
    { 12, "mp5",      "MP5K",       1000, 0,  12.560f, -12.270f, -2.020f,  0.000f, 1.070f, 2.590f },
    { 12, "mp5",      "MP5K",       1000, 0,  13.280f, -16.260f, -2.020f,  1.490f, 3.470f, 2.460f },
    { 12, "mp5",      "MP5K",       1000, 0,   8.090f, -39.050f, -3.160f,  0.000f, 1.190f, 2.350f },
    { 12, "mp5",      "MP5K",       1000, 0,  -4.580f,  -6.460f, -1.110f,  0.000f, 1.270f, 2.620f },
    { 12, "mp5",      "MP5K",       1000, 0,  19.500f, -16.260f, -2.020f,  1.500f, 3.470f, 2.460f },

    /* rus_art_metal_rollup -> AK-47 1500 */
    { 10, "ak47",     "AK-47",      1500, 0,  37.210f, -18.160f, -1.400f,  7.670f, 7.220f, 3.820f },
    { 10, "ak47",     "AK-47",      1500, 0,  35.330f, -12.420f, -1.400f, 11.440f, 4.260f, 3.820f },
    { 10, "ak47",     "AK-47",      1500, 0,  13.400f, -35.660f, -1.630f,  5.590f, 1.910f, 3.530f },
    { 10, "ak47",     "AK-47",      1500, 0,  21.580f,  15.820f, -1.560f,  7.630f, 7.980f, 3.380f },
    { 10, "ak47",     "AK-47",      1500, 0,  15.550f,  19.610f, -1.960f, 10.770f, 0.010f, 2.590f },
};
#define NUM_BAKED_SPOTS ((int)(sizeof(g_baked_spots) / sizeof(g_baked_spots[0])))

typedef struct {
    int32_t     id;
    const char *key;
    const char *name;
} BoxEntry;

static const BoxEntry g_box_pool[] = {
    {  6, "commando",  "COMMANDO"        },
    {  7, "galil",     "GALIL"           },
    { 10, "ak47",      "AK-47"           },
    { 11, "famas",     "FAMAS"           },
    { 15, "pp90",      "PP90"            },
    { 17, "spas",      "SPAS-12"         },
    { 18, "striker",   "STRIKER"         },
    { 19, "rpk",       "RPK"             },
    { 20, "m60",       "M60"             },
    { 21, "stoner",    "STONER63"        },
    { 22, "l96",       "L96A1"           },
    { 23, "dragunov",  "DRAGUNOV"        },
    { 25, "chinalake", "CHINA LAKE"      },
    { 26, "rpg",       "RPG"             },
    { 28, "ballistic", "BALLISTIC KNIFE" },
    { 30, "crossbow",  "CROSSBOW"        },
};
#define NUM_BOX_POOL ((int)(sizeof(g_box_pool) / sizeof(g_box_pool[0])))

/* 5x7 font: 0-9 (0..9), A-Z (10..35), : - / ? + . [ ] , (36..44) */
static const uint8_t g_font_5x7[45][7] = {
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
    { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E }, /* [ */
    { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E }, /* ] */
    { 0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08 }, /* , */
};

static uintptr_t           g_seg0 = 0;
static void              **g_hud_mgr_slot = 0;
static uint8_t            *g_player_mgr = 0;
static void              **g_render_cb_slot = 0;
static uint8_t           **g_item_tbl_slot = 0;
static int32_t             g_addrs_ready = 0;

static fn_get_hud_t        g_get_hud = 0;
static fn_hud_set_text_t   g_hud_set_text = 0;
static fn_fe_elem_alpha_t  g_fe_elem_alpha = 0;
static fn_hash_str_t       g_hash_str = 0;
static fn_give_wep_t       g_give_wep = 0;

static SceUID              g_hook_uid[6] = { -1, -1, -1, -1, -1, -1 };
static tai_hook_ref_t      g_ref_update;
static tai_hook_ref_t      g_ref_reset;
static tai_hook_ref_t      g_ref_wave_msg;
static tai_hook_ref_t      g_ref_uniform_mat4;
static tai_hook_ref_t      g_ref_give_wep;
static tai_hook_ref_t      g_ref_set_fb;

/* Live capture & grant diagnostics */
static volatile int32_t    g_in_our_grant = 0;
static volatile uint32_t   g_gw_hits = 0;
static volatile uint32_t   g_gw_local_hits = 0;
static volatile int32_t    g_gw_primary_locked = 0;
static volatile int32_t    g_gw_r1 = 0;
static volatile int32_t    g_gw_r2 = 0;
static volatile int32_t    g_last_ret_hdl = -1;
static volatile uint32_t   g_last_ret_ent = 0;
static char                g_gw_seen_name[24] = "-";
static char                g_last_match_name[24] = "-";
static char                g_last_ret_name[24] = "-";
static char                g_tbl_sample[24] = "-";
static uint32_t            g_tbl_count = 0;

static volatile float      g_wvp[16];
static volatile float      g_cam[16];
static volatile int32_t    g_wvp_valid = 0;
static volatile int32_t    g_cam_valid = 0;
static volatile uint32_t   g_wvp_hits = 0;
static volatile uint32_t   g_cam_hits = 0;
static int32_t             g_mat_mode = 0;
static int32_t             g_mat_mode_override = -1;

static volatile int32_t    g_in_hostiles = 0;
static volatile int32_t    g_update_watchdog = 0;
static volatile int32_t    g_display_round = 1;
static volatile uint32_t   g_round_pulse = 0;
static uint32_t            g_tally_color = 0xFF14189Cu;

static volatile int32_t    g_active_spot_idx = -1;
static volatile int32_t    g_nearest_spot_idx = -1;
static volatile float      g_nearest_dist = 999.0f;
static volatile int32_t    g_toast_ticks = 0;
static char                g_toast_text[48] = "";

static volatile int32_t    g_debug_hud = 0;
static char                g_dbg_line1[64] = "";
static char                g_dbg_line2[64] = "";
static char                g_dbg_line3[64] = "";

static int32_t             g_points = START_POINTS;
static int32_t             g_match_active = 0;
static int32_t             g_match_reset_seen = 0;
static int32_t             g_prev_wave_idx = 0;
static int32_t             g_prev_total_kills = 0;
static int32_t             g_hud_dirty = 1;
static uint32_t            g_tick = 0;
static int32_t             g_banner_ticks = 0;
static uint32_t            g_prev_btn = 0;
static uint32_t            g_rng = 0x51A7C39Du;
static char                g_banner[64] = "";

static volatile int32_t    g_box_ticks = 0;
static volatile int32_t    g_box_spot_idx = -1;
static int32_t             g_box_result_idx = 0;
static volatile int32_t    g_box_show_ticks = 0;
static char                g_box_roll_name[32] = "";

static int is_plausible_ptr(const void *p) {
    uintptr_t a = (uintptr_t)p;
    return (a >= 0x80000000u && a < 0xE0000000u);
}

static int is_plausible_aligned_ptr(const void *p) {
    return is_plausible_ptr(p) && ((((uintptr_t)p) & 3u) == 0u);
}

static uint32_t next_rng(void) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng;
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float fast_inv_sqrt(float x) {
    if (x <= 1e-8f) return 0.0f;
    union { float f; uint32_t u; } u;
    u.f = x;
    u.u = 0x5f3759dfu - (u.u >> 1);
    float x2 = 0.5f * x;
    u.f = u.f * (1.5f - x2 * u.f * u.f);
    u.f = u.f * (1.5f - x2 * u.f * u.f);
    return u.f;
}

static float fast_sqrt(float x) {
    if (x <= 1e-8f) return 0.0f;
    return x * fast_inv_sqrt(x);
}

static void fmt_f1(char *out, int out_sz, float v) {
    int neg = 0;
    if (!(v == v)) { sceClibSnprintf(out, out_sz, "NAN"); return; }
    if (v < 0.0f) { neg = 1; v = -v; }
    if (v > 99999.0f) v = 99999.0f;
    int32_t scaled = (int32_t)(v * 10.0f + 0.5f);
    if (neg) sceClibSnprintf(out, out_sz, "-%d.%d", (int)(scaled / 10), (int)(scaled % 10));
    else     sceClibSnprintf(out, out_sz, "%d.%d",  (int)(scaled / 10), (int)(scaled % 10));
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
    if (c == '[') return 42;
    if (c == ']') return 43;
    if (c == ',') return 44;
    return -1;
}

static int text_len_chars(const char *s) {
    int n = 0;
    while (s[n] && n < 63) n++;
    return n;
}

static char to_lower_alnum(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) return c;
    return 0;
}

static int valid_def_str(const uint8_t *s, char *out, int out_sz) {
    int n = 0;
    while (n < 31 && s[n] != 0) {
        uint8_t c = s[n];
        if (c < 32u || c > 126u) return 0;
        if (out && n < out_sz - 1) out[n] = (char)c;
        n++;
    }
    if (out) out[n < out_sz ? n : out_sz - 1] = '\0';
    return (n >= 2 && s[n] == 0) ? n : 0;
}

static int norm_contains(const char *hay, const char *needle) {
    char nh[32], nn[32];
    int hl = 0, nl = 0;
    for (int i = 0; hay[i] && hl < 31; i++) {
        char c = to_lower_alnum(hay[i]);
        if (c) nh[hl++] = c;
    }
    for (int i = 0; needle[i] && nl < 31; i++) {
        char c = to_lower_alnum(needle[i]);
        if (c) nn[nl++] = c;
    }
    if (nl == 0 || hl < nl) return 0;
    for (int i = 0; i <= hl - nl; i++) {
        int ok = 1;
        for (int j = 0; j < nl; j++) {
            if (nh[i + j] != nn[j]) { ok = 0; break; }
        }
        if (ok) return 1;
    }
    return 0;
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
            if (x >= 0 && x < w) row[x] = blend_abgr(row[x], col, 0u);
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
            if ((sp >> 24) != 0u) row[px] = blend_abgr(row[px], sp, boost);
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
                       int x0, int y0, int gi, int scale,
                       uint32_t col, uint32_t boost, int jag_on) {
    if (gi < 0 || gi >= 45) return;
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

static void extract_cam_pos(const float m[16], int mode, float *px, float *py, float *pz) {
    if (mode == 0) {
        *px = m[12]; *py = m[13]; *pz = m[14];
    } else if (mode == 1) {
        *px = m[3];  *py = m[7];  *pz = m[11];
    } else if (mode == 2) {
        float tx = m[12], ty = m[13], tz = m[14];
        *px = -(m[0] * tx + m[1] * ty + m[2] * tz);
        *py = -(m[4] * tx + m[5] * ty + m[6] * tz);
        *pz = -(m[8] * tx + m[9] * ty + m[10] * tz);
    } else {
        float tx = m[3], ty = m[7], tz = m[11];
        *px = -(m[0] * tx + m[4] * ty + m[8] * tz);
        *py = -(m[1] * tx + m[5] * ty + m[9] * tz);
        *pz = -(m[2] * tx + m[6] * ty + m[10] * tz);
    }
}

static int in_mp01_bounds(float px, float py, float pz) {
    if (!(px == px && py == py && pz == pz)) return 0;
    return (px >= -15.0f && px <= 60.0f &&
            py >= -55.0f && py <= 40.0f &&
            pz >= -6.0f  && pz <= 16.0f);
}

static int pick_cam_mode(const float m[16]) {
    if (g_mat_mode_override >= 0 && g_mat_mode_override < 4) return g_mat_mode_override;
    if (in_mp01_bounds(m[12], m[13], m[14])) return 0;
    float p1x, p1y, p1z;
    extract_cam_pos(m, g_mat_mode, &p1x, &p1y, &p1z);
    if (in_mp01_bounds(p1x, p1y, p1z)) return g_mat_mode;
    for (int mode = 0; mode < 4; mode++) {
        float px, py, pz;
        extract_cam_pos(m, mode, &px, &py, &pz);
        if (in_mp01_bounds(px, py, pz)) {
            g_mat_mode = mode;
            return mode;
        }
    }
    return g_mat_mode;
}

static int wvp_screen_err2(const float wvp[16], float x, float y, float z, int *out_ok) {
    float c3 = wvp[3]*wvp[3] + wvp[7]*wvp[7] + wvp[11]*wvp[11];
    float r3 = wvp[12]*wvp[12] + wvp[13]*wvp[13] + wvp[14]*wvp[14];
    int use_col = (c3 >= 0.25f && c3 <= 4.0f) || !(r3 >= 0.25f && r3 <= 4.0f);
    float cx, cy, cw;
    if (use_col) {
        cx = wvp[0]*x + wvp[4]*y + wvp[8]*z  + wvp[12];
        cy = wvp[1]*x + wvp[5]*y + wvp[9]*z  + wvp[13];
        cw = wvp[3]*x + wvp[7]*y + wvp[11]*z + wvp[15];
    } else {
        cx = wvp[0]*x + wvp[1]*y + wvp[2]*z  + wvp[3];
        cy = wvp[4]*x + wvp[5]*y + wvp[6]*z  + wvp[7];
        cw = wvp[12]*x + wvp[13]*y + wvp[14]*z + wvp[15];
    }
    if (cw <= 0.1f) { *out_ok = 0; return 1000000; }
    float nx = cx / cw;
    float ny = cy / cw;
    *out_ok = (nx >= -1.2f && nx <= 1.2f && ny >= -1.2f && ny <= 1.2f) ? 1 : 0;
    int ix = (int)(nx * 100.0f);
    int iy = (int)(ny * 100.0f);
    return ix * ix + iy * iy;
}

static void update_active_spot(void) {
    if (!g_cam_valid) {
        g_active_spot_idx = -1;
        g_nearest_spot_idx = -1;
        g_nearest_dist = 999.0f;
        return;
    }

    float cam[16], wvp[16];
    const volatile float *cams = g_cam;
    const volatile float *wvps = g_wvp;
    for (int i = 0; i < 16; i++) cam[i] = cams[i];
    int has_wvp = g_wvp_valid;
    if (has_wvp) {
        for (int i = 0; i < 16; i++) wvp[i] = wvps[i];
    }

    int mode = pick_cam_mode(cam);
    float px, py, pz;
    extract_cam_pos(cam, mode, &px, &py, &pz);

    int32_t nearest_i = -1;
    float nearest_d = 999.0f;
    int32_t best_i = -1;
    float best_score = 999.0f;

    for (int i = 0; i < NUM_BAKED_SPOTS; i++) {
        const BakedWallSpot *s = &g_baked_spots[i];
        float hx = s->sx * 0.5f;
        float hy = s->sy * 0.5f;
        float hz = s->sz * 0.5f;

        float qx = clampf(px, s->x - hx, s->x + hx);
        float qy = clampf(py, s->y - hy, s->y + hy);
        float qz = clampf(pz, s->z - hz, s->z + hz);

        float dx = px - qx;
        float dy = py - qy;
        float dz = pz - qz;
        float abs_dz = (dz < 0.0f) ? -dz : dz;
        float d_xy2 = dx * dx + dy * dy;
        float d_raw = fast_sqrt(d_xy2 + dz * dz);

        if (d_raw < nearest_d) {
            nearest_d = d_raw;
            nearest_i = i;
        }

        if (abs_dz > 3.2f || d_xy2 > 10.24f) continue;

        float w_dz = dz * 0.5f;
        float score = fast_sqrt(d_xy2 + w_dz * w_dz);
        if (score > 3.4f) continue;
        if (s->sx > 6.5f || s->sy > 6.5f) score += 0.8f;

        if (has_wvp) {
            int ok = 0;
            int err2 = wvp_screen_err2(wvp, s->x, s->y, s->z, &ok);
            if (ok) {
                score -= 0.45f;
                if (err2 < 2500) score -= 0.25f;
            }
        }

        if (score < best_score) {
            best_score = score;
            best_i = i;
        }
    }

    g_nearest_spot_idx = nearest_i;
    g_nearest_dist = nearest_d;
    g_active_spot_idx = best_i;
}

static void *get_local_player(void) {
    if (!is_plausible_aligned_ptr(g_player_mgr)) return 0;
    uint32_t idx = *(const volatile uint32_t *)(g_player_mgr + PMGR_OFF_LOCAL_IDX);
    if (idx >= 8u) return 0;
    const uint8_t *entry = g_player_mgr + PMGR_OFF_ARRAY + (idx * PMGR_ENTRY_STRIDE);
    void *plr = *(void *const *)(entry + PMGR_ENTRY_PTR);
    return is_plausible_aligned_ptr(plr) ? plr : 0;
}

static int is_player_valid(void *player) {
    if (!is_plausible_aligned_ptr(player)) return 0;
    const uint8_t *p = (const uint8_t *)player;
    uint32_t flags = *(const volatile uint32_t *)(p + PLR_OFF_FLAGS);
    if ((flags & 1u) == 0u) return 0;
    if (*(void *const *)(p + PLR_OFF_VALID_PTR) == 0) return 0;
    return 1;
}

static void *get_wep_mgr(void *player) {
    if (!is_player_valid(player)) return 0;
    uint8_t *sub = *(uint8_t *const *)((uint8_t *)player + PLR_OFF_SUBOBJ);
    if (!is_plausible_aligned_ptr(sub)) return 0;
    void *wm = *(void *const *)(sub + SUBOBJ_OFF_WEP_MGR);
    return is_plausible_aligned_ptr(wm) ? wm : 0;
}

static int get_item_tbl_range(const uint8_t **out_arr, uint32_t *out_cnt) {
    if (!is_plausible_aligned_ptr(g_item_tbl_slot)) return 0;
    const uint8_t *tbl = *g_item_tbl_slot;
    if (!is_plausible_aligned_ptr(tbl)) return 0;
    uint32_t cnt = *(const volatile uint32_t *)(tbl + ITEM_TBL_OFF_COUNT);
    const uint8_t *arr = *(const uint8_t *const *)(tbl + ITEM_TBL_OFF_ARRAY);
    if (!is_plausible_aligned_ptr(arr) || cnt == 0u || cnt > 2048u) return 0;
    *out_arr = arr;
    *out_cnt = cnt;
    return 1;
}

/* Capture live give_wep(0x811dad08) WepDesc safely — skip map load */
static void *hook_give_wep(void *wep_mgr, int32_t a1, int32_t a2, const WepDesc *desc, int32_t flag) {
    if (g_in_hostiles && g_addrs_ready == 1 && !g_in_our_grant &&
        is_plausible_aligned_ptr(wep_mgr) && a1 >= 0 && a1 < 7 &&
        is_plausible_aligned_ptr(desc)) {
        g_gw_hits++;
        void *local_mgr = get_wep_mgr(get_local_player());
        if (local_mgr && wep_mgr == local_mgr) {
            g_gw_local_hits++;
            if (!g_gw_primary_locked || a1 == 0) {
                g_gw_r1 = a1;
                g_gw_r2 = a2;
                if (a1 == 0) g_gw_primary_locked = 1;
            }
            valid_def_str((const uint8_t *)desc->name, g_gw_seen_name, (int)sizeof(g_gw_seen_name));
        }
    }
    return TAI_CONTINUE(void *, g_ref_give_wep, wep_mgr, a1, a2, desc, flag);
}

static void hook_uniform_mat4(void *uniform, const float *mat, void *cb) {
    if (g_in_hostiles && g_render_cb_slot && uniform && mat) {
        uint8_t *rcb = (uint8_t *)(*g_render_cb_slot);
        if (rcb) {
            const volatile float *src = (const volatile float *)mat;
            if (uniform == (void *)(rcb + RENDER_CB_OFF_WVP_DESC)) {
                volatile float *dst = g_wvp;
                for (int i = 0; i < 16; i++) dst[i] = src[i];
                g_wvp_valid = 1;
                g_wvp_hits++;
            } else if (uniform == (void *)(rcb + RENDER_CB_OFF_CAM_DESC)) {
                volatile float *dst = g_cam;
                for (int i = 0; i < 16; i++) dst[i] = src[i];
                g_cam_valid = 1;
                g_cam_hits++;
            }
        }
    }
    TAI_CONTINUE(void, g_ref_uniform_mat4, uniform, mat, cb);
}

static int hook_set_framebuf(const SceDisplayFrameBuf *pParam, int sync) {
    int32_t wd = g_update_watchdog;
    if (wd > 0) g_update_watchdog = wd - 1;

    if (g_in_hostiles && wd > 0 && pParam && pParam->base && pParam->pixelformat == 0 &&
        pParam->width >= 200u && pParam->height >= 120u &&
        pParam->pitch >= pParam->width && pParam->pitch <= 2048u) {

        uint32_t *base = (uint32_t *)pParam->base;
        int pitch = (int)pParam->pitch;
        int fb_w = (int)pParam->width;
        int fb_h = (int)pParam->height;

        /* 1. Bottom-left crimson round tally mark */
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

        /* 2. Centered buy prompt when standing by a baked door/shutter/ammo crate */
        char prompt[64];
        uint32_t prompt_col = 0xFFF2F6FAu;
        prompt[0] = '\0';

        if (g_box_ticks > 0) {
            sceClibSnprintf(prompt, sizeof(prompt), "BOX: %s", g_box_roll_name);
            prompt_col = 0xFFFFE680u;
        } else if (g_box_show_ticks > 0) {
            sceClibSnprintf(prompt, sizeof(prompt), "RECEIVED: %s", g_box_roll_name);
            prompt_col = 0xFF98FFB8u;
        } else {
            int32_t idx = g_active_spot_idx;
            if (idx >= 0 && idx < NUM_BAKED_SPOTS) {
                const BakedWallSpot *s = &g_baked_spots[idx];
                if (s->is_box) {
                    sceClibSnprintf(prompt, sizeof(prompt), "[SQ] MYSTERY BOX  %d PTS", (int)BOX_COST);
                } else {
                    sceClibSnprintf(prompt, sizeof(prompt), "[SQ] %s  %d PTS", s->name, (int)s->cost);
                }
                prompt_col = (g_points >= s->cost) ? 0xFFF2F8FFu : 0xFFA0A0E8u;
            }
        }

        if (prompt[0]) {
            int ps = (fb_h >= 480) ? 2 : 1;
            int plen = text_len_chars(prompt);
            int pw = plen * (ps * 6);
            int px = (fb_w - pw) / 2;
            int py = fb_h - (fb_h / 5);
            draw_rect_alpha(base, pitch, fb_w, fb_h, px - 10, py - 5, pw + 20, ps * 7 + 10, 0xB4080A0Eu);
            draw_text_line(base, pitch, fb_w, fb_h, px, py, prompt, ps, prompt_col);
        }

        /* 3. Brief toast */
        int32_t tt = g_toast_ticks;
        if (tt > 0) {
            int ts = (fb_h >= 480) ? 2 : 1;
            int tlen = text_len_chars(g_toast_text);
            int tw = tlen * (ts * 6);
            int tx = (fb_w - tw) / 2;
            int ty = fb_h - (fb_h / 9);
            draw_rect_alpha(base, pitch, fb_w, fb_h, tx - 8, ty - 4, tw + 16, ts * 7 + 8, 0xA8080A0Cu);
            draw_text_line(base, pitch, fb_w, fb_h, tx, ty, g_toast_text, ts, 0xFFE8F4FFu);
            g_toast_ticks = tt - 1;
        }

        /* 4. Optional top debug bar (OFF by default; toggle SELECT + D-Pad Down) */
        if (g_debug_hud) {
            int ds = (fb_h >= 480) ? 2 : 1;
            draw_rect_alpha(base, pitch, fb_w, fb_h, 8, 8, fb_w - 16, ds * 26 + 12, 0xB4080A0Cu);
            draw_text_line(base, pitch, fb_w, fb_h, 14, 12, g_dbg_line1, ds, 0xFFE8F8FFu);
            draw_text_line(base, pitch, fb_w, fb_h, 14, 14 + ds * 8, g_dbg_line2, ds, 0xFFFFE6A8u);
            draw_text_line(base, pitch, fb_w, fb_h, 14, 16 + ds * 16, g_dbg_line3, ds, 0xFFB8FFD8u);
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

static uintptr_t decode_movw_movt_pair(uintptr_t addr_movw, uintptr_t addr_movt, uint32_t expected_rd) {
    const uint16_t *pw = (const uint16_t *)addr_movw;
    const uint16_t *pt = (const uint16_t *)addr_movt;
    uint16_t h0 = pw[0], h1 = pw[1];
    uint16_t h2 = pt[0], h3 = pt[1];
    if ((h0 & 0xFBF0u) != 0xF240u || (h1 & 0x8000u) != 0u || ((h1 >> 8) & 0xFu) != expected_rd ||
        (h2 & 0xFBF0u) != 0xF2C0u || (h3 & 0x8000u) != 0u || ((h3 >> 8) & 0xFu) != expected_rd) {
        return 0;
    }
    return ((uintptr_t)dec_mov16(h2, h3) << 16) | (uintptr_t)dec_mov16(h0, h1);
}

static void resolve_game_addrs(void *mgr) {
    if (g_addrs_ready != 0 || !is_plausible_aligned_ptr(mgr)) return;

    uint32_t *vt = *(uint32_t **)mgr;
    if (!is_plausible_aligned_ptr(vt)) return;

    uintptr_t fn_upd = (uintptr_t)(vt[3] & ~1u);
    uintptr_t fn_rst = (uintptr_t)(vt[5] & ~1u);
    if ((fn_rst - fn_upd) != (OFF_FN_HOSTILES_RESET - OFF_FN_HOSTILES_UPDATE)) {
        g_addrs_ready = -1;
        return;
    }

    g_seg0 = fn_upd - OFF_FN_HOSTILES_UPDATE;
    uintptr_t hud_slot = decode_movw_movt_pair(g_seg0 + OFF_INS_HUD_MGR_MOVW,
                                               g_seg0 + OFF_INS_HUD_MGR_MOVW + 4u, 0u);
    uintptr_t plr_mgr  = decode_movw_movt_pair(g_seg0 + OFF_INS_PLAYER_MGR_MOVW,
                                               g_seg0 + OFF_INS_PLAYER_MGR_MOVW + 4u, 1u);
    if (!hud_slot || !plr_mgr) {
        g_addrs_ready = -1;
        return;
    }

    uintptr_t rcb_slot = decode_movw_movt_pair(g_seg0 + OFF_INS_RENDER_CB_MOVW,
                                               g_seg0 + OFF_INS_RENDER_CB_MOVT, 7u);
    uintptr_t it_slot  = decode_movw_movt_pair(g_seg0 + OFF_INS_ITEM_TBL_MOVW,
                                               g_seg0 + OFF_INS_ITEM_TBL_MOVT, 1u);

    g_render_cb_slot = (void **)rcb_slot;
    g_item_tbl_slot  = (uint8_t **)it_slot;
    g_hud_mgr_slot   = (void **)hud_slot;
    g_player_mgr     = (uint8_t *)plr_mgr;
    g_get_hud        = (fn_get_hud_t)(g_seg0 + OFF_FN_GET_HUD + 1u);
    g_hud_set_text   = (fn_hud_set_text_t)(g_seg0 + OFF_FN_HUD_SET_TEXT + 1u);
    g_fe_elem_alpha  = (fn_fe_elem_alpha_t)(g_seg0 + OFF_FN_FE_ELEM_ALPHA + 1u);
    g_hash_str       = (fn_hash_str_t)(g_seg0 + OFF_FN_HASH_STR + 1u);
    g_give_wep       = (fn_give_wep_t)(g_seg0 + OFF_FN_GIVE_WEP + 1u);
    g_addrs_ready    = 1;
}

static int find_item_def_name(const char *key, char *out_name, int out_sz) {
    if (!key || !key[0] || !out_name || out_sz < 4) return 0;
    const uint8_t *arr = 0;
    uint32_t cnt = 0;
    if (!get_item_tbl_range(&arr, &cnt)) return 0;
    g_tbl_count = cnt;

    int found = 0;
    int best_score = 9999;
    char nm[32];

    for (uint32_t i = 0; i < cnt; i++) {
        const uint8_t *ent = arr + (i * ITEM_DEF_STRIDE);
        int len = valid_def_str(ent, nm, (int)sizeof(nm));
        if (len == 0) continue;
        if (i == 0u) sceClibSnprintf(g_tbl_sample, sizeof(g_tbl_sample), "%s", nm);
        if (!norm_contains(nm, key)) continue;

        int score = len;
        if (norm_contains(nm, "ai"))      score += 100;
        if (norm_contains(nm, "sentry"))  score += 100;
        if (norm_contains(nm, "turret"))  score += 100;
        if (norm_contains(nm, "care"))    score += 100;
        if (norm_contains(nm, "prop"))    score += 100;
        if (norm_contains(nm, "offhand")) score += 100;
        if (score < best_score) {
            best_score = score;
            found = 1;
            sceClibSnprintf(out_name, out_sz, "%s", nm);
            sceClibSnprintf(g_last_match_name, sizeof(g_last_match_name), "%s", nm);
        }
    }
    return found;
}

/* Returns 1 on success, or negative code for exact failure toast */
static int try_grant_weapon(const char *key) {
    if (!g_hash_str || !g_give_wep) return -1;
    void *player = get_local_player();
    void *wep_mgr = get_wep_mgr(player);
    if (!wep_mgr) return -2;

    char def_name[32];
    if (!find_item_def_name(key, def_name, (int)sizeof(def_name))) return -4;

    /* Build real 0x24-byte WepDesc via volatile loop (avoids libc memset) */
    WepDesc desc;
    volatile uint8_t *db = (volatile uint8_t *)&desc;
    for (uint32_t i = 0; i < (uint32_t)sizeof(desc); i++) db[i] = 0u;
    for (int i = 0; i < 31 && def_name[i]; i++) db[4 + i] = (uint8_t)def_name[i];

    desc.hash = g_hash_str(desc.name);
    if (desc.hash == 0u) return -6;

    /* Primary weapon group (a1 = 0, flag = 1), matching caller 0x810e8430 */
    g_in_our_grant = 1;
    void *ret = g_give_wep(wep_mgr, 0, 0, &desc, 1);
    if (!ret && g_gw_primary_locked && g_gw_r2 != 0) {
        ret = g_give_wep(wep_mgr, 0, g_gw_r2, &desc, 1);
    }
    g_in_our_grant = 0;

    if (!is_plausible_aligned_ptr(ret)) return -5;

    uint32_t ret_ent = *(const volatile uint32_t *)((const uint8_t *)ret + 0x2c);
    int32_t  ret_hdl = *(const volatile int32_t  *)((const uint8_t *)ret + 0x30);
    g_last_ret_ent = ret_ent;
    g_last_ret_hdl = ret_hdl;
    valid_def_str((const uint8_t *)ret + 4, g_last_ret_name, (int)sizeof(g_last_ret_name));

    if (ret_ent == 0u && ret_hdl == -1) return -7;
    return 1;
}

static void set_toast(const char *text, int frames) {
    sceClibSnprintf(g_toast_text, sizeof(g_toast_text), "%s", text);
    g_toast_ticks = frames;
}

static void set_banner(const char *text, int ticks) {
    sceClibSnprintf(g_banner, sizeof(g_banner), "%s", text);
    g_banner_ticks = ticks;
    g_hud_dirty = 1;
}

static void add_points(int32_t delta, const char *label) {
    g_points += delta;
    if (g_points < 0) g_points = 0;
    if (label && label[0]) set_banner(label, 90);
    else                   g_hud_dirty = 1;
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
    int32_t w   = *(const volatile int32_t *)(m + MGR_OFF_WAVE_IDX);
    int32_t tk  = *(const volatile int32_t *)(m + MGR_OFF_TOTAL_KILLS);

    sceClibSnprintf(g_dbg_line1, sizeof(g_dbg_line1),
                    "R:%d W:%d K:%d GW:%u/%u %d,%d T:%s",
                    (int)g_display_round, (int)w, (int)tk,
                    (unsigned)g_gw_hits, (unsigned)g_gw_local_hits,
                    (int)g_gw_r1, (int)g_gw_r2, g_last_ret_name);

    if (g_cam_valid) {
        float cam[16];
        const volatile float *cams = g_cam;
        for (int i = 0; i < 16; i++) cam[i] = cams[i];
        float px, py, pz;
        extract_cam_pos(cam, g_mat_mode, &px, &py, &pz);
        char xs[16], ys[16], zs[16], ds[16];
        fmt_f1(xs, sizeof(xs), px);
        fmt_f1(ys, sizeof(ys), py);
        fmt_f1(zs, sizeof(zs), pz);
        fmt_f1(ds, sizeof(ds), g_nearest_dist);
        int32_t ni = g_nearest_spot_idx;
        const char *nn = (ni >= 0 && ni < NUM_BAKED_SPOTS) ? g_baked_spots[ni].name : "-";
        sceClibSnprintf(g_dbg_line2, sizeof(g_dbg_line2),
                        "M%d%s %s,%s,%s NEAR:%s %sM",
                        (int)g_mat_mode, (g_mat_mode_override < 0) ? "A" : "L",
                        xs, ys, zs, nn, ds);
    } else {
        sceClibSnprintf(g_dbg_line2, sizeof(g_dbg_line2),
                        "ST:%d WVP:%u CAM:%u SPOTS:%d",
                        (int)st, (unsigned)g_wvp_hits, (unsigned)g_cam_hits, NUM_BAKED_SPOTS);
    }

    if (player) {
        sceClibSnprintf(g_dbg_line3, sizeof(g_dbg_line3),
                        "N:%u H:%d E:%d S:%s M:%s",
                        (unsigned)g_tbl_count, (int)g_last_ret_hdl,
                        g_last_ret_ent ? 1 : 0, g_gw_seen_name,
                        (g_last_match_name[0] != '-') ? g_last_match_name : g_tbl_sample);
    } else {
        sceClibSnprintf(g_dbg_line3, sizeof(g_dbg_line3),
                        "PLR:NULL PTS:%d N:%u", (int)g_points, (unsigned)g_tbl_count);
    }
}

static void hook_hostiles_reset(void *mgr) {
    TAI_CONTINUE(void, g_ref_reset, mgr);
    resolve_game_addrs(mgr);
    g_in_hostiles = 0;
    g_update_watchdog = 0;
    g_active_spot_idx = -1;
    g_box_ticks = 0;
    g_box_show_ticks = 0;
    g_match_reset_seen = 1;
}

static void hook_wave_msg(void *hud, int wave_idx) {
    TAI_CONTINUE(void, g_ref_wave_msg, hud, wave_idx);
    if (!g_in_hostiles) return;

    int32_t new_round = wave_idx + 1;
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

static const char *grant_err_msg(int rc) {
    if (rc == -2) return "NO WEP MGR";
    if (rc == -4) return "DEF NAME NOT FOUND";
    if (rc == -5) return "GIVE RET NULL";
    if (rc == -6) return "HASH ZERO";
    if (rc == -7) return "NO ENT/HDL";
    return "GRANT FAILED";
}

static void handle_controls(void) {
    SceCtrlData pad;
    if (sceCtrlPeekBufferPositive(0, &pad, 1) < 0) return;

    uint32_t btn = pad.buttons;
    uint32_t pressed = btn & ~g_prev_btn;
    g_prev_btn = btn;

    if (btn & SCE_CTRL_SELECT) {
        if (pressed & SCE_CTRL_DOWN) {
            g_debug_hud = g_debug_hud ? 0 : 1;
            return;
        }
        if (pressed & SCE_CTRL_RIGHT) {
            static const char *mode_names[5] = {
                "CAM: AUTO", "CAM: M0 COL/WLD", "CAM: M1 ROW/WLD",
                "CAM: M2 COL/VIEW", "CAM: M3 ROW/VIEW"
            };
            g_mat_mode_override++;
            if (g_mat_mode_override > 3) g_mat_mode_override = -1;
            if (g_mat_mode_override >= 0) g_mat_mode = g_mat_mode_override;
            set_toast(mode_names[g_mat_mode_override + 1], 110);
            return;
        }
    }

    int32_t idx = g_active_spot_idx;
    if ((pressed & SCE_CTRL_SQUARE) && idx >= 0 && idx < NUM_BAKED_SPOTS) {
        const BakedWallSpot *s = &g_baked_spots[idx];
        if (s->is_box) {
            if (g_box_ticks == 0) {
                if (g_points < BOX_COST) {
                    set_toast("NEED 950 PTS", 90);
                } else {
                    g_rng ^= pad.timeStamp ^ (g_tick << 5);
                    g_box_result_idx = (int)(next_rng() % NUM_BOX_POOL);
                    g_box_spot_idx = idx;
                    g_box_ticks = 64;
                    g_box_show_ticks = 0;
                    sceClibSnprintf(g_box_roll_name, sizeof(g_box_roll_name), "...");
                    add_points(-BOX_COST, "");
                }
            }
        } else {
            if (g_points < s->cost) {
                char msg[32];
                sceClibSnprintf(msg, sizeof(msg), "NEED %d PTS", (int)s->cost);
                set_toast(msg, 90);
            } else {
                int rc = try_grant_weapon(s->key);
                if (rc > 0) {
                    add_points(-s->cost, s->name);
                    char msg[48];
                    sceClibSnprintf(msg, sizeof(msg), "%s GRANTED", s->name);
                    set_toast(msg, 110);
                } else {
                    set_toast(grant_err_msg(rc), 120);
                }
            }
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
        g_active_spot_idx = -1;
        if (state <= 0 || state > 2) {
            g_match_active = 0;
            g_box_ticks = 0;
            g_box_show_ticks = 0;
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

    int fresh_restart = (wave_idx == 0 && total_kills == 0) &&
                        (g_match_reset_seen || g_prev_wave_idx > 0 || g_prev_total_kills > 0);
    if (!g_match_active || fresh_restart) {
        if (!g_match_active && !fresh_restart && g_points < START_POINTS) g_points = START_POINTS;
        if (fresh_restart) g_points = START_POINTS;
        g_match_active = 1;
        g_match_reset_seen = 0;
        g_prev_wave_idx = wave_idx;
        g_prev_total_kills = total_kills;
        g_display_round = wave_idx + 1;
        g_round_pulse = 80u;
        g_hud_dirty = 1;
    } else {
        if (total_kills > g_prev_total_kills) {
            int32_t dk = total_kills - g_prev_total_kills;
            if (dk <= 10) {
                char b[32];
                sceClibSnprintf(b, sizeof(b), "+%d", (int)(dk * KILL_POINTS));
                add_points(dk * KILL_POINTS, b);
            }
        }
        g_prev_total_kills = total_kills;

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

    update_active_spot();
    handle_controls();

    if (g_box_ticks > 0) {
        g_box_ticks--;
        if (g_box_ticks == 0) {
            const BoxEntry *won = &g_box_pool[g_box_result_idx];
            int rc = try_grant_weapon(won->key);
            if (rc > 0) {
                g_box_show_ticks = 180;
                sceClibSnprintf(g_box_roll_name, sizeof(g_box_roll_name), "%s", won->name);
                set_banner(won->name, 120);
            } else {
                add_points(BOX_COST, grant_err_msg(rc));
                set_toast(grant_err_msg(rc), 120);
            }
        } else if ((g_box_ticks > 20 && (g_box_ticks % 4) == 0) ||
                   (g_box_ticks <= 20 && (g_box_ticks % 8) == 0)) {
            int show = (int)(next_rng() % NUM_BOX_POOL);
            sceClibSnprintf(g_box_roll_name, sizeof(g_box_roll_name), "%s", g_box_pool[show].name);
        }
    } else if (g_box_show_ticks > 0) {
        g_box_show_ticks--;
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
            if (hud) render_hud_now(hud);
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

    g_hook_uid[0] = taiHookFunctionOffset(&g_ref_update,       info.modid, 0, OFF_FN_HOSTILES_UPDATE, 1, hook_hostiles_update);
    g_hook_uid[1] = taiHookFunctionOffset(&g_ref_reset,        info.modid, 0, OFF_FN_HOSTILES_RESET,  1, hook_hostiles_reset);
    g_hook_uid[2] = taiHookFunctionOffset(&g_ref_wave_msg,     info.modid, 0, OFF_FN_WAVE_MSG,        1, hook_wave_msg);
    g_hook_uid[3] = taiHookFunctionOffset(&g_ref_uniform_mat4, info.modid, 0, OFF_FN_UNIFORM_MAT4,    1, hook_uniform_mat4);
    g_hook_uid[4] = taiHookFunctionOffset(&g_ref_give_wep,     info.modid, 0, OFF_FN_GIVE_WEP,        1, hook_give_wep);
    g_hook_uid[5] = taiHookFunctionImport(&g_ref_set_fb,       TAI_MAIN_MODULE,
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
    if (g_hook_uid[3] >= 0) taiHookRelease(g_hook_uid[3], g_ref_uniform_mat4);
    if (g_hook_uid[4] >= 0) taiHookRelease(g_hook_uid[4], g_ref_give_wep);
    if (g_hook_uid[5] >= 0) taiHookRelease(g_hook_uid[5], g_ref_set_fb);
    return SCE_KERNEL_STOP_SUCCESS;
}
