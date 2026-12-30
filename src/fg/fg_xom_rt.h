/* fg_xom_rt.h -- Retail XO (execute-only .text) RX Runtime Installer.
 *
 * Enables full native PS5 Frame Generation, HDMI 120 Hz, VRR LFC, Pause/Map
 * 120 FPS, and DualSense L1+R1 shortcuts on encrypted retail PS5 copies
 * without reading or writing eboot.bin .text (zero SYSTEM_XO_VIOLATION).
 *
 * Architecture:
 *   1. While GTA VI is frozen at early boot, shrink .rodata Heap #2 (-64 MB)
 *      build-agnostically to reserve 64 MB WC_GARLIC Direct Memory for FG.
 *   2. Discover all VideoOut / AGC / Pad GOT slots & PSSR/TAA2U vtable slots
 *      from readable .data.rel.ro (prot=0x1) using exact PS5 NIDs & structural
 *      fingerprints (works on 01.000-01.003.001, 01.002.002, 01.003.000, future).
 *   3. Allocate a single 64 KB MAP_ANON arena inside GTA VI via ptrace 1-step
 *      syscall, stage FG/LFC/Force120/Pause120/Pad stubs, flip the first 16 KB
 *      to RX + mlock, and hardware-verify P=1, U=1, NX=0 on all 4 RX pages via
 *      ptwalk_read_pte() BEFORE hooking any GOT or vtable slot.
 *   4. On consoles without kstuff-ng / ElKerninoStuff where NX cannot be
 *      cleared, abort cleanly with zero GOT touches (safe Data-Only fallback). */
#ifndef FG_XOM_RT_H
#define FG_XOM_RT_H

#include "fg_runtime.h"
#include "vt_config.h"

#include <stddef.h>
#include <stdint.h>

/* 64 KB MAP_ANON arena layout (preserves all exact fg_runtime.c internal deltas): */
#define XOM_ARENA_SIZE             0x10000u /* 64 KB total (16 KB RX + 48 KB RW) */
#define XOM_ARENA_RX_SIZE          0x04000u /* 16 KB PROT_READ|PROT_EXEC         */

/* Executable region offsets (+0x0000..+0x3fff): */
#define XOM_ARENA_FG_BLOB_OFF      0x0000u  /* FG_RUNTIME_BLOB (<= 9216 B)       */
#define XOM_ARENA_LFC_OFF          0x2800u  /* LFC_RUNTIME_BLOB (~1.9 KB)        */
#define XOM_ARENA_FORCE120_OFF     0x3800u  /* FORCE120_CAVE (111 B)             */
#define XOM_ARENA_PAUSE120_OFF     0x3900u  /* PAUSE120 TAA2U/PSSR stubs (64 B)  */
#define XOM_ARENA_PAD_STUB_OFF     0x3980u  /* PAD_BTN shortcut stub (48 B)      */

/* Syms/control RW page (+0x4000..+0x7fff): */
#define XOM_ARENA_F120_SYMS_OFF    0x4000u  /* force120_syms (24 B) = fg_syms-0x40 */
#define XOM_ARENA_FG_CTRL_OFF      0x4030u  /* fg_rt_ctrl (16 B)    = fg_syms-0x10 */
#define XOM_ARENA_FG_SYMS_OFF      0x4040u  /* fg_rt_syms (5824 B)                 */

/* Context/status RW page (+0x8000..+0xbfff): */
#define XOM_ARENA_PAD_BTN_OFF      0x8310u  /* vt_pad_btn (4 B)      = fg_ctx-0x5f0 */
#define XOM_ARENA_F120_ST_OFF      0x8600u  /* force120_status (4 B) = fg_ctx-0x300 */
#define XOM_ARENA_FT_FALLB_OFF     0x88f0u  /* fallback target_ft_us = fg_ctx-16    */
#define XOM_ARENA_FT_PTR_OFF       0x88f8u  /* uint64_t* target_ft   = fg_ctx-8     */
#define XOM_ARENA_FG_CTX_OFF       0x8900u  /* fg_rt_ctx (256 B)                    */
#define XOM_ARENA_LFC_CTX_OFF      0x8a00u  /* lfc_rt_ctx (<= 1536 B)               */

