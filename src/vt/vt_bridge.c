/* vt_bridge.c -- ViceTuner live modules & HTTP Web UI bridge. */
#include "offsets.h"
#include "build_profile.h"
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
static int                 g_drs_manual_lock = 0;
static int                 g_pause_120_active = 0;
static int                 g_minigame_30_active = 0;
static uint32_t            g_pad_combo_held = 0;
static int                 g_pad_shortcut_hooked = 0;
static unsigned long       g_last_shortcut_ms = 0;
static unsigned long       g_last_xom_ms = 0;
static uint32_t            g_xom_last_logged_us = 0;
static uint8_t             g_xom_last_logged_lock = 0xffu;
static int                 g_xom_lod_owned = 0;
static uint32_t            g_xom_last_logged_lod = 0u;
static uint32_t            g_xom_fwtimer_rva = 0u;
static uint32_t            g_xom_cand_rva = 0u;
static uint32_t            g_xom_cand_fc = 0u;
static uint32_t            g_xom_cand_ms = 0u;
static uint32_t            g_xom_last_fc = 0u;
static unsigned long       g_xom_scan_ms = 0;
static uint32_t            g_xom_scan_lo = 0u;
static uint32_t            g_xom_scan_hi = 0u;
static int                 g_xom_scan_bounds_set = 0;
static uint32_t            g_xom_bss_lo = 0u;
static uint32_t            g_xom_bss_hi = 0u;
static int                 g_xom_bss_bounds_set = 0;
static unsigned long       g_xom_attach_ms = 0;
static uint32_t            g_xom_scan_attempts = 0u;
static int                 g_xom_scan_logged = 0;
static int                 g_xom_gfx_scan_logged = 0;
static int                 g_xom_gfx_miss_logged = 0;
static uint32_t            g_xom_reject_rvas[8];
static uint32_t            g_xom_reject_n = 0u;
struct xom_gfx_stock {
    uint32_t shad, fsr, gi, refl, bvh, soft, vol_l, vol_r, fps;
    uint8_t  rt_lod_shad, rt_shad, mb;
    float    lod;
};
struct xom_gfx_cfg_snap {
    uint32_t low_shadows, low_reflections, low_volumetric, low_bvh, pro_rt_half, res_pct;
    uint32_t fps, motion_blur, lod_scale;
};
static uint32_t            g_xom_gfx_ptr_rva = 0u;
static uint64_t            g_xom_gfx_mgr_va = 0ull;
static uint32_t            g_xom_gfx_pending_delta = 0u;
static struct xom_gfx_stock g_xom_gfx_stock;
static struct xom_gfx_cfg_snap g_xom_last_gfx_cfg;
static unsigned long       g_xom_gfx_scan_ms = 0;
static int                 g_xom_gfx_dirty = 0;
static int                 g_xom_gfx_owned = 0;
static int                 g_xom_gfx_live = 0;
static int                 g_xom_res_live = 0;
static int                 g_xom_gfx_reapply_check = 0;
static int                 g_xom_gfx_fail_cnt = 0;
static int                 g_xom_univ_boot_done = 0;
static uint32_t            g_xom_dyn_ft_us_rva = 0u;
static uint32_t            g_xom_ft_cands[16];
static uint32_t            g_xom_ft_cand_n = 0u;
static uint32_t            g_xom_ft_want_us = 0u;
static unsigned long       g_xom_univ_last_reapply_ms = 0;
static struct vt_xom_rx_addrs g_xom_rx;
static unsigned long       g_last_xom_rx_ms = 0;
static int                 g_xom_ft_ptr_synced = 0;
static int                 g_proc_suspended = 0;
static unsigned long       g_suspend_quiet_until_ms = 0;
static unsigned long       g_xom_write_backoff_until_ms = 0;
static uint32_t            g_xom_write_fail_streak = 0;
static int                 g_cfg_save_dirty = 0;
static unsigned long       g_cfg_save_due_ms = 0;
static int                 g_sky_fix_owned = 0;
static int                 g_lod_lock_owned = 0;
static int                 g_quality_lock_owned = 0;

/* DualSense L1 (0x0400) + R1 (0x0800) + D-Pad / R3 (0x0004); require L2 (0x0100) & R2 (0x0200) released */
#define VT_PAD_L1_R1_MASK      0x00000c00u
#define VT_PAD_SHOULDER_MASK   0x00000f00u
#define VT_PAD_R3              0x00000004u
#define VT_PAD_DPAD_UP         0x00000010u
#define VT_PAD_DPAD_RIGHT      0x00000020u
#define VT_PAD_DPAD_DOWN       0x00000040u
#define VT_PAD_DPAD_LEFT       0x00000080u
#define VT_PAD_SHORTCUT_MASK   (0x000000f0u | VT_PAD_R3)

static unsigned long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long)((uint64_t)t.tv_sec * 1000ull + (uint64_t)t.tv_nsec / 1000000ull);
}

static void push_shm_to_game(struct vt_state *st) {
    const struct vt_build_profile *prof = vt_profile_get();
    if (!st->game_attached || st->xom_mode || !g_io.write_mem) return;
    g_io.write_mem((uint32_t)st->game_pid,
                   st->game_base + prof->vt_tc_shm_rva + 8u,
                   (const uint8_t *)&st->shm.enabled,
                   sizeof(st->shm) - 8u);
}

static void sync_camera_hooks(struct vt_state *st);

static void push_camera_to_game(struct vt_state *st) {
    const struct vt_build_profile *prof = vt_profile_get();
    if (!st->game_attached || st->xom_mode || !g_io.write_mem || !prof->has_camera_hooks) return;
    g_io.write_mem((uint32_t)st->game_pid,
                   st->game_base + prof->vt_cam_shm_rva,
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
    const struct vt_build_profile *prof = vt_profile_get();
    if (!st->game_attached || st->xom_mode || !g_io.write_mem) return;
    uint32_t pid = (uint32_t)st->game_pid;
    uint64_t base = st->game_base;
    /* Only restore stock bytes for groups ViceTuner itself enabled, so external
     * ps-patch-system / VI-Patch patches (e.g. "No Dark Edges", #97) stay intact. */
    if (prof->has_sky_fix) {
        const struct vt_patch_site *sky_sites =
            prof->exact_ctx ? VT_SKY_FIX_SITES : VT_SKY_FIX_SITES_003;
        if (st->sky_fix) {
            apply_patch_group(pid, base, sky_sites, VT_SKY_FIX_COUNT, 1);
            g_sky_fix_owned = 1;
        } else if (g_sky_fix_owned) {
            apply_patch_group(pid, base, sky_sites, VT_SKY_FIX_COUNT, 0);
            g_sky_fix_owned = 0;
        }
    }
    if (!prof->has_antidowngrade) return;
    {
        const struct vt_patch_site *lod_sites =
            prof->exact_ctx ? VT_LOD_LOCK_SITES : VT_LOD_LOCK_SITES_003;
        const struct vt_patch_site *qual_sites =
            prof->exact_ctx ? VT_QUALITY_LOCK_SITES : VT_QUALITY_LOCK_SITES_003;
        if (st->lod_lock) {
            apply_patch_group(pid, base, lod_sites, VT_LOD_LOCK_COUNT, 1);
            g_lod_lock_owned = 1;
        } else if (g_lod_lock_owned) {
            apply_patch_group(pid, base, lod_sites, VT_LOD_LOCK_COUNT, 0);
            g_lod_lock_owned = 0;
        }
        if (st->quality_lock) {
            apply_patch_group(pid, base, qual_sites, VT_QUALITY_LOCK_COUNT, 1);
            g_quality_lock_owned = 1;
        } else if (g_quality_lock_owned) {
            apply_patch_group(pid, base, qual_sites, VT_QUALITY_LOCK_COUNT, 0);
            g_quality_lock_owned = 0;
        }
    }
}

static int vt_mem_write_verify(vt_mem_read_fn read_mem, vt_mem_write_fn write_mem,
                               uint32_t pid, uint64_t addr, const uint8_t *data, uint32_t len) {
    uint8_t rb[256];
    if (!read_mem || !write_mem || len == 0u || len > sizeof(rb))
        return 0;
    if (write_mem(pid, addr, data, len) != 0 || read_mem(pid, addr, rb, len) != 0)
        return 0;
    return memcmp(rb, data, len) == 0;
}

enum vt_hook_rc vt_install_cave_hook(vt_mem_read_fn read_mem, vt_mem_write_fn write_mem,
                                     uint32_t pid,
                                     uint64_t cave_addr, const uint8_t *cave_bytes, uint32_t cave_len,
                                     uint64_t site_addr, const uint8_t *orig_bytes,
                                     const uint8_t *patch_bytes, uint32_t site_len) {
    uint8_t site_cur[32];
    uint8_t cave_orig[256];
    uint32_t i;
    int cave_matches = 0;

    if (!read_mem || !write_mem || site_len == 0u || site_len > sizeof(site_cur) ||
        cave_len == 0u || cave_len > sizeof(cave_orig))
        return VT_HOOK_WRITE_FAIL;

    if (read_mem(pid, site_addr, site_cur, site_len) != 0)
        return VT_HOOK_WRITE_FAIL;
    if (memcmp(site_cur, patch_bytes, site_len) == 0)
        return VT_HOOK_ALREADY;
    if (memcmp(site_cur, orig_bytes, site_len) != 0)
        return VT_HOOK_MISMATCH;

    if (read_mem(pid, cave_addr, cave_orig, cave_len) != 0)
        return VT_HOOK_WRITE_FAIL;
    if (memcmp(cave_orig, cave_bytes, cave_len) == 0) {
        cave_matches = 1;
    } else {
        for (i = 0u; i < cave_len; i++) {
            if (cave_orig[i] != 0x00 && cave_orig[i] != 0x90 && cave_orig[i] != 0xcc)
                return VT_HOOK_CAVE_BUSY;
        }
    }

    /* Step 1: Write cave bytes and verify byte-for-byte before touching the jump site. */
    if (!cave_matches && !vt_mem_write_verify(read_mem, write_mem, pid, cave_addr, cave_bytes, cave_len)) {
        if (!vt_mem_write_verify(read_mem, write_mem, pid, cave_addr, cave_orig, cave_len))
            return VT_HOOK_ROLLBACK_FAIL;
        return VT_HOOK_WRITE_FAIL;
    }

    /* Step 2: Patch jump site and verify; on failure, roll back both site and cave. */
    if (!vt_mem_write_verify(read_mem, write_mem, pid, site_addr, patch_bytes, site_len)) {
        int rb_ok = 1;
        if (!vt_mem_write_verify(read_mem, write_mem, pid, site_addr, orig_bytes, site_len))
            rb_ok = 0;
        if (!cave_matches && !vt_mem_write_verify(read_mem, write_mem, pid, cave_addr, cave_orig, cave_len))
            rb_ok = 0;
        return rb_ok ? VT_HOOK_WRITE_FAIL : VT_HOOK_ROLLBACK_FAIL;
    }
    return VT_HOOK_OK;
}

enum vt_hook_rc vt_restore_hook_site(vt_mem_read_fn read_mem, vt_mem_write_fn write_mem,
                                     uint32_t pid, uint64_t site_addr,
                                     const uint8_t *orig_bytes, const uint8_t *patch_bytes,
                                     uint32_t site_len) {
    uint8_t cur[32];
    if (!read_mem || !write_mem || site_len == 0u || site_len > sizeof(cur))
        return VT_HOOK_WRITE_FAIL;
    if (read_mem(pid, site_addr, cur, site_len) != 0)
        return VT_HOOK_WRITE_FAIL;
    if (memcmp(cur, orig_bytes, site_len) == 0)
        return VT_HOOK_ALREADY;
    if (memcmp(cur, patch_bytes, site_len) != 0)
        return VT_HOOK_MISMATCH;
    if (!vt_mem_write_verify(read_mem, write_mem, pid, site_addr, orig_bytes, site_len))
        return VT_HOOK_WRITE_FAIL;
    return VT_HOOK_OK;
}

static enum vt_hook_rc g_tc_hook_rc  = VT_HOOK_ALREADY;
static enum vt_hook_rc g_fov_hook_rc = VT_HOOK_ALREADY;
static enum vt_hook_rc g_asp_hook_rc = VT_HOOK_ALREADY;

static void install_timecycle_hook(struct vt_state *st) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint32_t pid = (uint32_t)st->game_pid;
    uint64_t base = st->game_base;
    uint8_t tc_orig[7], tc_patch[7], tc_cave[160];
    enum vt_hook_rc rc;
    if (!g_io.read_mem || !g_io.write_mem) return;
    vt_tc_build_hook(prof->vt_tc_hook_rva, prof->tc_cave_rva,
                     prof->vt_tc_shm_rva, prof->vt_tc_update_rva, prof->vt_tc_render_rva,
                     prof->vt_tc_var_count, prof->vt_tc_canary_rva,
                     tc_orig, tc_patch, tc_cave);
    if (g_io.write_mem(pid, base + prof->vt_tc_shm_rva, (const uint8_t *)&st->shm, sizeof(st->shm)) != 0) {
        g_tc_hook_rc = VT_HOOK_WRITE_FAIL;
        if (g_io.log_fn) g_io.log_fn("WARN", "vt: timecycle SHM write failed, skipping hook");
        return;
    }
    rc = vt_install_cave_hook(g_io.read_mem, g_io.write_mem, pid,
                              base + prof->tc_cave_rva, tc_cave, (uint32_t)sizeof(tc_cave),
                              base + prof->vt_tc_hook_rva, tc_orig, tc_patch, 7u);
    g_tc_hook_rc = rc;
    if (rc == VT_HOOK_OK) {
        if (g_io.log_fn) g_io.log_fn("OK", "vt: timecycle ReShade hook installed (0x%x)", prof->tc_cave_rva);
    } else if (rc == VT_HOOK_ALREADY) {
        push_shm_to_game(st);
    } else if (rc == VT_HOOK_MISMATCH) {
        if (g_io.log_fn) g_io.log_fn("WARN", "vt: timecycle hook bytes mismatch");
    } else if (rc == VT_HOOK_CAVE_BUSY) {
        if (g_io.log_fn) g_io.log_fn("WARN", "vt: timecycle cave 0x%x busy (another patch active), skipping", prof->tc_cave_rva);
    } else {
        if (g_io.log_fn) g_io.log_fn("WARN", "vt: timecycle hook install failed (rc=%d)", (int)rc);
    }
}

/* Lazy camera hooks (#95): leave eboot.bin 100% stock when FOV == 1.00x and Aspect == 16:9
 * so planar mirror reflections (and VI-Patch FOV/UW) are completely untouched at stock settings. */
