/* fg_runtime.c -- position-independent C runtime injected into GTAVI's .text
 * tail cave for Frame Generation (Stage 3A: AGC call profiling, SetFlipRate
 * tracking, and live buf[2] SubmitFlip verification). */
#include "fg_runtime.h"

typedef int32_t  (*fn_reg_bufs2_t)(int32_t, int32_t, int32_t, const void *, int32_t, const void *, int32_t, void *);
typedef int32_t  (*fn_submit_flip_t)(int32_t, int32_t, int32_t, int64_t);
typedef int32_t  (*fn_get_flip_st_t)(int32_t, void *);
typedef int32_t  (*fn_set_flip_rate_t)(int32_t, int32_t);
typedef void    *(*fn_upscaler_exec_t)(void *, void *, void *);
typedef int32_t  (*fn_alloc_dmem_t)(int64_t, int64_t, uint64_t, uint64_t, int32_t, int64_t *);
typedef int32_t  (*fn_map_dmem_t)(void **, uint64_t, int32_t, int32_t, int64_t, uint64_t);
typedef uint64_t (*fn_dmem_size_t)(void);
typedef uint64_t (*fn_proc_time_us_t)(void);
typedef int32_t  (*fn_agc_compute_t)(uint32_t pipe_id, const void *submit_info);
typedef int32_t  (*fn_pth_create_t)(void **, const void *, void *(*)(void *), void *, const char *);
typedef int32_t  (*fn_usleep_t)(uint32_t);

struct agc_submit_info {
    uint64_t cmd_va;
    uint32_t num_dwords;
    uint8_t  flags;
    uint8_t  pad[3];
};

#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)

/* Offsets from fg_entry_table (FG_RT_CAVE_RVA) to syms/ctx fields */
#define AGC_SYM_DELTA(i)    ((FG_RT_SYMS_RVA - FG_RT_CAVE_RVA) + 0x60 + ((i) * 8))
#define AGC_CNT_DELTA(i)    ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0xc0 + ((i) * 4))
#define EXEC_CNT_DELTA      ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0x34)
#define AGC_CAP_DELTA(i)    ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0xe0 + ((i) * 4))
#define AGC_ARGS_DELTA(i,a) ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0xe8 + ((i) * 48) + ((a) * 8))
#define AGC_STR_DELTA(i,q)  ((FG_RT_CTX_RVA  - FG_RT_CAVE_RVA) + 0x148 + ((i) * 64) + ((q) * 8))

__asm__(
    ".section .text.entry,\"ax\",@progbits\n"
    ".p2align 3\n"
    "fg_entry_table:\n"
    "  jmp fg_hook_reg_bufs2\n"
    "  .p2align 3\n"
    "  jmp fg_hook_submit_flip\n"
    "  .p2align 3\n"
    "  jmp fg_hook_taa2u_exec\n"
    "  .p2align 3\n"
    "  jmp fg_hook_pssr_exec\n"
    "  .p2align 3\n"
    "  jmp fg_hook_set_flip_rate\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_0\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_1\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_2\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_3\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_4\n"
    "  .p2align 3\n"
    "  jmp fg_agc_stub_5\n"
    "  .p2align 3\n"
    ".previous\n"
);

/* Signature-agnostic, XOM-safe tail-call counter stubs for the 6 libSceAgcDriver
 * GOT slots. Clobbers ONLY r11 (caller-saved scratch); preserves all args/XMM/stack. */
#define DEFINE_AGC_STUB(i) \
    __asm__( \
        ".text\n" \
        "fg_agc_stub_" #i ":\n" \
        "  lea fg_entry_table(%rip), %r11\n" \
        "  incl " STR(AGC_CNT_DELTA(i)) "(%r11)\n" \
        "  jmp *" STR(AGC_SYM_DELTA(i)) "(%r11)\n" \
    )

