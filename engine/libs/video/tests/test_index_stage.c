#include "../vk_index_stage.h"
#include "../vk_staging_copy.h"
#include <assert.h>
#include <stdio.h>

/* The small mirror makes the same ring transitions happen within a few draws. */
_Static_assert(VK_INDEX_MIRROR_BYTES == 128, "test expects a 128-byte mirror");

typedef struct {
    vk_index_stage_cache cache;
    uint32_t arena[2048];
    uint64_t cursor;
} fixture;

static uint64_t stage(fixture* test, const uint32_t* source, uint32_t count, int expect_hit)
{
    const size_t bytes = (size_t)count * sizeof(*source);
    uint64_t reserved = test->cursor, offset = reserved;
    test->cursor += bytes;
    assert(test->cursor <= sizeof(test->arena));
    size_t size = vk_select_index_slice(&test->cache, &test->cursor, &offset, source, count);
    assert(size == (expect_hit ? 0 : bytes));
    assert(test->cursor == reserved + size);
    if (expect_hit) assert(offset + bytes <= reserved);
    else assert(offset == reserved);
    vk_staging_copy((uint8_t*)test->arena + offset, source, size);
    assert(!memcmp((const uint8_t*)test->arena + offset, source, bytes));
    return offset;
}

int main(void)
{
    fixture test = {0};
    uint32_t a[] = {4, 8, 7, 2, 1, 9, 3, 6};
    stage(&test, a, 8, 0);
    uint64_t a_offset = stage(&test, a, 8, 0);
    assert(stage(&test, a, 8, 1) == a_offset);
    a[2] ^= 1; /* first, middle and last still agree */
    uint64_t mutated_offset = stage(&test, a, 8, 0);
    assert(mutated_offset != a_offset);
    assert(stage(&test, a, 8, 1) == mutated_offset);
    vk_index_stage_retire_if(&test.cache, 1);
    /* Same bytes at the old arena offset, but a new slot after a fence. */
    uint64_t new_offset = stage(&test, a, 8, 0);
    assert(stage(&test, a, 8, 1) == new_offset);
    test.cache.arena_generation = UINT32_MAX;
    vk_index_stage_retire_if(&test.cache, 1);
    assert(test.cache.arena_generation == 0);
    stage(&test, a, 8, 0);
    stage(&test, a, 8, 0);
    stage(&test, a, 8, 1);

    fixture wrap = {0};
    stage(&wrap, a, 8, 0);
    stage(&wrap, a, 8, 0);
    uint32_t filler[33] = {0};
    memcpy(filler, a, sizeof(a));
    filler[2] ^= 1;
    stage(&wrap, filler, 32, 0);
    stage(&wrap, filler, 32, 0); /* new lap overwrites a's mirror */
    stage(&wrap, filler, 32, 1);
    stage(&wrap, filler, 8, 0); /* current shadow bytes match, old GPU slice differs */
    stage(&wrap, filler, 8, 1);
    stage(&wrap, filler, 33, 0); /* larger than the shadow */
    stage(&wrap, filler, 33, 0);

    fixture small = {0};
    uint32_t one = 5;
    stage(&small, &one, 1, 0);
    stage(&small, &one, 1, 0);
    stage(&small, &one, 1, 1);
    /* Retreat to an offset below the cached slice, as after arena replacement. */
    small.cursor=0;
    stage(&small, &one, 1, 0);
    puts("index staging admission, mutation, retired slices, epoch rollover, mirror wrap, bounds passed");
}
