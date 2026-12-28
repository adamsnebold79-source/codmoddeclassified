#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/modulemgr.h>
#include <stdint.h>
#include <taihen.h>

/* ---- Verified PCSE00097 (patch eboot.bin) offsets ---- */
#define OFF_FN_GET_HUD          0x006dfcu
#define OFF_FN_WAVE_MSG         0x026e28u
#define OFF_FN_HUD_SET_TEXT     0x03f6eeu
#define OFF_FN_HOSTILES_UPDATE  0x07e804u
#define OFF_FN_HOSTILES_RESET   0x07f2b4u
#define OFF_FN_CAREPKG_UPDATE   0x09668au
#define OFF_FN_FE_ELEM_ALPHA    0x249064u

/* Relocated MOVW r0 / MOVT r0 pair loading &g_hud_mgr (seg1 + 0x2c) */
#define OFF_INS_HUD_MGR_MOVW    0x07ebeau

/* Struct offsets */
#define MGR_OFF_STATE           0x00000cu
#define MGR_OFF_WAVE            0x000908u

#define HUD_OFF_HOSTILES_ROOT   0x010658u
#define HUD_OFF_HOSTILES_WAVE   0x01077cu
#define HUD_OFF_HOSTILES_DESC   0x0109fcu

#define CP_OFF_GAMEOBJ          0x000014u
#define CP_OFF_STATE            0x000050u
#define CP_OFF_PROGRESS         0x0000a8u
#define GO_OFF_USE_FLAGS        0x00033cu
#define GO_OFF_BAR_OBJ          0x000514u
#define BAR_OFF_FLAGS           0x00002cu

/* ---- Economy Tuning ---- */
#define START_POINTS            500
#define KILL_POINTS             100
#define ROUND_BONUS             250
#define BOX_COST                950

#define ENABLE_KILL_TEST_KEY    1
#define TEST_KEY_MASK           (SCE_CTRL_RTRIGGER | SCE_CTRL_UP)

typedef void *(*fn_get_hud_t)(void *hud_mgr);
typedef void  (*fn_hud_set_text_t)(void *elem, const char *str, int a2, int localize);
typedef void  (*fn_fe_elem_alpha_t)(void *elem, float alpha);

static uintptr_t          g_seg0 = 0;
static void             **g_hud_mgr_slot = 0;
static int32_t            g_addrs_ready = 0;

static fn_get_hud_t       g_get_hud = 0;
static fn_hud_set_text_t  g_hud_set_text = 0;
static fn_fe_elem_alpha_t g_fe_elem_alpha = 0;

static SceUID             g_hook_uid[4] = { -1, -1, -1, -1 };
static tai_hook_ref_t     g_ref_update;
static tai_hook_ref_t     g_ref_reset;
static tai_hook_ref_t     g_ref_wave_msg;
static tai_hook_ref_t     g_ref_carepkg;

static int32_t  g_points = START_POINTS;
static int32_t  g_last_wave = 0;
static int32_t  g_in_hostiles = 0;
static int32_t  g_hud_dirty = 1;
static uint32_t g_tick = 0;
static int32_t  g_banner_ticks = 0;
static uint32_t g_prev_btn = 0;
static char     g_banner[48] = "";

