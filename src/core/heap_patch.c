/* heap_patch.c -- Main pool, Pro/Base high-res heap expansion & 181-cycle weather fix. */
#include "heap_patch.h"
#include "offsets.h"
#include "patch_data.h"
#include "proc_io.h"

#include <stdlib.h>
#include <string.h>

static enum heap_op_state s_heap_state = HEAP_OP_IDLE;

enum heap_op_state heap_last_op_state(void) { return s_heap_state; }
void heap_reset_op_state(void) { s_heap_state = HEAP_OP_IDLE; }

static int heap_write_verify(uint32_t pid, uint64_t addr, const uint8_t *data, uint32_t len) {
    uint8_t rb[16];
    if (len > sizeof(rb))
        return 0;
    if (proc_write(pid, addr, data, len) || proc_read(pid, addr, rb, len))
        return 0;
    return memcmp(rb, data, len) == 0;
}

int verify_main_pool(uint32_t pid, uint64_t base, const char *tag) {
    uint8_t q[8];
    unsigned i;
    for (i = 0; i < 10; i++) {
        uint64_t v;
        if (proc_read(pid, base + POOL_RVAS[i], q, 8))
            return 0;
        memcpy(&v, q, 8);
        if (v != POOL_STOCK) {
            logmsg("WARN", "%s: main pool site %u does not match the supported build", tag, i);
            return 0;
        }
    }
    return 1;
}

int write_main_pool(uint32_t pid, uint64_t base, uint64_t pool_new, const char *tag) {
    uint8_t orig[10][8];
    uint8_t q[8];
    unsigned i, j;
    if (s_heap_state == HEAP_OP_FAILED_RECOVERY) {
        logmsg("WARN", "%s: blocked due to prior FAILED_RECOVERY", tag);
        return 0;
    }
    for (i = 0; i < 10; i++) {
        if (proc_read(pid, base + POOL_RVAS[i], orig[i], 8)) {
            logmsg("WARN", "%s: main pool pre-read %u failed", tag, i);
            return 0;
        }
    }
    s_heap_state = HEAP_OP_PREPARED;
    memcpy(q, &pool_new, 8);
    s_heap_state = HEAP_OP_APPLYING;
    for (i = 0; i < 10; i++) {
        if (!heap_write_verify(pid, base + POOL_RVAS[i], q, 8)) {
            int rb_ok = 1;
            s_heap_state = HEAP_OP_ROLLBACK;
            logmsg("WARN", "%s: main pool write %u failed (rolling back %u slot(s))", tag, i, i + 1u);
            for (j = 0; j <= i; j++) {
                if (!heap_write_verify(pid, base + POOL_RVAS[j], orig[j], 8))
                    rb_ok = 0;
            }
            if (!rb_ok) {
                s_heap_state = HEAP_OP_FAILED_RECOVERY;
                logmsg("WARN", "%s: FAILED_RECOVERY (main pool rollback readback mismatch)", tag);
            }
            return 0;
        }
    }
    s_heap_state = HEAP_OP_COMMITTED;
    return 1;
}

/* Raise the transient render heap and shrink the main pool by the same amount.
 * Must run before GTAVI creates the heap (process frozen right after it appears).
 * Returns 1 if the heap is (now) large enough for g_res_w x g_res_h, 0 otherwise. */
