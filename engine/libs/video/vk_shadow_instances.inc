/* Included in the Switch backend after the engine pipeline and arena definitions. */
#include "rsx_fifo_draw_scope.h"
typedef struct vk_shadow_variants {
    shadow_rows layout;
    VkShaderModule module;
    VkPipeline pipelines[VK_ENG_TOPOLOGIES][4];
    u32 attempted;
} vk_shadow_variants;

static void vk_shadow_release(vk_shadow_variants *variants)
{
    if (!variants) return;
    for (unsigned i=0;i<VK_ENG_TOPOLOGIES;i++)
        for (unsigned k=0;k<4;k++)
            if (variants->pipelines[i][k])
                pvkDestroyPipeline(s_vk.device, variants->pipelines[i][k], NULL);
    if (variants->module) pvkDestroyShaderModule(s_vk.device,variants->module,NULL);
    free(variants);
}

static VkPipeline vk_shadow_variant(vk_eng_pipe *p, unsigned topo, VkPipeline original)
{
    if (!p->shadow) {
        p->shadow=calloc(1,sizeof(*p->shadow));
        if (!p->shadow) return VK_NULL_HANDLE;
        /* The ordinary shader-cache hit already retained these words. Avoid I/O
         * or another HLSL translation on the render thread. */
        const vk_sc_mem_ent *entry=(p->key_ok & 1) ? vk_sc_mem_get(p->key[0]) : NULL;
        if (entry) {
            size_t n=0;
            u32 *words=shadow_instance_spirv(entry->w,entry->n,&p->shadow->layout,&n);
            if (words) {
                VkShaderModuleCreateInfo ci={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                    .codeSize=n*sizeof(*words),.pCode=words};
                if (pvkCreateShaderModule(s_vk.device,&ci,NULL,&p->shadow->module)!=VK_SUCCESS)
                    p->shadow->module=VK_NULL_HANDLE;
                free(words);
            }
        }
    }
    vk_shadow_variants *variants=p->shadow;
    if (!variants->module || topo>=VK_ENG_TOPOLOGIES) return VK_NULL_HANDLE;
    for (unsigned k=0;k<4;k++) {
        if (__atomic_load_n(&p->variant[topo][k],__ATOMIC_ACQUIRE)!=original) continue;
        u32 bit=1u<<(4*topo+k);
        if (!(variants->attempted & bit)) {
            vk_ev_in in;
            vk_ev_from(p,topo,k,0,&in);
            in.vs=variants->module;
            variants->attempted|=bit;
            vk_eng_variant_build(&in,&variants->pipelines[topo][k],0);
        }
        return variants->pipelines[topo][k];
    }
    return VK_NULL_HANDLE;
}

enum { VK_SHADOW_MAX_INSTANCES=32, VK_SHADOW_VS_BYTES=514*16 };
static _Thread_local struct {
    int enabled, stats;
    unsigned long long groups, joined;
    u32 indices, topology, generation, regular[2], packed_offset, capacity;
    VkPipeline original, instanced;
    VkCommandBuffer cmd;
    VkDescriptorSet set;
    VkBuffer vb, ib, uniforms;
    VkDeviceSize vo, io;
    vk_eng_pipe *program;
} shadow_group;

static void vk_shadow_flush(void)
{
    u32 n=vk_shadow_pending_count;
    if (!n) return;
    vk_shadow_pending_count=0;
    VkCommandBuffer cmd=shadow_group.cmd;
    if (n>1) {
        u32 offsets[2]={shadow_group.packed_offset,shadow_group.regular[1]};
        (pvkCmdBindPipeline)(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,shadow_group.instanced);
        (pvkCmdBindDescriptorSets)(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,s_g.pipe_layout,
                                   0,1,&shadow_group.set,2,offsets);
    }
    (pvkCmdDrawIndexed)(cmd,shadow_group.indices,n,0,0,0);
    ++s_gp_ops[7];
    if (n>1) {
        if (shadow_group.stats) {
            shadow_group.joined+=n-1;
            ++shadow_group.groups;
            if (shadow_group.groups==1 || !(shadow_group.groups & 1023))
                fprintf(stderr,"[shadow-instances] groups=%llu saved_draw_calls=%llu\n",
                        shadow_group.groups,shadow_group.joined);
        }
        /* The engine cache still describes the first draw's bindings. */
        (pvkCmdBindPipeline)(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,shadow_group.original);
        (pvkCmdBindDescriptorSets)(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,s_g.pipe_layout,
                                   0,1,&shadow_group.set,2,shadow_group.regular);
    }
}

