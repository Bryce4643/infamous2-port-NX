/* The PGO training build's counting runtime: compiler-rt's profile library in its baremetal form
 * (COMPILER_RT_PROFILE_BAREMETAL: section bounds from the linker's __start_/__stop_ symbols, no files, no
 * atexit). Instrumented objects pull the runtime in through __llvm_profile_runtime; the Horizon layer
 * (hz_entry.c, HZ_PGO_GEN) asks for the counters with __llvm_profile_write_buffer and writes them itself. */
int __llvm_profile_runtime;

/* InstrProfilingUtil.c's atomics (the rest of that file is POSIX file and process code this build has no use for).
 * Value profiling, their only user, is off in the training build (-mllvm -disable-vp=true). */
unsigned lprofBoolCmpXchg(void **ptr, void *old_v, void *new_v)
{
    return __atomic_compare_exchange_n(ptr, &old_v, new_v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
void *lprofPtrFetchAdd(void **mem, long byte_incr)
{
    return (void *)__atomic_fetch_add((char **)mem, byte_incr, __ATOMIC_SEQ_CST);
}
