#ifndef NVN_LEGACY_PENDING_REPORT_H
#define NVN_LEGACY_PENDING_REPORT_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum legacy_report_read {
    LEGACY_REPORT_MEMORY, LEGACY_REPORT_ZERO, LEGACY_REPORT_UNKNOWN
};
typedef struct {
    uint64_t address;
    int timestamp;
} legacy_pending_report;
typedef struct {
    uint64_t fence;
    legacy_pending_report *reports;
    size_t count, capacity;
    size_t *address_index;
    uint64_t first_address, last_address;
} legacy_report_batch;

// A report remains indexed when a later write makes its value unknown.
static size_t legacy_report_slot(const legacy_pending_report *reports,
                                 const size_t *index, size_t capacity, uint64_t address) {
    uint64_t key = address ^ (address >> 32);
    key = (key ^ (key >> 16)) * UINT64_C(0x9e3779b97f4a7c15);
    size_t slot = (size_t)(key >> 32) & (capacity - 1);
    while (index[slot] && reports[index[slot] - 1].address != address)
        slot = (slot + 1) & (capacity - 1);
    return slot;
}

static int legacy_report_grow(legacy_report_batch *batch) {
    size_t capacity = batch->capacity ? 2 * batch->capacity : 32;
    if (capacity < batch->capacity ||
        capacity > SIZE_MAX / sizeof(*batch->reports) ||
        capacity > SIZE_MAX / 2 / sizeof(*batch->address_index))
        return 0;

    size_t *index = calloc(2 * capacity, sizeof(*index));
    if (!index) return 0;
    legacy_pending_report *reports = realloc(batch->reports, capacity * sizeof(*reports));
    if (!reports) {
        free(index);
        return 0;
    }
    for (size_t i = 0; i < batch->count; ++i) {
        const size_t slot = legacy_report_slot(reports, index, 2 * capacity, reports[i].address);
        index[slot] = i + 1;
    }
    free(batch->address_index);
    batch->reports = reports;
    batch->address_index = index;
    batch->capacity = capacity;
    return 1;
}

static int legacy_report_note(legacy_report_batch *batch, uint64_t fence, uint64_t done,
                              uint64_t address, int timestamp) {
    if (batch->fence != fence) {
        if (batch->fence > done) return 0;
        batch->fence = fence;
        batch->count = 0;
        if (batch->capacity)
            memset(batch->address_index, 0, 2 * batch->capacity * sizeof(*batch->address_index));
    }
    if (batch->capacity) {
        const size_t slot = legacy_report_slot(batch->reports, batch->address_index,
                                              2 * batch->capacity, address);
        const size_t prior = batch->address_index[slot];
        if (prior) {
            batch->reports[prior - 1].timestamp = timestamp;
            return 1;
        }
    }
    if (batch->count == batch->capacity && !legacy_report_grow(batch)) return 0;
    const size_t slot = legacy_report_slot(batch->reports, batch->address_index,
                                          2 * batch->capacity, address);
    if (!batch->count) batch->first_address = batch->last_address = address;
    else {
        if (address < batch->first_address) batch->first_address = address;
        if (address > batch->last_address) batch->last_address = address;
    }
    batch->reports[batch->count++] = (legacy_pending_report){address, timestamp};
    batch->address_index[slot] = batch->count;
    return 1;
}

static void legacy_report_invalidate(legacy_report_batch *batches, size_t capacity,
        uint64_t done, uint64_t address, uint64_t length) {
    if (!length) return;
    for (size_t i = 0; i < capacity; ++i) {
        legacy_report_batch *batch = &batches[i];
        if (batch->fence <= done || !batch->count) continue;
        if ((address > batch->last_address && address - batch->last_address >= sizeof(uint64_t)) ||
            (address < batch->first_address && batch->first_address - address >= length))
            continue;
        for (size_t j = 0; j < batch->count; ++j) {
            legacy_pending_report *report = &batch->reports[j];
            if (report->address >= address ? report->address - address < length
                                           : address - report->address < sizeof(uint64_t))
                report->timestamp = 0;
        }
    }
}
static const legacy_pending_report *legacy_report_latest(const legacy_report_batch *batches,
        size_t capacity, uint64_t done, uint64_t address, uint64_t *fence) {
    const legacy_pending_report *latest = NULL;
    *fence = done;
    for (size_t i = 0; i < capacity; ++i) {
        const legacy_report_batch *batch = &batches[i];
        if (batch->fence <= *fence || !batch->count ||
            address < batch->first_address || address > batch->last_address)
            continue;
        const size_t slot = legacy_report_slot(batch->reports, batch->address_index,
                                              2 * batch->capacity, address);
        const size_t report = batch->address_index[slot];
        if (!report) continue;
        latest = &batch->reports[report - 1];
        *fence = batch->fence;
    }
    return latest;
}
#endif