int apply_highres_heap(uint32_t pid, uint64_t base, uint32_t heap_pages, uint32_t fg_enabled) {
    static const uint8_t heap_stock[9] = { 0x50,0x35,0x00,0x00, 0xbb,0x80,0x2d,0x00,0x00 };
    uint8_t cur[9], q[8], imm[4];
    uint64_t heap_now = 0, extra, pool_new;
    unsigned i;
    int relocate;

    if (!heap_pages)
        return 1;
    if (proc_read(pid, base + HEAP_SIZE_G_RVA, q, 8))
        return 0;
    memcpy(&heap_now, q, 8);
    if (heap_now) {
        logmsg("WARN", "render heap already created (%llu pages): too late to enlarge it",
               (unsigned long long)heap_now);
        return heap_now >= heap_pages;
    }
    if (proc_read(pid, base + HEAP_PAGES_RVA, cur, 9) || memcmp(cur, heap_stock, 9)) {
        logmsg("WARN", "heap size site does not match the supported build");
        return 0;
    }
    if (!verify_main_pool(pid, base, "pro_highres"))
        return 0;
    relocate = heap_pages > HEAP_PAGES_ARRAY;
    if (relocate) {
        static const uint8_t lea1[7] = { 0x4c,0x8d,0x3d,0xcb,0x23,0x5c,0x0a };
        static const uint8_t lea2[7] = { 0x48,0x8d,0x0d,0x66,0x0e,0xea,0x05 };
        uint64_t h2 = 0;
        uint8_t *zero;
        int clean = 0;
        if (proc_read(pid, base + LEA1_RVA, cur, 7) || memcmp(cur, lea1, 7) ||
            proc_read(pid, base + LEA2_RVA, cur, 7) || memcmp(cur, lea2, 7) ||
            proc_read(pid, base + HEAP2_RVA, q, 8)) {
            logmsg("WARN", "page array / heap 2 sites do not match the supported build");
            return 0;
        }
        memcpy(&h2, q, 8);
        if (h2 != HEAP2_STOCK) {
            logmsg("WARN", "heap 2 size is not stock");
            return 0;
        }
        zero = malloc((size_t)heap_pages * 8u);
        if (zero && !proc_read(pid, base + NEW_ARRAY_RVA, zero, heap_pages * 8u)) {
            clean = 1;
            for (i = 0; i < heap_pages * 8u; i++)
                if (zero[i]) { clean = 0; break; }
        }
        free(zero);
        if (!clean) {
            logmsg("WARN", "new page array region is not free");
            return 0;
        }
    }

    extra = (uint64_t)(heap_pages - HEAP_PAGES_STOCK) * 0x10000u + (relocate ? HEAP2_ADD : 0u) +
            (fg_enabled ? 0x04000000ull : 0ull);
    pool_new = POOL_STOCK - ((extra + 0x1fffffu) & ~(uint64_t)0x1fffffu);
    /* Order keeps every partial failure safe; roll back all prior writes on error. */
    if (!write_main_pool(pid, base, pool_new, "pro_highres"))
        return 0; /* heap left stock: the game still boots at stock size */
    if (relocate) {
        static const uint32_t lea_rva[2] = { LEA1_RVA, LEA2_RVA };
        static const uint8_t lea_orig[2][4] = {
            { 0xcb,0x23,0x5c,0x0a },
            { 0x66,0x0e,0xea,0x05 }
        };
        uint64_t h2 = HEAP2_STOCK + HEAP2_ADD;
        uint64_t h2_stock = HEAP2_STOCK;
        for (i = 0; i < 2; i++) {
            put32le(imm, (uint32_t)((int32_t)NEW_ARRAY_RVA - (int32_t)(lea_rva[i] + 7u)));
            if (!heap_write_verify(pid, base + lea_rva[i] + 3u, imm, 4)) {
                unsigned j;
                int rb_ok = 1;
                s_heap_state = HEAP_OP_ROLLBACK;
                logmsg("WARN", "page array lea %u write failed (rolling back)", i);
                for (j = 0; j < i; j++)
                    if (!heap_write_verify(pid, base + lea_rva[j] + 3u, lea_orig[j], 4))
                        rb_ok = 0;
                if (!write_main_pool(pid, base, POOL_STOCK, "pro_highres_rb"))
                    rb_ok = 0;
                if (!rb_ok) {
                    s_heap_state = HEAP_OP_FAILED_RECOVERY;
                    logmsg("WARN", "pro_highres: FAILED_RECOVERY during lea rollback");
                }
                return 0;
            }
        }
        memcpy(q, &h2, 8);
        if (!heap_write_verify(pid, base + HEAP2_RVA, q, 8)) {
            int rb_ok = 1;
            s_heap_state = HEAP_OP_ROLLBACK;
            logmsg("WARN", "heap 2 write failed (rolling back)");
            if (!heap_write_verify(pid, base + lea_rva[0] + 3u, lea_orig[0], 4)) rb_ok = 0;
            if (!heap_write_verify(pid, base + lea_rva[1] + 3u, lea_orig[1], 4)) rb_ok = 0;
            if (!write_main_pool(pid, base, POOL_STOCK, "pro_highres_rb")) rb_ok = 0;
            if (!rb_ok) {
                s_heap_state = HEAP_OP_FAILED_RECOVERY;
                logmsg("WARN", "pro_highres: FAILED_RECOVERY during heap 2 rollback");
            }
            return 0;
        }
        logmsg("OK", "page array moved, heap 2 %llu -> %llu MB",
               (unsigned long long)(HEAP2_STOCK >> 20), (unsigned long long)(h2 >> 20));
        put32le(imm, heap_pages);
        if (!heap_write_verify(pid, base + HEAP_PAGES_RVA, imm, 4)) {
            int rb_ok = 1;
            s_heap_state = HEAP_OP_ROLLBACK;
            logmsg("WARN", "heap size write failed (rolling back)");
            memcpy(q, &h2_stock, 8);
            if (!heap_write_verify(pid, base + HEAP2_RVA, q, 8)) rb_ok = 0;
            if (!heap_write_verify(pid, base + lea_rva[0] + 3u, lea_orig[0], 4)) rb_ok = 0;
            if (!heap_write_verify(pid, base + lea_rva[1] + 3u, lea_orig[1], 4)) rb_ok = 0;
            if (!write_main_pool(pid, base, POOL_STOCK, "pro_highres_rb")) rb_ok = 0;
            if (!rb_ok) {
                s_heap_state = HEAP_OP_FAILED_RECOVERY;
                logmsg("WARN", "pro_highres: FAILED_RECOVERY during heap size rollback");
            }
            return 0;
        }
    } else {
        put32le(imm, heap_pages);
        if (!heap_write_verify(pid, base + HEAP_PAGES_RVA, imm, 4)) {
            s_heap_state = HEAP_OP_ROLLBACK;
            logmsg("WARN", "heap size write failed (rolling back)");
            if (!write_main_pool(pid, base, POOL_STOCK, "pro_highres_rb")) {
                s_heap_state = HEAP_OP_FAILED_RECOVERY;
                logmsg("WARN", "pro_highres: FAILED_RECOVERY during pool rollback");
            }
            return 0;
        }
    }
    s_heap_state = HEAP_OP_COMMITTED;
    logmsg("OK", "render heap %u -> %u MB, main pool %llu -> %llu MB",
           HEAP_PAGES_STOCK / 16u, heap_pages / 16u,
           (unsigned long long)(POOL_STOCK >> 20), (unsigned long long)(pool_new >> 20));
    return 1;
}

