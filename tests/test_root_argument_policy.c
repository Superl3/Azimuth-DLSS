#include <assert.h>
#include <stdio.h>
#include "../src/root_argument_policy.h"
int main(void){
    AzraValues v={0};uint64_t words[64]={0};
    AzrbSchemaRow rows[]={{0,AZRB_PS,AZRB_SRV,0,0,8,0,AZRB_TABLE},
        {1,AZRB_VS,AZRB_CBV,0,0,1,0,AZRB_DIRECT},
        {2,AZRB_VS,AZRB_CBV,13,0,2,0,AZRB_CONSTANT}};
    uint32_t x[2]={0x12345678u,0xabcdef01u};
    assert(azra_put(&v,2,0,1,x));words[2]=1;
    assert(!azra_schema_ok(rows,3,3,0,0,2,words,&v));
    assert(azra_put(&v,2,1,1,x+1));words[2]=3;
    assert(azra_schema_ok(rows,3,3,0,0,2,words,&v));
    assert(azra_put(&v,2,0,1,x+1)&&v.used==2&&v.words[0].value==x[1]);
    assert(!azra_schema_ok(rows,3,3,0,0,0,words,&v));
    assert(!azra_schema_ok(rows,3,3,0x400,0,2,words,&v));
    assert(!azra_schema_ok(rows,3,3,0,1,2,words,&v));
    rows[1].type=AZRB_UAV;assert(!azra_schema_ok(rows,3,3,0,0,2,words,&v));
    rows[1].type=AZRB_CBV;
    memset(&v,0,sizeof(v));assert(!azra_schema_ok(rows,3,3,0,0,2,words,&v));
    uint32_t full[64]={0};assert(azra_put(&v,0,0,64,full));
    assert(!azra_put(&v,1,0,1,x)&&v.invalid);
    puts("PASS: actual root values, overwrite, completeness, unsupported direct argument and overflow");
    return 0;
}
