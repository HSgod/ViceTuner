/* vt_timecycle.c -- Verified 5-byte Timecycle hook, presets & live override builder. */
#include "vt_timecycle.h"
#include "build_profile.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* Compile-time ABI checks so vt_shm always matches the x86-64 code cave. */
_Static_assert(sizeof(struct vt_shm_entry) == 8, "vt_shm_entry must be 8 bytes");
_Static_assert(__builtin_offsetof(struct vt_shm, frame_count) == 0x00, "frame_count offset");
_Static_assert(__builtin_offsetof(struct vt_shm, enabled)     == 0x08, "enabled offset");
_Static_assert(__builtin_offsetof(struct vt_shm, count)       == 0x0c, "count offset");
_Static_assert(__builtin_offsetof(struct vt_shm, entries)     == 0x10, "entries offset");

/* Original 7-byte mov rax, qword ptr [rip + 0x3f36039] (# 0xa3e9fa8) at 0x64b3f68 */
const uint8_t VT_TC_HOOK_ORIG[7] = {
    0x48, 0x8b, 0x05, 0x39, 0x60, 0xf3, 0x03
};

/* Patched 7-byte call 0x8f6b400; nop; nop at 0x64b3f68 (PostFX cbuffer builder entry) */
const uint8_t VT_TC_HOOK_PATCH[7] = {
    0xe8, 0x93, 0x74, 0xab, 0x02, 0x90, 0x90
};

/* Verified 160-byte dual-buffer x86-64 handler placed at 0x8f6b400 (clear of VI-Patch & CheatRunner):
 *   1. Saves rcx, rdx, r8, r10, r11, xmm0
 *   2. Increments uint64_t frame_count at 0xdc86000 (live FPS telemetry)
 *   3. If enabled && count > 0, applies up to 64 SET/MUL/ADD float overrides
 *      to BOTH 0xd799580 (PostFX/Update) AND 0xd79ac40 (Render, +0x16c0)
 *      immediately before 0x64b50b6..0x64b56f8 load them into GPU cbuffers
 *   4. Restores registers, replays mov rax, [0xa3e9fa8], and returns cleanly */
const uint8_t VT_TC_CAVE_BYTES[160] = {
    0x51, 0x52, 0x41, 0x50, 0x41, 0x52, 0x41, 0x53, 0x4c, 0x8d, 0x15, 0xf1,
    0xab, 0xd1, 0x04, 0x49, 0xff, 0x02, 0x41, 0x83, 0x7a, 0x08, 0x00, 0x74,
    0x77, 0x41, 0x8b, 0x4a, 0x0c, 0x85, 0xc9, 0x74, 0x6f, 0x83, 0xf9, 0x40,
    0x76, 0x05, 0xb9, 0x40, 0x00, 0x00, 0x00, 0x4c, 0x8d, 0x1d, 0x4e, 0xe1,
    0x82, 0x04, 0x4d, 0x8d, 0x42, 0x10, 0x48, 0x83, 0xec, 0x10, 0xf3, 0x0f,
    0x11, 0x04, 0x24, 0x41, 0x0f, 0xb7, 0x00, 0x3d, 0x7f, 0x05, 0x00, 0x00,
    0x73, 0x35, 0x41, 0x0f, 0xb7, 0x50, 0x02, 0xf3, 0x41, 0x0f, 0x10, 0x40,
    0x04, 0x83, 0xfa, 0x01, 0x74, 0x07, 0x83, 0xfa, 0x02, 0x74, 0x0a, 0xeb,
    0x0e, 0xf3, 0x41, 0x0f, 0x59, 0x04, 0x83, 0xeb, 0x06, 0xf3, 0x41, 0x0f,
    0x58, 0x04, 0x83, 0xf3, 0x41, 0x0f, 0x11, 0x04, 0x83, 0xf3, 0x41, 0x0f,
    0x11, 0x84, 0x83, 0xc0, 0x16, 0x00, 0x00, 0x49, 0x83, 0xc0, 0x08, 0xff,
    0xc9, 0x75, 0xb8, 0xf3, 0x0f, 0x10, 0x04, 0x24, 0x48, 0x83, 0xc4, 0x10,
    0x41, 0x5b, 0x41, 0x5a, 0x41, 0x58, 0x5a, 0x59, 0x48, 0x8b, 0x05, 0x09,
    0xeb, 0x47, 0x01, 0xc3
};