/* Experimental Base PS5 dynamic heap expansion (base_highres=1):
 *   res_pct <= 75: transient 728 -> 896 MB (+168 MB), heap 2 2718 -> 2974 MB (+256 MB)
 *   res_pct >  75: transient 728 -> 1024 MB (+296 MB), heap 2 2718 -> 3230 MB (+512 MB)
 * Both fit the stock 0x4000 page pointer array without relocation, shrinking the shared
 * main pool by the exact same total. */
int apply_base_highres_heap(uint32_t pid, uint64_t base, uint32_t base_highres,
                            uint32_t res_pct, uint32_t fg_enabled) {
    static const uint8_t heap_stock[9] = { 0x50,0x35,0x00,0x00, 0xbb,0x80,0x2d,0x00,0x00 };
    uint8_t cur[9], q[8], imm[4];
    uint64_t heap_now = 0, h2 = 0, extra, pool_new;
    uint32_t target_pages = (res_pct > 75u) ? BASE_HEAP_PAGES_HI : BASE_HEAP_PAGES_MED;
    uint64_t heap2_add = (res_pct > 75u) ? BASE_HEAP2_ADD_HI : BASE_HEAP2_ADD_MED;

    if (!base_highres)
        return 1;
    if (fg_enabled) {
        logmsg("WARN", "base_highres: incompatible with FrameGen (64 MB buffer); skipping heap expansion");
        return 0;
    }
    if (proc_read(pid, base + HEAP_SIZE_G_RVA, q, 8))
        return 0;
    memcpy(&heap_now, q, 8);
    if (heap_now) {
        logmsg("WARN", "base_highres: render heap already created (%llu pages): too late",
               (unsigned long long)heap_now);
        return heap_now >= target_pages;
    }
    if (proc_read(pid, base + HEAP_PAGES_RVA, cur, 9) || memcmp(cur, heap_stock, 9)) {
        logmsg("WARN", "base_highres: heap size site does not match the supported build");
        return 0;
    }
    if (proc_read(pid, base + BASE_HEAP2_RVA, q, 8))
        return 0;
    memcpy(&h2, q, 8);
    if (h2 != BASE_HEAP2_STOCK) {
        logmsg("WARN", "base_highres: base heap 2 size is not stock");
        return 0;
    }
    if (!verify_main_pool(pid, base, "base_highres"))
        return 0;

    extra = (uint64_t)(target_pages - BASE_HEAP_PAGES_STOCK) * 0x10000u + heap2_add +
            0ull;
    pool_new = POOL_STOCK - ((extra + 0x1fffffu) & ~(uint64_t)0x1fffffu);
    /* Shrink pool first, grow heaps last; roll back all prior writes on error. */
    if (!write_main_pool(pid, base, pool_new, "base_highres"))
        return 0;
    h2 = BASE_HEAP2_STOCK + heap2_add;
    memcpy(q, &h2, 8);
    if (!heap_write_verify(pid, base + BASE_HEAP2_RVA, q, 8)) {
        s_heap_state = HEAP_OP_ROLLBACK;
        logmsg("WARN", "base_highres: base heap 2 write failed (rolling back)");
        if (!write_main_pool(pid, base, POOL_STOCK, "base_highres_rb")) {
            s_heap_state = HEAP_OP_FAILED_RECOVERY;
            logmsg("WARN", "base_highres: FAILED_RECOVERY during pool rollback");
        }
        return 0;
    }
    put32le(imm, target_pages);
    if (!heap_write_verify(pid, base + BASE_HEAP_PAGES_RVA, imm, 4)) {
        uint64_t h2_stock = BASE_HEAP2_STOCK;
        int rb_ok = 1;
        s_heap_state = HEAP_OP_ROLLBACK;
        logmsg("WARN", "base_highres: base transient heap write failed (rolling back)");
        memcpy(q, &h2_stock, 8);
        if (!heap_write_verify(pid, base + BASE_HEAP2_RVA, q, 8)) rb_ok = 0;
        if (!write_main_pool(pid, base, POOL_STOCK, "base_highres_rb")) rb_ok = 0;
        if (!rb_ok) {
            s_heap_state = HEAP_OP_FAILED_RECOVERY;
            logmsg("WARN", "base_highres: FAILED_RECOVERY during transient heap rollback");
        }
        return 0;
    }
    s_heap_state = HEAP_OP_COMMITTED;
    logmsg("OK", "base_highres: transient %u -> %u MB, heap 2 %llu -> %llu MB, main pool %llu -> %llu MB",
           BASE_HEAP_PAGES_STOCK / 16u, target_pages / 16u,
           (unsigned long long)(BASE_HEAP2_STOCK >> 20), (unsigned long long)(h2 >> 20),
           (unsigned long long)(POOL_STOCK >> 20), (unsigned long long)(pool_new >> 20));
    return 1;
}

