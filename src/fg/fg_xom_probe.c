/* fg_xom_probe.c -- Retail XO FrameGen feasibility probe (host side).
 * Strictly gated: runs ONLY once per session when xom_mode==1 && cfg.fg==1.
 * Every milestone logs with "xom:" prefix (auto-fsync'd by ps5_sys.c).
 * Refuses to hook any GOT slot unless hardware PTE confirms P=1, U=1, NX=0. */
#include "fg_xom_probe.h"
#include "proc_io.h"
#include "ptwalk.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int fg_xom_probe_patch_magic(uint8_t *blob, size_t len, uint64_t rw_va) {
    uint64_t magic = FG_XOM_PROBE_BASE_MAGIC;
    uint8_t pat[8], rep[8];
    size_t i;
    int patched = 0;

    memcpy(pat, &magic, 8u);
    memcpy(rep, &rw_va, 8u);
    for (i = 0; i + 8u <= len; i++) {
        if (memcmp(blob + i, pat, 8u) == 0) {
            memcpy(blob + i, rep, 8u);
            patched++;
            i += 7u;
        }
    }
    return patched;
}

#ifndef HOST_TEST
#include <errno.h>
#include <fcntl.h>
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

#include "fg_xom_probe_blob.h"

extern unsigned long KERNEL_OFFSET_VMSPACE_P_ROOT;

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
    return (int)syscall(SYS_ptrace, req, pid, addr, data);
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
    struct ptrace_io_desc iod;
    iod.piod_op   = op;
    iod.piod_offs = (void *)(uintptr_t)addr;
    iod.piod_addr = buf;
    iod.piod_len  = len;
    return pt_raw(PT_IO, pid, (caddr_t)&iod, 0);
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

