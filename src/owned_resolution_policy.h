#ifndef AZIMUTH_OWNED_RESOLUTION_POLICY_H
#define AZIMUTH_OWNED_RESOLUTION_POLICY_H
#include <stdint.h>
#include <string.h>
#include "sr_experiment.h"
/* Fixed per process; geometry is not proof of runtime support or routing. */
typedef struct {AzSRSize render,output;int automatic,allow_720;} AzOwnedResolution;
static inline int azres_size(AzSRSize s){return s.w>=320&&s.h>=200&&s.w<=3840&&s.h<=2160;}
static inline int azres_pair(AzSRSize r,AzSRSize o){
    return azres_size(r)&&azres_size(o)&&azsr_less(r,o)&&azsr_same_aspect(r,o)&&r.w*3u>=o.w&&r.h*3u>=o.h;
}
static inline int azres_legacy(AzSRSize r,AzSRSize o){return r.w==2592&&r.h==1080&&o.w==3840&&o.h==1600;}
static inline int azres_exact_720(AzSRSize r,AzSRSize o){return r.w==1728&&r.h==720&&o.w==3840&&o.h==1600;}
static inline int azres_sr_only(AzOwnedResolution p){return p.automatic||!azres_legacy(p.render,p.output);}
static inline int azres_720_override(AzSRSize r,AzSRSize o,int quality,int enabled){
    return enabled&&quality==AZSR_PERFORMANCE&&azres_exact_720(r,o);
}
static inline int azres_request_valid(AzOwnedResolution p){
    if(!azres_size(p.output)||p.allow_720<0||p.allow_720>1)return 0;
    if(p.automatic){if(p.render.w||p.render.h)return 0;}
    else if(!azres_pair(p.render,p.output))return 0;
    return !p.allow_720||((p.output.w==3840&&p.output.h==1600)&&(p.automatic||azres_exact_720(p.render,p.output)));
}
static inline int azres_from_ini(unsigned width,unsigned height,AzSRSize output,unsigned allow_720,AzOwnedResolution *p){
    AzOwnedResolution v={{0,0},{0,0},0,0};
    if(!p||!azres_size(output)||allow_720>1||height>2160||width>3840)return 0;
    v.output=output;v.allow_720=(int)allow_720;v.automatic=!height;
    if(height){v.render.w=width?width:(unsigned)(((uint64_t)output.w*height+output.h/2)/output.h);v.render.h=height;}
    else if(width)return 0;
    if(!azres_request_valid(v))return 0;
    *p=v;return 1;
}
static inline int azres_parse_size(const char *s,AzSRSize *o){
    unsigned v[2]={0,0};if(!s||!o)return 0;
    for(unsigned k=0;k<2;++k){
        if(*s<'1'||*s>'9')return 0;
        while(*s>='0'&&*s<='9'){if(v[k]>384u)return 0;v[k]=v[k]*10u+(unsigned)(*s++-'0');}
        if(k==0&&*s++!='x')return 0;
    }
    AzSRSize size={v[0],v[1]};
    if(*s||!azres_size(size))return 0;
    *o=size;return 1;
}
static inline int azres_from_strings(const char *render,const char *output,int allow_720,AzOwnedResolution *p){
    AzOwnedResolution v={{0,0},{0,0},0,0};
    if(!p||!render||!azres_parse_size(output,&v.output))return 0;
    v.automatic=!strcmp(render,"auto");v.allow_720=allow_720;
    if(!v.automatic&&!azres_parse_size(render,&v.render))return 0;
    if(!azres_request_valid(v))return 0;
    *p=v;return 1;
}
static inline int azres_chain_input(AzOwnedResolution p,AzSRSize request){
    return azres_request_valid(p)&&azres_pair(request,p.output)&&(p.automatic||azsr_equal(p.render,request));
}
static inline int azres_frame_matches(AzOwnedResolution p,AzSRSize request,AzSRSize actual){
    return azres_chain_input(p,request)&&azsr_equal(request,actual);
}
static inline int azres_fg_allowed(AzOwnedResolution p){return azres_request_valid(p)&&!azres_sr_only(p);}
#endif
