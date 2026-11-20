#include "InstrProfilingInternal.h"
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>

/* Bare-metal ELF uses our explicit checkpoints in place of an atexit writer. */
int __llvm_profile_runtime;

/* LLVM supplies the header, metadata, ordering and padding. Counters may still
 * advance on other cores, so pair clang's atomic updates with relaxed loads. */
static uint32_t snapshot(ProfDataWriter *writer, ProfDataIOVec *vectors, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i) {
        ProfDataIOVec *v = &vectors[i];
        if (v->Data == __llvm_profile_begin_counters()) {
            size_t bytes = v->ElmSize * v->NumElm;
            if (bytes % sizeof(uint64_t)) return 1;
            const uint64_t *src = v->Data;
            uint64_t *dst = writer->WriterCtx;
            for (size_t j = 0; j < bytes / sizeof(*dst); ++j)
                dst[j] = __atomic_load_n(src + j, __ATOMIC_RELAXED);
            writer->WriterCtx = (char *)writer->WriterCtx + bytes;
        } else {
            lprofBufferWriter(writer, v, 1);
        }
    }
    return 0;
}

int hz_renderer_pgo_checkpoint(const char *path)
{
    size_t bytes = __llvm_profile_get_size_for_buffer();
    if (!bytes || __llvm_profile_begin_counters() == __llvm_profile_end_counters()) return 0;
    char *buffer = calloc(1, bytes);
    if (!buffer) return 0;
    ProfDataWriter writer = {snapshot, buffer};
    int ok = lprofWriteData(&writer, NULL, 0) == 0 && writer.WriterCtx == buffer + bytes;
    FILE *file = ok ? fopen(path, "wb") : NULL;
    ok = file && fwrite(buffer, 1, bytes, file) == bytes && fflush(file) == 0
              && fsync(fileno(file)) == 0;
    if (file && fclose(file) != 0) ok = 0;
    free(buffer);
    return ok;
}
