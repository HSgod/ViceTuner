/* fg_xom_rt.c -- Retail XO (execute-only .text) RX Runtime Installer.
 *
 * Strictly zero eboot.bin .text reads or writes. Allocates a 64 KB MAP_ANON
 * arena inside GTA VI via ptrace 1-step syscall, verifies hardware PTEs
 * (P=1, U=1, NX=0) on all 4 RX pages via ptwalk_read_pte(), and hooks only
 * readable .data.rel.ro GOT & vtable slots with readback verification and
 * automatic rollback on any mismatch. */
#include "fg_xom_rt.h"
#include "build_profile.h"
#include "fg_host.h"
#include "fg_sched.h"
#include "lfc_runtime.h"
#include "patch_data.h"
#include "proc_io.h"
#include "ps5_sys.h"
#include "ptwalk.h"
#include "vt_bridge.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Compile-time verification that our 64 KB arena matches every fixed relative
 * offset baked into FG_RUNTIME_BLOB (fg_runtime.c). */
_Static_assert(XOM_ARENA_FG_SYMS_OFF - XOM_ARENA_F120_SYMS_OFF == (FG_RT_SYMS_RVA - FORCE120_SYM_RVA),
               "arena f120_syms delta mismatch");
_Static_assert(XOM_ARENA_FG_SYMS_OFF - XOM_ARENA_FG_CTRL_OFF == sizeof(struct fg_rt_ctrl),
               "arena fg_rt_ctrl delta mismatch");
_Static_assert(XOM_ARENA_FG_CTX_OFF - XOM_ARENA_PAD_BTN_OFF == (FG_RT_CTX_RVA - VT_PAD_BTN_RVA),
               "arena pad_btn delta mismatch");
_Static_assert(XOM_ARENA_FG_CTX_OFF - XOM_ARENA_F120_ST_OFF == (FG_RT_CTX_RVA - FORCE120_STATUS_RVA),
               "arena force120_status delta mismatch");
_Static_assert(XOM_ARENA_FG_CTX_OFF - XOM_ARENA_FT_PTR_OFF == FG_RT_TARGET_FT_PTR_OFF,
               "arena ft_ptr delta mismatch");
_Static_assert(XOM_ARENA_FG_CTX_OFF - XOM_ARENA_FT_FALLB_OFF == FG_RT_FALLBACK_FT_OFF,
               "arena ft_fallback delta mismatch");
_Static_assert(XOM_ARENA_FG_SYMS_OFF + sizeof(struct fg_rt_syms) <= 0x8000u,
               "fg_rt_syms exceeds arena syms page");
_Static_assert(XOM_ARENA_LFC_CTX_OFF + sizeof(struct lfc_rt_ctx) <= 0xc000u,
               "lfc_rt_ctx exceeds arena ctx page");

#define XOM_HEAP2_RESERVE_BYTES 0x04000000ull /* 64 MB */
#define XOM_BASE_HEAP2_SHRUNK   (BASE_HEAP2_STOCK - XOM_HEAP2_RESERVE_BYTES)
#define XOM_PRO_HEAP2_SHRUNK    (HEAP2_STOCK      - XOM_HEAP2_RESERVE_BYTES)

int xom_find_heap2_in_buf(const uint8_t *buf, size_t len, size_t *out_off) {
    size_t off;
    if (!buf || len < 14u * 8u)
        return 0;
    for (off = 0u; off + 14u * 8u <= len; off += 8u) {
        uint64_t q[14];
        memcpy(q, buf + off, sizeof(q));
        if ((q[0] == BASE_HEAP2_STOCK || q[0] == XOM_BASE_HEAP2_SHRUNK) &&
            q[1] == 0ull &&
            q[2] == 0x01db00000ull &&
            q[3] == 0x041300000ull &&
            (q[10] == HEAP2_STOCK || q[10] == XOM_PRO_HEAP2_SHRUNK) &&
            q[11] == 0ull &&
            q[12] == 0x03e600000ull &&
            q[13] == 0x041300000ull) {
            if (out_off)
                *out_off = off;
            return 1;
        }
    }
    return 0;
}

int xom_find_upscaler_vtables_in_buf(const uint64_t *q, size_t nq,
                                     uint64_t base, uint64_t text_hi,
                                     size_t *out_pssr_idx) {
    size_t i;
    size_t fallback_idx = (size_t)-1;

    if (!q || nq < 27u || text_hi <= base + 0x05000000ull)
        return 0;

    for (i = 6u; i + 20u < nq; i++) {
        uint64_t v  = q[i];
        uint64_t v2 = q[i + 20u];
        uint64_t stub;
        if (v < base + 0x05000000ull || v >= text_hi)
            continue;
        if (v2 <= v || v2 >= text_hi)
            continue;
        stub = q[i - 6u];
        if (stub <= base || stub >= base + 0x20000ull)
            continue;
        if (q[i - 5u] != stub || q[i - 3u] != stub || q[i + 14u] != stub)
            continue;
        if ((v2 - v) == 0x4200ull) {
            if (out_pssr_idx)
                *out_pssr_idx = i;
            return 1;
        }
        if (fallback_idx == (size_t)-1 &&
            (v2 - v) >= 0x2000ull && (v2 - v) <= 0x8000ull &&
            q[i - 1u] == v - 0x10ull &&
            q[i + 17u] < v2 && (v2 - q[i + 17u]) <= 0x200ull) {
            fallback_idx = i;
        }
    }
    if (fallback_idx != (size_t)-1) {
        if (out_pssr_idx)
            *out_pssr_idx = fallback_idx;
        return 1;
    }
    return 0;
}

int32_t xom_120hz_flip_rate_for_fps(uint32_t fps) {
    if (fps >= 90u) return 0; /* 120 Hz */
    if (fps >= 50u) return 1; /* 60 Hz  */
    if (fps >= 35u) return 2; /* 40 Hz  */
    return 1;                 /* 30 FPS: PS5 rejects rate=3; hold 60 Hz */
}

#ifndef HOST_TEST
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <machine/reg.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "fg_runtime_blob.h"
#include "fg_shader_blob.h"
#include "lfc_runtime_blob.h"

_Static_assert(XOM_ARENA_FG_BLOB_OFF + sizeof(FG_RUNTIME_BLOB) <= XOM_ARENA_LFC_OFF,
               "FG_RUNTIME_BLOB overlaps XOM_ARENA_LFC_OFF");
_Static_assert(XOM_ARENA_LFC_OFF + sizeof(LFC_RUNTIME_BLOB) <= XOM_ARENA_FORCE120_OFF,
               "LFC_RUNTIME_BLOB overlaps XOM_ARENA_FORCE120_OFF");
_Static_assert(XOM_ARENA_FORCE120_OFF + sizeof(FORCE120_CAVE) <= XOM_ARENA_PAUSE120_OFF,
               "FORCE120_CAVE overlaps XOM_ARENA_PAUSE120_OFF");
_Static_assert(XOM_ARENA_PAUSE120_OFF + 64u <= XOM_ARENA_PAD_STUB_OFF,
               "PAUSE120 stub overlaps XOM_ARENA_PAD_STUB_OFF");
_Static_assert(XOM_ARENA_PAD_STUB_OFF + 48u <= XOM_ARENA_RX_SIZE,
               "PAD_BTN stub exceeds 16 KB RX page");

extern unsigned long KERNEL_OFFSET_VMSPACE_P_ROOT;
uint64_t sceKernelGetTscFrequency(void);

static int xom_hook_slot(uint32_t pid, uint64_t slot_va,
                         uint64_t orig_fn, uint64_t hook_va) {
    uint64_t rb = 0;
    if (!proc_write(pid, slot_va, (const uint8_t *)&hook_va, 8u) &&
        !proc_read(pid, slot_va, (uint8_t *)&rb, 8u) && rb == hook_va)
        return 1;
    (void)proc_write(pid, slot_va, (const uint8_t *)&orig_fn, 8u);
    return 0;
}

static int xom_write_u64_verify(uint32_t pid, uint64_t va, uint64_t val) {
    uint64_t rb = 0;
    if (proc_write(pid, va, (const uint8_t *)&val, 8u) != 0)
        return 0;
    if (proc_read(pid, va, (uint8_t *)&rb, 8u) != 0)
        return 0;
    return rb == val;
}

/* Scan a [lo_va, hi_va) .rodata range in 4 KB chunks with 128-byte carry overlap. */
static uint32_t xom_scan_rodata_heap2_range(uint32_t pid, uint64_t base,
                                            uint64_t lo_va, uint64_t hi_va) {
    uint8_t buf[0x1000u + 128u];
    uint64_t cur = lo_va & ~7ull;
    size_t carry = 0u;

    while (cur < hi_va) {
        uint64_t page_end = (cur & ~0xfffull) + 0x1000ull;
        uint64_t chunk_end = (page_end < hi_va) ? page_end : hi_va;
        uint32_t rd = (uint32_t)(chunk_end - cur);
        if (rd == 0u)
            break;
        if (proc_read(pid, cur, buf + carry, rd) == 0) {
            size_t total = carry + (size_t)rd;
            size_t hit = 0u;
            if (xom_find_heap2_in_buf(buf, total, &hit)) {
                uint64_t win_va = cur - (uint64_t)carry;
                return (uint32_t)((win_va + (uint64_t)hit) - base);
            }
            carry = (total >= 120u) ? 120u : total;
            memmove(buf, buf + (total - carry), carry);
        } else {
            carry = 0u;
        }
        cur = chunk_end;
    }
    return 0u;
}

static uint32_t xom_locate_rodata_heap2_rva(uint32_t pid, uint64_t base) {
    static const uint32_t KNOWN_RVAS[2] = { 0x09cc4648u, 0x09d65728u };
    uint8_t probe[14u * 8u];
    size_t hit = 0u;
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;
    uint32_t found_rva = 0u;

    /* Fast path: check known 01.003.001 and 01.000-01.002 RVAs first (< 0.1 ms). */
    for (unsigned k = 0; k < 2u; k++) {
        uint32_t rva = KNOWN_RVAS[k];
        if (verify_ro_data_range(pid, base, rva, (uint32_t)sizeof(probe)) &&
            proc_read(pid, base + rva, probe, (uint32_t)sizeof(probe)) == 0 &&
            xom_find_heap2_in_buf(probe, sizeof(probe), &hit) && hit == 0u)
            return rva;
    }

    /* Fallback: scan eboot.bin .rodata VMA (prot==KVME_PROT_READ, size>=8 MB). */
    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) != 0 || vm_sz == 0)
        return 0u;
    vm_sz += vm_sz / 4u + 4096u;
    vm_buf = (uint8_t *)malloc(vm_sz);
    if (!vm_buf)
        return 0u;
    if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) == 0) {
        for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
            struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
            if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
                break;
            ptr += (size_t)kv->kve_structsize;
            if (kv->kve_protection != KVME_PROT_READ || kv->kve_end <= kv->kve_start)
                continue;
            if (kv->kve_start < base + 0x08000000ull || kv->kve_end > base + 0x0c000000ull)
                continue;
            if (kv->kve_end - kv->kve_start < 0x00800000ull)
                continue;
            /* Table sits ~1.4 MB before end of .rodata across all GTA VI builds: scan tail 3 MB first. */
            uint64_t tail_lo = (kv->kve_end - kv->kve_start > 0x00300000ull)
                                   ? (kv->kve_end - 0x00300000ull) : kv->kve_start;
            found_rva = xom_scan_rodata_heap2_range(pid, base, tail_lo, kv->kve_end);
            if (!found_rva && tail_lo > kv->kve_start)
                found_rva = xom_scan_rodata_heap2_range(pid, base, kv->kve_start, tail_lo + 128ull);
            if (found_rva)
                break;
        }
    }
    free(vm_buf);
    return found_rva;
}

int xom_reserve_rodata_heap2(uint32_t pid, uint64_t base, int want_fg) {
    uint32_t base_rva = xom_locate_rodata_heap2_rva(pid, base);
    uint32_t pro_rva;
    uint64_t cur_base = 0, cur_pro = 0;
    uint64_t tgt_base, tgt_pro;

    if (!base_rva) {
        if (want_fg)
            logmsg("WARN", "xom_rx: .rodata Heap #2 table not found; cannot reserve 64 MB Direct Memory");
        return 0;
    }
    pro_rva = base_rva + 0x50u;
    if (proc_read(pid, base + base_rva, (uint8_t *)&cur_base, 8u) != 0 ||
        proc_read(pid, base + pro_rva,  (uint8_t *)&cur_pro,  8u) != 0)
        return 0;

    tgt_base = want_fg ? XOM_BASE_HEAP2_SHRUNK : BASE_HEAP2_STOCK;
    tgt_pro  = want_fg ? XOM_PRO_HEAP2_SHRUNK  : HEAP2_STOCK;

    if (cur_base == tgt_base && cur_pro == tgt_pro) {
        if (want_fg)
            logmsg("OK", "xom_rx: .rodata Heap #2 @ 0x%x already reserved (-64 MB: Base %llu / Pro %llu MB)",
                   base_rva, (unsigned long long)(cur_base >> 20), (unsigned long long)(cur_pro >> 20));
        return 1;
    }

    if (!xom_write_u64_verify(pid, base + base_rva, tgt_base)) {
        logmsg("WARN", "xom_rx: .rodata Base Heap #2 write failed at 0x%x", base_rva);
        return 0;
    }
    if (!xom_write_u64_verify(pid, base + pro_rva, tgt_pro)) {
        (void)xom_write_u64_verify(pid, base + base_rva, cur_base);
        logmsg("WARN", "xom_rx: .rodata Pro Heap #2 write failed at 0x%x (rolled back Base)", pro_rva);
        return 0;
    }

    if (want_fg) {
        logmsg("OK", "xom_rx: reserved 64 MB Direct Memory via .rodata Heap #2 @ 0x%x "
               "(Base %llu->%llu MB, Pro %llu->%llu MB)",
               base_rva,
               (unsigned long long)(cur_base >> 20), (unsigned long long)(tgt_base >> 20),
               (unsigned long long)(cur_pro >> 20),  (unsigned long long)(tgt_pro >> 20));
    } else {
        logmsg("INFO", "xom_rx: restored stock .rodata Heap #2 @ 0x%x (Base %llu MB, Pro %llu MB)",
               base_rva,
               (unsigned long long)(tgt_base >> 20), (unsigned long long)(tgt_pro >> 20));
    }
    return 1;
}

/* --- ptrace remote syscall engine (verified on PS5 FW 14.40 retail XO) --- */

