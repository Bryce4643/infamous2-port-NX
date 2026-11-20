#ifndef PS3RECOMP_VK_INDEX_STAGE_H
#define PS3RECOMP_VK_INDEX_STAGE_H

#include <stdint.h>
#include <string.h>


#ifndef VK_INDEX_MIRROR_BYTES
#define VK_INDEX_MIRROR_BYTES (512u * 1024u)
#endif
enum { VK_INDEX_STAGE_SLOTS = 1024 };
typedef struct {
    uint64_t offset;
    uint32_t generation, count, mirror_offset, mirror_generation, tag;
} vk_index_stage_entry;
typedef struct {
    vk_index_stage_entry entries[VK_INDEX_STAGE_SLOTS];
    uint8_t mirror[VK_INDEX_MIRROR_BYTES];
    uint32_t next, generation, arena_generation;
} vk_index_stage_cache;

/* Called whenever offsets can acquire a new owner, including a slot swap
 * and an arena replacement without any commands recorded. */
static __attribute__((noinline,no_profile_instrument_function)) void
vk_index_stage_retire_if(vk_index_stage_cache* cache, int retiring_index_arena)
{
    if (retiring_index_arena && ++cache->arena_generation == 0)
        memset(cache->entries, 0, sizeof(cache->entries));
}

/* reserve can flush and change the active frame slot. Select against its
 * returned offset and current epoch. The coherent GPU arena is CPU-uncached. */
static __attribute__((noinline,no_profile_instrument_function)) size_t
vk_select_index_slice(vk_index_stage_cache* cache, uint64_t* cursor, uint64_t* offset,
                      const uint32_t* indices, uint32_t count)
{
    const uint32_t generation = cache->arena_generation;
    const size_t bytes = (size_t)count * sizeof(*indices);
    if (bytes > VK_INDEX_MIRROR_BYTES) return bytes;
    const uint64_t reserved = *offset;
    const uint32_t tag = count * 2654435761u ^ indices[0] * 2246822519u ^
                         indices[count/2] * 3266489917u ^ indices[count-1] * 668265263u;
    vk_index_stage_entry* entry = &cache->entries[(tag ^ (tag >> 16)) & (VK_INDEX_STAGE_SLOTS-1)];
    /* First sighting writes only to the GPU. Recurrent signatures earn a CPU mirror. */
    if (entry->tag != tag || entry->count != count) {
        entry->tag = tag;
        entry->count = count;
        entry->mirror_offset = VK_INDEX_MIRROR_BYTES;
        return bytes;
    }
    /* In the previous lap only the tail beyond the current cursor survives. */
    const int retained = entry->mirror_generation == cache->generation ||
                        (entry->mirror_generation + 1u == cache->generation &&
                         entry->mirror_offset >= cache->next);
    if (entry->mirror_offset < VK_INDEX_MIRROR_BYTES && retained &&
        memcmp(indices, cache->mirror + entry->mirror_offset, bytes) == 0) {
        if (entry->generation == generation && entry->offset <= reserved &&
            bytes <= reserved - entry->offset) {
            *cursor = reserved;
            *offset = entry->offset;
            return 0;
        }
    } else {
        if (bytes > VK_INDEX_MIRROR_BYTES - cache->next) {
            cache->next = 0;
            if (++cache->generation == 0) memset(cache->entries, 0, sizeof(cache->entries));
        }
        entry->mirror_generation = cache->generation;
        entry->mirror_offset = cache->next;
        memcpy(cache->mirror + cache->next, indices, bytes);
        cache->next += (uint32_t)bytes;
    }
    entry->tag = tag;
    entry->offset = reserved;
    entry->generation = generation;
    entry->count = count;
    return bytes;
}
#endif
