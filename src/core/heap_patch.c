/* heap_patch.c -- Main pool, Pro/Base high-res heap expansion & 181-cycle weather fix. */
#include "heap_patch.h"
#include "build_profile.h"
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
    const struct vt_build_profile *prof = vt_profile_get();
    uint8_t q[8];
    unsigned i;
    for (i = 0; i < 10; i++) {
        uint64_t v;
        if (proc_read(pid, base + prof->pool_rvas[i], q, 8))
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
    const struct vt_build_profile *prof = vt_profile_get();
    uint8_t orig[10][8];
    uint8_t q[8];
    unsigned i, j;
    if (s_heap_state == HEAP_OP_FAILED_RECOVERY) {
        logmsg("WARN", "%s: blocked due to prior FAILED_RECOVERY", tag);
        return 0;
    }
    for (i = 0; i < 10; i++) {
        if (proc_read(pid, base + prof->pool_rvas[i], orig[i], 8)) {
            logmsg("WARN", "%s: main pool pre-read %u failed", tag, i);
            return 0;
        }
    }
    s_heap_state = HEAP_OP_PREPARED;
    memcpy(q, &pool_new, 8);
    s_heap_state = HEAP_OP_APPLYING;
    for (i = 0; i < 10; i++) {
        if (!heap_write_verify(pid, base + prof->pool_rvas[i], q, 8)) {
            int rb_ok = 1;
            s_heap_state = HEAP_OP_ROLLBACK;
            logmsg("WARN", "%s: main pool write %u failed (rolling back %u slot(s))", tag, i, i + 1u);
            for (j = 0; j <= i; j++) {
                if (!heap_write_verify(pid, base + prof->pool_rvas[j], orig[j], 8))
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
    const struct vt_build_profile *prof = vt_profile_get();
    static const uint8_t heap_stock[9] = { 0x50,0x35,0x00,0x00, 0xbb,0x80,0x2d,0x00,0x00 };
    uint8_t cur[9], q[8], imm[4];
    uint64_t heap_now = 0, extra, pool_new;
    unsigned i;
    int relocate;

    if (!heap_pages)
        return 1;
    if (proc_read(pid, base + prof->heap_size_g_rva, q, 8))
        return 0;
    memcpy(&heap_now, q, 8);
    if (heap_now) {
        logmsg("WARN", "render heap already created (%llu pages): too late to enlarge it",
               (unsigned long long)heap_now);
        return heap_now >= heap_pages;
    }
    if (proc_read(pid, base + prof->heap_pages_rva, cur, 9) || memcmp(cur, heap_stock, 9)) {
        logmsg("WARN", "heap size site does not match the supported build");
        return 0;
    }
    if (!verify_main_pool(pid, base, "pro_highres"))
        return 0;
    relocate = heap_pages > HEAP_PAGES_ARRAY;
    if (relocate) {
        uint8_t lea1[7] = { 0x4c,0x8d,0x3d, 0,0,0,0 };
        uint8_t lea2[7] = { 0x48,0x8d,0x0d, 0,0,0,0 };
        uint64_t h2 = 0;
        uint8_t *zero;
        int clean = 0;
        put32le(lea1 + 3, prof->lea1_orig_disp);
        put32le(lea2 + 3, prof->lea2_orig_disp);
        if (proc_read(pid, base + prof->lea1_rva, cur, 7) || memcmp(cur, lea1, 7) ||
            proc_read(pid, base + prof->lea2_rva, cur, 7) || memcmp(cur, lea2, 7) ||
            proc_read(pid, base + prof->heap2_rva, q, 8)) {
            logmsg("WARN", "page array / heap 2 sites do not match the supported build");
            return 0;
        }
        memcpy(&h2, q, 8);
        if (h2 != HEAP2_STOCK) {
            logmsg("WARN", "heap 2 size is not stock");
            return 0;
        }
        zero = malloc((size_t)heap_pages * 8u);
        if (zero && !proc_read(pid, base + prof->new_array_rva, zero, heap_pages * 8u)) {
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
        const uint32_t lea_rva[2] = { prof->lea1_rva, prof->lea2_rva };
        uint8_t lea_orig[2][4];
        uint64_t h2 = HEAP2_STOCK + HEAP2_ADD;
        uint64_t h2_stock = HEAP2_STOCK;
        put32le(lea_orig[0], prof->lea1_orig_disp);
        put32le(lea_orig[1], prof->lea2_orig_disp);
        for (i = 0; i < 2; i++) {
            put32le(imm, (uint32_t)((int32_t)prof->new_array_rva - (int32_t)(lea_rva[i] + 7u)));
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
        if (!heap_write_verify(pid, base + prof->heap2_rva, q, 8)) {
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
        if (!heap_write_verify(pid, base + prof->heap_pages_rva, imm, 4)) {
            int rb_ok = 1;
            s_heap_state = HEAP_OP_ROLLBACK;
            logmsg("WARN", "heap size write failed (rolling back)");
            memcpy(q, &h2_stock, 8);
            if (!heap_write_verify(pid, base + prof->heap2_rva, q, 8)) rb_ok = 0;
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
        if (!heap_write_verify(pid, base + prof->heap_pages_rva, imm, 4)) {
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
    const struct vt_build_profile *prof = vt_profile_get();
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
    if (proc_read(pid, base + prof->heap_size_g_rva, q, 8))
        return 0;
    memcpy(&heap_now, q, 8);
    if (heap_now) {
        logmsg("WARN", "base_highres: render heap already created (%llu pages): too late",
               (unsigned long long)heap_now);
        return heap_now >= target_pages;
    }
    if (proc_read(pid, base + prof->heap_pages_rva, cur, 9) || memcmp(cur, heap_stock, 9)) {
        logmsg("WARN", "base_highres: heap size site does not match the supported build");
        return 0;
    }
    if (proc_read(pid, base + prof->base_heap2_rva, q, 8))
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
    if (!heap_write_verify(pid, base + prof->base_heap2_rva, q, 8)) {
        s_heap_state = HEAP_OP_ROLLBACK;
        logmsg("WARN", "base_highres: base heap 2 write failed (rolling back)");
        if (!write_main_pool(pid, base, POOL_STOCK, "base_highres_rb")) {
            s_heap_state = HEAP_OP_FAILED_RECOVERY;
            logmsg("WARN", "base_highres: FAILED_RECOVERY during pool rollback");
        }
        return 0;
    }
    put32le(imm, target_pages);
    if (!heap_write_verify(pid, base + prof->base_heap_pages_rva, imm, 4)) {
        uint64_t h2_stock = BASE_HEAP2_STOCK;
        int rb_ok = 1;
        s_heap_state = HEAP_OP_ROLLBACK;
        logmsg("WARN", "base_highres: base transient heap write failed (rolling back)");
        memcpy(q, &h2_stock, 8);
        if (!heap_write_verify(pid, base + prof->base_heap2_rva, q, 8)) rb_ok = 0;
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

/* Classic 181-cycle dynamic weather unlock (weather_fix=1, zero code cave, #108):
 * Switches the cycle selector from the restricted sunny regional list to all 181
 * cycles (0xb5) in the master table, cycling through all available weathers
 * regardless of story chapter. Fully reversible live when toggled OFF. */
static uint32_t s_weather_classic_pid = 0;

int apply_weather_classic_fix(uint32_t pid, uint64_t base, int enable, int *already) {
    const struct vt_build_profile *prof = vt_profile_get();
    static const uint8_t orig47_tpl[47] = {
        0x48,0x8b,0x74,0xd6,0x08,0x48,0x8d,0x3c,0xbf,0x31,0xd2,0x44,0x0f,0xb7,0x4c,0xfe,
        0x10,0x41,0xf7,0xf1,0x41,0x89,0x57,0x08,0x4c,0x8b,0x44,0xfe,0x08,0x48,0x8b,0x3d,
        0x63,0xfc,0x2a,0x0c,0x41,0x8b,0x04,0x90,0x48,0x8d,0x34,0x80,0x8d,0x42,0xff
    };
    static const uint8_t patch47_tpl[47] = {
        0x6b,0xc0,0x43,0x66,0x0f,0x1f,0x44,0x00,0x00,0x31,0xd2,0x41,0xb9,0xb5,0x00,0x00,
        0x00,0x41,0xf7,0xf1,0x0f,0x1f,0x40,0x00,0x0f,0x1f,0x44,0x00,0x00,0x48,0x8b,0x3d,
        0x63,0xfc,0x2a,0x0c,0x89,0xd0,0x66,0x90,0x48,0x8d,0x34,0x80,0x8d,0x42,0x72
    };
    static const uint8_t orig4[4]  = { 0x41,0x8b,0x0c,0x90 };
    static const uint8_t patch4[4] = { 0x89,0xd1,0x66,0x90 };
    uint8_t orig47[47], patch47[47], cur47[47], cur4[4];
    uint32_t rva1 = prof->wfix_classic1_rva;
    uint32_t rva2 = prof->wfix_classic2_rva;

    if (!prof->has_weather_classic || !rva1 || !rva2) {
        if (enable)
            logmsg("INFO", "weather_fix: classic 181-cycle unlock not yet mapped for build %s; skipping",
                   prof->name);
        return 0;
    }

    memcpy(orig47, orig47_tpl, sizeof(orig47));
    memcpy(patch47, patch47_tpl, sizeof(patch47));
    put32le(orig47 + 32, prof->wfix_classic1_disp);
    put32le(patch47 + 32, prof->wfix_classic1_disp);

    if (!enable) {
        if (s_weather_classic_pid != pid)
            return 1;
        if (proc_read(pid, base + rva1, cur47, sizeof(cur47)) ||
            proc_read(pid, base + rva2, cur4, sizeof(cur4)))
            return 0;
        if (!memcmp(cur47, orig47, sizeof(orig47)) && !memcmp(cur4, orig4, sizeof(orig4))) {
            s_weather_classic_pid = 0;
            return 1;
        }
        if (memcmp(cur47, patch47, sizeof(patch47)) || memcmp(cur4, patch4, sizeof(patch4))) {
            s_weather_classic_pid = 0;
            return 0;
        }
        if (proc_write(pid, base + rva1, orig47, sizeof(orig47)) ||
            proc_read(pid, base + rva1, cur47, sizeof(cur47)) ||
            memcmp(cur47, orig47, sizeof(orig47))) {
            logmsg("WARN", "weather_fix: classic restore failed at 0x%x", rva1);
            return 0;
        }
        if (proc_write(pid, base + rva2, orig4, sizeof(orig4)) ||
            proc_read(pid, base + rva2, cur4, sizeof(cur4)) ||
            memcmp(cur4, orig4, sizeof(orig4))) {
            proc_write(pid, base + rva1, patch47, sizeof(patch47));
            logmsg("WARN", "weather_fix: classic restore failed at 0x%x (rolled back)", rva2);
            return 0;
        }
        s_weather_classic_pid = 0;
        logmsg("INFO", "weather_fix: classic 181-cycle unlock restored to stock");
        return 1;
    }

    if (proc_read(pid, base + rva1, cur47, sizeof(cur47)) ||
        proc_read(pid, base + rva2, cur4, sizeof(cur4)))
        return 0;
    if (!memcmp(cur47, patch47, sizeof(patch47)) && !memcmp(cur4, patch4, sizeof(patch4))) {
        s_weather_classic_pid = pid;
        if (already) *already = 1;
        return 1;
    }
    if (memcmp(cur47, orig47, sizeof(orig47)) || memcmp(cur4, orig4, sizeof(orig4))) {
        logmsg("WARN", "weather_fix: classic bytes at 0x%x/0x%x do not match stock", rva1, rva2);
        return 0;
    }
    if (proc_write(pid, base + rva1, patch47, sizeof(patch47)) ||
        proc_read(pid, base + rva1, cur47, sizeof(cur47)) ||
        memcmp(cur47, patch47, sizeof(patch47))) {
        logmsg("WARN", "weather_fix: classic write/verify failed at 0x%x", rva1);
        return 0;
    }
    if (proc_write(pid, base + rva2, patch4, sizeof(patch4)) ||
        proc_read(pid, base + rva2, cur4, sizeof(cur4)) ||
        memcmp(cur4, patch4, sizeof(patch4))) {
        proc_write(pid, base + rva1, orig47, sizeof(orig47));
        logmsg("WARN", "weather_fix: classic write/verify failed at 0x%x (rolled back)", rva2);
        return 0;
    }
    s_weather_classic_pid = pid;
    logmsg("OK", "weather_fix: classic 181-cycle unlock applied at 0x%llx + 0x%llx (zero cave)",
           (unsigned long long)(base + rva1), (unsigned long long)(base + rva2));
    return 1;
}

