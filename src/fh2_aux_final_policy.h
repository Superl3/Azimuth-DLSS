#ifndef AZIMUTH_FH2_AUX_FINAL_POLICY_H
#define AZIMUTH_FH2_AUX_FINAL_POLICY_H
#include <stdint.h>
/* Caller proves a live simple RGB10 RTV for any valid bounded upscaling profile. */
static inline int azfh2_small_final(uint64_t w,unsigned h,unsigned rw,unsigned rh,unsigned ow,unsigned oh){
    return rw&&rh&&ow&&oh&&rw<ow&&rh<oh&&ow<=7680u&&oh<=4320u&&
        w&&h&&w<=ow&&h<=oh&&(w!=rw||h!=rh)&&(w!=ow||h!=oh)&&
        w*(uint64_t)h<=(uint64_t)ow*oh/4;
}
#endif