struct pt_elev_ctx {
    uint64_t saved_authid;
    uint8_t  saved_caps[16];
    int      active;
};

static int pt_elev_enter(struct pt_elev_ctx *ctx) {
    pid_t me = getpid();
    uint8_t all_ff[16];
    memset(ctx, 0, sizeof(*ctx));
    ctx->saved_authid = kernel_get_ucred_authid(me);
    if (!ctx->saved_authid)
        return -1;
    if (kernel_get_ucred_caps(me, ctx->saved_caps) != 0)
        return -1;
    if (kernel_set_ucred_authid(me, 0x4800000000010003ull) != 0)
        return -1;
    memset(all_ff, 0xff, sizeof(all_ff));
    if (kernel_set_ucred_caps(me, all_ff) != 0) {
        kernel_set_ucred_authid(me, ctx->saved_authid);
        return -1;
    }
    ctx->active = 1;
    return 0;
}

static void pt_elev_leave(struct pt_elev_ctx *ctx) {
    if (!ctx || !ctx->active)
        return;
    pid_t me = getpid();
    kernel_set_ucred_caps(me, ctx->saved_caps);
    kernel_set_ucred_authid(me, ctx->saved_authid);
    ctx->active = 0;
}

static int pt_raw(int req, pid_t pid, caddr_t addr, int data) {
    return (int)syscall(SYS_ptrace, (long)req, (long)pid,
                        (long)(uintptr_t)addr, (long)data);
}

struct xom_hold_set {
    int     *lwps;
    unsigned count;
    unsigned cap;
};

static void xom_hold_add(struct xom_hold_set *hs, int lwp) {
    if (!hs || lwp <= 0)
        return;
    for (unsigned i = 0u; i < hs->count; i++) {
        if (hs->lwps[i] == lwp)
            return;
    }
    if (hs->count >= hs->cap) {
        unsigned ncap = hs->cap ? (hs->cap * 2u) : 64u;
        int *nl = (int *)realloc(hs->lwps, (size_t)ncap * sizeof(int));
        if (!nl)
            return;
        hs->lwps = nl;
        hs->cap  = ncap;
    }
    hs->lwps[hs->count++] = lwp;
}

static int pt_wait_bounded(pid_t pid, int *out_status) {
    int status = 0;
    for (unsigned i = 0; i < 8000u; i++) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r > 0) {
            if (out_status) *out_status = status;
            return 1;
        }
        if (r < 0 && errno != EINTR)
            return -1;
        usleep(250);
    }
    return 0;
}

static int pt_copy_mem(pid_t pid, int op, uint64_t addr, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0u;
    while (done < len) {
        size_t chunk = len - done;
        struct ptrace_io_desc iod;
        if (chunk > 0x1000u)
            chunk = 0x1000u;
        iod.piod_op   = op;
        iod.piod_offs = (void *)(uintptr_t)(addr + done);
        iod.piod_addr = p + done;
        iod.piod_len  = chunk;
        if (pt_raw(PT_IO, pid, (caddr_t)&iod, 0) != 0 || iod.piod_len == 0u)
            return -1;
        done += iod.piod_len;
    }
    return 0;
}

static int pt_verify_mem(pid_t pid, uint64_t addr, const uint8_t *want, size_t len,
                         const char *tag) {
    uint8_t rb[0x1000];
    size_t off = 0u;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > sizeof(rb))
            chunk = sizeof(rb);
        if (pt_copy_mem(pid, PIOD_READ_D, addr + off, rb, chunk) != 0) {
            logmsg("WARN", "xom_rx: PT_IO readback failed (%s +0x%zx, errno=%d)", tag, off, errno);
            return 0;
        }
        if (memcmp(rb, want + off, chunk) != 0) {
            size_t i;
            for (i = 0u; i < chunk; i++) {
                if (rb[i] != want[off + i])
                    break;
            }
            logmsg("WARN", "xom_rx: PT_IO readback mismatch (%s +0x%zx: got 0x%02x want 0x%02x)",
                   tag, off + i, (unsigned)rb[i], (unsigned)want[off + i]);
            return 0;
        }
        off += chunk;
    }
    return 1;
}

static int proc_verify_mem(uint32_t pid, uint64_t addr, const uint8_t *want, size_t len,
                           const char *tag) {
    uint8_t rb[0x1000];
    size_t off = 0u;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > sizeof(rb))
            chunk = sizeof(rb);
        if (proc_read(pid, addr + off, rb, (uint32_t)chunk) != 0) {
            logmsg("WARN", "xom_rx: post-detach readback failed (%s +0x%zx)", tag, off);
            return 0;
        }
        if (memcmp(rb, want + off, chunk) != 0) {
            size_t i;
            for (i = 0u; i < chunk; i++) {
                if (rb[i] != want[off + i])
                    break;
            }
            logmsg("WARN", "xom_rx: post-detach readback mismatch (%s +0x%zx: got 0x%02x want 0x%02x)",
                   tag, off + i, (unsigned)rb[i], (unsigned)want[off + i]);
            return 0;
        }
        off += chunk;
    }
    return 1;
}

static uint64_t resolve_libkern_syscall(uint32_t pid, int *out_one_step) {
    static const char *const NIDS[2] = { "HoLVWNanBBc", "W0xkN0+ZkCE" };
    uint32_t lk_h = 0;
    uint64_t nid_va = 0;
    uint8_t code[32];

    if (out_one_step) *out_one_step = 0;
    (void)kernel_dynlib_handle((pid_t)pid, "libkernel.sprx", &lk_h);

    for (unsigned ni = 0; ni < 2u && !nid_va; ni++) {
        intptr_t a = 0;
        if (lk_h) a = kernel_dynlib_resolve((pid_t)pid, lk_h, NIDS[ni]);
        if (a <= 0) a = kernel_dynlib_resolve((pid_t)pid, 1u, NIDS[ni]);
        if (a <= 0) a = kernel_dynlib_resolve((pid_t)pid, 0x2001u, NIDS[ni]);
        if (a > 0) nid_va = (uint64_t)a;
    }
    if (!nid_va)
        return 0;

    memset(code, 0x5a, sizeof(code));
    if (proc_read(pid, nid_va, code, (uint32_t)sizeof(code)) == 0) {
        int all_5a = 1;
        for (size_t i = 0; i < sizeof(code); i++) {
            if (code[i] != 0x5au) { all_5a = 0; break; }
        }
        if (!all_5a) {
            for (size_t i = 0; i + 1u < sizeof(code); i++) {
                if (code[i] == 0x0fu && code[i + 1u] == 0x05u) {
                    if (out_one_step) *out_one_step = 1;
                    return nid_va + (uint64_t)i;
                }
            }
        }
    }
    return nid_va + 0x0au;
}

static int pt_clear_step(pid_t step_pid) {
#ifdef PT_CLEARSTEP
    return pt_raw(PT_CLEARSTEP, step_pid, 0, 0);
#else
    (void)step_pid;
    return 0;
#endif
}

static int pt_wait_for_lwp(pid_t pid, pid_t step_pid, struct xom_hold_set *hs, int *out_st) {
    for (unsigned tries = 0u; tries < 16u; tries++) {
        int st = 0;
        if (pt_wait_bounded(pid, &st) != 1)
            return -1;
        if (out_st)
            *out_st = st;
        if (!WIFSTOPPED(st))
            return -1;
#ifdef PT_LWPINFO
        {
            struct ptrace_lwpinfo pl;
            memset(&pl, 0, sizeof(pl));
            if (pt_raw(PT_LWPINFO, pid, (caddr_t)&pl, (int)sizeof(pl)) == 0 &&
                pl.pl_lwpid > 0 && (pid_t)pl.pl_lwpid != step_pid) {
#ifdef PT_SUSPEND
                if (pt_raw(PT_SUSPEND, (pid_t)pl.pl_lwpid, 0, 0) == 0)
                    xom_hold_add(hs, (int)pl.pl_lwpid);
#endif
                if (pt_raw(PT_CONTINUE, (pid_t)pl.pl_lwpid, (caddr_t)1, 0) != 0)
                    return -1;
                continue;
            }
        }
#else
        (void)hs;
#endif
        return 1;
    }
    return -1;
}

static int pt_remote_syscall(pid_t pid, pid_t step_pid, struct xom_hold_set *hs,
                             uint64_t sc_va, int one_step,
                             int sysno, uint64_t a1, uint64_t a2, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6,
                             uint64_t *out_rax, int *out_cf) {
    struct reg bak, mod;
    int st = 0;

    if (out_rax) *out_rax = (uint64_t)-1;
    if (out_cf)  *out_cf  = 1;

    if (pt_raw(PT_GETREGS, step_pid, (caddr_t)&bak, 0) != 0)
        return -1;
    /* Never leave hardware Trap Flag (PSL_T) armed when restoring original regs. */
    bak.r_rflags &= ~(int64_t)0x100;

    memcpy(&mod, &bak, sizeof(mod));
    mod.r_rip     = (int64_t)sc_va;
    mod.r_rax     = (int64_t)sysno;
    mod.r_rdi     = (int64_t)a1;
    mod.r_rsi     = (int64_t)a2;
    mod.r_rdx     = (int64_t)a3;
    mod.r_r10     = (int64_t)a4;
    mod.r_r8      = (int64_t)a5;
    mod.r_r9      = (int64_t)a6;
    mod.r_rflags &= ~(int64_t)0x500; /* clear TF + DF for clean syscall entry */

    if (pt_raw(PT_SETREGS, step_pid, (caddr_t)&mod, 0) != 0)
        return -1;

    if (one_step) {
        if (pt_raw(PT_STEP, step_pid, (caddr_t)1, 0) != 0 ||
            pt_wait_for_lwp(pid, step_pid, hs, &st) != 1 ||
            WSTOPSIG(st) != SIGTRAP ||
            pt_raw(PT_GETREGS, step_pid, (caddr_t)&mod, 0) != 0) {
            logmsg("WARN", "xom_rx: PT_STEP(sys=%d) unexpected stop (st=0x%x)", sysno, st);
            (void)pt_clear_step(step_pid);
            (void)pt_raw(PT_SETREGS, step_pid, (caddr_t)&bak, 0);
            return -1;
        }
        (void)pt_clear_step(step_pid);
        if ((uint64_t)mod.r_rip != sc_va + 2ull) {
            logmsg("WARN", "xom_rx: PT_STEP(sys=%d) rip mismatch (got 0x%llx exp 0x%llx)",
                   sysno, (unsigned long long)mod.r_rip, (unsigned long long)(sc_va + 2ull));
            (void)pt_raw(PT_SETREGS, step_pid, (caddr_t)&bak, 0);
            return -1;
        }
    } else {
        int ok = 0;
        for (int s = 0; s < 6; s++) {
            if (pt_raw(PT_STEP, step_pid, (caddr_t)1, 0) != 0 ||
                pt_wait_for_lwp(pid, step_pid, hs, &st) != 1 ||
                WSTOPSIG(st) != SIGTRAP ||
                pt_raw(PT_GETREGS, step_pid, (caddr_t)&mod, 0) != 0) {
                (void)pt_clear_step(step_pid);
                (void)pt_raw(PT_SETREGS, step_pid, (caddr_t)&bak, 0);
                return -1;
            }
            (void)pt_clear_step(step_pid);
            if (mod.r_rsp > bak.r_rsp) {
                ok = 1;
                break;
            }
        }
        if (!ok) {
            (void)pt_raw(PT_SETREGS, step_pid, (caddr_t)&bak, 0);
            return -1;
        }
    }

    if (out_rax) *out_rax = (uint64_t)mod.r_rax;
    if (out_cf)  *out_cf  = (int)(mod.r_rflags & 1);
    if (pt_raw(PT_SETREGS, step_pid, (caddr_t)&bak, 0) != 0)
        return -1;
    return 0;
}

static int widen_vm_max_prot(uint32_t pid, uint64_t va, uint64_t len, uint16_t want_bits) {
    intptr_t kproc = kernel_get_proc((pid_t)pid);
    uint64_t vmspace = 0, cur = 0;
    unsigned long root_off = KERNEL_OFFSET_VMSPACE_P_ROOT ? KERNEL_OFFSET_VMSPACE_P_ROOT : 0x1d0ul;

    if (!kproc)
        return -1;
    if (kernel_copyout((intptr_t)(kproc + KERNEL_OFFSET_PROC_P_VMSPACE), &vmspace, 8) != 0 || !vmspace)
        return -1;
    if (kernel_copyout((intptr_t)(vmspace + root_off), &cur, 8) != 0 || !cur)
        return -1;

    for (int depth = 0; cur && depth < 256; depth++) {
        uint64_t start = 0, end = 0;
        if (kernel_copyout((intptr_t)(cur + 0x20), &start, 8) != 0 ||
            kernel_copyout((intptr_t)(cur + 0x28), &end, 8) != 0)
            return -1;
        if (va < start) {
            if (kernel_copyout((intptr_t)(cur + 0x10), &cur, 8) != 0)
                return -1;
        } else if (va >= end) {
            if (kernel_copyout((intptr_t)(cur + 0x18), &cur, 8) != 0)
                return -1;
        } else {
            break;
        }
    }
    if (!cur)
        return -1;

    uint64_t limit = va + len;
    for (int count = 0; cur && count < 64; count++) {
        uint64_t start = 0;
        uint16_t cur_max = 0;
        if (kernel_copyout((intptr_t)(cur + 0x20), &start, 8) != 0)
            return -1;
        if (start >= limit)
            break;
        if (kernel_copyout((intptr_t)(cur + 0x66), &cur_max, 2) != 0)
            return -1;
        uint16_t new_max = (uint16_t)(cur_max | want_bits);
        if (new_max != cur_max) {
            if (kernel_copyin(&new_max, (intptr_t)(cur + 0x66), 2) != 0)
                return -1;
        }
        if (kernel_copyout((intptr_t)(cur + 0x08), &cur, 8) != 0)
            return -1;
    }
    return 0;
}

static uint32_t query_vma_prot(uint32_t pid, uint64_t va) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;
    uint32_t prot = 0;

    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) != 0 || vm_sz == 0)
        return 0;
    vm_sz += vm_sz / 4u + 4096u;
    vm_buf = (uint8_t *)malloc(vm_sz);
    if (!vm_buf)
        return 0;
    if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) == 0) {
        for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
            struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
            if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
                break;
            ptr += (size_t)kv->kve_structsize;
            if (va >= kv->kve_start && va < kv->kve_end) {
                prot = (uint32_t)kv->kve_protection;
                break;
            }
        }
    }
    free(vm_buf);
    return prot;
}

