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
    uint32_t ready;           /* 1 once SubmitDcb (or failsafe) released this slot */
    uint64_t arg;             /* real flipArg */
    uint64_t eop_va;          /* GPU EOP label address (from IT_RELEASE_MEM) */
};

struct fg_pace_ctl {
    uint32_t render_us[3];    /* ring buffer of last 3 real-frame render times */
    uint32_t seen;            /* valid real frames since last reset */
    uint32_t prev_wait_us;    /* wait_us of previous real frame, or FG_SCHED_WAIT_UNKNOWN */
    uint32_t paced_frame_us;  /* smoothed real-frame interval (median3), 0 if unseeded */
    uint32_t busy;            /* spin-try lock for GetFlipStatus hook */
    uint32_t real_flips;      /* total real (buf 0/1) flips observed via GetFlipStatus */
    uint64_t last_flip_count; /* last SceVideoOutFlipStatus.count observed */
    uint64_t last_real_us;    /* process_time_us of last real (buf 0/1) flip */
    int64_t  last_flip_arg;   /* flipArg of last real (buf 0/1) flip */
    /* ATW @ 120 Hz: DualSense right-stick auto-calibrated JIT reprojection */
    int32_t  pad_handle;      /* ScePad handle observed via scePadReadState */
    uint32_t pad_calls;       /* total scePadReadState calls observed */
    int32_t  pad_rx;          /* latest right-stick X (-128..+127) */
    int32_t  pad_ry;          /* latest right-stick Y (-128..+127) */
    int32_t  game_rx;         /* right-stick X at previous frame submit */
    int32_t  game_ry;         /* right-stick Y at previous frame submit */
    uint32_t atw_calib_n;     /* auto-calibration X sample count */
    uint32_t atw_calib_y;     /* auto-calibration Y sample count */
    int32_t  atw_sens_x_q8;   /* Q8 half-frame px per full right-stick X (256 = 1.0 px) */
    int32_t  atw_sens_y_q8;   /* Q8 half-frame px per full right-stick Y (256 = 1.0 px) */
    /* Skip reason telemetry (diagnoses why FG skipped a generated flip) */
    uint32_t skip_fence;      /* GPU compute fence missed deadline or next real frame arrived */
    uint32_t skip_gap;        /* min_gap guard (< frame_us/2 since previous FG flip) */
    uint32_t skip_late;       /* real frame already landed before SubmitFlip(buf[2]) */
    uint32_t skip_pend;       /* flip queue pending > max_pending */
    uint32_t skip_rc;         /* sceVideoOutSubmitFlip returned non-zero */
    /* HDMI VRR telemetry probed once on GTA VI's configured vo_handle */
    uint32_t vrr_probed;      /* 1 once probed */
    int32_t  vrr_on;          /* -1 unknown, 0 OFF, 1 ON */
    uint32_t vrr_rc;          /* sceVideoOutGetOutputStatusWithVrr rc */
    uint32_t vrr_flags;       /* raw[4] (+0x10 flags word) */
    uint16_t vrr_min_hz;      /* +0x30 VRR min Hz */
    uint16_t vrr_max_hz;      /* +0x32 VRR max Hz */
    /* Mode 2 (Smooth Bidirectional N-1<->N) zero-stall 4-slot FIFO ring */
    uint32_t dcb_calls;       /* total sceAgcDriverSubmitDcb calls */
    uint32_t sf_calls;        /* total sceAgcDcbSetFlip calls */
    uint32_t sf_pkt0;         /* last PM4 header or "SMTH" marker */
    uint32_t last_sf_exec;    /* c->exec_count at last sceAgcDcbSetFlip (instant Pause detect) */
    uint64_t fn_dcb_set_flip; /* late-resolved libSceAgc sceAgcDcbSetFlip (writable) */
    struct fg_held_slot held_q[4];
    uint32_t held_head;       /* consumer index (fg_pace_thread) */
    uint32_t held_tail;       /* producer index (fg_hook_dcb_set_flip) */
    uint32_t held_flush;      /* 1 = Pause/mode-change drain requested */
    uint32_t sf_taken_over;   /* 1 = Smooth took over SetFlip; never mix back to GPU DCB flip */
    /* PS5 Reflex / Anti-Lag: sync CPU to Frame N-1 EOP fence after submitting Frame N */
    uint64_t reflex_eop_va;
    uint32_t reflex_eop_val;
    uint32_t reflex_prev_val;
};

