/* vt_bridge.c -- ViceTuner live modules & HTTP Web UI bridge. */
#include "offsets.h"
#include "vt_bridge.h"

#include "vt_antidowngrade.h"
#include "vt_camera.h"
#include "vt_mediatile.h"
#include "vt_timecycle.h"
#include "fg_runtime.h"
#include "fg_sched.h"
#include "lfc_runtime.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define G_DRS_SCALE_RVA      VT_DRS_SCALE_RVA

static struct vt_bridge_io g_io;
static struct vt_state     g_st;
static int                 g_srv_fd = -1;
static unsigned long       g_last_poll_ms = 0;
static unsigned long       g_rebind_due_ms = 0;
static unsigned long       g_last_fps_ms = 0;
static unsigned long       g_last_temp_ms = 0;
static unsigned long       g_last_vrr_ms = 0;
static uint64_t            g_last_fc = 0;
static uint32_t            g_last_exec_cnt = 0;
static int                 g_low_streak = 0;
static int                 g_high_streak = 0;
static int                 g_drs_low_streak = 0;
static int                 g_drs_high_streak = 0;
static int                 g_pause_120_active = 0;
static int                 g_minigame_30_active = 0;
static uint32_t            g_pad_combo_held = 0;
static int                 g_pad_shortcut_hooked = 0;
static unsigned long       g_last_shortcut_ms = 0;
static int                 g_cfg_save_dirty = 0;
static unsigned long       g_cfg_save_due_ms = 0;
static int                 g_sky_fix_owned = 0;
static int                 g_lod_lock_owned = 0;
static int                 g_quality_lock_owned = 0;

/* DualSense L1 (0x0400) + R1 (0x0800) + D-Pad directions; require L2 (0x0100) & R2 (0x0200) released */
#define VT_PAD_L1_R1_MASK      0x00000c00u
#define VT_PAD_SHOULDER_MASK   0x00000f00u
#define VT_PAD_DPAD_UP         0x00000010u
#define VT_PAD_DPAD_RIGHT      0x00000020u
#define VT_PAD_DPAD_DOWN       0x00000040u
#define VT_PAD_DPAD_LEFT       0x00000080u
#define VT_PAD_DPAD_MASK       0x000000f0u

static unsigned long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long)((uint64_t)t.tv_sec * 1000ull + (uint64_t)t.tv_nsec / 1000000ull);
}

static void push_shm_to_game(struct vt_state *st) {
    if (!st->game_attached || !g_io.write_mem) return;
    g_io.write_mem((uint32_t)st->game_pid,
                   st->game_base + VT_TC_SHM_RVA + 8u,
                   (const uint8_t *)&st->shm.enabled,
                   sizeof(st->shm) - 8u);
}

static void sync_camera_hooks(struct vt_state *st);

static void push_camera_to_game(struct vt_state *st) {
    if (!st->game_attached || !g_io.write_mem) return;
    g_io.write_mem((uint32_t)st->game_pid,
                   st->game_base + VT_CAM_SHM_RVA,
                   (const uint8_t *)&st->cam_shm,
                   sizeof(st->cam_shm));
    sync_camera_hooks(st);
}

static void apply_patch_group(uint32_t pid, uint64_t base,
                              const struct vt_patch_site *sites, size_t n, int enable) {
    size_t i;
    if (!g_io.read_mem || !g_io.write_mem) return;
    for (i = 0; i < n; i++) {
        uint8_t cur[16];
        const uint8_t *want = enable ? sites[i].patched : sites[i].orig;
        const uint8_t *other = enable ? sites[i].orig : sites[i].patched;
        if (sites[i].len > sizeof(cur)) continue;
        if (g_io.read_mem(pid, base + sites[i].rva, cur, sites[i].len)) continue;
        if (memcmp(cur, want, sites[i].len) == 0) continue;
        if (memcmp(cur, other, sites[i].len) != 0) continue;
        g_io.write_mem(pid, base + sites[i].rva, want, sites[i].len);
    }
}

static void apply_antidowngrade_to_game(struct vt_state *st) {
    if (!st->game_attached || !g_io.write_mem) return;
    uint32_t pid = (uint32_t)st->game_pid;
    uint64_t base = st->game_base;
    /* Only restore stock bytes for groups ViceTuner itself enabled, so external
     * ps-patch-system / VI-Patch patches (e.g. "No Dark Edges", #97) stay intact. */
    if (st->sky_fix) {
        apply_patch_group(pid, base, VT_SKY_FIX_SITES, VT_SKY_FIX_COUNT, 1);
        g_sky_fix_owned = 1;
    } else if (g_sky_fix_owned) {
        apply_patch_group(pid, base, VT_SKY_FIX_SITES, VT_SKY_FIX_COUNT, 0);
        g_sky_fix_owned = 0;
    }
    if (st->lod_lock) {
        apply_patch_group(pid, base, VT_LOD_LOCK_SITES, VT_LOD_LOCK_COUNT, 1);
        g_lod_lock_owned = 1;
    } else if (g_lod_lock_owned) {
        apply_patch_group(pid, base, VT_LOD_LOCK_SITES, VT_LOD_LOCK_COUNT, 0);
        g_lod_lock_owned = 0;
    }
    if (st->quality_lock) {
        apply_patch_group(pid, base, VT_QUALITY_LOCK_SITES, VT_QUALITY_LOCK_COUNT, 1);
        g_quality_lock_owned = 1;
    } else if (g_quality_lock_owned) {
        apply_patch_group(pid, base, VT_QUALITY_LOCK_SITES, VT_QUALITY_LOCK_COUNT, 0);
        g_quality_lock_owned = 0;
    }
}

