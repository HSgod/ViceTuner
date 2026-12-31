/* ps5_sys.c -- PS5 OS integration: logging, notifications, single-instance lock,
 * process enumeration and target memory I/O. */
#include "ps5_sys.h"
#include "proc_io.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef HOST_TEST
#include <sys/sysctl.h>
#include <sys/user.h>
#include "ptwalk.h"
#include <ps5/kernel.h>
#include <ps5/klog.h>
#include <ps5/mdbg.h>
#ifndef SSTOP
#define SSTOP 4
#endif
#ifndef SZOMB
#define SZOMB 5
#endif
#ifndef P_STOPPED
#define P_STOPPED 0xe0000L
#endif
#endif

#define PID_PATH     "/system_tmp/gtavi-unlockfps.pid"
#define APP_INFO_LEN 0x100

typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;

#ifndef HOST_TEST
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
int sceKernelGetAppInfo(pid_t pid, void *info);
#endif

static FILE *g_log;
static struct timespec g_t0;
static int g_lock = -1;

void ps5_sys_init_clock(void) {
    clock_gettime(CLOCK_MONOTONIC, &g_t0);
}

unsigned long elapsed_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long)((long long)(t.tv_sec - g_t0.tv_sec) * 1000 +
                           (t.tv_nsec - g_t0.tv_nsec) / 1000000);
}

void ps5_log_open(const char *log_dir, const char *log_path) {
    char prev_path[192];
    mkdir(log_dir, 0777);
    if (log_path && snprintf(prev_path, sizeof(prev_path), "%s.prev", log_path) < (int)sizeof(prev_path))
        rename(log_path, prev_path);
    g_log = fopen(log_path, "w");
}

void ps5_log_flush(void) {
    if (g_log) {
        fflush(g_log);
        fsync(fileno(g_log));
    }
}

void ps5_sys_cleanup(void) {
    if (g_lock >= 0) {
        close(g_lock);
        g_lock = -1;
    }
    if (g_log) {
        fclose(g_log);
        g_log = NULL;
    }
}

void logmsg(const char *lvl, const char *fmt, ...) {
    char msg[256];
    unsigned long ms = elapsed_ms();
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (g_log) {
        fprintf(g_log, "[%4lu.%03lu] %-4s %s\n", ms / 1000, ms % 1000, lvl, msg);
        fflush(g_log);
        if (lvl && (strcmp(lvl, "WARN") == 0 || strcmp(lvl, "ERROR") == 0 ||
                    strcmp(lvl, "NOTE") == 0 || strncmp(msg, "xom:", 4) == 0)) {
            static unsigned long s_last_fsync_ms = 0;
            /* Rate-limit WARN/xom fsync() so tight error loops never hammer disk I/O during S4 (#146) */
            if (s_last_fsync_ms == 0 || ms - s_last_fsync_ms >= 250ul ||
                strcmp(lvl, "ERROR") == 0 || strcmp(lvl, "NOTE") == 0) {
                s_last_fsync_ms = ms;
                fsync(fileno(g_log));
            }
        }
    }
#ifndef HOST_TEST
    klog_printf("[vicetuner] %s %s\n", lvl, msg);
#else
    fprintf(stderr, "[vicetuner] %s %s\n", lvl, msg);
#endif
}

static void send_notification(const char *prefix, const char *fmt, va_list ap) {
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    int plen = snprintf(req.message, sizeof(req.message), "%s", prefix);
    if (plen >= 0 && (size_t)plen < sizeof(req.message))
        vsnprintf(req.message + plen, sizeof(req.message) - (size_t)plen, fmt, ap);
    logmsg("NOTE", "%s", req.message);
#ifndef HOST_TEST
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
#endif
}

void notify(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    send_notification("ViceTuner: ", fmt, ap);
    va_end(ap);
}

void notify_raw(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    send_notification("", fmt, ap);
    va_end(ap);
}

