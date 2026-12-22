/* lfc_host.c -- Host-side installer & telemetry for the low-framerate-compensation
 * runtime (lfc/lfc_runtime.c). */
#include "lfc_host.h"
#include "lfc_runtime.h"
#include "lfc_runtime_blob.h"
#include "build_profile.h"
#include "fg_host.h"
#include "patch_data.h"
#include "proc_io.h"
#include "vt_bridge.h"

#include <ps5/kernel.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>

uint64_t sceKernelGetTscFrequency(void);

/* What a GOT slot of the game points at, or 0 when it cannot be read. */
static uint64_t read_got(uint32_t pid, uint64_t slot) {
    uint64_t va = 0;
    return proc_read(pid, slot, (uint8_t *)&va, 8) ? 0 : va;
}

static int hook_got(uint32_t pid, uint64_t slot, uint64_t orig, uint64_t target) {
    uint64_t rb = 0;
    if (!proc_write(pid, slot, (const uint8_t *)&target, 8) &&
        !proc_read(pid, slot, (uint8_t *)&rb, 8) && rb == target)
        return 0;
    proc_write(pid, slot, (const uint8_t *)&orig, 8);
    return -1;
}

static uint32_t s_lfc_got_pid = 0u;
static uint32_t s_lfc_fst_got_rva = 0u;
static uint32_t s_lfc_sfr_got_rva = 0u;

static uint32_t scan_got_slot(uint32_t pid, uint64_t base,
                              uint32_t got_start, uint32_t got_end,
                              uint64_t target_fn) {
    uint64_t page[512];
    uint32_t off;
    size_t i;
    if (!target_fn)
        return 0u;
    for (off = got_start; off < got_end; off += (uint32_t)sizeof(page)) {
        if (proc_read(pid, base + off, (uint8_t *)page, (uint32_t)sizeof(page)))
            continue;
        for (i = 0; i < 512; i++) {
            if (page[i] == target_fn)
                return off + (uint32_t)(i * 8u);
        }
    }
    return 0u;
}

static int lfc_get_got_rvas(uint32_t pid, uint64_t base,
                            uint64_t fn_fst, uint64_t fn_sfr,
                            uint32_t *out_fst, uint32_t *out_sfr) {
    const struct vt_build_profile *prof = vt_profile_get();
    if (prof->vo_get_flip_status_got_rva && prof->vo_set_flip_rate_got_rva) {
        *out_fst = prof->vo_get_flip_status_got_rva;
        *out_sfr = prof->vo_set_flip_rate_got_rva;
        return 1;
    }
    if (s_lfc_got_pid == pid && s_lfc_fst_got_rva && s_lfc_sfr_got_rva) {
        *out_fst = s_lfc_fst_got_rva;
        *out_sfr = s_lfc_sfr_got_rva;
        return 1;
    }
    uint32_t fst = scan_got_slot(pid, base, prof->got_start_rva, prof->got_end_rva, fn_fst);
    uint32_t sfr = scan_got_slot(pid, base, prof->got_start_rva, prof->got_end_rva, fn_sfr);
    if (!fst || !sfr)
        return 0;
    s_lfc_got_pid = pid;
    s_lfc_fst_got_rva = fst;
    s_lfc_sfr_got_rva = sfr;
    *out_fst = fst;
    *out_sfr = sfr;
    return 1;
}

static int lfc_set_off(uint32_t pid, uint64_t base, uint32_t off) {
    const struct vt_build_profile *prof = vt_profile_get();
    return proc_write(pid, base + prof->lfc_rt_ctx_rva + offsetof(struct lfc_rt_ctx, off),
                      (const uint8_t *)&off, 4);
}

/* 1 when the game's sceVideoOutGetFlipStatus & SetFlipRate imports point at our
 * entry table (8 bytes apart; never true for stock libSceVideoOut.sprx). */
