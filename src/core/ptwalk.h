/* SPDX-License-Identifier: GPL-3.0-only
 * DMAP physical write, ported from ps5debug-NG (see ptwalk.c). */
#pragma once
#include <stdint.h>

#define PTWALK_OK              0
#define PTWALK_RESOLVE_FAILED  1
#define PTWALK_COPY_FAILED     2
#define PTWALK_VERIFY_FAILED   3
#define PTWALK_NOT_WRITABLE    4

/* Write len bytes of src into process pid at virtual address va, through the
 * kernel direct map. Returns PTWALK_OK on success (bytes verified in physical
 * memory), or one of the PTWALK_* error codes. */
int ptwalk_write(uint32_t pid, uint64_t va, const void *src, uint64_t len);

/* COW-safe variant for XOM Data-Only mode: strictly requires PTE_RW=1 and
 * PTE_USER=1 across every page-table level (refuses XOM .text, .rodata, and
 * copy-on-write / shared zero pages with PTWALK_NOT_WRITABLE). */
int ptwalk_write_rw_only(uint32_t pid, uint64_t va, const void *src, uint64_t len);

/* Read-only leaf page-table entry lookup for diagnostics/safety gates
 * (e.g. verifying Present=1, User=1, NX=0 before executing a newly mapped page). */
int ptwalk_read_pte(uint32_t pid, uint64_t va, uint64_t *out_pte);
