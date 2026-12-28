/* fg_xom_probe_rt.c -- Tiny freestanding position-independent RX probe stub
 * compiled with FG_CFLAGS and fg_runtime.ld (zero .rodata/.data/.bss).
 * Temporarily hooked onto scePadReadState's GOT slot for <= 1.5s to prove:
 *   1) Newly mapped RX memory executes cleanly inside retail XO GTA VI.
 *   2) Whether 64 MB / 32 MB / 16 MB Direct Memory can be allocated without
 *      patching POOL_STOCK in XO .text (immediately released after probing). */
#include "fg_xom_probe.h"

typedef int32_t  (*fn_pad_t)(int32_t, void *, int32_t);
typedef uint64_t (*fn_dmem_size_t)(void);
typedef int32_t  (*fn_alloc_dmem_t)(int64_t, int64_t, uint64_t, uint64_t, int32_t, int64_t *);
typedef int32_t  (*fn_release_dmem_t)(int64_t, uint64_t);

__asm__(
    ".section .text.entry,\"ax\",@progbits\n"
    ".p2align 3\n"
    "fg_xom_probe_entry:\n"
    "  jmp fg_xom_probe_pad_hook\n"
    ".previous\n"
);

static inline struct fg_xom_probe_rw *probe_rw(void) {
    uintptr_t va;
    __asm__("movabsq $" FG_XOM_PROBE_BASE_ASM ", %0" : "=r"(va));
    return (struct fg_xom_probe_rw *)va;
}

__attribute__((used, visibility("hidden")))
int32_t fg_xom_probe_pad_hook(int32_t handle, void *data, int32_t count) {
    struct fg_xom_probe_rw *rw = probe_rw();
    uint32_t expected = 0u;

    __atomic_fetch_add(&rw->hit_cnt, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&rw->magic_ok, FG_XOM_PROBE_MAGIC_VAL, __ATOMIC_RELEASE);

    if (__atomic_compare_exchange_n(&rw->probe_state, &expected, 1u, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
        if (rw->fn_dmem_size && rw->fn_alloc_dmem && rw->fn_release_dmem) {
            uint64_t dsz = ((fn_dmem_size_t)(uintptr_t)rw->fn_dmem_size)();
            rw->dmem_sz = dsz;
            if (dsz > 0x04000000ull) {
                int64_t phys = 0;
                int32_t rc = ((fn_alloc_dmem_t)(uintptr_t)rw->fn_alloc_dmem)(
                    0, (int64_t)dsz, 0x04000000u, 0x200000u, 3, &phys);
                rw->alloc64_rc = rc;
                rw->phys64 = (uint64_t)phys;
                if (rc == 0) {
                    rw->rel64_rc = ((fn_release_dmem_t)(uintptr_t)rw->fn_release_dmem)(
                        phys, 0x04000000u);
                } else {
                    phys = 0;
                    rc = ((fn_alloc_dmem_t)(uintptr_t)rw->fn_alloc_dmem)(
                        0, (int64_t)dsz, 0x02000000u, 0x200000u, 3, &phys);
                    rw->alloc32_rc = rc;
                    rw->phys32 = (uint64_t)phys;
                    if (rc == 0) {
                        rw->rel32_rc = ((fn_release_dmem_t)(uintptr_t)rw->fn_release_dmem)(
                            phys, 0x02000000u);
                    } else {
                        phys = 0;
                        rc = ((fn_alloc_dmem_t)(uintptr_t)rw->fn_alloc_dmem)(
                            0, (int64_t)dsz, 0x01000000u, 0x200000u, 3, &phys);
                        rw->alloc16_rc = rc;
                        rw->phys16 = (uint64_t)phys;
                        if (rc == 0) {
                            rw->rel16_rc = ((fn_release_dmem_t)(uintptr_t)rw->fn_release_dmem)(
                                phys, 0x01000000u);
                        }
                    }
                }
            }
        }
        __atomic_store_n(&rw->probe_state, 2u, __ATOMIC_RELEASE);
    }

    return ((fn_pad_t)(uintptr_t)rw->fn_pad_read_state)(handle, data, count);
}