static void write_pid_file(void) {
#ifndef HOST_TEST
    char tmp[128];
    FILE *f;
    snprintf(tmp, sizeof(tmp), "%s.tmp", PID_PATH);
    f = fopen(tmp, "w");
    if (!f)
        return;
    if (fprintf(f, "%ld\n", (long)getpid()) > 0 && fflush(f) == 0 && fclose(f) == 0) {
        if (rename(tmp, PID_PATH) != 0)
            remove(tmp);
    } else {
        fclose(f);
        remove(tmp);
    }
#endif
}

static void stop_old_instance(const char *proc_name, int sig) {
#ifndef HOST_TEST
    pid_t me = getpid();
    pid_t file_pid = 0;
    FILE *f = fopen(PID_PATH, "r");
    if (f) {
        long p = 0;
        if (fscanf(f, "%ld", &p) == 1 && p > 0 && (pid_t)p != me)
            file_pid = (pid_t)p;
        fclose(f);
    }
    {
        int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
        size_t size = 0;
        uint8_t *buf, *ptr;
        if (!sysctl(mib, 4, NULL, &size, NULL, 0) && size > 0 && (buf = malloc(size))) {
            if (!sysctl(mib, 4, buf, &size, NULL, 0)) {
                for (ptr = buf; ptr < buf + size;) {
                    struct kinfo_proc *ki = (struct kinfo_proc *)ptr;
                    if (ki->ki_structsize <= 0)
                        break;
                    ptr += ki->ki_structsize;
                    if (ki->ki_pid <= 0 || ki->ki_pid == me)
                        continue;
                    /* Only signal a PID (including one from PID_PATH) after verifying its
                     * process identity matches proc_name, preventing recycled-PID kills. */
                    if (!strcmp(ki->ki_tdname, proc_name) || !strcmp(ki->ki_comm, proc_name)) {
                        kill(ki->ki_pid, sig);
                        if (ki->ki_pid == file_pid)
                            file_pid = 0;
                    }
                }
            }
            free(buf);
        }
    }
#else
    (void)proc_name;
    (void)sig;
#endif
}

int lock_instance(const char *proc_name, uint16_t lock_port, int *replaced) {
    struct sockaddr_in sa;
    int attempt;

    *replaced = 0;
    g_lock = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_lock < 0)
        return 0;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(lock_port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (!bind(g_lock, (struct sockaddr *)&sa, sizeof(sa))) {
        write_pid_file();
        return 0;
    }

    /* Issue #50: replace an older running daemon so updated config takes effect */
    stop_old_instance(proc_name, SIGTERM);
    for (attempt = 0; attempt < 26; attempt++) {
        if (attempt == 20)
            stop_old_instance(proc_name, SIGKILL);
        usleep(50000);
        if (!bind(g_lock, (struct sockaddr *)&sa, sizeof(sa))) {
            *replaced = 1;
            write_pid_file();
            return 0;
        }
    }

    close(g_lock);
    g_lock = -1;
    return -1;
}

int proc_read(uint32_t pid, uint64_t addr, uint8_t *out, uint32_t len) {
#ifndef HOST_TEST
    return mdbg_copyout((pid_t)pid, (intptr_t)addr, out, len) ? -1 : 0;
#else
    (void)pid; (void)addr; (void)out; (void)len;
    return -1;
#endif
}

int proc_write_rw(uint32_t pid, uint64_t addr, const uint8_t *data, uint32_t len) {
#ifndef HOST_TEST
    /* 1. Try mdbg_copyin() first (handles COW natively on FW < 8.40 / debug processes). */
    if (mdbg_copyin((pid_t)pid, data, (intptr_t)addr, len) == 0)
        return 0;
    /* 2. On FW >= 8.40 retail without kstuff, mdbg_copyin() is refused even on prot=0x3
     *    pages. Fall back to COW-safe ptwalk_write_rw_only(), which strictly requires
     *    PTE_RW=1 & PTE_USER=1 at every page-table level (never touches XOM or zero-page). */
    if ((kernel_get_fw_version() & 0xffff0000u) >= 0x08400000u) {
        int rc = ptwalk_write_rw_only(pid, addr, data, len);
        if (rc == PTWALK_OK)
            return 0;
        {
            static unsigned long s_last_rw_warn_ms = 0ul;
            static uint32_t      s_rw_suppressed   = 0u;
            unsigned long now = elapsed_ms();
            if (s_last_rw_warn_ms == 0ul || now - s_last_rw_warn_ms >= 10000ul) {
                uint32_t sup = s_rw_suppressed;
                s_last_rw_warn_ms = now;
                s_rw_suppressed   = 0u;
                if (sup > 0u)
                    logmsg("WARN", "xom: rw_write failed at 0x%llx (rc=%d, suppressed %u)",
                           (unsigned long long)addr, rc, sup);
                else
                    logmsg("WARN", "xom: rw_write failed at 0x%llx (rc=%d)",
                           (unsigned long long)addr, rc);
            } else {
                s_rw_suppressed++;
            }
        }
    }
    return -1;
#else
    (void)pid; (void)addr; (void)data; (void)len;
    return -1;
#endif
}

