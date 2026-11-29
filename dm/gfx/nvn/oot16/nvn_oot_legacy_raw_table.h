// Fixed e862bcbf1314 and explicitly paired dynamic #1360 producer ABIs.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "dmsh_abi.h"

typedef struct { uint64_t lo, hi, delta, pad; } oot_raw_range;
_Static_assert(DMSH_GMEM_MAP_ENTRIES == 4096 && DMSH_GMEM_MAP_ENTRY == 32 &&
               sizeof(oot_raw_range) == DMSH_GMEM_MAP_ENTRY &&
               offsetof(oot_raw_range, hi) == 8 && offsetof(oot_raw_range, delta) == 16,
               "e862bcbf1314 fixed map ABI changed");
_Static_assert(DMSH_GMEM_LOG_LOG2 == 10 && DMSH_GMEM_LOG_CB_OFFSET == 1,
               "e862bcbf1314 write-log ABI changed");

enum { OOT_RAW_DYNAMIC_MAX = 1 << 20 };
static inline size_t oot_raw_table_capacity(size_t registered, int dynamic) {
    size_t cap = DMSH_GMEM_MAP_ENTRIES;
    if (!dynamic) return cap;
    if (registered >= OOT_RAW_DYNAMIC_MAX) return 0;
    while (cap <= registered) cap <<= 1;
    return cap;
}

static inline void oot_raw_table_init(oot_raw_range *table, size_t cap, int dynamic) {
    memset(table, 0, cap * sizeof *table);
    // #1360's GmemMapCountWord = 4: low 32 bits of entry zero's delta.
    if (dynamic) table[0].delta = (uint32_t)cap;
    for (size_t k = 1; k < cap; ++k) table[k].lo = UINT64_MAX;
}

// Input pool starts must be sorted. Overlap is the same guest pages; as in the
// original fixed producer host, keep the portion after the preceding range.
// 1: appended, 0: covered/empty, -1: can't represent a required range safely.
static inline int oot_raw_table_add(oot_raw_range *table, size_t cap, size_t *n,
                                    uint64_t lo, uint64_t hi, uint64_t base,
                                    uint64_t gpu, uint64_t len) {
    if (lo < table[*n - 1].hi) lo = table[*n - 1].hi;
    if (lo >= hi) return 0;
    if (*n == cap || !gpu || lo < base || hi - base > len ||
        gpu > UINT64_MAX - (hi - base - 1)) return -1;
    table[(*n)++] = (oot_raw_range){lo, hi, gpu - base, 0};
    return 1;
}
