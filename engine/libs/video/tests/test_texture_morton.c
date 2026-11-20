/* Check complete converted images against a per-texel scalar address oracle.
 * Including 3xN and Nx3 covers callers supplying a cropped Morton layout. */
#include "rsx_texture_layout.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    const u32 dims[] = {1, 2, 3, 4, 7, 8, 15, 16, 32};
    unsigned checked = 0;
    for (u32 fmt = 0x80; fmt <= 0x9f; ++fmt)
        for (size_t i=0; i<sizeof dims/sizeof *dims; ++i)
            for (size_t j=0; j<sizeof dims/sizeof *dims; ++j) {
                const u32 w=dims[i], h=dims[j], lw=rsx_log2_ceil(w), lh=rsx_log2_ceil(h);
                rsx_tex_layout layout, pixel;
                rsx_texture_layout(fmt,w,h,&layout);
                if (layout.compressed) continue;
                layout.swizzled = 1;
                rsx_texture_layout(fmt|0x20u,1,1,&pixel);
                const u32 pitch=layout.dst_row_bytes+7;
                const size_t guest_size=(1ull<<lw)*(1ull<<lh)*layout.bytes_per_texel;
                const size_t out_size=(size_t)pitch*h+2;
                u8* src=malloc(guest_size+1), *actual=malloc(out_size), *want=malloc(out_size);
                assert(src && actual && want);
                unsigned rng=fmt*8131+w*1367+h;
                for (size_t k=1; k<=guest_size; k++) {
                    rng = 1664525u*rng+1013904223u;
                    src[k] = (u8)(rng>>24);
                }
                for (int rgba=0; rgba<2; ++rgba) {
                    memset(actual,0x93,out_size); memset(want,0x93,out_size);
                    for (u32 y=0; y<h; ++y)
                        for (u32 x=0; x<w; ++x) {
                            u32 off=rsx_swizzle_offset(x,y,lw,lh);
                            rsx_texture_decode(want+1+(size_t)y*pitch+x*pixel.dst_bytes_per_texel,pixel.dst_row_bytes,
                                               src+1+(size_t)off*pixel.bytes_per_texel,1,1,&pixel,rgba);
                        }
                    rsx_texture_decode(actual+1,pitch,src+1,w,h,&layout,rgba);
                    assert(memcmp(actual,want,out_size)==0);
                    ++checked;
                }
                free(want); free(actual); free(src);
            }
    printf("PASS %u cropped, rectangular and square swizzled images including padding and guards\n",checked);
}