int proc_is_rw_va(uint32_t pid, uint64_t va, uint32_t len) {
#ifndef HOST_TEST
    struct rw_vma_entry {
        uint64_t start;
        uint64_t end;
    };
    static uint32_t             s_pid = 0u;
    static unsigned long        s_ms  = 0ul;
    static struct rw_vma_entry *s_vmas = NULL;
    static uint32_t             s_n   = 0u;
    static uint32_t             s_cap = 0u;
    static uint32_t             s_logged_pid = 0u;
    unsigned long now;
    uint32_t i;

    if (len == 0u || va < 0x100000ull || va + (uint64_t)len < va ||
        va + (uint64_t)len >= 0x0000800000000000ull)
        return 0;

    now = elapsed_ms();
    if (pid != s_pid || s_ms == 0ul || now - s_ms >= 1000ul) {
        int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
        size_t vm_sz = 0;
        uint8_t *vm_buf, *ptr;
        uint32_t total_vmas = 0u;
        uint64_t max_end = 0ull;
        s_pid = pid;
        s_ms  = now;
        s_n   = 0u;
        if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) == 0 && vm_sz > 0) {
            vm_sz += vm_sz / 4u + 4096u;
            vm_buf = (uint8_t *)malloc(vm_sz);
            if (vm_buf) {
                if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) == 0) {
                    for (ptr = vm_buf;
                         ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
                        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
                        uint32_t prot;
                        if (kv->kve_structsize <= 0 ||
                            ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
                            break;
                        ptr += (size_t)kv->kve_structsize;
                        total_vmas++;
                        if (kv->kve_end <= kv->kve_start)
                            continue;
                        prot = (uint32_t)kv->kve_protection;
                        if ((prot & (KVME_PROT_READ | KVME_PROT_WRITE | KVME_PROT_EXEC)) ==
                            (KVME_PROT_READ | KVME_PROT_WRITE)) {
                            if (kv->kve_end > max_end)
                                max_end = kv->kve_end;
                            if (s_n > 0u && s_vmas[s_n - 1u].end == kv->kve_start) {
                                s_vmas[s_n - 1u].end = kv->kve_end;
                                continue;
                            }
                            if (s_n >= s_cap) {
                                uint32_t new_cap = s_cap ? (s_cap * 2u) : 512u;
                                struct rw_vma_entry *nv = (struct rw_vma_entry *)realloc(
                                    s_vmas, (size_t)new_cap * sizeof(*nv));
                                if (!nv)
                                    break;
                                s_vmas = nv;
                                s_cap = new_cap;
                            }
                            s_vmas[s_n].start = kv->kve_start;
                            s_vmas[s_n].end   = kv->kve_end;
                            s_n++;
                        }
                    }
                }
                free(vm_buf);
            }
        }
        if (pid != s_logged_pid) {
            s_logged_pid = pid;
            logmsg("INFO", "xom: rw_vma_cache pid=%u rw=%u total=%u max=0x%llx",
                   pid, s_n, total_vmas, (unsigned long long)max_end);
        }
    }

    for (i = 0u; i < s_n; i++) {
        if (va >= s_vmas[i].start && va + (uint64_t)len <= s_vmas[i].end)
            return 1;
    }
    return 0;