/* Verify all 4 4KB pages of [rx_va, rx_va + 0x4000) have P=1, U=1, NX=0. */
static int verify_rx_pages_pte(uint32_t pid, uint64_t rx_va, uint64_t *out_pte0) {
    if (out_pte0) *out_pte0 = 0ull;
    for (uint64_t off = 0ull; off < XOM_ARENA_RX_SIZE; off += 0x1000ull) {
        uint64_t pte = 0ull;
        int rc = ptwalk_read_pte(pid, rx_va + off, &pte);
        if (off == 0ull && out_pte0)
            *out_pte0 = pte;
        if (rc != PTWALK_OK || (pte & 0x8000000000000005ull) != 0x5ull)
            return 0;
    }
    return 1;
}

/* Verify every 4KB page of [rw_va, rw_va + len) has P=1, RW=1, U=1. */
static int verify_rw_pages_pte(uint32_t pid, uint64_t rw_va, size_t len, uint64_t *out_pte0) {
    if (out_pte0) *out_pte0 = 0ull;
    for (uint64_t off = 0ull; off < (uint64_t)len; off += 0x1000ull) {
        uint64_t pte = 0ull;
        int rc = ptwalk_read_pte(pid, rw_va + off, &pte);
        if (off == 0ull && out_pte0)
            *out_pte0 = pte;
        if (rc != PTWALK_OK || (pte & 0x7ull) != 0x7ull)
            return 0;
    }
    return 1;
}

/* --- Build-agnostic .data.rel.ro GOT & vtable discovery --- */

struct xom_gots {
    /* Resolved dynamic library function VAs: */
    uint64_t fn_open, fn_is_supp, fn_configure;
    uint64_t fn_reg_bufs2, fn_submit_flip, fn_get_flip_st, fn_set_flip_rate, fn_unreg_bufs;
    uint64_t fn_alloc_dmem, fn_map_dmem, fn_dmem_size, fn_proc_time_us, fn_pth_create, fn_usleep;
    uint64_t fn_pad_rs, fn_pad_rd;
    uint64_t fn_submit_dcb, fn_agc_compute, fn_dcb_set_flip;
    /* Discovered .data.rel.ro GOT RVAs: */
    uint32_t got_open_rva[4];
    uint32_t got_open_n;
    uint32_t got_reg_rva, got_flip_rva, got_fst_rva, got_sfr_rva;
    uint32_t got_pad_rs_rva, got_pad_rd_rva;
    uint32_t got_agc_dcb_rva, got_agc_comp_rva, got_dcb_sf_rva;
    /* Discovered upscaler vtable RVAs & original .text target VAs: */
    uint32_t vt_pssr_rva, vt_taa_rva;
    uint64_t fn_pssr_exec, fn_taa2u_exec;
};

static void xom_resolve_dynlib_syms(uint32_t pid, struct xom_gots *g) {
    uint32_t vo_h = 0, pad_h = 0, lk_h = 0, agcd_h = 0, agc_h = 0;

    if (kernel_dynlib_handle((pid_t)pid, "libSceVideoOut.sprx", &vo_h) == 0 && vo_h) {
        g->fn_open          = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutOpen");
        g->fn_is_supp       = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutIsOutputSupported");
        g->fn_configure     = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutConfigureOutput");
        g->fn_reg_bufs2     = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutRegisterBuffers2");
        g->fn_submit_flip   = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutSubmitFlip");
        g->fn_get_flip_st   = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutGetFlipStatus");
        g->fn_set_flip_rate = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutSetFlipRate");
        g->fn_unreg_bufs    = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutUnregisterBuffers");
    }
    if (kernel_dynlib_handle((pid_t)pid, "libScePad.sprx", &pad_h) == 0 && pad_h) {
        g->fn_pad_rs = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, pad_h, "scePadReadState");
        g->fn_pad_rd = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, pad_h, "scePadRead");
    }
    if (kernel_dynlib_handle((pid_t)pid, "libkernel.sprx", &lk_h) == 0 && lk_h) {
        g->fn_alloc_dmem   = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, lk_h, "sceKernelAllocateDirectMemory");
        g->fn_map_dmem     = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, lk_h, "sceKernelMapDirectMemory");
        g->fn_dmem_size    = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, lk_h, "sceKernelGetDirectMemorySize");
        g->fn_proc_time_us = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, lk_h, "sceKernelGetProcessTime");
        g->fn_pth_create   = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, lk_h, "scePthreadCreate");
        g->fn_usleep       = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, lk_h, "sceKernelUsleep");
    }
    if ((kernel_dynlib_handle((pid_t)pid, "libSceAgcDriver.sprx", &agcd_h) == 0 && agcd_h) ||
        (kernel_dynlib_handle((pid_t)pid, "libSceAgcDriver.prx", &agcd_h) == 0 && agcd_h)) {
        /* Verified exact PS5 NIDs from GTA VI DT_JMPREL:
         *   UglJIZjGssM = sceAgcDriverSubmitDcb
         *   gSRnr79F8tQ = libSceAgcDriver async compute submit */
        intptr_t dcb  = kernel_dynlib_resolve((pid_t)pid, agcd_h, "UglJIZjGssM");
        intptr_t comp = kernel_dynlib_resolve((pid_t)pid, agcd_h, "gSRnr79F8tQ");
        if (dcb  > 0) g->fn_submit_dcb  = (uint64_t)dcb;
        if (comp > 0) g->fn_agc_compute = (uint64_t)comp;
    }
    if (kernel_dynlib_handle((pid_t)pid, "libSceAgc.sprx", &agc_h) == 0 && agc_h) {
        g->fn_dcb_set_flip = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, agc_h, "sceAgcDcbSetFlip");
        if (!g->fn_dcb_set_flip)
            g->fn_dcb_set_flip = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, agc_h, "sceAgcAcbSetFlip");
        if (!g->fn_dcb_set_flip)
            g->fn_dcb_set_flip = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, agc_h, "sceAgcSetFlip");
    }
}

static void xom_scan_got_qwords(const uint64_t *q, uint32_t nq, uint64_t base, uint64_t va,
                                uint64_t agcd_lo, uint64_t agcd_hi, struct xom_gots *g,
                                uint32_t agc_pair_rva[2], uint64_t agc_pair_fn[2],
                                uint32_t *agc_seen) {
    for (uint32_t i = 0; i < nq; i++) {
        uint64_t v = q[i];
        uint32_t rva = (uint32_t)((va - base) + (uint64_t)i * 8u);
        if (g->fn_open && v == g->fn_open && g->got_open_n < 4u)
            g->got_open_rva[g->got_open_n++] = rva;
        if (!g->got_reg_rva      && g->fn_reg_bufs2     && v == g->fn_reg_bufs2)     g->got_reg_rva      = rva;
        if (!g->got_flip_rva     && g->fn_submit_flip   && v == g->fn_submit_flip)   g->got_flip_rva     = rva;
        if (!g->got_fst_rva      && g->fn_get_flip_st   && v == g->fn_get_flip_st)   g->got_fst_rva      = rva;
        if (!g->got_sfr_rva      && g->fn_set_flip_rate && v == g->fn_set_flip_rate) g->got_sfr_rva      = rva;
        if (!g->got_pad_rs_rva   && g->fn_pad_rs        && v == g->fn_pad_rs)        g->got_pad_rs_rva   = rva;
        if (!g->got_pad_rd_rva   && g->fn_pad_rd        && v == g->fn_pad_rd)        g->got_pad_rd_rva   = rva;
        if (!g->got_agc_dcb_rva  && g->fn_submit_dcb    && v == g->fn_submit_dcb)    g->got_agc_dcb_rva  = rva;
        if (!g->got_agc_comp_rva && g->fn_agc_compute   && v == g->fn_agc_compute)   g->got_agc_comp_rva = rva;
        if (!g->got_dcb_sf_rva   && g->fn_dcb_set_flip  && v == g->fn_dcb_set_flip)  g->got_dcb_sf_rva   = rva;
        if (agcd_lo && v >= agcd_lo && v < agcd_hi) {
            if (*agc_seen < 2u) {
                agc_pair_rva[*agc_seen] = rva;
                agc_pair_fn[*agc_seen]  = v;
            }
            (*agc_seen)++;
        }
    }
}

static void xom_discover_gots_and_vtables(uint32_t pid, uint64_t base, struct xom_gots *g) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint32_t agcd_h = 0;
    uint64_t agcd_base = 0, agcd_lo = 0, agcd_hi = 0;
    uint64_t text_hi = base + 0x09000000ull;
    uint32_t agc_pair_rva[2] = { 0u, 0u };
    uint64_t agc_pair_fn[2]  = { 0ull, 0ull };
    uint32_t agc_seen = 0u;
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;

    memset(g, 0, sizeof(*g));
    xom_resolve_dynlib_syms(pid, g);

    if ((kernel_dynlib_handle((pid_t)pid, "libSceAgcDriver.sprx", &agcd_h) == 0 && agcd_h) ||
        (kernel_dynlib_handle((pid_t)pid, "libSceAgcDriver.prx", &agcd_h) == 0 && agcd_h)) {
        intptr_t mb = kernel_dynlib_mapbase_addr((pid_t)pid, agcd_h);
        if (mb > 0) agcd_base = (uint64_t)mb;
    }

    /* Fast path for mapped profiles: verify known PSSR/TAA2U vtables + scan only the
     * 8 KB DT_PLTGOT window (< 0.5 ms) so early-boot install beats sceVideoOutOpen(). */
    if (prof->pssr_exec_vtable_rva && prof->taa2u_exec_vtable_rva) {
        uint64_t vp = 0, vt = 0;
        if (proc_read(pid, base + prof->pssr_exec_vtable_rva,  (uint8_t *)&vp, 8u) == 0 &&
            proc_read(pid, base + prof->taa2u_exec_vtable_rva, (uint8_t *)&vt, 8u) == 0 &&
            vp == base + prof->pssr_exec_rva && vt == base + prof->taa2u_exec_rva) {
            g->vt_pssr_rva   = prof->pssr_exec_vtable_rva;
            g->vt_taa_rva    = prof->taa2u_exec_vtable_rva;
            g->fn_pssr_exec  = vp;
            g->fn_taa2u_exec = vt;
        }
    }
    if (prof->got_start_rva && prof->got_end_rva > prof->got_start_rva &&
        (prof->got_end_rva - prof->got_start_rva) <= 0x8000u) {
        uint64_t got_lo = base + prof->got_start_rva;
        uint64_t got_hi = base + prof->got_end_rva;
        for (uint64_t va = got_lo; va < got_hi; va += 0x1000ull) {
            uint64_t q[512];
            uint32_t chunk = (uint32_t)((got_hi - va < 0x1000ull) ? (got_hi - va) : 0x1000ull);
            if (proc_read(pid, va, (uint8_t *)q, chunk) == 0)
                xom_scan_got_qwords(q, chunk / 8u, base, va, 0ull, 0ull, g,
                                    agc_pair_rva, agc_pair_fn, &agc_seen);
        }
        if (g->got_reg_rva && g->got_flip_rva && g->got_fst_rva && g->got_sfr_rva &&
            (!g->fn_open || g->got_open_n > 0u) &&
            g->vt_pssr_rva && g->vt_taa_rva &&
            (!agcd_base || (g->got_agc_dcb_rva && g->got_agc_comp_rva)))
            return;
        /* Fast path incomplete; reset GOT slots before full .data.rel.ro scan to avoid dupes. */
        g->got_open_n = 0u;
        memset(g->got_open_rva, 0, sizeof(g->got_open_rva));
    }

    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) != 0 || vm_sz == 0)
        return;
    vm_sz += vm_sz / 4u + 4096u;
    vm_buf = (uint8_t *)malloc(vm_sz);
    if (!vm_buf)
        return;
    if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) != 0) {
        free(vm_buf);
        return;
    }

    for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
            break;
        ptr += (size_t)kv->kve_structsize;
        if (kv->kve_start == base && (kv->kve_protection & KVME_PROT_EXEC))
            text_hi = kv->kve_end;
        if (agcd_base && (kv->kve_protection & KVME_PROT_EXEC) &&
            kv->kve_start >= agcd_base && kv->kve_start - agcd_base <= 0x100000ull && !agcd_lo) {
            agcd_lo = kv->kve_start;
            agcd_hi = kv->kve_end;
        }
    }

    /* Scan eboot.bin .data.rel.ro VMAs (prot==KVME_PROT_READ, strictly never .text)
     * with a 64-qword overlap carry so vtables straddling a 4 KB page never miss. */
    for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        uint64_t q[512 + 64];
        size_t carry = 0u;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
            break;
        ptr += (size_t)kv->kve_structsize;
        if (kv->kve_protection != KVME_PROT_READ || kv->kve_end <= kv->kve_start)
            continue;
        if (kv->kve_start < base + 0x08000000ull || kv->kve_end > base + 0x0c000000ull)
            continue;
        /* Skip large .rodata (> 8 MB) — GOT & vtables live in .data.rel.ro (~5 MB). */
        if (kv->kve_end - kv->kve_start > 0x00800000ull)
            continue;

        for (uint64_t va = kv->kve_start; va < kv->kve_end; va += 0x1000ull) {
            uint32_t chunk = (uint32_t)((kv->kve_end - va < 0x1000ull) ? (kv->kve_end - va) : 0x1000ull);
            if (proc_read(pid, va, (uint8_t *)(q + carry), chunk) != 0) {
                carry = 0u;
                continue;
            }
            uint32_t nq = chunk / 8u;
            /* Scan newly read qwords for GOT slots: */
            xom_scan_got_qwords(q + carry, nq, base, va, agcd_lo, agcd_hi, g,
                                agc_pair_rva, agc_pair_fn, &agc_seen);
            /* Scan combined [carry + nq] window for PSSR/TAA2U vtables if not found yet: */
            {
                size_t total_q = carry + (size_t)nq;
                if (!g->vt_pssr_rva) {
                    size_t idx = 0u;
                    if (xom_find_upscaler_vtables_in_buf(q, total_q, base, text_hi, &idx)) {
                        uint64_t win_va = va - (uint64_t)carry * 8ull;
                        g->vt_pssr_rva   = (uint32_t)((win_va + (uint64_t)idx * 8ull) - base);
                        g->vt_taa_rva    = g->vt_pssr_rva + 0xa0u;
                        g->fn_pssr_exec  = q[idx];
                        g->fn_taa2u_exec = q[idx + 20u];
                    }
                }
                carry = (total_q >= 64u) ? 64u : total_q;
                if (carry > 0u)
                    memmove(q, q + (total_q - carry), carry * sizeof(uint64_t));
            }
        }
    }

    /* Fallback for AGC GOTs if kernel_dynlib_resolve returned 0:
     * 1) Mapped profile RVAs verified inside libSceAgcDriver exec range
     * 2) Adjacent pair agc_pair_rva[0..1] (+0x0 / +0x8) inside libSceAgcDriver exec range */
    if ((!g->got_agc_dcb_rva || !g->got_agc_comp_rva) && agcd_lo) {
        if (prof->agc_submit_dcb_got_rva && prof->agc_compute_got_rva) {
            uint64_t vd = 0, vc = 0;
            if (proc_read(pid, base + prof->agc_submit_dcb_got_rva, (uint8_t *)&vd, 8u) == 0 &&
                proc_read(pid, base + prof->agc_compute_got_rva,    (uint8_t *)&vc, 8u) == 0 &&
                vd >= agcd_lo && vd < agcd_hi && vc >= agcd_lo && vc < agcd_hi && vd != vc) {
                g->got_agc_dcb_rva  = prof->agc_submit_dcb_got_rva;
                g->got_agc_comp_rva = prof->agc_compute_got_rva;
                g->fn_submit_dcb    = vd;
                g->fn_agc_compute   = vc;
            }
        }
        if ((!g->got_agc_dcb_rva || !g->got_agc_comp_rva) &&
            agc_seen >= 2u && agc_pair_rva[1] == agc_pair_rva[0] + 8u &&
            agc_pair_fn[0] != agc_pair_fn[1]) {
            g->got_agc_dcb_rva  = agc_pair_rva[0];
            g->got_agc_comp_rva = agc_pair_rva[1];
            g->fn_submit_dcb    = agc_pair_fn[0];
            g->fn_agc_compute   = agc_pair_fn[1];
        }
    }

    free(vm_buf);
}

