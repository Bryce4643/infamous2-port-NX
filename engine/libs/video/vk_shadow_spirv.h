/* Specialize the generated VPConst block for consecutive shadow instances.
 * Only constant-indexed accesses to the original 512-row register file and
 * its two viewport vectors are accepted. Unknown shader shapes stay direct. */
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { unsigned count; uint16_t source[64]; } shadow_rows;

enum shadow_op {
    SI_ENTRY=15, SI_INT=21, SI_FLOAT=22, SI_VECTOR=23, SI_ARRAY=28,
    SI_STRUCT=30, SI_PTR=32, SI_CONST=43, SI_FUNCTION=54, SI_VAR=59,
    SI_LOAD=61, SI_ACCESS=65, SI_DEC=71, SI_MEMBER_DEC=72, SI_ADD=128, SI_MUL=132
};
static const uint32_t *shadow_def(const uint32_t **defs, uint32_t bound, uint32_t id, unsigned op)
{
    return id < bound && defs[id] && (defs[id][0]&65535u)==op ? defs[id] : NULL;
}
static int shadow_literal(const uint32_t **defs, uint32_t bound, uint32_t id, uint32_t *value)
{
    const uint32_t *c=shadow_def(defs,bound,id,SI_CONST);
    if (!c || c[0]>>16 != 4) return 0;
    const uint32_t *type=shadow_def(defs,bound,c[1],SI_INT);
    if (!type || type[2]!=32) return 0;
    *value=c[3]; return 1;
}
static int shadow_access_row(const uint32_t *p,const uint32_t **defs,uint32_t bound,
                             unsigned *skip, uint32_t *row)
{
    uint32_t member;
    if ((p[0]>>16)<5 || !shadow_literal(defs,bound,p[4],&member) || member>2) return 0;
    *skip=5;
    if (member) { *row=511+member; return 1; }
    *skip=6;
    return (p[0]>>16)>=6 && shadow_literal(defs,bound,p[5],row) && *row<512;
}