static int vt_cave_clean_or_ours(uint32_t pid, uint64_t addr,
                                 const uint8_t *want, size_t len) {
    uint8_t cur[256];
    size_t i;
    if (len > sizeof(cur) || !g_io.read_mem || g_io.read_mem(pid, addr, cur, (uint32_t)len))
        return 0;
    if (memcmp(cur, want, len) == 0)
        return 1;
    for (i = 0; i < len; i++) {
        if (cur[i] != 0x00 && cur[i] != 0x90 && cur[i] != 0xcc)
            return 0;
    }
    return 1;
}

static void install_timecycle_hook(struct vt_state *st) {
    uint8_t cur[7];
    uint32_t pid = (uint32_t)st->game_pid;
    uint64_t base = st->game_base;
    if (!g_io.read_mem || !g_io.write_mem) return;
    if (g_io.read_mem(pid, base + VT_TC_HOOK_RVA, cur, 7)) return;
    if (memcmp(cur, VT_TC_HOOK_PATCH, 7) == 0) {
        push_shm_to_game(st);
        return;
    }
    if (memcmp(cur, VT_TC_HOOK_ORIG, 7) != 0) {
        if (g_io.log_fn) g_io.log_fn("WARN", "vt: timecycle hook bytes mismatch");
        return;
    }
    if (!vt_cave_clean_or_ours(pid, base + VT_TC_CAVE_RVA, VT_TC_CAVE_BYTES, sizeof(VT_TC_CAVE_BYTES))) {
        if (g_io.log_fn) g_io.log_fn("WARN", "vt: timecycle cave 0x%x busy (another patch active), skipping", VT_TC_CAVE_RVA);
        return;
    }
    g_io.write_mem(pid, base + VT_TC_SHM_RVA, (const uint8_t *)&st->shm, sizeof(st->shm));
    g_io.write_mem(pid, base + VT_TC_CAVE_RVA, VT_TC_CAVE_BYTES, sizeof(VT_TC_CAVE_BYTES));
    g_io.write_mem(pid, base + VT_TC_HOOK_RVA, VT_TC_HOOK_PATCH, 7);
    if (g_io.log_fn) g_io.log_fn("OK", "vt: timecycle ReShade hook installed (0x%x)", VT_TC_CAVE_RVA);
}

/* Lazy camera hooks (#95): leave eboot.bin 100% stock when FOV == 1.00x and Aspect == 16:9
 * so planar mirror reflections (and VI-Patch FOV/UW) are completely untouched at stock settings. */
static void sync_camera_hooks(struct vt_state *st) {
    uint8_t cur[8];
    uint32_t pid = (uint32_t)st->game_pid;
    uint64_t base = st->game_base;
    int want_fov = (st->cam_shm.fov_scale != 0.0f);
    int want_asp = (st->cam_shm.aspect_scale != 0.0f);
    int fov_inst = 0, asp_inst = 0;
    if (!g_io.read_mem || !g_io.write_mem) return;
    if (!g_io.read_mem(pid, base + VT_CAM_FOV_RVA, cur, 8)) {
        if (want_fov) {
            if (memcmp(cur, VT_CAM_FOV_ORIG, 8) == 0) {
                if (vt_cave_clean_or_ours(pid, base + VT_CAM_FOV_CAVE_RVA, VT_CAM_FOV_CAVE, sizeof(VT_CAM_FOV_CAVE))) {
                    g_io.write_mem(pid, base + VT_CAM_FOV_CAVE_RVA, VT_CAM_FOV_CAVE, sizeof(VT_CAM_FOV_CAVE));
                    g_io.write_mem(pid, base + VT_CAM_FOV_RVA, VT_CAM_FOV_PATCH, 8);
                    fov_inst = 1;
                } else if (g_io.log_fn) {
                    g_io.log_fn("WARN", "vt: camera FOV cave 0x%x busy, skipping", VT_CAM_FOV_CAVE_RVA);
                }
            } else if (memcmp(cur, VT_CAM_FOV_PATCH, 8) != 0 && g_io.log_fn) {
                g_io.log_fn("WARN", "vt: camera FOV site 0x%x bytes mismatch (another patch active), skipping", VT_CAM_FOV_RVA);
            }
        } else if (memcmp(cur, VT_CAM_FOV_PATCH, 8) == 0) {
            g_io.write_mem(pid, base + VT_CAM_FOV_RVA, VT_CAM_FOV_ORIG, 8);
            if (g_io.log_fn) g_io.log_fn("INFO", "vt: camera FOV hook restored to stock");
        }
    }
    if (!g_io.read_mem(pid, base + VT_CAM_ASP_RVA, cur, 8)) {
        if (want_asp) {
            if (memcmp(cur, VT_CAM_ASP_ORIG, 8) == 0) {
                if (vt_cave_clean_or_ours(pid, base + VT_CAM_ASP_CAVE_RVA, VT_CAM_ASP_CAVE, sizeof(VT_CAM_ASP_CAVE))) {
                    g_io.write_mem(pid, base + VT_CAM_ASP_CAVE_RVA, VT_CAM_ASP_CAVE, sizeof(VT_CAM_ASP_CAVE));
                    g_io.write_mem(pid, base + VT_CAM_ASP_RVA, VT_CAM_ASP_PATCH, 8);
                    asp_inst = 1;
                } else if (g_io.log_fn) {
                    g_io.log_fn("WARN", "vt: camera aspect cave 0x%x busy, skipping", VT_CAM_ASP_CAVE_RVA);
                }
            } else if (memcmp(cur, VT_CAM_ASP_PATCH, 8) != 0 && g_io.log_fn) {
                g_io.log_fn("WARN", "vt: camera aspect site 0x%x bytes mismatch (another patch active), skipping", VT_CAM_ASP_RVA);
            }
        } else if (memcmp(cur, VT_CAM_ASP_PATCH, 8) == 0) {
            g_io.write_mem(pid, base + VT_CAM_ASP_RVA, VT_CAM_ASP_ORIG, 8);
            if (g_io.log_fn) g_io.log_fn("INFO", "vt: camera aspect hook restored to stock");
        }
    }
    if (g_io.log_fn && (fov_inst || asp_inst)) {
        g_io.log_fn("OK", "vt: camera hooks installed (%s%s%s)",
                    fov_inst ? "FOV" : "", (fov_inst && asp_inst) ? "/" : "", asp_inst ? "Aspect" : "");
    }
}