/* Detect if a previous ViceTuner instance already installed our 64 KB XOM RX arena. */
static int xom_detect_existing_arena(uint32_t pid, uint64_t base,
                                     const struct xom_gots *g, struct xom_rx_state *st) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint32_t reg_rva = prof->vo_reg_bufs2_got_rva;
    uint32_t flip_rva = prof->vo_submit_flip_got_rva;
    uint32_t fst_rva = prof->vo_get_flip_status_got_rva;
    uint32_t sfr_rva = prof->vo_set_flip_rate_got_rva;
    uint64_t cur_reg = 0, cur_flip = 0, cur_fst = 0, cur_sfr = 0;

    if (!reg_rva || !flip_rva || !fst_rva || !sfr_rva)
        return 0;
    if (proc_read(pid, base + reg_rva,  (uint8_t *)&cur_reg,  8u) != 0 ||
        proc_read(pid, base + flip_rva, (uint8_t *)&cur_flip, 8u) != 0 ||
        proc_read(pid, base + fst_rva,  (uint8_t *)&cur_fst,  8u) != 0 ||
        proc_read(pid, base + sfr_rva,  (uint8_t *)&cur_sfr,  8u) != 0)
        return 0;

    uint64_t arena = 0ull;
    int is_fg = 0, is_lfc = 0;
    if (cur_reg != 0ull && cur_reg != g->fn_reg_bufs2 && (cur_reg & 0xfffu) == FG_ENTRY_REG_BUFS2 &&
        cur_flip == cur_reg - FG_ENTRY_REG_BUFS2 + FG_ENTRY_SUBMIT_FLIP) {
        arena = cur_reg - FG_ENTRY_REG_BUFS2;
        uint32_t magic = 0u;
        uint64_t ctx_ptr = 0ull;
        if (proc_read(pid, arena + XOM_ARENA_FG_SYMS_OFF, (uint8_t *)&magic, 4u) == 0 &&
            proc_read(pid, arena + XOM_ARENA_FG_SYMS_OFF + 8u, (uint8_t *)&ctx_ptr, 8u) == 0 &&
            magic == FG_CTX_MAGIC && ctx_ptr == arena + XOM_ARENA_FG_CTX_OFF) {
            is_fg = 1;
        } else {
            arena = 0ull;
        }
    } else if (cur_fst != 0ull && cur_fst != g->fn_get_flip_st &&
               cur_sfr == cur_fst - LFC_ENTRY_GET_FLIP_STATUS + LFC_ENTRY_SET_FLIP_RATE &&
               cur_fst > XOM_ARENA_LFC_OFF) {
        arena = cur_fst - XOM_ARENA_LFC_OFF - LFC_ENTRY_GET_FLIP_STATUS;
        if ((arena & 0xfffu) == 0ull) {
            uint64_t fn_fst = 0ull;
            if (proc_read(pid, arena + XOM_ARENA_LFC_CTX_OFF + offsetof(struct lfc_rt_ctx, fn_get_flip_st),
                          (uint8_t *)&fn_fst, 8u) == 0 && fn_fst == g->fn_get_flip_st) {
                is_lfc = 1;
            } else {
                arena = 0ull;
            }
        } else {
            arena = 0ull;
        }
    }

    if (!arena)
        return 0;

    memset(st, 0, sizeof(*st));
    st->rx_active      = 1;
    st->fg_active      = is_fg;
    st->lfc_ready      = !is_fg;
    st->lfc_hooked     = is_lfc;
    st->reattached     = 1;
    st->arena_va       = arena;
    st->fg_ctrl_va     = arena + XOM_ARENA_FG_CTRL_OFF;
    st->fg_syms_va     = arena + XOM_ARENA_FG_SYMS_OFF;
    st->fg_ctx_va      = arena + XOM_ARENA_FG_CTX_OFF;
    st->lfc_ctx_va     = arena + XOM_ARENA_LFC_CTX_OFF;
    st->pad_btn_va     = arena + XOM_ARENA_PAD_BTN_OFF;
    st->f120_status_va = arena + XOM_ARENA_F120_ST_OFF;
    st->ft_ptr_va      = arena + XOM_ARENA_FT_PTR_OFF;
    st->ft_fallback_va = arena + XOM_ARENA_FT_FALLB_OFF;
    st->got_fst_rva    = fst_rva;
    st->got_sfr_rva    = sfr_rva;
    st->fn_get_flip_st   = g->fn_get_flip_st;
    st->fn_set_flip_rate = g->fn_set_flip_rate;
    {
        uint32_t f120 = 0u;
        if (proc_read(pid, st->f120_status_va, (uint8_t *)&f120, 4u) == 0 && f120 == 1u)
            st->hz120_active = 1;
    }
    logmsg("OK", "xom_rx: re-attached to live Retail XO RX arena @ 0x%llx (fg=%d lfc=%d hz120=%d)",
           (unsigned long long)arena, is_fg, is_lfc, st->hz120_active);
    return 1;
}

static int populate_arena_buffers(uint64_t arena_va, uint64_t eboot_base,
                                  const struct vt_config *cfg, const struct xom_gots *g,
                                  uint8_t rx_buf[XOM_ARENA_RX_SIZE],
                                  uint8_t syms_page[0x4000],
                                  uint8_t ctx_page[0x1000]) {
    const struct vt_build_profile *prof = vt_profile_get();
    struct force120_syms f120;
    struct fg_rt_ctrl ctrl;
    struct fg_rt_syms syms;
    struct lfc_rt_ctx lctx;
    uint8_t fg_blob[sizeof(FG_RUNTIME_BLOB)];
    uint8_t lfc_blob[sizeof(LFC_RUNTIME_BLOB)];
    uint8_t f120_cave[sizeof(FORCE120_CAVE)];
    uint8_t p120_stub[64];
    uint8_t pad_stub[48];
    uint32_t want_fps = cfg->fps ? cfg->fps : 60u;
    uint32_t fallback_us = 1000000u / want_fps;
    uint64_t ft_ptr = prof->g_target_frametime_us_rva
                          ? (eboot_base + prof->g_target_frametime_us_rva)
                          : (arena_va + XOM_ARENA_FT_FALLB_OFF);

    memset(rx_buf, 0xcc, XOM_ARENA_RX_SIZE);
    memset(syms_page, 0, 0x4000u);
    memset(ctx_page, 0, 0x1000u);

    /* 1. Relocate FG_RUNTIME_BLOB -> arena_va + XOM_ARENA_FG_SYMS_OFF */
    memcpy(fg_blob, FG_RUNTIME_BLOB, sizeof(fg_blob));
    if (patch_fg_blob_base(fg_blob, sizeof(fg_blob), arena_va + XOM_ARENA_FG_SYMS_OFF, NULL) != 1) {
        logmsg("WARN", "xom_rx: FG_RUNTIME_BLOB magic relocation failed");
        return 0;
    }
    memcpy(rx_buf + XOM_ARENA_FG_BLOB_OFF, fg_blob, sizeof(fg_blob));

    /* 2. Relocate LFC_RUNTIME_BLOB -> arena_va + XOM_ARENA_LFC_CTX_OFF */
    memcpy(lfc_blob, LFC_RUNTIME_BLOB, sizeof(lfc_blob));
    if (patch_fg_blob_base(lfc_blob, sizeof(lfc_blob), arena_va + XOM_ARENA_LFC_CTX_OFF, NULL) != 1) {
        logmsg("WARN", "xom_rx: LFC_RUNTIME_BLOB magic relocation failed");
        return 0;
    }
    memcpy(rx_buf + XOM_ARENA_LFC_OFF, lfc_blob, sizeof(lfc_blob));

    /* 3. Build FORCE120_CAVE using arena-relative offsets (exact RIP-rel disp32) */
    build_force120_cave_ex(f120_cave, XOM_ARENA_FORCE120_OFF,
                           XOM_ARENA_F120_SYMS_OFF, XOM_ARENA_F120_ST_OFF);
    memcpy(rx_buf + XOM_ARENA_FORCE120_OFF, f120_cave, sizeof(f120_cave));

    /* 4. Build PAUSE120 exec counter stubs (TAA2U at +0, PSSR at +32) */
    if (g->fn_taa2u_exec && g->fn_pssr_exec) {
        uint64_t cnt_va = arena_va + XOM_ARENA_FG_CTX_OFF + offsetof(struct fg_rt_ctx, exec_count);
        build_exec_cnt_stub(p120_stub,      cnt_va, g->fn_taa2u_exec);
        build_exec_cnt_stub(p120_stub + 32, cnt_va, g->fn_pssr_exec);
        memcpy(rx_buf + XOM_ARENA_PAUSE120_OFF, p120_stub, sizeof(p120_stub));
    }

    /* 5. Build PAD_BTN shortcut stub (used when FG is OFF) */
    if (g->fn_pad_rs) {
        build_pad_btn_stub(pad_stub, g->fn_pad_rs, arena_va + XOM_ARENA_PAD_BTN_OFF);
        memcpy(rx_buf + XOM_ARENA_PAD_STUB_OFF, pad_stub, sizeof(pad_stub));
    }

    /* 6. Populate force120_syms (leave zero when refresh_hz == 60 so fallback 120 Hz stays off) */
    memset(&f120, 0, sizeof(f120));
    if (cfg->refresh_hz != REFRESH_HZ_60) {
        f120.fn_open         = g->fn_open;
        f120.fn_is_supported = g->fn_is_supp;
        f120.fn_configure    = g->fn_configure;
    }
    memcpy(syms_page + (XOM_ARENA_F120_SYMS_OFF - 0x4000u), &f120, sizeof(f120));

    /* 7. Populate live fg_rt_ctrl */
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.fg_paused    = cfg->fg ? 0u : 1u;
    ctrl.atw_disabled = cfg->atw ? 0u : 1u;
    ctrl.fg_mode      = (cfg->fg_mode <= 3u) ? cfg->fg_mode : 1u;
    ctrl.pp_flags     = vt_pack_fg_pp_flags(cfg);
    memcpy(syms_page + (XOM_ARENA_FG_CTRL_OFF - 0x4000u), &ctrl, sizeof(ctrl));

    /* 8. Populate fg_rt_syms */
    memset(&syms, 0, sizeof(syms));
    syms.magic             = FG_CTX_MAGIC;
    syms.flags             = 15u;
    syms.base              = arena_va + XOM_ARENA_FG_CTX_OFF;
    syms.fn_reg_bufs2      = g->fn_reg_bufs2;
    syms.fn_submit_flip    = g->fn_submit_flip;
    syms.fn_taa2u_exec     = g->fn_taa2u_exec;
    syms.fn_pssr_exec      = g->fn_pssr_exec;
    syms.fn_alloc_dmem     = g->fn_alloc_dmem;
    syms.fn_map_dmem       = g->fn_map_dmem;
    syms.fn_dmem_size      = g->fn_dmem_size;
    syms.fn_proc_time_us   = g->fn_proc_time_us;
    syms.fn_get_flip_st    = g->fn_get_flip_st;
    syms.fn_set_flip_rate  = g->fn_set_flip_rate;
    syms.fn_agc_compute    = g->fn_agc_compute;
    syms.fn_pth_create     = g->fn_pth_create;
    syms.fn_usleep         = g->fn_usleep;
    memcpy(syms.thr_name, "fg_pace", 8);
    syms.out_w             = 3840u;
    syms.out_h             = 2160u;
    syms.inv_out_w_bits    = float_bits(1.0f / 3840.0f);
    syms.inv_out_h_bits    = float_bits(1.0f / 2160.0f);
    syms.half_out_w_bits   = float_bits(0.5f * 3840.0f);
    syms.half_out_h_bits   = float_bits(0.5f * 2160.0f);
    syms.tsc_khz           = (uint32_t)(sceKernelGetTscFrequency() / 1000ull);
    syms.shader_size       = (uint32_t)sizeof(FG_SHADER_BLOB);
    memcpy(syms.shader_code, FG_SHADER_BLOB, sizeof(FG_SHADER_BLOB));
    fg_fill_syms_tables(&syms);
    syms.fn_pad_read_state = g->got_pad_rs_rva ? g->fn_pad_rs : g->fn_pad_rd;
    syms.fn_unreg_bufs     = g->fn_unreg_bufs;
    syms.fn_submit_dcb     = g->fn_submit_dcb;
    syms.fn_dcb_set_flip   = g->fn_dcb_set_flip;
    memcpy(syms_page + (XOM_ARENA_FG_SYMS_OFF - 0x4000u), &syms, sizeof(syms));

    /* 9. Populate ctx page: fallback target_ft_us + pointer + initial lfc_rt_ctx */
    memcpy(ctx_page + (XOM_ARENA_FT_FALLB_OFF - 0x8000u), &fallback_us, sizeof(fallback_us));
    memcpy(ctx_page + (XOM_ARENA_FT_PTR_OFF   - 0x8000u), &ft_ptr, sizeof(ft_ptr));

    memset(&lctx, 0, sizeof(lctx));
    lctx.off               = 1u; /* armed OFF until xom_lfc_apply enables it */
    lctx.fn_get_flip_st    = g->fn_get_flip_st;
    lctx.fn_set_flip_rate  = g->fn_set_flip_rate;
    lctx.fn_next_flip_rate = g->fn_set_flip_rate;
    lctx.game_flip_rate    = xom_120hz_flip_rate_for_fps(want_fps);
    lctx.held_rate         = LFC_NO_RATE;
    lctx.tsc_freq          = sceKernelGetTscFrequency();
    memcpy(ctx_page + (XOM_ARENA_LFC_CTX_OFF - 0x8000u), &lctx, sizeof(lctx));
    return 1;
}

