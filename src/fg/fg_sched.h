/* fg_sched.h -- Hardware flip-timing & adaptive midpoint pacing for FrameGen.
 *
 * Mirrors lfc_sched.h's wait-compensated render-time estimation:
 *   finished_dt = dt_us - wait(this frame) + wait(previous frame)
 * combined with a 3-frame median so single-frame hitches do not disturb pacing,
 * while sustained FPS changes on 120 Hz VRR smoothly shift the buf[2] midpoint
 * to the exact 50% mark between real frames.
 *
 * Pure header (no I/O, no globals): shared by fg_runtime.c and test_fg_sched.c. */
#pragma once
#include <stdint.h>

#define FG_SCHED_STALL_US     250000u  /* >= 250 ms gap resets history */
#define FG_SCHED_WAIT_UNKNOWN (~0u)
#define FG_SCHED_MIN_FRAME_US 12500u   /* 80 FPS real floor */
#define FG_SCHED_MAX_FRAME_US 45000u   /* 22 FPS real ceiling */

struct fg_held_slot {
    uint32_t buf;             /* swapchain buffer index (0 or 1) */
    uint32_t mode;            /* flip_mode */
    uint32_t eop_val;         /* target 32-bit EOP fence value from IT_RELEASE_MEM (0 = pending) */
    uint32_t ready;           /* 1 once SubmitDcb (rc==0) released this slot */
    uint64_t arg;             /* real flipArg */
    uint64_t eop_va;          /* GPU EOP label address (from IT_RELEASE_MEM) */
};
_Static_assert(sizeof(struct fg_held_slot) == 32u, "fg_held_slot must be 32 bytes (power-of-2)");

