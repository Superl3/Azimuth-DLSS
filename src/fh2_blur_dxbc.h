#ifndef AZIMUTH_FH2_BLUR_DXBC_H
#define AZIMUTH_FH2_BLUR_DXBC_H
#include "postfx_dxbc.h"
/* A deliberately narrow SM5.0 rewrite. Runtime caller must first verify the
   exact FH2 PostFX PS/VS pair and the actual signed two-channel t3 SRV.
   Attenuate ONLY sampled x/y components in a temp register; never modify
   the source resource, shared descriptors, unrelated channels or constants.
   A matched sample is not proof that scale 0 fully disables artistic blur. */
typedef struct { uint32_t off,words; } AzblurCode;
typedef struct { uint32_t reg,mask; } AzblurSample;
static inline int azblur_code(const unsigned char *p,size_t size,AzblurCode *c){
    if(!p||!c||size<32||size>1048576||memcmp(p,"DXBC",4)||
       azdx_u32(p+20)!=1||azdx_u32(p+24)!=size)return 0;
    unsigned char hash[16];azdx_retail(p+20,size-20,hash);
    if(memcmp(hash,p+4,16))return 0;
    uint32_t parts=azdx_u32(p+28),off=0,bytes=0;
    if(!parts||parts>64||32u+4u*parts>size)return 0;
    for(uint32_t i=0;i<parts;++i){
        uint32_t o=azdx_u32(p+32+4*i);
        if(o<32+4*parts||o>size-8||(o&3))return 0;
        uint32_t n=azdx_u32(p+o+4);if(n>size-o-8)return 0;
        for(uint32_t j=0;j<i;++j){
            uint32_t x=azdx_u32(p+32+4*j),y=azdx_u32(p+x+4);
            if(o<x+8+y&&x<o+8+n)return 0;
        }
        if(!memcmp(p+o,"SHEX",4)||!memcmp(p+o,"SHDR",4)){
            if(off)return 0;
            off=o;bytes=n;
        }
    }
    if(!off||bytes<8||(bytes&3)||azdx_u32(p+off+8)!=0x50||
       azdx_u32(p+off+12)!=bytes/4)return 0;
    *c=(AzblurCode){off,bytes/4};return 1;
}
/* Only unextended, immediate-index operands. Refuse unsupported encodings,
   rather than guessing an operand length or writing a different register. */
static inline uint32_t azblur_operand(const unsigned char *p,uint32_t n){
    if(!n)return 0;
    uint32_t t=azdx_u32(p),type=(t>>12)&255u,dim=(t>>20)&3u;
    if(t&0xffc00000u)return 0;
    uint32_t words=1+dim;
    if(type==4){
        if(dim)return 0;
        words+=(t&3u)==1?1u:(t&3u)==2?4u:0u;
        if(words==1)return 0;
    }else if(type!=0&&type!=1&&type!=6&&type!=7&&type!=8)return 0;
    return words<=n?words:0;
}
/* Detect extended t3 operands too; the narrow transformer will reject
   them. A relative resource index in a possible resource operand cannot
   establish that t3 is absent, so reject rather than silently miss it. */
static inline int azblur_possible_t3(const unsigned char *p,uint32_t n){
    if(!n)return 0;
    uint32_t t=azdx_u32(p);
    if(((t>>12)&255u)!=7u||((t>>20)&3u)!=1u||(t&3u)!=2u)return 0;
    if((t>>22)&7u)return -1;
    uint32_t i=1,ext=t;
    while(ext&0x80000000u){if(i>=n)return -1;ext=azdx_u32(p+4*i++);}
    if(i>=n)return -1;
    return azdx_u32(p+4*i)==3?1:0;
}
/* Return 1 for a supported t3 sample/load, 0 for an unrelated instruction,
   -1 for any possible unsupported t3 use. Resource declaration is not a read.
   We conservatively reject ambiguous words that look like a t3 operand. */
