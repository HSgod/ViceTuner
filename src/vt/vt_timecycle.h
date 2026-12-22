/* vt_timecycle.h -- GTA VI live Timecycle / PS5 ReShade & FPS counter hook. */
#ifndef VT_TIMECYCLE_H
#define VT_TIMECYCLE_H

#include <stddef.h>
#include <stdint.h>
#include "offsets.h"

/* Verified eboot.bin RVAs live in offsets.h */
#define VT_TC_VAR_COUNT     1407u
#define VT_TC_MAX_ENTRIES   64u

/* Verified Timecycle variable indices (from 0x9e48870 JOAAT table) */
enum vt_tc_idx {
    TC_LIGHT_DIR_COL_R          = 0,
    TC_LIGHT_DIR_COL_G          = 1,
    TC_LIGHT_DIR_COL_B          = 2,
    TC_LIGHT_DIR_MULT           = 3,
    TC_DIR_SHADOW_DIST_MULT     = 177,
    TC_LIGHT_INTENSITY_MULT     = 240,
    TC_SKY_STARS_ITEN           = 472,
    TC_POSTFX_BLOOM             = 648,
    TC_POSTFX_DESATURATION      = 654,
    TC_POSTFX_NOISE             = 655,
    TC_POSTFX_CORRECT_COL_R     = 679,
    TC_POSTFX_CORRECT_COL_G     = 680,
    TC_POSTFX_CORRECT_COL_B     = 681,
    TC_POSTFX_SHIFT_COL_R       = 683,
    TC_POSTFX_SHIFT_COL_G       = 684,
    TC_POSTFX_SHIFT_COL_B       = 685,
    TC_POSTFX_VIGNETTE          = 741,
    TC_POSTFX_EXPOSURE          = 794,
    TC_POSTFX_EXPOSURE_MIN      = 796,
    TC_POSTFX_EXPOSURE_MAX      = 797,
    TC_LENS_DIST_COEFF          = 820,
    TC_CHROM_ABERRATION         = 822,
    TC_CHROM_ABERRATION2        = 823,
    TC_FILMIC_OVERRIDE_DARK     = 836,
    TC_FILMIC_EXPOSURE_DARK     = 837,
    TC_FILMIC_A                 = 838,
    TC_FILMIC_B                 = 839,
    TC_FILMIC_W                 = 844,
    TC_REFLECTION_TWEAK_EMISSIVE = 1313,
    TC_FAR_CLIP                 = 1329,
    TC_LOD_MULT                 = 1331,
    TC_LOD_MULT_HD              = 1332,
    TC_LOD_MULT_ORPHANHD        = 1333,
    TC_LOD_MULT_LOD             = 1334,
    TC_LOD_MULT_SLOD1           = 1335,
    TC_LOD_MULT_SLOD2           = 1336,
    TC_LOD_MULT_SLOD3           = 1337,
    TC_LOD_MULT_SLOD4           = 1338
};

enum vt_tc_mode {
    VT_MODE_SET = 0,
    VT_MODE_MUL = 1,
    VT_MODE_ADD = 2
};

enum vt_preset_id {
    VT_PRESET_STOCK       = 0,
    VT_PRESET_VICE_NEON   = 1,
    VT_PRESET_CRISP       = 2,
    VT_PRESET_FILMIC      = 3,
    VT_PRESET_CLEAR_NIGHT = 4,
    VT_PRESET_MIAMI_SUN   = 5,
    VT_PRESET_OLED_BLACK  = 6,
    VT_PRESET_NATURAL     = 7,
    VT_PRESET_GRITTY      = 8,
    VT_PRESET_NOIR_BW     = 9,
    VT_PRESET_CYBERPUNK   = 10,
    VT_PRESET_VHS_80S     = 11,
    VT_PRESET_TROPICAL    = 12,
    VT_PRESET_TEAL_ORANGE = 13,
    VT_PRESET_SEPIA       = 14,
    VT_PRESET_MATRIX      = 15,
    VT_PRESET_COUNT       = 16
};

/* Layout MUST match the x86-64 code cave at VT_TC_CAVE_RVA byte-for-byte! */
struct vt_shm_entry {
    uint16_t idx;
    uint16_t mode;
    float    val;
};

struct vt_shm {
    uint64_t frame_count;                       /* +0x00 */
    uint32_t enabled;                           /* +0x08 */
    uint32_t count;                             /* +0x0c */
    struct vt_shm_entry entries[VT_TC_MAX_ENTRIES]; /* +0x10 */
};

/* User-facing live sliders (neutral values = no override on top of preset) */
struct vt_sliders {
    float saturation;     /* 0.00 .. 1.80 (1.00 = neutral, maps to desaturation mul) */
    float contrast;       /* 0.50 .. 1.80 (1.00 = neutral, filmic curve A/B MUL)     */
    float exposure;       /* -1.50 .. +1.50 (0.00 = neutral, ADD)                    */
    float bloom;          /* 0.00 .. 2.50 (1.00 = neutral, MUL)                      */
    float neon_boost;     /* 0.50 .. 3.00 (1.00 = neutral, reflection emissive MUL)  */
    float black_level;    /* 0.50 .. 1.50 (1.00 = neutral, OLED dark exposure MUL)   */
    float hdr_white;      /* 0.50 .. 2.00 (1.00 = neutral, filmic white point MUL)   */
    float color_temp;     /* -1.00 .. +1.00 (0.00 = neutral, Cool <-> Warm R/B MUL)  */
    float shadow_dist;    /* 0.40 .. 1.50 (1.00 = neutral, dir shadow dist MUL)      */
    float lod_mult;       /* 0.40 .. 1.50 (1.00 = neutral, LOD multipliers MUL)      */
    float far_clip_mult;  /* 0.50 .. 1.50 (1.00 = neutral, far_clip MUL)             */
    uint32_t no_vignette; /* 0/1 */
    uint32_t no_grain;    /* 0/1 */
    uint32_t no_ca;       /* 0/1 (chromatic aberration) */
    uint32_t no_lens_dist;/* 0/1 (lens distortion) */
};

extern const uint8_t VT_TC_HOOK_ORIG[7];
extern const uint8_t VT_TC_HOOK_PATCH[7];
extern const uint8_t VT_TC_CAVE_BYTES[160];

void vt_tc_build_hook(uint32_t hook_rva, uint32_t cave_rva,
                      uint32_t shm_rva, uint32_t update_rva, uint32_t render_rva,
                      uint32_t var_count, uint32_t canary_rva,
                      uint8_t out_orig[7], uint8_t out_patch[7], uint8_t out_cave[160]);

uint16_t vt_tc_map_idx(uint16_t idx, uint8_t idx_mode);

void vt_sliders_defaults(struct vt_sliders *sl);
void vt_sliders_from_preset(struct vt_sliders *sl, uint32_t preset_id);
void vt_sliders_clamp(struct vt_sliders *sl);
int  vt_sliders_to_json(const struct vt_sliders *sl, char *buf, size_t cap);

/* Builds the binary vt_shm override table from preset + live sliders + dynamic auto_lod. */
void vt_build_shm(struct vt_shm *shm, uint32_t preset_id,
                  const struct vt_sliders *sl, float auto_lod_mult);

const char *vt_preset_name(uint32_t preset_id);

#endif /* VT_TIMECYCLE_H */
