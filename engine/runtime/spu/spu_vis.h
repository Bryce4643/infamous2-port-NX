/* SPU_HIDDEN: the runtime's hot globals (the diagnostic gates, the stack-reset hint table, the trampoline switches,
 * vm_base) and spu_indirect_branch's address are referenced from every lifted translation unit and from the DMA
 * paths. The Switch build is position independent (-fPIE), and a default-visibility external symbol is reached
 * through the global offset table there: adrp + ldr of the table slot + the access itself, and a stored function
 * address costs the same slot load. Everything is linked into one executable, nothing here is ever looked up
 * dynamically, and hidden visibility lets the compiler address these symbols pc-relative (adrp + ldr / add), one
 * dependent load fewer at each of the ~12 gate tests of a lifted cross-function branch and of a channel write
 * (hz-0.126 wws module: 657 GOT-slot loads in 45,000 instructions). PS3_SPU_HIDDEN=0 (compile time) restores the
 * default visibility. ELF targets only; the PC builds are untouched. */
#ifndef SPU_VIS_H
#define SPU_VIS_H
#if defined(__SWITCH__) && defined(__ELF__) && (defined(__clang__) || defined(__GNUC__)) && \
    (!defined(PS3_SPU_HIDDEN) || PS3_SPU_HIDDEN)
#  define SPU_HIDDEN __attribute__((visibility("hidden")))
#else
#  define SPU_HIDDEN
#endif
#endif
