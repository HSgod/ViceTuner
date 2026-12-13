/* fg_runtime.h -- shared ABI between gtavi-unlockfps.elf and the injected
 * position-independent Frame Generation C runtime (fg_runtime.c). */
#pragma once
#include <stdint.h>
#include "offsets.h"

/* Fixed entry-table offsets inside FG_RUNTIME_BLOB (8-byte aligned tail jumps): */
#define FG_ENTRY_REG_BUFS2       0x00u
#define FG_ENTRY_SUBMIT_FLIP     0x08u
#define FG_ENTRY_TAA2U_EXEC      0x10u
#define FG_ENTRY_PSSR_EXEC       0x18u
#define FG_ENTRY_SET_FLIP_RATE   0x20u
#define FG_ENTRY_GET_FLIP_STATUS 0x28u
#define FG_ENTRY_PAD_READ_STATE  0x30u
#define FG_ENTRY_PAD_READ        0x38u
#define FG_ENTRY_SUBMIT_DCB      0x40u
#define FG_ENTRY_DCB_SET_FLIP    0x48u

/* FG_RT_BASE_MAGIC is embedded as a 64-bit immediate (movabsq) in fg_runtime.c
 * and lfc_runtime.c and patched by the host to eboot.bin's 64-bit map base
 * (100% XOM-safe, allowing the blob to execute from any 64-bit PF_X cave such
 * as a game-private app0 PRX .text tail). All fixed eboot.bin RVAs live in
 * offsets.h. */
#define FG_RT_BASE_MAGIC       0x4756464742415345ULL /* 'GVFGBASE' */
#define FG_RT_BASE_MAGIC_ASM   "0x4756464742415345"

/* Layout of the 32 MB FrameGen buffer (c->fg_buf_va):
 *   +0x00000000..+0x01fdffff : 4K R10G10B10A2_UNORM generated frame (buf[2])
 *   +0x01fe0000..+0x01ffffff : 128 KB scratchpad (fence, T# descriptors, shader, CB ring) */
#define FG_SCRATCH_OFF         0x01fe0000ull
#define FG_BUF3_OFF            0x02000000ull   /* +32 MB: 4th swapchain buffer (buf[3]) */
#define FG_FENCE_OFF           0x0100ull   /* GPU release_mem fence dword */
#define FG_LAST_SKIPS_OFF      0x0104ull   /* 60 Hz VBlank phase-nudge counter */
#define FG_VEL_TD_OFF          0x0180ull   /* 32-byte RG16F velocity T# descriptor */
#define FG_DEP_TD_OFF          0x01a0ull   /* 32-byte R32F depth T# descriptor */
#define FG_SCHED_OFF           0x0200ull   /* fg_pace_ctl hardware flip-timing state */
#define FG_DESC0_OFF           0x0500ull   /* 256-byte descriptor table slot 0 */
#define FG_DESC1_OFF           0x0600ull   /* 256-byte descriptor table slot 1 */
#define FG_SHADER_OFF          0x0800ull   /* 256-byte aligned gfx1013 compute ISA (up to 6 KB) */
#define FG_CB0_OFF             0x2000ull   /* 4 KB PM4 command buffer slot 0 */
#define FG_CB1_OFF             0x3000ull   /* 4 KB PM4 command buffer slot 1 */

struct fg_rt_ctrl {
    uint32_t fg_paused;        /* +0x00: 0 = active, 1 = paused live (no restart) */
    uint32_t atw_disabled;     /* +0x04: 0 = ATW active (default), 1 = ATW off live */
    uint32_t fg_mode;          /* +0x08: 0 = Low-Latency (N+0.5), 1 = Smooth (N-1<->N) */
    uint32_t pp_flags;         /* +0x0c: [7:0]=sharp, [15:8]=depth_fx, [23:16]=dof_focus, [24]=reflex */
};
_Static_assert(sizeof(struct fg_rt_ctrl) == 16, "fg_rt_ctrl must be 16 bytes");

