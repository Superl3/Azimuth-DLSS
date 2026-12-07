#ifndef AZIMUTH_FH2_AUX_FINAL_POLICY_H
#define AZIMUTH_FH2_AUX_FINAL_POLICY_H
#include <stdint.h>
/* Caller proves a live simple RGB10 RTV. Only the fixed wide profile. */
static inline int azfh2_small_final(uint64_t w,unsigned h,unsigned rw,unsigned rh,unsigned ow,unsigned oh){
    return rw==2592&&rh==1080&&ow==3840&&oh==1600&&w&&h&&w<=ow&&h<=oh&&
        (w!=rw||h!=rh)&&(w!=ow||h!=oh)&&w*(uint64_t)h<=(uint64_t)ow*oh/4;
}
#endif