/* Chapter-aware hybrid weather controller (RVAs centralized in offsets.h):
 *   Cave @ WFIX_CAVE_RVA (72 B) + jmp @ WFIX_SITE_RVA (7 B).
 *   Mailbox @ WFIX_MAILBOX_RVA: { uint32_t pending, set_hash, cycle_hash }.
 *   When pending != 0, game thread locks 0xe6b6f10, calls 0x53bacd0(set, cyc), unlocks. */

static uint32_t s_weather_hook_pid = 0;

int apply_weather_cycle_fix(uint32_t pid, uint64_t base, int *already) {
    static const uint8_t cave72[72] = {
        0x83,0x3d,0x89,0xc9,0x85,0x05,0x00,             /* cmp dword [0xe7c7f00], 0 */
        0x74,0x33,                                       /* je .done (0x8f6b5ac)     */
        0xc7,0x05,0x7d,0xc9,0x85,0x05,0x00,0x00,0x00,0x00, /* mov dword [0xe7c7f00], 0 */
        0x48,0x8d,0x3d,0x86,0xb9,0x74,0x05,             /* lea rdi, [0xe6b6f10]     */
        0xe8,0xc1,0x5a,0x09,0xf7,                        /* call 0x1050 (lock)       */
        0x8b,0x3d,0x6f,0xc9,0x85,0x05,                   /* mov edi, [0xe7c7f04]     */
        0x8b,0x35,0x6d,0xc9,0x85,0x05,                   /* mov esi, [0xe7c7f08]     */
        0xe8,0x30,0xf7,0x44,0xfc,                        /* call 0x53bacd0           */
        0x48,0x8d,0x3d,0x69,0xb9,0x74,0x05,             /* lea rdi, [0xe6b6f10]     */
        0xe8,0x54,0x5a,0x09,0xf7,                        /* call 0x1000 (unlock)     */
        0x83,0x3d,0x4d,0x6e,0x06,0x02,0x00,             /* cmp dword [0xafd2400], 0 */
        0xe9,0x74,0x09,0x5b,0xf8                         /* jmp 0x151bf2c            */
    };
    static const uint8_t orig7[7]  = { 0x83,0x3d,0xd4,0x64,0xab,0x09,0x00 };
    static const uint8_t patch7[7] = { 0xe9,0x46,0xf6,0xa4,0x07,0xcc,0xcc };
    uint8_t cur7[7], cur_cave[72], zeros[12];

    if (s_weather_hook_pid == pid)
        s_weather_hook_pid = 0;

    if (proc_read(pid, base + WFIX_SITE_RVA, cur7, sizeof(cur7)))
        return 0;
    if (!memcmp(cur7, patch7, sizeof(patch7))) {
        if (!proc_read(pid, base + WFIX_CAVE_RVA, cur_cave, sizeof(cur_cave)) &&
            !memcmp(cur_cave, cave72, sizeof(cave72))) {
            s_weather_hook_pid = pid;
            if (already) *already = 1;
            return 1;
        }
    }
    if (memcmp(cur7, orig7, sizeof(orig7))) {
        logmsg("WARN", "weather_fix: bytes at 0x151bf25 do not match stock");
        return 0;
    }
    if (proc_read(pid, base + WFIX_CAVE_RVA, cur_cave, sizeof(cur_cave)) ||
        region_clean_or_matches(cur_cave, cave72, sizeof(cave72)) < 0) {
        logmsg("WARN", "weather_fix: cave 0x%x busy (another patch active), skipping",
               WFIX_CAVE_RVA);
        return 0;
    }
    memset(zeros, 0, sizeof(zeros));
    if (proc_write(pid, base + WFIX_MAILBOX_RVA, zeros, sizeof(zeros)) ||
        proc_write(pid, base + WFIX_CAVE_RVA, cave72, sizeof(cave72)) ||
        proc_write(pid, base + WFIX_SITE_RVA, patch7, sizeof(patch7)) ||
        proc_read(pid, base + WFIX_SITE_RVA, cur7, sizeof(cur7)) ||
        memcmp(cur7, patch7, sizeof(patch7))) {
        logmsg("WARN", "weather_fix: mailbox hook write/verify failed");
        return 0;
    }
    s_weather_hook_pid = pid;
    logmsg("OK", "weather_fix: hybrid chapter hook installed at 0x%llx (cave 0x%llx, 72 B)",
           (unsigned long long)(base + WFIX_SITE_RVA),
           (unsigned long long)(base + WFIX_CAVE_RVA));
    return 1;
}