static void tc_put32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void vt_tc_build_hook(uint32_t hook_rva, uint32_t cave_rva,
                      uint32_t shm_rva, uint32_t update_rva, uint32_t render_rva,
                      uint32_t var_count, uint32_t canary_rva,
                      uint8_t out_orig[7], uint8_t out_patch[7], uint8_t out_cave[160]) {
    if (out_orig) {
        out_orig[0] = 0x48;
        out_orig[1] = 0x8b;
        out_orig[2] = 0x05;
        tc_put32le(out_orig + 3, (uint32_t)((int32_t)canary_rva - (int32_t)(hook_rva + 7u)));
    }
    if (out_patch) {
        out_patch[0] = 0xe8;
        tc_put32le(out_patch + 1, (uint32_t)((int32_t)cave_rva - (int32_t)(hook_rva + 5u)));
        out_patch[5] = 0x90;
        out_patch[6] = 0x90;
    }
    if (out_cave) {
        memcpy(out_cave, VT_TC_CAVE_BYTES, sizeof(VT_TC_CAVE_BYTES));
        tc_put32le(out_cave + 11,  (uint32_t)((int32_t)shm_rva    - (int32_t)(cave_rva + 15u)));
        tc_put32le(out_cave + 46,  (uint32_t)((int32_t)update_rva - (int32_t)(cave_rva + 50u)));
        tc_put32le(out_cave + 68,  var_count ? var_count : VT_TC_VAR_COUNT);
        tc_put32le(out_cave + 123, render_rva - update_rva);
        tc_put32le(out_cave + 155, (uint32_t)((int32_t)canary_rva - (int32_t)(cave_rva + 159u)));
    }
}

uint16_t vt_tc_map_idx(uint16_t idx, uint8_t idx_mode) {
    /* 01.003.001 JOAAT table (0x09da7924, 1411 vars): +4 for [100..599], +5 for [600..]. */
    if (idx_mode == 1u) {
        if (idx >= 600u) return (uint16_t)(idx + 5u);
        if (idx >= 100u) return (uint16_t)(idx + 4u);
    }
    return idx;
}

static const char *const PRESET_NAMES[VT_PRESET_COUNT] = {
    "Stock",
    "Vice City Neon",
    "Crisp & Clear",
    "Filmic Cinema",
    "Clear Night",
    "Miami Sunset",
    "OLED True Black",
    "Natural Daylight",
    "Gritty Liberty",
    "Neo-Noir B&W",
    "Cyberpunk 2084",
    "80s VHS Retro",
    "Tropical HDR",
    "Teal & Orange",
    "Vintage Sepia",
    "Emerald Cinema"
};