/* Query process thread count via 4 KB kbuf (PS5 kinfo_proc exceeds SDK sizeof(kinfo_proc)). */
static int xom_query_nlwp(uint32_t pid, size_t *out_sz) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };
    uint8_t kbuf[4096];
    struct kinfo_proc ki;
    size_t sz = sizeof(kbuf);
    size_t min_sz = offsetof(struct kinfo_proc, ki_numthreads) + sizeof(ki.ki_numthreads);

    if (out_sz) *out_sz = 0u;
    memset(kbuf, 0, sizeof(kbuf));
    if (sysctl(mib, 4, kbuf, &sz, NULL, 0) != 0 && errno != ENOMEM)
        return 0;
    if (sz < min_sz)
        return 0;
    if (out_sz) *out_sz = sz;
    memset(&ki, 0, sizeof(ki));
    memcpy(&ki, kbuf, sz < sizeof(ki) ? sz : sizeof(ki));
    return (int)ki.ki_numthreads;
}

static uint64_t xom_alloc_and_stage_arena(uint32_t pid, uint64_t base,
                                          const struct vt_config *cfg,
                                          const struct xom_gots *g,
                                          int *out_step_lwp) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint64_t text_hi = base + (prof->text_max_rva ? prof->text_max_rva : 0x09800000ull);
    struct pt_elev_ctx elev;
    struct xom_hold_set hs;
    uint8_t *rx_buf = NULL, *syms_page = NULL, *ctx_page = NULL;
    uint64_t sc_va = 0, arena_va = 0, pte0 = 0, rw_pte0 = 0;
    int one_step = 0, attached = 0, have_orig_regs = 0, found_eboot = 0;
    pid_t step_pid = (pid_t)pid;
    struct reg orig_regs;
    char step_name[32];

    memset(&hs, 0, sizeof(hs));
    memset(&orig_regs, 0, sizeof(orig_regs));
    step_name[0] = '\0';
    if (out_step_lwp)
        *out_step_lwp = 0;

    sc_va = resolve_libkern_syscall(pid, &one_step);
    if (!sc_va) {
        logmsg("WARN", "xom_rx: could not resolve libkernel syscall gadget; staying in Data-Only mode");
        return 0ull;
    }

    rx_buf    = (uint8_t *)malloc(XOM_ARENA_RX_SIZE);
    syms_page = (uint8_t *)malloc(0x4000u);
    ctx_page  = (uint8_t *)malloc(0x1000u);
    if (!rx_buf || !syms_page || !ctx_page) {
        free(rx_buf); free(syms_page); free(ctx_page);
        return 0ull;
    }

    if (pt_elev_enter(&elev) != 0) {
        logmsg("WARN", "xom_rx: ucred elevate failed; staying in Data-Only mode");
        free(rx_buf); free(syms_page); free(ctx_page);
        return 0ull;
    }

    /* Require a thread stopped in userland eboot.bin .text (never mid-syscall inside
     * libkernel.sprx, which can stall early PS5 process bootstrap after PT_STEP). */
    for (unsigned try_i = 0u; try_i < 16u && !found_eboot; try_i++) {
        int st = 0, nlwp = 0, lwp_tid = 0;
        int *lwps = NULL;
        int got = 0;

        if (kill((pid_t)pid, 0) != 0)
            break;
        if (pt_raw(PT_ATTACH, (pid_t)pid, 0, 0) != 0) {
            logmsg("WARN", "xom_rx: PT_ATTACH failed (errno=%d); staying in Data-Only mode", errno);
            break;
        }
        attached = 1;
        if (pt_wait_bounded((pid_t)pid, &st) != 1) {
            logmsg("WARN", "xom_rx: waitpid after PT_ATTACH failed");
            goto detach_out;
        }

        step_pid = (pid_t)pid;
        step_name[0] = '\0';
        have_orig_regs = 0;
        memset(&orig_regs, 0, sizeof(orig_regs));
#ifdef PT_LWPINFO
        {
            struct ptrace_lwpinfo pl;
            memset(&pl, 0, sizeof(pl));
            if (pt_raw(PT_LWPINFO, (pid_t)pid, (caddr_t)&pl, (int)sizeof(pl)) == 0 &&
                pl.pl_lwpid > 0) {
                lwp_tid = (int)pl.pl_lwpid;
                step_pid = (pid_t)pl.pl_lwpid;
                snprintf(step_name, sizeof(step_name), "%.*s",
                         (int)(sizeof(pl.pl_tdname) - 1u), pl.pl_tdname);
            }
        }
#endif
        nlwp = pt_raw(PT_GETNUMLWPS, (pid_t)pid, 0, 0);
        if (nlwp > 0) {
            lwps = (int *)malloc((size_t)nlwp * sizeof(int));
            if (lwps)
                got = pt_raw(PT_GETLWPLIST, (pid_t)pid, (caddr_t)lwps, nlwp);
        }

        /* 1. Prefer the stop LWP if it is already in userland eboot.bin .text: */
        if (lwp_tid > 0 && pt_raw(PT_GETREGS, (pid_t)lwp_tid, (caddr_t)&orig_regs, 0) == 0) {
            have_orig_regs = 1;
            if ((uint64_t)orig_regs.r_rip >= base && (uint64_t)orig_regs.r_rip < text_hi) {
                step_pid = (pid_t)lwp_tid;
                found_eboot = 1;
            }
        }
        /* 2. Otherwise scan all LWPs for a thread executing inside eboot.bin .text: */
        if (!found_eboot && lwps && got > 0) {
            for (int i = 0; i < got; i++) {
                struct reg cand;
                if (lwps[i] <= 0 || lwps[i] == lwp_tid)
                    continue;
                memset(&cand, 0, sizeof(cand));
                if (pt_raw(PT_GETREGS, (pid_t)lwps[i], (caddr_t)&cand, 0) == 0 &&
                    (uint64_t)cand.r_rip >= base && (uint64_t)cand.r_rip < text_hi) {
                    step_pid = (pid_t)lwps[i];
                    orig_regs = cand;
                    have_orig_regs = 1;
                    found_eboot = 1;
                    snprintf(step_name, sizeof(step_name), "lwp-eboot");
                    break;
                }
            }
        }

        if (!found_eboot) {
            if (try_i < 4u || try_i == 15u) {
                logmsg("INFO", "xom_rx: attach try %u/16: no eboot.bin userland LWP (nlwp=%d lwp=%d rip=0x%llx); clean detach & retry",
                       try_i + 1u, nlwp, lwp_tid, (unsigned long long)orig_regs.r_rip);
            }
            free(lwps);
            (void)pt_raw(PT_DETACH, (pid_t)pid, 0, 0);
            attached = 0;
            if (proc_is_stopped(pid))
                (void)kill((pid_t)pid, SIGCONT);
            usleep(15000);
            continue;
        }

#ifdef PT_SUSPEND
        if (lwps && got > 1) {
            for (int i = 0; i < got; i++) {
                if (lwps[i] <= 0 || lwps[i] == (int)step_pid)
                    continue;
                if (pt_raw(PT_SUSPEND, (pid_t)lwps[i], 0, 0) == 0)
                    xom_hold_add(&hs, lwps[i]);
            }
        }
#endif
        free(lwps);
        if (out_step_lwp)
            *out_step_lwp = (int)step_pid;
        logmsg("INFO", "xom_rx: attached (try=%u st=0x%x nlwp=%d lwp=%d step=%d(%s) rip=0x%llx rax=0x%llx rfl=0x%llx susp=%u sc=0x%llx/%d)",
               try_i + 1u, st, nlwp, lwp_tid, (int)step_pid, step_name[0] ? step_name : "?",
               (unsigned long long)orig_regs.r_rip, (unsigned long long)orig_regs.r_rax,
               (unsigned long long)orig_regs.r_rflags,
               hs.count, (unsigned long long)sc_va, one_step);
    }

    if (!found_eboot) {
        logmsg("WARN", "xom_rx: no userland eboot.bin LWP found after 16 clean tries; staying in Data-Only mode");
        goto detach_out;
    }

    /* Path A: MAP_PRIVATE | MAP_ANON (64 KB) */
    {
        uint64_t map_va = 0, rc_mp = 0, rc_ml = 0;
        int cf_map = 1, cf_mp = 1, cf_ml = 1, wrc = -1;

        if (pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_mmap,
                              0ull, (uint64_t)XOM_ARENA_SIZE,
                              (uint64_t)(PROT_READ | PROT_WRITE),
                              (uint64_t)(MAP_PRIVATE | MAP_ANON), (uint64_t)-1, 0ull,
                              &map_va, &cf_map) == 0 &&
            cf_map == 0 && map_va >= 0x100000ull && map_va < 0x0000800000000000ull) {

            if (populate_arena_buffers(map_va, base, cfg, g, rx_buf, syms_page, ctx_page) &&
                pt_copy_mem((pid_t)pid, PIOD_WRITE_D, map_va, rx_buf, XOM_ARENA_RX_SIZE) == 0 &&
                pt_copy_mem((pid_t)pid, PIOD_WRITE_D, map_va + 0x4000ull, syms_page, 0x4000u) == 0 &&
                pt_copy_mem((pid_t)pid, PIOD_WRITE_D, map_va + 0x8000ull, ctx_page,  0x1000u) == 0 &&
                pt_verify_mem((pid_t)pid, map_va, rx_buf, XOM_ARENA_RX_SIZE, "rx") &&
                pt_verify_mem((pid_t)pid, map_va + 0x4000ull, syms_page, 0x4000u, "syms") &&
                pt_verify_mem((pid_t)pid, map_va + 0x8000ull, ctx_page,  0x1000u, "ctx")) {

                wrc = widen_vm_max_prot(pid, map_va, XOM_ARENA_RX_SIZE,
                                        (uint16_t)(PROT_READ | PROT_EXEC));
                (void)pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_mprotect,
                                        map_va, XOM_ARENA_RX_SIZE,
                                        (uint64_t)(PROT_READ | PROT_EXEC),
                                        0, 0, 0, &rc_mp, &cf_mp);
                (void)pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_mlock,
                                        map_va, XOM_ARENA_SIZE, 0, 0, 0, 0, &rc_ml, &cf_ml);

                if (!verify_rx_pages_pte(pid, map_va, &pte0)) {
                    uint64_t rc_ms = 0;
                    int cf_ms = 1;
                    (void)kernel_mprotect((pid_t)pid, (intptr_t)map_va, XOM_ARENA_RX_SIZE,
                                          PROT_READ | PROT_EXEC);
                    (void)pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_msync,
                                            map_va, XOM_ARENA_RX_SIZE, (uint64_t)MS_SYNC,
                                            0, 0, 0, &rc_ms, &cf_ms);
                    (void)pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_mlock,
                                            map_va, XOM_ARENA_SIZE, 0, 0, 0, 0, &rc_ml, &cf_ml);
                }

                int rx_ok = verify_rx_pages_pte(pid, map_va, &pte0);
                int rw_ok = verify_rw_pages_pte(pid, map_va + 0x4000ull, 0x5000u, &rw_pte0);
                logmsg("INFO", "xom_rx: MAP_ANON va=0x%llx widen=%d mprot=(rc=%llu,cf=%d) mlock=(rc=%llu,cf=%d) rx_ok=%d(0x%llx) rw_ok=%d(0x%llx)",
                       (unsigned long long)map_va, wrc,
                       (unsigned long long)rc_mp, cf_mp,
                       (unsigned long long)rc_ml, cf_ml,
                       rx_ok, (unsigned long long)pte0,
                       rw_ok, (unsigned long long)rw_pte0);
                if (rx_ok && rw_ok) {
                    arena_va = map_va;
                } else {
                    logmsg("INFO", "xom_rx: MAP_ANON PTE check failed (rx=%d rw=%d); trying SHM_ANON", rx_ok, rw_ok);
                }
            }
        }
    }

    /* Path B fallback: SHM_ANON + MAP_SHARED */
    if (!arena_va) {
        uint64_t fd = 0, ft_rc = 0, shm_va = 0, cl_rc = 0, rc_mp = 0, rc_ml = 0;
        int cf_fd = 1, cf_ft = 1, cf_sm = 1, cf_cl = 1, cf_mp = 1, cf_ml = 1;
        if (pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_shm_open,
                              (uint64_t)(uintptr_t)SHM_ANON, (uint64_t)O_RDWR, 0,
                              0, 0, 0, &fd, &cf_fd) == 0 && cf_fd == 0 && (int64_t)fd >= 0) {
            (void)pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_ftruncate,
                                    fd, XOM_ARENA_SIZE, 0, 0, 0, 0, &ft_rc, &cf_ft);
            (void)pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_mmap,
                                    0ull, XOM_ARENA_SIZE, (uint64_t)(PROT_READ | PROT_WRITE),
                                    (uint64_t)MAP_SHARED, fd, 0ull, &shm_va, &cf_sm);
            (void)pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_close,
                                    fd, 0, 0, 0, 0, 0, &cl_rc, &cf_cl);
            if (cf_sm == 0 && shm_va >= 0x100000ull && shm_va < 0x0000800000000000ull) {
                if (populate_arena_buffers(shm_va, base, cfg, g, rx_buf, syms_page, ctx_page) &&
                    pt_copy_mem((pid_t)pid, PIOD_WRITE_D, shm_va, rx_buf, XOM_ARENA_RX_SIZE) == 0 &&
                    pt_copy_mem((pid_t)pid, PIOD_WRITE_D, shm_va + 0x4000ull, syms_page, 0x4000u) == 0 &&
                    pt_copy_mem((pid_t)pid, PIOD_WRITE_D, shm_va + 0x8000ull, ctx_page,  0x1000u) == 0 &&
                    pt_verify_mem((pid_t)pid, shm_va, rx_buf, XOM_ARENA_RX_SIZE, "shm_rx") &&
                    pt_verify_mem((pid_t)pid, shm_va + 0x4000ull, syms_page, 0x4000u, "shm_syms") &&
                    pt_verify_mem((pid_t)pid, shm_va + 0x8000ull, ctx_page,  0x1000u, "shm_ctx")) {
                    (void)widen_vm_max_prot(pid, shm_va, XOM_ARENA_RX_SIZE,
                                            (uint16_t)(PROT_READ | PROT_EXEC));
                    (void)pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_mprotect,
                                            shm_va, XOM_ARENA_RX_SIZE,
                                            (uint64_t)(PROT_READ | PROT_EXEC),
                                            0, 0, 0, &rc_mp, &cf_mp);
                    (void)kernel_mprotect((pid_t)pid, (intptr_t)shm_va, XOM_ARENA_RX_SIZE,
                                          PROT_READ | PROT_EXEC);
                    (void)pt_remote_syscall((pid_t)pid, step_pid, &hs, sc_va, one_step, SYS_mlock,
                                            shm_va, XOM_ARENA_SIZE, 0, 0, 0, 0, &rc_ml, &cf_ml);
                    if (verify_rx_pages_pte(pid, shm_va, &pte0) &&
                        verify_rw_pages_pte(pid, shm_va + 0x4000ull, 0x5000u, &rw_pte0))
                        arena_va = shm_va;
                }
            }
        }
    }