static void sync_camera_hooks(struct vt_state *st) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint32_t pid = (uint32_t)st->game_pid;
    uint64_t base = st->game_base;
    int want_fov = (st->cam_shm.fov_scale != 0.0f);
    int want_asp = (st->cam_shm.aspect_scale != 0.0f);
    int fov_inst = 0, asp_inst = 0;
    uint8_t fov_orig[8], fov_patch[8], fov_cave[45];
    uint8_t asp_orig[8], asp_patch[8], asp_cave[28];
    if (!g_io.read_mem || !g_io.write_mem || !prof->has_camera_hooks) return;
    vt_camera_build_hooks(prof->vt_cam_fov_rva, prof->cam_fov_cave_rva,
                          prof->vt_cam_asp_rva, prof->cam_asp_cave_rva,
                          prof->vt_cam_shm_rva, prof->vt_cam_asp_stack_disp,
                          prof->vt_cam_fov_reg_modrm,
                          fov_orig, fov_patch, fov_cave,
                          asp_orig, asp_patch, asp_cave);
    if (want_fov) {
        enum vt_hook_rc rc = vt_install_cave_hook(
            g_io.read_mem, g_io.write_mem, pid,
            base + prof->cam_fov_cave_rva, fov_cave, (uint32_t)sizeof(fov_cave),
            base + prof->vt_cam_fov_rva, fov_orig, fov_patch, 8u);
        g_fov_hook_rc = rc;
        if (rc == VT_HOOK_OK) fov_inst = 1;
        else if (rc == VT_HOOK_CAVE_BUSY && g_io.log_fn)
            g_io.log_fn("WARN", "vt: camera FOV cave 0x%x busy, skipping", prof->cam_fov_cave_rva);
        else if (rc == VT_HOOK_MISMATCH && g_io.log_fn)
            g_io.log_fn("WARN", "vt: camera FOV site 0x%x bytes mismatch (another patch active), skipping", prof->vt_cam_fov_rva);
        else if (rc < VT_HOOK_CAVE_BUSY && g_io.log_fn)
            g_io.log_fn("WARN", "vt: camera FOV hook write/rollback error (rc=%d)", (int)rc);
    } else {
        enum vt_hook_rc rc = vt_restore_hook_site(
            g_io.read_mem, g_io.write_mem, pid,
            base + prof->vt_cam_fov_rva, fov_orig, fov_patch, 8u);
        if (rc == VT_HOOK_OK && g_io.log_fn)
            g_io.log_fn("INFO", "vt: camera FOV hook restored to stock");
        g_fov_hook_rc = VT_HOOK_ALREADY;
    }
    if (want_asp) {
        enum vt_hook_rc rc = vt_install_cave_hook(
            g_io.read_mem, g_io.write_mem, pid,
            base + prof->cam_asp_cave_rva, asp_cave, (uint32_t)sizeof(asp_cave),
            base + prof->vt_cam_asp_rva, asp_orig, asp_patch, 8u);
        g_asp_hook_rc = rc;
        if (rc == VT_HOOK_OK) asp_inst = 1;
        else if (rc == VT_HOOK_CAVE_BUSY && g_io.log_fn)
            g_io.log_fn("WARN", "vt: camera aspect cave 0x%x busy, skipping", prof->cam_asp_cave_rva);
        else if (rc == VT_HOOK_MISMATCH && g_io.log_fn)
            g_io.log_fn("WARN", "vt: camera aspect site 0x%x bytes mismatch (another patch active), skipping", prof->vt_cam_asp_rva);
        else if (rc < VT_HOOK_CAVE_BUSY && g_io.log_fn)
            g_io.log_fn("WARN", "vt: camera aspect hook write/rollback error (rc=%d)", (int)rc);
    } else {
        enum vt_hook_rc rc = vt_restore_hook_site(
            g_io.read_mem, g_io.write_mem, pid,
            base + prof->vt_cam_asp_rva, asp_orig, asp_patch, 8u);
        if (rc == VT_HOOK_OK && g_io.log_fn)
            g_io.log_fn("INFO", "vt: camera aspect hook restored to stock");
        g_asp_hook_rc = VT_HOOK_ALREADY;
    }
    if (g_io.log_fn && (fov_inst || asp_inst)) {
        g_io.log_fn("OK", "vt: camera hooks installed (%s%s%s)",
                    fov_inst ? "FOV" : "", (fov_inst && asp_inst) ? "/" : "", asp_inst ? "Aspect" : "");
    }
}

static float xom_effective_lod(const struct vt_state *st) {
    float base_lod = (st->cfg.lod_scale > 0u) ? ((float)st->cfg.lod_scale / 100.0f) : 1.0f;
    float eff = base_lod * st->auto_lod;
    if (eff < 0.50f) eff = 0.50f;
    if (eff > 1.00f) eff = 1.00f;
    return eff;
}

static int xom_write_mem(uint32_t pid, uint64_t addr, const uint8_t *data, uint32_t len) {
    vt_mem_write_fn fn = g_io.write_rw_mem ? g_io.write_rw_mem : g_io.write_mem;
    if (!fn)
        return -1;
    return fn(pid, addr, data, len);
}

static void xom_apply_lod_now(struct vt_state *st) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint32_t pid, cur_lod_bits = 0u, want_lod_bits = 0u;
    float cur_lod = 0.0f, want_lod;
    int want_custom;

    if (!st->game_attached || !st->xom_mode || !g_io.read_mem ||
        !(g_io.write_rw_mem || g_io.write_mem))
        return;
    if (prof->g_lod_scale_rva == 0u)
        return;
    want_custom = (st->cfg.lod_scale > 0u || st->auto_lod < 0.999f);
    if (!want_custom && !g_xom_lod_owned)
        return;

    pid = (uint32_t)st->game_pid;
    if (g_io.read_mem(pid, st->game_base + prof->g_lod_scale_rva,
                      (uint8_t *)&cur_lod_bits, 4u) != 0)
        return;
    memcpy(&cur_lod, &cur_lod_bits, 4u);
    if (!(cur_lod >= 0.1f && cur_lod <= 4.0f))
        return;

    want_lod = want_custom ? xom_effective_lod(st) : 1.0f;
    memcpy(&want_lod_bits, &want_lod, 4u);
    if (cur_lod_bits != want_lod_bits) {
        if (xom_write_mem(pid, st->game_base + prof->g_lod_scale_rva,
                          (const uint8_t *)&want_lod_bits, 4u) == 0) {
            g_xom_lod_owned = want_custom ? 1 : 0;
            if (g_io.log_fn && g_xom_last_logged_lod != want_lod_bits) {
                g_xom_last_logged_lod = want_lod_bits;
                g_io.log_fn("OK", "xom: applied data-only LOD scale %.2fx (base %u%%, auto %.2fx)",
                            (double)want_lod,
                            st->cfg.lod_scale ? st->cfg.lod_scale : 100u,
                            (double)st->auto_lod);
            }
        }
    } else if (!want_custom) {
        g_xom_lod_owned = 0;
    }
}

/* Track consecutive XOM write failures and apply exponential backoff (2s -> 5s -> 10s)
 * so suspend-to-disk (S4) page-outs never trigger a tight retry loop (#146). */
static void xom_note_write_result(int rc, unsigned long now) {
    if (rc == 0) {
        g_xom_write_fail_streak = 0u;
        g_xom_write_backoff_until_ms = 0ul;
        return;
    }
    if (g_xom_write_fail_streak < 3u)
        g_xom_write_fail_streak++;
    {
        unsigned long delay = (g_xom_write_fail_streak == 1u) ? 2000ul
                            : ((g_xom_write_fail_streak == 2u) ? 5000ul : 10000ul);
        g_xom_write_backoff_until_ms = now + delay;
    }
}

/* Keep arena-local fallback target_ft_us & dynamic g_TargetFrameTimeUs pointer
 * in sync for FG_RUNTIME_BLOB running inside the Retail XO MAP_ANON arena. */
static void xom_sync_arena_ft(struct vt_state *st, uint32_t want_fps) {
    uint32_t pid;
    if (!st->game_attached || !st->xom_mode || !g_xom_rx.rx_active)
        return;
    pid = (uint32_t)st->game_pid;
    if (g_xom_rx.ft_fallback_va != 0ull) {
        uint32_t us = 1000000u / (want_fps ? want_fps : 60u);
        (void)xom_write_mem(pid, g_xom_rx.ft_fallback_va, (const uint8_t *)&us, 4u);
    }
    if (g_xom_rx.ft_ptr_va != 0ull && !g_xom_ft_ptr_synced && g_xom_dyn_ft_us_rva != 0u) {
        uint64_t va = st->game_base + (uint64_t)g_xom_dyn_ft_us_rva;
        if (xom_write_mem(pid, g_xom_rx.ft_ptr_va, (const uint8_t *)&va, 8u) == 0) {
            g_xom_ft_ptr_synced = 1;
            if (g_io.log_fn)
                g_io.log_fn("OK", "xom_rx: linked dynamic g_TargetFrameTimeUs @ 0x%x to FG runtime",
                            g_xom_dyn_ft_us_rva);
        }
    }
}

static uint8_t xom_120hz_requested_lock(uint32_t fps) {
    if (fps >= 90u) return 1u; /* SetFlipRate(0) = 120 Hz */
    if (fps >= 50u) return 2u; /* SetFlipRate(1) = 60 Hz  */
    if (fps >= 35u) return 3u; /* SetFlipRate(2) = 40 Hz  */
    return 2u;                 /* 30 FPS: PS5 rejects rate=3; hold 60 Hz */
}

/* Safe XOM Data-Only keepalive (FW 14.xx retail without kstuff):
 * Touches ONLY verified rw- data globals (never .text or executable caves).
 * Uses COW-safe mdbg_copyin() / ptwalk_write_rw_only() via write_rw_mem. */
static void xom_keepalive_tick(struct vt_state *st, unsigned long now) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint32_t pid, want_fps, want_us, cur_us = 0u, cur_f = 0u;
    uint32_t floor_bits = 0x39aec33eu; /* 1/3000s (1.0x speed) */
    uint8_t cur_mb = 1u, want_mb, applied = 0u;
    uint8_t want_lock = 0xffu;
    uint64_t base;

    if (!st->game_attached || !st->xom_mode || !g_io.read_mem ||
        !(g_io.write_rw_mem || g_io.write_mem) || g_proc_suspended)
        return;
    if (g_xom_write_backoff_until_ms != 0ul && now < g_xom_write_backoff_until_ms)
        return;
    pid = (uint32_t)st->game_pid;
    base = st->game_base;

    if (prof->g_min_frame_sec_rva != 0u &&
        g_io.read_mem(pid, base + prof->g_min_frame_sec_rva, (uint8_t *)&cur_f, 4u) == 0 &&
        cur_f != floor_bits) {
        if (xom_write_mem(pid, base + prof->g_min_frame_sec_rva, (const uint8_t *)&floor_bits, 4u) != 0) {
            xom_note_write_result(-1, now);
            return;
        }
        xom_note_write_result(0, now);
    }
    if (prof->g_target_frame_sec_rva != 0u &&
        g_io.read_mem(pid, base + prof->g_target_frame_sec_rva, (uint8_t *)&cur_f, 4u) == 0 &&
        cur_f != floor_bits) {
        if (xom_write_mem(pid, base + prof->g_target_frame_sec_rva, (const uint8_t *)&floor_bits, 4u) != 0) {
            xom_note_write_result(-1, now);
            return;
        }
        xom_note_write_result(0, now);
    }

    want_mb = st->cfg.motion_blur ? 1u : 0u;
    if (prof->g_motion_blur_rva != 0u &&
        g_io.read_mem(pid, base + prof->g_motion_blur_rva, &cur_mb, 1u) == 0 &&
        cur_mb != want_mb) {
        if (xom_write_mem(pid, base + prof->g_motion_blur_rva, &want_mb, 1u) != 0) {
            xom_note_write_result(-1, now);
            return;
        }
        xom_note_write_result(0, now);
    }

    xom_apply_lod_now(st);

    if (!g_pause_120_active) {
        want_fps = g_minigame_30_active ? 30u : (st->cfg.fps ? st->cfg.fps : 60u);
        want_us = 1000000u / want_fps;
        if (st->hz120_active && !g_xom_rx.fg_active)
            want_lock = xom_120hz_requested_lock(want_fps);
        if (prof->g_target_frametime_us_rva != 0u &&
            g_io.read_mem(pid, base + prof->g_target_frametime_us_rva, (uint8_t *)&cur_us, 4u) == 0 &&
            cur_us != 0u && cur_us != want_us) {
            if (xom_write_mem(pid, base + prof->g_target_frametime_us_rva,
                              (const uint8_t *)&want_us, 4u) == 0) {
                xom_note_write_result(0, now);
                if (prof->g_requested_framelock_rva != 0u)
                    xom_write_mem(pid, base + prof->g_requested_framelock_rva, &want_lock, 1u);
                if (g_io.log_fn && g_xom_last_logged_us != want_us) {
                    g_xom_last_logged_us = want_us;
                    g_io.log_fn("OK", "xom: applied data-only FPS target %u (%u -> %u us)",
                                want_fps, cur_us, want_us);
                }
            } else {
                xom_note_write_result(-1, now);
                return;
            }
        } else if (st->hz120_active && !g_xom_rx.fg_active && prof->g_requested_framelock_rva != 0u) {
            uint8_t cur_lock = 0xffu;
            if (g_io.read_mem(pid, base + prof->g_requested_framelock_rva, &cur_lock, 1u) == 0 &&
                cur_lock != want_lock) {
                (void)xom_write_mem(pid, base + prof->g_requested_framelock_rva, &want_lock, 1u);
            }
        }
    }

    if (prof->g_applied_framelock_rva != 0u &&
        g_io.read_mem(pid, base + prof->g_applied_framelock_rva, &applied, 1u) == 0) {
        st->xom_applied_lock = applied;
        if (g_io.log_fn && applied != g_xom_last_logged_lock && g_xom_last_logged_us != 0u) {
            g_xom_last_logged_lock = applied;
            g_io.log_fn("INFO", "xom: game g_applied_framelock=%u (target %u FPS)",
                        (unsigned)applied, st->cfg.fps ? st->cfg.fps : 60u);
        }
    }
}

/* Read-only live FPS telemetry for XOM Data-Only mode:
 * Reads RAGE fwTimer's 28-byte system timer block in verified PH7 rw- .bss
 * (0x0e76ac80 on 01.000-01.002; auto-located via 7-field invariant on 01.003+).
 * Never touches .text or writes anything. */
struct vt_fw_sys_timer {
    uint32_t cur_time_ms;   /* +0x00: system time in ms */
    uint32_t frame_count;   /* +0x04: ++1 every frame (gameplay, menus, pause) */
    uint32_t prev_time_ms;  /* +0x08: previous frame's cur_time_ms */
    float    dt_sec;        /* +0x0c: frame dt in seconds */
    uint32_t dt_ms;         /* +0x10: trunc(dt_sec * 1000.0f) */
    float    inv_dt;        /* +0x14: 1.0f / dt_sec */
    float    frac_ms;       /* +0x18: fractional ms remainder [0.0f, 1.0f) */
};
_Static_assert(sizeof(struct vt_fw_sys_timer) == 28u, "vt_fw_sys_timer must be 28 bytes");

static int fw_sys_timer_plausible(const struct vt_fw_sys_timer *t) {
    float prod;
    uint32_t exp_ms, diff_ms;
    if (t->frame_count == 0u || t->cur_time_ms == 0u)
        return 0;
    if (!(t->dt_sec >= 0.002f && t->dt_sec <= 0.5f))
        return 0;
    if (!(t->inv_dt >= 2.0f && t->inv_dt <= 500.0f))
        return 0;
    prod = t->dt_sec * t->inv_dt;
    if (!(prod >= 0.999f && prod <= 1.001f))
        return 0;
    if (t->dt_ms > 505u)
        return 0;
    exp_ms = (uint32_t)(t->dt_sec * 1000.0f);
    if (t->dt_ms + 1u < exp_ms || t->dt_ms > exp_ms + 1u)
        return 0;
    diff_ms = t->cur_time_ms - t->prev_time_ms;
    if (diff_ms > 505u)
        return 0;
    if (diff_ms + 1u < t->dt_ms || diff_ms > t->dt_ms + 2u)
        return 0;
    if (!(t->frac_ms >= 0.0f && t->frac_ms < 1.001f))
        return 0;
    return 1;
}

static int xom_rva_rejected(uint32_t rva) {
    uint32_t i;
    for (i = 0u; i < g_xom_reject_n; i++) {
        if (g_xom_reject_rvas[i] == rva)
            return 1;
    }
    return 0;
}

static int xom_scan_fwtimer_range(uint32_t pid, uint64_t base,
                                  uint32_t lo, uint32_t hi,
                                  uint32_t *out_rva, struct vt_fw_sys_timer *out_t) {
    uint8_t buf[4096u + 32u];
    uint32_t cur = lo & ~3u;
    uint32_t carry = 0u;
    if (hi <= cur || hi - cur < sizeof(struct vt_fw_sys_timer))
        return 0;
    while (cur < hi) {
        /* Strictly single-page aligned reads (<= 4 KB) to avoid cross-page faults in mdbg_copyout */
        uint32_t page_end = (cur & ~0xfffu) + 0x1000u;
        uint32_t chunk_end = (page_end < hi) ? page_end : hi;
        uint32_t rd = chunk_end - cur;
        if (rd == 0u)
            break;
        if (g_io.read_mem(pid, base + cur, buf + carry, rd) == 0) {
            uint32_t total = carry + rd;
            uint32_t win_base = cur - carry;
            uint32_t off;
            for (off = 0u; off + (uint32_t)sizeof(struct vt_fw_sys_timer) <= total; off += 4u) {
                struct vt_fw_sys_timer t;
                uint32_t rva = win_base + off;
                if (xom_rva_rejected(rva))
                    continue;
                memcpy(&t, buf + off, sizeof(t));
                if (fw_sys_timer_plausible(&t)) {
                    *out_rva = rva;
                    *out_t = t;
                    return 1;
                }
            }
            carry = (total >= 24u) ? 24u : total;
            memmove(buf, buf + (total - carry), carry);
        } else {
            carry = 0u;
        }
        cur = chunk_end;
    }
    return 0;
}

