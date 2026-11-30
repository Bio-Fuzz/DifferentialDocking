/* Novelty map: one byte per (hashed) feature ID. A feature not seen before => keep input.
 * Hash collisions can hide a new feature; with 64K slots and a few thousand features
 * that is rare and only costs us a missed input, never a false positive. */
#include "diff-dock.h"

int bitmap_test_and_set(uint8_t *map, uint32_t id)
{
    uint32_t idx = id & (MAP_SIZE - 1);
    if (map[idx])
        return 0;
    map[idx] = 1;
    return 1;
}

int bitmap_add(uint8_t *map, const uint32_t *ids, size_t n)
{
    int fresh = 0;
    for (size_t i = 0; i < n; i++)
        fresh += bitmap_test_and_set(map, ids[i]);
    return fresh;
}
