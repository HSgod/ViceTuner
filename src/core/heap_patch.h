/* heap_patch.h -- Main pool, Pro/Base high-res heap expansion & 181-cycle weather fix. */
#ifndef HEAP_PATCH_H
#define HEAP_PATCH_H

#include <stdint.h>

enum heap_op_state {
    HEAP_OP_IDLE = 0,
    HEAP_OP_PREPARED,
    HEAP_OP_APPLYING,
    HEAP_OP_COMMITTED,
    HEAP_OP_ROLLBACK,
    HEAP_OP_FAILED_RECOVERY
};

enum heap_op_state heap_last_op_state(void);
void heap_reset_op_state(void);
int verify_main_pool(uint32_t pid, uint64_t base, const char *tag);
int write_main_pool(uint32_t pid, uint64_t base, uint64_t pool_new, const char *tag);
int apply_highres_heap(uint32_t pid, uint64_t base, uint32_t heap_pages, uint32_t fg_enabled);
int apply_base_highres_heap(uint32_t pid, uint64_t base, uint32_t base_highres,
                            uint32_t res_pct, uint32_t fg_enabled);
int apply_weather_cycle_fix(uint32_t pid, uint64_t base, int *already);
void weather_chapter_tick(uint32_t pid, uint64_t base, uint32_t mode);

#endif /* HEAP_PATCH_H */
