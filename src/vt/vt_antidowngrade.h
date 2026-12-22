/* vt_antidowngrade.h -- Reversible Anti-Downgrade patches:
 *   - Sky & Side Darkening Fix (5 sites, POSTFX_DynamicGradient removal)
 *   - LOD Lock 1.0 (13 sites, prevents silent background terrain/grass/env LOD cuts)
 *   - Action-Mode Quality Lock (23 sites, blocks OPTI_action_performance_mode cuts)
 */
#ifndef VT_ANTIDOWNGRADE_H
#define VT_ANTIDOWNGRADE_H

#include <stddef.h>
#include <stdint.h>

struct vt_patch_site {
    uint32_t rva;
    uint8_t  len;
    uint8_t  orig[10];
    uint8_t  patched[10];
};

#define VT_SKY_FIX_COUNT      5u
#define VT_LOD_LOCK_COUNT     13u
#define VT_QUALITY_LOCK_COUNT 23u

extern const struct vt_patch_site VT_SKY_FIX_SITES[VT_SKY_FIX_COUNT];
extern const struct vt_patch_site VT_SKY_FIX_SITES_003[VT_SKY_FIX_COUNT];
extern const struct vt_patch_site VT_LOD_LOCK_SITES[VT_LOD_LOCK_COUNT];
extern const struct vt_patch_site VT_LOD_LOCK_SITES_003[VT_LOD_LOCK_COUNT];
extern const struct vt_patch_site VT_QUALITY_LOCK_SITES[VT_QUALITY_LOCK_COUNT];
extern const struct vt_patch_site VT_QUALITY_LOCK_SITES_003[VT_QUALITY_LOCK_COUNT];

#endif /* VT_ANTIDOWNGRADE_H */
