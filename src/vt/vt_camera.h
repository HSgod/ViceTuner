/* vt_camera.h -- Live Camera FOV multiplier & 21:9/32:9 Ultrawide Aspect Ratio. */
#ifndef VT_CAMERA_H
#define VT_CAMERA_H

#include <stddef.h>
#include <stdint.h>
#include "offsets.h"

/* Verified eboot.bin RVAs live in offsets.h */

enum vt_aspect_mode {
    VT_ASPECT_16_9 = 0,     /* Stock 16:9 (1.0000x)       */
    VT_ASPECT_21_9 = 1,     /* Ultrawide 21:9 (1.3333x)   */
    VT_ASPECT_32_9 = 2,     /* Super-Ultrawide (2.0000x)  */
    VT_ASPECT_COUNT = 3
};

struct vt_camera_shm {
    float fov_scale;        /* +0x00: 0.70 .. 1.40 (1.00 = stock) */
    float aspect_scale;     /* +0x04: 1.00 / 1.3333 / 2.00        */
};

struct vt_camera_cfg {
    float    fov_scale;     /* 0.70 .. 1.40 (1.00 = stock) */
    uint32_t aspect_mode;   /* enum vt_aspect_mode         */
};

extern const uint8_t VT_CAM_FOV_ORIG[8];
extern const uint8_t VT_CAM_FOV_PATCH[8];
extern const uint8_t VT_CAM_FOV_CAVE[45];
extern const uint8_t VT_CAM_ASP_ORIG[8];
extern const uint8_t VT_CAM_ASP_PATCH[8];
extern const uint8_t VT_CAM_ASP_CAVE[28];

void  vt_camera_defaults(struct vt_camera_cfg *cam);
void  vt_camera_clamp(struct vt_camera_cfg *cam);
float vt_camera_aspect_value(uint32_t aspect_mode);
void  vt_camera_build_shm(struct vt_camera_shm *shm, const struct vt_camera_cfg *cam);
int   vt_camera_to_json(const struct vt_camera_cfg *cam, char *buf, size_t cap);

#endif /* VT_CAMERA_H */