#define DEFINE_AGC_CAP_STUB(i, ptr_reg) \
    __asm__( \
        ".text\n" \
        "fg_agc_stub_" #i ":\n" \
        "  lea fg_entry_table(%rip), %r11\n" \
        "  incl " STR(AGC_CNT_DELTA(i)) "(%r11)\n" \
        "  cmpl $30, " STR(EXEC_CNT_DELTA) "(%r11)\n" \
        "  jb 1f\n" \
        "  cmpl $0, " STR(AGC_CAP_DELTA(i)) "(%r11)\n" \
        "  jne 1f\n" \
        "  movl $1, " STR(AGC_CAP_DELTA(i)) "(%r11)\n" \
        "  movq %rdi, " STR(AGC_ARGS_DELTA(i, 0)) "(%r11)\n" \
        "  movq %rsi, " STR(AGC_ARGS_DELTA(i, 1)) "(%r11)\n" \
        "  movq %rdx, " STR(AGC_ARGS_DELTA(i, 2)) "(%r11)\n" \
        "  movq %rcx, " STR(AGC_ARGS_DELTA(i, 3)) "(%r11)\n" \
        "  movq %r8,  " STR(AGC_ARGS_DELTA(i, 4)) "(%r11)\n" \
        "  movq %r9,  " STR(AGC_ARGS_DELTA(i, 5)) "(%r11)\n" \
        "  testq " ptr_reg ", " ptr_reg "\n" \
        "  jz 1f\n" \
        "  movq 0x00(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 0)) "(%r11)\n" \
        "  movq 0x08(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 1)) "(%r11)\n" \
        "  movq 0x10(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 2)) "(%r11)\n" \
        "  movq 0x18(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 3)) "(%r11)\n" \
        "  movq 0x20(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 4)) "(%r11)\n" \
        "  movq 0x28(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 5)) "(%r11)\n" \
        "  movq 0x30(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 6)) "(%r11)\n" \
        "  movq 0x38(" ptr_reg "), %r10; movq %r10, " STR(AGC_STR_DELTA(i, 7)) "(%r11)\n" \
        "1:\n" \
        "  jmp *" STR(AGC_SYM_DELTA(i)) "(%r11)\n" \
    )

DEFINE_AGC_CAP_STUB(0, "%rdi");
DEFINE_AGC_CAP_STUB(1, "%rsi");
DEFINE_AGC_STUB(2);
DEFINE_AGC_STUB(3);
DEFINE_AGC_STUB(4);
DEFINE_AGC_STUB(5);

/* PS5 .text is execute-only (XOM): compute pointers via LEA + immediate,
 * never reading data from .text. */
static inline const struct fg_rt_syms *fg_syms(void) {
    uintptr_t cave_va;
    __asm__("lea fg_entry_table(%%rip), %0" : "=r"(cave_va));
    return (const struct fg_rt_syms *)(cave_va + (uint64_t)(FG_RT_SYMS_RVA - FG_RT_CAVE_RVA));
}

static inline struct fg_rt_ctx *fg_ctx(void) {
    uintptr_t cave_va;
    __asm__("lea fg_entry_table(%%rip), %0" : "=r"(cave_va));
    return (struct fg_rt_ctx *)(cave_va + (uint64_t)(FG_RT_CTX_RVA - FG_RT_CAVE_RVA));
}

static inline uint64_t read_rage_gpu_ctx(void) {
    uint64_t tls_base = 0;
    __asm__("movq %%fs:0, %0" : "=r"(tls_base));
    if (!tls_base)
        return 0;
    return *(const uint64_t *)(uintptr_t)(tls_base - 0x28u);
}

static inline void emit_release_mem(volatile uint32_t *p, uint64_t addr, uint32_t val) {
    p[0] = 0xc0064900u; /* PKT3_RELEASE_MEM, count=6 (8 dwords) */
    p[1] = 0x06000528u; /* EOP_TS + TC_WB/INV (exact GTAVI MEC template) */
    p[2] = 0x20010000u; /* DATA_SEL=1 (32-bit imm), DST_SEL=mem */
    p[3] = (uint32_t)(addr & 0xffffffffu);
    p[4] = (uint32_t)(addr >> 32);
    p[5] = val;
    p[6] = 0u;
    p[7] = 0u;
}