static inline int azblur_ins(const unsigned char *ins,uint32_t n,AzblurSample *s){
    uint32_t op=azdx_u32(ins),kind=op&0x7ffu;
    if(kind==53||kind==88)return 0; /* customdata / dcl_resource */
    unsigned candidates=0;uint32_t resource_at=0;
    for(uint32_t i=1;i+1<n;++i){int hit=azblur_possible_t3(ins+4*i,n-i);if(hit<0)return -1;if(hit){++candidates;resource_at=i;}}
    if(!candidates)return 0;
    if(candidates!=1||(kind!=45&&kind!=69&&kind!=72&&kind!=74)||(op&0x00fff800u))return -1;
    uint32_t at=1,ext=op;
    while(ext&0x80000000u){if(at>=n)return -1;ext=azdx_u32(ins+4*at++);}
    if(at+2>n)return -1;
    uint32_t dst=azdx_u32(ins+4*at);
    if((dst&0xffffff0fu)!=0x00100002u||!(dst&0xf0u))return -1;
    uint32_t reg=azdx_u32(ins+4*(at+1));at+=2;
    uint32_t coord=azblur_operand(ins+4*at,n-at);if(!coord)return -1;
    at+=coord;
    if(at!=resource_at||at+2>n)return -1;
    uint32_t res=azdx_u32(ins+4*at);
    if((res&0xfffff00fu)!=0x00107006u)return -1; /* static resource swizzle */
    at+=2;
    if(kind!=45){
        if(at+2>n||(azdx_u32(ins+4*at)&0xfffff000u)!=0x00106000u)return -1;
        at+=2;
        if(kind==72||kind==74){uint32_t lod=azblur_operand(ins+4*at,n-at);if(!lod)return -1;at+=lod;}
    }
    if(at!=n)return -1;
    uint32_t mask=0;
    for(unsigned i=0;i<4;++i)
        if((dst&(0x10u<<i))&&((res>>(4+2*i))&3u)<2u)mask|=0x10u<<i;
    if(!mask)return -1;
    *s=(AzblurSample){reg,mask};return 1;
}
/* Rebuild and checksum the DXBC container. Accept every supported t3 read,
   up to eight, or none. No arbitrary byte scanning/replacement of 1920/1080. */
static inline size_t azblur_patch(const void *input,size_t size,void *output,size_t capacity,float scale,unsigned *samples){
    const unsigned char *p=(const unsigned char *)input;unsigned char *q=(unsigned char *)output;
    if(samples)*samples=0;
    if(!q||p==q||!(scale>=0&&scale<1))return 0;
    AzblurCode c;if(!azblur_code(p,size,&c))return 0;
    const unsigned char *code=p+c.off+8;unsigned count=0;
    for(uint32_t i=2;i<c.words;){
        uint32_t n=azdx_instruction_words(code+4*i,c.words-i);
        AzblurSample s;if(!n)return 0;
        int hit=azblur_ins(code+4*i,n,&s);if(hit<0)return 0;
        count+=(unsigned)hit;if(count>8)return 0;i+=n;
    }
    if(!count||capacity<size+40u*count)return 0;
    uint32_t extra=40u*count,scalar;memcpy(&scalar,&scale,4);
    memcpy(q,p,c.off+16);azdx_put(q+c.off+4,c.words*4+extra);azdx_put(q+c.off+12,c.words+10u*count);
    unsigned char *dst=q+c.off+16;
    for(uint32_t i=2;i<c.words;){
        const unsigned char *ins=code+4*i;
        uint32_t n=azdx_instruction_words(ins,c.words-i);
        AzblurSample s;int hit=azblur_ins(ins,n,&s);
        memcpy(dst,ins,4u*n);dst+=4u*n;
        if(hit==1){
            uint32_t mul[10]={0x0a000038u,0x00100002u|s.mask,s.reg,0x00100e46u,s.reg,0x00004002u,scalar,scalar,scalar,scalar};
            for(unsigned j=0;j<10;++j)azdx_put(dst+4*j,mul[j]);
            dst+=40;
        }
        i+=n;
    }
    size_t old_end=(size_t)c.off+8+4u*c.words;
    memcpy(q+old_end+extra,p+old_end,size-old_end);
    for(uint32_t i=0;i<azdx_u32(p+28);++i){
        uint32_t off=azdx_u32(p+32+4*i);
        if(off>c.off)azdx_put(q+32+4*i,off+extra);
    }
    azdx_put(q+24,(uint32_t)size+extra);azdx_retail(q+20,size+extra-20,q+4);
    if(samples)*samples=count;
    return size+extra;
}
/* A second, explicitly opt-in zero-blur experiment. The runtime must first
   qualify the exact FH2 PS/VS hashes and original PSO state. Observed native
   disassembly has one velocity read immediately after its IF_NZ, followed
   by an ELSE that copies the unblurred center color. Do not rewrite the
   camera/alpha/stencil guards or a generic conditional containing t3.
   Require one supported t3 sample in the entire shader, its owning IF_NZ,
   and a matching single-MOV ELSE. Patch only the condition, in place. */