static int wfix_has_flag(uint32_t pid, uint64_t table, uint32_t mask, uint32_t key) {
    uint32_t idx = key & mask;
    for (uint32_t step = 0; step < 64u; step++) {
        uint32_t entry_key = 0;
        if (proc_read(pid, table + (uint64_t)idx * 12u, (uint8_t *)&entry_key, 4u))
            return 0;
        if (entry_key == 0u) return 0;
        if (entry_key == key) return 1;
        idx = (idx + 1u) & mask;
    }
    return 0;
}

void weather_chapter_tick(uint32_t pid, uint64_t base, uint32_t mode) {
    static uint32_t s_ticks = 0;
    static uint32_t s_cooldown = 0;
    static uint32_t s_last_pid = 0;
    static uint32_t s_last_mode = 0;
    static uint32_t s_last_cyc = 0;
    static uint32_t s_retries = 0;
    if (pid == 0u || pid != s_weather_hook_pid)
        return; /* never touch WFIX_MAILBOX_RVA unless our hook owns 0x151bf25 */
    if (pid != s_last_pid) {
        s_last_pid = pid;
        s_last_mode = 0;
        s_last_cyc = 0;
        s_retries = 0;
        s_ticks = 0;
        s_cooldown = 0;
    }
    if (mode != s_last_mode) {
        s_last_mode = mode;
        s_last_cyc = 0;
        s_retries = 0;
        s_cooldown = 0;
    }
    if (mode == 0u || mode > 5u) return;
    if (++s_ticks < 20u) return; /* ~1 Hz (called every 50 ms) */
    s_ticks = 0;
    if (s_cooldown > 0u) {
        s_cooldown--;
        return;
    }

    /* Respect mission / script weather overrides */
    uint8_t ovr_flag = 0;
    int32_t force_w = -1, script_w = -1;
    if (proc_read(pid, base + 0xd796d50u, &ovr_flag, 1u) || ovr_flag != 0u) return;
    if (proc_read(pid, base + 0xd796d68u, (uint8_t *)&force_w, 4u) || force_w != -1) return;
    if (proc_read(pid, base + 0xd796d4cu, (uint8_t *)&script_w, 4u) || script_w >= 0) return;

    uint32_t target_set = 0u, target_cyc = 0u;
    const char *label = "unknown";

    if (mode == 1u) {
        /* Auto: detect highest completed/active story chapter */
        uint32_t cap = 0u;
        uint64_t table = 0u;
        if (proc_read(pid, base + 0xc3546b8u, (uint8_t *)&cap, 4u) || cap == 0u || cap > 65536u)
            return;
        if (proc_read(pid, base + 0xc3546c0u, (uint8_t *)&table, 8u) || table == 0u)
            return;
        uint32_t mask = cap - 1u;
        static const struct { uint32_t flag, set_h, cyc_h; const char *name; } chaps[5] = {
            { 0x98175b29u, 0x6c51f409u, 0xb0f34e0cu, "Auto/Autumn" },
            { 0x47b03a5cu, 0x91f6d955u, 0xe402eeeau, "Auto/Summer" },
            { 0x35c1167eu, 0x6a4fdbc9u, 0x6f9d6d8au, "Auto/Spring" },
            { 0x63f7f2ebu, 0x6a4fdbc9u, 0x011cfbc6u, "Auto/Ch2"    },
            { 0x01612dbbu, 0x3eac282au, 0xd74c17e3u, "Auto/Winter" },
        };
        for (int i = 0; i < 5; i++) {
            if (wfix_has_flag(pid, table, mask, chaps[i].flag)) {
                target_set = chaps[i].set_h;
                target_cyc = chaps[i].cyc_h;
                label = chaps[i].name;
                break;
            }
        }
        if (target_cyc == 0u) return;
    } else {
        static const struct { uint32_t set_h, cyc_h; const char *name; } seasons[4] = {
            { 0x3eac282au, 0xd74c17e3u, "Fog" },
            { 0x6a4fdbc9u, 0x6f9d6d8au, "Rain" },
            { 0x91f6d955u, 0xe402eeeau, "Sunny" },
            { 0x6c51f409u, 0xb0f34e0cu, "Storm" },
        };
        target_set = seasons[mode - 2u].set_h;
        target_cyc = seasons[mode - 2u].cyc_h;
        label = seasons[mode - 2u].name;
    }

    /* Read active cycle hash from 0xd7970b8 */
    uint32_t idx0 = 0u, idx1 = 0u;
    uint16_t cnt0 = 0u, cnt1 = 0u;
    uint64_t arr0 = 0u, arr1 = 0u;
    if (!proc_read(pid, base + 0xd7970c8u, (uint8_t *)&idx0, 4u) &&
        !proc_read(pid, base + 0xd7970c0u, (uint8_t *)&cnt0, 2u) &&
        !proc_read(pid, base + 0xd7970b8u, (uint8_t *)&arr0, 8u) &&
        idx0 < cnt0 && arr0 != 0u) {
        uint64_t elem0 = arr0 + (uint64_t)idx0 * 24u;
        if (!proc_read(pid, base + 0xd7970ccu, (uint8_t *)&idx1, 4u) &&
            !proc_read(pid, elem0 + 0x10u, (uint8_t *)&cnt1, 2u) &&
            !proc_read(pid, elem0 + 0x08u, (uint8_t *)&arr1, 8u) &&
            idx1 < cnt1 && arr1 != 0u) {
            uint32_t cur_cyc = 0u;
            if (!proc_read(pid, arr1 + (uint64_t)idx1 * 40u, (uint8_t *)&cur_cyc, 4u) &&
                cur_cyc == target_cyc) {
                return; /* Already on target cycle */
            }
        }
    }

    /* Reset retry counter when target cycle changes (e.g. new chapter) */
    if (s_last_cyc != target_cyc) {
        s_last_cyc = target_cyc;
        s_retries = 0;
    }
    if (s_retries >= 3u)
        return; /* Stop spamming if game keeps overriding this cycle */

    /* Post request to 72 B mailbox hook */
    uint32_t payload[2] = { target_set, target_cyc };
    uint32_t pending = 1u;
    if (!proc_write(pid, base + WFIX_MAILBOX_RVA + 4u, (uint8_t *)payload, 8u) &&
        !proc_write(pid, base + WFIX_MAILBOX_RVA, (uint8_t *)&pending, 4u)) {
        s_retries++;
        s_cooldown = 15u; /* 15 s cooldown after each native 0x53bacd0 call */
        logmsg("INFO", "weather_fix: applied %s (set=0x%08x cyc=0x%08x, try %u/3)",
               label, target_set, target_cyc, s_retries);
    }
}