detach_out:
    if (attached) {
        int cs_rc = pt_clear_step(step_pid);
        int regs_ok = 0;
        struct reg fin_regs;
        memset(&fin_regs, 0, sizeof(fin_regs));
        if (have_orig_regs) {
            orig_regs.r_rflags &= ~(int64_t)0x100;
            if (pt_raw(PT_GETREGS, step_pid, (caddr_t)&fin_regs, 0) == 0) {
                regs_ok = (fin_regs.r_rip == orig_regs.r_rip &&
                           fin_regs.r_rax == orig_regs.r_rax &&
                           fin_regs.r_rsp == orig_regs.r_rsp &&
                           (fin_regs.r_rflags & 0x100) == 0) ? 1 : 0;
            }
            if (!regs_ok)
                (void)pt_raw(PT_SETREGS, step_pid, (caddr_t)&orig_regs, 0);
        }
        logmsg("INFO", "xom_rx: pre-detach step=%d clearstep=%d regs_ok=%d rip=0x%llx rfl=0x%llx held=%u",
               (int)step_pid, cs_rc, regs_ok,
               (unsigned long long)fin_regs.r_rip, (unsigned long long)fin_regs.r_rflags, hs.count);
#ifdef PT_RESUME
        {
            unsigned res_fail = 0u;
            for (unsigned i = 0u; i < hs.count; i++) {
                if (pt_raw(PT_RESUME, (pid_t)hs.lwps[i], 0, 0) != 0 && errno != ESRCH)
                    res_fail++;
            }
            if (res_fail > 0u)
                logmsg("WARN", "xom_rx: PT_RESUME failed on %u/%u threads", res_fail, hs.count);
        }
#endif
        if (pt_raw(PT_DETACH, (pid_t)pid, 0, 0) != 0)
            logmsg("WARN", "xom_rx: PT_DETACH failed (errno=%d)", errno);
        /* When step_pid != lwp_tid, FreeBSD PT_DETACH only clears td_xsig on p_xthread
         * (step_pid), leaving lwp_tid with pending SIGSTOP -> SSTOP (P_STOPPED_SIG).
         * Always send SIGCONT and confirm the process is no longer stopped. */
        {
            unsigned wakes = 0u;
            int still_stopped = 0;
            (void)kill((pid_t)pid, SIGCONT);
            wakes++;
            for (unsigned w = 0u; w < 10u; w++) {
                usleep(5000);
                still_stopped = proc_is_stopped(pid);
                if (!still_stopped && w >= 2u)
                    break;
                if (still_stopped) {
                    (void)kill((pid_t)pid, SIGCONT);
                    wakes++;
                }
            }
            if (still_stopped || wakes > 1u) {
                logmsg(still_stopped ? "WARN" : "INFO",
                       "xom_rx: post-detach wake (stopped=%d sigcont=%u)",
                       still_stopped, wakes);
            }
        }
    }
    free(hs.lwps);
    pt_elev_leave(&elev);

    if (!arena_va) {
        free(rx_buf);
        free(syms_page);
        free(ctx_page);
        logmsg("WARN", "xom_rx: remote RX allocation unavailable (no kstuff-ng/ElKerninoStuff or NX locked); staying in Data-Only mode");
        return 0ull;
    }

    /* Post-detach final hardware PTE + VMA + full byte readback verification before touching any GOT. */
    {
        uint32_t rx_prot   = query_vma_prot(pid, arena_va);
        uint32_t syms_prot = query_vma_prot(pid, arena_va + 0x4000ull);
        uint32_t ctx_prot  = query_vma_prot(pid, arena_va + 0x8000ull);
        int ok = ((rx_prot & KVME_PROT_EXEC) != 0u) &&
                 ((syms_prot & (KVME_PROT_READ | KVME_PROT_WRITE)) == (KVME_PROT_READ | KVME_PROT_WRITE)) &&
                 ((ctx_prot  & (KVME_PROT_READ | KVME_PROT_WRITE)) == (KVME_PROT_READ | KVME_PROT_WRITE)) &&
                 verify_rx_pages_pte(pid, arena_va, &pte0) &&
                 verify_rw_pages_pte(pid, arena_va + 0x4000ull, 0x5000u, &rw_pte0) &&
                 proc_verify_mem(pid, arena_va, rx_buf, XOM_ARENA_RX_SIZE, "rx") &&
                 proc_verify_mem(pid, arena_va + 0x4000ull, syms_page, 0x4000u, "syms") &&
                 proc_verify_mem(pid, arena_va + 0x8000ull, ctx_page,  0x1000u, "ctx");
        free(rx_buf);
        free(syms_page);
        free(ctx_page);
        if (!ok) {
            logmsg("WARN", "xom_rx: post-detach verify failed (prot rx=0x%x syms=0x%x ctx=0x%x pte0=0x%llx rw_pte=0x%llx); staying in Data-Only mode",
                   (unsigned)rx_prot, (unsigned)syms_prot, (unsigned)ctx_prot,
                   (unsigned long long)pte0, (unsigned long long)rw_pte0);
            return 0ull;
        }
        logmsg("OK", "xom_rx: allocated 64 KB RX arena @ 0x%llx (prot rx=0x%x rw=0x%x pte0=0x%llx rw_pte=0x%llx, 4/4 RX + 5/5 RW + 36KB readback OK)",
               (unsigned long long)arena_va, (unsigned)rx_prot, (unsigned)syms_prot,
               (unsigned long long)pte0, (unsigned long long)rw_pte0);
    }
    return arena_va;
}

int xom_install_rx_runtime(uint32_t pid, uint64_t base, const struct vt_config *cfg,
                           int already_open, int dmem_reserved,
                           struct xom_rx_state *out_st) {
    struct xom_gots g;
    int want_fg = (!already_open && cfg->fg && dmem_reserved);
    int want_f120 = (!already_open && cfg->refresh_hz != REFRESH_HZ_60);
    unsigned tries;
    uint64_t arena_va;

    memset(out_st, 0, sizeof(*out_st));
    memset(&g, 0, sizeof(g));

    if (already_open && cfg->fg)
        logmsg("INFO", "xom_rx: GTAVI already open; installing Shortcuts/Pause120/LFC (start GTAVI after ViceTuner for FrameGen & 120 Hz)");
    else if (!already_open && cfg->fg && !dmem_reserved)
        logmsg("WARN", "xom_rx: 64 MB Direct Memory not reserved; skipping FrameGen (120 Hz/LFC/Shortcuts still active)");

    /* Poll until ld-elf finishes loading libSceVideoOut (+ libSceAgcDriver) and relocating GOTs. */
    {
        const struct vt_build_profile *prof = vt_profile_get();
        int has_fast_got = (prof->got_start_rva != 0u && prof->got_end_rva > prof->got_start_rva);
        for (tries = 0; tries < FORCE120_SYM_TRIES; tries++) {
            if (kill((pid_t)pid, 0) != 0)
                return 0;

            /* Check if a previous ViceTuner instance already hooked this process: */
            xom_resolve_dynlib_syms(pid, &g);
            if (g.fn_reg_bufs2 && g.fn_get_flip_st && xom_detect_existing_arena(pid, base, &g, out_st))
                return 1;

            {
                uint32_t agcd_h = 0u;
                int has_agcd = !want_fg ||
                    (kernel_dynlib_handle((pid_t)pid, "libSceAgcDriver.sprx", &agcd_h) == 0 && agcd_h != 0) ||
                    (kernel_dynlib_handle((pid_t)pid, "libSceAgcDriver.prx", &agcd_h) == 0 && agcd_h != 0);
                if (g.fn_reg_bufs2 && g.fn_submit_flip && g.fn_get_flip_st && has_agcd) {
                    /* Fast 8 KB GOT scan on mapped profiles every 5 ms; throttle 5 MB fallback scan to 50 ms. */
                    if (has_fast_got || (tries % 10u) == 0u || tries < 3u) {
                        xom_discover_gots_and_vtables(pid, base, &g);
                        if (g.got_reg_rva && g.got_flip_rva && g.got_fst_rva && g.got_sfr_rva &&
                            (!want_f120 || g.got_open_n > 0u) &&
                            (!want_fg || (g.got_agc_dcb_rva && g.got_agc_comp_rva && g.vt_pssr_rva && g.vt_taa_rva)))
                            break;
                    }
                }
            }
            usleep(FORCE120_SYM_USEC);
        }
    }

    if (!g.got_reg_rva || !g.got_fst_rva || !g.got_sfr_rva) {
        logmsg("WARN", "xom_rx: VideoOut GOTs not ready after %u ms; staying in Data-Only mode",
               tries * (FORCE120_SYM_USEC / 1000u));
        return 0;
    }

    logmsg("INFO", "xom_rx: discovered GOTs in %u ms: open=%u(0x%x) reg=0x%x flip=0x%x fst=0x%x sfr=0x%x "
           "agc=(0x%x,0x%x) dcb_sf=0x%x pad=0x%x vt=(0x%x,0x%x)",
           tries * (FORCE120_SYM_USEC / 1000u),
           g.got_open_n, g.got_open_rva[0], g.got_reg_rva, g.got_flip_rva,
           g.got_fst_rva, g.got_sfr_rva,
           g.got_agc_dcb_rva, g.got_agc_comp_rva, g.got_dcb_sf_rva,
           g.got_pad_rs_rva ? g.got_pad_rs_rva : g.got_pad_rd_rva,
           g.vt_pssr_rva, g.vt_taa_rva);

    /* Post-boot RX install runs after fwTimer locks (nlwp ~59), avoiding the
     * early-boot nlwp<=18 PT_ATTACH bootstrap stall observed on retail XO FW 14.40. */
    if (!already_open) {
        const struct vt_build_profile *prof = vt_profile_get();
        int nlwp = 0;
        size_t ksz = 0u;
        uint32_t ft_us = 0u;
        uint8_t lock_v = 0u;
        unsigned wt = 0u;
        for (wt = 0u; wt < 240u; wt++) {
            if (kill((pid_t)pid, 0) != 0)
                return 0;
            nlwp = xom_query_nlwp(pid, &ksz);
            if (nlwp >= 45)
                break;
            usleep(10000);
        }
        if (prof->g_target_frametime_us_rva)
            (void)proc_read(pid, base + prof->g_target_frametime_us_rva, (uint8_t *)&ft_us, 4u);
        if (prof->g_applied_framelock_rva)
            (void)proc_read(pid, base + prof->g_applied_framelock_rva, &lock_v, 1u);
        logmsg("INFO", "xom_rx: threads ready (nlwp=%d ksz=%zu ft=%u lock=%u after %u ms)",
               nlwp, ksz, ft_us, (unsigned)lock_v, wt * 10u);
        if (nlwp < 2) {
            logmsg("WARN", "xom_rx: process still single-threaded (nlwp=%d); skipping PT_ATTACH",
                   nlwp);
            return 0;
        }
    }

    int step_lwp = 0;
    arena_va = xom_alloc_and_stage_arena(pid, base, cfg, &g, &step_lwp);
    if (!arena_va)
        return 0;

    out_st->rx_active      = 1;
    out_st->step_lwp       = step_lwp;
    out_st->arena_va       = arena_va;
    out_st->fg_ctrl_va     = arena_va + XOM_ARENA_FG_CTRL_OFF;
    out_st->fg_syms_va     = arena_va + XOM_ARENA_FG_SYMS_OFF;
    out_st->fg_ctx_va      = arena_va + XOM_ARENA_FG_CTX_OFF;
    out_st->lfc_ctx_va     = arena_va + XOM_ARENA_LFC_CTX_OFF;
    out_st->pad_btn_va     = arena_va + XOM_ARENA_PAD_BTN_OFF;
    out_st->f120_status_va = arena_va + XOM_ARENA_F120_ST_OFF;
    out_st->ft_ptr_va      = arena_va + XOM_ARENA_FT_PTR_OFF;
    out_st->ft_fallback_va = arena_va + XOM_ARENA_FT_FALLB_OFF;
    out_st->got_fst_rva    = g.got_fst_rva;
    out_st->got_sfr_rva    = g.got_sfr_rva;
    out_st->got_pad_rs_rva = g.got_pad_rs_rva;
    out_st->got_pad_rd_rva = g.got_pad_rd_rva;
    out_st->fn_get_flip_st   = g.fn_get_flip_st;
    out_st->fn_set_flip_rate = g.fn_set_flip_rate;
    out_st->fn_pad_rs        = g.fn_pad_rs;
    out_st->fn_pad_rd        = g.fn_pad_rd;

    /* Commit single-qword atomic GOT & vtable hooks directly (no second SIGSTOP right
     * after PT_DETACH; order GetFlipStatus/SetFlipRate/SubmitFlip before RegisterBuffers2). */

    /* 1. HDMI 120 Hz GOT hook (sceVideoOutOpen) */
    if (want_f120 && g.got_open_n > 0u && g.fn_open && g.fn_is_supp && g.fn_configure) {
        uint64_t f120_hook = arena_va + XOM_ARENA_FORCE120_OFF;
        unsigned hooked = 0u;
        for (unsigned i = 0; i < g.got_open_n; i++) {
            if (xom_hook_slot(pid, base + g.got_open_rva[i], g.fn_open, f120_hook))
                hooked++;
        }
        if (hooked > 0u) {
            out_st->f120_hooked = 1;
            logmsg("OK", "xom_rx: hooked %u sceVideoOutOpen GOT slot(s) -> 0x%llx (HDMI 120 Hz)",
                   hooked, (unsigned long long)f120_hook);
        }
    }

    /* 2. Frame Generation (transactional VideoOut + AGC + Pad + PSSR/TAA2U vtable hooks) */
    if (want_fg && g.got_reg_rva && g.got_flip_rva && g.got_fst_rva &&
        g.got_agc_dcb_rva && g.got_agc_comp_rva && g.vt_pssr_rva && g.vt_taa_rva &&
        g.fn_alloc_dmem && g.fn_map_dmem && g.fn_dmem_size && g.fn_proc_time_us &&
        g.fn_pth_create && g.fn_usleep) {
        uint64_t h_reg  = arena_va + FG_ENTRY_REG_BUFS2;
        uint64_t h_flip = arena_va + FG_ENTRY_SUBMIT_FLIP;
        uint64_t h_sfr  = arena_va + FG_ENTRY_SET_FLIP_RATE;
        uint64_t h_fst  = arena_va + FG_ENTRY_GET_FLIP_STATUS;
        int sfr_ok = 0, vo_ok = 0;

        if (xom_hook_slot(pid, base + g.got_fst_rva, g.fn_get_flip_st, h_fst)) {
            if (g.got_sfr_rva && g.fn_set_flip_rate)
                sfr_ok = xom_hook_slot(pid, base + g.got_sfr_rva, g.fn_set_flip_rate, h_sfr);
            if (xom_hook_slot(pid, base + g.got_flip_rva, g.fn_submit_flip, h_flip)) {
                if (xom_hook_slot(pid, base + g.got_reg_rva, g.fn_reg_bufs2, h_reg)) {
                    vo_ok = 1;
                } else {
                    (void)proc_write(pid, base + g.got_flip_rva, (const uint8_t *)&g.fn_submit_flip, 8u);
                    if (sfr_ok)
                        (void)proc_write(pid, base + g.got_sfr_rva, (const uint8_t *)&g.fn_set_flip_rate, 8u);
                    (void)proc_write(pid, base + g.got_fst_rva,  (const uint8_t *)&g.fn_get_flip_st, 8u);
                }
            } else {
                if (sfr_ok)
                    (void)proc_write(pid, base + g.got_sfr_rva, (const uint8_t *)&g.fn_set_flip_rate, 8u);
                (void)proc_write(pid, base + g.got_fst_rva, (const uint8_t *)&g.fn_get_flip_st, 8u);
            }
        }

        if (vo_ok) {
            out_st->fg_active = 1;
            logmsg("OK", "xom_rx: hooked VideoOut GOTs (RegBufs2/SubmitFlip/GetFlipStatus%s) -> FG @ 0x%llx",
                   sfr_ok ? "/SetFlipRate" : "", (unsigned long long)arena_va);

            if (xom_hook_slot(pid, base + g.got_agc_dcb_rva, g.fn_submit_dcb,
                              arena_va + FG_ENTRY_SUBMIT_DCB))
                logmsg("OK", "xom_rx: hooked SubmitDcb GOT 0x%x -> 0x%llx",
                       g.got_agc_dcb_rva, (unsigned long long)(arena_va + FG_ENTRY_SUBMIT_DCB));

            if (g.got_dcb_sf_rva && g.fn_dcb_set_flip &&
                xom_hook_slot(pid, base + g.got_dcb_sf_rva, g.fn_dcb_set_flip,
                              arena_va + FG_ENTRY_DCB_SET_FLIP)) {
                out_st->dcb_sf_hooked = 1;
                logmsg("OK", "xom_rx: hooked sceAgcDcbSetFlip GOT 0x%x -> 0x%llx",
                       g.got_dcb_sf_rva, (unsigned long long)(arena_va + FG_ENTRY_DCB_SET_FLIP));
            }

            if (g.got_pad_rs_rva && g.fn_pad_rs &&
                xom_hook_slot(pid, base + g.got_pad_rs_rva, g.fn_pad_rs,
                              arena_va + FG_ENTRY_PAD_READ_STATE)) {
                out_st->pad_hooked = 1;
                logmsg("OK", "xom_rx: hooked scePadReadState GOT 0x%x (ATW + Shortcuts)", g.got_pad_rs_rva);
            } else if (g.got_pad_rd_rva && g.fn_pad_rd &&
                       xom_hook_slot(pid, base + g.got_pad_rd_rva, g.fn_pad_rd,
                                     arena_va + FG_ENTRY_PAD_READ)) {
                out_st->pad_hooked = 1;
                logmsg("OK", "xom_rx: hooked scePadRead GOT 0x%x (ATW + Shortcuts)", g.got_pad_rd_rva);
            }

            if (xom_hook_slot(pid, base + g.vt_taa_rva, g.fn_taa2u_exec, arena_va + FG_ENTRY_TAA2U_EXEC))
                logmsg("OK", "xom_rx: hooked TAA2U::Execute vtable 0x%x -> 0x%llx",
                       g.vt_taa_rva, (unsigned long long)(arena_va + FG_ENTRY_TAA2U_EXEC));
            if (xom_hook_slot(pid, base + g.vt_pssr_rva, g.fn_pssr_exec, arena_va + FG_ENTRY_PSSR_EXEC))
                logmsg("OK", "xom_rx: hooked PSSR::Execute vtable 0x%x -> 0x%llx",
                       g.vt_pssr_rva, (unsigned long long)(arena_va + FG_ENTRY_PSSR_EXEC));
        } else {
            logmsg("WARN", "xom_rx: VideoOut GOT commit failed (rolled back cleanly)");
        }
    }

    /* 3. Non-FG session: hook Pause/Map 120 FPS counter stubs + DualSense Pad shortcut stub,
     *    and mark pre-staged LFC_RUNTIME_BLOB ready for xom_lfc_apply(). */
    if (!out_st->fg_active) {
        out_st->lfc_ready = (g.got_fst_rva && g.got_sfr_rva && g.fn_get_flip_st && g.fn_set_flip_rate) ? 1 : 0;
        if (g.vt_taa_rva && g.vt_pssr_rva && g.fn_taa2u_exec && g.fn_pssr_exec) {
            if (xom_hook_slot(pid, base + g.vt_taa_rva, g.fn_taa2u_exec,
                              arena_va + XOM_ARENA_PAUSE120_OFF))
                logmsg("OK", "xom_rx: pause120 hooked TAA2U::Execute vtable 0x%x", g.vt_taa_rva);
            if (xom_hook_slot(pid, base + g.vt_pssr_rva, g.fn_pssr_exec,
                              arena_va + XOM_ARENA_PAUSE120_OFF + 32ull))
                logmsg("OK", "xom_rx: pause120 hooked PSSR::Execute vtable 0x%x", g.vt_pssr_rva);
        }
        if (g.got_pad_rs_rva && g.fn_pad_rs &&
            xom_hook_slot(pid, base + g.got_pad_rs_rva, g.fn_pad_rs,
                          arena_va + XOM_ARENA_PAD_STUB_OFF)) {
            out_st->pad_hooked = 1;
            logmsg("OK", "xom_rx: shortcuts hooked scePadReadState GOT 0x%x", g.got_pad_rs_rva);
        }
    }

    return 1;
}