static inline uint32_t target_frame_us(const struct fg_rt_ctx *c) {
    if (c->game_flip_rate == 1)
        return 33367u; /* 30 -> 60 FPS on 59.94/60 Hz HDMI (2 VBlanks = 33.367 ms) */
    if (c->game_flip_rate == 3)
        return 33333u; /* 30 -> 60 FPS on 120 Hz */
    return 25000u;     /* 40 -> 80 FPS */
}

static inline void fill_swap_tsharp(volatile uint32_t *t, uint64_t va) {
    t[0] = (uint32_t)(va >> 8);
    t[1] = 0xc3200000u | (uint32_t)((va >> 40) & 0xffu);
    t[2] = 0x021bc3bfu; /* 3840x2160 */
    t[3] = 0x91b00facu; /* 2D, sw_mode=27, RGBA (R10G10B10A2_UNORM) */
    t[4] = 0u;
    t[5] = 0x00700000u;
    t[6] = 0u;
    t[7] = 0u;
}

static void pace_game_frame(const struct fg_rt_syms *s, struct fg_rt_ctx *c, uint64_t *now_io) {
    uint64_t now = *now_io;
    uint32_t target_us = target_frame_us(c);
    if (!c->pace_started || c->pace_thr_rc != 0 || !c->last_exec_us ||
        !s->fn_usleep || !s->fn_proc_time_us)
        return;
    fn_usleep_t do_usleep = (fn_usleep_t)(uintptr_t)s->fn_usleep;
    fn_proc_time_us_t get_time = (fn_proc_time_us_t)(uintptr_t)s->fn_proc_time_us;
    uint64_t next_us = c->last_exec_us + (uint64_t)target_us;
    if (now >= next_us || (next_us - now) > 50000ull)
        return;
    while (now < next_us) {
        uint64_t rem = next_us - now;
        if (rem > 2000ull)
            do_usleep((uint32_t)(rem - 1500ull));
        else if (rem > 300ull)
            do_usleep(200u);
        else
            __asm__ volatile("pause" ::: "memory");
        now = get_time();
    }
    *now_io = now;
}