const char *vt_preset_name(uint32_t preset_id) {
    if (preset_id >= VT_PRESET_COUNT) return PRESET_NAMES[0];
    return PRESET_NAMES[preset_id];
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void vt_sliders_defaults(struct vt_sliders *sl) {
    memset(sl, 0, sizeof(*sl));
    sl->saturation    = 1.00f;
    sl->contrast      = 1.00f;
    sl->exposure      = 0.00f;
    sl->bloom         = 1.00f;
    sl->neon_boost    = 1.00f;
    sl->black_level   = 1.00f;
    sl->hdr_white     = 1.00f;
    sl->color_temp    = 0.00f;
    sl->shadow_dist   = 1.00f;
    sl->lod_mult      = 1.00f;
    sl->far_clip_mult = 1.00f;
    sl->no_vignette   = 0u;
    sl->no_grain      = 0u;
    sl->no_ca         = 0u;
    sl->no_lens_dist  = 0u;
}

void vt_sliders_from_preset(struct vt_sliders *sl, uint32_t preset_id) {
    vt_sliders_defaults(sl);
    switch (preset_id) {
    case VT_PRESET_VICE_NEON:
        sl->saturation  = 1.60f;
        sl->exposure    = 0.20f;
        sl->bloom       = 2.10f;
        sl->neon_boost  = 2.60f;
        sl->no_vignette = 1u;
        sl->no_grain    = 1u;
        break;
    case VT_PRESET_CRISP:
        sl->saturation    = 1.08f;
        sl->exposure      = 0.10f;
        sl->bloom         = 0.25f;
        sl->hdr_white     = 1.15f;
        sl->far_clip_mult = 1.30f;
        sl->no_vignette   = 1u;
        sl->no_grain      = 1u;
        sl->no_ca         = 1u;
        break;
    case VT_PRESET_FILMIC:
        sl->saturation  = 0.88f;
        sl->exposure    = -0.15f;
        sl->bloom       = 1.25f;
        sl->black_level = 0.76f;
        sl->hdr_white   = 1.40f;
        sl->no_grain    = 1u;
        break;
    case VT_PRESET_CLEAR_NIGHT:
        sl->saturation  = 1.25f;
        sl->exposure    = 0.55f;
        sl->bloom       = 1.50f;
        sl->neon_boost  = 2.80f;
        sl->no_vignette = 1u;
        sl->no_grain    = 1u;
        break;
    case VT_PRESET_MIAMI_SUN:
        sl->saturation  = 1.40f;
        sl->exposure    = 0.15f;
        sl->bloom       = 1.75f;
        sl->neon_boost  = 1.50f;
        sl->hdr_white   = 1.25f;
        sl->no_grain    = 1u;
        break;
    case VT_PRESET_OLED_BLACK:
        sl->saturation  = 1.22f;
        sl->exposure    = -0.05f;
        sl->bloom       = 1.05f;
        sl->black_level = 0.60f;
        sl->hdr_white   = 1.55f;
        sl->no_vignette = 1u;
        sl->no_grain    = 1u;
        sl->no_ca       = 1u;
        break;
    case VT_PRESET_NATURAL:
        sl->saturation    = 0.95f;
        sl->exposure      = -0.05f;
        sl->bloom         = 0.70f;
        sl->far_clip_mult = 1.20f;
        sl->no_vignette   = 1u;
        sl->no_grain      = 1u;
        sl->no_ca         = 1u;
        break;
    case VT_PRESET_GRITTY:
        sl->saturation  = 0.45f;
        sl->exposure    = -0.30f;
        sl->bloom       = 0.80f;
        sl->black_level = 0.88f;
        sl->no_ca       = 1u;
        break;
    case VT_PRESET_NOIR_BW:
        sl->saturation  = 0.00f;
        sl->exposure    = -0.10f;
        sl->bloom       = 1.45f;
        sl->black_level = 0.68f;
        sl->hdr_white   = 1.50f;
        sl->no_ca       = 1u;
        break;
    case VT_PRESET_CYBERPUNK:
        sl->saturation  = 1.35f;
        sl->exposure    = 0.05f;
        sl->bloom       = 1.75f;
        sl->neon_boost  = 3.00f;
        sl->black_level = 0.72f;
        sl->hdr_white   = 1.30f;
        sl->no_vignette = 1u;
        sl->no_grain    = 1u;
        break;
    case VT_PRESET_VHS_80S:
        sl->saturation  = 1.15f;
        sl->exposure    = 0.10f;
        sl->bloom       = 1.85f;
        sl->black_level = 1.32f;
        sl->hdr_white   = 0.85f;
        break;
    case VT_PRESET_TROPICAL:
        sl->saturation    = 1.55f;
        sl->exposure      = 0.25f;
        sl->bloom         = 0.90f;
        sl->hdr_white     = 1.60f;
        sl->far_clip_mult = 1.35f;
        sl->no_vignette   = 1u;
        sl->no_grain      = 1u;
        sl->no_ca         = 1u;
        break;
    case VT_PRESET_TEAL_ORANGE:
        sl->saturation  = 1.25f;
        sl->exposure    = -0.05f;
        sl->bloom       = 1.20f;
        sl->black_level = 0.80f;
        sl->hdr_white   = 1.30f;
        sl->no_grain    = 1u;
        sl->no_ca       = 1u;
        break;
    case VT_PRESET_SEPIA:
        sl->saturation  = 0.20f;
        sl->exposure    = 0.05f;
        sl->bloom       = 1.20f;
        sl->black_level = 1.15f;
        sl->no_ca       = 1u;
        break;
    case VT_PRESET_MATRIX:
        sl->saturation  = 0.65f;
        sl->exposure    = -0.10f;
        sl->bloom       = 1.25f;
        sl->black_level = 0.78f;
        sl->no_vignette = 1u;
        sl->no_ca       = 1u;
        break;
    case VT_PRESET_STOCK:
    default:
        break;
    }
}

void vt_sliders_clamp(struct vt_sliders *sl) {
    sl->saturation    = clampf(sl->saturation,    0.00f, 1.80f);
    sl->contrast      = clampf(sl->contrast,      0.50f, 1.80f);
    sl->exposure      = clampf(sl->exposure,     -1.50f, 1.50f);
    sl->bloom         = clampf(sl->bloom,         0.00f, 2.50f);
    sl->neon_boost    = clampf(sl->neon_boost,    0.50f, 3.00f);
    sl->black_level   = clampf(sl->black_level,   0.50f, 1.50f);
    sl->hdr_white     = clampf(sl->hdr_white,     0.50f, 2.00f);
    sl->color_temp    = clampf(sl->color_temp,   -1.00f, 1.00f);
    sl->shadow_dist   = clampf(sl->shadow_dist,   0.40f, 1.50f);
    sl->lod_mult      = clampf(sl->lod_mult,      0.40f, 1.50f);
    sl->far_clip_mult = clampf(sl->far_clip_mult, 0.50f, 1.50f);
    sl->no_vignette   = sl->no_vignette ? 1u : 0u;
    sl->no_grain      = sl->no_grain ? 1u : 0u;
    sl->no_ca         = sl->no_ca ? 1u : 0u;
    sl->no_lens_dist  = sl->no_lens_dist ? 1u : 0u;
}

int vt_sliders_to_json(const struct vt_sliders *sl, char *buf, size_t cap) {
    return snprintf(buf, cap,
        "{\"saturation\":%.2f,\"contrast\":%.2f,\"exposure\":%.2f,\"bloom\":%.2f,\"neon_boost\":%.2f,"
        "\"black_level\":%.2f,\"hdr_white\":%.2f,\"color_temp\":%.2f,\"shadow_dist\":%.2f,"
        "\"lod_mult\":%.2f,\"far_clip_mult\":%.2f,"
        "\"no_vignette\":%u,\"no_grain\":%u,\"no_ca\":%u,\"no_lens_dist\":%u}",
        (double)sl->saturation, (double)sl->contrast, (double)sl->exposure, (double)sl->bloom,
        (double)sl->neon_boost, (double)sl->black_level, (double)sl->hdr_white,
        (double)sl->color_temp, (double)sl->shadow_dist,
        (double)sl->lod_mult, (double)sl->far_clip_mult,
        sl->no_vignette, sl->no_grain, sl->no_ca, sl->no_lens_dist);
}

static void shm_push(struct vt_shm *shm, uint16_t idx, uint16_t mode, float val) {
    if (shm->count >= VT_TC_MAX_ENTRIES) return;
    shm->entries[shm->count].idx  = vt_tc_map_idx(idx, vt_profile_get()->vt_tc_idx_mode);
    shm->entries[shm->count].mode = mode;
    shm->entries[shm->count].val  = val;
    shm->count++;
}

void vt_build_shm(struct vt_shm *shm, uint32_t preset_id,
                  const struct vt_sliders *sl, float auto_lod_mult) {
    /* Preserve frame_count when rebuilding in-place */
    uint64_t fc = shm->frame_count;
    memset(shm, 0, sizeof(*shm));
    shm->frame_count = fc;

    /* Preset-specific artistic color grading extras (CORRECT_COL RGB mul + SHIFT_COL + Filmic) */
    if (preset_id == VT_PRESET_VICE_NEON) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 1.18f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 0.90f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 1.22f);
        shm_push(shm, TC_POSTFX_SHIFT_COL_R,   VT_MODE_ADD, 0.03f);
        shm_push(shm, TC_POSTFX_SHIFT_COL_B,   VT_MODE_ADD, 0.05f);
    } else if (preset_id == VT_PRESET_FILMIC) {
        shm_push(shm, TC_FILMIC_A, VT_MODE_SET, 0.32f);
        shm_push(shm, TC_FILMIC_B, VT_MODE_SET, 0.35f);
        shm_push(shm, TC_FILMIC_W, VT_MODE_SET, 5.00f);
    } else if (preset_id == VT_PRESET_CLEAR_NIGHT) {
        shm_push(shm, TC_SKY_STARS_ITEN,       VT_MODE_MUL, 3.00f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 0.94f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 0.98f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 1.10f);
    } else if (preset_id == VT_PRESET_MIAMI_SUN) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 1.24f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 1.04f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 0.78f);
        shm_push(shm, TC_POSTFX_SHIFT_COL_R,   VT_MODE_ADD, 0.05f);
    } else if (preset_id == VT_PRESET_NATURAL) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 0.96f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 1.00f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 1.05f);
    } else if (preset_id == VT_PRESET_GRITTY) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 0.90f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 0.95f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 1.04f);
        shm_push(shm, TC_FILMIC_A, VT_MODE_SET, 0.28f);
        shm_push(shm, TC_FILMIC_W, VT_MODE_SET, 3.80f);
    } else if (preset_id == VT_PRESET_CYBERPUNK) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 0.80f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 1.06f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 1.26f);
        shm_push(shm, TC_POSTFX_SHIFT_COL_B,   VT_MODE_ADD, 0.05f);
    } else if (preset_id == VT_PRESET_VHS_80S) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 1.12f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 0.94f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 1.08f);
    } else if (preset_id == VT_PRESET_TROPICAL) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 1.04f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 1.08f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 1.12f);
    } else if (preset_id == VT_PRESET_TEAL_ORANGE) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 1.15f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 0.96f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 0.88f);
        shm_push(shm, TC_POSTFX_SHIFT_COL_R,   VT_MODE_ADD, -0.02f);
        shm_push(shm, TC_POSTFX_SHIFT_COL_B,   VT_MODE_ADD,  0.05f);
        shm_push(shm, TC_FILMIC_A, VT_MODE_SET, 0.30f);
        shm_push(shm, TC_FILMIC_W, VT_MODE_SET, 4.80f);
    } else if (preset_id == VT_PRESET_SEPIA) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 1.25f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 1.06f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 0.72f);
    } else if (preset_id == VT_PRESET_MATRIX) {
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 0.78f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_G, VT_MODE_MUL, 1.20f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 0.86f);
        shm_push(shm, TC_FILMIC_A, VT_MODE_SET, 0.28f);
    }

    /* Live user sliders (only push non-neutral entries to stay ultra-lightweight) */
    if (fabsf(sl->saturation - 1.0f) > 0.01f) {
        /* In RAGE, postfx_desaturation ~0.7..1.0: higher value = more saturated */
        shm_push(shm, TC_POSTFX_DESATURATION, VT_MODE_MUL, sl->saturation);
    }
    if (fabsf(sl->contrast - 1.0f) > 0.01f) {
        /* Scale filmic shoulder/linear slope (higher = punchier contrast) */
        shm_push(shm, TC_FILMIC_A, VT_MODE_MUL, sl->contrast);
        shm_push(shm, TC_FILMIC_B, VT_MODE_MUL, sl->contrast);
    }
    if (fabsf(sl->exposure) > 0.01f) {
        shm_push(shm, TC_POSTFX_EXPOSURE,     VT_MODE_ADD, sl->exposure);
        shm_push(shm, TC_POSTFX_EXPOSURE_MIN, VT_MODE_ADD, sl->exposure);
        shm_push(shm, TC_POSTFX_EXPOSURE_MAX, VT_MODE_ADD, sl->exposure);
    }
    if (fabsf(sl->bloom - 1.0f) > 0.01f) {
        shm_push(shm, TC_POSTFX_BLOOM, VT_MODE_MUL, sl->bloom);
    }
    if (fabsf(sl->neon_boost - 1.0f) > 0.01f) {
        shm_push(shm, TC_REFLECTION_TWEAK_EMISSIVE, VT_MODE_MUL, sl->neon_boost);
    }
    if (fabsf(sl->black_level - 1.0f) > 0.01f) {
        /* Shift PostFX RGB black floor directly (<1.0 = deeper OLED ink black, >1.0 = lifted shadows) */
        float bl_off = (sl->black_level - 1.0f) * 0.18f;
        shm_push(shm, TC_POSTFX_SHIFT_COL_R, VT_MODE_ADD, bl_off);
        shm_push(shm, TC_POSTFX_SHIFT_COL_G, VT_MODE_ADD, bl_off);
        shm_push(shm, TC_POSTFX_SHIFT_COL_B, VT_MODE_ADD, bl_off);
    }
    if (fabsf(sl->hdr_white - 1.0f) > 0.01f) {
        shm_push(shm, TC_FILMIC_W, VT_MODE_MUL, sl->hdr_white);
    }
    if (fabsf(sl->color_temp) > 0.01f) {
        /* Warm (+1.0): boost R (+20%), trim B (-20%); Cool (-1.0): trim R, boost B */
        shm_push(shm, TC_POSTFX_CORRECT_COL_R, VT_MODE_MUL, 1.0f + sl->color_temp * 0.20f);
        shm_push(shm, TC_POSTFX_CORRECT_COL_B, VT_MODE_MUL, 1.0f - sl->color_temp * 0.20f);
    }
    if (fabsf(sl->shadow_dist - 1.0f) > 0.01f) {
        shm_push(shm, TC_DIR_SHADOW_DIST_MULT, VT_MODE_MUL, sl->shadow_dist);
    }

    float eff_lod = clampf(sl->lod_mult * auto_lod_mult, 0.35f, 1.50f);
    if (fabsf(eff_lod - 1.0f) > 0.01f) {
        shm_push(shm, TC_LOD_MULT,          VT_MODE_MUL, eff_lod);
        shm_push(shm, TC_LOD_MULT_HD,       VT_MODE_MUL, eff_lod);
        shm_push(shm, TC_LOD_MULT_ORPHANHD, VT_MODE_MUL, eff_lod);
        shm_push(shm, TC_LOD_MULT_LOD,      VT_MODE_MUL, eff_lod);
        shm_push(shm, TC_LOD_MULT_SLOD1,    VT_MODE_MUL, eff_lod);
        shm_push(shm, TC_LOD_MULT_SLOD2,    VT_MODE_MUL, eff_lod);
        shm_push(shm, TC_LOD_MULT_SLOD3,    VT_MODE_MUL, eff_lod);
        shm_push(shm, TC_LOD_MULT_SLOD4,    VT_MODE_MUL, eff_lod);
    }

    if (fabsf(sl->far_clip_mult - 1.0f) > 0.01f) {
        shm_push(shm, TC_FAR_CLIP, VT_MODE_MUL, sl->far_clip_mult);
    }
    if (sl->no_vignette) {
        shm_push(shm, TC_POSTFX_VIGNETTE, VT_MODE_SET, 0.0f);
    }
    if (sl->no_grain) {
        shm_push(shm, TC_POSTFX_NOISE, VT_MODE_SET, 0.0f);
    }
    if (sl->no_ca) {
        shm_push(shm, TC_CHROM_ABERRATION,  VT_MODE_SET, 0.0f);
        shm_push(shm, TC_CHROM_ABERRATION2, VT_MODE_SET, 0.0f);
    }
    if (sl->no_lens_dist) {
        shm_push(shm, TC_LENS_DIST_COEFF, VT_MODE_SET, 0.0f);
    }

    shm->enabled = (shm->count > 0u) ? 1u : 0u;
}
