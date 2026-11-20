static inline int vm_inl_ok(uint32_t ea, uint32_t n)
{
    return __builtin_expect(vm_inline_ok, 1) && ea >= 0x10000u && ea < 0xE0000000u &&
           ea != ppu_hle_inject_base + 0x2008u &&
           (ppu_vm_size == 0 || (uint64_t)ea + n <= ppu_vm_size);
}
static inline uint8_t vm_read8_inl(uint64_t a)
{
    const uint32_t ea = (uint32_t)a;
    if (vm_inl_ok(ea, 1)) return __atomic_load_n(vm_base + ea, __ATOMIC_RELAXED);
    return vm_read8(a);
}
static inline uint16_t vm_read16_inl(uint64_t a)
{
    const uint32_t ea = (uint32_t)a;
    if (vm_inl_ok(ea, 2)) {   /* aligned: single-copy atomic, as on Cell */
        uint16_t v;
        if (!(ea & 1u)) v = __atomic_load_n((const uint16_t*)(vm_base + ea), __ATOMIC_RELAXED);
        else memcpy(&v, vm_base + ea, 2);
        return __builtin_bswap16(v); }
    return vm_read16(a);
}
static inline uint32_t vm_read32_inl(uint64_t a)
{
    const uint32_t ea = (uint32_t)a;
    if (vm_inl_ok(ea, 4)) {   /* aligned: single-copy atomic, as on Cell */
        uint32_t v;
        if (!(ea & 3u)) v = __atomic_load_n((const uint32_t*)(vm_base + ea), __ATOMIC_RELAXED);
        else memcpy(&v, vm_base + ea, 4);
        return __builtin_bswap32(v); }
    return vm_read32(a);
}
static inline uint64_t vm_read64_inl(uint64_t a)
{
    const uint32_t ea = (uint32_t)a;
    if (vm_inl_ok(ea, 8)) {   /* aligned: single-copy atomic, as on Cell */
        uint64_t v;
        if (!(ea & 7u)) v = __atomic_load_n((const uint64_t*)(vm_base + ea), __ATOMIC_RELAXED);
        else memcpy(&v, vm_base + ea, 8);
        return __builtin_bswap64(v); }
    return vm_read64(a);
}
#ifndef PPU_NO_INLINE_LOADS
#define vm_read8(a)  vm_read8_inl(a)
#define vm_read16(a) vm_read16_inl(a)
#define vm_read32(a) vm_read32_inl(a)
#define vm_read64(a) vm_read64_inl(a)
#endif