static void *fg_pace_thread(void *arg) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    fn_usleep_t do_usleep = (fn_usleep_t)(uintptr_t)s->fn_usleep;
    fn_proc_time_us_t get_time = (fn_proc_time_us_t)(uintptr_t)s->fn_proc_time_us;
    fn_get_flip_st_t get_fst = (fn_get_flip_st_t)(uintptr_t)s->fn_get_flip_st;
    fn_submit_flip_t sub_flip = (fn_submit_flip_t)(uintptr_t)s->fn_submit_flip;
    volatile uint32_t *fence = (volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0100ull);
    uint32_t last_seq = 0u;
    uint64_t last_real_ts = 0ull;
    uint64_t last_fg_flip_us = 0ull;
    (void)arg;

    for (;;) {
        uint32_t seq = c->pending_seq;
        if (seq == last_seq) {
            if (c->vo_handle > 0) {
                uint64_t st0[16];
                int k;
                for (k = 0; k < 16; k++) st0[k] = 0;
                if (get_fst(c->vo_handle, st0) == 0) {
                    int cb0 = (int)(st0[7] & 0xffffffffu);
                    if (cb0 == 0 || cb0 == 1) {
                        c->last_real_buf = (uint32_t)cb0;
                        if (st0[1] > last_real_ts)
                            last_real_ts = st0[1];
                    }
                }
            }
            do_usleep(500u);
            continue;
        }
        last_seq = seq;

        if (c->vo_handle > 0) {
            uint64_t st0[16];
            int k;
            for (k = 0; k < 16; k++) st0[k] = 0;
            if (get_fst(c->vo_handle, st0) == 0) {
                int cb0 = (int)(st0[7] & 0xffffffffu);
                if (cb0 == 0 || cb0 == 1) {
                    c->last_real_buf = (uint32_t)cb0;
                    if (st0[1] > last_real_ts)
                        last_real_ts = st0[1];
                }
            }
        }
        uint64_t start_us = c->frame_ts_us;
        uint32_t frame_us = target_frame_us(c);
        int is_60hz = (c->game_flip_rate == 1);
        uint32_t half_dt = frame_us >> 1; /* 12500 us for 40->80, 16683 us for 30->60 */
        uint32_t lead_dt = is_60hz ? 0u : ((half_dt > 2000u) ? (half_dt - 2000u) : half_dt);
        uint64_t target_us = start_us + (uint64_t)lead_dt;
        uint64_t base_real_ts = last_real_ts;
        if (!is_60hz && base_real_ts && start_us >= base_real_ts &&
            (start_us - base_real_ts) < (uint64_t)frame_us) {
            target_us = base_real_ts + (uint64_t)lead_dt;
        }
        uint64_t deadline_us = is_60hz
            ? ((base_real_ts ? base_real_ts : start_us) + 14500ull)
            : (target_us + (uint64_t)frame_us);

        for (;;) {
            uint64_t now = get_time();
            uint32_t fv = *fence;
            uint32_t cur_pending = 1u;
            c->gpu_done_seq = fv;
            if (c->vo_handle > 0) {
                uint64_t st0[16];
                int k;
                for (k = 0; k < 16; k++) st0[k] = 0;
                if (get_fst(c->vo_handle, st0) == 0) {
                    int cb0 = (int)(st0[7] & 0xffffffffu);
                    cur_pending = (uint32_t)(st0[6] >> 32);
                    if (cb0 == 0 || cb0 == 1) {
                        c->last_real_buf = (uint32_t)cb0;
                        if (st0[1] > last_real_ts)
                            last_real_ts = st0[1];
                    }
                }
            }
            if (now >= deadline_us || (base_real_ts && last_real_ts > base_real_ts))
                break;
            if (fv >= seq && now >= target_us && (!is_60hz || cur_pending == 0u))
                break;
            if (target_us > now + 1500ull)
                do_usleep(1000u);
            else
                do_usleep(250u);
        }

        if (*fence >= seq && c->vo_handle > 0) {
            uint64_t now_flip = get_time();
            uint64_t min_gap = (uint64_t)(frame_us / 2u);
            if (last_fg_flip_us && now_flip > last_fg_flip_us &&
                (now_flip - last_fg_flip_us) < min_gap) {
                c->fg_skip_cnt++;
                continue;
            }
            uint64_t st[16];
            int i;
            for (i = 0; i < 16; i++) st[i] = 0;
            if (get_fst(c->vo_handle, st) == 0) {
                int cb = (int)(st[7] & 0xffffffffu);
                uint32_t pending = (uint32_t)(st[6] >> 32);
                /* Strict monotonic guard: never flip (N-1)+0.5 if real frame N already landed */
                int late = ((cb == 0 || cb == 1) && base_real_ts && st[1] > base_real_ts);
                uint32_t max_pending = is_60hz ? 0u : 1u;
                if (!late && pending <= max_pending) {
                    int32_t rc = sub_flip(c->vo_handle, 2, 1, c->pending_flip_arg);
                    c->test_flip_rc = rc;
                    if (rc == 0) {
                        c->fg_flip_cnt++;
                        last_fg_flip_us = now_flip;
                    } else {
                        c->fg_skip_cnt++;
                    }
                } else {
                    c->fg_skip_cnt++;
                }
            }
        } else {
            c->fg_skip_cnt++;
        }
    }
    return 0;
}

