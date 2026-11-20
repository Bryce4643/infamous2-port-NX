#ifndef BINK_NATIVE_H
#define BINK_NATIVE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BinkNative BinkNative;

/* Accepts BIKi (little-endian fourcc) with zero video flags and even dimensions
 * up to 4096. The minimal Switch codec permits one active movie process-wide.
 * Unsupported input, contention or allocation failure returns NULL. */
BinkNative *bink_native_open(uint32_t codec_tag, uint32_t width,
                             uint32_t height, uint32_t video_flags);

/* Submit each complete frame in order, starting at frame zero. The packet
 * starts with audio_tracks little-endian length-prefixed audio payloads.
 * Writes width*height*3/2 tight Y/V/U bytes and returns the guest's coded
 * block percentage. A negative return leaves yvu untouched and permanently
 * disables this instance. Callers own guest fallback/reference-frame state. */
int bink_native_decode(BinkNative *movie, const uint8_t *packet,
                       size_t packet_size, unsigned audio_tracks,
                       uint8_t *yvu, size_t yvu_capacity);

void bink_native_close(BinkNative *movie);

#ifdef __cplusplus
}
#endif
#endif
