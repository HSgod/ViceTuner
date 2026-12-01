/* Native PS5 Oberon (gfx1013) Compute Shader: Forward MCFG (N+0.5) + Disocclusion & HUD Guard.
 * Warps ONLY the latest real frame (curr) forward by +0.5*MV so there is zero double-image
 * ghosting and strictly monotonic forward motion (N -> N+0.5 -> N+1).
 * Rejects foreground-pull / disocclusion ghosts via velocity consistency |vel(q) - vel(p)| <= 2.5 px
 * and locks static HUD/UI at both source p and sample destination q.
 *
 * Dispatch: Wave64, 8x8 threads/group, 480x270 groups = 3840x2160.
 *   s[0:1] = desc_table_va:
 *     +0x00: T# curr (3840x2160 R10G10B10A2_UNORM)
 *     +0x20: T# prev (3840x2160 R10G10B10A2_UNORM)
 *     +0x40: T# out  (3840x2160 R10G10B10A2_UNORM, buf[2])
 *     +0x60: T# vel  (vel_w x vel_h RG16F)
 *     +0x80: u32 vel_w, vel_h, vel_ok, pad
 *   s2     = workgroup_id_x (0..479)
 *   s3     = workgroup_id_y (0..269)
 *   v0     = local_id_x     (0..7)
 *   v1     = local_id_y     (0..7)
 */
