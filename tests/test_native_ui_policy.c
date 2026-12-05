#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "../src/native_ui_policy.h"
int main(void){
    uint32_t ps[]={0xe792b40f,0xe7f02048,0xe9d65bbf,0x7d0e9aa8};
    uint32_t vs[]={0xdcca6aae,0x69d21c30,0xa1acdd95,0xcabeff6d};
    assert(aznur_pair(ps,vs)==1);ps[3]^=1;assert(!aznur_pair(ps,vs));ps[3]^=1;vs[3]^=1;assert(!aznur_pair(ps,vs));
    uint32_t ps2[]={0xdceb99b4,0x2fe179d4,0x1bf237a7,0x564d3e21};
    uint32_t ps3[]={0x6fe1ad18,0xd8997473,0x83fc3c0f,0x03d9db51};
    uint32_t vs2[]={0xc691132f,0xe8b69a3d,0x324bcde2,0x5706dbed};
    assert(aznur_pair(ps2,vs2)==2&&aznur_pair(ps3,vs2)==3&&!aznur_pair(ps3,vs));
    assert(!aznur_root_missing(1,0,1,1,7,7,7));
    assert(aznur_root_missing(0,1,0,0,0,0,7)==
           (AZNUR_ROOT_WINDOW|AZNUR_ROOT_INCOMPLETE|AZNUR_ROOT_PSO_ABSENT|AZNUR_ROOT_GRAPHICS_ABSENT|AZNUR_ROOT_VARIANT_MISMATCH));
    assert(aznur_root_missing(1,0,1,0,7,7,7)==AZNUR_ROOT_PSO_INVALID);
    assert(aznur_root_missing(1,0,1,1,7,8,7)==AZNUR_ROOT_OBSERVED_MISMATCH);
    assert(aznur_root_missing(1,0,1,1,7,7,8)==AZNUR_ROOT_VARIANT_MISMATCH);
    assert(aznur_depth_independent(0,0,0));
    assert(aznur_depth_independent(1,1,0));
    assert(!aznur_depth_independent(1,0,0)&&!aznur_depth_independent(1,1,1));
    assert(aznur_single_sample(1,0,1)&&aznur_single_sample(1,0,0xffffffffu));
    assert(!aznur_single_sample(1,0,2)&&!aznur_single_sample(2,0,1));
    AznurScissor clip;
    assert(aznur_scale_scissor((AznurScissor){80,45,410,280},1920,800,3840,1600,&clip));
    assert(clip.left==160&&clip.top==90&&clip.right==820&&clip.bottom==560);
    assert(aznur_scale_scissor((AznurScissor){0,0,1920,816},1920,800,3840,1600,&clip));
    assert(clip.right==3840&&clip.bottom==1600);
    assert(!aznur_scale_scissor((AznurScissor){1,1,128,128},2592,1080,3840,1600,&clip));
    assert(!aznur_scale_scissor((AznurScissor){1920,0,1930,20},1920,800,3840,1600,&clip));
    assert(!aznur_scale_scissor((AznurScissor){-1,0,20,20},1920,800,3840,1600,&clip));
    assert(!aznur_scale_scissor((AznurScissor){0,0,20,20},0,800,3840,1600,&clip));
    AznurReq req[AZNUR_MAX_REQ];
    assert(aznur_requirements(1,req)==6);
    assert(aznur_requirements(2,req)==4);
    assert(aznur_requirements(3,req)==6);
    AzrbSchemaRow rows[]={
        {0,AZRB_VS,AZRB_CBV,13,0,1,0,AZRB_CONSTANT},
        {1,AZRB_PS,AZRB_SRV,0,0,UINT32_MAX,3,AZRB_TABLE},
        {2,AZRB_PS,AZRB_SAMPLER,0,0,1,0,AZRB_STATIC}};
    AznurBinding b;
    AznurReq q={AZRB_VS,AZRB_CBV,13,4,0};
    assert(aznur_resolve_binding(&q,rows,3,2,0,0,&b)&&b.mode==AZRB_CONSTANT&&b.root==0);
    q=(AznurReq){AZRB_PS,AZRB_SRV,7,0,3};
    assert(aznur_resolve_binding(&q,rows,3,2,0,0,&b)&&b.offset==10);
    assert(!aznur_resolve_binding(&q,rows,3,2,0x400,0,&b));
    assert(!aznur_resolve_binding(&q,rows,3,2,0,1,&b));
    AzrbSchemaRow duplicate[]={rows[1],rows[1]};
    assert(!aznur_resolve_binding(&q,duplicate,2,2,0,0,&b));
    AznurTail t={0};
    assert(!aznur_contiguous(&t,1,1)&&aznur_budget(&t,1));
    aznur_note(&t,10,100,1);
    assert(aznur_contiguous(&t,11,101));
    assert(!aznur_contiguous(&t,11,102)&&!aznur_contiguous(&t,12,101));
    aznur_note(&t,11,101,0);assert(t.draws==2&&t.total==2);
    aznur_note(&t,14,105,1);assert(t.draws==1&&t.total==3);
    aznur_note(&t,20,111,1);assert(!aznur_budget(&t,1)&&aznur_budget(&t,0));
    t.total=48;assert(!aznur_budget(&t,0));assert(!aznur_adjacent(UINT64_MAX,0,1));
    uint32_t rng=1;
    for(unsigned i=0;i<10000;++i){
        rng=rng*1664525u+1013904223u;double base=(rng>>8)/16777215.0;
        double direct=base,black=0,white=1,alpha=0;
        for(unsigned j=0;j<7;++j){
            rng=rng*1664525u+1013904223u;double a=(rng>>8)/16777215.0;
            rng=rng*1664525u+1013904223u;double c=(rng>>8)/16777215.0;
            direct=aznur_sat(c+(1-a)*direct);black=aznur_sat(c+(1-a)*black);
            white=aznur_sat(c+(1-a)*white);alpha=aznur_sat(a+(1-a)*alpha);
        }
        assert(fabs(direct-aznur_combine(base,black,white,alpha))<1e-12);
    }
    puts("PASS: exact UI pairs, contiguous suffix, cost caps, 10000 dual-background blend cases");
    return 0;
}