#define FG_CTX_MAGIC           0x47465647u /* 'GVFG' */
#define FG_BUF_IDX_A           14      /* high VideoOut slot for FG mid frame (t=0.5 / 0.333) */
#define FG_BUF_IDX_B           15      /* high VideoOut slot for FG 3x frame (t=0.667) */
#define FG_BUF_SET_IDX         3       /* dedicated VideoOut buffer set (clear of game's 0..1) */

#define FG_BUFFER_REGISTERED   0x08u
#define FG_BUFFER_REREGISTERED 0x20u
#define FG_BUFFER_SDR          0x40u /* 8-bit SDR swapchain (8_8_8_8_UNORM vs 10-bit HDR) */

/* Immutable function-pointer & config table placed in RELRO padding (0xa3eda40,
 * untouched by crt0 .bss zeroing). */
struct fg_rt_syms {
    uint32_t magic;            /* +0x00 */
    uint32_t flags;            /* +0x04: bit0=buf2, bit1=gpu_dma, bit2=pace, bit3=rdna2_cs */
    uint64_t base;             /* +0x08: eboot.bin map base */
    uint64_t fn_reg_bufs2;     /* +0x10: sceVideoOutRegisterBuffers2 */
    uint64_t fn_submit_flip;   /* +0x18: sceVideoOutSubmitFlip */
    uint64_t fn_taa2u_exec;    /* +0x20: TAA2U::Execute */
    uint64_t fn_pssr_exec;     /* +0x28: PSSR::Execute */
    uint64_t fn_alloc_dmem;    /* +0x30: sceKernelAllocateDirectMemory */
    uint64_t fn_map_dmem;      /* +0x38: sceKernelMapDirectMemory */
    uint64_t fn_dmem_size;     /* +0x40: sceKernelGetDirectMemorySize */
    uint64_t fn_proc_time_us;  /* +0x48: sceKernelGetProcessTime */
    uint64_t fn_get_flip_st;   /* +0x50: sceVideoOutGetFlipStatus */
    uint64_t fn_set_flip_rate; /* +0x58: sceVideoOutSetFlipRate */
    uint64_t fn_agc_compute;   /* +0x60: libSceAgcDriver async compute submit */
    uint64_t fn_pth_create;    /* +0x68: scePthreadCreate */
    uint64_t fn_usleep;        /* +0x70: sceKernelUsleep */
    char     thr_name[8];      /* +0x78: "fg_pace\0" */
    uint32_t out_w;            /* +0x80: swapchain output width (3840/2560/1920) */
    uint32_t out_h;            /* +0x84: swapchain output height (2160/1440/1080) */
    uint32_t inv_out_w_bits;   /* +0x88: IEEE-754 bits of 1.0f / out_w */
    uint32_t inv_out_h_bits;   /* +0x8c: IEEE-754 bits of 1.0f / out_h */
    uint32_t half_out_w_bits;  /* +0x90: IEEE-754 bits of 0.5f * out_w */
    uint32_t half_out_h_bits;  /* +0x94: IEEE-754 bits of 0.5f * out_h */
    uint32_t shader_size;      /* +0x98: PS5 Oberon gfx1013 shader size (<= 5120) */
    uint32_t tsc_khz;          /* +0x9c: CPU TSC frequency in kHz (for submit_tsc wait) */
    uint8_t  shader_code[5120];/* +0xa0..+0x149f: PS5 Oberon gfx1013 ISA binary */
    uint64_t fn_pad_read_state;/* +0x14a0: libScePad scePadReadState (for ATW) */
    uint64_t fn_unreg_bufs;    /* +0x14a8: libSceVideoOut sceVideoOutUnregisterBuffers */
    uint64_t fn_submit_dcb;    /* +0x14b0: libSceAgcDriver sceAgcDriverSubmitDcb */
    uint64_t fn_dcb_set_flip;  /* +0x14b8: libSceAgc sceAgcDcbSetFlip */
};
_Static_assert(sizeof(struct fg_rt_syms) == 5312, "fg_rt_syms must be 5312 bytes");

