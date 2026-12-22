/* offsets.h -- Centralized PPSA38500 (v01.000.000 / v01.002.002) eboot.bin RVAs.
 *
 * Memory layout summary (all caves placed in 0x08f6b400..0x08f6b5ff, clear of VI-Patch
 * caves.map 0x08f6b3b1..0x08f6b700, Gyro aim XML, RawAim, and CheatRunner):
 *   .text tail caves:
 *     0x08f6b400 .. 0x08f6b49f : VT_TC_CAVE_RVA      (160 B, Timecycle ReShade hook)
 *     0x08f6b4b0 .. 0x08f6b4da : VT_CAM_FOV_CAVE_RVA ( 43 B, Camera FOV + TAA sync)
 *     0x08f6b4e0 .. 0x08f6b4fb : VT_CAM_ASP_CAVE_RVA ( 28 B, Ultrawide Aspect hook)
 *     0x08f6b500 .. 0x08f6b56e : FORCE120_CAVE_RVA   (111 B, HDMI 120 Hz GOT hook)
 *     0x08f6b5c0 .. 0x08f6b5ff : PAUSE120_CAVE_RVA   ( 64 B, TAA2U/PSSR exec counter when FG=0)
 *     0x08f6b600 .. 0x08f6b62f : PAD_CAVE_RVA        ( 48 B, DualSense shortcut stub when FG=0)
 *     0x08f6a9c0 .. 0x08f6c000 : Fallback only (FG & LFC prefer private app0 PRX .text tails)
 *   RELRO padding (untouched by crt0 .bss zeroing):
 *     0x0a3eda20               : VT_DRS_SCALE_RVA    (  4 B, live DRS render scale)
 *     0x0a3eda30               : FG_RT_CTRL_RVA      ( 16 B, FrameGen live control)
 *     0x0a3eda40               : FG_RT_SYMS_RVA      (immutable fg_rt_syms)
 *   .bss scratch (0x0dc86000..0x0dc86fff):
 *     0x0dc86000               : VT_TC_SHM_RVA       (Timecycle SHM)
 *     0x0dc86300               : VT_CAM_SHM_RVA      (Camera SHM)
 *     0x0dc86900               : FG_RT_CTX_RVA       (FrameGen runtime ctx)
 *     0x0dc86a00               : LFC_RT_CTX_RVA      (LFC runtime ctx)
 */
#ifndef OFFSETS_H
#define OFFSETS_H

/* Active versioned build profile (add new #elif profiles for 01.003+ builds).
 * Core FPS / resolution sites also support a zero-cost AOB fallback window
 * (+/-256 KB around each known RVA) that runs ONLY on byte mismatch. */
#define VT_PROFILE_NAME        "PPSA38500 01.000.000-01.002.002"
#define VT_AOB_WINDOW_BYTES    0x40000u      /* +/-256 KB fast-path AOB window */
#define VT_TEXT_MIN_RVA        0x00004000u
#define VT_TEXT_MAX_RVA        0x08f60000u

/* Built-in HDMI 120 Hz hook, Pause/Map 120 FPS & DualSense shortcut cave RVAs */
#define FORCE120_CAVE_RVA      0x08f6b500u
#define FORCE120_SYM_RVA       0x0a3eda00u
#define FORCE120_STATUS_RVA    0x0dc86600u
#define PAUSE120_CAVE_RVA      0x08f6b5c0u
#define PAD_CAVE_RVA           0x08f6b600u

/* FrameGen runtime & game globals */
#define FG_RT_CAVE_MIN_RVA     0x08f69300u
#define FG_RT_CAVE_END_RVA     0x08f6c000u
#define FG_RT_CTRL_RVA         0x0a3eda30u
#define FG_RT_SYMS_RVA         0x0a3eda40u
#define FG_RT_CTX_RVA          0x0dc86900u
#define FG_TARGET_FT_US_RVA    0x0e3be220ull /* g_TargetFrameTimeUs in eboot.bin */
#define VT_REQ_FRAMELOCK_RVA   0x0e7bbb08ull /* g_RequestedFrameLock (0xff = auto) */
#define FG_WEATHER_STATE_RVA   0x0d796d10ull /* CWeather runtime state for telemetry */

/* LFC runtime (src/lfc): behind FrameGen's 256 B ctx, up to the end of the page */
#define LFC_RT_CTX_RVA         0x0dc86a00u
#define LFC_RT_CTX_END_RVA     0x0dc87000u

/* Live Dynamic Resolution Scaling (RELRO padding, untouched by crt0) */
#define VT_DRS_SCALE_RVA       0x0a3eda20u

/* ViceTuner Timecycle / ReShade hook & game buffers */
#define VT_TC_HOOK_RVA         0x064b3f68u  /* mov rax, [0xa3e9fa8] (7B) in PostFX builder */
#define VT_TC_CAVE_RVA         0x08f6b400u  /* executable padding at end of .text (VI-Patch safe) */
#define VT_TC_SHM_RVA          0x0dc86000u  /* unused zero RW space in .bss (4 KB) */
#define VT_TC_UPDATE_RVA       0x0d799580u  /* update-thread 1407-float array */
#define VT_TC_RENDER_RVA       0x0d79ac40u  /* render-thread 1407-float double buffer */

/* ViceTuner Camera FOV & Ultrawide Aspect hooks */
#define VT_CAM_FOV_RVA         0x00a7a35bu  /* vmovss xmm0, dword ptr [rbp - 0xe30] (8B) */
#define VT_CAM_ASP_RVA         0x00a7a32cu  /* vmovss dword ptr [rbp - 0xee0], xmm1 (8B) */
#define VT_CAM_FOV_CAVE_RVA    0x08f6b4b0u  /* 43-byte FOV + TAA sync cave (VI-Patch safe) */
#define VT_CAM_ASP_CAVE_RVA    0x08f6b4e0u  /* 28-byte Aspect multiplier cave (VI-Patch safe) */
#define VT_CAM_SHM_RVA         0x0dc86300u  /* 8 bytes in .bss: {fov_scale, asp_scale} */
#define VT_PAD_BTN_RVA         0x0dc86310u  /* 4 bytes in .bss: live ScePadData.buttons */

#endif /* OFFSETS_H */
