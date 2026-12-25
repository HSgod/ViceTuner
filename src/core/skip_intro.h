#ifndef VT_SKIP_INTRO_H
#define VT_SKIP_INTRO_H

#include <string.h>
#include "proc_io.h"

/* Based on VI-Patch by ZiZc3 and contributors. Logo check and RVAs from
 * lowbit/Leonida Enhanced Edition, src/patches.h group g5 (v1.2.0 and 976b9915).
 * Only the Rockstar logo hash takes the path that marks playback complete.
 * The caller holds the game stopped until both writes have been verified. */
static int apply_skip_intro(uint32_t pid, uint64_t base, uint32_t rva) {
    static const uint8_t original[16] = {
        0xe9,0x4b,0xe8,0xff,0xff,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc
    };
    static const uint8_t check[16] = {
        0x81,0x7f,0x04,0xa4,0x5f,0x0e,0x05,0x75,0x02,0xeb,0xe8,0xe9,0x40,0xe8,0xff,0xff
    };
    static const uint8_t padding[9] = {0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc};
    static const uint8_t complete[9] = {0xc7,0x47,0x08,0x01,0,0,0,0xeb,0x0f};
    uint8_t entry[16], helper[9];
    uint64_t at = base + rva, slot = at - 13;
    if (!rva || proc_read(pid, at, entry, sizeof(entry)) ||
        proc_read(pid, slot, helper, sizeof(helper)))
        return 0;
    if (!memcmp(entry, check, sizeof(entry)) && !memcmp(helper, complete, sizeof(helper)))
        return 1;
    if (memcmp(entry, original, sizeof(entry)) || memcmp(helper, padding, sizeof(helper)))
        return 0;

    /* Install the destination first. Never remove it under a live branch. */
    if (!proc_write(pid, slot, complete, sizeof(complete)) &&
        !proc_read(pid, slot, helper, sizeof(helper)) && !memcmp(helper, complete, sizeof(helper))) {
        if (!proc_write(pid, at, check, sizeof(check)) &&
            !proc_read(pid, at, entry, sizeof(entry)) && !memcmp(entry, check, sizeof(entry)))
            return 1;
        if (proc_write(pid, at, original, sizeof(original)) ||
            proc_read(pid, at, entry, sizeof(entry)) || memcmp(entry, original, sizeof(entry))) {
            logmsg("WARN", "skip_intro: entry rollback failed");
            return 0;
        }
    }
    if (proc_write(pid, slot, padding, sizeof(padding)) ||
        proc_read(pid, slot, helper, sizeof(helper)) || memcmp(helper, padding, sizeof(helper)))
        logmsg("WARN", "skip_intro: padding rollback failed");
    return 0;
}
#endif