uint32_t xom_wait_force120_result(uint32_t pid, const struct xom_rx_state *st) {
    if (!st || !st->rx_active || !st->f120_status_va)
        return 0u;
    for (unsigned t = 0; t < FORCE120_WAIT_TRIES; t++) {
        uint32_t v = 0u;
        if (kill((pid_t)pid, 0) != 0)
            return 0u;
        if (proc_read(pid, st->f120_status_va, (uint8_t *)&v, 4u) == 0 && (v == 1u || v == 2u))
            return v;
        vt_bridge_poll((int)(FORCE120_WAIT_USEC / 1000u));
    }
    {
        int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };
        uint8_t kbuf[2048];
        struct kinfo_proc ki;
        size_t sz = sizeof(kbuf);
        uint32_t pad_btn = 0u;
        struct fg_rt_ctx fctx;
        memset(kbuf, 0, sizeof(kbuf));
        memset(&ki, 0, sizeof(ki));
        memset(&fctx, 0, sizeof(fctx));
        if (sysctl(mib, 4, kbuf, &sz, NULL, 0) == 0 && sz > 0u)
            memcpy(&ki, kbuf, sz < sizeof(ki) ? sz : sizeof(ki));
        if (st->pad_btn_va)
            (void)proc_read(pid, st->pad_btn_va, (uint8_t *)&pad_btn, 4u);
        if (st->fg_ctx_va)
            (void)proc_read(pid, st->fg_ctx_va, (uint8_t *)&fctx, (uint32_t)sizeof(fctx));
        logmsg("INFO", "xom_rx: wait120 diag ki_stat=%d ki_flag=0x%x nlwp=%d wm=%s reg=0x%x flips=%u execs=%u rate=%d pad=0x%x",
               (int)ki.ki_stat, (unsigned)ki.ki_flag, (int)ki.ki_numthreads,
               ki.ki_wmesg[0] ? ki.ki_wmesg : "-",
               fctx.reg_state, fctx.flip_count, fctx.exec_count, fctx.game_flip_rate, pad_btn);
    }
    return 0u;
}

int xom_lfc_apply(uint32_t pid, uint64_t base, struct xom_rx_state *st,
                  int want_lfc, uint32_t want_fps, int hz120_active) {
    if (!st || !st->rx_active || st->fg_active || !st->lfc_ready)
        return 0;

    if (!want_lfc || !hz120_active) {
        if (st->lfc_hooked) {
            uint32_t off = 1u;
            (void)proc_write_rw(pid, st->lfc_ctx_va + offsetof(struct lfc_rt_ctx, off),
                                (const uint8_t *)&off, 4u);
        }
        return 0;
    }

    int32_t game_rate = xom_120hz_flip_rate_for_fps(want_fps ? want_fps : 60u);

    if (st->lfc_hooked) {
        uint32_t off = 0u;
        (void)proc_write_rw(pid, st->lfc_ctx_va + offsetof(struct lfc_rt_ctx, game_flip_rate),
                            (const uint8_t *)&game_rate, 4u);
        (void)proc_write_rw(pid, st->lfc_ctx_va + offsetof(struct lfc_rt_ctx, off),
                            (const uint8_t *)&off, 4u);
        return 1;
    }

    /* First-time hook onto pre-staged LFC_RUNTIME_BLOB (zero ptrace needed!). */
    {
        struct lfc_rt_ctx ctx;
        uint64_t lfc_base = st->arena_va + XOM_ARENA_LFC_OFF;
        uint64_t cur_fst = 0, cur_sfr = 0;

        if (proc_read(pid, base + st->got_fst_rva, (uint8_t *)&cur_fst, 8u) != 0 ||
            proc_read(pid, base + st->got_sfr_rva, (uint8_t *)&cur_sfr, 8u) != 0)
            return 0;
        if (cur_fst != st->fn_get_flip_st || cur_sfr != st->fn_set_flip_rate) {
            logmsg("WARN", "xom_rx: lfc skipped (VideoOut GOTs changed: 0x%llx, 0x%llx)",
                   (unsigned long long)cur_fst, (unsigned long long)cur_sfr);
            return 0;
        }

        memset(&ctx, 0, sizeof(ctx));
        ctx.off               = 0u;
        ctx.fn_get_flip_st    = st->fn_get_flip_st;
        ctx.fn_set_flip_rate  = st->fn_set_flip_rate;
        ctx.fn_next_flip_rate = st->fn_set_flip_rate;
        ctx.game_flip_rate    = game_rate;
        ctx.held_rate         = LFC_NO_RATE;
        ctx.tsc_freq          = sceKernelGetTscFrequency();

        if (proc_write_rw(pid, st->lfc_ctx_va, (const uint8_t *)&ctx, (uint32_t)sizeof(ctx)) != 0)
            return 0;
        if (!xom_hook_slot(pid, base + st->got_sfr_rva, st->fn_set_flip_rate,
                           lfc_base + LFC_ENTRY_SET_FLIP_RATE))
            return 0;
        if (!xom_hook_slot(pid, base + st->got_fst_rva, st->fn_get_flip_st,
                           lfc_base + LFC_ENTRY_GET_FLIP_STATUS)) {
            (void)proc_write(pid, base + st->got_sfr_rva, (const uint8_t *)&st->fn_set_flip_rate, 8u);
            return 0;
        }

        st->lfc_hooked = 1;
        logmsg("OK", "xom_rx: VRR LFC active @ 0x%llx (game_flip_rate=%d)",
               (unsigned long long)lfc_base, game_rate);
        return 1;
    }
}

/* Late hookup for sceAgcDcbSetFlip if libSceAgc.sprx loaded after initial install. */
static int xom_try_late_dcb_set_flip(uint32_t pid, uint64_t base,
                                     struct xom_rx_state *st, uint64_t fg_buf_va) {
    static const char *const names[3] = {
        "sceAgcDcbSetFlip", "sceAgcAcbSetFlip", "sceAgcSetFlip"
    };
    uint32_t agc_h = 0;
    uint64_t fn = 0, hook_sf;
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;
    int hooked = 0;

    if (!fg_buf_va)
        return 0;
    if (kernel_dynlib_handle((pid_t)pid, "libSceAgc.sprx", &agc_h) != 0 || !agc_h)
        return 0;
    for (unsigned ni = 0; ni < 3u && !fn; ni++)
        fn = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, agc_h, names[ni]);
    if (!fn)
        return 1;

    if (proc_write_rw(pid, fg_buf_va + FG_SCRATCH_OFF + FG_SCHED_OFF +
                      offsetof(struct fg_pace_ctl, fn_dcb_set_flip),
                      (const uint8_t *)&fn, 8u) != 0)
        return 0;

    hook_sf = st->arena_va + FG_ENTRY_DCB_SET_FLIP;
    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) != 0 || vm_sz == 0)
        return 0;
    vm_sz += vm_sz / 4u + 4096u;
    vm_buf = (uint8_t *)malloc(vm_sz);
    if (!vm_buf)
        return 0;
    if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) == 0) {
        for (ptr = vm_buf; !hooked && ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
            struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
            if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
                break;
            ptr += (size_t)kv->kve_structsize;
            if (kv->kve_protection != KVME_PROT_READ || kv->kve_end <= kv->kve_start)
                continue;
            if (kv->kve_start < base + 0x08000000ull || kv->kve_end > base + 0x0c000000ull)
                continue;
            if (kv->kve_end - kv->kve_start > 0x00800000ull)
                continue;
            for (uint64_t va = kv->kve_start; !hooked && va < kv->kve_end; va += 0x1000ull) {
                uint64_t q[512];
                uint32_t chunk = (uint32_t)((kv->kve_end - va < 0x1000ull) ? (kv->kve_end - va) : 0x1000ull);
                if (proc_read(pid, va, (uint8_t *)q, chunk) != 0)
                    continue;
                for (uint32_t i = 0; i < chunk / 8u; i++) {
                    if (q[i] == hook_sf) {
                        hooked = 1;
                        break;
                    }
                    if (q[i] == fn) {
                        uint64_t slot_va = va + (uint64_t)i * 8u;
                        if (xom_hook_slot(pid, slot_va, fn, hook_sf)) {
                            logmsg("OK", "xom_rx: hooked sceAgcDcbSetFlip GOT 0x%x -> 0x%llx (late)",
                                   (unsigned)(slot_va - base), (unsigned long long)hook_sf);
                            hooked = 1;
                            break;
                        }
                    }
                }
            }
        }
    }
    free(vm_buf);
    if (hooked)
        st->dcb_sf_hooked = 1;
    return hooked;
}