static void submit_fg_job(const struct fg_rt_syms *s, struct fg_rt_ctx *c,
                          uint64_t now_us, int cur_buf, int64_t flip_arg) {
    uint64_t scratch_va;
    uint32_t seq;
    uint64_t cb_va;
    volatile uint32_t *cb;
    uint64_t src, dst;
    uint32_t rem, n;
    struct agc_submit_info info;
    fn_agc_compute_t submit_compute;

    if (!c->fg_buf_va || !s->fn_agc[1])
        return;

    if (cur_buf == 0 || cur_buf == 1)
        c->last_real_buf = (uint32_t)cur_buf;

    if (!c->pace_started && c->exec_count >= 35u &&
        s->fn_pth_create && s->fn_usleep && s->fn_proc_time_us &&
        s->fn_get_flip_st && s->fn_submit_flip) {
        void *thr = 0;
        volatile uint32_t *fence = (volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0100ull);
        *fence = 0u;
        if (s->shader_size > 0u && s->shader_size <= 768u) {
            volatile uint8_t *sh_dst = (volatile uint8_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0800ull);
            uint32_t j;
            for (j = 0u; j < s->shader_size; j++)
                sh_dst[j] = s->shader_code[j];
            __asm__ volatile("sfence" ::: "memory");
        }
        c->pace_started = 1u;
        c->pace_thr_rc = ((fn_pth_create_t)(uintptr_t)s->fn_pth_create)(
            &thr, 0, fg_pace_thread, 0, s->thr_name);
        c->pace_thr_handle = (uint64_t)(uintptr_t)thr;
        if (c->pace_thr_rc == 0 && c->vo_handle > 0 && s->fn_set_flip_rate)
            ((fn_set_flip_rate_t)(uintptr_t)s->fn_set_flip_rate)(c->vo_handle, 0);
        return;
    }

    if (!c->pace_started || c->pace_thr_rc != 0)
        return;

    src = c->swap_bufs[c->last_real_buf & 1u];
    if (!src)
        return;

    scratch_va = c->fg_buf_va + 0x01fe0000ull;
    seq = c->pending_seq + 1u;
    /* 2-slot ring buffer at +0x1000 / +0x2000 (4 KB per slot) */
    cb_va = scratch_va + ((seq & 1u) ? 0x2000ull : 0x1000ull);
    cb = (volatile uint32_t *)(uintptr_t)cb_va;
    dst = c->fg_buf_va;
    n = 0u;

    if ((s->flags & 8u) && s->shader_size > 0u && c->swap_bufs[0] && c->swap_bufs[1]) {
        uint64_t sh_va = scratch_va + 0x0800ull; /* 256-byte aligned gfx1013 ISA */
        uint64_t desc_va = scratch_va + ((seq & 1u) ? 0x0600ull : 0x0500ull);
        volatile uint32_t *dt = (volatile uint32_t *)(uintptr_t)desc_va;
        const volatile uint32_t *vel_td = (const volatile uint32_t *)(uintptr_t)(scratch_va + 0x180ull);
        uint32_t curr_idx = c->last_real_buf & 1u;
        uint32_t vel_w = 2112u, vel_h = 1188u, vel_ok = 0u;
        int j;

        fill_swap_tsharp(dt + 0,  c->swap_bufs[curr_idx]);
        fill_swap_tsharp(dt + 8,  c->swap_bufs[curr_idx ^ 1u]);
        fill_swap_tsharp(dt + 16, dst);
        for (j = 0; j < 8; j++)
            dt[24 + j] = vel_td[j];
        if (vel_td[0] != 0u) {
            uint32_t w = (((vel_td[2] & 0xfffu) << 2) | ((vel_td[1] >> 30) & 3u)) + 1u;
            uint32_t h = ((vel_td[2] >> 14) & 0x3fffu) + 1u;
            if (w >= 640u && w <= 3840u && h >= 360u && h <= 2160u) {
                vel_w = w;
                vel_h = h;
                vel_ok = 1u;
            }
        }
        dt[32] = vel_w;
        dt[33] = vel_h;
        dt[34] = vel_ok;
        dt[35] = 0u;

        /* COMPUTE_PGM_LO / HI (sh_off 0x20c) */
        cb[n++] = 0xc0027602u; cb[n++] = 0x0000020cu;
        cb[n++] = (uint32_t)(sh_va >> 8);
        cb[n++] = (uint32_t)(sh_va >> 40);
        /* COMPUTE_PGM_RSRC1 / RSRC2 (sh_off 0x212) */
        cb[n++] = 0xc0027602u; cb[n++] = 0x00000212u;
        cb[n++] = 0xc02c01c7u; /* VGPRS=32(w64), SGPRS=64, FLOAT=0xc0, DX10_CLAMP, MEM_ORDERED, FWD_PROGRESS */
        cb[n++] = 0x00000984u; /* USER_SGPR=2, TGID_X_EN=1, TGID_Y_EN=1, TIDIG_COMP_CNT=1 (X,Y) */
        /* COMPUTE_PGM_RSRC3 (sh_off 0x228) */
        cb[n++] = 0xc0017602u; cb[n++] = 0x00000228u;
        cb[n++] = 0x00000000u;
        /* COMPUTE_NUM_THREAD_X / Y / Z (sh_off 0x207): 8x8x1 = Wave64 */
        cb[n++] = 0xc0037602u; cb[n++] = 0x00000207u;
        cb[n++] = 8u; cb[n++] = 8u; cb[n++] = 1u;
        /* COMPUTE_RESOURCE_LIMITS + STATIC_THREAD_MGMT_SE0..1 (sh_off 0x215) */
        cb[n++] = 0xc0037602u; cb[n++] = 0x00000215u;
        cb[n++] = 0x00000000u; cb[n++] = 0xffffffffu; cb[n++] = 0xffffffffu;
        /* COMPUTE_STATIC_THREAD_MGMT_SE2..3 (sh_off 0x219) */
        cb[n++] = 0xc0027602u; cb[n++] = 0x00000219u;
        cb[n++] = 0xffffffffu; cb[n++] = 0xffffffffu;
        /* COMPUTE_USER_DATA_0..1 (sh_off 0x240): 64-bit ptr to descriptor table */
        cb[n++] = 0xc0027602u; cb[n++] = 0x00000240u;
        cb[n++] = (uint32_t)(desc_va & 0xffffffffu);
        cb[n++] = (uint32_t)(desc_va >> 32);
        /* PKT3_DISPATCH_DIRECT (opcode 0x15, count 3, shader_type=1): 480x270 = 3840x2160 */
        cb[n++] = 0xc0031502u;
        cb[n++] = 480u;
        cb[n++] = 270u;
        cb[n++] = 1u;
        cb[n++] = 0x00000005u; /* COMPUTE_SHADER_EN | FORCE_START_AT_000 (Wave64) */
    } else {
        rem = 0x01fe0000u;
        while (rem > 0u) {
            uint32_t chunk = (rem > 0x00100000u) ? 0x00100000u : rem;
            cb[n + 0u] = 0xc0055000u; /* PKT3_DMA_DATA, count=5 (7 dwords) */
            cb[n + 1u] = 0x80000000u; /* CP_SYNC=1, SRC_SEL=L2(0), DST_SEL=L2(0) */
            cb[n + 2u] = (uint32_t)(src & 0xffffffffu);
            cb[n + 3u] = (uint32_t)(src >> 32);
            cb[n + 4u] = (uint32_t)(dst & 0xffffffffu);
            cb[n + 5u] = (uint32_t)(dst >> 32);
            cb[n + 6u] = chunk;
            n += 7u;
            src += chunk;
            dst += chunk;
            rem -= chunk;
        }
    }
    emit_release_mem(cb + n, scratch_va + 0x100u, seq);
    n += 8u;
    __asm__ volatile("sfence" ::: "memory");

    info.cmd_va = cb_va;
    info.num_dwords = n;
    info.flags = 0u;
    info.pad[0] = 0u; info.pad[1] = 0u; info.pad[2] = 0u;
    submit_compute = (fn_agc_compute_t)(uintptr_t)s->fn_agc[1];
    c->gpu_rc1 = submit_compute(0x48u, &info);
    if (c->gpu_rc1 == 0) {
        c->frame_ts_us = now_us;
        c->pending_flip_arg = flip_arg;
        __asm__ volatile("" ::: "memory");
        c->pending_seq = seq;
    }
}

