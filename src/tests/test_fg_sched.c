/* Host self-check for fg_sched.h: cc -Wall -Wextra -Werror -I../fg test_fg_sched.c && ./a.out */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "fg_sched.h"

int main(void) {
    struct fg_pace_ctl ctl;
    uint64_t t = 1000000ull;
    unsigned i;

    assert(fg_sched_median3(1u, 2u, 3u) == 2u && fg_sched_median3(3u, 1u, 2u) == 2u &&
           fg_sched_median3(2u, 3u, 1u) == 2u && fg_sched_median3(5u, 5u, 1u) == 5u);

    /* TSC wait conversion at 3.5 GHz (tsc_khz = 3500000): 70M ticks == 20000 us. */
    assert(fg_sched_wait_us(100000000ull + 70000000ull, 100000000ull, 3500000u) == 20000u);
    assert(fg_sched_wait_us(100ull, 200ull, 3500000u) == FG_SCHED_WAIT_UNKNOWN);
    assert(fg_sched_wait_us(100ull, 100ull, 0u) == FG_SCHED_WAIT_UNKNOWN);

    /* Steady 40 FPS (25.0 ms): after 3 intervals (4 real flips), paced_frame_us == 25000. */
    fg_sched_reset(&ctl);
    for (i = 0; i < 6; i++) {
        t += 25000ull;
        fg_sched_on_real_flip(&ctl, t, 100u);
    }
    assert(ctl.real_flips == 6u && ctl.paced_frame_us == 25000u);
    assert(fg_sched_select_frame_us(25000u, ctl.paced_frame_us, 25000u, 0) == 25000u);

    /* Single 80 ms hitch must NOT move the 3-frame median off 25.0 ms. */
    t += 80000ull;
    fg_sched_on_real_flip(&ctl, t, 100u);
    assert(ctl.paced_frame_us == 25000u);
    t += 25000ull;
    fg_sched_on_real_flip(&ctl, t, 100u);
    assert(ctl.paced_frame_us == 25000u);

    /* Sustained dip from 40 FPS to 34 FPS (29.4 ms): shifts smoothly in 2-3 frames
     * so buf[2] midpoint tracks 14.7 ms on 120 Hz VRR. */
    for (i = 0; i < 4; i++) {
        t += 29400ull;
        fg_sched_on_real_flip(&ctl, t, 50u);
    }
    assert(ctl.paced_frame_us == 29400u);
    assert(fg_sched_select_frame_us(25000u, ctl.paced_frame_us, 25000u, 0) == 29400u);
    /* 60 Hz TV mode must stay locked to base_frame_us (33367 us). */
    assert(fg_sched_select_frame_us(33367u, ctl.paced_frame_us, 29400u, 1) == 33367u);

    /* Wait-compensated render time: display alternates 33.0 / 21.0 ms due to a 6.0 ms
     * VBlank wait on every odd frame, while true render time is a steady 27.0 ms. */
    fg_sched_reset(&ctl);
    t = 5000000ull;
    fg_sched_on_real_flip(&ctl, t, 100u);
    for (i = 0; i < 10; i++) {
        uint32_t dt = (i & 1u) ? 21000u : 33000u;
        uint32_t w  = (i & 1u) ? 100u : 6100u;
        t += dt;
        fg_sched_on_real_flip(&ctl, t, w);
    }
    assert(ctl.paced_frame_us == 27000u);

    /* Stall (>= 250 ms) resets history cleanly and falls back to avg_dt_us until 3 new flips. */
    t += 400000ull;
    assert(fg_sched_on_real_flip(&ctl, t, 100u) == 0u);
    assert(ctl.paced_frame_us == 0u);
    assert(fg_sched_select_frame_us(25000u, ctl.paced_frame_us, 28000u, 0) == 28000u);
    for (i = 0; i < 3; i++) {
        t += 26000ull;
        fg_sched_on_real_flip(&ctl, t, 100u);
    }
    assert(ctl.paced_frame_us == 26000u);

    /* Clamping bounds: never below 12.5 ms or above 45.0 ms. */
    for (i = 0; i < 4; i++) {
        t += 8000ull;
        fg_sched_on_real_flip(&ctl, t, 100u);
    }
    assert(ctl.paced_frame_us == FG_SCHED_MIN_FRAME_US);
    for (i = 0; i < 4; i++) {
        t += 60000ull;
        fg_sched_on_real_flip(&ctl, t, 100u);
    }
    assert(ctl.paced_frame_us == FG_SCHED_MAX_FRAME_US);

    /* ATW auto-calibration & delta right-stick nudge (pure integer Q8, XOM-safe): */
    fg_sched_reset(&ctl);
    {
        uint32_t dx_bits = 0u, dy_bits = 0u;
        /* Q8 <-> IEEE-754 float32 round-trip checks */
        assert(fg_q8_to_f32_bits(0) == 0u);
        assert(fg_q8_to_f32_bits(256) == 0x3f800000u);      /* +1.0f */
        assert(fg_q8_to_f32_bits(-2560) == 0xc1200000u);    /* -10.0f */
        assert(fg_f32_bits_to_q8(0xc1a00000u) == -20 * 256);/* -20.0f */
        assert(fg_f32_bits_to_q8(0xc61c4000u) == 0);        /* -10000 sentinel -> 0 */

        /* Before 8 calibration samples, ATW nudge must be 0. */
        fg_atw_compute_nudge_bits(&ctl, 100, 0, &dx_bits, &dy_bits);
        assert(dx_bits == 0u && dy_bits == 0u);
        /* Feed 12 steady right-stick pans: rx=+64 (0.5 stick) -> mv_dx=-20 px => sens_x ~ -40 px. */
        for (i = 0; i < 12; i++)
            fg_atw_update_calib(&ctl, 64, 0, -20 * 256, 0);
        assert(ctl.atw_calib_n >= 8u && ctl.atw_sens_x_q8 == -40 * 256);
        ctl.game_rx = 0;
        ctl.game_ry = 0;
        /* Live right-stick jumps to +64 (delta +0.5): nudge = 64 * (-40*256) / 256 = -10.0 px. */
        fg_atw_compute_nudge_bits(&ctl, 64, 0, &dx_bits, &dy_bits);
        assert(dx_bits == 0xc1200000u && dy_bits == 0u);
        /* Within deadzone (|drx| <= 6): nudge stays 0. */
        fg_atw_compute_nudge_bits(&ctl, 4, -3, &dx_bits, &dy_bits);
        assert(dx_bits == 0u && dy_bits == 0u);
        /* Vertical-only calibration must work independently of X axis. */
        fg_sched_reset(&ctl);
        for (i = 0; i < 12; i++)
            fg_atw_update_calib(&ctl, 0, 64, 0, -16 * 256);
        assert(ctl.atw_calib_n == 0u && ctl.atw_calib_y >= 8u && ctl.atw_sens_y_q8 == -32 * 256);
        ctl.game_rx = 0;
        ctl.game_ry = 0;
        fg_atw_compute_nudge_bits(&ctl, 64, 64, &dx_bits, &dy_bits);
        assert(dx_bits == 0u && dy_bits == 0xc1000000u); /* -8.0 px */
    }

    puts("all FG pacing scheduler checks passed");
    return 0;
}