static void xom_fps_tick(struct vt_state *st, unsigned long now) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint32_t pid;
    uint64_t base;
    unsigned long dt;

    if (!st->game_attached || !st->xom_mode || !g_io.read_mem)
        return;
    if (now - g_last_fps_ms < 500u)
        return;
    dt = now - g_last_fps_ms;
    g_last_fps_ms = now;
    pid = (uint32_t)st->game_pid;
    base = st->game_base;

    /* 1. Already locked: single 4-byte atomic read of fwTimer::sm_uSystemFrameCount */
    if (g_xom_fwtimer_rva != 0u) {
        uint32_t fc = 0u;
        if (g_io.read_mem(pid, base + g_xom_fwtimer_rva + 4u, (uint8_t *)&fc, 4u) != 0)
            return;
        st->shm.frame_count = (uint64_t)fc;
        if (g_xom_last_fc != 0u && fc >= g_xom_last_fc && dt > 0u) {
            uint32_t dfc = fc - g_xom_last_fc;
            float fps = (float)dfc * 1000.0f / (float)dt;
            if (fps <= 240.0f)
                st->live_fps = fps;
            /* XOM Auto-FPS Dynamic LOD: only adjust while actively rendering (>= 10 FPS)
             * and only when direct g_lod_scale_rva is mapped (avoid ApplySettings stutter in generic-xom). */
            if (prof->g_lod_scale_rva != 0u &&
                (st->cfg.auto_fps == 40u || st->cfg.auto_fps == 60u) && st->live_fps >= 10.0f) {
                uint32_t eff_tgt = st->cfg.auto_fps;
                if (st->cfg.fps > 0u && eff_tgt > st->cfg.fps)
                    eff_tgt = st->cfg.fps;
                float target = (float)eff_tgt;
                if (st->live_fps < target - 3.0f) {
                    g_high_streak = 0;
                    if (++g_low_streak >= 3 && st->auto_lod > 0.55f) {
                        st->auto_lod -= 0.05f;
                        if (st->auto_lod < 0.55f) st->auto_lod = 0.55f;
                        g_low_streak = 0;
                        xom_apply_lod_now(st);
                    }
                } else if (st->live_fps >= target - 0.5f) {
                    g_low_streak = 0;
                    if (++g_high_streak >= 8 && st->auto_lod < 1.00f) {
                        st->auto_lod += 0.05f;
                        if (st->auto_lod > 1.00f) st->auto_lod = 1.00f;
                        g_high_streak = 0;
                        xom_apply_lod_now(st);
                    }
                }
            } else if (st->cfg.auto_fps == 0u && st->auto_lod < 0.999f) {
                st->auto_lod = 1.00f;
                g_low_streak = 0;
                g_high_streak = 0;
                xom_apply_lod_now(st);
            }
        }
        g_xom_last_fc = fc;
        return;
    }

    /* 2. Verify pending candidate across two ticks to prove live frame_count progression */
    if (g_xom_cand_rva != 0u) {
        struct vt_fw_sys_timer t;
        if (g_io.read_mem(pid, base + g_xom_cand_rva, (uint8_t *)&t, sizeof(t)) == 0) {
            uint32_t dfc = t.frame_count - g_xom_cand_fc;
            uint32_t dms = t.cur_time_ms - g_xom_cand_ms;
            if (dfc >= 1u && dfc <= 300u && dms >= 50u && dms <= 5000u &&
                fw_sys_timer_plausible(&t)) {
                float fps = (dt > 0u) ? ((float)dfc * 1000.0f / (float)dt) : 0.0f;
                g_xom_fwtimer_rva = g_xom_cand_rva;
                g_xom_cand_rva = 0u;
                g_xom_last_fc = t.frame_count;
                st->shm.frame_count = (uint64_t)t.frame_count;
                if (fps > 0.0f && fps <= 240.0f)
                    st->live_fps = fps;
                if (g_io.log_fn)
                    g_io.log_fn("OK", "xom: live FPS counter locked @ fwTimer 0x%x (%.1f FPS)",
                                g_xom_fwtimer_rva, (double)st->live_fps);
                return;
            }
        }
        if (g_xom_reject_n < (uint32_t)(sizeof(g_xom_reject_rvas) / sizeof(g_xom_reject_rvas[0])))
            g_xom_reject_rvas[g_xom_reject_n++] = g_xom_cand_rva;
        g_xom_cand_rva = 0u;
    }

    /* 3. Bounded read-only discovery (delayed past early boot on Universal XOM) */
    if (prof->fwtimer_sys_rva == 0u && g_xom_attach_ms != 0u && now - g_xom_attach_ms < 8000u)
        return;
    {
        unsigned long throttle_ms = (prof->fwtimer_sys_rva == 0u) ? 2000u : 1000u;
        if (g_xom_scan_ms != 0u && now - g_xom_scan_ms < throttle_ms)
            return;
    }
    g_xom_scan_ms = now;

    if (prof->fwtimer_sys_rva != 0u) {
        struct vt_fw_sys_timer t;
        int in_bounds = (!g_xom_scan_bounds_set ||
                         (prof->fwtimer_sys_rva >= g_xom_scan_lo &&
                          prof->fwtimer_sys_rva + sizeof(t) <= g_xom_scan_hi));
        if (in_bounds &&
            g_io.read_mem(pid, base + prof->fwtimer_sys_rva, (uint8_t *)&t, sizeof(t)) == 0 &&
            fw_sys_timer_plausible(&t)) {
            g_xom_cand_rva = prof->fwtimer_sys_rva;
            g_xom_cand_fc  = t.frame_count;
            g_xom_cand_ms  = t.cur_time_ms;
            return;
        }
    }

    if (prof->fwtimer_sys_hint_rva >= 0x10000u || g_xom_scan_bounds_set) {
        uint32_t lo, hi, hit_rva = 0u;
        struct vt_fw_sys_timer hit_t;
        int found = 0;
        if (g_xom_scan_bounds_set) {
            lo = g_xom_scan_lo;
            hi = g_xom_scan_hi;
        } else {
            lo = (prof->fwtimer_sys_hint_rva - 0x10000u) & ~0xfffu;
            hi = lo + 0x20000u;
        }
        if (hi <= lo || hi - lo < sizeof(struct vt_fw_sys_timer))
            return;
        if (prof->fwtimer_sys_hint_rva >= 0x10000u) {
            uint32_t tight_lo = (prof->fwtimer_sys_hint_rva > lo + 0x200u)
                                    ? (prof->fwtimer_sys_hint_rva - 0x200u) : lo;
            uint32_t tight_hi = (prof->fwtimer_sys_hint_rva + 0x200u < hi)
                                    ? (prof->fwtimer_sys_hint_rva + 0x200u) : hi;
            found = xom_scan_fwtimer_range(pid, base, tight_lo, tight_hi, &hit_rva, &hit_t);
            if (!found)
                found = xom_scan_fwtimer_range(pid, base, lo, hi, &hit_rva, &hit_t);
        } else {
            /* Universal XOM staged scan: fwTimer is ~372 KB below bss_hi on all known builds
             * (0x5d380 on 01.002, 0x5cc50 on 01.003). Start with a gentle 96 KB (24-page) window
             * so we never storm untouched .bss pages during boot. */
            uint32_t s_lo = lo, s_hi = hi;
            if (g_xom_bss_bounds_set && g_xom_bss_hi > 0x80000u) {
                if (g_xom_scan_attempts < 5u) {
                    s_lo = g_xom_bss_hi - 0x68000u;
                    s_hi = g_xom_bss_hi - 0x50000u;
                } else if (g_xom_scan_attempts < 10u) {
                    s_lo = g_xom_bss_hi - 0x80000u;
                    s_hi = g_xom_bss_hi - 0x40000u;
                }
                if (s_lo < lo) s_lo = lo;
                if (s_hi > hi) s_hi = hi;
            }
            if (!g_xom_scan_logged && g_io.log_fn) {
                g_xom_scan_logged = 1;
                g_io.log_fn("INFO", "xom: scanning fwTimer [+0x%x..+0x%x] (stage 1)", s_lo, s_hi);
            }
            if (s_hi > s_lo)
                found = xom_scan_fwtimer_range(pid, base, s_lo, s_hi, &hit_rva, &hit_t);
            if (!found)
                g_xom_scan_attempts++;
        }
        if (found) {
            g_xom_cand_rva = hit_rva;
            g_xom_cand_fc  = hit_t.frame_count;
            g_xom_cand_ms  = hit_t.cur_time_ms;
        } else if (g_xom_reject_n > 0u) {
            /* All candidates were frozen (e.g. game paused in menu); clear rejects for next retry */
            g_xom_reject_n = 0u;
        }
    }
}

/* Safe XOM live CSettingsManager graphics tweaks (rw- heap struct + manager+0x22f0 trigger).
 * Verified identical field offsets across 01.000-01.002 and 01.003.001 via patch_data.h:
 *   +0x0c64 uint32 DirectionalShadowQuality (0..3)
 *   +0x0c68 uint32 FsrQuality (0..4; PS5 Pro PSSR scale: 4=50%, 3=59%, 2=67%, 1=77%)
 *   +0x0c6c uint32 GlobalIlluminationQuality (0..3, PS5 Pro Half-Res RT)
 *   +0x0c88 uint32 ReflectionQuality (0=128px, 1..3=256px)
 *   +0x0cbc uint32 BvhQuality (0..3)
 *   +0x0ce8 float  LodScale
 *   +0x0d30 uint8  MotionBlur
 *   +0x0d54 uint8  RtLODLightShadows (0..1)
 *   +0x0d55 uint8  RtDynamicShadows (0..1)
 *   +0x0d70 uint32 ShadowSoftShadows (0..3)
 *   +0x0da4 uint32 VolumetricsLightingQuality (0..3)
 *   +0x0da8 uint32 VolumetricsRaymarchQuality (0..3)
 *   +0x0e10 uint32 OutputWidth  (3840/2560/1920)
 *   +0x0e14 uint32 OutputHeight (2160/1440/1080)
 *   +0x0e1c uint32 TargetFPS    (30..120)
 *   +0x22f0 uint8  reapply flag (write 1 when +0x22f3 busy == 0) */
#define XOM_GFX_WIN_BASE     0x0c58u
#define XOM_GFX_WIN_SIZE     0x01c8u
#define XOM_GFX_OFF_SHAD     0x0c64u
#define XOM_GFX_OFF_FSR      0x0c68u
#define XOM_GFX_OFF_GI       0x0c6cu
#define XOM_GFX_OFF_REFL     0x0c88u
#define XOM_GFX_OFF_BVH      0x0cbcu
#define XOM_GFX_OFF_LOD      0x0ce8u
#define XOM_GFX_OFF_MB       0x0d30u
#define XOM_GFX_OFF_RT_LOD   0x0d54u
#define XOM_GFX_OFF_RT_SHAD  0x0d55u
#define XOM_GFX_OFF_SOFT     0x0d70u
#define XOM_GFX_OFF_VOL_L    0x0da4u
#define XOM_GFX_OFF_VOL_R    0x0da8u
#define XOM_GFX_OFF_OUT_W    0x0e10u
#define XOM_GFX_OFF_OUT_H    0x0e14u
#define XOM_GFX_OFF_FPS      0x0e1cu
#define XOM_GFX_PENDING_DELTA 0x06a0u /* m_PendingSettings (+0xea8) - m_AppliedSettings (+0x808) */
#define XOM_GFX_OFF_REAPPLY  0x22f0u
#define XOM_GFX_OFF_BUSY     0x22f3u

static int xom_ptr_safe(uint64_t p, uint64_t base, uint32_t text_max_rva) {
    if (p < 0x100000ull || p >= 0x0000800000000000ull || (p & 7ull) != 0ull)
        return 0;
    if (p >= base && p < base + (uint64_t)text_max_rva + 0x10000ull)
        return 0; /* never dereference into execute-only .text */
    return 1;
}

static uint32_t rd_u32_off(const uint8_t *win, uint32_t field_off) {
    uint32_t v = 0u;
    memcpy(&v, win + (field_off - XOM_GFX_WIN_BASE), 4u);
    return v;
}

static uint32_t xom_probe_pending_delta(uint32_t pid, uint64_t mgr,
                                        uint32_t out_w, uint32_t out_h) {
    uint32_t probe_d = XOM_GFX_PENDING_DELTA;
    uint32_t p_tail[4]; /* OutW (+0), OutH (+4), pad (+8), TargetFPS (+12) */
    if (g_io.read_mem(pid, mgr + XOM_GFX_OFF_OUT_W + probe_d,
                      (uint8_t *)p_tail, sizeof(p_tail)) == 0 &&
        p_tail[0] == out_w && p_tail[1] == out_h &&
        p_tail[3] >= 30u && p_tail[3] <= 120u)
        return probe_d;
    for (probe_d = 0x0600u; probe_d <= 0x0800u; probe_d += 8u) {
        if (probe_d == XOM_GFX_PENDING_DELTA)
            continue;
        if (g_io.read_mem(pid, mgr + XOM_GFX_OFF_OUT_W + probe_d,
                          (uint8_t *)p_tail, sizeof(p_tail)) == 0 &&
            p_tail[0] == out_w && p_tail[1] == out_h &&
            p_tail[3] >= 30u && p_tail[3] <= 120u)
            return probe_d;
    }
    return 0u;
}