static void on_live_update_cb(struct vt_state *st) {
    /* Push SHM immediately for 60 FPS live preview; debounce config fsync by 350 ms
     * so dragging sliders does not stall the bridge thread on storage flushes. */
    push_shm_to_game(st);
    g_cfg_save_dirty  = 1;
    g_cfg_save_due_ms = now_ms() + 350u;
}

static void on_camera_update_cb(struct vt_state *st) {
    push_camera_to_game(st);
}

static void on_lod_lock_update_cb(struct vt_state *st) {
    /* keep the switches in the config file, or they are off again after a restart (#67) */
    st->cfg.lod_lock     = st->lod_lock;
    st->cfg.sky_fix      = st->sky_fix;
    st->cfg.quality_lock = st->quality_lock;
    vt_config_save(&st->cfg, VT_CONFIG_PATH);
    apply_antidowngrade_to_game(st);
}

static uint32_t pack_fg_pp_flags(const struct vt_config *cfg) {
    return (cfg->fg_sharpness & 0xffu)
         | ((cfg->fg_depth_fx & 0xffu) << 8)
         | ((cfg->fg_dof_focus & 0xffu) << 16)
         | (cfg->reflex ? (1u << 24) : 0u);
}

static void push_fg_ctrl_to_game(struct vt_state *st) {
    struct fg_rt_ctrl ctrl;
    if (!st->game_attached || !g_io.write_mem) return;
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.fg_paused    = st->cfg.fg  ? 0u : 1u;
    ctrl.atw_disabled = st->cfg.atw ? 0u : 1u;
    ctrl.fg_mode      = (st->cfg.fg_mode <= 2u) ? st->cfg.fg_mode : 1u;
    ctrl.pp_flags     = pack_fg_pp_flags(&st->cfg);
    g_io.write_mem((uint32_t)st->game_pid,
                   st->game_base + FG_RT_CTRL_RVA,
                   (const uint8_t *)&ctrl, sizeof(ctrl));
}

static void push_drs_scale_to_game(struct vt_state *st, uint32_t pct) {
    if (!st->game_attached || !g_io.write_mem || st->drs_max_pct == 0u) return;
    if (pct > st->drs_max_pct) pct = st->drs_max_pct;
    if (pct < 45u) pct = 45u;
    uint32_t out_w = (st->drs_out_res == 1440u) ? 2560u : (st->drs_out_res == 1080u ? 1920u : 3840u);
    /* Align width to a multiple of 32 so 16:9 height (rw * 9 / 16) is always even */
    /* Round width to multiple of 64 so BOTH rw and rh = rw*9/16 are always mod-4
     * (prevents RT reflection white/colored firefly dots when DRS steps down). */
    uint32_t rw = ((out_w * pct + 50u) / 100u + 32u) & ~63u;
    if (rw < 640u) rw = 640u;
    if (rw > out_w) rw = out_w;
    float scale = ((float)rw + 0.125f) / (float)out_w;
    st->drs_pct = pct;
    g_io.write_mem((uint32_t)st->game_pid, st->game_base + G_DRS_SCALE_RVA,
                   (const uint8_t *)&scale, sizeof(scale));
}

static void on_config_save_cb(struct vt_state *st) {
    g_cfg_save_dirty = 0;
    g_minigame_30_active = 0;
    vt_config_save(&st->cfg, VT_CONFIG_PATH);
    push_fg_ctrl_to_game(st);
    if (st->cfg.drs == 0u && st->drs_max_pct > 0u && st->drs_pct != st->drs_max_pct) {
        g_drs_low_streak = 0;
        g_drs_high_streak = 0;
        push_drs_scale_to_game(st, st->drs_max_pct);
    }
    if (g_io.log_fn) g_io.log_fn("INFO", "vt: saved config to %s", VT_CONFIG_PATH);
    if (g_io.on_cfg_change) g_io.on_cfg_change(&st->cfg, 1);
}