static int pt_remote_syscall(pid_t pid, pid_t step_pid, uint64_t sc_va, int one_step,
                             int sysno, uint64_t a1, uint64_t a2, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6,
                             uint64_t *out_rax, int *out_cf) {
    struct reg bak, mod;
    int st = 0;

    if (out_rax) *out_rax = (uint64_t)-1;
    if (out_cf)  *out_cf  = 1;

    if (pt_raw(PT_GETREGS, step_pid, (caddr_t)&bak, 0) != 0)
        return -1;

    memcpy(&mod, &bak, sizeof(mod));
    mod.r_rip = (int64_t)sc_va;
    mod.r_rax = (int64_t)sysno;
    mod.r_rdi = (int64_t)a1;
    mod.r_rsi = (int64_t)a2;
    mod.r_rdx = (int64_t)a3;
    mod.r_r10 = (int64_t)a4;
    mod.r_r8  = (int64_t)a5;
    mod.r_r9  = (int64_t)a6;

    if (pt_raw(PT_SETREGS, step_pid, (caddr_t)&mod, 0) != 0)
        return -1;

    if (one_step) {
        if (pt_raw(PT_STEP, step_pid, (caddr_t)1, 0) != 0 ||
            pt_wait_bounded(pid, &st) != 1 ||
            pt_raw(PT_GETREGS, step_pid, (caddr_t)&mod, 0) != 0) {
            (void)pt_raw(PT_SETREGS, step_pid, (caddr_t)&bak, 0);
            return -1;
        }
    } else {
        int ok = 0;
        for (int s = 0; s < 6; s++) {
            if (pt_raw(PT_STEP, step_pid, (caddr_t)1, 0) != 0 ||
                pt_wait_bounded(pid, &st) != 1 ||
                pt_raw(PT_GETREGS, step_pid, (caddr_t)&mod, 0) != 0) {
                (void)pt_raw(PT_SETREGS, step_pid, (caddr_t)&bak, 0);
                return -1;
            }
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

/* Widen vm_map_entry->max_protection (+0x66) for [va, va+len) so FreeBSD's real
 * SYS_mprotect accepts PROT_READ|PROT_EXEC and calls pmap_protect() cleanly. */
static int widen_vm_max_prot(uint32_t pid, uint64_t va, uint64_t len, uint16_t want_bits,
                             uint8_t *out_prot_before, uint16_t *out_max_before) {
    intptr_t kproc = kernel_get_proc((pid_t)pid);
    uint64_t vmspace = 0, cur = 0;
    unsigned long root_off = KERNEL_OFFSET_VMSPACE_P_ROOT ? KERNEL_OFFSET_VMSPACE_P_ROOT : 0x1d0ul;

    if (out_prot_before) *out_prot_before = 0;
    if (out_max_before)  *out_max_before  = 0;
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
    int first = 1;
    for (int count = 0; cur && count < 64; count++) {
        uint64_t start = 0;
        uint8_t  cur_prot = 0;
        uint16_t cur_max = 0;
        if (kernel_copyout((intptr_t)(cur + 0x20), &start, 8) != 0)
            return -1;
        if (start >= limit)
            break;
        if (kernel_copyout((intptr_t)(cur + 0x64), &cur_prot, 1) != 0 ||
            kernel_copyout((intptr_t)(cur + 0x66), &cur_max, 2) != 0)
            return -1;
        if (first) {
            if (out_prot_before) *out_prot_before = cur_prot;
            if (out_max_before)  *out_max_before  = cur_max;
            first = 0;
        }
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

struct stage1_hits {
    uint64_t fn_reg_bufs2, fn_submit_flip, fn_get_flip_st, fn_set_flip_rate;
    uint64_t fn_pad_rs, fn_pad_rd;
    uint64_t fn_dmem_sz, fn_alloc_dmem, fn_rel_dmem;
    uint32_t got_reg_rva, got_flip_rva, got_fst_rva, got_sfr_rva;
    uint32_t got_pad_rs_rva, got_pad_rd_rva;
    uint32_t got_agc_rva[2];
    uint32_t got_agc_n;
    uint32_t vt_pssr_rva, vt_taa_rva;
};

static void stage1_discover_gots_and_vtables(uint32_t pid, uint64_t base, struct stage1_hits *h) {
    uint32_t vo_h = 0, pad_h = 0, lk_h = 0, agcd_h = 0;
    uint64_t agcd_base = 0, agcd_lo = 0, agcd_hi = 0;
    uint64_t text_hi = base + 0x09000000ull;
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;

    memset(h, 0, sizeof(*h));

    if (kernel_dynlib_handle((pid_t)pid, "libSceVideoOut.sprx", &vo_h) == 0 && vo_h) {
        h->fn_reg_bufs2     = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutRegisterBuffers2");
        h->fn_submit_flip   = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutSubmitFlip");
        h->fn_get_flip_st   = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutGetFlipStatus");
        h->fn_set_flip_rate = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutSetFlipRate");
    }
    if (kernel_dynlib_handle((pid_t)pid, "libScePad.sprx", &pad_h) == 0 && pad_h) {
        h->fn_pad_rs = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, pad_h, "scePadReadState");
        h->fn_pad_rd = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, pad_h, "scePadRead");
    }
    if (kernel_dynlib_handle((pid_t)pid, "libkernel.sprx", &lk_h) == 0 && lk_h) {
        h->fn_dmem_sz    = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, lk_h, "sceKernelGetDirectMemorySize");
        h->fn_alloc_dmem = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, lk_h, "sceKernelAllocateDirectMemory");
        h->fn_rel_dmem   = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, lk_h, "sceKernelReleaseDirectMemory");
    }
    if ((kernel_dynlib_handle((pid_t)pid, "libSceAgcDriver.sprx", &agcd_h) == 0 && agcd_h) ||
        (kernel_dynlib_handle((pid_t)pid, "libSceAgcDriver.prx", &agcd_h) == 0 && agcd_h)) {
        intptr_t mb = kernel_dynlib_mapbase_addr((pid_t)pid, agcd_h);
        if (mb > 0) agcd_base = (uint64_t)mb;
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

    /* Pass 1: locate eboot .text upper bound and libSceAgcDriver exec range */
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

    /* Pass 2: scan eboot r-- (.data.rel.ro) VMAs in 4 KB chunks (zero .text reads) */
    for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
            break;
        ptr += (size_t)kv->kve_structsize;
        if (kv->kve_protection != KVME_PROT_READ || kv->kve_end <= kv->kve_start)
            continue;
        if (kv->kve_start < base + 0x08000000ull || kv->kve_end > base + 0x0c000000ull)
            continue;
        if (kv->kve_end - kv->kve_start > 0x02000000ull)
            continue;

        for (uint64_t va = kv->kve_start; va < kv->kve_end; va += 0x1000ull) {
            uint64_t q[512];
            uint32_t chunk = (uint32_t)((kv->kve_end - va < 0x1000ull) ? (kv->kve_end - va) : 0x1000ull);
            if (proc_read(pid, va, (uint8_t *)q, chunk) != 0)
                continue;
            uint32_t nq = chunk / 8u;
            for (uint32_t i = 0; i < nq; i++) {
                uint64_t v = q[i];
                uint32_t rva = (uint32_t)((va - base) + (uint64_t)i * 8u);
                if (!h->got_reg_rva  && h->fn_reg_bufs2     && v == h->fn_reg_bufs2)     h->got_reg_rva  = rva;
                if (!h->got_flip_rva && h->fn_submit_flip   && v == h->fn_submit_flip)   h->got_flip_rva = rva;
                if (!h->got_fst_rva  && h->fn_get_flip_st   && v == h->fn_get_flip_st)   h->got_fst_rva  = rva;
                if (!h->got_sfr_rva  && h->fn_set_flip_rate && v == h->fn_set_flip_rate) h->got_sfr_rva  = rva;
                if (!h->got_pad_rs_rva && h->fn_pad_rs      && v == h->fn_pad_rs)        h->got_pad_rs_rva = rva;
                if (!h->got_pad_rd_rva && h->fn_pad_rd      && v == h->fn_pad_rd)        h->got_pad_rd_rva = rva;
                if (agcd_lo && v >= agcd_lo && v < agcd_hi) {
                    if (h->got_agc_n < 2u)
                        h->got_agc_rva[h->got_agc_n] = rva;
                    h->got_agc_n++;
                }
                if (!h->vt_pssr_rva && i + 20u < nq &&
                    v >= base + 0x05000000ull && v < text_hi) {
                    uint64_t v2 = q[i + 20u]; /* +0xa0 stride: PSSR::Execute -> TAA2U::Execute */
                    if (v2 > v && (v2 - v) == 0x4200ull && v2 < text_hi) {
                        h->vt_pssr_rva = rva;
                        h->vt_taa_rva  = rva + 0xa0u;
                    }
                }
            }
        }
    }
    free(vm_buf);
}

