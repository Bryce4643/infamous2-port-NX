#include "rsx_texture_layout.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { u8 *tex_staging; } g;
static struct { char dump_dir[2]; } s_mods;
static int raw_dump, fail_reserve, reserves;
static int eng_texdump_on(void) { return raw_dump; }
static int eng_staging_reserve(u32 bytes) {
    ++reserves;
    if (fail_reserve) return 0;
    u8 *p = realloc(g.tex_staging, bytes);
    if (!p) return 0;
    g.tex_staging = p;
    return 1;
}
#include "production.inc"

int main(void) {
    u8 source[8192 + 7], expected[8192];
    for (size_t i=0; i < sizeof source; i++) source[i]=(u8)((i*2377u)^((i/403u)*23u));
    unsigned checks=0;
    for (u32 fmt=0x80; fmt<=0xbf; ++fmt) {
        for (u32 pitch=0; pitch<=63; pitch+=63) {
            rsx_tex_level level={0};
            level.w=8; level.h=16; level.offset=7;
            rsx_texture_layout_pitched(fmt,level.w,level.h,pitch,&level.tl);
            u32 bytes=level.tl.rows*level.tl.dst_row_bytes;
            for (unsigned flags=0; flags<16; flags++) {
                u32 face=flags&1, mip=(flags>>1)&1;
                raw_dump=(flags>>2)&1;
                s_mods.dump_dir[0]=(flags>>3)&1;
                int linear=((fmt&0x20)!=0);
                u32 base=fmt&0x9f;
                int native=level.tl.compressed ||
                    (linear && (level.tl.fmt==RSX_TEXFMT_R8 || base==0x8b || base==0x8c || base==0x8d));
                int direct=native && level.tl.row_bytes==level.tl.dst_row_bytes &&
                    (face || mip || (!raw_dump && !s_mods.dump_dir[0]));
                rsx_texture_decode(expected,level.tl.dst_row_bytes,source+level.offset,
                                   level.w,level.h,&level.tl,rsx_texture_argb_is_rgba());
                reserves=0;
                const u8 *pixels=eng_texture_upload_pixels(&level,source,face,mip);
                assert(pixels && !memcmp(expected,pixels,bytes));
                assert((pixels==source+level.offset)==direct && reserves==!direct);
                fail_reserve=1;
                pixels=eng_texture_upload_pixels(&level,source,face,mip);
                assert(pixels==(direct ? source+level.offset : NULL));
                fail_reserve=0;
                ++checks;
            }
        }
    }
    free(g.tex_staging);
    printf("PASS %u direct, converted, pitched, diagnostic and allocation cases\n",checks);
}
