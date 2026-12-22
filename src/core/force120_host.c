/* force120_host.c -- Built-in HDMI 120 Hz GOT hook installer & result waiter. */
#include "force120_host.h"
#include "build_profile.h"
#include "patch_data.h"
#include "proc_io.h"

#include <signal.h>
#include <string.h>
#include <unistd.h>

#ifndef HOST_TEST
#include <ps5/kernel.h>

int region_clean_or_matches(const uint8_t *cur, const uint8_t *want, size_t len) {
    size_t i;
    int all_zero = 1, all_cc = 1;
    if (!memcmp(cur, want, len))
        return 1;
    for (i = 0; i < len; i++) {
        if (cur[i] != 0x00) all_zero = 0;
        if (cur[i] != 0xcc) all_cc = 0;
    }
    return (all_zero || all_cc) ? 0 : -1;
}

static int patch_videoout_got(uint32_t pid, uint64_t base,
                              uint64_t fn_open, uint64_t cave_va, int *already) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint64_t readback = 0;
    uint64_t page[512];
    uint32_t off;
    size_t i;
    int patched = 0;

    /* Scan the full GOT window so ALL sceVideoOutOpen GOT slots are hooked (#82). */
    for (off = prof->got_start_rva; off < prof->got_end_rva; off += (uint32_t)sizeof(page)) {
        if (proc_read(pid, base + off, (uint8_t *)page, (uint32_t)sizeof(page)))
            continue;
        for (i = 0; i < 512; i++) {
            uint64_t slot_va = base + off + (uint64_t)(i * 8u);
            if (page[i] == cave_va) {
                *already = 1;
                patched++;
            } else if (page[i] == fn_open) {
                if (!proc_write(pid, slot_va, (const uint8_t *)&cave_va, 8) &&
                    !proc_read(pid, slot_va, (uint8_t *)&readback, 8) &&
                    readback == cave_va) {
                    logmsg("OK", "force120hz: hooked GOT slot 0x%x -> 0x%llx",
                           off + (uint32_t)(i * 8u), (unsigned long long)cave_va);
                    patched++;
                }
            }
        }
    }
    return patched;
}

static int find_force120_cave(uint32_t pid, uint64_t base,
                              uint32_t *out_rva, uint8_t out_cave[sizeof(FORCE120_CAVE)],
                              int *out_st) {
    const struct vt_build_profile *prof = vt_profile_get();
    uint8_t cur[sizeof(FORCE120_CAVE)];
    uint8_t first[16];
    int have_first = 0;
    uint32_t rva;

    build_force120_cave_ex(out_cave, prof->force120_cave_rva,
                           prof->force120_sym_rva, prof->force120_status_rva);
    if (!proc_read(pid, base + prof->force120_cave_rva, cur, (uint32_t)sizeof(cur))) {
        int st = region_clean_or_matches(cur, out_cave, sizeof(cur));
        if (st >= 0) {
            *out_rva = prof->force120_cave_rva;
            *out_st = st;
            return 0;
        }
        memcpy(first, cur, sizeof(first));
        have_first = 1;
    }

    for (rva = prof->force120_cave_rva;
         rva + (uint32_t)sizeof(cur) <= prof->force120_cave_end;
         rva += 16u) {
        int st;
        if (rva == prof->force120_cave_rva)
            continue;
        if (proc_read(pid, base + rva, cur, (uint32_t)sizeof(cur)))
            continue;
        build_force120_cave_ex(out_cave, rva,
                               prof->force120_sym_rva, prof->force120_status_rva);
        st = region_clean_or_matches(cur, out_cave, sizeof(cur));
        if (st >= 0) {
            if (have_first)
                logmsg("INFO", "force120hz: 0x%x busy (%02x %02x %02x %02x %02x %02x %02x %02x), using cave 0x%x",
                       prof->force120_cave_rva,
                       first[0], first[1], first[2], first[3],
                       first[4], first[5], first[6], first[7], rva);
            *out_rva = rva;
            *out_st = st;
            return 0;
        }
    }

    if (have_first)
        logmsg("WARN", "force120hz: no free .text cave (0x%x: %02x %02x %02x %02x %02x %02x %02x %02x)",
               prof->force120_cave_rva,
               first[0], first[1], first[2], first[3],
               first[4], first[5], first[6], first[7]);
    return -1;
}

