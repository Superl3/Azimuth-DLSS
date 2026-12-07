/* Windows SDK compiler fixture: verifies real DXBC checksum and disassembly.
   No GPU, proprietary game shader or driver-dependent PSO is required. */
#define COBJMACROS
#include <windows.h>
#include <d3dcompiler.h>
#include <assert.h>
#include <stdio.h>
#include "../src/postfx_dxbc.h"
#include "../src/postfx_downsample_shader.h"
#include "../src/fh2_blur_dxbc.h"
#include "../src/visible_merge_shader.h"
#include "../src/native_ui_shader.h"
#include "../src/games/fh2.c"
int main(void) {
    typedef HRESULT(WINAPI *CompileFn)(LPCVOID,SIZE_T,LPCSTR,const D3D_SHADER_MACRO *,ID3DInclude *,LPCSTR,LPCSTR,UINT,UINT,ID3DBlob **,ID3DBlob **);
    typedef HRESULT(WINAPI *DisasmFn)(LPCVOID,SIZE_T,UINT,LPCSTR,ID3DBlob **);
    HMODULE mod=LoadLibraryExW(L"d3dcompiler_47.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    assert(mod);
    CompileFn compile=(CompileFn)(void *)GetProcAddress(mod,"D3DCompile");
    DisasmFn disasm=(DisasmFn)(void *)GetProcAddress(mod,"D3DDisassemble");
    assert(compile&&disasm);
    ID3DBlob *ui=NULL,*uierr=NULL;
    HRESULT uihr=compile(aznur_combine_hlsl,strlen(aznur_combine_hlsl),"native_ui_combine",NULL,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&ui,&uierr);
    if(FAILED(uihr)&&uierr)fprintf(stderr,"%s\n",(const char *)ID3D10Blob_GetBufferPointer(uierr));
    assert(SUCCEEDED(uihr)&&ui);if(uierr)ID3D10Blob_Release(uierr);ID3D10Blob_Release(ui);
    puts("PASS: native output-resolution UI combine D3DCompile");
    for(unsigned fast=0;fast<2;++fast)for(unsigned mode=0;mode<4;++mode){
        unsigned direct=mode!=0;
        char shader[sizeof(azvis_merge_hlsl)+384];
        int len=snprintf(shader,sizeof(shader),"#define AZVIS_DIRECT_INPUT %u\n#define AZVIS_HUD_PRECOMPUTE %u\n#define AZVIS_HUD_PRECOMPUTE_READ %u\n#define AZVIS_HUD_FAST_PATH %u\n#define AZVIS_HUD_DELTA 1\n#define AZVIS_SCENE 0\n#define AZVIS_RW 2592\n#define AZVIS_RH 1080\n#define AZVIS_OW 3840\n#define AZVIS_OH 1600\n%s",direct,mode==2,mode==3,fast,azvis_merge_hlsl);
        assert(len>0&&(size_t)len<sizeof(shader));
        ID3DBlob *m=NULL,*e=NULL,*a=NULL;
        HRESULT h=compile(shader,(size_t)len,"hdr_merge_fixture",NULL,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&m,&e);
        if(FAILED(h)&&e)fprintf(stderr,"%s\n",(const char *)ID3D10Blob_GetBufferPointer(e));
        assert(SUCCEEDED(h)&&m);if(e)ID3D10Blob_Release(e);
        assert(SUCCEEDED(disasm(ID3D10Blob_GetBufferPointer(m),ID3D10Blob_GetBufferSize(m),0,NULL,&a))&&a);
        const char *asm_text=(const char *)ID3D10Blob_GetBufferPointer(a);
        if(direct)assert(strstr(asm_text,"dcl_resource_texture2d")&&strstr(asm_text,"t1")&&strstr(asm_text,"t2"));
        else assert(strstr(asm_text,"dcl_resource_texture2darray"));
        ID3D10Blob_Release(a);ID3D10Blob_Release(m);
    }
    puts("PASS: array/direct HDR delta and low-resolution HUD compiler fixtures");
    for(unsigned area=0;area<2;++area){
        char shader[sizeof(azrp_down_shader)+160];
        int len=snprintf(shader,sizeof(shader),"#define AZ_RW 2592.0\n#define AZ_RH 1080.0\n#define AZRP_AREA_DOWNSAMPLE %u\n%s",area,azrp_down_shader);
        assert(len>0&&(size_t)len<sizeof(shader));
        ID3DBlob *m=NULL,*e=NULL;
        HRESULT h=compile(shader,(size_t)len,"native_postfx_downsample",NULL,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&m,&e);
        if(FAILED(h)&&e)fprintf(stderr,"%s\n",(const char *)ID3D10Blob_GetBufferPointer(e));
        assert(SUCCEEDED(h)&&m);if(e)ID3D10Blob_Release(e);ID3D10Blob_Release(m);
    }
    puts("PASS: native PostFX bilinear/area downsample shader compiler fixtures");
    const char *source="Texture2D<float4> t:register(t0); float4 main(float4 p:SV_Position):SV_Target { return t.Load(int3(int2(p.xy),0)); }";
    ID3DBlob *code=NULL,*err=NULL,*asm0=NULL,*asm1=NULL;
    HRESULT hr=compile(source,strlen(source),"fixture",NULL,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err);
    assert(SUCCEEDED(hr)&&code);
    if(err)ID3D10Blob_Release(err);
    const unsigned char *bytes=(const unsigned char *)ID3D10Blob_GetBufferPointer(code);
    size_t size=ID3D10Blob_GetBufferSize(code);unsigned char hash[16];assert(size>20);
    azdx_retail(bytes+20,size-20,hash);assert(!memcmp(bytes+4,hash,16));
    assert(SUCCEEDED(disasm(bytes,size,0,NULL,&asm0))&&asm0);
    void *out=HeapAlloc(GetProcessHeap(),0,size+40);assert(out);
    size_t n=azdx_patch_positions(bytes,size,out,size+40,2.0f/3.0f,2.0f/3.0f,1);
    if(!n)fprintf(stderr,"Unexpected compiler fixture tokens:\n%s\n",(const char *)ID3D10Blob_GetBufferPointer(asm0));
    assert(n==size+40);
    assert(SUCCEEDED(disasm(out,n,0,NULL,&asm1))&&asm1);
    const char *text=(const char *)ID3D10Blob_GetBufferPointer(asm1);
    assert(strstr(text,"mul ")&&strstr(text,"ftoi ")&&strstr(text,"0.666667"));
    ID3D10Blob_Release(asm1);asm1=NULL;
    n=azdx_patch_positions(bytes,size,out,size+40,0.675f,0.675f,1);
    assert(n==size+40&&SUCCEEDED(disasm(out,n,0,NULL,&asm1))&&asm1);
    assert(strstr((const char *)ID3D10Blob_GetBufferPointer(asm1),"0.675000"));
    ID3D10Blob_Release(asm1);ID3D10Blob_Release(asm0);ID3D10Blob_Release(code);
    HeapFree(GetProcessHeap(),0,out);
    /* Compile a genuine texture t3 -> temporary -> color sample, rather
       than shipping proprietary shader bytecode. D3DDisassemble must accept
       both variants. Runtime exact FH2 PSO remains a separate gate. */
    const char *blur_source="Texture2D<float2> v:register(t3); Texture2D<float4> c:register(t0); SamplerState s:register(s0); float4 main(float2 uv:TEXCOORD0):SV_Target { float2 motion=v.SampleLevel(s,uv,0); return c.SampleLevel(s,uv+motion,0); }";
    code=NULL;err=NULL;asm0=NULL;asm1=NULL;
    hr=compile(blur_source,strlen(blur_source),"blur_fixture",NULL,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err);
    assert(SUCCEEDED(hr)&&code);if(err)ID3D10Blob_Release(err);
    bytes=(const unsigned char *)ID3D10Blob_GetBufferPointer(code);size=ID3D10Blob_GetBufferSize(code);
    assert(SUCCEEDED(disasm(bytes,size,0,NULL,&asm0))&&asm0);
    out=HeapAlloc(GetProcessHeap(),0,size+320);assert(out);unsigned reads=0;
    n=azblur_patch(bytes,size,out,size+320,.5f,&reads);
    if(!n)fprintf(stderr,"Unsupported compiler velocity fixture:\n%s\n",(const char *)ID3D10Blob_GetBufferPointer(asm0));
    assert(n==size+40&&reads==1);
    assert(SUCCEEDED(disasm(out,n,0,NULL,&asm1))&&asm1);
    assert(strstr((const char *)ID3D10Blob_GetBufferPointer(asm1),"0.500000"));
    ID3D10Blob_Release(asm1);asm1=NULL;
    n=azblur_patch(bytes,size,out,size+320,0,&reads);
    assert(n==size+40&&reads==1&&SUCCEEDED(disasm(out,n,0,NULL,&asm1))&&asm1);
    ID3D10Blob_Release(asm1);ID3D10Blob_Release(asm0);ID3D10Blob_Release(code);HeapFree(GetProcessHeap(),0,out);
    puts("PASS: compiler-generated t3 sample attenuation and disassembly");
    /* Generated rather than proprietary: retain a real dynamic IF and the
       pre-existing unblurred color in its single-MOV ELSE arm. */
    const char *branch_source=
        "Texture2D<float2> v:register(t3); Texture2D<float4> c:register(t0); SamplerState s:register(s0);"
        "float4 main(float2 uv:TEXCOORD0):SV_Target {"
        " float4 base=c.SampleLevel(s,uv,0), result;"
        " [branch] if(asuint(base.a+uv.x)!=0){ float2 motion=v.SampleLevel(s,uv,0);"
        " result=c.SampleLevel(s,uv+motion,0); }else{ result=base; }"
        " return result+base*0.1; }";
    code=NULL;err=NULL;asm0=NULL;asm1=NULL;
    hr=compile(branch_source,strlen(branch_source),"blur_branch_fixture",NULL,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err);
    assert(SUCCEEDED(hr)&&code);if(err)ID3D10Blob_Release(err);
    bytes=(const unsigned char *)ID3D10Blob_GetBufferPointer(code);size=ID3D10Blob_GetBufferSize(code);
    assert(SUCCEEDED(disasm(bytes,size,0,NULL,&asm0))&&asm0);
    out=HeapAlloc(GetProcessHeap(),0,size);assert(out);
    n=azblur_skip_branch(bytes,size,out,size);
    if(!n)fprintf(stderr,"Unsupported branch fixture:\n%s\n",(const char *)ID3D10Blob_GetBufferPointer(asm0));
    assert(n==size);
    assert(SUCCEEDED(disasm(out,n,0,NULL,&asm1))&&asm1);
    assert(strstr((const char *)ID3D10Blob_GetBufferPointer(asm1),"if_nz l(0)"));
    azdx_retail((const unsigned char *)out+20,n-20,hash);
    assert(!memcmp((const unsigned char *)out+4,hash,16));
    ID3D10Blob_Release(asm1);ID3D10Blob_Release(asm0);ID3D10Blob_Release(code);HeapFree(GetProcessHeap(),0,out);
    puts("PASS: compiler-generated exact-off branch patch and disassembly");
    code=NULL;err=NULL;
    hr=compile(azvis_merge_hlsl,strlen(azvis_merge_hlsl),"visible_merge",NULL,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err);
    if(FAILED(hr)&&err)fprintf(stderr,"Visible shader: %s\n",(const char *)ID3D10Blob_GetBufferPointer(err));
    assert(SUCCEEDED(hr)&&code);
    if(err)ID3D10Blob_Release(err);
    ID3D10Blob_Release(code);
    char marked[sizeof(azvis_merge_hlsl)+64];
    int marked_len=snprintf(marked,sizeof(marked),"#define AZVIS_MARKER 1\n%s",azvis_merge_hlsl);
    assert(marked_len>0&&(size_t)marked_len<sizeof(marked));
    code=NULL;err=NULL;
    hr=compile(marked,(size_t)marked_len,"visible_marker",NULL,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err);
    if(FAILED(hr)&&err)fprintf(stderr,"Visible marker shader: %s\n",(const char *)ID3D10Blob_GetBufferPointer(err));
    assert(SUCCEEDED(hr)&&code);
    if(err)ID3D10Blob_Release(err);
    ID3D10Blob_Release(code);
    /* Compile every live HUD policy including the HDR clean scene pass.
       The same Windows compiler is used at runtime. PSO/root compatibility
       and rendered output still require the game test. */
    for(unsigned delta=0;delta<2;++delta)for(unsigned scene=0;scene<2;++scene){
        const D3D_SHADER_MACRO macros[]={
            {"AZVIS_HUD_DELTA",delta?"1":"0"},{"AZVIS_SCENE",scene?"1":"0"},
            {"AZVIS_RW","2592"},{"AZVIS_RH","1080"},{"AZVIS_OW","3840"},{"AZVIS_OH","1600"},{NULL,NULL}};
        code=NULL;err=NULL;
        hr=compile(azvis_merge_hlsl,strlen(azvis_merge_hlsl),"visible_policy",macros,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err);
        if(FAILED(hr)&&err)fprintf(stderr,"HUD delta=%u scene=%u: %s\n",delta,scene,(const char *)ID3D10Blob_GetBufferPointer(err));
        assert(SUCCEEDED(hr)&&code);
        if(err)ID3D10Blob_Release(err);
        ID3D10Blob_Release(code);
    }
    const char *guide_modes[]={NULL,"AZIMUTH_GUIDE_STENCIL","AZIMUTH_GUIDE_CONSTANTS"};
    for(unsigned i=0;i<3;++i){
        const D3D_SHADER_MACRO macros[]={{guide_modes[i],"1"},{NULL,NULL}};
        code=NULL;err=NULL;
        hr=compile(FH2_MV_PS_HLSL,strlen(FH2_MV_PS_HLSL),"fh2_guide",i?macros:NULL,NULL,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err);
        if(FAILED(hr)&&err)fprintf(stderr,"FH2 guide=%u: %s\n",i,(const char *)ID3D10Blob_GetBufferPointer(err));
        assert(SUCCEEDED(hr)&&code);
        if(err)ID3D10Blob_Release(err);
        ID3D10Blob_Release(code);
    }
    FreeLibrary(mod);
    puts("PASS: HUD native/delta/scene and FH2 velocity/stencil/constants shader variants");
    puts("PASS: real D3DCompile retail checksum and position-remapped DXBC disassembly");
    return 0;
}