static int xom_validate_gfx_mgr(uint32_t pid, uint64_t base, uint64_t p1,
                                uint64_t *out_mgr, uint32_t *out_pending_delta,
                                struct xom_gfx_stock *out_stock) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint64_t mgr = 0xa5a5a5a5a5a5a5a5ull;
    uint8_t win[XOM_GFX_WIN_SIZE];
    uint8_t flags[4];
    uint32_t out_w, out_h, fps, shad, fsr, gi, refl, bvh, soft, vol_l, vol_r;
    uint32_t pending_delta = 0u;
    uint8_t mb, rt_lod, rt_shad;
    float lod = 0.0f;

    if (!xom_ptr_safe(p1, base, prof->text_max_rva))
        return 0;
    if (g_io.is_rw_va && !g_io.is_rw_va(pid, p1, 16u))
        return 0;
    if (g_io.read_mem(pid, p1 + 8u, (uint8_t *)&mgr, 8u) != 0 ||
        !xom_ptr_safe(mgr, base, prof->text_max_rva))
        return 0;
    if (g_io.is_rw_va &&
        !g_io.is_rw_va(pid, mgr + XOM_GFX_WIN_BASE, XOM_GFX_OFF_BUSY + 1u - XOM_GFX_WIN_BASE))
        return 0;

    memset(win, 0xa5, sizeof(win));
    if (g_io.read_mem(pid, mgr + XOM_GFX_WIN_BASE, win, (uint32_t)sizeof(win)) != 0)
        return 0;
    out_w = rd_u32_off(win, XOM_GFX_OFF_OUT_W);
    out_h = rd_u32_off(win, XOM_GFX_OFF_OUT_H);
    if (!((out_w == 3840u && out_h == 2160u) ||
          (out_w == 2560u && out_h == 1440u) ||
          (out_w == 1920u && out_h == 1080u)))
        return 0;
    fps = rd_u32_off(win, XOM_GFX_OFF_FPS);
    if (fps < 30u || fps > 120u)
        return 0;
    memcpy(&lod, win + (XOM_GFX_OFF_LOD - XOM_GFX_WIN_BASE), 4u);
    if (!(lod >= 0.40f && lod <= 2.0f))
        return 0;
    shad  = rd_u32_off(win, XOM_GFX_OFF_SHAD);
    fsr   = rd_u32_off(win, XOM_GFX_OFF_FSR);
    gi    = rd_u32_off(win, XOM_GFX_OFF_GI);
    refl  = rd_u32_off(win, XOM_GFX_OFF_REFL);
    bvh   = rd_u32_off(win, XOM_GFX_OFF_BVH);
    soft  = rd_u32_off(win, XOM_GFX_OFF_SOFT);
    vol_l = rd_u32_off(win, XOM_GFX_OFF_VOL_L);
    vol_r = rd_u32_off(win, XOM_GFX_OFF_VOL_R);
    mb      = win[XOM_GFX_OFF_MB - XOM_GFX_WIN_BASE];
    rt_lod  = win[XOM_GFX_OFF_RT_LOD - XOM_GFX_WIN_BASE];
    rt_shad = win[XOM_GFX_OFF_RT_SHAD - XOM_GFX_WIN_BASE];
    if (shad > 3u || fsr > 4u || gi > 3u || refl > 3u || bvh > 3u || soft > 3u ||
        vol_l > 3u || vol_r > 3u || mb > 1u || rt_lod > 1u || rt_shad > 1u)
        return 0;

    memset(flags, 0xa5, sizeof(flags));
    if (g_io.read_mem(pid, mgr + XOM_GFX_OFF_REAPPLY, flags, sizeof(flags)) != 0)
        return 0;
    if (flags[0] > 1u || flags[3] > 1u)
        return 0;

    /* Verify m_PendingSettings (+0xea8 -> delta +0x6a0 from m_AppliedSettings +0x808).
     * ApplySettings(mgr, &mgr->m_PendingSettings, 0) copies m_PendingSettings over
     * m_AppliedSettings before applying, so writes MUST target m_PendingSettings! */
    pending_delta = xom_probe_pending_delta(pid, mgr, out_w, out_h);

    if (out_mgr) *out_mgr = mgr;
    if (out_pending_delta) *out_pending_delta = pending_delta;
    if (out_stock) {
        out_stock->shad        = shad;
        out_stock->fsr         = fsr;
        out_stock->gi          = gi;
        out_stock->refl        = refl;
        out_stock->bvh         = bvh;
        out_stock->soft        = soft;
        out_stock->vol_l       = vol_l;
        out_stock->vol_r       = vol_r;
        out_stock->fps         = fps;
        out_stock->rt_lod_shad = rt_lod;
        out_stock->rt_shad     = rt_shad;
        out_stock->mb          = mb;
        out_stock->lod         = lod;
    }
    return 1;
}

static uint32_t xom_pro_fsr_tier(uint32_t res_pct, uint32_t stock_fsr) {
    if (res_pct == 0u) return stock_fsr;
    if (res_pct <= 54u) return 4u; /* 50% (1920x1080 -> PSSR 4K) */
    if (res_pct <= 62u) return 3u; /* 58.8% (2240x1260 -> PSSR 4K) */
    return 2u;                     /* 66.7% (2560x1440 -> PSSR 4K; safe stock Pro VRAM ceiling) */
}

static int xom_scan_gfx_mgr_range(uint32_t pid, uint64_t base, uint32_t lo, uint32_t hi,
                                  uint32_t *out_rva, uint64_t *out_mgr,
                                  uint32_t *out_pending_delta,
                                  struct xom_gfx_stock *out_stock) {
    uint64_t qbuf[512]; /* 4 KB page-aligned chunks */
    uint32_t cur = lo & ~7u;
    uint32_t probes = 0u;
    if (hi <= cur || hi - cur < 8u)
        return 0;
    while (cur < hi && hi - cur >= 8u && probes < 2048u) {
        uint32_t page_end = (cur & ~0xfffu) + 0x1000u;
        uint32_t chunk_end = (page_end < hi) ? page_end : hi;
        uint32_t rd = (chunk_end - cur) & ~7u;
        if (rd < 8u)
            break;
        memset(qbuf, 0, rd);
        if (g_io.read_mem(pid, base + cur, (uint8_t *)qbuf, rd) == 0) {
            uint32_t i, n = rd / 8u;
            for (i = 0u; i < n && probes < 2048u; i++) {
                uint64_t cand = qbuf[i];
                if (cand < 0x100000ull || cand >= 0x0000800000000000ull || (cand & 7ull) != 0ull)
                    continue;
                if (g_io.is_rw_va && !g_io.is_rw_va(pid, cand, 16u))
                    continue;
                probes++;
                if (xom_validate_gfx_mgr(pid, base, cand, out_mgr, out_pending_delta, out_stock)) {
                    *out_rva = cur + i * 8u;
                    return 1;
                }
            }
        }
        cur = chunk_end;
    }
    return 0;
}

static int xom_gfx_any_requested(const struct vt_state *st) {
    if (st->cfg.low_shadows > 0u || st->cfg.low_reflections != 0u ||
        st->cfg.low_volumetric != 0u || st->cfg.low_bvh != 0u)
        return 1;
    if (st->is_pro && (st->cfg.pro_rt_half != 0u || st->cfg.res_pct != 0u))
        return 1;
    return 0;
}

/* Universal XOM read-only snapshot of g_TargetFrameTimeUs candidates in verified
 * rw- .bss before CSettingsManager::ApplySettings runs. On both 01.002 & 01.003:
 *   CSettingsManager* - g_TargetFrameTimeUs ≈ 0x3b1348 (within 176 bytes across builds)
 *   g_applied_framelock - g_TargetFrameTimeUs == +0x10b4 (value 1..4) */
static void xom_snapshot_ft_cands(uint32_t pid, uint64_t base,
                                  uint32_t cur_mgr_fps, uint32_t want_fps) {
    uint32_t old_us, want_us, center, lo, hi, cur;
    uint32_t buf[1024]; /* 4 KB page-aligned chunks */

    g_xom_ft_cand_n = 0u;
    g_xom_ft_want_us = 0u;
    if (!g_xom_bss_bounds_set)
        return;
    if (cur_mgr_fps < 30u || cur_mgr_fps > 120u || cur_mgr_fps == want_fps)
        return;
    old_us = 1000000u / cur_mgr_fps;
    want_us = 1000000u / want_fps;
    if (old_us == want_us)
        return;

    if (g_xom_gfx_ptr_rva > 0x003d0000u)
        center = g_xom_gfx_ptr_rva - 0x003b1348u;
    else if (g_xom_fwtimer_rva > 0x003d0000u)
        center = g_xom_fwtimer_rva - 0x003acab0u;
    else
        return;
    lo = (center > 0x00010000u) ? ((center - 0x00010000u) & ~0xfffu) : 0u;
    hi = (center + 0x00010000u) & ~0xfffu;
    if (lo < g_xom_bss_lo) lo = (g_xom_bss_lo + 3u) & ~3u;
    if (g_xom_bss_hi <= 0x10b8u) return;
    if (hi > g_xom_bss_hi - 0x10b8u) hi = (g_xom_bss_hi - 0x10b8u) & ~3u;
    if (hi <= lo)
        return;

    cur = lo;
    while (cur < hi) {
        uint32_t page_end = (cur & ~0xfffu) + 0x1000u;
        uint32_t chunk_end = (page_end < hi) ? page_end : hi;
        uint32_t rd = (chunk_end - cur) & ~3u;
        uint32_t i, n;
        if (rd < 4u)
            break;
        if (g_io.read_mem(pid, base + cur, (uint8_t *)buf, rd) == 0) {
            n = rd / 4u;
            for (i = 0u; i < n; i++) {
                if (buf[i] == old_us) {
                    uint32_t rva = cur + i * 4u;
                    uint8_t lk = 0xffu;
                    if (g_io.read_mem(pid, base + rva + 0x10b4u, &lk, 1u) == 0 &&
                        lk >= 1u && lk <= 4u) {
                        if (g_xom_ft_cand_n >= 16u) {
                            g_xom_ft_cand_n = 0u; /* too noisy -> skip dynamic lock safely */
                            return;
                        }
                        g_xom_ft_cands[g_xom_ft_cand_n++] = rva;
                    }
                }
            }
        }
        cur = chunk_end;
    }
    if (g_xom_ft_cand_n > 0u)
        g_xom_ft_want_us = want_us;
}