static inline uint32_t fg_sched_median3(uint32_t a, uint32_t b, uint32_t c) {
    if (a > b) { uint32_t t = a; a = b; b = t; }
    if (b > c) b = c;
    return a > b ? a : b;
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
    if (!prev_us || proc_time_us <= prev_us) {
        s->last_real_us = proc_time_us;
        s->prev_wait_us = wait_us;
        __atomic_fetch_add(&s->real_flips, 1u, __ATOMIC_RELEASE);
        return s->paced_frame_us;
    }

    uint64_t dt64 = proc_time_us - prev_us;
    s->last_real_us = proc_time_us;
    if (dt64 >= (uint64_t)FG_SCHED_STALL_US) {
        s->seen = 0u;
        s->prev_wait_us = wait_us;
        s->paced_frame_us = 0u;
        __atomic_fetch_add(&s->real_flips, 1u, __ATOMIC_RELEASE);
        return 0u;
    }

    uint32_t render_us = fg_sched_render_us((uint32_t)dt64, wait_us, s->prev_wait_us);
    s->prev_wait_us = wait_us;
    s->render_us[s->seen++ % 3u] = render_us;
    if (s->seen < 3u) {
        __atomic_fetch_add(&s->real_flips, 1u, __ATOMIC_RELEASE);
        return s->paced_frame_us;
    }

    uint32_t med = fg_sched_median3(s->render_us[0], s->render_us[1], s->render_us[2]);
    if (med < FG_SCHED_MIN_FRAME_US)
        med = FG_SCHED_MIN_FRAME_US;
    if (med > FG_SCHED_MAX_FRAME_US)
        med = FG_SCHED_MAX_FRAME_US;
    s->paced_frame_us = med;
    __atomic_fetch_add(&s->real_flips, 1u, __ATOMIC_RELEASE);
    return med;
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
        if (paced_frame_us > frame_us)
            frame_us = paced_frame_us;
    } else if (avg_dt_us > frame_us) {
        frame_us = avg_dt_us;
    }
    if (frame_us > FG_SCHED_MAX_FRAME_US)
        frame_us = FG_SCHED_MAX_FRAME_US;
    return frame_us;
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
    uint32_t mag = (q8 < 0) ? (uint32_t)(-q8) : (uint32_t)q8;
    int msb = 31 - __builtin_clz(mag);
    uint32_t exp = (uint32_t)(127 + msb - 8);
    uint32_t mant = (msb > 23) ? (mag >> (msb - 23)) : (mag << (23 - msb));
    return sign | (exp << 23) | (mant & 0x007fffffu);
}

/* Convert IEEE-754 float32 bits to Q8 signed integer (clamped to [-32768..+32767] px),
 * pure integer math (zero .rodata). Returns 0 for NaN/Inf/huge sentinels. */
static inline int32_t fg_f32_bits_to_q8(uint32_t bits) {
    uint32_t exp_raw = (bits >> 23) & 0xffu;
    if (exp_raw == 0u || exp_raw == 0xffu)
        return 0;
    int exp = (int)exp_raw - 127;
    if (exp < -8 || exp > 12) /* < 1/256 px or > 4096 px (sentinel) */
        return 0;
    uint32_t mant = (bits & 0x007fffffu) | 0x00800000u;
    int shift = 23 - (exp + 8);
    uint32_t mag = (shift >= 0) ? (mant >> shift) : (mant << (-shift));
    return (bits & 0x80000000u) ? -(int32_t)mag : (int32_t)mag;
}

/* Auto-calibrate camera sensitivity directly from measured half-frame background MV
 * (mv_dx_q8, mv_dy_q8 in Q8 output px) vs right-stick deflection (rx, ry in -128..+127). */
static inline void fg_atw_update_calib(struct fg_pace_ctl *s,
                                       int32_t rx, int32_t ry,
                                       int32_t mv_dx_q8, int32_t mv_dy_q8) {
    int32_t adx = (mv_dx_q8 < 0) ? -mv_dx_q8 : mv_dx_q8;
    int32_t ady = (mv_dy_q8 < 0) ? -mv_dy_q8 : mv_dy_q8;
    if (adx > (3 * 256) && adx < (250 * 256) && (rx > 24 || rx < -24)) {
        int32_t est_x = fg_atw_clampi((int32_t)(((int64_t)mv_dx_q8 * 128) / rx),
                                      -120 * 256, 120 * 256);
        s->atw_sens_x_q8 = (s->atw_calib_n == 0u)
            ? est_x : ((s->atw_sens_x_q8 * 15 + est_x) / 16);
        s->atw_calib_n++;
    }
    if (ady > (3 * 256) && ady < (250 * 256) && (ry > 24 || ry < -24)) {
        int32_t est_y = fg_atw_clampi((int32_t)(((int64_t)mv_dy_q8 * 128) / ry),
                                      -90 * 256, 90 * 256);
        s->atw_sens_y_q8 = (s->atw_calib_y == 0u)
            ? est_y : ((s->atw_sens_y_q8 * 15 + est_y) / 16);
        s->atw_calib_y++;
    }
}

/* Compute background-only ATW nudge (IEEE-754 float32 bits) from the delta right-stick
 * input between the previous frame and live hardware pad state. */
static inline void fg_atw_compute_nudge_bits(const struct fg_pace_ctl *s,
                                             int32_t live_rx, int32_t live_ry,
                                             uint32_t *out_dx_bits, uint32_t *out_dy_bits) {
    int32_t dx_q8 = 0, dy_q8 = 0;
    if (s->atw_calib_n >= 8u) {
        int32_t drx = live_rx - s->game_rx;
        if (drx > 6 || drx < -6)
            dx_q8 = fg_atw_clampi((int32_t)(((int64_t)drx * s->atw_sens_x_q8) / 256),
                                  -24 * 256, 24 * 256);
    }
    if (s->atw_calib_y >= 8u) {
        int32_t dry = live_ry - s->game_ry;
        if (dry > 6 || dry < -6)
            dy_q8 = fg_atw_clampi((int32_t)(((int64_t)dry * s->atw_sens_y_q8) / 256),
                                  -18 * 256, 18 * 256);
    }
    *out_dx_bits = fg_q8_to_f32_bits(dx_q8);
    *out_dy_bits = fg_q8_to_f32_bits(dy_q8);
}