void fg_xom_probe_run(uint32_t pid, uint64_t base) {
    struct stage1_hits h;
    struct pt_elev_ctx elev;
    uint8_t blob[sizeof(FG_XOM_PROBE_BLOB)];
    struct fg_xom_probe_rw rw_init, rw_res;
    uint64_t sc_va = 0, rx_va = 0, rw_va = 0, pte = 0;
    int one_step = 0, attached = 0, pte_rc = PTWALK_RESOLVE_FAILED;
    pid_t step_pid = (pid_t)pid;
    uint32_t vma_prot = 0;

    logmsg("INFO", "xom: fg_probe starting (pid=%u base=0x%llx blob=%uB)",
           pid, (unsigned long long)base, (unsigned)sizeof(blob));

    /* Stage 1: build-agnostic read-only GOT & vtable discovery */
    stage1_discover_gots_and_vtables(pid, base, &h);
    logmsg("INFO", "xom: fg_probe stage1 GOTs: reg=0x%x flip=0x%x fst=0x%x sfr=0x%x pad_rs=0x%x pad_rd=0x%x agc=%u(0x%x,0x%x) vt=(0x%x,0x%x)",
           h.got_reg_rva, h.got_flip_rva, h.got_fst_rva, h.got_sfr_rva,
           h.got_pad_rs_rva, h.got_pad_rd_rva,
           h.got_agc_n, h.got_agc_rva[0], h.got_agc_rva[1],
           h.vt_pssr_rva, h.vt_taa_rva);
    logmsg("INFO", "xom: fg_probe stage1 dmem_syms: sz=0x%llx alloc=0x%llx rel=0x%llx",
           (unsigned long long)h.fn_dmem_sz,
           (unsigned long long)h.fn_alloc_dmem,
           (unsigned long long)h.fn_rel_dmem);

    /* Stage 2: remote RW+RX allocation via ptrace syscall */
    sc_va = resolve_libkern_syscall(pid, &one_step);
    if (!sc_va) {
        logmsg("WARN", "xom: fg_probe stage2 failed: could not resolve libkernel syscall gadget");
        return;
    }
    logmsg("INFO", "xom: fg_probe stage2 syscall_gadget=0x%llx (mode=%s)",
           (unsigned long long)sc_va, one_step ? "1-step-0f05" : "ret-step");

    if (pt_elev_enter(&elev) != 0) {
        logmsg("WARN", "xom: fg_probe stage2 failed: ucred elevate error");
        return;
    }

    if (pt_raw(PT_ATTACH, (pid_t)pid, 0, 0) != 0) {
        logmsg("WARN", "xom: fg_probe stage2 PT_ATTACH failed (errno=%d)", errno);
        pt_elev_leave(&elev);
        return;
    }
    attached = 1;
    {
        int st = 0;
        int wr = pt_wait_bounded((pid_t)pid, &st);
        if (wr != 1) {
            logmsg("WARN", "xom: fg_probe stage2 waitpid after attach failed (rc=%d errno=%d)", wr, errno);
            goto detach_out;
        }
        int nlwp = pt_raw(PT_GETNUMLWPS, (pid_t)pid, 0, 0);
        if (nlwp > 0) {
            int *lwps = (int *)malloc((size_t)nlwp * sizeof(int));
            if (lwps) {
                if (pt_raw(PT_GETLWPLIST, (pid_t)pid, (caddr_t)lwps, nlwp) > 0 && lwps[0] > 0)
                    step_pid = (pid_t)lwps[0];
                free(lwps);
            }
        }
        logmsg("INFO", "xom: fg_probe stage2 attached (status=0x%x nlwp=%d step_pid=%d)",
               st, nlwp, (int)step_pid);
    }

    /* Initialize shared RW probe state before Path A / Path B */
    memset(&rw_init, 0, sizeof(rw_init));
    rw_init.fn_pad_read_state = h.got_pad_rs_rva ? h.fn_pad_rs : h.fn_pad_rd;
    rw_init.fn_dmem_size      = h.fn_dmem_sz;
    rw_init.fn_alloc_dmem     = h.fn_alloc_dmem;
    rw_init.fn_release_dmem   = h.fn_rel_dmem;
    rw_init.alloc64_rc        = -999;
    rw_init.alloc32_rc        = -999;
    rw_init.alloc16_rc        = -999;

    /* Path A: MAP_PRIVATE | MAP_ANON (32 KB = 16 KB RX page + 16 KB RW page) */
    {
        uint64_t map_va = 0, rc_mp = 0, rc_ml = 0;
        int cf_map = 1, cf_mp = 1, cf_ml = 1;
        uint8_t p_bef = 0;
        uint16_t m_bef = 0;
        int wrc = -1;

        if (pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_mmap,
                              0ull, 0x8000ull, (uint64_t)(PROT_READ | PROT_WRITE),
                              (uint64_t)(MAP_PRIVATE | MAP_ANON), (uint64_t)-1, 0ull,
                              &map_va, &cf_map) == 0 &&
            cf_map == 0 && map_va >= 0x100000ull && map_va < 0x0000800000000000ull) {
            rx_va = map_va;
            rw_va = map_va + 0x4000ull;

            memcpy(blob, FG_XOM_PROBE_BLOB, sizeof(blob));
            if (fg_xom_probe_patch_magic(blob, sizeof(blob), rw_va) != 1) {
                logmsg("WARN", "xom: fg_probe stage2 magic patch failed");
                rx_va = 0;
                goto detach_out;
            }

            if (pt_copy_mem((pid_t)pid, PIOD_WRITE_D, rx_va, blob, sizeof(blob)) != 0 ||
                pt_copy_mem((pid_t)pid, PIOD_WRITE_D, rw_va, &rw_init, sizeof(rw_init)) != 0) {
                logmsg("WARN", "xom: fg_probe stage2 PT_IO copyin failed (errno=%d)", errno);
                rx_va = 0;
                goto detach_out;
            }

            wrc = widen_vm_max_prot(pid, rx_va, 0x4000ull, (uint16_t)(PROT_READ | PROT_EXEC),
                                    &p_bef, &m_bef);
            (void)pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_mprotect,
                                    rx_va, 0x4000ull, (uint64_t)(PROT_READ | PROT_EXEC),
                                    0, 0, 0, &rc_mp, &cf_mp);
            (void)pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_mlock,
                                    map_va, 0x8000ull, 0, 0, 0, 0, &rc_ml, &cf_ml);
            pte_rc = ptwalk_read_pte(pid, rx_va, &pte);
            logmsg("INFO", "xom: fg_probe stage2 MAP_ANON va=0x%llx widen=%d(p=0x%x,max=0x%x) mprot=(rc=%llu,cf=%d) mlock=(rc=%llu,cf=%d) pte_rc=%d pte=0x%llx",
                   (unsigned long long)map_va, wrc, (unsigned)p_bef, (unsigned)m_bef,
                   (unsigned long long)rc_mp, cf_mp,
                   (unsigned long long)rc_ml, cf_ml,
                   pte_rc, (unsigned long long)pte);

            /* If SYS_mprotect failed or left NX=1, try elfldr's kernel_mprotect + msync */
            if (pte_rc != PTWALK_OK || (pte & 0x8000000000000005ull) != 0x5ull) {
                int km_rc = kernel_mprotect((pid_t)pid, (intptr_t)rx_va, 0x4000u,
                                            PROT_READ | PROT_EXEC);
                uint64_t rc_ms = 0;
                int cf_ms = 1;
                (void)pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_msync,
                                        rx_va, 0x4000ull, (uint64_t)MS_SYNC,
                                        0, 0, 0, &rc_ms, &cf_ms);
                (void)pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_mlock,
                                        rx_va, 0x4000ull, 0, 0, 0, 0, &rc_ml, &cf_ml);
                pte_rc = ptwalk_read_pte(pid, rx_va, &pte);
                logmsg("INFO", "xom: fg_probe stage2 kernel_mprotect=%d msync=(rc=%llu,cf=%d) pte_rc=%d pte=0x%llx",
                       km_rc, (unsigned long long)rc_ms, cf_ms, pte_rc, (unsigned long long)pte);
            }
        } else {
            logmsg("WARN", "xom: fg_probe stage2 SYS_mmap(MAP_ANON) failed (rax=0x%llx cf=%d)",
                   (unsigned long long)map_va, cf_map);
        }

        /* Path B fallback: shm_open(SHM_ANON) + ftruncate + mmap(MAP_SHARED) if MAP_ANON failed NX=0 */
        if (!rx_va || pte_rc != PTWALK_OK || (pte & 0x8000000000000005ull) != 0x5ull) {
            uint64_t fd = 0, ft_rc = 0, shm_va = 0, cl_rc = 0;
            int cf_fd = 1, cf_ft = 1, cf_sm = 1, cf_cl = 1;
            if (pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_shm_open,
                                  (uint64_t)(uintptr_t)SHM_ANON, (uint64_t)O_RDWR, 0,
                                  0, 0, 0, &fd, &cf_fd) == 0 && cf_fd == 0 && (int64_t)fd >= 0) {
                (void)pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_ftruncate,
                                        fd, 0x8000ull, 0, 0, 0, 0, &ft_rc, &cf_ft);
                (void)pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_mmap,
                                        0ull, 0x8000ull, (uint64_t)(PROT_READ | PROT_WRITE),
                                        (uint64_t)MAP_SHARED, fd, 0ull, &shm_va, &cf_sm);
                (void)pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_close,
                                        fd, 0, 0, 0, 0, 0, &cl_rc, &cf_cl);
                if (cf_sm == 0 && shm_va >= 0x100000ull && shm_va < 0x0000800000000000ull) {
                    uint64_t s_rx = shm_va, s_rw = shm_va + 0x4000ull, s_pte = 0;
                    int s_pte_rc;
                    memcpy(blob, FG_XOM_PROBE_BLOB, sizeof(blob));
                    if (fg_xom_probe_patch_magic(blob, sizeof(blob), s_rw) == 1 &&
                        pt_copy_mem((pid_t)pid, PIOD_WRITE_D, s_rx, blob, sizeof(blob)) == 0 &&
                        pt_copy_mem((pid_t)pid, PIOD_WRITE_D, s_rw, &rw_init, sizeof(rw_init)) == 0) {
                        wrc = widen_vm_max_prot(pid, s_rx, 0x4000ull, (uint16_t)(PROT_READ | PROT_EXEC),
                                                &p_bef, &m_bef);
                        (void)pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_mprotect,
                                                s_rx, 0x4000ull, (uint64_t)(PROT_READ | PROT_EXEC),
                                                0, 0, 0, &rc_mp, &cf_mp);
                        (void)kernel_mprotect((pid_t)pid, (intptr_t)s_rx, 0x4000u, PROT_READ | PROT_EXEC);
                        (void)pt_remote_syscall((pid_t)pid, step_pid, sc_va, one_step, SYS_mlock,
                                                shm_va, 0x8000ull, 0, 0, 0, 0, &rc_ml, &cf_ml);
                        s_pte_rc = ptwalk_read_pte(pid, s_rx, &s_pte);
                        logmsg("INFO", "xom: fg_probe stage2 SHM_ANON va=0x%llx fd=%lld ft_cf=%d widen=%d mprot=(rc=%llu,cf=%d) pte_rc=%d pte=0x%llx",
                               (unsigned long long)shm_va, (long long)fd, cf_ft, wrc,
                               (unsigned long long)rc_mp, cf_mp, s_pte_rc, (unsigned long long)s_pte);
                        if (s_pte_rc == PTWALK_OK && (s_pte & 0x8000000000000005ull) == 0x5ull) {
                            rx_va = s_rx;
                            rw_va = s_rw;
                            pte = s_pte;
                            pte_rc = s_pte_rc;
                        }
                    }
                } else {
                    logmsg("INFO", "xom: fg_probe stage2 SHM_ANON mmap failed (fd=%lld ft_cf=%d sm_rax=0x%llx sm_cf=%d)",
                           (long long)fd, cf_ft, (unsigned long long)shm_va, cf_sm);
                }
            } else {
                logmsg("INFO", "xom: fg_probe stage2 SYS_shm_open failed (rax=0x%llx cf=%d)",
                       (unsigned long long)fd, cf_fd);
            }
        }
    }