static void xom_gfx_tick(struct vt_state *st, unsigned long now) {
    const struct vt_build_profile *prof = vt_profile_get();
    int univ_xom = (prof->g_target_frametime_us_rva == 0u);
    uint32_t pid;
    uint64_t base;

    if (!st->game_attached || !st->xom_mode || !g_io.read_mem ||
        !(g_io.write_rw_mem || g_io.write_mem))
        return;
    /* CRITICAL boot guard: CSettingsManager is allocated ~0.8s into boot BEFORE
     * the renderer / swapchain / PSSR subsystems exist. Triggering ApplySettings
     * early dereferences NULL (+0x13 SIGSEGV) on startup. Wait until fwTimer is
     * locked and the game has rendered >= 180 real frames (~4-6 s) first so both
     * stock snapshotting and live ApplySettings happen after full engine init. */
    if (g_xom_fwtimer_rva == 0u || st->shm.frame_count < 180ull)
        return;
    pid = (uint32_t)st->game_pid;
    base = st->game_base;

    /* 1. Locate CSettingsManager* once (exact profile RVA -> fwTimer+0x4890 -> bounded rw- scan) */
    if (g_xom_gfx_ptr_rva == 0u) {
        uint32_t hit_rva = 0u;
        uint64_t hit_mgr = 0ull;
        uint32_t hit_pending_delta = XOM_GFX_PENDING_DELTA;
        struct xom_gfx_stock stock;
        if (g_xom_gfx_scan_ms != 0u && now - g_xom_gfx_scan_ms < 1000u)
            return;
        g_xom_gfx_scan_ms = now;
        if (prof->settings_mgr_ptr_rva != 0u) {
            uint64_t p1 = 0ull;
            int in_bounds = (!g_xom_scan_bounds_set ||
                             (prof->settings_mgr_ptr_rva >= g_xom_scan_lo &&
                              prof->settings_mgr_ptr_rva + 8u <= g_xom_scan_hi));
            if (in_bounds &&
                g_io.read_mem(pid, base + prof->settings_mgr_ptr_rva,
                              (uint8_t *)&p1, 8u) == 0 &&
                xom_validate_gfx_mgr(pid, base, p1, &hit_mgr, &hit_pending_delta, &stock)) {
                hit_rva = prof->settings_mgr_ptr_rva;
            }
        }
        /* Cross-build invariant: CSettingsManager* sits at fwTimer + 0x4890 on 01.000-01.003.001 */
        if (hit_rva == 0u && g_xom_fwtimer_rva != 0u) {
            uint32_t near_rva = g_xom_fwtimer_rva + 0x4890u;
            uint64_t p1 = 0ull;
            int in_bounds = (!g_xom_scan_bounds_set ||
                             (near_rva >= g_xom_scan_lo && near_rva + 8u <= g_xom_scan_hi));
            if (!g_xom_gfx_scan_logged && g_io.log_fn) {
                g_xom_gfx_scan_logged = 1;
                g_io.log_fn("INFO", "xom: locating CSettingsManager near +0x%x", near_rva);
            }
            if (in_bounds &&
                g_io.read_mem(pid, base + near_rva, (uint8_t *)&p1, 8u) == 0 &&
                xom_validate_gfx_mgr(pid, base, p1, &hit_mgr, &hit_pending_delta, &stock)) {
                hit_rva = near_rva;
            }
        }
        if (hit_rva == 0u && (prof->settings_mgr_hint_rva >= 0x4000u || g_xom_scan_bounds_set)) {
            uint32_t lo, hi, tight_lo, tight_hi;
            if (g_xom_scan_bounds_set) {
                lo = g_xom_scan_lo;
                hi = g_xom_scan_hi;
            } else {
                lo = (prof->settings_mgr_hint_rva - 0x4000u) & ~0xfffu;
                hi = lo + 0x8000u;
            }
            if (hi > lo && hi - lo >= 8u) {
                if (prof->settings_mgr_hint_rva >= 0x4000u) {
                    tight_lo = (prof->settings_mgr_hint_rva > lo + 0x200u)
                                   ? (prof->settings_mgr_hint_rva - 0x200u) : lo;
                    tight_hi = (prof->settings_mgr_hint_rva + 0x200u < hi)
                                   ? (prof->settings_mgr_hint_rva + 0x200u) : hi;
                    if (!xom_scan_gfx_mgr_range(pid, base, tight_lo, tight_hi, &hit_rva, &hit_mgr, &hit_pending_delta, &stock))
                        xom_scan_gfx_mgr_range(pid, base, lo, hi, &hit_rva, &hit_mgr, &hit_pending_delta, &stock);
                } else {
                    /* Universal XOM: search outward +/-32 KB around fwTimer+0x4890 (upper half
                     * first so slight shifts or an earlier fwTimer struct never miss CSettingsManager*). */
                    uint32_t anchor = g_xom_fwtimer_rva + 0x4890u;
                    uint32_t up_lo = (anchor >= lo && anchor < hi) ? anchor : lo;
                    uint32_t up_hi = (anchor + 0x8000u < hi) ? (anchor + 0x8000u) : hi;
                    uint32_t dn_lo = (anchor > lo + 0x8000u) ? (anchor - 0x8000u) : lo;
                    uint32_t dn_hi = (anchor < hi) ? anchor : hi;
                    if (!xom_scan_gfx_mgr_range(pid, base, up_lo, up_hi, &hit_rva, &hit_mgr, &hit_pending_delta, &stock))
                        xom_scan_gfx_mgr_range(pid, base, dn_lo, dn_hi, &hit_rva, &hit_mgr, &hit_pending_delta, &stock);
                }
            }
        }
        if (hit_rva == 0u && !g_xom_gfx_miss_logged && g_io.log_fn && g_xom_fwtimer_rva != 0u) {
            uint32_t near_rva = g_xom_fwtimer_rva + 0x4890u;
            uint64_t p1 = 0ull, mgr = 0ull;
            int p1_ok = (g_io.read_mem(pid, base + near_rva, (uint8_t *)&p1, 8u) == 0);
            int p1_rw = (p1_ok && (!g_io.is_rw_va || g_io.is_rw_va(pid, p1, 16u))) ? 1 : 0;
            int m_ok  = (p1_rw && g_io.read_mem(pid, p1 + 8u, (uint8_t *)&mgr, 8u) == 0);
            int m_rw  = (m_ok && (!g_io.is_rw_va || g_io.is_rw_va(pid, mgr + XOM_GFX_WIN_BASE,
                                                                  XOM_GFX_OFF_BUSY + 1u - XOM_GFX_WIN_BASE))) ? 1 : 0;
            g_xom_gfx_miss_logged = 1;
            g_io.log_fn("INFO", "xom: gfx_miss near=+0x%x p1=0x%llx(rw=%d) mgr=0x%llx(rw=%d)",
                        near_rva, (unsigned long long)p1, p1_rw, (unsigned long long)mgr, m_rw);
        }
        if (hit_rva != 0u) {
            g_xom_gfx_ptr_rva       = hit_rva;
            g_xom_gfx_mgr_va        = hit_mgr;
            g_xom_gfx_pending_delta = hit_pending_delta;
            g_xom_gfx_stock         = stock;
            if (g_io.log_fn) {
                g_io.log_fn("OK", "xom: CSettingsManager locked @ 0x%x -> mgr 0x%llx (pending=+0x%x, "
                            "stock: fps=%u mb=%u lod=%.2f fsr=%u shad=%u soft=%u rt=%u/%u refl=%u vol=%u/%u bvh=%u gi=%u)",
                            hit_rva, (unsigned long long)hit_mgr, hit_pending_delta,
                            stock.fps, (unsigned)stock.mb, (double)stock.lod,
                            stock.fsr, stock.shad, stock.soft,
                            (unsigned)stock.rt_shad, (unsigned)stock.rt_lod_shad,
                            stock.refl, stock.vol_l, stock.vol_r, stock.bvh, stock.gi);
                if (univ_xom) {
                    g_io.log_fn("INFO", "xom: universal mode ready (post-load FPS/MB/LOD apply after ~40s; graphics/PSSR apply when toggled live)");
                } else if (!g_xom_gfx_dirty && xom_gfx_any_requested(st)) {
                    g_io.log_fn("INFO", "xom: skipping boot-time ApplySettings to avoid loading-screen crash (#132); toggle graphics/PSSR live in Web UI once in-game");
                }
            }
        }
        if (g_xom_gfx_ptr_rva == 0u)
            return;
    }

    /* 2. Log previous reapply consumption (0 = engine processed ApplySettings) */
    if (g_xom_gfx_reapply_check > 0) {
        uint8_t flag_after = 0xffu;
        if (g_io.read_mem(pid, g_xom_gfx_mgr_va + XOM_GFX_OFF_REAPPLY, &flag_after, 1u) == 0) {
            if (flag_after == 0u) {
                uint32_t applied_fps = 0u;
                g_xom_gfx_reapply_check = 0;
                g_io.read_mem(pid, g_xom_gfx_mgr_va + XOM_GFX_OFF_FPS, (uint8_t *)&applied_fps, 4u);
                if (g_io.log_fn)
                    g_io.log_fn("INFO", "xom: ApplySettings flag_after=0 (consumed by game, applied_fps=%u)",
                                applied_fps);
                if (univ_xom && g_xom_dyn_ft_us_rva == 0u && g_xom_ft_cand_n > 0u) {
                    uint32_t i, match_rva = 0u, matches = 0u;
                    for (i = 0u; i < g_xom_ft_cand_n; i++) {
                        uint32_t v = 0u;
                        if (g_io.read_mem(pid, base + g_xom_ft_cands[i], (uint8_t *)&v, 4u) == 0 &&
                            v == g_xom_ft_want_us) {
                            match_rva = g_xom_ft_cands[i];
                            matches++;
                        }
                    }
                    g_xom_ft_cand_n = 0u;
                    if (matches == 1u) {
                        g_xom_dyn_ft_us_rva = match_rva;
                        if (g_io.log_fn)
                            g_io.log_fn("OK", "xom: dynamic g_TargetFrameTimeUs locked @ 0x%x (read-only keepalive)",
                                        g_xom_dyn_ft_us_rva);
                        xom_sync_arena_ft(st, st->cfg.fps ? st->cfg.fps : 60u);
                    }
                }
            } else if (--g_xom_gfx_reapply_check == 0) {
                g_xom_ft_cand_n = 0u;
                if (g_io.log_fn)
                    g_io.log_fn("INFO", "xom: ApplySettings flag_after=%u (pending)", (unsigned)flag_after);
            }
        } else {
            g_xom_gfx_reapply_check = 0;
            g_xom_ft_cand_n = 0u;
        }
    }

    /* 2b. Universal XOM post-load auto-apply (>= 1200 frames, ~40s past loading screen, #132)
     *     and read-only g_TargetFrameTimeUs keepalive for cutscene/reload FPS resets. */
    if (univ_xom && !g_xom_gfx_dirty && st->shm.frame_count >= 1200ull) {
        if (!g_xom_univ_boot_done) {
            uint32_t want_fps = st->cfg.fps ? st->cfg.fps : 60u;
            uint8_t  want_mb  = st->cfg.motion_blur ? 1u : 0u;
            float    want_lod = (st->cfg.lod_scale > 0u)
                                    ? ((float)st->cfg.lod_scale / 100.0f) : g_xom_gfx_stock.lod;
            float    lod_diff = want_lod > g_xom_gfx_stock.lod
                                    ? (want_lod - g_xom_gfx_stock.lod)
                                    : (g_xom_gfx_stock.lod - want_lod);
            g_xom_univ_boot_done = 1;
            if (want_fps != g_xom_gfx_stock.fps || want_mb != g_xom_gfx_stock.mb || lod_diff > 0.005f) {
                g_xom_gfx_dirty = 1;
                if (g_io.log_fn)
                    g_io.log_fn("INFO", "xom: universal post-load auto-apply ready (fc=%llu, fps=%u, mb=%u, lod=%.2f)",
                                (unsigned long long)st->shm.frame_count, want_fps,
                                (unsigned)want_mb, (double)want_lod);
            }
        } else if (g_xom_dyn_ft_us_rva != 0u) {
            uint32_t cur_us = 0u;
            uint32_t want_fps = st->cfg.fps ? st->cfg.fps : 60u;
            uint32_t want_us = 1000000u / want_fps;
            if (g_io.read_mem(pid, base + g_xom_dyn_ft_us_rva, (uint8_t *)&cur_us, 4u) == 0) {
                uint8_t applied = 0xffu;
                if (g_xom_bss_bounds_set &&
                    g_xom_dyn_ft_us_rva + 0x10b4u < g_xom_bss_hi &&
                    g_io.read_mem(pid, base + g_xom_dyn_ft_us_rva + 0x10b4u, &applied, 1u) == 0 &&
                    applied <= 4u) {
                    st->xom_applied_lock = applied;
                }
                if (cur_us != 0u && cur_us != want_us &&
                    (g_xom_univ_last_reapply_ms == 0u || now - g_xom_univ_last_reapply_ms >= 5000u)) {
                    g_xom_gfx_dirty = 1;
                    if (g_io.log_fn)
                        g_io.log_fn("INFO", "xom: universal keepalive detected FPS reset (%u -> %u us); re-applying",
                                    cur_us, want_us);
                }
            }
        }
    }

    /* 3. Apply changed safe fields & trigger manager+0x22f0 = 1 */
    if (!g_xom_gfx_dirty || g_proc_suspended)
        return;
    if (g_xom_write_backoff_until_ms != 0ul && now < g_xom_write_backoff_until_ms)
        return;
    {
        uint64_t p1 = 0ull, cur_mgr = 0ull;
        uint8_t busy = 1u, one = 1u;
        uint32_t want_shad, want_soft, want_refl, want_vol_l, want_vol_r, want_bvh, want_gi;
        uint32_t want_fsr, want_fps, cur_mgr_fps = 0u;
        uint8_t want_rt_shad, want_rt_lod, want_mb;
        float want_lod, lod_diff;
        int differs_from_stock;

        want_shad    = (g_xom_gfx_live && st->cfg.low_shadows >= 1u) ? 1u : g_xom_gfx_stock.shad;
        want_soft    = (g_xom_gfx_live && st->cfg.low_shadows >= 2u) ? 0u : g_xom_gfx_stock.soft;
        want_rt_shad = (g_xom_gfx_live && st->cfg.low_shadows >= 3u) ? 0u : g_xom_gfx_stock.rt_shad;
        want_rt_lod  = (g_xom_gfx_live && st->cfg.low_shadows >= 3u) ? 0u : g_xom_gfx_stock.rt_lod_shad;
        want_refl    = (g_xom_gfx_live && st->cfg.low_reflections) ? 0u : g_xom_gfx_stock.refl;
        want_vol_l   = (g_xom_gfx_live && st->cfg.low_volumetric) ? 0u : g_xom_gfx_stock.vol_l;
        want_vol_r   = (g_xom_gfx_live && st->cfg.low_volumetric) ? 0u : g_xom_gfx_stock.vol_r;
        want_bvh     = (g_xom_gfx_live && st->cfg.low_bvh) ? 0u : g_xom_gfx_stock.bvh;
        want_gi      = (g_xom_gfx_live && st->is_pro && st->cfg.pro_rt_half) ? 0u : g_xom_gfx_stock.gi;
        want_fsr     = (st->is_pro && g_xom_res_live)
                           ? xom_pro_fsr_tier(st->cfg.res_pct, g_xom_gfx_stock.fsr)
                           : g_xom_gfx_stock.fsr;
        want_fps     = st->cfg.fps ? st->cfg.fps : 60u;
        want_mb      = st->cfg.motion_blur ? 1u : 0u;
        want_lod     = (st->cfg.lod_scale > 0u || st->auto_lod < 0.999f)
                           ? xom_effective_lod(st) : g_xom_gfx_stock.lod;
        lod_diff     = want_lod > g_xom_gfx_stock.lod
                           ? (want_lod - g_xom_gfx_stock.lod)
                           : (g_xom_gfx_stock.lod - want_lod);

        differs_from_stock = (want_shad != g_xom_gfx_stock.shad ||
                              want_soft != g_xom_gfx_stock.soft ||
                              want_rt_shad != g_xom_gfx_stock.rt_shad ||
                              want_rt_lod != g_xom_gfx_stock.rt_lod_shad ||
                              want_refl != g_xom_gfx_stock.refl ||
                              want_vol_l != g_xom_gfx_stock.vol_l ||
                              want_vol_r != g_xom_gfx_stock.vol_r ||
                              want_bvh != g_xom_gfx_stock.bvh ||
                              want_gi != g_xom_gfx_stock.gi ||
                              want_fsr != g_xom_gfx_stock.fsr ||
                              (univ_xom && (want_fps != g_xom_gfx_stock.fps ||
                                            want_mb != g_xom_gfx_stock.mb ||
                                            lod_diff > 0.005f)));
        if (!differs_from_stock && !g_xom_gfx_owned) {
            g_xom_gfx_dirty = 0;
            return;
        }
        /* Re-verify live pointer chain before writing to heap */
        if (g_io.read_mem(pid, base + g_xom_gfx_ptr_rva, (uint8_t *)&p1, 8u) != 0 ||
            !xom_ptr_safe(p1, base, prof->text_max_rva) ||
            g_io.read_mem(pid, p1 + 8u, (uint8_t *)&cur_mgr, 8u) != 0 ||
            cur_mgr != g_xom_gfx_mgr_va) {
            g_xom_gfx_ptr_rva = 0u;
            g_xom_gfx_mgr_va = 0ull;
            return;
        }
        if (g_io.read_mem(pid, cur_mgr + XOM_GFX_OFF_BUSY, &busy, 1u) != 0 || busy != 0u)
            return; /* busy: retry on next 250 ms tick */

        if (univ_xom && g_xom_dyn_ft_us_rva == 0u &&
            g_io.read_mem(pid, cur_mgr + XOM_GFX_OFF_FPS, (uint8_t *)&cur_mgr_fps, 4u) == 0) {
            xom_snapshot_ft_cands(pid, base, cur_mgr_fps, want_fps);
        }

        /* Verify m_PendingSettings delta before writing (never write blindly if layout shifted) */
        if (g_xom_gfx_pending_delta == 0u) {
            uint32_t wh[2] = { 0u, 0u };
            if (g_io.read_mem(pid, cur_mgr + XOM_GFX_OFF_OUT_W, (uint8_t *)wh, sizeof(wh)) == 0)
                g_xom_gfx_pending_delta = xom_probe_pending_delta(pid, cur_mgr, wh[0], wh[1]);
            if (g_xom_gfx_pending_delta == 0u) {
                if (g_xom_gfx_fail_cnt == 0 && g_io.log_fn)
                    g_io.log_fn("WARN", "xom: m_PendingSettings not verified; skipping ApplySettings for safety");
                if (++g_xom_gfx_fail_cnt >= 4) {
                    g_xom_gfx_dirty = 0;
                    g_xom_gfx_fail_cnt = 0;
                }
                return;
            }
        }

        /* Write to m_PendingSettings (cur_mgr + pending_delta, +0xea8 base) so ApplySettings
         * diffs against m_AppliedSettings (+0x808), copies pending -> applied, and updates
         * FPS cap, fwTimer 1.0x floor, Motion Blur, LOD, PSSR, and all graphics subsystems! */
        {
            uint64_t dst = cur_mgr + g_xom_gfx_pending_delta;
            xom_write_mem(pid, dst + XOM_GFX_OFF_SHAD,    (const uint8_t *)&want_shad, 4u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_SOFT,    (const uint8_t *)&want_soft, 4u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_RT_LOD,  &want_rt_lod, 1u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_RT_SHAD, &want_rt_shad, 1u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_REFL,    (const uint8_t *)&want_refl, 4u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_VOL_L,   (const uint8_t *)&want_vol_l, 4u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_VOL_R,   (const uint8_t *)&want_vol_r, 4u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_BVH,     (const uint8_t *)&want_bvh, 4u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_GI,      (const uint8_t *)&want_gi, 4u);
            if (st->is_pro)
                xom_write_mem(pid, dst + XOM_GFX_OFF_FSR, (const uint8_t *)&want_fsr, 4u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_FPS,     (const uint8_t *)&want_fps, 4u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_MB,      &want_mb, 1u);
            xom_write_mem(pid, dst + XOM_GFX_OFF_LOD,     (const uint8_t *)&want_lod, 4u);
        }

        if (xom_write_mem(pid, cur_mgr + XOM_GFX_OFF_REAPPLY, &one, 1u) == 0) {
            xom_note_write_result(0, now);
            g_xom_gfx_dirty = 0;
            g_xom_gfx_fail_cnt = 0;
            g_xom_gfx_owned = differs_from_stock ? 1 : 0;
            g_xom_gfx_reapply_check = 4;
            g_xom_univ_last_reapply_ms = now;
            if (g_io.log_fn)
                g_io.log_fn("OK", "xom: triggered live ApplySettings (fps=%u mb=%u lod=%.2f fsr=%u shad=%u refl=%u vol=%u bvh=%u rt_half=%u)",
                            want_fps, (unsigned)want_mb, (double)want_lod, want_fsr,
                            g_xom_gfx_live ? st->cfg.low_shadows : 0u,
                            g_xom_gfx_live ? st->cfg.low_reflections : 0u,
                            g_xom_gfx_live ? st->cfg.low_volumetric : 0u,
                            g_xom_gfx_live ? st->cfg.low_bvh : 0u,
                            (g_xom_gfx_live && st->is_pro) ? st->cfg.pro_rt_half : 0u);
        } else {
            xom_note_write_result(-1, now);
            if (g_xom_gfx_fail_cnt == 0 && g_io.log_fn)
                g_io.log_fn("WARN", "xom: failed writing ApplySettings trigger at 0x%llx",
                            (unsigned long long)(cur_mgr + XOM_GFX_OFF_REAPPLY));
            if (++g_xom_gfx_fail_cnt >= 4) {
                g_xom_gfx_dirty = 0;
                g_xom_gfx_fail_cnt = 0;
            }
        }
    }
}

