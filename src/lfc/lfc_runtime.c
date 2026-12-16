/* lfc_runtime.c -- position-independent low-framerate-compensation (LFC) runtime
 * injected into GTAVI's .text tail cave.
 *
 * Keeps the console's flip rate at the value that fits the game's frame time (the
 * policy and its reasons are in lfc_sched.h; this file is only plumbing). Nothing is
 * added to the frames themselves: no flips of our own, no copies, no thread.
 *
 * The game has a thread that sleeps on the flip event queue and asks for
 * sceVideoOutGetFlipStatus the moment a flip has happened. That call is hooked: it
 * hands us the timing of every frame and comes early enough for a rate change to
 * be free.
 *
 * Rules of the cave: no libc, no globals, and nothing in .rodata (PS5 .text is
 * execute-only). */
#include "lfc_runtime.h"

/* SceVideoOutFlipStatus: what sceVideoOutGetFlipStatus fills in. */
struct flip_status {
    uint64_t count;            /* flips shown so far            */
    uint64_t process_time_us;  /* when the newest one was shown */
    uint64_t tsc;              /* the same moment as a TSC      */
    int64_t  flip_arg;
    uint64_t submit_tsc;       /* when that flip was submitted  */
    uint64_t reserved0;
    int32_t  gc_queue_num;
    int32_t  flip_pending_num;
    int32_t  current_buffer;
    uint32_t reserved1;
};

typedef int32_t (*fn_get_flip_st_t)(int32_t, struct flip_status *);
typedef int32_t (*fn_set_flip_rate_t)(int32_t, int32_t);

#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)

__asm__(
    ".section .text.entry,\"ax\",@progbits\n"
    ".p2align 3\n"
    "lfc_entry_table:\n"
    "  jmp lfc_hook_get_flip_status\n"
    "  .p2align 3\n"
    "  jmp lfc_hook_set_flip_rate\n"
    "  .p2align 3\n"
    ".previous\n"
);

/* Same XOM-safe 64-bit base discovery as fg_runtime.c: the payload patches the
 * imm64 with eboot.bin's map base so this blob can run from any 64-bit PF_X cave. */
static __attribute__((noinline)) struct lfc_rt_ctx *lfc_ctx(void) {
    uintptr_t base;
    __asm__("movabsq $" FG_RT_BASE_MAGIC_ASM ", %0" : "=r"(base));
    return (struct lfc_rt_ctx *)(base + (uint64_t)LFC_RT_CTX_RVA);
}

/* The fields of the ctx that two threads of the game, or the game and the payload,
 * can touch at the same time are read and written through these. */
static inline int is_off(const struct lfc_rt_ctx *c) {
    return __atomic_load_n(&c->off, __ATOMIC_RELAXED) != 0u;
}

static inline int32_t get_game_rate(const struct lfc_rt_ctx *c) {
    return __atomic_load_n(&c->game_flip_rate, __ATOMIC_RELAXED);
}

static inline void set_game_rate(struct lfc_rt_ctx *c, int32_t rate) {
    __atomic_store_n(&c->game_flip_rate, rate, __ATOMIC_RELAXED);
}

static inline int32_t get_held_rate(const struct lfc_rt_ctx *c) {
    return __atomic_load_n(&c->held_rate, __ATOMIC_RELAXED);
}

static inline void set_held_rate(struct lfc_rt_ctx *c, int32_t rate) {
    __atomic_store_n(&c->held_rate, rate, __ATOMIC_RELAXED);
}

/* One caller at a time: 1 when it is ours, to be given back with unlock(). */
static inline int try_lock(struct lfc_rt_ctx *c) {
    return !__atomic_exchange_n(&c->busy, 1u, __ATOMIC_ACQUIRE);
}

static inline void unlock(struct lfc_rt_ctx *c) {
    __atomic_store_n(&c->busy, 0u, __ATOMIC_RELEASE);
}

/* The real sceVideoOutSetFlipRate. */
static inline fn_set_flip_rate_t console_set_rate(const struct lfc_rt_ctx *c) {
    return (fn_set_flip_rate_t)(uintptr_t)c->fn_set_flip_rate;
}

/* What the game's import pointed at before us: the same function, or the FrameGen
 * runtime's hook. */
static inline fn_set_flip_rate_t next_set_rate(const struct lfc_rt_ctx *c) {
    return (fn_set_flip_rate_t)(uintptr_t)c->fn_next_flip_rate;
}

/* How long the frame in `flip` waited between being submitted and being shown, or
 * LFC_WAIT_UNKNOWN. */
static inline uint32_t flip_wait_us(const struct lfc_rt_ctx *c, const struct flip_status *flip) {
    uint64_t ticks = flip->tsc - flip->submit_tsc;

    if (!c->tsc_freq || flip->tsc < flip->submit_tsc || ticks >= c->tsc_freq)
        return LFC_WAIT_UNKNOWN;
    return (uint32_t)(ticks * 1000000ull / c->tsc_freq);
}