int install_force120hz(uint32_t pid, uint64_t base, int *frozen, int *already) {
    const struct vt_build_profile *prof = vt_profile_get();
    struct force120_syms syms;
    uint8_t want_cave[sizeof(FORCE120_CAVE)];
    uint8_t cur_cave[sizeof(FORCE120_CAVE)];
    uint8_t cur_syms[sizeof(syms)];
    uint8_t zero4[4] = { 0, 0, 0, 0 };
    uint32_t cave_rva = prof->force120_cave_rva;
    uint64_t cave_va = 0;
    uint64_t slot_val = 0;
    uint32_t vo_h = 0;
    unsigned tries, sym_ready_try = 0;
    int unfreezed_for_wait = 0;
    int cave_st = -1, sym_st, got_rc;

    memset(&syms, 0, sizeof(syms));
    for (tries = 0; tries < FORCE120_SYM_TRIES; tries++) {
        vo_h = 0;
        slot_val = 0;
        if (kernel_dynlib_handle((pid_t)pid, "libSceVideoOut.sprx", &vo_h) == 0 && vo_h != 0) {
            syms.fn_open = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutOpen");
            syms.fn_is_supported = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutIsOutputSupported");
            syms.fn_configure = (uint64_t)kernel_dynlib_dlsym((pid_t)pid, vo_h, "sceVideoOutConfigureOutput");
            if (syms.fn_open && syms.fn_is_supported && syms.fn_configure) {
                if (!sym_ready_try)
                    sym_ready_try = tries + 1u;
                if (!proc_read(pid, base + prof->force120_got_rva, (uint8_t *)&slot_val, 8) &&
                    slot_val != 0)
                    break;
                if (tries + 1u - sym_ready_try >= FORCE120_GOT_GRACE)
                    break;
            }
        }
        if (*frozen) {
            /* Let ld-elf run uninterrupted to load libSceVideoOut.sprx & relocate GOT. */
            kill((pid_t)pid, SIGCONT);
            *frozen = 0;
            unfreezed_for_wait = 1;
        }
        if (kill((pid_t)pid, 0) != 0)
            return 0;
        usleep(FORCE120_SYM_USEC);
    }

    if (!syms.fn_open || !syms.fn_is_supported || !syms.fn_configure) {
        logmsg("WARN", "force120hz: libSceVideoOut not ready after %u ms (vo_h=0x%x open=0x%llx supp=0x%llx cfg=0x%llx)",
               tries * (FORCE120_SYM_USEC / 1000u), vo_h,
               (unsigned long long)syms.fn_open,
               (unsigned long long)syms.fn_is_supported,
               (unsigned long long)syms.fn_configure);
        return 0;
    }
    if (tries > 0)
        logmsg("INFO", "force120hz: libSceVideoOut ready after %u ms (vo_h=0x%x)",
               tries * (FORCE120_SYM_USEC / 1000u), vo_h);
    if (unfreezed_for_wait && kill((pid_t)pid, SIGSTOP) == 0)
        *frozen = 1;

    if (proc_read(pid, base + prof->force120_sym_rva, cur_syms, (uint32_t)sizeof(cur_syms))) {
        logmsg("WARN", "force120hz: could not read RELRO/scratch padding");
        return 0;
    }
    sym_st = region_clean_or_matches(cur_syms, (const uint8_t *)&syms, sizeof(syms));
    if (sym_st < 0) {
        logmsg("WARN", "force120hz: unexpected bytes in RELRO/scratch padding");
        return 0;
    }
    if (find_force120_cave(pid, base, &cave_rva, want_cave, &cave_st) != 0)
        return 0;
    cave_va = base + cave_rva;

    if (sym_st == 0) {
        if (proc_write(pid, base + prof->force120_sym_rva, (const uint8_t *)&syms, (uint32_t)sizeof(syms)) ||
            proc_read(pid, base + prof->force120_sym_rva, cur_syms, (uint32_t)sizeof(cur_syms)) ||
            memcmp(cur_syms, &syms, sizeof(syms))) {
            logmsg("WARN", "force120hz: symbol table write failed");
            return 0;
        }
    }
    if (cave_st == 0) {
        if (proc_write(pid, cave_va, want_cave, (uint32_t)sizeof(want_cave)) ||
            proc_read(pid, cave_va, cur_cave, (uint32_t)sizeof(cur_cave)) ||
            memcmp(cur_cave, want_cave, sizeof(want_cave))) {
            logmsg("WARN", "force120hz: code cave write failed at 0x%x", cave_rva);
            return 0;
        }
    }

    if (sym_st == 0 || cave_st == 0)
        proc_write(pid, base + prof->force120_status_rva, zero4, 4);

    got_rc = patch_videoout_got(pid, base, syms.fn_open, cave_va, already);
    if (got_rc <= 0) {
        logmsg("WARN", "force120hz: sceVideoOutOpen GOT slot not found (slot=0x%llx open=0x%llx)",
               (unsigned long long)slot_val, (unsigned long long)syms.fn_open);
        return 0;
    }
    return 1;
}

uint32_t wait_force120hz_result(uint32_t pid, uint64_t base) {
    const struct vt_build_profile *prof = vt_profile_get();
    unsigned t;
    uint8_t buf[4];
    for (t = 0; t < FORCE120_WAIT_TRIES; t++) {
        uint32_t st = 0;
        if (kill((pid_t)pid, 0) != 0)
            return 0;
        if (!proc_read(pid, base + prof->force120_status_rva, buf, 4)) {
            st = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8) |
                 ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
            if (st == 1u || st == 2u)
                return st;
        }
        usleep(FORCE120_WAIT_USEC);
    }
    return 0;
}

#else
int region_clean_or_matches(const uint8_t *cur, const uint8_t *want, size_t len) {
    (void)cur; (void)want; (void)len; return 0;
}
int install_force120hz(uint32_t pid, uint64_t base, int *frozen, int *already) {
    (void)pid; (void)base; (void)frozen; (void)already; (void)FORCE120_CAVE; return 0;
}
uint32_t wait_force120hz_result(uint32_t pid, uint64_t base) {
    (void)pid; (void)base; return 0;
}
#endif