void xom_fg_wait_and_dump(uint32_t pid, uint64_t base, struct xom_rx_state *st) {
    struct fg_rt_ctx ctx;
    unsigned t, sf_tries = 0u;
    int exited = 0;

    if (!st || !st->fg_active || !st->fg_ctx_va)
        return;

    memset(&ctx, 0, sizeof(ctx));
    for (t = 0; t < FG_RT_WAIT_TRIES * 2u; t++) {
        if (kill((pid_t)pid, 0) != 0) {
            exited = 1;
            break;
        }
        if (proc_read(pid, st->fg_ctx_va, (uint8_t *)&ctx, (uint32_t)sizeof(ctx)) == 0) {
            if (!st->dcb_sf_hooked && ctx.exec_count >= 10u && ctx.fg_buf_va != 0ull && (t % 25u) == 0u) {
                if (!xom_try_late_dcb_set_flip(pid, base, st, ctx.fg_buf_va) && ++sf_tries >= 10u) {
                    logmsg("INFO", "xom_rx: sceAgcDcbSetFlip GOT not found after 10 late tries");
                    st->dcb_sf_hooked = 1;
                }
            }
            if (ctx.exec_count >= 920u)
                break;
        }
        vt_bridge_poll((int)(FG_RT_WAIT_USEC / 1000u));
    }

    if (exited)
        logmsg("WARN", "xom_rx: game exited during FG warmup");

    logmsg("OK", "xom_rx: FG arena=0x%llx flips=%u execs=%u mode=%u (%s) dt=%u us avg=%u us reg=0x%x",
           (unsigned long long)st->arena_va, ctx.flip_count, ctx.exec_count, ctx.exec_mode,
           ctx.exec_mode == 6u ? "TAA2U" : (ctx.exec_mode == 5u ? "PSSR" : "?"),
           ctx.last_dt_us, ctx.avg_dt_us, ctx.reg_state);
    logmsg("OK", "xom_rx: FG buf[2..3] alloc_rc=0x%x map_rc=0x%x reg_rc=0x%x va=0x%llx phys=0x%llx",
           (unsigned)ctx.fg_alloc_rc, (unsigned)ctx.fg_map_rc, (unsigned)ctx.fg_buf_rc,
           (unsigned long long)ctx.fg_buf_va, (unsigned long long)ctx.fg_buf_phys);
    logmsg("OK", "xom_rx: FG rate=%d flip_rc=0x%x saw_buf2=%u pace thr_rc=0x%x gpu_rc=0x%x fg_flips=%u skips=%u seq=%u/%u",
           ctx.game_flip_rate, (unsigned)ctx.test_flip_rc, ctx.saw_buf2,
           (unsigned)ctx.pace_thr_rc, (unsigned)ctx.gpu_rc1,
           ctx.fg_flip_cnt, ctx.fg_skip_cnt, ctx.gpu_done_seq, ctx.pending_seq);
    if (ctx.fg_buf_va) {
        struct fg_pace_ctl sched;
        memset(&sched, 0, sizeof(sched));
        if (proc_read(pid, ctx.fg_buf_va + FG_SCRATCH_OFF + FG_SCHED_OFF,
                      (uint8_t *)&sched, (uint32_t)sizeof(sched)) == 0) {
            logmsg("OK", "xom_rx: hw_sched real_flips=%u paced_us=%u skip_why=(fence=%u gap=%u late=%u pend=%u rc=%u) sf=%u dcb=%u pad=%u",
                   sched.real_flips, sched.paced_frame_us,
                   sched.skip_fence, sched.skip_gap, sched.skip_late,
                   sched.skip_pend, sched.skip_rc,
                   sched.sf_calls, sched.dcb_calls, sched.pad_calls);
        }
    }
}

/* Read-only post-boot swapchain & VideoOut attribute probe (zero writes).
 * Locates GTA VI's already-registered swap_bufs[0..1] and 80-byte
 * SceVideoOutBufferAttribute2 so post-boot FrameGen can register buf[14..15]
 * at nlwp==59 without ever calling PT_ATTACH during early boot. */
static void xom_scan_rw_range_for_swapchain(uint32_t pid, uint64_t base,
                                            uint64_t lo, uint64_t hi, const char *tag,
                                            unsigned *attr_hits, unsigned *pair_hits) {
    uint8_t buf[0x1000u + 96u];
    uint64_t cur = lo & ~7ull;
    size_t carry = 0u;

    while (cur < hi && (*attr_hits < 4u || *pair_hits < 4u)) {
        uint64_t page_end = (cur & ~0xfffull) + 0x1000ull;
        uint64_t chunk_end = (page_end < hi) ? page_end : hi;
        uint32_t rd = (uint32_t)(chunk_end - cur);
        if (rd == 0u)
            break;
        if (proc_read(pid, cur, buf + carry, rd) == 0) {
            size_t total = carry + (size_t)rd;
            uint64_t win_va = cur - (uint64_t)carry;
            for (size_t off = 0u; off + 80u <= total; off += 4u) {
                if (*attr_hits < 4u) {
                    uint32_t w, h, p;
                    memcpy(&w, buf + off, 4u);
                    memcpy(&h, buf + off + 4u, 4u);
                    memcpy(&p, buf + off + 8u, 4u);
                    if (((w == 3840u && h == 2160u) || (w == 2560u && h == 1440u) ||
                         (w == 1920u && h == 1080u)) &&
                        (p == w || p == 0u)) {
                        /* Check nearby 8-byte slots for PS5 pixel format top byte 0x80/0x81 */
                        int fmt_off = -1;
                        uint64_t fmt_val = 0ull;
                        for (int d = -32; d <= 48; d += 4) {
                            if ((int)off + d >= 0 && (size_t)((int)off + d + 8) <= total) {
                                uint64_t fv;
                                memcpy(&fv, buf + (int)off + d, 8u);
                                uint8_t hi8 = (uint8_t)(fv >> 56);
                                if ((hi8 == 0x80u || hi8 == 0x81u) && (fv & 0x0000ffff00000000ull) != 0x0000ffff00000000ull) {
                                    fmt_off = d;
                                    fmt_val = fv;
                                    break;
                                }
                            }
                        }
                        if (fmt_off != -1) {
                            uint64_t hit_va = win_va + (uint64_t)off;
                            logmsg("INFO", "xom_pb: attr[%s] @ 0x%llx (+0x%llx) %ux%u p=%u fmt(%+d)=0x%016llx",
                                   tag, (unsigned long long)hit_va,
                                   (unsigned long long)(hit_va >= base ? hit_va - base : 0ull),
                                   w, h, p, fmt_off, (unsigned long long)fmt_val);
                            (*attr_hits)++;
                        }
                    }
                }
                if (*pair_hits < 4u && (off & 7u) == 0u && off + 40u <= total) {
                    uint64_t b0, b1_adj, b1_s32;
                    memcpy(&b0, buf + off, 8u);
                    if (b0 >= 0x100000000ull && b0 < 0x10000000000ull && (b0 & 0xffffull) == 0ull) {
                        memcpy(&b1_adj, buf + off + 8u, 8u);
                        memcpy(&b1_s32, buf + off + 32u, 8u);
                        for (int mode = 0; mode < 2; mode++) {
                            uint64_t b1 = mode ? b1_s32 : b1_adj;
                            if (b1 > b0 && (b1 & 0xffffull) == 0ull) {
                                uint64_t diff = b1 - b0;
                                if (diff >= 0x01f00000ull && diff <= 0x02400000ull &&
                                    proc_is_rw_va(pid, b0, 0x1000u) &&
                                    proc_is_rw_va(pid, b1, 0x1000u)) {
                                    uint64_t hit_va = win_va + (uint64_t)off;
                                    logmsg("INFO", "xom_pb: pair[%s,s%d] @ 0x%llx (+0x%llx) b0=0x%llx b1=0x%llx d=0x%llx",
                                           tag, mode ? 32 : 8, (unsigned long long)hit_va,
                                           (unsigned long long)(hit_va >= base ? hit_va - base : 0ull),
                                           (unsigned long long)b0, (unsigned long long)b1,
                                           (unsigned long long)diff);
                                    (*pair_hits)++;
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            carry = (total >= 88u) ? 88u : total;
            memmove(buf, buf + (total - carry), carry);
        } else {
            carry = 0u;
        }
        cur = chunk_end;
    }
}

void xom_probe_postboot_swapchain(uint32_t pid, uint64_t base) {
    uint32_t vo_h = 0u;
    uint64_t vo_base = 0ull;
    uint64_t fn_set_attr2 = 0ull, fn_res_st = 0ull;
    unsigned attr_hits = 0u, pair_hits = 0u;

    if (kernel_dynlib_handle((pid_t)pid, "libSceVideoOut.sprx", &vo_h) == 0 && vo_h) {
        intptr_t mb = kernel_dynlib_mapbase_addr((pid_t)pid, vo_h);
        if (mb > 0) vo_base = (uint64_t)mb;
        fn_set_attr2 = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutSetBufferAttribute2");
        fn_res_st    = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutGetResolutionStatus");
    }
    logmsg("INFO", "xom_pb: vo_base=0x%llx setAttr2=%d resSt=%d",
           (unsigned long long)vo_base, fn_set_attr2 ? 1 : 0, fn_res_st ? 1 : 0);

    /* 1. Scan libSceVideoOut.sprx RW VMAs + log 32-70 MB Direct Memory VMAs */
    {
        int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
        size_t vm_sz = 0u;
        uint8_t *vm_buf, *ptr;
        unsigned dmem_logged = 0u;
        if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) == 0 && vm_sz > 0u) {
            vm_sz += vm_sz / 4u + 4096u;
            vm_buf = (uint8_t *)malloc(vm_sz);
            if (vm_buf) {
                if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) == 0) {
                    for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
                        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
                        uint64_t sz;
                        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
                            break;
                        ptr += (size_t)kv->kve_structsize;
                        if (kv->kve_end <= kv->kve_start)
                            continue;
                        sz = kv->kve_end - kv->kve_start;
                        if (vo_base && kv->kve_start >= vo_base && kv->kve_start < vo_base + 0x400000ull &&
                            (kv->kve_protection & (KVME_PROT_READ | KVME_PROT_WRITE)) == (KVME_PROT_READ | KVME_PROT_WRITE) &&
                            !(kv->kve_protection & KVME_PROT_EXEC) && sz <= 0x200000ull) {
                            xom_scan_rw_range_for_swapchain(pid, vo_base, kv->kve_start, kv->kve_end,
                                                            "libvo", &attr_hits, &pair_hits);
                        }
                        if (dmem_logged < 6u && kv->kve_start >= 0x100000000ull &&
                            (kv->kve_protection & (KVME_PROT_READ | KVME_PROT_WRITE)) == (KVME_PROT_READ | KVME_PROT_WRITE) &&
                            !(kv->kve_protection & KVME_PROT_EXEC) &&
                            sz >= 0x01f00000ull && sz <= 0x04800000ull) {
                            logmsg("INFO", "xom_pb: gpu_vma[%u] 0x%llx..0x%llx (%llu MB)",
                                   dmem_logged, (unsigned long long)kv->kve_start,
                                   (unsigned long long)kv->kve_end, (unsigned long long)(sz >> 20));
                            dmem_logged++;
                        }
                    }
                }
                free(vm_buf);
            }
        }
    }

    /* 2. Scan eboot.bin RW .bss VMA for swapchain attribute & buffer pair */
    {
        uint32_t bss_lo = 0u, bss_hi = 0u;
        if (find_eboot_bss_vma(pid, base, &bss_lo, &bss_hi) && bss_hi > bss_lo) {
            xom_scan_rw_range_for_swapchain(pid, base, base + bss_lo, base + bss_hi,
                                            "bss", &attr_hits, &pair_hits);
        }
    }
    logmsg("INFO", "xom_pb: probe complete (attr_hits=%u pair_hits=%u)", attr_hits, pair_hits);
}

#else
int xom_reserve_rodata_heap2(uint32_t pid, uint64_t base, int want_fg) {
    (void)pid; (void)base; (void)want_fg; return 0;
}
int xom_install_rx_runtime(uint32_t pid, uint64_t base, const struct vt_config *cfg,
                           int already_open, int dmem_reserved,
                           struct xom_rx_state *out_st) {
    (void)pid; (void)base; (void)cfg; (void)already_open; (void)dmem_reserved;
    if (out_st) memset(out_st, 0, sizeof(*out_st));
    return 0;
}
uint32_t xom_wait_force120_result(uint32_t pid, const struct xom_rx_state *st) {
    (void)pid; (void)st; return 0u;
}
int xom_lfc_apply(uint32_t pid, uint64_t base, struct xom_rx_state *st,
                  int want_lfc, uint32_t want_fps, int hz120_active) {
    (void)pid; (void)base; (void)st; (void)want_lfc; (void)want_fps; (void)hz120_active;
    return 0;
}
void xom_fg_wait_and_dump(uint32_t pid, uint64_t base, struct xom_rx_state *st) {
    (void)pid; (void)base; (void)st;
}
void xom_probe_postboot_swapchain(uint32_t pid, uint64_t base) {
    (void)pid; (void)base;
}
#endif