#else
    (void)pid; (void)va; (void)len;
    return 1;
#endif
}

int proc_is_stopped(uint32_t pid) {
#ifndef HOST_TEST
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };
    uint8_t kbuf[4096];
    struct kinfo_proc ki;
    size_t sz = sizeof(kbuf);
    size_t min_sz = offsetof(struct kinfo_proc, ki_stat) + sizeof(ki.ki_stat);
    if ((int32_t)pid <= 0)
        return 0;
    memset(kbuf, 0, sizeof(kbuf));
    if (sysctl(mib, 4, kbuf, &sz, NULL, 0) != 0 && errno != ENOMEM)
        return 0;
    if (sz < min_sz)
        return 0;
    memset(&ki, 0, sizeof(ki));
    memcpy(&ki, kbuf, sz < sizeof(ki) ? sz : sizeof(ki));
    if (ki.ki_stat == SSTOP || ki.ki_stat == SZOMB || (ki.ki_flag & P_STOPPED))
        return 1;
    return 0;
#else
    (void)pid;
    return 0;
#endif
}

int proc_write(uint32_t pid, uint64_t addr, const uint8_t *data, uint32_t len) {
#ifndef HOST_TEST
    if ((kernel_get_fw_version() & 0xffff0000u) >= 0x08400000u) {
        int rc = ptwalk_write(pid, addr, data, len);
        if (rc == PTWALK_OK)
            return 0;
        {
            static unsigned long s_last_dmap_warn_ms = 0ul;
            static uint32_t      s_dmap_suppressed   = 0u;
            unsigned long now = elapsed_ms();
            if (s_last_dmap_warn_ms == 0ul || now - s_last_dmap_warn_ms >= 10000ul) {
                uint32_t sup = s_dmap_suppressed;
                s_last_dmap_warn_ms = now;
                s_dmap_suppressed   = 0u;
                if (sup > 0u)
                    logmsg("WARN", "DMAP write failed (rc %d, suppressed %u), trying mdbg", rc, sup);
                else
                    logmsg("WARN", "DMAP write failed (rc %d), trying mdbg", rc);
            } else {
                s_dmap_suppressed++;
            }
        }
    }
    return mdbg_copyin((pid_t)pid, data, (intptr_t)addr, len) ? -1 : 0;
#else
    (void)pid; (void)addr; (void)data; (void)len;
    return -1;
#endif
}

int eboot_base(uint32_t pid, uint64_t *base) {
#ifndef HOST_TEST
    uint32_t handle;
    intptr_t b;
    if (kernel_dynlib_handle((pid_t)pid, "eboot.bin", &handle))
        return -1;
    b = kernel_dynlib_mapbase_addr((pid_t)pid, handle);
    if (b <= 0)
        return -1;
    *base = (uint64_t)b;
    return 0;
#else
    (void)pid; (void)base;
    return -1;
#endif
}

int check_eboot_text_xom(uint32_t pid, uint64_t base, uint32_t *out_prot) {
#ifndef HOST_TEST
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;
    uint64_t probe = base + 0x1000ull;
    int is_xom = 0;

    if (out_prot) *out_prot = 0u;
    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) != 0 || vm_sz == 0)
        return 0;
    vm_sz += vm_sz / 4u + 4096u;
    vm_buf = (uint8_t *)malloc(vm_sz);
    if (!vm_buf)
        return 0;
    if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) != 0) {
        free(vm_buf);
        return 0;
    }
    for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
            break;
        ptr += (size_t)kv->kve_structsize;
        if (probe >= kv->kve_start && probe < kv->kve_end) {
            uint32_t prot = (uint32_t)kv->kve_protection;
            if (out_prot) *out_prot = prot;
            is_xom = ((prot & (KVME_PROT_READ | KVME_PROT_EXEC)) == KVME_PROT_EXEC);
            logmsg("INFO",
                   "eboot .text VMA [0x%llx..0x%llx] prot=0x%x (%s)",
                   (unsigned long long)kv->kve_start,
                   (unsigned long long)kv->kve_end, prot,
                   is_xom ? "execute-only VMA; probing mdbg" : "readable");
            break;
        }
    }
    free(vm_buf);
    return is_xom;