static void log_line(const char *msg) {
    SceUID fd = sceIoOpen("ux0:data/zombies_mod.log",
                          SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);
    if (fd >= 0) {
        int len = 0;
        while (msg[len] && len < 200) len++;
        sceIoWrite(fd, msg, len);
        sceIoClose(fd);
    }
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
    g_addrs_ready   = 1;

    char msg[128];
    sceClibSnprintf(msg, sizeof(msg), "Resolved seg0=0x%08x hud_slot=0x%08x\n",
                    (unsigned)g_seg0, (unsigned)slot_addr);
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

static void render_hud_now(void *hud, int32_t wave) {
    if (!hud || !g_hud_set_text || !g_fe_elem_alpha) return;

    char line1[64];
    int disp_wave = (wave > 0) ? wave : (g_last_wave > 0 ? g_last_wave : 1);
    sceClibSnprintf(line1, sizeof(line1), "ROUND %d  |  %d PTS", disp_wave, g_points);

    uint8_t *h = (uint8_t *)hud;
    g_hud_set_text(h + HUD_OFF_HOSTILES_WAVE, line1, 0, 0);
    g_hud_set_text(h + HUD_OFF_HOSTILES_DESC, (g_banner_ticks > 0) ? g_banner : "", 0, 0);
    g_fe_elem_alpha(h + HUD_OFF_HOSTILES_ROOT, 100.0f);
    g_fe_elem_alpha(h + HUD_OFF_HOSTILES_WAVE, 100.0f);
    g_fe_elem_alpha(h + HUD_OFF_HOSTILES_DESC, 100.0f);
    g_hud_dirty = 0;
}

static void hook_hostiles_reset(void *mgr) {
    TAI_CONTINUE(void, g_ref_reset, mgr);
    resolve_game_addrs(mgr);
    g_points = START_POINTS;
    g_last_wave = 0;
    g_in_hostiles = 1;
    g_tick = 0;
    set_banner("ZOMBIES MODE", 150);
    log_line("Hostiles reset -> 500 PTS\n");
}

static void hook_wave_msg(void *hud, int wave) {
    TAI_CONTINUE(void, g_ref_wave_msg, hud, wave);
    if (wave > g_last_wave && g_last_wave > 0) {
        char b[48];
        sceClibSnprintf(b, sizeof(b), "ROUND %d  +%d PTS", wave, ROUND_BONUS);
        g_last_wave = wave;
        add_points(ROUND_BONUS, b);
    }
    render_hud_now(hud, wave);
}

static void hook_hostiles_update(void *mgr) {
    TAI_CONTINUE(void, g_ref_update, mgr);
    resolve_game_addrs(mgr);

    int32_t state = *(int32_t *)((uint8_t *)mgr + MGR_OFF_STATE);
    if (state <= 0 || state > 2) {
        g_in_hostiles = 0;
        return;
    }
    g_in_hostiles = 1;
    g_tick++;

    int32_t wave = *(int32_t *)((uint8_t *)mgr + MGR_OFF_WAVE);
    if (wave > 0) {
        if (g_last_wave == 0) {
            g_last_wave = wave;
            g_hud_dirty = 1;
        } else if (wave > g_last_wave) {
            char b[48];
            sceClibSnprintf(b, sizeof(b), "ROUND %d  +%d PTS", wave, ROUND_BONUS);
            g_last_wave = wave;
            add_points(ROUND_BONUS, b);
        }
    }

#if ENABLE_KILL_TEST_KEY
    if ((g_tick & 1u) == 0u) {
        SceCtrlData pad;
        if (sceCtrlPeekBufferPositive(0, &pad, 1) >= 0) {
            if ((pad.buttons & TEST_KEY_MASK) == TEST_KEY_MASK &&
                (g_prev_btn & TEST_KEY_MASK) != TEST_KEY_MASK) {
                char b[48];
                sceClibSnprintf(b, sizeof(b), "+%d PTS", KILL_POINTS);
                add_points(KILL_POINTS, b);
            }
            g_prev_btn = pad.buttons;
        }
    }
#endif

    if (g_banner_ticks > 0) {
        g_banner_ticks--;
        if (g_banner_ticks == 0) g_hud_dirty = 1;
    }

    if ((g_hud_dirty || (g_tick % 20u) == 0u) && g_hud_mgr_slot && g_get_hud) {
        void *hud_mgr = *g_hud_mgr_slot;
        if (hud_mgr) {
            void *hud = g_get_hud(hud_mgr);
            if (hud) {
                render_hud_now(hud, wave);
            }
        }
    }
}

static void hook_carepkg_update(void *ctrl, float dt) {
    uint8_t *cp = (uint8_t *)ctrl;
    void *go = *(void **)(cp + CP_OFF_GAMEOBJ);
    int32_t prev_state = *(int32_t *)(cp + CP_OFF_STATE);

    if (g_in_hostiles && go != 0) {
        uint8_t *gop = (uint8_t *)go;
        uint32_t use_flags = *(uint32_t *)(gop + GO_OFF_USE_FLAGS);
        if ((use_flags & 0x20u) != 0u &&
            (prev_state == 1 || prev_state == 8 || prev_state == 9) &&
            g_points < BOX_COST) {
            *(float *)(cp + CP_OFF_PROGRESS) = 0.0f;
            void *bar = *(void **)(gop + GO_OFF_BAR_OBJ);
            if (bar) {
                *(uint32_t *)((uint8_t *)bar + BAR_OFF_FLAGS) &= ~0x800u;
            }
            if (g_banner_ticks < 20) {
                char b[48];
                sceClibSnprintf(b, sizeof(b), "NEED %d PTS", BOX_COST);
                set_banner(b, 60);
            }
            return;
        }
    }

    TAI_CONTINUE(void, g_ref_carepkg, ctrl, dt);

    int32_t new_state = *(int32_t *)(cp + CP_OFF_STATE);
    if (g_in_hostiles && prev_state != 10 && new_state == 10) {
        char b[48];
        sceClibSnprintf(b, sizeof(b), "-%d PTS", BOX_COST);
        add_points(-BOX_COST, b);
    }
}

void _start() __attribute__((weak, alias("module_start")));

int module_start(SceSize argc, const void *args) {
    (void)argc;
    (void)args;

    tai_module_info_t info;
    info.size = sizeof(info);
    if (taiGetModuleInfo(TAI_MAIN_MODULE, &info) < 0) {
        log_line("ERR: taiGetModuleInfo failed\n");
        return SCE_KERNEL_START_FAILED;
    }

    g_hook_uid[0] = taiHookFunctionOffset(&g_ref_update,   info.modid, 0, OFF_FN_HOSTILES_UPDATE, 1, hook_hostiles_update);
    g_hook_uid[1] = taiHookFunctionOffset(&g_ref_reset,    info.modid, 0, OFF_FN_HOSTILES_RESET,  1, hook_hostiles_reset);
    g_hook_uid[2] = taiHookFunctionOffset(&g_ref_wave_msg, info.modid, 0, OFF_FN_WAVE_MSG,        1, hook_wave_msg);
    g_hook_uid[3] = taiHookFunctionOffset(&g_ref_carepkg,  info.modid, 0, OFF_FN_CAREPKG_UPDATE,  1, hook_carepkg_update);

    char msg[128];
    sceClibSnprintf(msg, sizeof(msg),
        "zombies_mod started hooks=%d,%d,%d,%d\n",
        (int)g_hook_uid[0], (int)g_hook_uid[1], (int)g_hook_uid[2], (int)g_hook_uid[3]);
    log_line(msg);
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args) {
    (void)argc;
    (void)args;
    if (g_hook_uid[0] >= 0) taiHookRelease(g_hook_uid[0], g_ref_update);
    if (g_hook_uid[1] >= 0) taiHookRelease(g_hook_uid[1], g_ref_reset);
    if (g_hook_uid[2] >= 0) taiHookRelease(g_hook_uid[2], g_ref_wave_msg);
    if (g_hook_uid[3] >= 0) taiHookRelease(g_hook_uid[3], g_ref_carepkg);
    return SCE_KERNEL_STOP_SUCCESS;
}