/* Writable live telemetry & cross-thread state stored in eboot .bss (0xdc86900,
 * 256 bytes). Safe to be zero-initialized by crt0 on boot. */
struct fg_rt_ctx {
    uint32_t flip_count;       /* +0x00 */
    uint32_t last_flip_mode;   /* +0x04 */
    uint32_t last_buf_idx;     /* +0x08 */
    uint32_t last_dt_us;       /* +0x0c: exec-to-exec dt (us) */
    uint32_t avg_dt_us;        /* +0x10: EMA exec-to-exec dt (us) */
    uint32_t buf_idx_mask;     /* +0x14 */
    uint64_t last_exec_us;     /* +0x18 */
    int32_t  vo_handle;        /* +0x20 */
    uint32_t reg_state;        /* +0x24: bit0=seen,1=alloc,2=map,3=reg,4=enter,5=re-reg */
    int32_t  fg_alloc_rc;      /* +0x28: AllocateDirectMemory rc */
    int32_t  fg_map_rc;        /* +0x2c: MapDirectMemory rc */
    int32_t  fg_buf_rc;        /* +0x30: RegisterBuffers2 rc for buf[2] */
    uint32_t exec_count;       /* +0x34 */
    uint64_t fg_buf_va;        /* +0x38: mapped 32 MB FG output buffer VA */
    uint64_t fg_buf_phys;      /* +0x40: direct memory physical offset */
    uint64_t swap_bufs[2];     /* +0x48: game's buf[0] & buf[1] VAs */
    uint32_t exec_mode;        /* +0x58: 6 = TAA2U, 5 = PSSR */
    int32_t  flip_st_rc;       /* +0x5c: sceVideoOutGetFlipStatus rc */
    uint64_t gpu_ctx_va;       /* +0x60: fs:[-0x28] RAGE AGC GPU context */
    int32_t  game_flip_rate;   /* +0x68: last rate passed to SetFlipRate */
    int32_t  test_flip_rc;     /* +0x6c: rc of last SubmitFlip(buf[2]) */
    uint64_t flip_st_raw[8];   /* +0x70..+0xaf: first 64B of SceVideoOutFlipStatus */
    int32_t  gpu_rc1;          /* +0xb0: last async compute submit rc */
    int32_t  pace_thr_rc;      /* +0xb4: scePthreadCreate rc */
    uint32_t fg_flip_cnt;      /* +0xb8: total paced buf[2] flips issued */
    uint32_t fg_skip_cnt;      /* +0xbc: skipped (queue busy / late / stalled) */
    uint32_t pending_seq;      /* +0xc0: monotonically increasing FG job seq (atomic) */
    uint32_t last_real_buf;    /* +0xc4: last non-buf2 swapchain index (0 or 1) */
    uint64_t frame_ts_us;      /* +0xc8: timestamp of last real upscaler frame */
    int64_t  pending_flip_arg; /* +0xd0: flipArg for next buf[2] flip */
    uint64_t pending_base_ts;  /* +0xd8: real frame N-1 flip ts (0 if not yet landed) */
    uint64_t last_real_flip_ts;/* +0xe0: last observed real flip ts on game thread */
    uint64_t pace_thr_handle;  /* +0xe8: ScePthread handle */
    uint32_t pace_started;     /* +0xf0: 1 once pacing thread spawned */
    uint32_t gpu_done_seq;     /* +0xf4: last observed GPU fence value */
    uint32_t saw_buf2;         /* +0xf8: count of FlipStatus polls with curBuf==2 */
    uint16_t swap_w;           /* +0xfc: actual registered swapchain width from RegisterBuffers2 */
    uint16_t swap_h;           /* +0xfe: actual registered swapchain height from RegisterBuffers2 */
};
_Static_assert(sizeof(struct fg_rt_ctx) == 256, "fg_rt_ctx must be 256 bytes");