#else
    (void)pid; (void)base;
    if (out_prot) *out_prot = 0x5u;
    return 0;
#endif
}

int verify_rw_scratch_page(uint32_t pid, uint64_t base, uint32_t rva, uint32_t size) {
#ifndef HOST_TEST
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;
    uint64_t want_lo = base + (uint64_t)rva;
    uint64_t want_hi = want_lo + (uint64_t)size;
    int found = 0, ok = 0;

    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) != 0 || vm_sz == 0)
        return 1; /* transient sysctl failure: do not block boot */
    vm_sz += vm_sz / 4u + 4096u;
    vm_buf = (uint8_t *)malloc(vm_sz);
    if (!vm_buf)
        return 1;
    if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) != 0) {
        free(vm_buf);
        return 1;
    }
    for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
            break;
        ptr += (size_t)kv->kve_structsize;
        if (want_lo >= kv->kve_start && want_hi <= kv->kve_end) {
            uint32_t prot = (uint32_t)kv->kve_protection;
            found = 1;
            ok = ((prot & (KVME_PROT_READ | KVME_PROT_WRITE)) == (KVME_PROT_READ | KVME_PROT_WRITE)) &&
                 !(prot & KVME_PROT_EXEC);
            logmsg(ok ? "INFO" : "WARN",
                   "scratch: 0x%x %s (VMA [0x%llx..0x%llx] prot=0x%x)",
                   rva, ok ? "RW verified" : "NOT writable",
                   (unsigned long long)kv->kve_start,
                   (unsigned long long)kv->kve_end, prot);
            break;
        }
    }
    free(vm_buf);
    if (!found)
        logmsg("WARN", "scratch: 0x%x not inside any mapped VMA", rva);
    return found && ok;
#else
    (void)pid; (void)base; (void)rva; (void)size;
    return 1;
#endif
}

int verify_ro_data_range(uint32_t pid, uint64_t base, uint32_t rva, uint32_t size) {
#ifndef HOST_TEST
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;
    uint64_t want_lo = base + (uint64_t)rva;
    uint64_t want_hi = want_lo + (uint64_t)size;
    int ok = 0;

    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) != 0 || vm_sz == 0)
        return 0;
    vm_sz += vm_sz / 4u + 4096u;
    vm_buf = (uint8_t *)malloc(vm_sz);
    if (!vm_buf)
        return 0;
    if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) != 0) {
        free(vm_buf);
        return 0;
    }
    for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
            break;
        ptr += (size_t)kv->kve_structsize;
        if (want_lo >= kv->kve_start && want_hi <= kv->kve_end) {
            uint32_t prot = (uint32_t)kv->kve_protection;
            ok = ((prot & KVME_PROT_READ) != 0u) && ((prot & KVME_PROT_EXEC) == 0u);
            break;
        }
    }
    free(vm_buf);
    return ok;
#else
    (void)pid; (void)base; (void)rva; (void)size;
    return 0;
#endif
}