struct fg_pace_ctl {
    /* Hot cross-thread fields kept within +0x00..+0x7f (1-byte disp8 in x86-64 XOM) */
    uint32_t held_head;       /* +0x00: consumer index (fg_pace_thread) */
    uint32_t held_tail;       /* +0x04: producer index (fg_hook_dcb_set_flip) */
    uint32_t held_flush;      /* +0x08: 1 = Pause/mode-change drain requested */
    uint32_t fg_done_head;    /* +0x0c: slots < fg_done_head finished FG compute (vel/depth/prev safe) */
    uint32_t pace_busy;       /* +0x10: 1 while fg_pace_thread is executing an active frame iteration */
    uint32_t td_seq;          /* +0x14: 32-bit seqlock guarding FG_VEL_TD_OFF + FG_DEP_TD_OFF */
    uint32_t smooth_us;       /* +0x18: GPU-adaptive Smooth 2x/3x period (us) */
    uint32_t last_eop_us;     /* +0x1c: low 32-bit process_time_us of previous Smooth EOP */
    uint32_t real_flips;      /* +0x20: total real (buf 0/1) flips observed via GetFlipStatus */
    uint32_t busy;            /* +0x24: spin-try lock for GetFlipStatus hook */
    uint64_t last_real_us;    /* +0x28: process_time_us of last real (buf 0/1) flip */
    int64_t  last_flip_arg;   /* +0x30: flipArg of last real (buf 0/1) flip */
    uint64_t last_flip_count; /* +0x38: last SceVideoOutFlipStatus.count observed */
    uint32_t render_us[3];    /* +0x40: ring buffer of last 3 real-frame render times */
    uint32_t seen;            /* +0x4c: valid real frames since last reset */
    uint32_t prev_wait_us;    /* +0x50: wait_us of previous real frame, or FG_SCHED_WAIT_UNKNOWN */
    uint32_t paced_frame_us;  /* +0x54: smoothed real-frame interval (median3), 0 if unseeded */
    int32_t  last_vo_handle;  /* +0x58: last VideoOut handle seen in GetFlipStatus */
    uint32_t dcb_calls;       /* +0x5c: total sceAgcDriverSubmitDcb calls */
    uint32_t sf_calls;        /* +0x60: total sceAgcDcbSetFlip calls */
    uint32_t last_sf_exec;    /* +0x64: c->exec_count at last sceAgcDcbSetFlip */
    uint32_t pad_calls;       /* +0x68: total scePadReadState calls observed */
    uint32_t skip_fence;      /* +0x6c: GPU compute fence missed deadline or next real frame arrived */
    uint32_t skip_gap;        /* +0x70: min_gap guard (< frame_us/2 since previous FG flip) */
    uint32_t skip_late;       /* +0x74: real frame already landed before SubmitFlip(buf[2]) */
    uint32_t skip_pend;       /* +0x78: flip queue pending > max_pending */
    uint32_t skip_rc;         /* +0x7c: sceVideoOutSubmitFlip returned non-zero */
    int32_t  pad_rx;          /* +0x80: latest right-stick X (-128..+127) */
    int32_t  pad_ry;          /* +0x84: latest right-stick Y (-128..+127) */
    int32_t  game_rx;         /* +0x88: right-stick X at previous frame submit */
    int32_t  game_ry;         /* +0x8c: right-stick Y at previous frame submit */
    uint32_t atw_calib_n;     /* +0x90: auto-calibration X sample count */
    uint32_t atw_calib_y;     /* +0x94: auto-calibration Y sample count */
    int32_t  atw_sens_x_q8;   /* +0x98: Q8 half-frame px per full right-stick X */
    int32_t  atw_sens_y_q8;   /* +0x9c: Q8 half-frame px per full right-stick Y */
    uint64_t fn_dcb_set_flip; /* late-resolved libSceAgc sceAgcDcbSetFlip (writable) */
    uint64_t reflex_eop_va;   /* PS5 Reflex / Anti-Lag: Frame N-1 EOP label VA */
    uint32_t reflex_eop_val;
    uint32_t reflex_prev_val;
    struct fg_held_slot held_q[4];
    uint64_t held_dcb[4];     /* DCB write cursor per held_q slot recorded at sceAgcDcbSetFlip */
    /* Host-only / infrequent telemetry */
    int32_t  pad_handle;      /* ScePad handle observed via scePadReadState */
    uint32_t sf_pkt0;         /* last PM4 header or "SMTH" marker */
    uint32_t sf_taken_over;   /* 1 = Smooth took over SetFlip; never mix back to GPU DCB flip */
    uint32_t vrr_probed;      /* 1 once probed */
    int32_t  vrr_on;          /* -1 unknown, 0 OFF, 1 ON */
    uint32_t vrr_rc;          /* sceVideoOutGetOutputStatusWithVrr rc */
    uint32_t vrr_flags;       /* raw[4] (+0x10 flags word) */
    uint16_t vrr_min_hz;      /* +0x30 VRR min Hz */
    uint16_t vrr_max_hz;      /* +0x32 VRR max Hz */
};
_Static_assert(sizeof(struct fg_pace_ctl) <= 0x300u, "fg_pace_ctl must fit in FG_SCHED_OFF..FG_DESC0_OFF (768 B)");
_Static_assert((sizeof(struct fg_pace_ctl) % sizeof(uint32_t)) == 0u, "fg_pace_ctl must be 4-byte aligned");

static inline uint32_t fg_sched_median3(uint32_t a, uint32_t b, uint32_t c) {
    if (a > b) { uint32_t t = a; a = b; b = t; }
    if (b > c) b = c;
    return a > b ? a : b;
}

static inline void fg_sched_reset_pacing(struct fg_pace_ctl *s) {
    if (!s) return;
    s->seen = 0u;
    s->paced_frame_us = 0u;
    s->prev_wait_us = FG_SCHED_WAIT_UNKNOWN;
    s->render_us[0] = 0u;
    s->render_us[1] = 0u;
    s->render_us[2] = 0u;
}

static inline void fg_sched_reset(struct fg_pace_ctl *s) {
    /* XOM-safe zeroing: volatile writes prevent LLVM from vectorizing
     * {0xffffffff, 0, 0, 0} into a RIP-relative .rodata.cst16 load. */
    volatile uint32_t *p = (volatile uint32_t *)(void *)s;
    unsigned i;
    for (i = 0u; i < (unsigned)(sizeof(*s) / sizeof(uint32_t)); i++)
        p[i] = 0u;
    *(volatile uint32_t *)&s->prev_wait_us = FG_SCHED_WAIT_UNKNOWN;
}

static inline uint32_t fg_sched_wait_us(uint64_t tsc, uint64_t submit_tsc, uint32_t tsc_khz) {
    if (!tsc_khz || tsc < submit_tsc)
        return FG_SCHED_WAIT_UNKNOWN;
    uint64_t ticks = tsc - submit_tsc;
    uint64_t max_ticks = (uint64_t)tsc_khz * 1000ull; /* 1 second */
    if (ticks >= max_ticks)
        return FG_SCHED_WAIT_UNKNOWN;
    return (uint32_t)((ticks * 1000ull) / (uint64_t)tsc_khz);
}

