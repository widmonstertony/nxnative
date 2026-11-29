#ifndef NVN_LEGACY_WRITE_INDEX_H
#define NVN_LEGACY_WRITE_INDEX_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t lo, hi, epoch;
    bool cpu_post;
} gpu_write_range;

typedef struct {
    uint64_t high, latest;
    uint32_t priority;
    uint16_t left, right;
} gpu_write_node;

static inline uint32_t gpu_write_priority(uint32_t id) {
    id = (id ^ (id >> 16)) * UINT32_C(0x7feb352d);
    id = (id ^ (id >> 15)) * UINT32_C(0x846ca68b);
    return id ^ (id >> 16);
}

static inline void gpu_write_index_refresh(gpu_write_node *nodes, const gpu_write_range *ranges, uint16_t id) {
    gpu_write_node *node = &nodes[id];
    const gpu_write_range *range = &ranges[id - 1];
    const gpu_write_node *left = &nodes[node->left], *right = &nodes[node->right];
    node->high = range->hi;
    if (node->high < left->high) node->high = left->high;
    if (node->high < right->high) node->high = right->high;
    node->latest = range->epoch;
    if (node->latest < left->latest) node->latest = left->latest;
    if (node->latest < right->latest) node->latest = right->latest;
}

static uint16_t gpu_write_index_insert(gpu_write_node *nodes, gpu_write_range *ranges,
        uint16_t id, int *count, int limit, const gpu_write_range *write, bool *stored) {
    if (!id) {
        if (*count == limit) return 0;
        id = (uint16_t)++*count;
        ranges[id - 1] = *write;
        nodes[id] = (gpu_write_node){.high=write->hi, .latest=write->epoch,
                                   .priority=gpu_write_priority(id)};
        *stored = true;
        return id;
    }

    gpu_write_range *range = &ranges[id - 1];
    gpu_write_node *node = &nodes[id];
    if (write->lo == range->lo && write->hi == range->hi && write->cpu_post == range->cpu_post) {
        range->epoch = write->epoch;
        *stored = true;
    } else {
        const bool left = write->lo < range->lo || (write->lo == range->lo &&
            (write->hi < range->hi || (write->hi == range->hi && write->cpu_post < range->cpu_post)));
        uint16_t *branch = left ? &node->left : &node->right;
        const uint16_t child_id = *branch = gpu_write_index_insert(nodes, ranges,
            *branch, count, limit, write, stored);
        if (child_id && nodes[child_id].priority < node->priority) {
            gpu_write_node *child = &nodes[child_id];
            uint16_t *inner = left ? &child->right : &child->left;
            *branch = *inner;
            *inner = id;
            gpu_write_index_refresh(nodes, ranges, id);
            id = child_id;
        }
    }
    gpu_write_index_refresh(nodes, ranges, id);
    return id;
}

static uint64_t gpu_write_index_lookup(const gpu_write_node *nodes, const gpu_write_range *ranges,
        uint16_t id, uint64_t lo, uint64_t hi, uint64_t latest) {
    const gpu_write_node *node = &nodes[id];
    if (!id || node->high <= lo || node->latest <= latest) return latest;
    const gpu_write_range *range = &ranges[id - 1];
    if (range->lo >= hi)
        return gpu_write_index_lookup(nodes, ranges, node->left, lo, hi, latest);
    if (range->hi > lo && range->epoch > latest)
        latest = range->epoch;
    latest = gpu_write_index_lookup(nodes, ranges, node->left, lo, hi, latest);
    return gpu_write_index_lookup(nodes, ranges, node->right, lo, hi, latest);
}

#endif