int find_eboot_bss_vma(uint32_t pid, uint64_t base, uint32_t *out_lo_rva, uint32_t *out_hi_rva) {
#ifndef HOST_TEST
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;
    uint64_t best_lo = 0ull, best_hi = 0ull, best_sz = 0ull;

    if (out_lo_rva) *out_lo_rva = 0u;
    if (out_hi_rva) *out_hi_rva = 0u;
    if (sysctl(mib, 4, NULL, &vm_sz, NULL, 0) != 0 || vm_sz == 0)
        return 0;
    vm_sz += vm_sz / 4u + 4096u;
    vm_buf = (uint8_t *)malloc(vm_sz);
    if (!vm_buf)
        return 0;
    if (sysctl(mib, 4, vm_buf, &vm_sz, NULL, 0) != 0) {
        free(vm_buf);
        return 0;
    }
    for (ptr = vm_buf; ptr + offsetof(struct kinfo_vmentry, kve_path) <= vm_buf + vm_sz;) {
        struct kinfo_vmentry *kv = (struct kinfo_vmentry *)ptr;
        if (kv->kve_structsize <= 0 || ptr + (size_t)kv->kve_structsize > vm_buf + vm_sz)
            break;
        ptr += (size_t)kv->kve_structsize;
        if (kv->kve_start >= base + 0x08000000ull &&
            kv->kve_end <= base + 0x18000000ull &&
            kv->kve_end > kv->kve_start) {
            uint32_t prot = (uint32_t)kv->kve_protection;
            uint64_t sz = kv->kve_end - kv->kve_start;
            if ((prot & (KVME_PROT_READ | KVME_PROT_WRITE)) == (KVME_PROT_READ | KVME_PROT_WRITE) &&
                !(prot & KVME_PROT_EXEC) &&
                sz >= 0x01000000ull && sz > best_sz) {
                best_lo = kv->kve_start - base;
                best_hi = kv->kve_end - base;
                best_sz = sz;
            }
        }
    }
    free(vm_buf);
    if (best_sz == 0ull)
        return 0;
    if (out_lo_rva) *out_lo_rva = (uint32_t)best_lo;
    if (out_hi_rva) *out_hi_rva = (uint32_t)best_hi;
    return 1;
#else
    (void)pid; (void)base;
    if (out_lo_rva) *out_lo_rva = 0u;
    if (out_hi_rva) *out_hi_rva = 0u;
    return 0;
#endif
}

void log_eboot_vmas(uint32_t pid, uint64_t base) {
#ifndef HOST_TEST
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid };
    size_t vm_sz = 0;
    uint8_t *vm_buf, *ptr;
    unsigned logged = 0;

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
        if (kv->kve_start >= base && kv->kve_start < base + 0x10000000ull && logged < 8u) {
            logmsg("INFO", "xom: diag VMA[%u] +0x%llx..+0x%llx (sz=0x%llx) prot=0x%x",
                   logged,
                   (unsigned long long)(kv->kve_start - base),
                   (unsigned long long)(kv->kve_end - base),
                   (unsigned long long)(kv->kve_end - kv->kve_start),
                   (unsigned)kv->kve_protection);
            logged++;
        }
    }
    free(vm_buf);
#else
    (void)pid; (void)base;
#endif
}

#ifndef HOST_TEST
static int find_titleid(const uint8_t *info, size_t len, char out[16]) {
    size_t i, k;
    for (i = 0; i + 9 <= len; i++) {
        for (k = 0; k < 9; k++) {
            uint8_t c = info[i + k];
            if (k < 4 ? (c < 'A' || c > 'Z') : (c < '0' || c > '9'))
                break;
        }
        if (k == 9 && (i + 9 == len || info[i + 9] < '0' || info[i + 9] > '9')) {
            memcpy(out, info + i, 9);
            out[9] = 0;
            return 0;
        }
    }
    snprintf(out, 16, "?");
    return -1;
}
#endif

int list_eboot_procs(struct eboot_proc out[MAX_EBOOTS], unsigned *count) {
#ifndef HOST_TEST
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t size = 0;
    uint8_t *buf, *p;
    uint8_t info[APP_INFO_LEN];
    *count = 0;
    if (sysctl(mib, 4, NULL, &size, NULL, 0) || !(buf = malloc(size)))
        return -1;
    if (sysctl(mib, 4, buf, &size, NULL, 0)) {
        free(buf);
        return -1;
    }
    for (p = buf; p < buf + size && *count < MAX_EBOOTS;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0)
            break;
        p += ki->ki_structsize;
        if (strncmp(ki->ki_comm, "eboot.bin", 9) || ki->ki_pid <= 0)
            continue;
        memset(info, 0, sizeof(info));
        if (sceKernelGetAppInfo(ki->ki_pid, info))
            continue;
        out[*count].pid = (uint32_t)ki->ki_pid;
        find_titleid(info, sizeof(info), out[*count].titleid);
        (*count)++;
    }
    free(buf);
    return 0;
#else
    (void)out;
    *count = 0;
    return 0;
#endif
}