static inline uint32_t fg_sched_render_us(uint32_t dt_us, uint32_t wait_us, uint32_t prev_wait_us) {
    if (wait_us != FG_SCHED_WAIT_UNKNOWN && prev_wait_us != FG_SCHED_WAIT_UNKNOWN) {
        int64_t finished_dt = (int64_t)dt_us - (int64_t)wait_us + (int64_t)prev_wait_us;
        if (finished_dt > 0 && finished_dt < (int64_t)FG_SCHED_STALL_US)
            return (uint32_t)finished_dt;
    }
    return dt_us;
}

/* Feed a newly displayed real game frame (buf 0 or buf 1; never buf 2).
 * Returns the current median-filtered real frame interval, or 0 while warming up. */
static inline uint32_t fg_sched_on_real_flip(struct fg_pace_ctl *s,
                                             uint64_t proc_time_us,
                                             uint32_t wait_us) {
    uint64_t prev_us = s->last_real_us;
    if (prev_us) {
        if (proc_time_us <= prev_us)
            return s->paced_frame_us;
        uint64_t dt64 = proc_time_us - prev_us;
        if (dt64 >= (uint64_t)FG_SCHED_STALL_US) {
            s->seen = 0u;
            s->paced_frame_us = 0u;
        } else {
            uint32_t render_us = fg_sched_render_us((uint32_t)dt64, wait_us, s->prev_wait_us);
            s->render_us[s->seen++ % 3u] = render_us;
            if (s->seen >= 3u) {
                uint32_t med = fg_sched_median3(s->render_us[0], s->render_us[1], s->render_us[2]);
                if (med < FG_SCHED_MIN_FRAME_US)
                    med = FG_SCHED_MIN_FRAME_US;
                if (med > FG_SCHED_MAX_FRAME_US)
                    med = FG_SCHED_MAX_FRAME_US;
                s->paced_frame_us = med;
            }
        }
    }
    s->last_real_us = proc_time_us;
    s->prev_wait_us = wait_us;
    __atomic_fetch_add(&s->real_flips, 1u, __ATOMIC_RELEASE);
    return s->paced_frame_us;
}

/* Select the effective real-frame interval used to place buf[2] at the 50% midpoint.
 * On 60 Hz TVs (is_60hz != 0), keep the fixed base_frame_us VBlank cadence.
 * On 120 Hz / VRR, prefer the hardware flip-timed median (paced_frame_us), falling
 * back to avg_dt_us during initial warmup before 3 real flips have landed. */
static inline uint32_t fg_sched_select_frame_us(uint32_t base_frame_us,
                                                uint32_t paced_frame_us,
                                                uint32_t avg_dt_us,
                                                int is_60hz) {
    uint32_t frame_us = base_frame_us;
    if (is_60hz)
        return frame_us;
    if (paced_frame_us > 0u) {
        frame_us = paced_frame_us;
    } else if (avg_dt_us > 0u) {
        frame_us = avg_dt_us;
    }
    if (frame_us < FG_SCHED_MIN_FRAME_US)
        frame_us = FG_SCHED_MIN_FRAME_US;
    if (frame_us > FG_SCHED_MAX_FRAME_US)
        frame_us = FG_SCHED_MAX_FRAME_US;
    return frame_us;
}

/* Update Smooth 2x/3x pacing period from real GPU EOP readiness without
 * feeding pace_smooth_slot's own sleep duration back into a runaway ratchet:
 *   - When GPU was already finished on wakeup (eop_waited == 0), smoothly decay
 *     back toward base_us so full target FPS recovers immediately after load clears.
 *   - When GPU genuinely stalled pace_smooth_slot (eop_waited != 0), track the
 *     measured EOP-to-EOP delivery period dt_eop clamped to [base_us, 40000]. */
static inline uint32_t fg_sched_smooth_update(uint32_t cur_us, uint32_t base_us,
                                              int eop_waited, uint32_t dt_eop) {
    uint32_t target = base_us;
    if (cur_us < base_us || cur_us > 40000u)
        cur_us = base_us;
    if (eop_waited) {
        if (dt_eop <= base_us || dt_eop >= 42000u)
            return cur_us;
        target = (dt_eop > 40000u) ? 40000u : dt_eop;
    }
    return (cur_us * 3u + target) >> 2;
}