static int vk_shadow_allowed(void)
{
    if (!s_eng_bound.depth || s_eng_bound.depth>=VK_ENG_MAX_OBJ ||
        !s_eobj[s_eng_bound.depth].route_shadow || !s_batch.rp_open || s_fdb.verify ||
        s_fdc.on || s_rtd.phase==1 || s_e2.vs_bytes!=VK_SHADOW_VS_BYTES ||
        !s_batch.uarena.coherent) return 0;
    if (!shadow_group.enabled) {
        const char *value=getenv("PS3RECOMP_VK_SHADOW_INSTANCES");
        const char *stats=getenv("PS3RECOMP_VK_SHADOW_INSTANCE_STATS");
        shadow_group.stats=stats && !strcmp(stats,"1");
        shadow_group.enabled=value && !strcmp(value,"0") ? -1 : 1;
    }
    return shadow_group.enabled>0 && rsx_finish_in_current_drain(vk_shadow_flush);
}
static void vk_shadow_rows_copy(u8 *dest, const u8 *source, const shadow_rows *layout)
{
    for (unsigned i=0;i<layout->count;i++)
        memcpy(dest+16*i,source+16*layout->source[i],16);
}
/* (shrows) The rows a joined draw adds came from its constant window in the uniform arena -- write-combined
 * memory on the Switch, where reading each 16-byte row back stalls (~4% of the Switch 2 RSX thread in the
 * city, all at that load). The window was just filled from the draw's own CPU-side rows (vk_eng_cwin:
 * s_e2.vs_rows over vs_first..vs_count, then the tail), or is an earlier window proven to hold the same, so
 * the row is read there instead; a row outside both (or straddling the tail) still comes from the arena.
 * PS3RECOMP_VK_SHADOW_CPU_ROWS (live): 1 = on (default), 0 = the arena, 2 = both, compared (differences
 * counted in [shadow-rows] lines; the arena's bytes are used). */