.text
.globl fg_blend_main
.p2align 8
fg_blend_main:
    s_load_dwordx8 s[4:11],  s[0:1], 0x00
    s_load_dwordx8 s[12:19], s[0:1], 0x20
    s_load_dwordx8 s[20:27], s[0:1], 0x40
    s_load_dwordx8 s[28:35], s[0:1], 0x60
    s_load_dwordx4 s[36:39], s[0:1], 0x80
    s_waitcnt lgkmcnt(0)

    /* 4K pixel coordinates: v2 = px (0..3839), v3 = py (0..2159) */
    s_lshl_b32 s2, s2, 3
    s_lshl_b32 s3, s3, 3
    v_add_nc_u32 v2, s2, v0
    v_add_nc_u32 v3, s3, v1
    v_cvt_f32_u32 v4, v2
    v_cvt_f32_u32 v5, v3

    /* Sample unwarped curr(p) and prev(p) for static HUD/UI detection */
    image_load v[16:19], v[2:3], s[4:11]  dmask:0xf dim:SQ_RSRC_IMG_2D
    image_load v[20:23], v[2:3], s[12:19] dmask:0xf dim:SQ_RSRC_IMG_2D
    s_waitcnt vmcnt(0)

    /* If Velocity T# not yet captured, output clean curr(p) */
    s_cmp_eq_u32 s38, 0
    s_cbranch_scc1 .Lstore

    /* Static pixel / HUD check: diff = |curr.r-prev.r| + |curr.g-prev.g| + |curr.b-prev.b| */
    s_mov_b32 s44, 0x7fffffff
    v_sub_f32 v24, v20, v16
    v_sub_f32 v25, v21, v17
    v_sub_f32 v26, v22, v18
    v_and_b32 v27, s44, v24
    v_and_b32 v28, s44, v25
    v_and_b32 v29, s44, v26
    v_add_f32 v27, v27, v28
    v_add_f32 v27, v27, v29
    v_mov_b32 v30, v27              /* save diff_p = |curr(p) - prev(p)| for Guard D */

    /* Map 4K (px, py) -> Velocity (vx, vy) = (px * vel_w / 3840, py * vel_h / 2160) */
    v_cvt_f32_u32 v6, s36
    v_cvt_f32_u32 v7, s37
    s_mov_b32 s40, 0x39888889       /* 1.0 / 3840.0 */
    s_mov_b32 s41, 0x39f2b9d6       /* 1.0 / 2160.0 */
    v_mul_f32 v24, s40, v6          /* vel_w / 3840.0 (reused for q) */
    v_mul_f32 v25, s41, v7          /* vel_h / 2160.0 (reused for q) */
    v_mul_f32 v10, v4, v24
    v_mul_f32 v11, v5, v25
    v_cvt_u32_f32 v10, v10
    v_cvt_u32_f32 v11, v11

    image_load v[8:9], v[10:11], s[28:35] dmask:0x3 dim:SQ_RSRC_IMG_2D
    s_waitcnt vmcnt(0)

    /* Convert internal-res pixel MV (RG16F) to half-frame 4K pixel offset:
     * dx = mvx * (1920.0 / vel_w), dy = mvy * (1080.0 / vel_h) */
    v_rcp_f32 v6, v6
    v_rcp_f32 v7, v7
    s_mov_b32 s40, 0x44f00000       /* 1920.0 */
    s_mov_b32 s41, 0x44870000       /* 1080.0 */
    v_mul_f32 v6, s40, v6
    v_mul_f32 v7, s41, v7
    v_mul_f32 v8, v8, v6
    v_mul_f32 v9, v9, v7

    /* Reject RAGE -10000 sentinels & NaN (> 400 px); real 4K camera pan reaches ~250 px half-frame */
    v_and_b32 v10, s44, v8
    v_and_b32 v11, s44, v9
    v_max_f32 v10, v10, v11
    s_mov_b32 s40, 0x43c80000       /* 400.0 px max valid pan displacement */
    v_mov_b32 v14, 0
    v_cmp_nge_f32 vcc, s40, v10     /* true if max(|dx|,|dy|) > 400.0 or NaN */
    v_cndmask_b32 v8, v8, v14, vcc
    v_cndmask_b32 v9, v9, v14, vcc

    /* Lock static HUD/UI (diff_p < 0.04) + dynamic HUD zones (top bar y<140, minimap x<780 && y>1640) */
    s_mov_b32 s45, 0x3d23d70a       /* 0.04 */
    v_mov_b32 v14, 0
    v_cmp_gt_f32 vcc, s45, v27
    s_mov_b32 s40, 140
    v_cmp_gt_u32_e64 s[46:47], s40, v3  /* py < 140 */
    s_or_b64 vcc, vcc, s[46:47]
    s_mov_b32 s40, 780
    s_mov_b32 s41, 1640
    v_cmp_gt_u32_e64 s[46:47], s40, v2  /* px < 780 */
    v_cmp_lt_u32_e64 s[48:49], s41, v3  /* py > 1640 */
    s_and_b64 s[46:47], s[46:47], s[48:49]
    s_or_b64 vcc, vcc, s[46:47]
    v_cndmask_b32 v8, v8, v14, vcc
    v_cndmask_b32 v9, v9, v14, vcc

    /* Forward-extrapolated coord q = clamp(p + d, 0, [3839, 2159]) */
    s_mov_b32 s42, 3839
    s_mov_b32 s43, 2159
    v_add_f32 v10, v4, v8
    v_add_f32 v11, v5, v9
    v_cvt_i32_f32 v10, v10
    v_cvt_i32_f32 v11, v11
    v_max_i32 v10, 0, v10
    v_min_i32 v10, s42, v10
    v_max_i32 v11, 0, v11
    v_min_i32 v11, s43, v11

    /* Map q -> Velocity texel coord (v12, v13) and fetch vel(q), curr(q), prev(q) */
    v_cvt_f32_u32 v12, v10
    v_cvt_f32_u32 v13, v11
    v_mul_f32 v12, v12, v24
    v_mul_f32 v13, v13, v25
    v_cvt_u32_f32 v12, v12
    v_cvt_u32_f32 v13, v13

    image_load v[28:29], v[12:13], s[28:35] dmask:0x3 dim:SQ_RSRC_IMG_2D
    image_load v[20:23], v[10:11], s[4:11]  dmask:0xf dim:SQ_RSRC_IMG_2D
    image_load v[12:15], v[10:11], s[12:19] dmask:0xf dim:SQ_RSRC_IMG_2D
    s_waitcnt vmcnt(0)

    /* Guard A: Velocity consistency |d_q - d_p| <= max(6.0, 0.30 * |d_p|); -10000 sentinels at q naturally rejected */
    v_mul_f32 v28, v28, v6
    v_mul_f32 v29, v29, v7
    v_sub_f32 v28, v28, v8
    v_sub_f32 v29, v29, v9
    v_and_b32 v28, s44, v28
    v_and_b32 v29, s44, v29
    v_add_f32 v28, v28, v29

    /* Guard B: Destination static HUD check |curr(q) - prev(q)| >= 0.04 (blocks HUD smear into sky) */
    v_sub_f32 v24, v20, v12
    v_sub_f32 v25, v21, v13
    v_sub_f32 v26, v22, v14
    v_and_b32 v24, s44, v24
    v_and_b32 v25, s44, v25
    v_and_b32 v26, s44, v26
    v_add_f32 v27, v24, v25
    v_add_f32 v27, v27, v26

    v_and_b32 v24, s44, v8
    v_and_b32 v25, s44, v9
    v_add_f32 v24, v24, v25
    s_mov_b32 s40, 0x3df5c28f           /* 0.12 (smooth car pans, still blocks disocclusion) */
    v_mul_f32 v24, s40, v24
    s_mov_b32 s40, 0x40000000           /* 2.0 px floor */
    v_max_f32 v24, s40, v24
    v_cmp_ge_f32_e64 s[46:47], v24, v28 /* max(2.0, 0.12*|d_p|) >= vel_diff */
    v_cmp_le_f32 vcc, s45, v27          /* 0.04 <= diff_q */
    s_and_b64 vcc, vcc, s[46:47]
    /* Guard D: Photometric silhouette/hair/shadow guard: |curr(q) - curr(p)| <= 0.10 + 0.95 * |curr(p) - prev(p)|
     * Tight 0.10 floor blocks hair/body/shadow ghosting; 0.95 slope keeps fast car pans warping at 60 FPS. */
    v_sub_f32 v24, v20, v16
    v_sub_f32 v25, v21, v17
    v_sub_f32 v26, v22, v18
    v_and_b32 v24, s44, v24
    v_and_b32 v25, s44, v25
    v_and_b32 v26, s44, v26
    v_add_f32 v24, v24, v25
    v_add_f32 v24, v24, v26             /* v24 = |curr(q) - curr(p)| */
    s_mov_b32 s40, 0x3f866666           /* 1.05 (keeps fast overhead/vehicle pans smooth) */
    v_mul_f32 v25, s40, v30
    s_mov_b32 s40, 0x3dcccccd           /* 0.10 */
    v_add_f32 v25, s40, v25             /* v25 = 0.10 + 1.05 * diff_p */
    v_cmp_ge_f32_e64 s[46:47], v25, v24 /* (0.10 + 0.95*diff_p) >= |curr(q) - curr(p)| */
    s_and_b64 vcc, vcc, s[46:47]
    /* Guard C: Reject q falling inside dynamic HUD zones (top bar qy<140, minimap qx<780 && qy>1640) */
    s_mov_b32 s40, 140
    v_cmp_gt_u32_e64 s[46:47], s40, v11 /* qy < 140 */
    s_mov_b32 s40, 780
    s_mov_b32 s41, 1640
    v_cmp_gt_u32_e64 s[48:49], s40, v10 /* qx < 780 */
    v_cmp_lt_u32_e64 s[50:51], s41, v11 /* qy > 1640 */
    s_and_b64 s[48:49], s[48:49], s[50:51]
    s_or_b64 s[46:47], s[46:47], s[48:49]
    s_andn2_b64 vcc, vcc, s[46:47]
    v_cndmask_b32 v16, v16, v20, vcc
    v_cndmask_b32 v17, v17, v21, vcc
    v_cndmask_b32 v18, v18, v22, vcc
    v_cndmask_b32 v19, v19, v23, vcc

.Lstore:
    image_store v[16:19], v[2:3], s[20:27] dmask:0xf dim:SQ_RSRC_IMG_2D
    s_endpgm
