#include <assert.h>
#include <stdio.h>
#include "../src/postfx_dxbc.h"
#include "../src/fh2_blur_dxbc.h"
#include "../src/fh2_blur_policy.h"
static void fixture(unsigned char *p,size_t size) {
    memset(p,0,size);memcpy(p,"DXBC",4);azdx_put(p+20,1);azdx_put(p+24,(uint32_t)size);
    azdx_put(p+28,2);azdx_put(p+32,40);azdx_put(p+36,76);
    memcpy(p+40,"SHEX",4);azdx_put(p+44,28);
    uint32_t tokens[]={0x50,7,0x0500001b,0x00100032,1,0x00101046,0};
    for(unsigned i=0;i<7;++i)azdx_put(p+48+4*i,tokens[i]);
    memcpy(p+76,"TEST",4);azdx_put(p+80,4);azdx_put(p+84,0x12345678);
    azdx_retail(p+20,size-20,p+4);
}
static void blur_fixture(unsigned char p[108],uint32_t resource){
    memset(p,0,108);memcpy(p,"DXBC",4);azdx_put(p+20,1);azdx_put(p+24,108);
    azdx_put(p+28,2);azdx_put(p+32,40);azdx_put(p+36,96);
    memcpy(p+40,"SHEX",4);azdx_put(p+44,48);
    uint32_t tokens[]={0x50,12,0x09000045,0x001000f2,7,0x00101046,0,0x00107e46,resource,0x00106000,0,0x0100003e};
    for(unsigned i=0;i<12;++i)azdx_put(p+48+4*i,tokens[i]);
    memcpy(p+96,"TEST",4);azdx_put(p+100,4);azdx_put(p+104,0x12345678);
    azdx_retail(p+20,88,p+4);
}
static void test_blur(void){
    unsigned char src[108],out[428],hash[16];unsigned samples=0;
    blur_fixture(src,3);
    size_t n=azblur_patch(src,sizeof(src),out,sizeof(out),0.5f,&samples);
    assert(n==148&&samples==1&&azdx_u32(out+36)==136);
    assert(azdx_u32(out+92)==0x0a000038&&azdx_u32(out+96)==0x00100032);
    assert(azdx_u32(out+100)==7&&azdx_u32(out+104)==0x00100e46);
    assert(azdx_u32(out+116)==0x3f000000&&azdx_u32(out+132)==0x0100003e);
    assert(!memcmp(out+136,"TEST",4)&&azdx_u32(out+144)==0x12345678);
    assert(!memcmp(src+56,out+56,36)); /* native sample is unchanged */
    azdx_retail(out+20,n-20,hash);assert(!memcmp(hash,out+4,16));
    assert(azblur_patch(src,sizeof(src),out,sizeof(out),0,&samples)==148&&azdx_u32(out+116)==0);
    assert(!azblur_patch(src,sizeof(src),out,147,.5f,&samples));
    assert(!azblur_patch(src,sizeof(src),out,sizeof(out),1,&samples));
    src[4]^=1;assert(!azblur_patch(src,sizeof(src),out,sizeof(out),.5f,&samples));
    blur_fixture(src,4);assert(!azblur_patch(src,sizeof(src),out,sizeof(out),.5f,&samples));
    blur_fixture(src,3);azdx_put(src+56,0x09000046);azdx_retail(src+20,88,src+4);
    assert(!azblur_patch(src,sizeof(src),out,sizeof(out),.5f,&samples)); /* comparison sample */
    blur_fixture(src,3);azdx_put(src+60,0x001020f2);azdx_retail(src+20,88,src+4);
    assert(!azblur_patch(src,sizeof(src),out,sizeof(out),.5f,&samples)); /* output, not temp */
    assert(azblur_parse("auto")==AZBLUR_AUTO&&azblur_parse("0")==0&&azblur_parse("0.33")==330);
    assert(azblur_parse("nan")==AZBLUR_INVALID&&azblur_parse("-1")==AZBLUR_INVALID);
    assert(azblur_effective(AZBLUR_AUTO,1,1)==500&&azblur_effective(AZBLUR_AUTO,1,0)==1000);
    assert(azblur_effective(AZBLUR_AUTO,0,1)==1000&&azblur_effective(0,0,0)==0);
    assert(azblur_velocity_shape(34,1296,540,2592,1080,1,1));
    assert(!azblur_velocity_shape(35,1296,540,2592,1080,1,1));
    assert(!azblur_velocity_shape(34,2592,1080,2592,1080,1,1));
    assert(!azblur_velocity_shape(34,1296,540,2592,1080,1,0));
    puts("PASS: isolated velocity sample attenuation, checksum, policy and rejection gates");
}
static size_t branch_fixture(unsigned char *p,int mode){
    /* Synthetic tokens, not game bytecode. A one-read IF_NZ with exactly
       one temp-to-temp MOV in the ELSE. Negative cases change one property. */
    uint32_t words[]={0x50,0,0x0304001f,0x0010000au,0,
        0x09000045,0x001000f2,7,0x00101046,0,0x00107e46,3,0x00106000,0,
        0x01000012,0x05000036,0x001000f2,7,0x00100e46,1,
        0x01000015,0x0100003e};
    if(mode==1)words[2]=0x0300001f; /* IF_Z rather than IF_NZ */
    if(mode==2)words[14]=0x0100003eu; /* no ELSE */
    if(mode==3)words[15]=0x05000000u; /* ADD rather than MOV */
    if(mode==4)words[18]=0x00101e46u; /* input rather than temp */
    if(mode==5)words[11]=4; /* unrelated texture */
    if(mode==6)words[20]=0x0100003eu; /* unclosed IF */
    if(mode==7)words[3]=0x0010100au; /* non-temp condition */
    unsigned count=(unsigned)(sizeof(words)/sizeof(words[0]));
    words[1]=count;
    size_t size=44u+count*4u;
    memset(p,0,size);memcpy(p,"DXBC",4);
    azdx_put(p+20,1);azdx_put(p+24,(uint32_t)size);azdx_put(p+28,1);
    azdx_put(p+32,36);memcpy(p+36,"SHEX",4);azdx_put(p+40,count*4u);
    for(unsigned i=0;i<count;++i)azdx_put(p+44+4*i,words[i]);
    azdx_retail(p+20,size-20,p+4);return size;
}
static void test_branch(void){
    unsigned char src[256],out[256],digest[16];
    size_t size=branch_fixture(src,0);
    assert(azblur_skip_branch(src,size,out,sizeof(out))==size);
    assert(azdx_u32(out+52)==0x0304001f);
    assert(azdx_u32(out+56)==0x00004001&&azdx_u32(out+60)==0);
    for(size_t i=0;i<size;++i)if(!(i>=4&&i<20)&&!(i>=56&&i<64))assert(out[i]==src[i]);
    azdx_retail(out+20,size-20,digest);assert(!memcmp(out+4,digest,16));
    assert(!azblur_skip_branch(src,size,out,size-1));
    assert(!azblur_skip_branch(src,size,src,sizeof(src)));
    src[4]^=1;assert(!azblur_skip_branch(src,size,out,sizeof(out)));
    for(int mode=1;mode<=7;++mode){
        size=branch_fixture(src,mode);
        assert(!azblur_skip_branch(src,size,out,sizeof(out)));
    }
    puts("PASS: exact-off branch polarity, shape, checksum, and fail-closed gates");
}
int main(void) {
    test_branch();
    test_blur();
    unsigned char src[88],dst[168],digest[16];fixture(src,sizeof(src));
    size_t n=azdx_patch_positions(src,sizeof(src),dst,sizeof(dst),2.0f/3.0f,2.0f/3.0f,1);
    assert(n==128&&azdx_u32(dst+24)==128&&azdx_u32(dst+36)==116);
    assert(azdx_u32(dst+44)==68&&azdx_u32(dst+52)==17);
    assert(azdx_u32(dst+56)==0x0a000038&&azdx_u32(dst+96)==0x0500001b);
    assert(azdx_u32(dst+108)==0x00100046&&azdx_u32(dst+112)==1);
    assert(!memcmp(dst+116,"TEST",4)&&azdx_u32(dst+124)==0x12345678);
    azdx_retail(dst+20,n-20,digest);assert(!memcmp(digest,dst+4,16));
    assert(!azdx_patch_positions(src,sizeof(src),dst,sizeof(dst),.5f,.5f,2));
    assert(!azdx_patch_positions(src,sizeof(src),dst,100,.5f,.5f,1));
    assert(!azdx_patch_positions(src,sizeof(src),dst,sizeof(dst),0,.5f,1));
    src[4]^=1;assert(!azdx_patch_positions(src,sizeof(src),dst,sizeof(dst),.5f,.5f,1));
    fixture(src,sizeof(src));azdx_put(src+56,0);azdx_retail(src+20,sizeof(src)-20,src+4);
    assert(!azdx_patch_positions(src,sizeof(src),dst,sizeof(dst),.5f,.5f,1));
    fixture(src,sizeof(src));azdx_put(src+36,44);azdx_retail(src+20,sizeof(src)-20,src+4);
    assert(!azdx_patch_positions(src,sizeof(src),dst,sizeof(dst),.5f,.5f,1));
    puts("PASS: DXBC position-remap token/container integrity and fail-closed gates");
    return 0;
}