int vt_bridge_init(const struct vt_bridge_io *io, struct vt_config *out_cfg,
                   char *out_url, size_t url_cap) {
    char ip[64];
    if (io) g_io = *io;
    memset(&g_st, 0, sizeof(g_st));
    g_st.lfc_rate           = -1;
    g_st.vrr_on             = -1;
    g_st.auto_lod           = 1.00f;
    g_st.on_live_update     = on_live_update_cb;
    g_st.on_camera_update   = on_camera_update_cb;
    g_st.on_lod_lock_update = on_lod_lock_update_cb;
    g_st.on_config_save     = on_config_save_cb;

    if (vt_config_load(&g_st.cfg, VT_CONFIG_PATH) != 0) {
        if (vt_config_load(&g_st.cfg, VT_LEGACY_PATH) == 0) {
            if (g_io.log_fn)
                g_io.log_fn("INFO", "vt: migrated legacy settings from %s", VT_LEGACY_PATH);
        }
        vt_config_save(&g_st.cfg, VT_CONFIG_PATH);
    }
    g_st.lod_lock     = g_st.cfg.lod_lock; /* the saved Anti-Downgrade switches (#67) */
    g_st.sky_fix      = g_st.cfg.sky_fix;
    g_st.quality_lock = g_st.cfg.quality_lock;
    vt_sliders_from_preset(&g_st.sliders, g_st.cfg.preset);
    if (g_st.cfg.sliders_custom) {
        g_st.sliders.saturation  = g_st.cfg.sl_saturation;
        g_st.sliders.contrast    = g_st.cfg.sl_contrast;
        g_st.sliders.exposure    = g_st.cfg.sl_exposure;
        g_st.sliders.bloom       = g_st.cfg.sl_bloom;
        g_st.sliders.neon_boost  = g_st.cfg.sl_neon_boost;
        g_st.sliders.black_level = g_st.cfg.sl_black_level;
        g_st.sliders.hdr_white   = g_st.cfg.sl_hdr_white;
        g_st.sliders.color_temp  = g_st.cfg.sl_color_temp;
        g_st.sliders.shadow_dist = g_st.cfg.sl_shadow_dist;
        g_st.sliders.lod_mult    = g_st.cfg.sl_lod_mult;
        vt_sliders_clamp(&g_st.sliders);
    }
    g_st.sliders.no_vignette  = g_st.cfg.no_vignette ? 1u : 0u;
    g_st.sliders.no_grain     = g_st.cfg.no_grain ? 1u : 0u;
    g_st.sliders.no_ca        = g_st.cfg.no_ca ? 1u : 0u;
    g_st.sliders.no_lens_dist = g_st.cfg.no_lens_dist ? 1u : 0u;
    vt_build_shm(&g_st.shm, g_st.cfg.preset, &g_st.sliders, g_st.auto_lod);
    vt_camera_defaults(&g_st.cam);
    vt_camera_build_shm(&g_st.cam_shm, &g_st.cam);

    g_srv_fd = vt_web_start((uint16_t)g_st.cfg.web_port);
    vt_web_get_local_ip(ip, sizeof(ip));
    if (g_srv_fd >= 0) {
        if (out_url && url_cap > 0)
            snprintf(out_url, url_cap, "http://%s:%u", ip, g_st.cfg.web_port);
        if (g_io.log_fn)
            g_io.log_fn("OK", "vt: Web UI listening on http://%s:%u", ip, g_st.cfg.web_port);
    } else {
        if (out_url && url_cap > 0)
            out_url[0] = '\0';
        if (g_io.log_fn)
            g_io.log_fn("WARN", "vt: failed to bind Web UI port %u", g_st.cfg.web_port);
    }

    vt_mediatile_setup((uint16_t)g_st.cfg.web_port, g_io.log_fn);
    g_last_fps_ms = now_ms();
    g_last_poll_ms = g_last_fps_ms;
    g_rebind_due_ms = 0;
    if (out_cfg) *out_cfg = g_st.cfg;
    return (g_srv_fd >= 0) ? 0 : -1;
}

void vt_bridge_set_sysinfo(int is_pro, uint32_t fw_ver) {
    g_st.is_pro = is_pro ? 1 : 0;
    g_st.fw_ver = fw_ver;
}

void vt_bridge_set_compat(int hz120_active, int fg_cave_conflict, const char *title_id) {
    g_st.hz120_active     = hz120_active ? 1 : 0;
    g_st.fg_cave_conflict = fg_cave_conflict ? 1 : 0;
    if (title_id && title_id[0]) {
        snprintf(g_st.title_id, sizeof(g_st.title_id), "%s", title_id);
    }
}

void vt_bridge_set_drs_bounds(uint32_t boot_res_pct, uint32_t output_res) {
    g_st.drs_max_pct = boot_res_pct;
    g_st.drs_pct     = boot_res_pct;
    g_st.drs_out_res = output_res;
    g_drs_low_streak = 0;
    g_drs_high_streak = 0;
}

void vt_bridge_attach(uint32_t pid, uint64_t base) {
    g_st.game_pid      = (int)pid;
    g_st.game_base     = base;
    g_st.game_attached = 1;
    g_last_fc          = 0;
    g_last_exec_cnt    = 0;
    g_low_streak       = 0;
    g_sky_fix_owned    = 0;
    g_lod_lock_owned   = 0;
    g_quality_lock_owned = 0;
    g_high_streak      = 0;
    g_minigame_30_active  = 0;
    g_pad_combo_held      = 0u;
    g_pad_shortcut_hooked = 0;
    g_last_shortcut_ms    = 0;
    g_last_fps_ms      = now_ms();
    install_timecycle_hook(&g_st);
    push_camera_to_game(&g_st);
    push_fg_ctrl_to_game(&g_st);
    if (g_st.lod_lock || g_st.sky_fix || g_st.quality_lock)
        apply_antidowngrade_to_game(&g_st);
}

