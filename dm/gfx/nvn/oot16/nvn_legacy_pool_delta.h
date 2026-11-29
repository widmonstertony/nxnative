#ifndef NVN_LEGACY_POOL_DELTA_H
#define NVN_LEGACY_POOL_DELTA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { OOT_POOL_DELTA_CAPACITY = 256 };

typedef struct {
    uint64_t lo, hi;
} oot_pool_delta_range;

typedef struct {
    uint64_t epoch;
    oot_pool_delta_range records[OOT_POOL_DELTA_CAPACITY];
} oot_pool_delta_journal;

static inline uint64_t oot_pool_delta_note(oot_pool_delta_journal *journal,
                                            uint64_t lo, uint64_t hi) {
    const uint64_t epoch = ++journal->epoch;
    journal->records[epoch % OOT_POOL_DELTA_CAPACITY] = (oot_pool_delta_range){lo, hi};
    return epoch;
}

static inline bool oot_pool_delta_read(const oot_pool_delta_journal *journal,
        uint64_t prior, uint64_t now, oot_pool_delta_range *ranges, size_t *count) {
    *count = 0;
    if (now < prior || now > journal->epoch || journal->epoch - prior > OOT_POOL_DELTA_CAPACITY)
        return false;
    for (uint64_t offset = 0; offset < now - prior; ++offset) {
        oot_pool_delta_range range = journal->records[(prior + offset + 1) % OOT_POOL_DELTA_CAPACITY];
        if (range.lo >= range.hi) return false;
        ranges[(*count)++] = range;
    }
    return true;
}

// A pool can change the outcome of pool_find only if it contains the
// complete requested span. Merely overlapping it is insufficient.
static inline bool oot_pool_delta_contains(const oot_pool_delta_range *ranges,
        size_t count, uint64_t address, uint64_t length) {
    if (!address || !length || length > UINT64_MAX - address) return false;
    const uint64_t end = address + length;
    for (size_t i = 0; i < count; ++i)
        if (address >= ranges[i].lo && end <= ranges[i].hi) return true;
    return false;
}

#endif