static volatile int s_shrows_mode=-1;
static unsigned long long s_shrows_checked, s_shrows_diff;
static int vk_shrows_apply(const char *v)
{
    __atomic_store_n(&s_shrows_mode,(v && *v) ? atoi(v) : 1,__ATOMIC_RELAXED);
    return 1;
}
static inline int vk_shrows_mode(void)
{
    int m=__atomic_load_n(&s_shrows_mode,__ATOMIC_RELAXED);
    if (__builtin_expect(m<0,0)) {
        const char *e=getenv("PS3RECOMP_VK_SHADOW_CPU_ROWS");
        vk_shrows_apply(e ? e : "1");
        ps3_setting_register("PS3RECOMP_VK_SHADOW_CPU_ROWS",vk_shrows_apply);
        m=__atomic_load_n(&s_shrows_mode,__ATOMIC_RELAXED);
    }
    return m;
}
static inline const u8 *vk_shadow_cpu_row(unsigned r)
{
    const u32 off=16u*r;
    if (s_e2.vs_tail_bytes && off<s_e2.vs_tail_off+s_e2.vs_tail_bytes && off+16u>s_e2.vs_tail_off)
        return off>=s_e2.vs_tail_off && off+16u<=s_e2.vs_tail_off+s_e2.vs_tail_bytes
               ? s_e2.vs_tail+(off-s_e2.vs_tail_off) : NULL;
    if (s_e2.vs_ranged && s_e2.vs_rows && r>=s_e2.vs_first && r<s_e2.vs_first+s_e2.vs_count)
        return s_e2.vs_rows+off;
    return NULL;
}
static void vk_shadow_rows_copy_draw(u8 *dest, const u8 *window, const shadow_rows *layout)
{
    const int mode=vk_shrows_mode();
    if (!mode) { vk_shadow_rows_copy(dest,window,layout); return; }
    for (unsigned i=0;i<layout->count;i++) {
        const u8 *cpu=vk_shadow_cpu_row(layout->source[i]);
        const u8 *arena=window+16*layout->source[i];
        if (mode==2 && cpu) {
            ++s_shrows_checked;
            if (memcmp(cpu,arena,16) && (++s_shrows_diff<=8 || !(s_shrows_diff & 4095)))
                fprintf(stderr,"[shadow-rows] CPU row %u differs from the arena's (%llu of %llu rows checked)\n",
                        layout->source[i],s_shrows_diff,s_shrows_checked);
            else if (!(s_shrows_checked & ((1u<<20)-1)))
                fprintf(stderr,"[shadow-rows] %llu rows checked, %llu differ\n",s_shrows_checked,s_shrows_diff);
            cpu=NULL;
        }
        memcpy(dest+16*i,cpu ? cpu : arena,16);
    }
}
static int vk_shadow_join(vk_eng_pipe *p,VkPipeline pipe,VkDescriptorSet set,
                          VkBuffer vb,VkDeviceSize vo,VkBuffer ib,VkDeviceSize io,
                          u32 indices,VkDeviceSize vs,VkDeviceSize ps)
{
    if (!vk_shadow_pending_count || !vk_shadow_allowed() || p!=shadow_group.program ||
        s_vk.cmd!=shadow_group.cmd || s_dset_gen!=shadow_group.generation ||
        s_batch.uarena.buf!=shadow_group.uniforms ||
        pipe!=shadow_group.original || set!=shadow_group.set || ps!=shadow_group.regular[1] ||
        vb!=shadow_group.vb || vo!=shadow_group.vo || ib!=shadow_group.ib ||
        io!=shadow_group.io || indices!=shadow_group.indices) return 0;
    vk_buffer *arena=&s_batch.uarena;
    if (arena->size<VK_SHADOW_VS_BYTES || vs>arena->size-VK_SHADOW_VS_BYTES) return 0;
    if (vk_shadow_pending_count==1) {
        VkPipeline alt=vk_shadow_variant(p,shadow_group.topology,pipe);
        if (!alt || vk_shadow_pending_count!=1) return 0;
        const unsigned rows=p->shadow->layout.count;
        const unsigned available=512u/rows;
        const unsigned capacity=available<VK_SHADOW_MAX_INSTANCES ? available : VK_SHADOW_MAX_INSTANCES;
        const VkDeviceSize at=(s_batch.ucur+s_batch.ualign-1) & ~(s_batch.ualign-1);
        const VkDeviceSize bytes=capacity*rows*16;
        if (at>UINT32_MAX || at>arena->size-VK_SHADOW_VS_BYTES ||
            shadow_group.regular[0]>arena->size-VK_SHADOW_VS_BYTES) return 0;
        /* Ranged windows can alias unused rows. Reserve only above every
         * shader-visible source row from these first two draws. */
        for (unsigned i=0;i<rows;i++) {
            VkDeviceSize end=16u*(p->shadow->layout.source[i]+1u);
            if (shadow_group.regular[0]+end>at || vs+end>at) return 0;
        }
        s_batch.ucur=at+bytes;
        shadow_group.capacity=capacity;
        shadow_group.packed_offset=(u32)at;
        shadow_group.instanced=alt;
        vk_shadow_rows_copy((u8*)arena->ptr+at,(u8*)arena->ptr+shadow_group.regular[0],&p->shadow->layout);
    }
    if (vk_shadow_pending_count>=shadow_group.capacity) return 0;
    const shadow_rows *layout=&p->shadow->layout;
    const size_t stride=16u*layout->count;
    const VkDeviceSize packed=shadow_group.packed_offset;
    for (unsigned i=0;i<layout->count;i++) {
        VkDeviceSize source=vs+16u*layout->source[i];
        if (source<packed+stride*shadow_group.capacity && source+16>packed) return 0;
    }
    vk_shadow_rows_copy_draw((u8*)arena->ptr+packed+stride*vk_shadow_pending_count,
                             (u8*)arena->ptr+vs,layout);
    ++vk_shadow_pending_count;
    return 1;
}

static void vk_shadow_draw(int eligible,vk_eng_pipe *p,u32 topology,VkPipeline pipe,
                           VkDescriptorSet set,VkBuffer vb,VkDeviceSize vo,VkBuffer ib,VkDeviceSize io,
                           u32 indices,VkDeviceSize vs,VkDeviceSize ps)
{
    vk_shadow_flush();
    if (!eligible || !vk_shadow_allowed() || (p->shadow && !p->shadow->module)) {
        (pvkCmdDrawIndexed)(s_vk.cmd,indices,1,0,0,0);
        ++s_gp_ops[7];
        return;
    }
    shadow_group.program=p; shadow_group.original=pipe; shadow_group.topology=topology;
    shadow_group.set=set; shadow_group.cmd=s_vk.cmd; shadow_group.generation=s_dset_gen;
    shadow_group.uniforms=s_batch.uarena.buf;
    shadow_group.vb=vb;shadow_group.vo=vo;shadow_group.ib=ib;shadow_group.io=io;
    shadow_group.regular[0]=(u32)vs;shadow_group.regular[1]=(u32)ps;
    shadow_group.indices=indices;vk_shadow_pending_count=1;
}