void vt_bridge_detach(void) {
    g_st.game_attached = 0;
    g_st.game_pid      = 0;
    g_st.game_base     = 0;
    g_st.live_fps      = 0.0f;
    g_st.auto_lod      = 1.00f;
    g_st.fg_flips      = 0u;
    g_st.fg_skips      = 0u;
    g_st.fg_avg_dt_us  = 0u;
    g_st.fg_rate       = 0u;
    g_st.fg_reg_state  = 0u;
    g_st.lfc_rate      = -1;
    g_st.lfc_changes   = 0u;
    g_st.hz120_active  = 0;
    g_st.fg_cave_conflict = 0;
    g_st.title_id[0]   = '\0';
    g_last_fc          = 0;
    g_last_exec_cnt    = 0;
    g_low_streak       = 0;
    g_sky_fix_owned    = 0;
    g_lod_lock_owned   = 0;
    g_quality_lock_owned = 0;
    g_high_streak      = 0;
    g_minigame_30_active  = 0;
    g_pad_combo_held      = 0u;
    g_pad_shortcut_hooked = 0;
    g_last_shortcut_ms    = 0;
    g_pause_120_active    = 0;
}

void vt_bridge_poll(int timeout_ms) {
    unsigned long pre_now = now_ms();
    if (g_last_poll_ms != 0 && pre_now > g_last_poll_ms && (pre_now - g_last_poll_ms) > 5000u) {
        /* Woke from PS5 Rest Mode: kernel invalidates listening sockets across sleep */
        if (g_srv_fd >= 0) {
            vt_web_stop(g_srv_fd);
            g_srv_fd = -1;
        }
        g_rebind_due_ms = pre_now + 2500u;
    }
    g_last_poll_ms = pre_now;

    if (g_srv_fd < 0 && g_rebind_due_ms != 0 && pre_now >= g_rebind_due_ms) {
        g_srv_fd = vt_web_start((uint16_t)g_st.cfg.web_port);
        if (g_srv_fd >= 0) {
            char ip[64];
            g_rebind_due_ms = 0;
            vt_web_get_local_ip(ip, sizeof(ip));
            if (g_io.log_fn)
                g_io.log_fn("OK", "vt: Web UI rebound after sleep on http://%s:%u", ip, g_st.cfg.web_port);
        } else {
            g_rebind_due_ms = pre_now + 2000u;
        }
    }

    if (g_srv_fd >= 0 && vt_web_poll(g_srv_fd, &g_st, timeout_ms) < 0) {
        vt_web_stop(g_srv_fd);
        g_srv_fd = -1;
        g_rebind_due_ms = pre_now + 1000u;
    }
    unsigned long now = now_ms();
    if (g_cfg_save_dirty && now >= g_cfg_save_due_ms) {
        g_cfg_save_dirty = 0;
        vt_config_save(&g_st.cfg, VT_CONFIG_PATH);
    }
    if (g_io.read_temps && (g_last_temp_ms == 0 || now - g_last_temp_ms >= 1000u)) {
        g_last_temp_ms = now;
        g_io.read_temps(&g_st.cpu_temp_c, &g_st.soc_temp_c);
    }
    if (g_io.read_vrr && !g_st.game_attached &&
        (g_last_vrr_ms == 0 || now - g_last_vrr_ms >= 5000u)) {
        g_last_vrr_ms = now;
        g_io.read_vrr(&g_st.vrr_on, &g_st.vrr_min_hz, &g_st.vrr_max_hz);
    }
    if (!g_st.game_attached || !g_io.read_mem) return;

    /* DualSense L1 + R1 + D-Pad in-game shortcuts:
     *   Down       : toggle 30 FPS Minigame Mode (when fps > 30)
     *   Left/Right : cycle the 16 ReShade presets live
     *   Up         : toggle FrameGen Smooth <-> Low-Latency live */
    if (g_io.write_mem && g_st.cfg.shortcuts) {
        uint32_t btns = 0u;
        if (g_io.read_mem((uint32_t)g_st.game_pid, g_st.game_base + VT_PAD_BTN_RVA,
                          (uint8_t *)&btns, sizeof(btns)) == 0) {
            uint32_t dpad = ((btns & VT_PAD_SHOULDER_MASK) == VT_PAD_L1_R1_MASK)
                            ? (btns & VT_PAD_DPAD_MASK) : 0u;
            uint32_t edge = dpad & ~g_pad_combo_held;
            if (edge != 0u) {
                if ((edge & VT_PAD_DPAD_DOWN) && g_st.cfg.fps > 30u &&
                    (now - g_last_shortcut_ms >= 800u)) {
                    uint8_t auto_lock = 0xffu;
                    g_last_shortcut_ms = now;
                    g_minigame_30_active = !g_minigame_30_active;
                    if (!g_pause_120_active) {
                        uint32_t tgt_fps = g_minigame_30_active ? 30u : g_st.cfg.fps;
                        uint32_t ft_us = 1000000u / tgt_fps;
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + FG_TARGET_FT_US_RVA,
                                       (const uint8_t *)&ft_us, 4u);
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + VT_REQ_FRAMELOCK_RVA,
                                       &auto_lock, 1u);
                    }
                    if (g_minigame_30_active) {
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "minigame30: L1+R1+Down -> 30 FPS");
                        if (g_io.notify_fn)
                            g_io.notify_fn("ViceTuner: Minigame Mode (30 FPS)\nPress L1+R1+Down to restore");
                    } else {
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "minigame30: L1+R1+Down -> restored %u FPS", g_st.cfg.fps);
                        if (g_io.notify_fn)
                            g_io.notify_fn("ViceTuner: Restored %u FPS", g_st.cfg.fps);
                    }
                } else if ((edge & (VT_PAD_DPAD_LEFT | VT_PAD_DPAD_RIGHT)) &&
                           (now - g_last_shortcut_ms >= 350u)) {
                    uint32_t next_p = (edge & VT_PAD_DPAD_RIGHT)
                        ? ((g_st.cfg.preset + 1u) % VT_PRESET_COUNT)
                        : ((g_st.cfg.preset + VT_PRESET_COUNT - 1u) % VT_PRESET_COUNT);
                    g_last_shortcut_ms = now;
                    g_st.cfg.preset = next_p;
                    vt_sliders_from_preset(&g_st.sliders, next_p);
                    g_st.cfg.sliders_custom = 0u;
                    g_st.cfg.no_vignette    = g_st.sliders.no_vignette ? 1u : 0u;
                    g_st.cfg.no_grain       = g_st.sliders.no_grain ? 1u : 0u;
                    g_st.cfg.no_ca          = g_st.sliders.no_ca ? 1u : 0u;
                    g_st.cfg.no_lens_dist   = g_st.sliders.no_lens_dist ? 1u : 0u;
                    vt_build_shm(&g_st.shm, g_st.cfg.preset, &g_st.sliders, g_st.auto_lod);
                    push_shm_to_game(&g_st);
                    g_cfg_save_dirty  = 1;
                    g_cfg_save_due_ms = now + 500u;
                    if (g_io.log_fn)
                        g_io.log_fn("INFO", "shortcuts: L1+R1+%s -> preset %u (%s)",
                                    (edge & VT_PAD_DPAD_RIGHT) ? "Right" : "Left",
                                    next_p, vt_preset_name(next_p));
                    if (g_io.notify_fn)
                        g_io.notify_fn("ViceTuner: Preset %u/%u\n%s",
                                       next_p + 1u, VT_PRESET_COUNT, vt_preset_name(next_p));
                } else if ((edge & VT_PAD_DPAD_UP) && (now - g_last_shortcut_ms >= 800u)) {
                    g_last_shortcut_ms = now;
                    if (g_st.fg_reg_state != 0u && g_st.cfg.fg != 0u) {
                        static const char *const mnames[3] = { "Low-Latency 2x", "Smooth 2x", "Smooth 3x" };
                        uint32_t max_modes = g_st.hz120_active ? 3u : 2u;
                        g_st.cfg.fg_mode = (g_st.cfg.fg_mode + 1u) % max_modes;
                        if (!g_pause_120_active)
                            push_fg_ctrl_to_game(&g_st);
                        g_cfg_save_dirty  = 1;
                        g_cfg_save_due_ms = now + 500u;
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "shortcuts: L1+R1+Up -> FG mode %s", mnames[g_st.cfg.fg_mode]);
                        if (g_io.notify_fn)
                            g_io.notify_fn("ViceTuner: FrameGen -> %s", mnames[g_st.cfg.fg_mode]);
                    } else if (g_io.notify_fn) {
                        g_io.notify_fn("ViceTuner: FrameGen is OFF\nEnable in Web UI before launch");
                    }
                }
            }
            g_pad_combo_held = dpad;
        }
    }

    if (now - g_last_fps_ms < 500u) return;
    unsigned long dt = now - g_last_fps_ms;
    g_last_fps_ms = now;

    uint64_t fc = 0;
    if (g_io.read_mem((uint32_t)g_st.game_pid, g_st.game_base + VT_TC_SHM_RVA,
                      (uint8_t *)&fc, sizeof(fc)) != 0)
        return;

    g_st.shm.frame_count = fc;
    if (g_last_fc == 0 && fc > 0) {
        apply_antidowngrade_to_game(&g_st);
        push_shm_to_game(&g_st);
        push_camera_to_game(&g_st);
    }
    if (g_last_fc > 0 && fc >= g_last_fc && dt > 0) {
        uint64_t dfc = fc - g_last_fc;
        g_st.live_fps = (float)dfc * 1000.0f / (float)dt;
        /* Universal Auto 120 FPS in Pause/Map menu on 120 Hz displays (works in
         * FG, VRR LFC, and plain native modes — TAA2U/PSSR 3D upscaler stops in
         * Pause/Map while Timecycle keeps ticking, and resumes immediately in gameplay). */
        if (g_st.hz120_active && g_st.cfg.fps > 0u && g_st.cfg.fps < 120u &&
            g_io.write_mem) {
            uint32_t exec_now = 0u;
            if (g_io.read_mem((uint32_t)g_st.game_pid,
                              g_st.game_base + FG_RT_CTX_RVA + offsetof(struct fg_rt_ctx, exec_count),
                              (uint8_t *)&exec_now, sizeof(exec_now)) == 0) {
                if (g_last_exec_cnt > 0u && exec_now >= g_last_exec_cnt && exec_now > 60u) {
                    uint32_t exec_dt = exec_now - g_last_exec_cnt;
                    if (!g_pause_120_active && exec_dt <= 2u && g_st.live_fps >= 15.0f) {
                        uint32_t ft120 = 8333u;
                        uint8_t auto_lock = 0xffu;
                        g_pause_120_active = 1;
                        if (g_st.lfc_rate >= 0 || (g_st.cfg.lfc && !g_st.cfg.fg)) {
                            uint32_t lfc_off = 1u;
                            g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + LFC_RT_CTX_RVA,
                                           (const uint8_t *)&lfc_off, sizeof(lfc_off));
                        }
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + FG_TARGET_FT_US_RVA,
                                       (const uint8_t *)&ft120, 4u);
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + VT_REQ_FRAMELOCK_RVA,
                                       &auto_lock, 1u);
                        if (g_st.fg_reg_state != 0u) {
                            struct fg_rt_ctrl ctrl;
                            memset(&ctrl, 0, sizeof(ctrl));
                            ctrl.fg_paused    = 1u;
                            ctrl.atw_disabled = g_st.cfg.atw ? 0u : 1u;
                            ctrl.fg_mode      = (g_st.cfg.fg_mode <= 2u) ? g_st.cfg.fg_mode : 1u;
                            ctrl.pp_flags     = pack_fg_pp_flags(&g_st.cfg);
                            g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + FG_RT_CTRL_RVA,
                                           (const uint8_t *)&ctrl, sizeof(ctrl));
                        }
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "pause120: Pause/Map -> 120 FPS (exec_dt=%u)",
                                        (unsigned)exec_dt);
                    } else if (g_pause_120_active && exec_dt >= 5u) {
                        uint32_t restore_fps = g_minigame_30_active ? 30u : g_st.cfg.fps;
                        uint32_t ft_user = 1000000u / restore_fps;
                        uint8_t auto_lock = 0xffu;
                        g_pause_120_active = 0;
                        if (g_st.fg_reg_state != 0u && g_io.read_mem) {
                            uint64_t fg_buf_va = 0ull;
                            uint64_t buf_va_addr = g_st.game_base + FG_RT_CTX_RVA + offsetof(struct fg_rt_ctx, fg_buf_va);
                            if (g_io.read_mem((uint32_t)g_st.game_pid, buf_va_addr,
                                            (uint8_t *)&fg_buf_va, sizeof(fg_buf_va)) == 0 && fg_buf_va != 0ull) {
                                uint32_t zero32 = 0u;
                                uint32_t unk_wait = FG_SCHED_WAIT_UNKNOWN;
                                uint64_t sched_va = fg_buf_va + FG_SCRATCH_OFF + FG_SCHED_OFF;
                                g_io.write_mem((uint32_t)g_st.game_pid, sched_va + offsetof(struct fg_pace_ctl, seen),
                                               (const uint8_t *)&zero32, sizeof(zero32));
                                g_io.write_mem((uint32_t)g_st.game_pid, sched_va + offsetof(struct fg_pace_ctl, prev_wait_us),
                                               (const uint8_t *)&unk_wait, sizeof(unk_wait));
                                g_io.write_mem((uint32_t)g_st.game_pid, sched_va + offsetof(struct fg_pace_ctl, paced_frame_us),
                                               (const uint8_t *)&zero32, sizeof(zero32));
                            }
                        }
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + FG_TARGET_FT_US_RVA,
                                       (const uint8_t *)&ft_user, 4u);
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + VT_REQ_FRAMELOCK_RVA,
                                       &auto_lock, 1u);
                        if (g_st.fg_reg_state != 0u)
                            push_fg_ctrl_to_game(&g_st);
                        if (g_st.lfc_rate >= 0 || (g_st.cfg.lfc && !g_st.cfg.fg)) {
                            uint32_t lfc_on = 0u;
                            g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + LFC_RT_CTX_RVA,
                                           (const uint8_t *)&lfc_on, sizeof(lfc_on));
                        }
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "pause120: Gameplay -> restored %u FPS (exec_dt=%u)",
                                        restore_fps, (unsigned)exec_dt);
                    }
                }
                g_last_exec_cnt = exec_now;
            }
        }
        /* Hook DualSense shortcuts when FG is OFF (works on both 60 Hz and 120 Hz, any FPS) */
        if (!g_pad_shortcut_hooked && g_st.fg_reg_state == 0u && fc >= 60u && g_io.hook_pad_fn)
            g_pad_shortcut_hooked = g_io.hook_pad_fn((uint32_t)g_st.game_pid, g_st.game_base);
        if (g_st.cfg.auto_fps == 40u || g_st.cfg.auto_fps == 60u) {
            float target = (float)g_st.cfg.auto_fps;
            if (g_st.live_fps < target - 3.0f) {
                g_high_streak = 0;
                if (++g_low_streak >= 3 && g_st.auto_lod > 0.55f) {
                    g_st.auto_lod -= 0.05f;
                    g_low_streak = 0;
                    vt_build_shm(&g_st.shm, g_st.cfg.preset, &g_st.sliders, g_st.auto_lod);
                    push_shm_to_game(&g_st);
                }
            } else if (g_st.live_fps >= target - 0.5f) {
                g_low_streak = 0;
                if (++g_high_streak >= 8 && g_st.auto_lod < 1.00f) {
                    g_st.auto_lod += 0.05f;
                    if (g_st.auto_lod > 1.00f) g_st.auto_lod = 1.00f;
                    g_high_streak = 0;
                    vt_build_shm(&g_st.shm, g_st.cfg.preset, &g_st.sliders, g_st.auto_lod);
                    push_shm_to_game(&g_st);
                }
            }
        }
        /* Dynamic Resolution Scaling (DRS): smoothly scales down within boot VRAM ceiling */
        if (g_st.cfg.drs > 0u && g_st.drs_max_pct >= 47u) {
            float target = (float)g_st.cfg.drs;
            uint32_t floor_pct = (g_st.drs_max_pct > 60u) ? (g_st.drs_max_pct - 15u) : 45u;
            if (floor_pct < 45u) floor_pct = 45u;
            if (g_st.live_fps < target - 2.5f) {
                int sharp_drop = (g_st.live_fps < target - 5.0f);
                g_drs_high_streak = 0;
                if ((sharp_drop || ++g_drs_low_streak >= 2) && g_st.drs_pct > floor_pct) {
                    uint32_t step = sharp_drop ? 4u : 2u;
                    uint32_t next_pct = (g_st.drs_pct >= floor_pct + step) ? (g_st.drs_pct - step) : floor_pct;
                    g_drs_low_streak = 0;
                    push_drs_scale_to_game(&g_st, next_pct);
                }
            } else if (g_st.live_fps >= target - 0.5f) {
                g_drs_low_streak = 0;
                if (++g_drs_high_streak >= 6 && g_st.drs_pct < g_st.drs_max_pct) {
                    uint32_t next_pct = (g_st.drs_pct + 2u <= g_st.drs_max_pct) ? (g_st.drs_pct + 2u) : g_st.drs_max_pct;
                    g_drs_high_streak = 0;
                    push_drs_scale_to_game(&g_st, next_pct);
                }
            }
        }
    }
    g_last_fc = fc;

    /* Sample live FrameGen telemetry from FG_RT_CTX_RVA if active */
    {
        struct fg_rt_ctx fctx;
        if (g_io.read_mem((uint32_t)g_st.game_pid, g_st.game_base + FG_RT_CTX_RVA,
                          (uint8_t *)&fctx, sizeof(fctx)) == 0 &&
            fctx.reg_state != 0u) {
            g_st.fg_flips     = fctx.fg_flip_cnt;
            g_st.fg_skips     = fctx.fg_skip_cnt;
            g_st.fg_avg_dt_us = fctx.avg_dt_us;
            g_st.fg_rate      = (uint32_t)fctx.game_flip_rate;
            g_st.fg_reg_state = fctx.reg_state;
            if (fctx.exec_mode == 5u)
                g_st.is_pro = 1; /* PSSR active -> definitely PS5 Pro */
            if (g_st.vrr_on < 0 && fctx.fg_buf_va != 0ull) {
                struct fg_pace_ctl sched;
                if (g_io.read_mem((uint32_t)g_st.game_pid,
                                  fctx.fg_buf_va + FG_SCRATCH_OFF + FG_SCHED_OFF,
                                  (uint8_t *)&sched, sizeof(sched)) == 0 &&
                    sched.vrr_probed && sched.vrr_on >= 0) {
                    g_st.vrr_on     = sched.vrr_on;
                    g_st.vrr_min_hz = sched.vrr_min_hz;
                    g_st.vrr_max_hz = sched.vrr_max_hz;
                }
            }
        }
    }

    /* Sample live LFC telemetry from LFC_RT_CTX_RVA if active */
    {
        struct lfc_rt_ctx lctx;
        g_st.lfc_rate = -1;
        if (g_io.read_mem((uint32_t)g_st.game_pid, g_st.game_base + LFC_RT_CTX_RVA,
                          (uint8_t *)&lctx, sizeof(lctx)) == 0 &&
            lctx.flips != 0u && !lctx.off) {
            g_st.lfc_rate    = lctx.held_rate >= 0 ? lctx.held_rate : lctx.game_flip_rate;
            g_st.lfc_changes = lctx.rate_changes;
        }
    }
}