int vt_bridge_diagnostics_json(char *buf, size_t cap, int dry_run) {
    const struct vt_build_profile *prof = vt_profile_get();
    char warn[256];
    uint32_t compat = vt_check_compat(&g_st.cfg, g_st.is_pro, warn, sizeof(warn));
    int dry_ok = g_st.game_attached ? 1 : -1;
    if (dry_run && g_st.game_attached && g_io.read_mem && !g_proc_suspended) {
        uint32_t pid = (uint32_t)g_st.game_pid;
        uint64_t base = g_st.game_base;
        if (g_st.xom_mode) {
            uint32_t tmp_us = 0u;
            uint32_t probe_rva = prof->g_target_frametime_us_rva
                                     ? prof->g_target_frametime_us_rva
                                     : (g_xom_fwtimer_rva ? g_xom_fwtimer_rva + 4u : 0u);
            if (probe_rva != 0u &&
                g_io.read_mem(pid, base + probe_rva, (uint8_t *)&tmp_us, 4u) != 0)
                dry_ok = 0;
        } else {
            uint8_t cur[8], tc_orig[7], tc_patch[7];
            vt_tc_build_hook(prof->vt_tc_hook_rva, prof->tc_cave_rva,
                             prof->vt_tc_shm_rva, prof->vt_tc_update_rva, prof->vt_tc_render_rva,
                             prof->vt_tc_var_count, prof->vt_tc_canary_rva,
                             tc_orig, tc_patch, NULL);
            if (g_io.read_mem(pid, base + prof->vt_tc_hook_rva, cur, 7) != 0 ||
                (memcmp(cur, tc_orig, 7) != 0 && memcmp(cur, tc_patch, 7) != 0))
                dry_ok = 0;
        }
    }
    uint32_t skip_why[5] = { 0u, 0u, 0u, 0u, 0u };
    uint32_t paced_us = 0u, q_head = 0u, q_tail = 0u;
    if (g_st.game_attached && g_io.read_mem &&
        (!g_st.xom_mode || (g_xom_rx.rx_active && g_xom_rx.fg_active && g_xom_rx.fg_ctx_va != 0ull))) {
        uint64_t fctx_va = g_st.xom_mode ? g_xom_rx.fg_ctx_va : (g_st.game_base + prof->fg_rt_ctx_rva);
        struct fg_rt_ctx fctx;
        if (g_io.read_mem((uint32_t)g_st.game_pid, fctx_va,
                          (uint8_t *)&fctx, sizeof(fctx)) == 0 &&
            fctx.fg_buf_va != 0ull) {
            struct fg_pace_ctl sched;
            if (g_io.read_mem((uint32_t)g_st.game_pid,
                              fctx.fg_buf_va + FG_SCRATCH_OFF + FG_SCHED_OFF,
                              (uint8_t *)&sched, sizeof(sched)) == 0) {
                skip_why[0] = sched.skip_fence;
                skip_why[1] = sched.skip_gap;
                skip_why[2] = sched.skip_late;
                skip_why[3] = sched.skip_pend;
                skip_why[4] = sched.skip_rc;
                paced_us    = sched.paced_frame_us;
                q_head      = sched.held_head;
                q_tail      = sched.held_tail;
            }
        }
    }
    return snprintf(buf, cap,
        "{\"version\":\"%s\",\"profile\":\"%s\",\"attached\":%d,\"is_pro\":%d,\"xom_mode\":%d,\"xom_rx\":%d,\"xom_fps_rva\":%u,\"xom_gfx_rva\":%u,\"xom_ft_rva\":%u,\"dry_run\":%d,\"dry_ok\":%d,"
        "\"hooks\":{\"timecycle\":%d,\"cam_fov\":%d,\"cam_aspect\":%d,"
        "\"sky_fix\":%d,\"lod_lock\":%d,\"quality_lock\":%d},"
        "\"fg\":{\"enabled\":%u,\"mode\":%u,\"reg_state\":%u,\"flips\":%u,\"skips\":%u,"
        "\"avg_us\":%u,\"paced_us\":%u,\"q\":[%u,%u],\"skip_why\":[%u,%u,%u,%u,%u]},"
        "\"lfc\":{\"enabled\":%u,\"rate\":%d,\"changes\":%u},"
        "\"drs\":{\"target\":%u,\"pct\":%u,\"max_pct\":%u},"
        "\"compat_flags\":%u,\"compat_warn\":\"%s\"}",
        VT_VERSION, prof->name ? prof->name : "", g_st.game_attached, g_st.is_pro, g_st.xom_mode ? 1 : 0, g_st.xom_rx ? 1 : 0, g_xom_fwtimer_rva, g_xom_gfx_ptr_rva, g_xom_dyn_ft_us_rva, dry_run ? 1 : 0, dry_ok,
        (int)g_tc_hook_rc, (int)g_fov_hook_rc, (int)g_asp_hook_rc,
        g_sky_fix_owned, g_lod_lock_owned, g_quality_lock_owned,
        g_st.cfg.fg, g_st.cfg.fg_mode, g_st.fg_reg_state, g_st.fg_flips, g_st.fg_skips,
        g_st.fg_avg_dt_us, paced_us, q_head, q_tail,
        skip_why[0], skip_why[1], skip_why[2], skip_why[3], skip_why[4],
        g_st.cfg.lfc, g_st.lfc_rate, g_st.lfc_changes,
        g_st.cfg.drs, g_st.drs_pct, g_st.drs_max_pct,
        compat, warn);
}

static void on_live_update_cb(struct vt_state *st) {
    /* Push SHM immediately for 60 FPS live preview; debounce config fsync by 350 ms
     * so dragging sliders does not stall the bridge thread on storage flushes. */
    push_shm_to_game(st);
    g_cfg_save_dirty  = 1;
    g_cfg_save_due_ms = now_ms() + 350u;
}

static void on_camera_update_cb(struct vt_state *st) {
    st->cfg.fov_scale   = st->cam.fov_scale;
    st->cfg.aspect_mode = st->cam.aspect_mode;
    push_camera_to_game(st);
    g_cfg_save_dirty  = 1;
    g_cfg_save_due_ms = now_ms() + 350u;
}

static void on_lod_lock_update_cb(struct vt_state *st) {
    /* keep the switches in the config file, or they are off again after a restart (#67) */
    st->cfg.lod_lock     = st->lod_lock;
    st->cfg.sky_fix      = st->sky_fix;
    st->cfg.quality_lock = st->quality_lock;
    vt_config_save(&st->cfg, VT_CONFIG_PATH);
    apply_antidowngrade_to_game(st);
}

int vt_bridge_pause120_active(void);
uint32_t vt_pack_fg_pp_flags(const struct vt_config *cfg);

int vt_bridge_pause120_active(void) {
    return g_pause_120_active;
}

int vt_bridge_xom_active(void) {
    return g_st.xom_mode ? 1 : 0;
}

uint32_t vt_bridge_xom_fwtimer_rva(void) {
    return g_xom_fwtimer_rva;
}

void vt_bridge_set_xom_fps_scan(uint32_t lo_rva, uint32_t hi_rva) {
    g_xom_scan_lo = lo_rva;
    g_xom_scan_hi = hi_rva;
    g_xom_scan_bounds_set = 1;
}

void vt_bridge_set_xom_bss_bounds(uint32_t lo_rva, uint32_t hi_rva) {
    g_xom_bss_lo = lo_rva;
    g_xom_bss_hi = hi_rva;
    g_xom_bss_bounds_set = (hi_rva > lo_rva) ? 1 : 0;
}

static void push_fg_ctrl_to_game(struct vt_state *st);

void vt_bridge_set_xom_rx(const struct vt_xom_rx_addrs *rx) {
    if (rx)
        g_xom_rx = *rx;
    else
        memset(&g_xom_rx, 0, sizeof(g_xom_rx));
    g_st.xom_rx = g_xom_rx.rx_active ? 1 : 0;
    g_last_xom_rx_ms = 0ul;
    g_xom_ft_ptr_synced = 0;
    if (g_st.game_attached && g_st.xom_mode && g_xom_rx.rx_active) {
        xom_sync_arena_ft(&g_st, g_st.cfg.fps ? g_st.cfg.fps : 60u);
        if (g_xom_rx.fg_active)
            push_fg_ctrl_to_game(&g_st);
    }
}

#ifdef HOST_TEST
void vt_bridge_test_rewind_fps_clock(unsigned long ms);
void vt_bridge_test_rewind_fps_clock(unsigned long ms) {
    if (g_last_fps_ms >= ms)
        g_last_fps_ms -= ms;
    else
        g_last_fps_ms = 0;
    if (g_last_shortcut_ms >= ms)
        g_last_shortcut_ms -= ms;
    else
        g_last_shortcut_ms = 0;
    if (g_last_xom_ms >= ms)
        g_last_xom_ms -= ms;
    else
        g_last_xom_ms = 0;
    if (g_xom_scan_ms >= ms)
        g_xom_scan_ms -= ms;
    else
        g_xom_scan_ms = 0;
    if (g_xom_gfx_scan_ms >= ms)
        g_xom_gfx_scan_ms -= ms;
    else
        g_xom_gfx_scan_ms = 0;
    if (g_xom_univ_last_reapply_ms >= ms)
        g_xom_univ_last_reapply_ms -= ms;
    else
        g_xom_univ_last_reapply_ms = 0;
    if (g_xom_attach_ms >= ms)
        g_xom_attach_ms -= ms;
    else
        g_xom_attach_ms = 0;
    if (g_xom_write_backoff_until_ms >= ms)
        g_xom_write_backoff_until_ms -= ms;
    else
        g_xom_write_backoff_until_ms = 0;
    if (g_suspend_quiet_until_ms >= ms)
        g_suspend_quiet_until_ms -= ms;
    else
        g_suspend_quiet_until_ms = 0;
    if (g_last_xom_rx_ms >= ms)
        g_last_xom_rx_ms -= ms;
    else
        g_last_xom_rx_ms = 0;
}
#endif

uint32_t vt_pack_fg_pp_flags(const struct vt_config *cfg) {
    return (cfg->fg_sharpness & 0xffu)
         | ((cfg->fg_depth_fx & 0xffu) << 8)
         | ((cfg->fg_dof_focus & 0xffu) << 16)
         | (cfg->fg_mode == 3u ? (cfg->fg_enhanced_hud ? 6u : 2u) << 24 : 0u)
         | (cfg->reflex ? (1u << 24) : 0u);
}

static int fg_ctrl_slot_valid(const struct fg_rt_ctrl *cur) {
    return cur->fg_paused <= 1u &&
           cur->atw_disabled <= 1u &&
           cur->fg_mode <= 3u &&
           (cur->pp_flags & ~0x07ffffffu) == 0u;
}

static void push_fg_ctrl_to_game(struct vt_state *st) {
    const struct vt_build_profile *prof = vt_profile_get();
    struct fg_rt_ctrl ctrl, cur;
    if (!st->game_attached) return;
    if (st->xom_mode) {
        if (!g_xom_rx.rx_active || !g_xom_rx.fg_active || !g_xom_rx.fg_ctrl_va)
            return;
        memset(&ctrl, 0, sizeof(ctrl));
        ctrl.fg_paused    = (st->cfg.fg && !g_pause_120_active) ? 0u : 1u;
        ctrl.atw_disabled = st->cfg.atw ? 0u : 1u;
        ctrl.fg_mode      = (st->cfg.fg_mode <= 3u) ? st->cfg.fg_mode : 1u;
        ctrl.pp_flags     = vt_pack_fg_pp_flags(&st->cfg);
        if (g_io.read_mem &&
            g_io.read_mem((uint32_t)st->game_pid, g_xom_rx.fg_ctrl_va,
                          (uint8_t *)&cur, sizeof(cur)) == 0 &&
            memcmp(&cur, &ctrl, sizeof(ctrl)) == 0)
            return;
        (void)xom_write_mem((uint32_t)st->game_pid, g_xom_rx.fg_ctrl_va,
                            (const uint8_t *)&ctrl, sizeof(ctrl));
        return;
    }
    if (!g_io.write_mem || !prof->has_fg_runtime) return;
    /* Gate writes on FG active (cfg.fg, live reg_state, or already-installed
     * FG_RT_SYMS_RVA magic) AND clean/valid RELRO slot so shifted future builds
     * never have unrelated RELRO data overwritten at FG_RT_CTRL_RVA. */
    if (!st->cfg.fg && st->fg_reg_state == 0u) {
        uint32_t syms_magic = 0u;
        if (!g_io.read_mem ||
            g_io.read_mem((uint32_t)st->game_pid,
                          st->game_base + prof->fg_rt_syms_rva,
                          (uint8_t *)&syms_magic, sizeof(syms_magic)) != 0 ||
            syms_magic != FG_CTX_MAGIC)
            return;
    }
    if (g_io.read_mem) {
        if (g_io.read_mem((uint32_t)st->game_pid,
                          st->game_base + prof->fg_rt_ctrl_rva,
                          (uint8_t *)&cur, sizeof(cur)) != 0)
            return;
        if (!fg_ctrl_slot_valid(&cur)) {
            if (g_io.log_fn)
                g_io.log_fn("WARN", "vt: FG_RT_CTRL_RVA (0x%x) not clean RELRO; skipping ctrl write",
                            prof->fg_rt_ctrl_rva);
            return;
        }
    }
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.fg_paused    = (st->cfg.fg && !g_pause_120_active) ? 0u : 1u;
    ctrl.atw_disabled = st->cfg.atw ? 0u : 1u;
    ctrl.fg_mode      = (st->cfg.fg_mode <= 3u) ? st->cfg.fg_mode : 1u;
    ctrl.pp_flags     = vt_pack_fg_pp_flags(&st->cfg);
    if (g_io.read_mem && memcmp(&cur, &ctrl, sizeof(ctrl)) == 0)
        return;
    g_io.write_mem((uint32_t)st->game_pid,
                   st->game_base + prof->fg_rt_ctrl_rva,
                   (const uint8_t *)&ctrl, sizeof(ctrl));
}

/* Compute next live render scale % in 5% steps from 45% up to boot VRAM ceiling max_pct. */
static uint32_t next_live_res_pct(uint32_t cur_pct, uint32_t max_pct) {
    if (max_pct <= 45u)
        return max_pct;
    if (cur_pct >= max_pct)
        return 45u;
    uint32_t next = ((cur_pct / 5u) + 1u) * 5u;
    if (next < 45u) next = 45u;
    if (next > max_pct) next = max_pct;
    return next;
}

static uint32_t push_drs_scale_to_game(struct vt_state *st, uint32_t pct) {
    const struct vt_build_profile *prof = vt_profile_get();
    if (!st->game_attached || st->xom_mode || !g_io.write_mem || st->drs_max_pct == 0u) return 0u;
    if (pct > st->drs_max_pct) pct = st->drs_max_pct;
    if (pct < 45u) pct = 45u;
    uint32_t out_w = (st->drs_out_res == 1440u) ? 2560u : (st->drs_out_res == 1080u ? 1920u : 3840u);
    /* Round width to multiple of 64 so BOTH rw and rh = rw*9/16 are always mod-4
     * (prevents RT reflection white/colored firefly dots when DRS steps down). */
    uint32_t rw = ((out_w * pct + 50u) / 100u + 32u) & ~63u;
    if (rw < 640u) rw = 640u;
    if (rw > out_w) rw = out_w;
    float scale = ((float)rw + 0.125f) / (float)out_w;
    st->drs_pct = pct;
    g_io.write_mem((uint32_t)st->game_pid, st->game_base + prof->vt_drs_scale_rva,
                   (const uint8_t *)&scale, sizeof(scale));
    return rw;
}

