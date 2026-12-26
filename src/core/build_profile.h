/* build_profile.h -- Runtime GTA VI eboot.bin build profiles (01.000-01.002 & 01.003.001). */
#ifndef VT_BUILD_PROFILE_H
#define VT_BUILD_PROFILE_H

#include <stddef.h>
#include <stdint.h>

struct vt_build_profile {
    const char *name;
    int exact_ctx; /* 1 = exact 64B context match, 0 = RIP-disp32-tolerant match */

    /* Core patch site RVAs (36 sites from patch_data.h) */
    uint32_t intro_logo_rva;
    uint32_t site1_rva;
    uint32_t site2_rva;
    uint32_t timestep_rva;
    uint32_t timestep2_rva;
    uint32_t taa2u_rva;
    uint32_t pssr_rva;
    uint32_t hz1_a_rva, hz1_b_rva, hz1_c_rva;
    uint32_t hz2_a_rva, hz2_b_rva, hz2_c_rva;
    uint32_t hz3_a_rva, hz3_b_rva, hz3_c_rva;
    uint32_t out_w_rva, out_h1_rva, out_h2_rva;
    uint32_t pro_rt_half_rva[4];
    uint32_t pro_taa2u_rva;
    uint32_t low_shadows_rva;
    uint32_t low_shadows2_rva;
    uint32_t rt_dyn_shadows_rva;
    uint32_t rt_lod_shadows_rva;
    uint32_t low_reflections_rva;
    uint32_t low_vol1_rva;
    uint32_t low_vol2_rva;
    uint32_t lod_scale_rva;
    uint32_t low_bvh_rva;
    uint32_t motion_blur1_rva;
    uint32_t motion_blur2_rva;
    uint32_t close_fix_rva; /* 0 on 01.003+ (fixed natively by Rockstar) */

    /* Main pool & Pro/Base high-res heap expansion */
    uint32_t pool_rvas[10];
    uint32_t heap_pages_rva;
    uint32_t base_heap_pages_rva;
    uint32_t heap_size_g_rva;
    uint32_t lea1_rva;
    uint32_t lea2_rva;
    uint32_t lea1_orig_disp;
    uint32_t lea2_orig_disp;
    uint32_t heap2_rva;
    uint32_t base_heap2_rva;
    uint32_t new_array_rva;
    uint32_t new_array_end_rva;

    /* Live RAM globals */
    uint32_t g_target_frametime_us_rva;
    uint32_t g_requested_framelock_rva;
    uint32_t g_applied_framelock_rva;
    uint32_t g_min_frame_sec_rva;
    uint32_t g_target_frame_sec_rva;
    uint32_t g_motion_blur_rva;
    uint32_t g_lod_scale_rva;
    uint32_t fwtimer_sys_rva;      /* exact 28-byte fwTimer system block (0 = auto-locate in rw-) */
    uint32_t fwtimer_sys_hint_rva; /* expected rw- center for bounded read-only scan              */
    uint32_t settings_mgr_ptr_rva; /* exact CSettingsManager* ptr in rw- (0 = auto-locate in rw-) */
    uint32_t settings_mgr_hint_rva;/* expected rw- center for CSettingsManager* read-only scan    */
    uint32_t fg_weather_state_rva;

    /* Dynamic 181-cycle weather unlock (weather_fix=1, zero code cave) */
    uint32_t wfix_classic1_rva;
    uint32_t wfix_classic2_rva;
    uint32_t wfix_classic1_disp;

    /* Upscaler Execute + vtable slots */
    uint32_t taa2u_exec_rva;
    uint32_t pssr_exec_rva;
    uint32_t taa2u_exec_vtable_rva;
    uint32_t pssr_exec_vtable_rva;

    /* .text bounds & code caves */
    uint32_t text_max_rva;
    uint32_t fg_rt_cave_min_rva;
    uint32_t fg_pass2_end_rva;
    uint32_t tc_cave_rva;
    uint32_t cam_fov_cave_rva;
    uint32_t cam_asp_cave_rva;
    uint32_t force120_cave_rva;
    uint32_t force120_cave_end;
    uint32_t pause120_cave_rva;
    uint32_t pad_cave_rva;

    /* Game-writable RW .bss scratch (4 KB page, NEVER in RELRO!) */
    uint32_t vt_tc_shm_rva;
    uint32_t vt_cam_shm_rva;
    uint32_t vt_pad_btn_rva;
    uint32_t force120_status_rva;
    uint32_t fg_rt_ctx_rva;
    uint32_t lfc_rt_ctx_rva;

    /* Host-written / game-read-only RELRO tail tables */
    uint32_t force120_sym_rva;
    uint32_t vt_drs_scale_rva;
    uint32_t fg_rt_ctrl_rva;
    uint32_t fg_rt_syms_rva;

    /* GOT window & VideoOut / AGC GOT slots */
    uint32_t got_start_rva;
    uint32_t got_end_rva;
    uint32_t force120_got_rva;
    uint32_t vo_reg_bufs2_got_rva;
    uint32_t vo_submit_flip_got_rva;
    uint32_t vo_get_flip_status_got_rva;
    uint32_t vo_set_flip_rate_got_rva;
    uint32_t agc_submit_dcb_got_rva;
    uint32_t agc_compute_got_rva;

    /* Timecycle / ReShade hook */
    uint32_t vt_tc_hook_rva;
    uint32_t vt_tc_canary_rva;
    uint32_t vt_tc_update_rva;
    uint32_t vt_tc_render_rva;
    uint32_t vt_tc_var_count;
    uint8_t  vt_tc_idx_mode; /* 0 = 01.000-01.002 indices, 1 = 01.003.001 (+4/+5 shift) */

    /* Camera FOV / Ultrawide Aspect hooks */
    uint32_t vt_cam_fov_rva;
    uint32_t vt_cam_asp_rva;
    int32_t  vt_cam_asp_stack_disp;
    uint8_t  vt_cam_fov_reg_modrm; /* 0x86 = [r14+0x6e8], 0x85 = [r13+0x6e8] */

    /* Feature capability flags */
    uint8_t has_heap_patch;
    uint8_t has_fg_runtime;
    uint8_t has_weather_classic; /* 181-cycle unlock (weather_fix=1, zero cave) */
    uint8_t has_camera_hooks;
    uint8_t has_sky_fix;
    uint8_t has_antidowngrade;   /* full lod_lock + quality_lock */
};

const struct vt_build_profile *vt_profile_get(void);
void vt_profile_set(const struct vt_build_profile *p);
size_t vt_profile_count(void);
const struct vt_build_profile *vt_profile_by_index(size_t idx);
const struct vt_build_profile *vt_profile_generic_xom(void);

#endif /* VT_BUILD_PROFILE_H */