static int lfc_in_game(uint32_t pid, uint64_t base) {
    uint32_t fst_rva = 0u, sfr_rva = 0u;
    if (!lfc_get_got_rvas(pid, base, 0ull, 0ull, &fst_rva, &sfr_rva))
        return 0;
    uint64_t fst = read_got(pid, base + fst_rva);
    uint64_t sfr = read_got(pid, base + sfr_rva);
    return fst != 0ull && (fst & 7ull) == 0ull &&
           sfr == fst - LFC_ENTRY_GET_FLIP_STATUS + LFC_ENTRY_SET_FLIP_RATE;
}

int lfc_runtime_start(uint32_t pid, uint64_t base) {
    const struct vt_build_profile *prof = vt_profile_get();
    struct lfc_rt_ctx ctx;
    uint8_t blob[sizeof(LFC_RUNTIME_BLOB)];
    uint8_t cur_blob[sizeof(LFC_RUNTIME_BLOB)];
    uint32_t vo_h = 0, game_lock = 0, fst_got_rva = 0u, sfr_got_rva = 0u;
    size_t magic_off = (size_t)-1;
    uint64_t cur_fst, fg_cave, cave_va = 0ull;

    /* In the game already (switched off earlier, or put there by a previous load of
     * this payload): wake it. */
    if (lfc_in_game(pid, base))
        return !lfc_set_off(pid, base, 0u);

    memset(&ctx, 0, sizeof(ctx));
    ctx.game_flip_rate = ctx.held_rate = LFC_NO_RATE;
    ctx.tsc_freq = sceKernelGetTscFrequency();
    if (kernel_dynlib_handle((pid_t)pid, "libSceVideoOut.sprx", &vo_h) == 0 && vo_h != 0) {
        ctx.fn_get_flip_st = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutGetFlipStatus");
        ctx.fn_set_flip_rate = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutSetFlipRate");
    }
    if (!ctx.fn_get_flip_st || !ctx.fn_set_flip_rate) {
        logmsg("WARN", "lfc: sceVideoOutGetFlipStatus / SetFlipRate not found; not installed");
        return 0;
    }
    if (!lfc_get_got_rvas(pid, base, ctx.fn_get_flip_st, ctx.fn_set_flip_rate,
                          &fst_got_rva, &sfr_got_rva)) {
        logmsg("WARN", "lfc: VideoOut GOT slots not found in 0x%x..0x%x; not installed",
               prof->got_start_rva, prof->got_end_rva);
        return 0;
    }
    /* In a game started with FrameGen the flip status / flip rate imports may point
     * at that runtime's hooks: go in front of them and chain cleanly. */
    cur_fst = read_got(pid, base + fst_got_rva);
    ctx.fn_next_flip_rate = read_got(pid, base + sfr_got_rva);
    if ((cur_fst == 0ull && ctx.fn_next_flip_rate == 0ull) || kill((pid_t)pid, 0) != 0) {
        logmsg("INFO", "lfc: GTAVI exited before install (GOT unreadable); skipped");
        return 0;
    }
    fg_cave = fg_runtime_cave_va(pid, base);
    if ((cur_fst != ctx.fn_get_flip_st &&
         (!fg_cave || cur_fst != fg_cave + FG_ENTRY_GET_FLIP_STATUS)) ||
        (ctx.fn_next_flip_rate != ctx.fn_set_flip_rate &&
         (!fg_cave || ctx.fn_next_flip_rate != fg_cave + FG_ENTRY_SET_FLIP_RATE))) {
        logmsg("WARN", "lfc: flip status / flip rate imports are hooked by another tool (0x%llx, 0x%llx); "
               "not installed",
               (unsigned long long)cur_fst, (unsigned long long)ctx.fn_next_flip_rate);
        return 0;
    }
    if (cur_fst != ctx.fn_get_flip_st)
        ctx.fn_get_flip_st = cur_fst; /* chain into FrameGen's GetFlipStatus hook */

    memcpy(blob, LFC_RUNTIME_BLOB, sizeof(blob));
    if (patch_fg_blob_base(blob, sizeof(blob), base + prof->lfc_rt_ctx_rva, &magic_off) != 1 ||
        !find_clean_exec_cave(pid, base, blob, sizeof(blob), magic_off, &cave_va)) {
        logmsg("WARN", "lfc: no clean PF_X cave for the %u B blob",
               (unsigned)sizeof(blob));
        return 0;
    }
    /* The flip rate the game runs at is its frame-rate cap and the floor of the
     * runtime's selection. The hook only sees future requests: seed the current one. */
    if (!proc_read(pid, base + prof->g_applied_framelock_rva, (uint8_t *)&game_lock, 4) &&
        game_lock >= 1u && game_lock <= LFC_MAX_RATE + 1u)
        ctx.game_flip_rate = (int32_t)game_lock - 1;

    if (proc_write(pid, base + prof->lfc_rt_ctx_rva, (const uint8_t *)&ctx, (uint32_t)sizeof(ctx))) {
        logmsg("WARN", "lfc: writing runtime ctx failed");
        return 0;
    }
    /* Skip redundant proc_write onto a live cave when it already matches our blob. */
    if (proc_read(pid, cave_va, cur_blob, (uint32_t)sizeof(cur_blob)) ||
        region_clean_or_matches(cur_blob, blob, sizeof(blob)) != 1) {
        if (proc_write(pid, cave_va, blob, (uint32_t)sizeof(blob)) ||
            proc_read(pid, cave_va, cur_blob, (uint32_t)sizeof(cur_blob)) ||
            memcmp(cur_blob, blob, sizeof(blob))) {
            logmsg("WARN", "lfc: writing runtime blob failed (cave 0x%llx)",
                   (unsigned long long)cave_va);
            return 0;
        }
    }
    if (hook_got(pid, base + sfr_got_rva,
                 ctx.fn_next_flip_rate, cave_va + LFC_ENTRY_SET_FLIP_RATE)) {
        logmsg("WARN", "lfc: SetFlipRate GOT hook failed (cave 0x%llx)",
               (unsigned long long)cave_va);
        return 0;
    }
    if (hook_got(pid, base + fst_got_rva,
                 cur_fst, cave_va + LFC_ENTRY_GET_FLIP_STATUS)) {
        proc_write(pid, base + sfr_got_rva,
                   (const uint8_t *)&ctx.fn_next_flip_rate, 8);
        logmsg("WARN", "lfc: GetFlipStatus GOT hook failed; rolled back SetFlipRate (cave 0x%llx)",
               (unsigned long long)cave_va);
        return 0;
    }
    logmsg("OK", "lfc: runtime at cave 0x%llx (%u B), hooked sceVideoOutGetFlipStatus + SetFlipRate%s; "
           "game flip rate %d (-1 = not set yet)", (unsigned long long)cave_va, (unsigned)sizeof(blob),
           ctx.fn_next_flip_rate != ctx.fn_set_flip_rate ? " (in front of FrameGen)" : "",
           ctx.game_flip_rate);
    return 1;
}

void lfc_runtime_stop(uint32_t pid, uint64_t base) {
    if (lfc_in_game(pid, base))
        lfc_set_off(pid, base, 1u);
}

void wait_and_dump_lfc_runtime(uint32_t pid, uint64_t base) {
    const struct vt_build_profile *prof = vt_profile_get();
    struct lfc_rt_ctx ctx;
    unsigned t;

    memset(&ctx, 0, sizeof(ctx));
    for (t = 0; t < FG_RT_WAIT_TRIES * 2u && kill((pid_t)pid, 0) == 0; t++) {
        if (!proc_read(pid, base + prof->lfc_rt_ctx_rva, (uint8_t *)&ctx, (uint32_t)sizeof(ctx)) &&
            ctx.flips >= 900u)
            break;
        vt_bridge_poll((int)(FG_RT_WAIT_USEC / 1000u)); /* keeps the Web UI responsive */
    }
    logmsg(ctx.flips && !ctx.rate_rc ? "OK" : "WARN",
           "lfc: flip rate: game %d, held %d (-1 = none), %u changes (rc 0x%x) in %u flips",
           ctx.game_flip_rate, ctx.held_rate, ctx.rate_changes, (unsigned)ctx.rate_rc, ctx.flips);
}