void vt_bridge_shutdown(void) {
    vt_web_stop(g_srv_fd);
    g_srv_fd = -1;
}

void vt_bridge_reload_config(void) {
    vt_config_load(&g_st.cfg, VT_CONFIG_PATH);
    g_st.lod_lock     = g_st.cfg.lod_lock;
    g_st.sky_fix      = g_st.cfg.sky_fix;
    g_st.quality_lock = g_st.cfg.quality_lock;
    vt_sliders_from_preset(&g_st.sliders, g_st.cfg.preset);
    if (g_st.cfg.sliders_custom) {
        g_st.sliders.saturation  = g_st.cfg.sl_saturation;
        g_st.sliders.contrast    = g_st.cfg.sl_contrast;
        g_st.sliders.exposure    = g_st.cfg.sl_exposure;
        g_st.sliders.bloom       = g_st.cfg.sl_bloom;
        g_st.sliders.neon_boost  = g_st.cfg.sl_neon_boost;
        g_st.sliders.black_level = g_st.cfg.sl_black_level;
        g_st.sliders.hdr_white   = g_st.cfg.sl_hdr_white;
        g_st.sliders.color_temp  = g_st.cfg.sl_color_temp;
        g_st.sliders.shadow_dist = g_st.cfg.sl_shadow_dist;
        g_st.sliders.lod_mult    = g_st.cfg.sl_lod_mult;
        vt_sliders_clamp(&g_st.sliders);
    }
    g_st.sliders.no_vignette  = g_st.cfg.no_vignette ? 1u : 0u;
    g_st.sliders.no_grain     = g_st.cfg.no_grain ? 1u : 0u;
    g_st.sliders.no_ca        = g_st.cfg.no_ca ? 1u : 0u;
    g_st.sliders.no_lens_dist = g_st.cfg.no_lens_dist ? 1u : 0u;
    vt_build_shm(&g_st.shm, g_st.cfg.preset, &g_st.sliders, g_st.auto_lod);
}

const struct vt_config *vt_bridge_config(void) {
    return &g_st.cfg;
}