static void on_config_save_cb(struct vt_state *st) {
    g_cfg_save_dirty = 0;
    g_minigame_30_active = 0;
    g_drs_manual_lock = 0;
    /* Keep live slider & anti-downgrade toggles in sync with saved/imported config */
    st->sliders.no_vignette  = st->cfg.no_vignette ? 1u : 0u;
    st->sliders.no_grain     = st->cfg.no_grain ? 1u : 0u;
    st->sliders.no_ca        = st->cfg.no_ca ? 1u : 0u;
    st->sliders.no_lens_dist = st->cfg.no_lens_dist ? 1u : 0u;
    st->lod_lock             = st->cfg.lod_lock ? 1u : 0u;
    st->sky_fix              = st->cfg.sky_fix ? 1u : 0u;
    st->quality_lock         = st->cfg.quality_lock ? 1u : 0u;
    st->cam.fov_scale        = st->cfg.fov_scale;
    st->cam.aspect_mode      = st->cfg.aspect_mode;
    vt_camera_clamp(&st->cam);
    vt_camera_build_shm(&st->cam_shm, &st->cam);
    vt_build_shm(&st->shm, st->cfg.preset, &st->sliders, st->auto_lod);
    vt_config_save(&st->cfg, VT_CONFIG_PATH);
    if (st->xom_mode) {
        const struct vt_build_profile *prof = vt_profile_get();
        int univ_xom = (prof->g_target_frametime_us_rva == 0u);
        int gfx_changed =
            st->cfg.low_shadows     != g_xom_last_gfx_cfg.low_shadows ||
            st->cfg.low_reflections != g_xom_last_gfx_cfg.low_reflections ||
            st->cfg.low_volumetric  != g_xom_last_gfx_cfg.low_volumetric ||
            st->cfg.low_bvh         != g_xom_last_gfx_cfg.low_bvh ||
            (st->is_pro && st->cfg.pro_rt_half != g_xom_last_gfx_cfg.pro_rt_half);
        int res_changed = (st->is_pro && st->cfg.res_pct != g_xom_last_gfx_cfg.res_pct);
        int core_changed = univ_xom &&
            (st->cfg.fps         != g_xom_last_gfx_cfg.fps ||
             st->cfg.motion_blur != g_xom_last_gfx_cfg.motion_blur ||
             st->cfg.lod_scale   != g_xom_last_gfx_cfg.lod_scale);
        if (st->cfg.auto_fps == 0u && st->auto_lod < 0.999f) {
            st->auto_lod = 1.00f;
            g_low_streak = 0;
            g_high_streak = 0;
        }
        if (gfx_changed)
            g_xom_gfx_live = 1;
        if (res_changed)
            g_xom_res_live = 1;
        if (core_changed)
            g_xom_univ_boot_done = 1;
        if (gfx_changed || res_changed || core_changed) {
            g_xom_last_gfx_cfg.low_shadows     = st->cfg.low_shadows;
            g_xom_last_gfx_cfg.low_reflections = st->cfg.low_reflections;
            g_xom_last_gfx_cfg.low_volumetric  = st->cfg.low_volumetric;
            g_xom_last_gfx_cfg.low_bvh         = st->cfg.low_bvh;
            g_xom_last_gfx_cfg.pro_rt_half     = st->cfg.pro_rt_half;
            g_xom_last_gfx_cfg.res_pct         = st->cfg.res_pct;
            g_xom_last_gfx_cfg.fps             = st->cfg.fps;
            g_xom_last_gfx_cfg.motion_blur     = st->cfg.motion_blur;
            g_xom_last_gfx_cfg.lod_scale       = st->cfg.lod_scale;
            g_xom_gfx_dirty = 1;
            g_xom_gfx_fail_cnt = 0;
        }
        if (!g_proc_suspended &&
            (!g_io.is_proc_stopped || !st->game_attached || !g_io.is_proc_stopped((uint32_t)st->game_pid))) {
            unsigned long now = now_ms();
            if (g_xom_rx.rx_active) {
                push_fg_ctrl_to_game(st);
                xom_sync_arena_ft(st, st->cfg.fps ? st->cfg.fps : 60u);
            }
            xom_keepalive_tick(st, now);
            xom_gfx_tick(st, now);
        }
    } else if (!g_proc_suspended &&
               (!g_io.is_proc_stopped || !st->game_attached || !g_io.is_proc_stopped((uint32_t)st->game_pid))) {
        push_shm_to_game(st);
        push_camera_to_game(st);
        apply_antidowngrade_to_game(st);
        push_fg_ctrl_to_game(st);
        if (st->cfg.drs == 0u && st->drs_max_pct > 0u && st->drs_pct != st->drs_max_pct) {
            g_drs_low_streak = 0;
            g_drs_high_streak = 0;
            push_drs_scale_to_game(st, st->drs_max_pct);
        }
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
    g_st.cam.fov_scale   = g_st.cfg.fov_scale;
    g_st.cam.aspect_mode = g_st.cfg.aspect_mode;
    vt_camera_clamp(&g_st.cam);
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
    g_drs_manual_lock = 0;
}

void vt_bridge_attach_ex(uint32_t pid, uint64_t base, int xom_mode) {
    g_st.game_pid      = (int)pid;
    g_st.game_base     = base;
    g_st.game_attached = 1;
    g_st.xom_mode      = xom_mode ? 1 : 0;
    g_st.xom_rx        = 0;
    g_st.xom_applied_lock = 0u;
    g_last_fc          = 0;
    g_last_exec_cnt    = 0;
    g_low_streak       = 0;
    g_sky_fix_owned    = 0;
    g_lod_lock_owned   = 0;
    g_quality_lock_owned = 0;
    g_high_streak      = 0;
    g_minigame_30_active  = 0;
    g_drs_manual_lock     = 0;
    g_pause_120_active    = 0;
    g_pad_combo_held      = 0u;
    g_pad_shortcut_hooked = 0;
    g_last_shortcut_ms    = 0;
    g_last_xom_ms         = 0;
    g_xom_last_logged_us  = 0u;
    g_xom_last_logged_lock = 0xffu;
    g_xom_lod_owned       = 0;
    g_xom_last_logged_lod = 0u;
    g_xom_fwtimer_rva     = 0u;
    g_xom_cand_rva        = 0u;
    g_xom_cand_fc         = 0u;
    g_xom_cand_ms         = 0u;
    g_xom_last_fc         = 0u;
    g_xom_scan_ms         = 0;
    g_xom_scan_lo         = 0u;
    g_xom_scan_hi         = 0u;
    g_xom_scan_bounds_set = 0;
    g_xom_bss_lo          = 0u;
    g_xom_bss_hi          = 0u;
    g_xom_bss_bounds_set  = 0;
    g_xom_attach_ms       = now_ms();
    g_xom_scan_attempts   = 0u;
    g_xom_scan_logged     = 0;
    g_xom_gfx_scan_logged = 0;
    g_xom_gfx_miss_logged = 0;
    g_xom_reject_n        = 0u;
    g_xom_gfx_ptr_rva     = 0u;
    g_xom_gfx_mgr_va      = 0ull;
    g_xom_gfx_pending_delta = 0u;
    memset(&g_xom_gfx_stock, 0, sizeof(g_xom_gfx_stock));
    g_xom_last_gfx_cfg.low_shadows     = g_st.cfg.low_shadows;
    g_xom_last_gfx_cfg.low_reflections = g_st.cfg.low_reflections;
    g_xom_last_gfx_cfg.low_volumetric  = g_st.cfg.low_volumetric;
    g_xom_last_gfx_cfg.low_bvh         = g_st.cfg.low_bvh;
    g_xom_last_gfx_cfg.pro_rt_half     = g_st.cfg.pro_rt_half;
    g_xom_last_gfx_cfg.res_pct         = g_st.cfg.res_pct;
    g_xom_last_gfx_cfg.fps             = g_st.cfg.fps;
    g_xom_last_gfx_cfg.motion_blur     = g_st.cfg.motion_blur;
    g_xom_last_gfx_cfg.lod_scale       = g_st.cfg.lod_scale;
    g_xom_gfx_scan_ms     = 0;
    g_xom_gfx_dirty       = 0;
    g_xom_gfx_owned       = 0;
    g_xom_gfx_live        = 0;
    g_xom_res_live        = 0;
    g_xom_gfx_reapply_check = 0;
    g_xom_gfx_fail_cnt    = 0;
    g_xom_univ_boot_done  = 0;
    g_xom_dyn_ft_us_rva   = 0u;
    g_xom_ft_cand_n       = 0u;
    g_xom_ft_want_us      = 0u;
    g_xom_univ_last_reapply_ms = 0;
    memset(&g_xom_rx, 0, sizeof(g_xom_rx));
    g_last_xom_rx_ms      = 0;
    g_xom_ft_ptr_synced   = 0;
    g_proc_suspended      = 0;
    g_suspend_quiet_until_ms = 0;
    g_xom_write_backoff_until_ms = 0;
    g_xom_write_fail_streak = 0u;
    g_last_fps_ms      = now_ms();
    /* Flush any pending debounced slider/toggle save before rebuilding SHM for the detected profile */
    if (g_cfg_save_dirty) {
        g_cfg_save_dirty = 0;
        vt_config_save(&g_st.cfg, VT_CONFIG_PATH);
    }
    vt_build_shm(&g_st.shm, g_st.cfg.preset, &g_st.sliders, g_st.auto_lod);
    if (g_st.xom_mode) {
        g_tc_hook_rc  = VT_HOOK_ALREADY;
        g_fov_hook_rc = VT_HOOK_ALREADY;
        g_asp_hook_rc = VT_HOOK_ALREADY;
        xom_keepalive_tick(&g_st, now_ms());
    } else {
        install_timecycle_hook(&g_st);
        push_camera_to_game(&g_st);
        push_fg_ctrl_to_game(&g_st);
        if (g_st.lod_lock || g_st.sky_fix || g_st.quality_lock)
            apply_antidowngrade_to_game(&g_st);
    }
    {
        char warn[256];
        if (vt_check_compat(&g_st.cfg, g_st.is_pro, warn, sizeof(warn)) != 0u && g_io.log_fn)
            g_io.log_fn("INFO", "vt: compat notice: %s", warn);
    }
}

void vt_bridge_attach(uint32_t pid, uint64_t base) {
    vt_bridge_attach_ex(pid, base, 0);
}

void vt_bridge_detach(void) {
    g_st.game_attached = 0;
    g_st.game_pid      = 0;
    g_st.game_base     = 0;
    g_st.xom_mode      = 0;
    g_st.xom_rx        = 0;
    g_st.xom_applied_lock = 0u;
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
    g_drs_manual_lock     = 0;
    g_pause_120_active    = 0;
    g_pad_combo_held      = 0u;
    g_pad_shortcut_hooked = 0;
    g_last_shortcut_ms    = 0;
    g_last_xom_ms         = 0;
    g_xom_last_logged_us  = 0u;
    g_xom_last_logged_lock = 0xffu;
    g_xom_lod_owned       = 0;
    g_xom_last_logged_lod = 0u;
    g_xom_fwtimer_rva     = 0u;
    g_xom_cand_rva        = 0u;
    g_xom_cand_fc         = 0u;
    g_xom_cand_ms         = 0u;
    g_xom_last_fc         = 0u;
    g_xom_scan_ms         = 0;
    g_xom_scan_lo         = 0u;
    g_xom_scan_hi         = 0u;
    g_xom_scan_bounds_set = 0;
    g_xom_bss_lo          = 0u;
    g_xom_bss_hi          = 0u;
    g_xom_bss_bounds_set  = 0;
    g_xom_attach_ms       = 0;
    g_xom_scan_attempts   = 0u;
    g_xom_scan_logged     = 0;
    g_xom_gfx_scan_logged = 0;
    g_xom_gfx_miss_logged = 0;
    g_xom_reject_n        = 0u;
    g_xom_gfx_ptr_rva     = 0u;
    g_xom_gfx_mgr_va      = 0ull;
    g_xom_gfx_pending_delta = 0u;
    memset(&g_xom_gfx_stock, 0, sizeof(g_xom_gfx_stock));
    memset(&g_xom_last_gfx_cfg, 0, sizeof(g_xom_last_gfx_cfg));
    g_xom_gfx_scan_ms     = 0;
    g_xom_gfx_dirty       = 0;
    g_xom_gfx_owned       = 0;
    g_xom_gfx_live        = 0;
    g_xom_res_live        = 0;
    g_xom_gfx_reapply_check = 0;
    g_xom_gfx_fail_cnt    = 0;
    g_xom_univ_boot_done  = 0;
    g_xom_dyn_ft_us_rva   = 0u;
    g_xom_ft_cand_n       = 0u;
    g_xom_ft_want_us      = 0u;
    g_xom_univ_last_reapply_ms = 0;
    memset(&g_xom_rx, 0, sizeof(g_xom_rx));
    g_last_xom_rx_ms      = 0;
    g_xom_ft_ptr_synced   = 0;
    g_proc_suspended      = 0;
    g_suspend_quiet_until_ms = 0;
    g_xom_write_backoff_until_ms = 0;
    g_xom_write_fail_streak = 0u;
}

/* Retail XO RX runtime tick: handles DualSense L1+R1 shortcuts, live FrameGen &
 * VRR LFC telemetry, Pause/Map 120 FPS, and dynamic target_ft_us arena sync
 * using ONLY our MAP_ANON RW pages and verified rw- .bss (zero .text touches). */
static void xom_rx_tick(struct vt_state *st, unsigned long now) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint32_t pid = (uint32_t)st->game_pid;
    uint64_t base = st->game_base;
    uint32_t ft_rva = prof->g_target_frametime_us_rva
                          ? prof->g_target_frametime_us_rva
                          : g_xom_dyn_ft_us_rva;

    if (!g_xom_rx.rx_active || !g_io.read_mem)
        return;

    /* 1. DualSense L1+R1 shortcuts (every tick from arena pad_btn_va) */
    if (st->cfg.shortcuts && g_xom_rx.pad_btn_va != 0ull) {
        uint32_t btns = 0u;
        if (g_io.read_mem(pid, g_xom_rx.pad_btn_va, (uint8_t *)&btns, sizeof(btns)) == 0) {
            uint32_t combo = ((btns & VT_PAD_SHOULDER_MASK) == VT_PAD_L1_R1_MASK)
                             ? (btns & VT_PAD_SHORTCUT_MASK) : 0u;
            uint32_t edge = combo & ~g_pad_combo_held;
            if (edge != 0u) {
                if ((edge & VT_PAD_DPAD_DOWN) && st->cfg.fps > 30u &&
                    (now - g_last_shortcut_ms >= 800u)) {
                    g_last_shortcut_ms = now;
                    g_minigame_30_active = !g_minigame_30_active;
                    if (!g_pause_120_active) {
                        uint32_t tgt_fps = g_minigame_30_active ? 30u : st->cfg.fps;
                        uint32_t ft_us = 1000000u / tgt_fps;
                        uint8_t want_lock = (st->hz120_active && !g_xom_rx.fg_active)
                                                ? xom_120hz_requested_lock(tgt_fps) : 0xffu;
                        xom_sync_arena_ft(st, tgt_fps);
                        if (ft_rva != 0u)
                            (void)xom_write_mem(pid, base + ft_rva, (const uint8_t *)&ft_us, 4u);
                        if (prof->g_requested_framelock_rva != 0u)
                            (void)xom_write_mem(pid, base + prof->g_requested_framelock_rva, &want_lock, 1u);
                    }
                    if (g_minigame_30_active) {
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "xom_rx: minigame30 L1+R1+Down -> 30 FPS");
                        if (g_io.notify_fn)
                            g_io.notify_fn("ViceTuner: Minigame Mode (30 FPS)\nPress L1+R1+Down to restore");
                    } else {
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "xom_rx: minigame30 L1+R1+Down -> restored %u FPS", st->cfg.fps);
                        if (g_io.notify_fn)
                            g_io.notify_fn("ViceTuner: Restored %u FPS", st->cfg.fps);
                    }
                } else if ((edge & VT_PAD_DPAD_UP) && (now - g_last_shortcut_ms >= 800u)) {
                    g_last_shortcut_ms = now;
                    if (g_xom_rx.fg_active && st->fg_reg_state != 0u && st->cfg.fg != 0u) {
                        static const char *const mnames[4] = { "Low-Latency 2x", "Smooth 2x", "Smooth 3x", "MOTION 2x" };
                        const uint32_t next[] = {1u, 3u, 0u, st->hz120_active ? 2u : 0u};
                        st->cfg.fg_mode = next[st->cfg.fg_mode & 3u];
                        if (!g_pause_120_active)
                            push_fg_ctrl_to_game(st);
                        g_cfg_save_dirty  = 1;
                        g_cfg_save_due_ms = now + 500u;
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "xom_rx: shortcuts L1+R1+Up -> FG mode %s", mnames[st->cfg.fg_mode]);
                        if (g_io.notify_fn)
                            g_io.notify_fn("ViceTuner: FrameGen -> %s", mnames[st->cfg.fg_mode]);
                    } else if (g_io.notify_fn) {
                        g_io.notify_fn("ViceTuner: FrameGen is OFF\nEnable in Web UI before launch");
                    }
                } else if ((edge & (VT_PAD_DPAD_LEFT | VT_PAD_DPAD_RIGHT | VT_PAD_R3)) &&
                           (now - g_last_shortcut_ms >= 800u)) {
                    g_last_shortcut_ms = now;
                    if (g_io.notify_fn)
                        g_io.notify_fn("ViceTuner: Visuals / Live DRS require Full Mode (FSELF/dump)");
                }
            }
            g_pad_combo_held = combo;
        }
    } else {
        g_pad_combo_held = 0u;
    }

    if (g_last_xom_rx_ms != 0ul && now - g_last_xom_rx_ms < 500u)
        return;
    g_last_xom_rx_ms = now;

    if (g_xom_dyn_ft_us_rva != 0u && !g_xom_ft_ptr_synced)
        xom_sync_arena_ft(st, g_minigame_30_active ? 30u : (st->cfg.fps ? st->cfg.fps : 60u));

    /* 2. Live FrameGen telemetry & Pause/Map 120 FPS (from arena fg_ctx_va) */
    if (g_xom_rx.fg_ctx_va != 0ull) {
        struct fg_rt_ctx fctx;
        if (g_io.read_mem(pid, g_xom_rx.fg_ctx_va, (uint8_t *)&fctx, sizeof(fctx)) == 0) {
            if (g_xom_rx.fg_active && fctx.reg_state != 0u) {
                st->fg_flips     = fctx.fg_flip_cnt;
                st->fg_skips     = fctx.fg_skip_cnt;
                st->fg_avg_dt_us = fctx.avg_dt_us;
                st->fg_rate      = (uint32_t)fctx.game_flip_rate;
                st->fg_reg_state = fctx.reg_state;
                if (fctx.exec_mode == 5u)
                    st->is_pro = 1;
                if (st->vrr_on < 0 && fctx.fg_buf_va != 0ull) {
                    struct fg_pace_ctl sched;
                    if (g_io.read_mem(pid, fctx.fg_buf_va + FG_SCRATCH_OFF + FG_SCHED_OFF,
                                      (uint8_t *)&sched, sizeof(sched)) == 0 &&
                        sched.vrr_probed && sched.vrr_on >= 0) {
                        st->vrr_on     = sched.vrr_on;
                        st->vrr_min_hz = sched.vrr_min_hz;
                        st->vrr_max_hz = sched.vrr_max_hz;
                    }
                }
            }

            /* Pause/Map 120 FPS on 120 Hz displays */
            if (st->hz120_active &&
                (g_pause_120_active || (st->cfg.fps > 0u && st->cfg.fps < 120u))) {
                uint32_t exec_now = fctx.exec_count;
                if (g_last_exec_cnt > 0u && exec_now >= g_last_exec_cnt && exec_now > 60u) {
                    uint32_t exec_dt = exec_now - g_last_exec_cnt;
                    if (!g_pause_120_active && st->cfg.fps > 0u && st->cfg.fps < 120u &&
                        exec_dt <= 2u && st->live_fps >= 15.0f) {
                        uint32_t ft120 = 8333u;
                        uint8_t lock120 = 1u;
                        g_pause_120_active = 1;
                        if (g_xom_rx.lfc_ctx_va && !g_xom_rx.fg_active &&
                            (st->lfc_rate >= 0 || st->cfg.lfc)) {
                            uint32_t lfc_off = 1u;
                            (void)xom_write_mem(pid, g_xom_rx.lfc_ctx_va,
                                                (const uint8_t *)&lfc_off, sizeof(lfc_off));
                        }
                        if (ft_rva != 0u)
                            (void)xom_write_mem(pid, base + ft_rva, (const uint8_t *)&ft120, 4u);
                        if (prof->g_requested_framelock_rva != 0u)
                            (void)xom_write_mem(pid, base + prof->g_requested_framelock_rva, &lock120, 1u);
                        xom_sync_arena_ft(st, 120u);
                        if (g_xom_rx.fg_active && st->fg_reg_state != 0u)
                            push_fg_ctrl_to_game(st);
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "xom_rx: pause120 Pause/Map -> 120 FPS (exec_dt=%u)",
                                        (unsigned)exec_dt);
                    } else if (g_pause_120_active && exec_dt >= 5u) {
                        uint32_t restore_fps = g_minigame_30_active ? 30u : (st->cfg.fps ? st->cfg.fps : 60u);
                        uint32_t ft_user = 1000000u / restore_fps;
                        uint8_t want_lock = (!g_xom_rx.fg_active)
                                                ? xom_120hz_requested_lock(restore_fps) : 0xffu;
                        g_pause_120_active = 0;
                        if (g_xom_rx.fg_active && st->fg_reg_state != 0u && fctx.fg_buf_va != 0ull) {
                            uint32_t zero32 = 0u;
                            uint32_t unk_wait = FG_SCHED_WAIT_UNKNOWN;
                            uint64_t sched_va = fctx.fg_buf_va + FG_SCRATCH_OFF + FG_SCHED_OFF;
                            (void)xom_write_mem(pid, sched_va + offsetof(struct fg_pace_ctl, seen),
                                                (const uint8_t *)&zero32, sizeof(zero32));
                            (void)xom_write_mem(pid, sched_va + offsetof(struct fg_pace_ctl, prev_wait_us),
                                                (const uint8_t *)&unk_wait, sizeof(unk_wait));
                            (void)xom_write_mem(pid, sched_va + offsetof(struct fg_pace_ctl, paced_frame_us),
                                                (const uint8_t *)&zero32, sizeof(zero32));
                        }
                        if (ft_rva != 0u)
                            (void)xom_write_mem(pid, base + ft_rva, (const uint8_t *)&ft_user, 4u);
                        if (prof->g_requested_framelock_rva != 0u)
                            (void)xom_write_mem(pid, base + prof->g_requested_framelock_rva, &want_lock, 1u);
                        xom_sync_arena_ft(st, restore_fps);
                        if (g_xom_rx.fg_active && st->fg_reg_state != 0u)
                            push_fg_ctrl_to_game(st);
                        if (g_xom_rx.lfc_ctx_va && !g_xom_rx.fg_active && st->cfg.lfc) {
                            uint32_t lfc_on = 0u;
                            (void)xom_write_mem(pid, g_xom_rx.lfc_ctx_va,
                                                (const uint8_t *)&lfc_on, sizeof(lfc_on));
                        }
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "xom_rx: pause120 Gameplay -> restored %u FPS (exec_dt=%u)",
                                        restore_fps, (unsigned)exec_dt);
                    }
                }
                g_last_exec_cnt = exec_now;
            }
        }
    }

    /* 3. Live VRR LFC telemetry (from arena lfc_ctx_va when FG is OFF) */
    if (g_xom_rx.lfc_ctx_va != 0ull && !g_xom_rx.fg_active) {
        struct lfc_rt_ctx lctx;
        st->lfc_rate = -1;
        if (g_io.read_mem(pid, g_xom_rx.lfc_ctx_va, (uint8_t *)&lctx, sizeof(lctx)) == 0 &&
            lctx.flips != 0u && !lctx.off) {
            st->lfc_rate    = lctx.held_rate >= 0 ? lctx.held_rate : lctx.game_flip_rate;
            st->lfc_changes = lctx.rate_changes;
        }
    }
}

