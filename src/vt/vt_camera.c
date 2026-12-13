/* vt_camera.c -- Verified 8-byte Live FOV & 21:9/32:9 Ultrawide Aspect Ratio. */
#include "vt_camera.h"

#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(struct vt_camera_shm) == 8, "vt_camera_shm must be 8 bytes");
_Static_assert(__builtin_offsetof(struct vt_camera_shm, fov_scale)    == 0, "fov offset");
_Static_assert(__builtin_offsetof(struct vt_camera_shm, aspect_scale) == 4, "aspect offset");

/* 0xa7a35b: vmovss xmm0, dword ptr [rbp - 0xe30] (main camera FOV degrees) */
const uint8_t VT_CAM_FOV_ORIG[8] = {
    0xc5, 0xfa, 0x10, 0x85, 0xd0, 0xf1, 0xff, 0xff
};

/* 0xa7a35b: call 0x8f6b4b0; nop; nop; nop */
const uint8_t VT_CAM_FOV_PATCH[8] = {
    0xe8, 0x50, 0x11, 0x4f, 0x08, 0x90, 0x90, 0x90
};

/* 0x8f6b4b0 (45B, zero-safe & preserves EFLAGS for mirror/reflection passes,
 * updates stack camFrame [rbp-0xe30] & syncs [r14+0x6e8]):
 *   vmovss xmm0, dword ptr [rbp - 0xe30]
 *   pushfq
 *   cmp    dword ptr [rip + 0x4d1ae40], 0           # 0xdc86300 == 0?
 *   je     +25                                      # skip multiply & sync
 *   vmulss xmm0, xmm0, dword ptr [rip + 0x4d1ae36]  # 0xdc86300 (fov_scale)
 *   vmovss dword ptr [rbp - 0xe30], xmm0            # write scaled FOV back to camFrame
 *   vmovss dword ptr [r14 + 0x6e8], xmm0            # keep secondary/TAA FOV in lockstep
 *   popfq
 *   ret */
const uint8_t VT_CAM_FOV_CAVE[45] = {
    0xc5, 0xfa, 0x10, 0x85, 0xd0, 0xf1, 0xff, 0xff,
    0x9c,
    0x83, 0x3d, 0x40, 0xae, 0xd1, 0x04, 0x00,
    0x74, 0x19,
    0xc5, 0xfa, 0x59, 0x05, 0x36, 0xae, 0xd1, 0x04,
    0xc5, 0xfa, 0x11, 0x85, 0xd0, 0xf1, 0xff, 0xff,
    0xc4, 0xc1, 0x7a, 0x11, 0x86, 0xe8, 0x06, 0x00, 0x00,
    0x9d,
    0xc3
};

/* 0xa7a32c: vmovss dword ptr [rbp - 0xee0], xmm1 (main camera aspect ratio) */
const uint8_t VT_CAM_ASP_ORIG[8] = {
    0xc5, 0xfa, 0x11, 0x8d, 0x20, 0xf1, 0xff, 0xff
};

/* 0xa7a32c: call 0x8f6b4e0; nop; nop; nop */
const uint8_t VT_CAM_ASP_PATCH[8] = {
    0xe8, 0xaf, 0x11, 0x4f, 0x08, 0x90, 0x90, 0x90
};

/* 0x8f6b4e0 (28B, zero-safe & preserves EFLAGS from 0xa7a314 vucomiss):
 *   pushfq
 *   cmp    dword ptr [rip + 0x4d1ae1c], 0           # 0xdc86304 == 0?
 *   je     +8                                       # skip multiply
 *   vmulss xmm1, xmm1, dword ptr [rip + 0x4d1ae12]  # 0xdc86304 (aspect_scale)
 *   popfq
 *   vmovss dword ptr [rbp - 0xee0], xmm1
 *   ret */
const uint8_t VT_CAM_ASP_CAVE[28] = {
    0x9c,
    0x83, 0x3d, 0x1c, 0xae, 0xd1, 0x04, 0x00,
    0x74, 0x08,
    0xc5, 0xf2, 0x59, 0x0d, 0x12, 0xae, 0xd1, 0x04,
    0x9d,
    0xc5, 0xfa, 0x11, 0x8d, 0x20, 0xf1, 0xff, 0xff,
    0xc3
};

void vt_camera_defaults(struct vt_camera_cfg *cam) {
    memset(cam, 0, sizeof(*cam));
    cam->fov_scale   = 1.00f;
    cam->aspect_mode = VT_ASPECT_16_9;
}

void vt_camera_clamp(struct vt_camera_cfg *cam) {
    if (cam->fov_scale < 0.70f) cam->fov_scale = 0.70f;
    if (cam->fov_scale > 1.40f) cam->fov_scale = 1.40f;
    if (cam->aspect_mode >= VT_ASPECT_COUNT) cam->aspect_mode = VT_ASPECT_16_9;
}

float vt_camera_aspect_value(uint32_t aspect_mode) {
    switch (aspect_mode) {
    case VT_ASPECT_21_9: return 1.3333334f; /* 21:9 / 16:9 = 4/3 */
    case VT_ASPECT_32_9: return 2.0000000f; /* 32:9 / 16:9 = 2.0 */
    case VT_ASPECT_16_9:
    default:             return 0.0000000f; /* 0.0f = exact stock bypass */
    }
}

void vt_camera_build_shm(struct vt_camera_shm *shm, const struct vt_camera_cfg *cam) {
    /* 0.0f tells the caves to bypass completely (100% stock & immune to .bss zeroing) */
    float d = cam->fov_scale - 1.00f;
    shm->fov_scale    = (d < -0.005f || d > 0.005f) ? cam->fov_scale : 0.0f;
    shm->aspect_scale = vt_camera_aspect_value(cam->aspect_mode);
}

int vt_camera_to_json(const struct vt_camera_cfg *cam, char *buf, size_t cap) {
    return snprintf(buf, cap, "{\"fov_scale\":%.2f,\"aspect_mode\":%u}",
                    (double)cam->fov_scale, cam->aspect_mode);
}
