/* fg_xom_probe.h -- Safe Retail XO FrameGen feasibility probe (dev test).
 * Tests build-agnostic GOT/vtable discovery, remote RX mapping, .data.rel.ro
 * GOT hooking, live RX execution, and Direct Memory (64/32/16 MB) headroom
 * inside retail XO GTA VI without reading or writing a single byte of .text. */
#ifndef FG_XOM_PROBE_H
#define FG_XOM_PROBE_H

#include <stddef.h>
#include <stdint.h>

#define FG_XOM_PROBE_MAGIC_VAL  0x56544647u /* "VTFG" */
#define FG_XOM_PROBE_BASE_MAGIC 0x4142434445464748ull
#define FG_XOM_PROBE_BASE_ASM   "0x4142434445464748"

struct fg_xom_probe_rw {
    uint64_t fn_pad_read_state; /* +0x00: original scePadReadState / scePadRead */
    uint64_t fn_dmem_size;      /* +0x08: sceKernelGetDirectMemorySize          */
    uint64_t fn_alloc_dmem;     /* +0x10: sceKernelAllocateDirectMemory         */
    uint64_t fn_release_dmem;   /* +0x18: sceKernelReleaseDirectMemory          */
    uint32_t hit_cnt;           /* +0x20: incremented on every hook invocation  */
    uint32_t probe_state;       /* +0x24: 0=idle, 1=running, 2=done             */
    uint64_t dmem_sz;           /* +0x28: total PS5 direct memory bytes         */
    int32_t  alloc64_rc;        /* +0x30: sceKernelAllocateDirectMemory(64 MB)  */
    int32_t  rel64_rc;          /* +0x34: sceKernelReleaseDirectMemory(64 MB)   */
    uint64_t phys64;            /* +0x38                                        */
    int32_t  alloc32_rc;        /* +0x40: fallback 32 MB probe                  */
    int32_t  rel32_rc;          /* +0x44                                        */
    uint64_t phys32;            /* +0x48                                        */
    int32_t  alloc16_rc;        /* +0x50: fallback 16 MB probe                  */
    int32_t  rel16_rc;          /* +0x54                                        */
    uint64_t phys16;            /* +0x58                                        */
    uint32_t magic_ok;          /* +0x60: set to FG_XOM_PROBE_MAGIC_VAL on hit  */
    uint32_t pad0;              /* +0x64                                        */
};

/* Patch the 8-byte FG_XOM_PROBE_BASE_MAGIC placeholder inside the compiled
 * freestanding blob to point at the newly allocated RW data page (rw_va). */
int fg_xom_probe_patch_magic(uint8_t *blob, size_t len, uint64_t rw_va);

/* Run the one-shot Retail XO FrameGen feasibility probe on a live GTA VI pid. */
void fg_xom_probe_run(uint32_t pid, uint64_t base);

#endif /* FG_XOM_PROBE_H */
