#ifndef AZIMUTH_ROOT_ARGUMENT_POLICY_H
#define AZIMUTH_ROOT_ARGUMENT_POLICY_H
#include "replay_binding_policy.h"
/* The total D3D12 root budget is 64 DWORDs. Store only actual setter values.
   Overflow poisons this snapshot until a new root/recording. */
typedef struct {uint32_t value;uint8_t root,word;} AzraWord;
typedef struct {AzraWord words[64];unsigned used;int invalid;} AzraValues;
static inline int azra_put(AzraValues *v,unsigned root,unsigned first,unsigned count,const void *data){
    if(v->invalid||root>=AZRB_TABLES||!azrb_words(first,count)||!data){v->invalid=1;return 0;}
    for(unsigned i=0;i<count;++i){
        unsigned j=0;
        for(;j<v->used;++j)if(v->words[j].root==root&&v->words[j].word==first+i)break;
        if(j==v->used){
            if(v->used==64){v->invalid=1;return 0;}
            ++v->used;
        }
        memcpy(&v->words[j].value,(const unsigned char *)data+4*i,4);
        v->words[j].root=(uint8_t)root;v->words[j].word=(uint8_t)(first+i);
    }
    return 1;
}
static inline uint64_t azra_mask(const AzraValues *v,unsigned root){
    uint64_t mask=0;
    if(!v->invalid)for(unsigned i=0;i<v->used;++i)if(v->words[i].root==root)mask|=azrb_bit(v->words[i].word);
    return mask;
}
/* Full object-owned root schema, not shader requirements alone.
   Do not replay an unsupported direct SRV/UAV or an undefined argument. */
static inline int azra_schema_ok(const AzrbSchemaRow *rows,unsigned n,unsigned parameters,unsigned flags,
                                unsigned overflow,uint64_t cbvs,const uint64_t *words,const AzraValues *v){
    if(!rows||n>128||parameters>64||overflow||(flags&0xc00u)||v->invalid)return 0;
    uint64_t declared=0,constants=0,direct=0;
    for(unsigned i=0;i<n;++i){
        const AzrbSchemaRow *x=&rows[i];
        if(x->kind==AZRB_STATIC)continue;
        if(x->root>=parameters)return 0;
        uint64_t bit=azrb_bit(x->root);
        if(x->kind==AZRB_TABLE){
            if((direct|constants)&bit)return 0;

        }else if(x->kind==AZRB_DIRECT){
            if(x->type!=AZRB_CBV||(declared&bit)||!(cbvs&bit))return 0;
            direct|=bit;
        }else if(x->kind==AZRB_CONSTANT){
            uint64_t required=azrb_words(0,x->count);
            if(x->type!=AZRB_CBV||(declared&bit)||!required||words[x->root]!=required||
               azra_mask(v,x->root)!=required)return 0;
            constants|=bit;
        }else return 0;
        declared|=bit;
    }
    if(declared!=azrb_words(0,parameters)||cbvs!=direct||!(direct|constants))return 0;
    for(unsigned i=0;i<64;++i)if(!(constants&azrb_bit(i))&&(words[i]||azra_mask(v,i)))return 0;
    return 1;
}
#endif
