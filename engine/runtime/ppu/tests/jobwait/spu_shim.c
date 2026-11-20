/* Thin C shim: drive the repository's SPU channel code (spu_wrch -> mfc_submit -> the real PUT and lock-line paths)
 * from the C++ test.  Nothing here re-implements an MFC rule; every call is the channel write a lifted SPU program
 * makes (compare engine/runtime/spu/tests/test_spu_lockline_peer.c, which drives it the same way). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"

void spu_wrch(spu_context* ctx, uint32_t channel, u128 value);

static void wrch(spu_context* c, uint32_t ch, uint32_t v) { spu_wrch(c, ch, spu_make_preferred_u32(v)); }

spu_context* jw_spu_new(int id)
{
    spu_context* c = NULL;
    if (posix_memalign((void**)&c, 128, sizeof *c)) return NULL;
    memset(c, 0, sizeof *c);
    spu_context_init(c, 0);
    c->spu_id = (uint32_t)id;
    return c;
}

uint8_t* jw_spu_ls(spu_context* c) { return c->ls; }

static void cmd(spu_context* c, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t command)
{
    wrch(c, MFC_LSA, lsa);
    wrch(c, MFC_EAH, 0);
    wrch(c, MFC_EAL, ea);
    wrch(c, MFC_Size, size);
    wrch(c, MFC_TagID, 0);
    wrch(c, MFC_Cmd, command);
}

void jw_spu_getllar(spu_context* c, uint32_t lsa, uint32_t ea) { cmd(c, lsa, ea, 128, MFC_GETLLAR_CMD); }
/* returns MFC_RdAtomicStat: 0 = the line was committed, 1 = the reservation was lost */
int jw_spu_putllc(spu_context* c, uint32_t lsa, uint32_t ea) { cmd(c, lsa, ea, 128, MFC_PUTLLC_CMD); return (int)c->atomic_stat; }
void jw_spu_putlluc(spu_context* c, uint32_t lsa, uint32_t ea) { cmd(c, lsa, ea, 128, MFC_PUTLLUC_CMD); }
void jw_spu_put(spu_context* c, uint32_t lsa, uint32_t ea, uint32_t size) { cmd(c, lsa, ea, size, MFC_PUT_CMD); }