static void record_upscaler_frame(const struct fg_rt_syms *s, struct fg_rt_ctx *c,
                                  uint32_t mode, void *ctx, void *params) {
    uint64_t now = 0;
    uint64_t prev_exec = c->last_exec_us;
    fn_proc_time_us_t get_time = (fn_proc_time_us_t)(uintptr_t)s->fn_proc_time_us;
    fn_get_flip_st_t get_fst = (fn_get_flip_st_t)(uintptr_t)s->fn_get_flip_st;
    fn_usleep_t do_usleep = (fn_usleep_t)(uintptr_t)s->fn_usleep;

    if (get_time)
        now = get_time();
    c->exec_count++;
    c->exec_mode = mode;
    c->last_ctx_va = (uint64_t)(uintptr_t)ctx;
    c->last_params_va = (uint64_t)(uintptr_t)params;
    c->gpu_ctx_va = read_rage_gpu_ctx();

    if (c->vo_handle > 0 && get_fst) {
        uint64_t st[16];
        int i;
        /* Wait briefly (up to 10 ms from prev frame) until real frame N-1 lands on HDMI */
        for (;;) {
            for (i = 0; i < 16; i++) st[i] = 0;
            c->flip_st_rc = get_fst(c->vo_handle, st);
            if (c->flip_st_rc != 0 || !prev_exec || !get_time || !do_usleep)
                break;
            int cb_wait = (int)(st[7] & 0xffffffffu);
            if ((cb_wait == 0 || cb_wait == 1) && st[1] > prev_exec)
                break;
            now = get_time();
            if (now <= prev_exec || (now - prev_exec) >= 10000ull)
                break;
            do_usleep(500u);
        }
        if (get_time)
            now = get_time();
        if (c->flip_st_rc == 0) {
            for (i = 0; i < 8; i++)
                c->flip_st_raw[i] = st[i];
            int cur_buf = (int)(st[7] & 0xffffffffu);
            if (cur_buf == 2)
                c->saw_buf2++;
            else if (cur_buf == 0 || cur_buf == 1)
                c->last_real_buf = (uint32_t)cur_buf;
            if (c->exec_count == 36u) {
                if (params) {
                    int j;
                    const uint64_t *p = (const uint64_t *)params;
                    for (j = 0; j < 8; j++) {
                        c->agc0_struct[j] = p[j];
                        c->agc1_struct[j] = p[j + 8];
                    }
                }
            }
            if (c->fg_buf_va && params) {
                uint64_t p5 = ((const uint64_t *)params)[5];
                if (p5 >= 0x100000000ull && p5 < 0x0000004000000000ull && (p5 & 7ull) == 0ull) {
                    uint64_t sub = *(const uint64_t *)(uintptr_t)(p5 + 8u);
                    if (sub >= 0x100000000ull && sub < 0x0000004000000000ull && (sub & 7ull) == 0ull) {
                        uint64_t tptr = *(const uint64_t *)(uintptr_t)(sub + 0x78u);
                        if (tptr >= 0x100000000ull && tptr < 0x0000004000000000ull && (tptr & 3ull) == 0ull) {
                            const uint32_t *td = (const uint32_t *)(uintptr_t)tptr;
                            volatile uint32_t *vd = (volatile uint32_t *)(uintptr_t)(c->fg_buf_va + 0x01fe0180ull);
                            int j;
                            for (j = 0; j < 8; j++) vd[j] = td[j];
                        }
                    }
                }
            }
            if ((s->flags & 4u) && (c->reg_state & 8u)) {
                submit_fg_job(s, c, now, cur_buf, (int64_t)st[3]);
            }
        }
    }

    if (get_time) {
        now = get_time();
        pace_game_frame(s, c, &now);
        if (c->last_exec_us && now > c->last_exec_us) {
            uint32_t dt = (uint32_t)(now - c->last_exec_us);
            c->last_dt_us = dt;
            c->avg_dt_us = c->avg_dt_us ? ((c->avg_dt_us * 7u + dt) >> 3) : dt;
        }
        c->last_exec_us = now;
    }
}

