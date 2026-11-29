#ifndef NVN_OOT_REQUESTED_IDS_H
#define NVN_OOT_REQUESTED_IDS_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const uint32_t *bits;
    uint32_t word, pending, lower, upper;
} oot_requested_ids;

static inline oot_requested_ids oot_requested_ids_begin(const uint32_t *bits,
        uint32_t lower, uint32_t upper) {
    return (oot_requested_ids){bits, lower / 32, 0, lower, upper};
}

static inline bool oot_requested_ids_next(oot_requested_ids *it, uint32_t *index) {
    while (it->word * 32 < it->upper) {
        if (!it->pending) {
            it->pending = it->bits[it->word++];
            if (!it->pending) continue;
        }
        unsigned bit = (unsigned)__builtin_ctz(it->pending);
        it->pending &= it->pending - 1;
        uint32_t id = (it->word - 1) * 32 + bit;
        if (id < it->lower) continue;
        if (id >= it->upper) return false;
        *index = id;
        return true;
    }
    while (it->pending) {
        unsigned bit = (unsigned)__builtin_ctz(it->pending);
        it->pending &= it->pending - 1;
        uint32_t id = (it->word - 1) * 32 + bit;
        if (id < it->lower) continue;
        if (id >= it->upper) return false;
        *index = id;
        return true;
    }
    return false;
}
#endif
