#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { OOT_RAW_INDEX_BUCKET_MAX = 8192 };
typedef struct {
    uint64_t base, end;
    uint32_t shift, count;
} oot_raw_index_header;
_Static_assert(sizeof(oot_raw_index_header) == 24, "unexpected raw index layout");

#define OOT_RAW_INDEX_MAGIC UINT64_C(0x31304950414d544f)
#define OOT_RAW_INDEX_BYTES (sizeof(oot_raw_index_header) + (OOT_RAW_INDEX_BUCKET_MAX + 1) * sizeof(uint32_t))

// The legacy map remains the prefix of the buffer. Its reserved word
// advertises the optional directory only after all entries are written.
static inline bool oot_raw_index_append(oot_raw_range *table, size_t cap, size_t used) {
    if (used < 2 || used > cap || cap > UINT32_MAX || table[0].delta != cap) return false;
    const uint64_t first = table[1].lo;
    const uint64_t end = table[used - 1].hi;
    if (end <= first) return false;

    oot_raw_index_header *header = (oot_raw_index_header *)(table + cap);
    uint32_t *buckets = (uint32_t *)(header + 1);
    for (uint32_t shift = 14; shift < 64; ++shift) {
        const uint64_t stride = UINT64_C(1) << shift;
        const uint64_t base = first & ~(stride - 1);
        const uint64_t bins = ((end - 1 - base) >> shift) + 1;
        if (bins > OOT_RAW_INDEX_BUCKET_MAX) continue;

        *header = (oot_raw_index_header){.base = base, .end = end, .shift = shift, .count = (uint32_t)bins};
        uint32_t row = 0;
        for (uint32_t bucket = 0; bucket < header->count; ++bucket) {
            const uint64_t start = base + ((uint64_t)bucket << shift);
            while (row + 1 < used && table[row + 1].lo <= start) ++row;
            buckets[bucket] = row;
        }
        buckets[header->count] = (uint32_t)used - 1;
        table[0].pad = OOT_RAW_INDEX_MAGIC;
        return true;
    }
    return false;
}