static uint32_t *shadow_instance_spirv(const uint32_t *words,size_t length,shadow_rows *layout,size_t *out_length)
{
    *out_length=0; layout->count=0;
    if (length<6 || length>262144 || words[0]!=0x07230203 || words[1]!=0x10000 ||
        !words[3] || words[3]>1048576) return NULL;
    uint32_t bound=words[3], uniform=0, integer=0, input_ptr=0, entries=0, has_set=0;
    const uint32_t **defs=calloc(bound,sizeof(*defs));
    uint32_t *out=NULL;
    int in_function=0, accesses=0, decorated=0, globals=0;
    int row_index[514];
    for(unsigned i=0;i<514;i++) row_index[i]=-1;
    if (!defs) return NULL;
    for(size_t i=5;i<length;){
        const uint32_t *p=words+i; unsigned n=p[0]>>16, op=p[0]&65535u;
        if (!n || n>length-i) goto fail;
        unsigned id=0;
        switch(op){
        case SI_ENTRY: if(n<4 || p[1]!=0 || ++entries!=1) goto fail; break;
        case SI_DEC:
            if(n>=4 && p[2]==11 && (p[3]==43 || p[3]==6)) goto fail;
            if(n==4 && p[2]==33 && p[3]==0){ if(uniform) goto fail; uniform=p[1]; }
            break;
        case SI_INT: if(n!=4) goto fail; if(p[2]==32 && p[3]==1) integer=p[1]; id=p[1];break;
        case SI_FLOAT: if(n!=3) goto fail; id=p[1];break;
        case SI_VECTOR: case SI_ARRAY: case SI_PTR: if(n!=4) goto fail; id=p[1];break;
        case SI_STRUCT: if(n<2) goto fail; id=p[1];break;
        case SI_CONST: if(n<4) goto fail; id=p[2];break;
        case SI_VAR: if(n<4) goto fail; id=p[2];break;
        }
        if(id){ if(id>=bound || defs[id]) goto fail; defs[id]=p; }
        i+=n;
    }
    const uint32_t *v=shadow_def(defs,bound,uniform,SI_VAR);
    if(entries!=1 || !v || v[3]!=2) goto fail;
    const uint32_t *ptr=shadow_def(defs,bound,v[1],SI_PTR);
    if(!ptr || ptr[2]!=2) goto fail;
    const uint32_t *block=shadow_def(defs,bound,ptr[3],SI_STRUCT);
    if(!block || block[0]>>16!=5 || block[3]!=block[4]) goto fail;
    const uint32_t *array=shadow_def(defs,bound,block[2],SI_ARRAY);
    const uint32_t *vec=shadow_def(defs,bound,block[3],SI_VECTOR);
    uint32_t array_size;
    if(!array || !vec || array[2]!=vec[1] || vec[3]!=4 ||
       !shadow_literal(defs,bound,array[3],&array_size) || array_size!=512) goto fail;
    const uint32_t *scalar=shadow_def(defs,bound,vec[2],SI_FLOAT);
    if(!scalar || scalar[2]!=32) goto fail;
    unsigned offsets=0, array_stride=0, block_dec=0;
    for(size_t i=5;i<length;){
        const uint32_t *p=words+i; unsigned n=p[0]>>16, op=p[0]&65535u;
        if(op==SI_PTR && p[2]==1 && integer && p[3]==integer) input_ptr=p[1];
        if(op==SI_MEMBER_DEC && n==5 && p[1]==block[1] && p[2]<3 && p[3]==35){
            static const unsigned expected[]={0,8192,8208};
            if(p[4]!=expected[p[2]]) goto fail;
            offsets|=1u<<p[2];
        }
        if(op==SI_DEC && n==3 && p[1]==block[1] && p[2]==2) block_dec=1;
        if(op==SI_DEC && n==4 && p[1]==array[1] && p[2]==6 && p[3]==16) array_stride=1;
        if(op==SI_DEC && n==4 && p[1]==uniform && p[2]==34 && !p[3]) has_set=1;
        if(op==SI_FUNCTION) in_function=1;
        if(in_function){
            for(unsigned j=1;j<n;j++) if(p[j]==uniform && !(op==SI_ACCESS && j==3)) goto fail;
            if(op==SI_ACCESS && n>=5 && p[3]==uniform){
                unsigned skip;uint32_t row;
                if(!shadow_access_row(p,defs,bound,&skip,&row)) goto fail;
                if(row_index[row]<0){
                    if(layout->count==64) goto fail;
                    row_index[row]=(int)layout->count;layout->source[layout->count++]=(uint16_t)row;
                }
                accesses++;
            }
        }
        i+=n;
    }
    if(!accesses || offsets!=7 || !has_set || !array_stride || !block_dec) goto fail;
    /* Each rewritten access adds at most 15 words. */
    out=malloc((length+16u*(size_t)accesses+4u*(layout->count+1)+32)*sizeof(*out));
    if(!out) goto fail;
    uint32_t *q=out, next=bound;
    const int new_int=!integer,new_ptr=!input_ptr;
    if(new_int) integer=next++;
    if(new_ptr) input_ptr=next++;
    uint32_t instance=next++, constants=next; next+=layout->count+1;
    memcpy(q,words,20);q+=5;
#define SI_EMIT(op,...) do { const uint32_t args[]={__VA_ARGS__}; *q++=((1u+sizeof(args)/4u)<<16)|(op); memcpy(q,args,sizeof(args));q+=sizeof(args)/4u; } while(0)
    for(size_t i=5;i<length;){
        const uint32_t *p=words+i; unsigned n=p[0]>>16, op=p[0]&65535u;
        if(!decorated && op>=19 && op<=39){ SI_EMIT(SI_DEC,instance,11,43); decorated=1; }
        if(!globals && op==SI_FUNCTION){
            if(new_int) { SI_EMIT(SI_INT,integer,32,1); }
            if(new_ptr) { SI_EMIT(SI_PTR,input_ptr,1,integer); }
            SI_EMIT(SI_VAR,input_ptr,instance,1);
            for(unsigned j=0;j<=layout->count;j++) SI_EMIT(SI_CONST,integer,constants+j,j);
            globals=1;
        }
        if(op==SI_ENTRY){
            *q++=((n+1)<<16)|op;memcpy(q,p+1,4*(n-1));q+=n-1;*q++=instance;
        } else if(op==SI_ACCESS && n>=5 && p[3]==uniform){
            uint32_t row, idx=next++,base=next++,at=next++;unsigned skip;
            if(!shadow_access_row(p,defs,bound,&skip,&row)) goto fail;
            SI_EMIT(SI_LOAD,integer,idx,instance);
            SI_EMIT(SI_MUL,integer,base,idx,constants+layout->count);
            SI_EMIT(SI_ADD,integer,at,base,constants+(unsigned)row_index[row]);
            *q++=((6+n-skip)<<16)|op;*q++=p[1];*q++=p[2];*q++=uniform;*q++=constants;*q++=at;
            memcpy(q,p+skip,4*(n-skip));q+=n-skip;
        } else { memcpy(q,p,4*n);q+=n; }
        i+=n;
    }
#undef SI_EMIT
    if(!globals || !decorated) goto fail;
    out[3]=next; *out_length=(size_t)(q-out);free(defs);return out;
fail:
    free(defs);free(out);layout->count=0;return NULL;
}