__attribute__((used, visibility("hidden")))
int32_t fg_hook_reg_bufs2(int32_t handle, int32_t set_idx, int32_t start_idx,
                          const void *bufs, int32_t num, const void *attr,
                          int32_t category, void *option) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    fn_reg_bufs2_t orig = (fn_reg_bufs2_t)(uintptr_t)s->fn_reg_bufs2;
    int32_t rc;

    c->reg_state |= 0x10u;

    if (set_idx == 0 && start_idx == 0 && num == 2 && bufs) {
        const uint64_t *b = (const uint64_t *)bufs;
        c->vo_handle = handle;
        c->swap_bufs[0] = b[0];
        c->swap_bufs[1] = b[4]; /* sizeof(SceVideoOutBuffers) == 32 bytes */
        c->reg_state |= 1u;

        if ((s->flags & 1u) && !c->fg_buf_va &&
            s->fn_alloc_dmem && s->fn_map_dmem && s->fn_dmem_size) {
            int64_t phys = 0;
            void *va = 0;
            uint64_t dmem_sz = ((fn_dmem_size_t)(uintptr_t)s->fn_dmem_size)();
            uint64_t buf_sz = 0x02000000ull; /* 32 MB (>= 0x01fe0000 4K stride) */
            fn_alloc_dmem_t alloc_dmem = (fn_alloc_dmem_t)(uintptr_t)s->fn_alloc_dmem;
            fn_map_dmem_t map_dmem = (fn_map_dmem_t)(uintptr_t)s->fn_map_dmem;

            c->fg_alloc_rc = alloc_dmem(0, (int64_t)dmem_sz, buf_sz, 0x200000ull, 3, &phys);
            if (c->fg_alloc_rc == 0) {
                c->reg_state |= 2u;
                /* prot 0x33 = CPU_RW | GPU_RW */
                c->fg_map_rc = map_dmem(&va, buf_sz, 0x33, 0, phys, 0x200000ull);
                if (c->fg_map_rc == 0 && va) {
                    uint64_t bufs3[12];
                    int i;
                    c->reg_state |= 4u;
                    c->fg_buf_phys = (uint64_t)phys;
                    c->fg_buf_va = (uint64_t)(uintptr_t)va;
                    for (i = 0; i < 8; i++)
                        bufs3[i] = b[i];
                    bufs3[8] = (uint64_t)(uintptr_t)va;
                    bufs3[9] = 0;
                    bufs3[10] = 0;
                    bufs3[11] = 0;
                    rc = orig(handle, set_idx, start_idx, bufs3, 3, attr, category, option);
                    c->fg_buf_rc = rc;
                    if (rc >= 0) {
                        c->reg_state |= 8u;
                        return rc;
                    }
                }
            }
        }
    }

    return orig(handle, set_idx, start_idx, bufs, num, attr, category, option);
}

