#ifndef AZIMUTH_FH2_BLUR_POLICY_H
#define AZIMUTH_FH2_BLUR_POLICY_H
#include <string.h>
/* Integer preset selection is deterministic, locale-independent, startup-only.
   AUTO uses the user's FG request, not the transient SDK armed state. */
enum { AZBLUR_NATIVE=1000, AZBLUR_AUTO=1001, AZBLUR_INVALID=1002 };
static inline unsigned azblur_parse(const char *s){
    if(!s||!strcmp(s,"")||!strcmp(s,"1")||!strcmp(s,"1.0")||!strcmp(s,"native"))return AZBLUR_NATIVE;
    if(!strcmp(s,"auto"))return AZBLUR_AUTO;
    if(!strcmp(s,"0")||!strcmp(s,"0.0")||!strcmp(s,"off"))return 0;
    if(!strcmp(s,"0.25"))return 250;
    if(!strcmp(s,"0.33"))return 330;
    if(!strcmp(s,"0.5")||!strcmp(s,"0.50"))return 500;
    if(!strcmp(s,"0.75"))return 750;
    return AZBLUR_INVALID;
}
static inline unsigned azblur_variant(unsigned mode){
    return mode==AZBLUR_AUTO?500:mode<=AZBLUR_NATIVE?mode:AZBLUR_NATIVE;
}
static inline unsigned azblur_effective(unsigned mode,int fg_request_known,int fg_requested){
    return mode==AZBLUR_AUTO?(fg_request_known&&fg_requested?500:AZBLUR_NATIVE):azblur_variant(mode);
}
/* DXGI numeric formats: R32G32_FLOAT, R16G16_FLOAT, R16G16_SNORM,
   R8G8_SNORM. Do not assume zero-centered encoding for UNORM/integer or
   unknown/multichannel views. Width/height are from the actual SRV. */
static inline int azblur_velocity_shape(unsigned fmt,unsigned long long w,unsigned h,unsigned rw,unsigned rh,int simple,int live){
    return simple&&live&&rw&&rh&&!(rw&1)&&!(rh&1)&&w==rw/2&&h==rh/2&&
        (fmt==16||fmt==34||fmt==37||fmt==51);
}
#endif