/* Time from the previous flip to the one in `flip`, or 0 when the previous one is
 * not the one we saw last (0 starts the measurement over). */
static inline uint32_t flip_dt_us(const struct lfc_rt_ctx *c, const struct flip_status *flip) {
    uint64_t dt = flip->process_time_us - c->last_us;

    if (flip->count != c->last_count + 1u || dt >= LFC_STALL_US)
        return 0u;
    return (uint32_t)dt;
}

/* The flip rate to hold after the flip in `flip`, or LFC_NO_RATE to leave the game's
 * own. `game_rate` is the rate the game asked for, `old_rate` the one we hold now. */
static int32_t lfc_pick_rate(struct lfc_rt_ctx *c, const struct flip_status *flip,
                             int32_t game_rate, int32_t old_rate) {
    /* Switched off, or no usable rate from the game: without that there is no cap
     * to respect, so leave it alone. */
    if (game_rate < 0 || game_rate > (int32_t)LFC_MAX_RATE || is_off(c))
        return LFC_NO_RATE;

    /* Not holding a rate yet (LFC_NO_RATE is below every rate), or the game now asks
     * for a higher one than we hold: start from the game's rate. */
    if (old_rate < game_rate)
        lfc_rate_reset(&c->ctl, (uint32_t)game_rate);

    /* The game's rate is its frame-rate cap: the lowest rate the rule may pick. */
    return (int32_t)lfc_rate_step(&c->ctl, flip_dt_us(c, flip), flip_wait_us(c, flip),
                                  (uint32_t)game_rate);
}

/* Changes the rate in effect from `old_rate` to `new_rate`. Either can be
 * LFC_NO_RATE: no rate of ours, the game's own applies. */
static void lfc_apply_rate(struct lfc_rt_ctx *c, int32_t handle, int32_t game_rate,
                           int32_t old_rate, int32_t new_rate) {
    /* Recorded first: the other hook has to keep the new rate if the game sets its
     * own right now. */
    set_held_rate(c, new_rate);
    c->rate_changes++;

    if (new_rate == LFC_NO_RATE) {
        /* Switched off: the game's rate goes back in, through whatever had the
         * import before us (FrameGen's hook, if that is in the game). */
        c->rate_rc = next_set_rate(c)(handle, game_rate);
        return;
    }

    /* Our own rates go straight to the console. */
    c->rate_rc = console_set_rate(c)(handle, new_rate);
    if (c->rate_rc != 0) {
        /* Refused: the console is still at the old rate, carry on from it. */
        set_held_rate(c, old_rate);
        if (old_rate != LFC_NO_RATE)
            lfc_rate_reset(&c->ctl, (uint32_t)old_rate);
    }
}

/* A new flip is on screen: pick the rate for the frames after it and, if that is
 * not the rate in effect, change it. */
static void lfc_on_flip(struct lfc_rt_ctx *c, int32_t handle, const struct flip_status *flip) {
    int32_t game_rate = get_game_rate(c);
    int32_t old_rate = get_held_rate(c);
    int32_t new_rate = lfc_pick_rate(c, flip, game_rate, old_rate);

    c->last_count = flip->count;
    c->last_us = flip->process_time_us;
    c->flips++;
    if (new_rate != old_rate)
        lfc_apply_rate(c, handle, game_rate, old_rate, new_rate);
}

/* sceVideoOutGetFlipStatus(handle, status) from the game: its flip-event thread
 * calls this right after every flip (and a loop that drains the flip queue polls
 * it while buffers are re-registered). The game gets the original's answer. */
__attribute__((used, visibility("hidden")))
int32_t lfc_hook_get_flip_status(int32_t handle, struct flip_status *flip) {
    struct lfc_rt_ctx *c = lfc_ctx();
    int32_t rc = ((fn_get_flip_st_t)(uintptr_t)c->fn_get_flip_st)(handle, flip);

    /* One caller at a time, and every flip only once. */
    if (rc == 0 && try_lock(c)) {
        if (flip->count != c->last_count)
            lfc_on_flip(c, handle, flip);
        unlock(c);
    }
    return rc;
}

/* sceVideoOutSetFlipRate(handle, rate) from the game: remember what it asked for
 * (the floor of our selection) and do not let it undo a higher rate we hold. While
 * we hold none (switched off, or no flip seen yet) the call goes on unchanged. */
__attribute__((used, visibility("hidden")))
int32_t lfc_hook_set_flip_rate(int32_t handle, int32_t rate) {
    struct lfc_rt_ctx *c = lfc_ctx();
    int32_t held = get_held_rate(c);

    if (rate > 2)
        rate = 1; /* PS5 sceVideoOutSetFlipRate rejects rate>=3 (120 Hz + 30 FPS crash) */
    set_game_rate(c, rate);
    if (held < 0 || is_off(c))
        return next_set_rate(c)(handle, rate);
    return console_set_rate(c)(handle, held > rate ? held : rate);
}