__attribute__((used, visibility("hidden")))
int32_t fg_hook_submit_flip(int32_t handle, int32_t buf_idx, int32_t flip_mode, int64_t flip_arg) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    c->flip_count++;
    c->last_buf_idx = (uint32_t)buf_idx;
    c->last_flip_mode = (uint32_t)flip_mode;
    if ((uint32_t)buf_idx < 32u)
        c->buf_idx_mask |= (1u << (uint32_t)buf_idx);
    return ((fn_submit_flip_t)(uintptr_t)s->fn_submit_flip)(handle, buf_idx, flip_mode, flip_arg);
}

__attribute__((used, visibility("hidden")))
int32_t fg_hook_set_flip_rate(int32_t handle, int32_t rate) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    c->game_flip_rate = rate;
    if ((s->flags & 4u) && c->pace_started && c->pace_thr_rc == 0 && rate > 0)
        rate = 0; /* unlock VideoOut to 120 Hz / VRR so 80 Hz FG flips fit */
    return ((fn_set_flip_rate_t)(uintptr_t)s->fn_set_flip_rate)(handle, rate);
}

__attribute__((used, visibility("hidden")))
void *fg_hook_taa2u_exec(void *out, void *ctx, void *params) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    record_upscaler_frame(s, c, 6u, ctx, params);
    return ((fn_upscaler_exec_t)(uintptr_t)s->fn_taa2u_exec)(out, ctx, params);
}

__attribute__((used, visibility("hidden")))
void *fg_hook_pssr_exec(void *out, void *ctx, void *params) {
    const struct fg_rt_syms *s = fg_syms();
    struct fg_rt_ctx *c = fg_ctx();
    record_upscaler_frame(s, c, 5u, ctx, params);
    return ((fn_upscaler_exec_t)(uintptr_t)s->fn_pssr_exec)(out, ctx, params);
}