struct xom_rx_state {
    int      rx_active;        /* 1 = 64 KB arena mapped & verified executable      */
    int      fg_active;        /* 1 = FG_RUNTIME_BLOB hooked                        */
    int      f120_hooked;      /* 1 = FORCE120_CAVE hooked on sceVideoOutOpen       */
    int      hz120_active;     /* 1 = HDMI 120 Hz negotiated                        */
    int      lfc_ready;        /* 1 = LFC_RUNTIME_BLOB staged & GOTs known          */
    int      lfc_hooked;       /* 1 = LFC hooks currently installed in VideoOut GOT */
    int      pad_hooked;       /* 1 = scePadReadState/scePadRead hooked             */
    int      dcb_sf_hooked;    /* 1 = sceAgcDcbSetFlip hooked                       */
    int      reattached;       /* 1 = re-attached to an existing live RX arena      */
    int      step_lwp;         /* LWP borrowed for remote mmap/mprotect/mlock       */
    uint64_t arena_va;         /* base VA of 64 KB MAP_ANON arena                   */
    uint64_t fg_ctrl_va;
    uint64_t fg_syms_va;
    uint64_t fg_ctx_va;
    uint64_t lfc_ctx_va;
    uint64_t pad_btn_va;
    uint64_t f120_status_va;
    uint64_t ft_ptr_va;
    uint64_t ft_fallback_va;
    /* Discovered GOT RVAs & original symbol VAs for late hooks / live LFC toggle: */
    uint32_t got_fst_rva;
    uint32_t got_sfr_rva;
    uint32_t got_pad_rs_rva;
    uint32_t got_pad_rd_rva;
    uint64_t fn_get_flip_st;
    uint64_t fn_set_flip_rate;
    uint64_t fn_pad_rs;
    uint64_t fn_pad_rd;
};

/* Pure host-testable pattern finders: */
int xom_find_heap2_in_buf(const uint8_t *buf, size_t len, size_t *out_off);
int xom_find_upscaler_vtables_in_buf(const uint64_t *q, size_t nq,
                                     uint64_t base, uint64_t text_hi,
                                     size_t *out_pssr_idx);
int32_t xom_120hz_flip_rate_for_fps(uint32_t fps);

/* Step A (early boot, while frozen): shrink or restore .rodata Heap #2 (-64 MB).
 * Returns 1 if 64 MB is reserved (when want_fg!=0) or restored/stock (when want_fg==0). */
int  xom_reserve_rodata_heap2(uint32_t pid, uint64_t base, int want_fg);

/* Step B (post-SIGCONT): discover GOTs/vtables, allocate RX arena, verify PTEs,
 * commit requested hooks (120 Hz, FrameGen, Pause120, Pad Shortcuts). */
int  xom_install_rx_runtime(uint32_t pid, uint64_t base, const struct vt_config *cfg,
                            int already_open, int dmem_reserved,
                            struct xom_rx_state *out_st);

/* Wait for HDMI 120 Hz negotiation status (1 = 120 Hz, 2 = 60 Hz, 0 = timeout). */
uint32_t xom_wait_force120_result(uint32_t pid, const struct xom_rx_state *st);

/* Live VRR LFC toggle (no second ptrace; uses pre-staged LFC_RUNTIME_BLOB). */
int  xom_lfc_apply(uint32_t pid, uint64_t base, struct xom_rx_state *st,
                   int want_lfc, uint32_t want_fps, int hz120_active);

/* Post-boot FG telemetry dump & late scePad / sceAgcDcbSetFlip GOT hookup. */
void xom_fg_wait_and_dump(uint32_t pid, uint64_t base, struct xom_rx_state *st);

/* Read-only thread-state diagnostic for step_lwp & stopped-thread count. */
void xom_log_thread_health(uint32_t pid, int step_lwp, const char *tag);

#endif /* FG_XOM_RT_H */