void vt_bridge_poll(int timeout_ms) {
    unsigned long pre_now = now_ms();
    if (g_last_poll_ms != 0 && pre_now > g_last_poll_ms && (pre_now - g_last_poll_ms) > 5000u) {
        /* Woke from PS5 Rest Mode: kernel invalidates listening sockets across sleep,
         * and the game process needs a brief grace window to page back in cleanly (#146). */
        if (g_srv_fd >= 0) {
            vt_web_stop(g_srv_fd);
            g_srv_fd = -1;
        }
        g_rebind_due_ms = pre_now + 2500u;
        g_suspend_quiet_until_ms = pre_now + 3000u;
        g_xom_write_backoff_until_ms = 0ul;
        g_xom_write_fail_streak = 0u;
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
    if (g_suspend_quiet_until_ms != 0ul && now < g_suspend_quiet_until_ms)
        return;
    if (g_io.is_proc_stopped) {
        if (g_io.is_proc_stopped((uint32_t)g_st.game_pid)) {
            if (!g_proc_suspended) {
                g_proc_suspended = 1;
                if (g_io.log_fn)
                    g_io.log_fn("INFO", "suspend: game pid %d stopped/suspending; pausing memory I/O",
                                g_st.game_pid);
            }
            return;
        }
        if (g_proc_suspended) {
            g_proc_suspended = 0;
            g_xom_write_backoff_until_ms = 0ul;
            g_xom_write_fail_streak = 0u;
            g_last_fps_ms = now;
            if (g_io.log_fn)
                g_io.log_fn("INFO", "suspend: game pid %d resumed; resuming memory I/O",
                            g_st.game_pid);
        }
    }
    if (g_st.xom_mode) {
        xom_fps_tick(&g_st, now);
        if (g_last_xom_ms == 0 || now - g_last_xom_ms >= 250u) {
            g_last_xom_ms = now;
            xom_keepalive_tick(&g_st, now);
            xom_gfx_tick(&g_st, now);
        }
        if (g_xom_rx.rx_active)
            xom_rx_tick(&g_st, now);
        return;
    }
    const struct vt_build_profile *prof = vt_profile_get();

    /* DualSense L1 + R1 + D-Pad / R3 in-game shortcuts (L2/R2 released):
     *   Down       : toggle 30 FPS Minigame Mode (when fps > 30)
     *   Left/Right : cycle the 16 ReShade presets live
     *   Up         : cycle FrameGen modes live
     *   R3         : cycle live render scale % (45%..boot res_pct, #101) */
    if (g_io.write_mem && g_st.cfg.shortcuts) {
        uint32_t btns = 0u;
        if (g_io.read_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->vt_pad_btn_rva,
                          (uint8_t *)&btns, sizeof(btns)) == 0) {
            uint32_t combo = ((btns & VT_PAD_SHOULDER_MASK) == VT_PAD_L1_R1_MASK)
                             ? (btns & VT_PAD_SHORTCUT_MASK) : 0u;
            uint32_t edge = combo & ~g_pad_combo_held;
            if (edge != 0u) {
                if ((edge & VT_PAD_DPAD_DOWN) && g_st.cfg.fps > 30u &&
                    (now - g_last_shortcut_ms >= 800u)) {
                    uint8_t auto_lock = 0xffu;
                    g_last_shortcut_ms = now;
                    g_minigame_30_active = !g_minigame_30_active;
                    if (!g_pause_120_active) {
                        uint32_t tgt_fps = g_minigame_30_active ? 30u : g_st.cfg.fps;
                        uint32_t ft_us = 1000000u / tgt_fps;
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->g_target_frametime_us_rva,
                                       (const uint8_t *)&ft_us, 4u);
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->g_requested_framelock_rva,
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
                        static const char *const mnames[4] = { "Low-Latency 2x", "Smooth 2x", "Smooth 3x", "MOTION 2x" };
                        /* Keep 2 reserved for Smooth 3x on 120 Hz panels. */
                        const uint32_t next[] = {1u, 3u, 0u, g_st.hz120_active ? 2u : 0u};
                        g_st.cfg.fg_mode = next[g_st.cfg.fg_mode & 3u];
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
                } else if ((edge & VT_PAD_R3) && (now - g_last_shortcut_ms >= 350u)) {
                    g_last_shortcut_ms = now;
                    if (g_st.drs_max_pct == 0u) {
                        if (g_io.notify_fn)
                            g_io.notify_fn("ViceTuner: Live Render Scale\nSet Render Scale > 0%% before launch");
                    } else if (g_st.drs_max_pct <= 45u) {
                        if (g_io.notify_fn)
                            g_io.notify_fn("ViceTuner: Render Scale 45%%\nRaise boot Render Scale to cycle higher");
                    } else {
                        uint32_t cur_p = g_st.drs_pct ? g_st.drs_pct : g_st.drs_max_pct;
                        uint32_t next_p = next_live_res_pct(cur_p, g_st.drs_max_pct);
                        uint32_t rw = push_drs_scale_to_game(&g_st, next_p);
                        uint32_t rh = (rw * 9u) / 16u;
                        g_drs_manual_lock = 1;
                        g_drs_low_streak = 0;
                        g_drs_high_streak = 0;
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "shortcuts: L1+R1+R3 -> live render scale %u%% (%ux%u, max %u%%)",
                                        next_p, rw, rh, g_st.drs_max_pct);
                        if (g_io.notify_fn)
                            g_io.notify_fn("ViceTuner: Render Scale %u%% (%ux%u)\nL1+R1+R3 to cycle (max %u%%)",
                                           next_p, rw, rh, g_st.drs_max_pct);
                    }
                }
            }
            g_pad_combo_held = combo;
        }
    } else {
        g_pad_combo_held = 0u;
    }

    if (now - g_last_fps_ms < 500u) return;
    unsigned long dt = now - g_last_fps_ms;
    g_last_fps_ms = now;

    uint64_t fc = 0;
    if (g_io.read_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->vt_tc_shm_rva,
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
        if (g_st.hz120_active &&
            (g_pause_120_active || (g_st.cfg.fps > 0u && g_st.cfg.fps < 120u)) &&
            g_io.write_mem) {
            uint32_t exec_now = 0u;
            if (g_io.read_mem((uint32_t)g_st.game_pid,
                              g_st.game_base + prof->fg_rt_ctx_rva + offsetof(struct fg_rt_ctx, exec_count),
                              (uint8_t *)&exec_now, sizeof(exec_now)) == 0) {
                if (g_last_exec_cnt > 0u && exec_now >= g_last_exec_cnt && exec_now > 60u) {
                    uint32_t exec_dt = exec_now - g_last_exec_cnt;
                    if (!g_pause_120_active && g_st.cfg.fps > 0u && g_st.cfg.fps < 120u &&
                        exec_dt <= 2u && g_st.live_fps >= 15.0f) {
                        uint32_t ft120 = 8333u;
                        uint8_t auto_lock = 0xffu;
                        g_pause_120_active = 1;
                        if (g_st.lfc_rate >= 0 || (g_st.cfg.lfc && !g_st.cfg.fg)) {
                            uint32_t lfc_off = 1u;
                            g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->lfc_rt_ctx_rva,
                                           (const uint8_t *)&lfc_off, sizeof(lfc_off));
                        }
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->g_target_frametime_us_rva,
                                       (const uint8_t *)&ft120, 4u);
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->g_requested_framelock_rva,
                                       &auto_lock, 1u);
                        if (g_st.fg_reg_state != 0u)
                            push_fg_ctrl_to_game(&g_st);
                        if (g_io.log_fn)
                            g_io.log_fn("INFO", "pause120: Pause/Map -> 120 FPS (exec_dt=%u)",
                                        (unsigned)exec_dt);
                    } else if (g_pause_120_active && exec_dt >= 5u) {
                        uint32_t restore_fps = g_minigame_30_active ? 30u : (g_st.cfg.fps ? g_st.cfg.fps : 60u);
                        uint32_t ft_user = 1000000u / restore_fps;
                        uint8_t auto_lock = 0xffu;
                        g_pause_120_active = 0;
                        if (g_st.fg_reg_state != 0u && g_io.read_mem) {
                            uint64_t fg_buf_va = 0ull;
                            uint64_t buf_va_addr = g_st.game_base + prof->fg_rt_ctx_rva + offsetof(struct fg_rt_ctx, fg_buf_va);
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
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->g_target_frametime_us_rva,
                                       (const uint8_t *)&ft_user, 4u);
                        g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->g_requested_framelock_rva,
                                       &auto_lock, 1u);
                        if (g_st.fg_reg_state != 0u)
                            push_fg_ctrl_to_game(&g_st);
                        if (g_st.lfc_rate >= 0 || (g_st.cfg.lfc && !g_st.cfg.fg)) {
                            uint32_t lfc_on = 0u;
                            g_io.write_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->lfc_rt_ctx_rva,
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
        if ((g_st.cfg.auto_fps == 40u || g_st.cfg.auto_fps == 60u) && g_st.live_fps >= 10.0f) {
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
        /* Dynamic Resolution Scaling (DRS): smoothly scales down within boot VRAM ceiling.
         * Clamp DRS target to <= cfg.fps (#95) so e.g. drs=60 with fps=40 never forces
         * permanent downscaling below boot res_pct (which shifts planar mirror viewports). */
        if (g_st.cfg.drs > 0u && !g_drs_manual_lock && g_st.drs_max_pct >= 47u && g_st.live_fps >= 10.0f) {
            uint32_t eff_drs = g_st.cfg.drs;
            if (g_st.cfg.fps > 0u && eff_drs > g_st.cfg.fps)
                eff_drs = g_st.cfg.fps;
            float target = (float)eff_drs;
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
        if (g_io.read_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->fg_rt_ctx_rva,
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
        if (g_io.read_mem((uint32_t)g_st.game_pid, g_st.game_base + prof->lfc_rt_ctx_rva,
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
    /* Flush pending debounced Visuals toggle/slider save so launching the game never reverts it */
    if (g_cfg_save_dirty) {
        g_cfg_save_dirty = 0;
        vt_config_save(&g_st.cfg, VT_CONFIG_PATH);
    }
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
    g_st.cam.fov_scale        = g_st.cfg.fov_scale;
    g_st.cam.aspect_mode      = g_st.cfg.aspect_mode;
    vt_camera_clamp(&g_st.cam);
    vt_camera_build_shm(&g_st.cam_shm, &g_st.cam);
    vt_build_shm(&g_st.shm, g_st.cfg.preset, &g_st.sliders, g_st.auto_lod);
}

const struct vt_config *vt_bridge_config(void) {
    return &g_st.cfg;
}
