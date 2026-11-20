#include <assert.h>
#include <stdio.h>
#include "../rsx_dispatch.c"

static rsx_dispatch state;
static rsx_texture_slot_words cached[RSX_DSP_NUM_TEXTURES];
static rsx_dsp_texture output[RSX_DSP_NUM_TEXTURES];
static unsigned full_decodes, changed_decodes;

static unsigned check_refresh(int force)
{
    unsigned changed = 0;
    for (unsigned u = 0; u < RSX_DSP_NUM_TEXTURES; ++u) {
        rsx_dsp_texture reference;
        rsx_dsp_get_texture(&state, u, &reference);
        changed += rsx_dsp_refresh_texture_slot(&state, u, &cached[u], &output[u], force);
        assert(!memcmp(&reference, &output[u], sizeof reference));
    }
    full_decodes += RSX_DSP_NUM_TEXTURES;
    changed_decodes += changed;
    return changed;
}

int main(void)
{
    rsx_dispatch_init(&state, NULL);
    assert(check_refresh(1) == 16);
    assert(check_refresh(0) == 0);
    for (unsigned u = 0; u < 16; ++u) {
        for (unsigned w = 0; w < 9; ++w) {
            unsigned method = w == 8 ? M_TEX_SIZE1 + u*4 : M_TEX_OFFSET + u*32 + w*4;
            unsigned saved = rsx_dsp_reg(&state, method);
            for (unsigned bit = 0; bit < 32; ++bit) {
                unsigned value = saved ^ (1u << bit);
                rsx_dispatch_method(&state, method, value);
                assert(check_refresh(0) == 1);
                rsx_dispatch_method(&state, method, value);
                assert(check_refresh(0) == 0);
                rsx_dispatch_method(&state, method, saved);
                rsx_dispatch_method(&state, method, value);
                assert(check_refresh(0) == 0);
                rsx_dispatch_method(&state, method, saved);
                assert(check_refresh(0) == 1);
            }
        }
    }
    u32 burst[16];
    for (unsigned i = 0; i < 16; ++i) burst[i] = __builtin_bswap32(0xa5a50000u + i);
    rsx_dispatch_burst(&state, M_TEX_SIZE1, 1, burst, 16);
    assert(check_refresh(0) == 16);
    rsx_dispatch_burst(&state, M_TEX_OFFSET + 7*4, 1, burst, 2);
    assert(check_refresh(0) == 2);
    rsx_dispatch_burst(&state, M_TEX_OFFSET + 15*32, 0, burst, 16);
    assert(check_refresh(0) == 1);
    static u32 replacement[RSX_DSP_NUM_REGS];
    rsx_dispatch_seed_registers(&state, replacement, RSX_DSP_NUM_REGS);
    assert(check_refresh(0) > 0);
    rsx_dispatch_init(&state, NULL);
    check_refresh(0);
    /* A split consumer can receive register blocks with no method callback. */
    static rsx_dispatch producer;
    rsx_dispatch_init(&producer, NULL);
    memcpy(producer.regs, state.regs, sizeof state.regs);
    rsx_dispatch_method(&producer, M_TEX_OFFSET + 0x20 * 4 + 4, 0x204);
    rsx_dispatch_method(&producer, M_TEX_SIZE1 + 4 * 14, 0x32100045);
    memcpy(state.regs, producer.regs, sizeof state.regs);
    assert(check_refresh(0) == 2);
    assert(check_refresh(0) == 0);
    memset(output, 0xab, sizeof output);
    assert(check_refresh(1) == 16);
    printf("Full %u, selective %u, all decoded records byte-identical\n", full_decodes, changed_decodes);
}