static inline int azblur_if_nz_temp(const unsigned char *ins,uint32_t n){
    if(n!=3||azdx_u32(ins)!=0x0304001fu)return 0;
    /* Unextended scalar select from an immediate-index temp. */
    return (azdx_u32(ins+4)&0xffffffcfu)==0x0010000au;
}
static inline size_t azblur_skip_branch(const void *input,size_t size,void *output,size_t capacity){
    const unsigned char *p=(const unsigned char *)input;
    unsigned char *q=(unsigned char *)output;
    AzblurCode c;
    if(!q||p==q||capacity<size||!azblur_code(p,size,&c))return 0;
    const unsigned char *code=p+c.off+8;
    uint32_t depth=0,owner_depth=0,owner=0,otherwise=0,closed=0,prev=0,prev_n=0;
    unsigned reads=0,moves=0;
    for(uint32_t i=2;i<c.words;){
        const unsigned char *ins=code+4*i;
        uint32_t n=azdx_instruction_words(ins,c.words-i);
        if(!n)return 0;
        uint32_t kind=azdx_u32(ins)&0x7ffu;
        if(kind==31u)++depth; /* IF */
        AzblurSample sample;
        int hit=azblur_ins(ins,n,&sample);
        if(hit<0)return 0;
        if(hit){
            if(++reads!=1||!depth||!prev||!azblur_if_nz_temp(code+4*prev,prev_n))return 0;
            owner=prev;owner_depth=depth;
        }
        if(owner&&!closed){
            if(otherwise&&kind!=21u){
                /* The exact fallback arm is one MOV, not another block. */
                if(depth!=owner_depth||kind!=54u||n!=5||++moves!=1)return 0;
                uint32_t dst=azdx_u32(ins+4),src=azdx_u32(ins+12);
                /* A plain temp-to-temp vector MOV. No literal, output,
                   resource, extended operands, or relative indices. */
                if((dst&0xffffff0fu)!=0x00100002u||!(dst&0xf0u)||
                   (src&0xfffff00fu)!=0x00100006u)return 0;
            }else if(kind==18u&&depth==owner_depth){ /* ELSE */
                if(otherwise||n!=1)return 0;
                otherwise=i;
            }
        }
        if(kind==21u){ /* ENDIF */
            if(!depth||n!=1)return 0;
            if(owner&&!closed&&depth==owner_depth){
                if(!otherwise||moves!=1)return 0;
                closed=i;
            }
            --depth;
        }
        prev=i;prev_n=n;i+=n;
    }
    if(depth||reads!=1||!owner||!closed)return 0;
    memcpy(q,p,size);
    unsigned char *condition=q+c.off+8+4*owner;
    /* IF_NZ l(0) is the same length as the original temp operand.
       All resource declarations, ELSE, and subsequent passes are retained. */
    azdx_put(condition+4,0x00004001u);
    azdx_put(condition+8,0u);
    azdx_retail(q+20,size-20,q+4);
    return size;
}
#endif