static inline int32_t fg_atw_clampi(int32_t v, int32_t lo, int32_t hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

/* Convert a Q8 signed fixed-point value (256 = 1.0f) to IEEE-754 float32 bits
 * using pure integer math (100% XOM-safe: zero .rodata float literals). */
static inline uint32_t fg_q8_to_f32_bits(int32_t q8) {
    if (q8 == 0)
        return 0u;
    uint32_t sign = (q8 < 0) ? 0x80000000u : 0u;
    uint32_t mag = (q8 < 0) ? (0u - (uint32_t)q8) : (uint32_t)q8;
    int lz = __builtin_clz(mag);
    uint32_t exp = (uint32_t)(150 - lz);
    uint32_t mant = (lz < 8) ? (mag >> (8 - lz)) : (mag << (lz - 8));
    return sign | (exp << 23) | (mant & 0x007fffffu);
}

/* Convert IEEE-754 float32 bits to Q8 signed integer (clamped to [-32768..+32767] px),
 * pure integer math (zero .rodata). Returns 0 for NaN/Inf/huge sentinels. */
static inline int32_t fg_f32_bits_to_q8(uint32_t bits) {
    uint32_t e = ((bits >> 23) & 0xffu) - 119u; /* exp in [-8..+12] -> exp_raw in [119..139] */
    if (e > 20u)
        return 0;
    uint32_t mag = ((bits & 0x007fffffu) | 0x00800000u) >> (23u - e);
    return (bits & 0x80000000u) ? -(int32_t)mag : (int32_t)mag;
}

/* Single-axis ATW sensitivity auto-calibration helper (compact X/Y sharing). */
static inline void fg_atw_update_axis(int32_t *sens, uint32_t *cnt,
                                      int32_t stick, int32_t mv_q8, int32_t max_px) {
    uint32_t amv = (mv_q8 < 0) ? (0u - (uint32_t)mv_q8) : (uint32_t)mv_q8;
    if ((amv - 769u) < (250u * 256u - 769u) && (uint32_t)(stick + 24) > 48u) {
        int32_t est = fg_atw_clampi((mv_q8 * 128) / stick,
                                    -max_px * 256, max_px * 256);
        *sens = (*cnt == 0u) ? est : ((*sens * 15 + est) / 16);
        (*cnt)++;
    }
}

/* Auto-calibrate camera sensitivity directly from measured half-frame background MV
 * (mv_dx_q8, mv_dy_q8 in Q8 output px) vs right-stick deflection (rx, ry in -128..+127). */
static inline void fg_atw_update_calib(struct fg_pace_ctl *s,
                                       int32_t rx, int32_t ry,
                                       int32_t mv_dx_q8, int32_t mv_dy_q8) {
    fg_atw_update_axis(&s->atw_sens_x_q8, &s->atw_calib_n, rx, mv_dx_q8, 120);
    fg_atw_update_axis(&s->atw_sens_y_q8, &s->atw_calib_y, ry, mv_dy_q8, 90);
}

static inline uint32_t fg_atw_axis_nudge_bits(uint32_t calib, int32_t live, int32_t game,
                                              int32_t sens_q8, int32_t max_px) {
    int32_t d_q8 = 0;
    if (calib >= 8u) {
        int32_t ds = live - game;
        if ((uint32_t)(ds + 6) > 12u)
            d_q8 = fg_atw_clampi((ds * sens_q8) / 256,
                                 -max_px * 256, max_px * 256);
    }
    return fg_q8_to_f32_bits(d_q8);
}

/* Compute background-only ATW nudge (IEEE-754 float32 bits) from the delta right-stick
 * input between the previous frame and live hardware pad state. */
static inline void fg_atw_compute_nudge_bits(const struct fg_pace_ctl *s,
                                             int32_t live_rx, int32_t live_ry,
                                             uint32_t *out_dx_bits, uint32_t *out_dy_bits) {
    *out_dx_bits = fg_atw_axis_nudge_bits(s->atw_calib_n, live_rx, s->game_rx, s->atw_sens_x_q8, 24);
    *out_dy_bits = fg_atw_axis_nudge_bits(s->atw_calib_y, live_ry, s->game_ry, s->atw_sens_y_q8, 18);
}