detach_out:
    if (attached) {
        int drc = pt_raw(PT_DETACH, (pid_t)pid, (caddr_t)1, 0);
        if (drc != 0)
            logmsg("WARN", "xom: fg_probe PT_DETACH failed (errno=%d)", errno);
    }
    pt_elev_leave(&elev);

    if (!rx_va || !rw_va)
        return;

    /* Stage 3: Strict PTE + VMA safety gate -> 1.5s live GOT exec + Direct Memory probe */
    vma_prot = query_vma_prot(pid, rx_va);
    pte_rc   = ptwalk_read_pte(pid, rx_va, &pte);
    logmsg("INFO", "xom: fg_probe stage3 verify rx_va=0x%llx vma_prot=0x%x pte=0x%llx (P=%u RW=%u U=%u NX=%u)",
           (unsigned long long)rx_va, (unsigned)vma_prot, (unsigned long long)pte,
           (unsigned)(pte & 1ull), (unsigned)((pte >> 1) & 1ull),
           (unsigned)((pte >> 2) & 1ull), (unsigned)((pte >> 63) & 1ull));

    if (!(vma_prot & KVME_PROT_EXEC) || pte_rc != PTWALK_OK ||
        (pte & 0x8000000000000005ull) != 0x5ull) {
        logmsg("WARN", "xom: fg_probe stage3 ABORTED live exec (RX page not executable: vma_prot=0x%x pte=0x%llx)",
               (unsigned)vma_prot, (unsigned long long)pte);
        return;
    }

    {
        uint32_t pad_rva = h.got_pad_rs_rva ? h.got_pad_rs_rva : h.got_pad_rd_rva;
        uint64_t orig_fn = h.got_pad_rs_rva ? h.fn_pad_rs      : h.fn_pad_rd;
        uint64_t slot_va, rb = 0, got_pte = 0;
        int got_pte_rc, restored = 0;

        if (!pad_rva || !orig_fn) {
            logmsg("WARN", "xom: fg_probe stage3 skipped: no scePad GOT slot found");
            return;
        }
        slot_va = base + pad_rva;
        got_pte_rc = ptwalk_read_pte(pid, slot_va, &got_pte);
        logmsg("INFO", "xom: fg_probe stage3 hooking %s GOT 0x%x (pte_rc=%d pte=0x%llx) -> 0x%llx",
               h.got_pad_rs_rva ? "scePadReadState" : "scePadRead",
               pad_rva, got_pte_rc, (unsigned long long)got_pte, (unsigned long long)rx_va);

        if (proc_write(pid, slot_va, (const uint8_t *)&rx_va, 8u) != 0 ||
            proc_read(pid, slot_va, (uint8_t *)&rb, 8u) != 0 || rb != rx_va) {
            (void)proc_write(pid, slot_va, (const uint8_t *)&orig_fn, 8u);
            logmsg("WARN", "xom: fg_probe stage3 GOT write/verify failed (rb=0x%llx)",
                   (unsigned long long)rb);
            return;
        }

        memset(&rw_res, 0, sizeof(rw_res));
        for (unsigned t = 0; t < 30u; t++) {
            usleep(50000);
            if (proc_read(pid, rw_va, (uint8_t *)&rw_res, (uint32_t)sizeof(rw_res)) == 0 &&
                rw_res.probe_state == 2u)
                break;
        }

        rb = 0;
        if (proc_write(pid, slot_va, (const uint8_t *)&orig_fn, 8u) == 0 &&
            proc_read(pid, slot_va, (uint8_t *)&rb, 8u) == 0 && rb == orig_fn)
            restored = 1;

        logmsg("OK", "xom: fg_probe RESULT: magic=0x%x hits=%u state=%u dmem=%lluMB "
               "alloc64=0x%x(rel=0x%x) alloc32=0x%x(rel=0x%x) alloc16=0x%x(rel=0x%x) got_restored=%d",
               rw_res.magic_ok, rw_res.hit_cnt, rw_res.probe_state,
               (unsigned long long)(rw_res.dmem_sz >> 20),
               (unsigned)rw_res.alloc64_rc, (unsigned)rw_res.rel64_rc,
               (unsigned)rw_res.alloc32_rc, (unsigned)rw_res.rel32_rc,
               (unsigned)rw_res.alloc16_rc, (unsigned)rw_res.rel16_rc,
               restored);
    }
}
#else
void fg_xom_probe_run(uint32_t pid, uint64_t base) {
    (void)pid; (void)base;
}
#endif
