#include "../vk_shadow_spirv.h"
#include <assert.h>
#include <stdio.h>
int main(int argc, char **argv) {
    assert(argc==3);
    FILE *f=fopen(argv[1],"rb"); assert(f);
    fseek(f,0,SEEK_END); long bytes=ftell(f); rewind(f); assert(bytes>0 && bytes%4==0);
    uint32_t *in=malloc(bytes); assert(in && fread(in,1,bytes,f)==(size_t)bytes); fclose(f);
    shadow_rows rows={0}; size_t n=0;
    uint32_t *out=shadow_instance_spirv(in,bytes/4,&rows,&n); free(in);
    if(!out) return 2;
    f=fopen(argv[2],"wb"); assert(f && fwrite(out,4,n,f)==n); fclose(f); free(out);
    for(unsigned i=0;i<rows.count;i++) printf("%u ",rows.source[i]);
    puts(""); return 0;
}
