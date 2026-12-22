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

static void cam_put32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void vt_camera_build_hooks(uint32_t fov_rva, uint32_t fov_cave_rva,
                           uint32_t asp_rva, uint32_t asp_cave_rva,
                           uint32_t cam_shm_rva, int32_t asp_stack_disp,
                           uint8_t fov_reg_modrm,
                           uint8_t out_fov_orig[8], uint8_t out_fov_patch[8],
                           uint8_t out_fov_cave[45],
                           uint8_t out_asp_orig[8], uint8_t out_asp_patch[8],
                           uint8_t out_asp_cave[28]) {
    if (out_fov_orig)
        memcpy(out_fov_orig, VT_CAM_FOV_ORIG, 8);
    if (out_fov_patch) {
        out_fov_patch[0] = 0xe8;
        cam_put32le(out_fov_patch + 1, (uint32_t)((int32_t)fov_cave_rva - (int32_t)(fov_rva + 5u)));
        out_fov_patch[5] = 0x90;
        out_fov_patch[6] = 0x90;
        out_fov_patch[7] = 0x90;
    }
    if (out_fov_cave) {
        memcpy(out_fov_cave, VT_CAM_FOV_CAVE, sizeof(VT_CAM_FOV_CAVE));
        cam_put32le(out_fov_cave + 11, (uint32_t)((int32_t)cam_shm_rva - (int32_t)(fov_cave_rva + 16u)));
        cam_put32le(out_fov_cave + 22, (uint32_t)((int32_t)cam_shm_rva - (int32_t)(fov_cave_rva + 26u)));
        out_fov_cave[38] = fov_reg_modrm;
    }
    if (out_asp_orig) {
        memcpy(out_asp_orig, VT_CAM_ASP_ORIG, 8);
        cam_put32le(out_asp_orig + 4, (uint32_t)asp_stack_disp);
    }
    if (out_asp_patch) {
        out_asp_patch[0] = 0xe8;
        cam_put32le(out_asp_patch + 1, (uint32_t)((int32_t)asp_cave_rva - (int32_t)(asp_rva + 5u)));
        out_asp_patch[5] = 0x90;
        out_asp_patch[6] = 0x90;
        out_asp_patch[7] = 0x90;
    }
    if (out_asp_cave) {
        uint32_t asp_shm_rva = cam_shm_rva + 4u;
        memcpy(out_asp_cave, VT_CAM_ASP_CAVE, sizeof(VT_CAM_ASP_CAVE));
        cam_put32le(out_asp_cave + 3,  (uint32_t)((int32_t)asp_shm_rva - (int32_t)(asp_cave_rva + 8u)));
        cam_put32le(out_asp_cave + 14, (uint32_t)((int32_t)asp_shm_rva - (int32_t)(asp_cave_rva + 18u)));
        cam_put32le(out_asp_cave + 23, (uint32_t)asp_stack_disp);
    }
}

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
