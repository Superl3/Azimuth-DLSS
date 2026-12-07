/* Synthetic GPU rasterization test. No FH2 resources or runtime are needed.
   Uses WARP D3D11 to exercise the same UNORM blend and production combine HLSL.
   It does not certify FH2 D3D12 descriptor/lifetime or actual HUD admission. */
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "../src/native_ui_shader.h"
#include "../src/native_ui_policy.h"
typedef HRESULT(WINAPI *CompileFn)(LPCVOID,SIZE_T,LPCSTR,const D3D_SHADER_MACRO *,ID3DInclude *,LPCSTR,LPCSTR,UINT,UINT,ID3DBlob **,ID3DBlob **);
static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static CompileFn compiler;
typedef struct {ID3D11Texture2D *tex;ID3D11RenderTargetView *rt;ID3D11ShaderResourceView *srv;UINT n;} Target;
static ID3DBlob *compile_code(const char *code,const char *type){
    ID3DBlob *out=NULL,*err=NULL;
    HRESULT hr=compiler(code,strlen(code),"synthetic_ui",NULL,NULL,"main",type,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&out,&err);
    if(FAILED(hr)&&err)fprintf(stderr,"%s\n",(const char *)ID3D10Blob_GetBufferPointer(err));
    if(err)ID3D10Blob_Release(err);
    assert(SUCCEEDED(hr)&&out);return out;
}
static ID3D11VertexShader *vertex(const char *code){
    ID3DBlob *b=compile_code(code,"vs_5_0");ID3D11VertexShader *v=NULL;
    assert(SUCCEEDED(ID3D11Device_CreateVertexShader(dev,ID3D10Blob_GetBufferPointer(b),ID3D10Blob_GetBufferSize(b),NULL,&v)));
    ID3D10Blob_Release(b);return v;
}
static ID3D11PixelShader *pixel(const char *code){
    ID3DBlob *b=compile_code(code,"ps_5_0");ID3D11PixelShader *v=NULL;
    assert(SUCCEEDED(ID3D11Device_CreatePixelShader(dev,ID3D10Blob_GetBufferPointer(b),ID3D10Blob_GetBufferSize(b),NULL,&v)));
    ID3D10Blob_Release(b);return v;
}
static Target target(UINT n){
    Target t={0};t.n=n;
    D3D11_TEXTURE2D_DESC d={0};d.Width=d.Height=n;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R16G16B16A16_UNORM;
    d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&t.tex)));
    assert(SUCCEEDED(ID3D11Device_CreateRenderTargetView(dev,(ID3D11Resource *)t.tex,NULL,&t.rt)));
    assert(SUCCEEDED(ID3D11Device_CreateShaderResourceView(dev,(ID3D11Resource *)t.tex,NULL,&t.srv)));return t;
}
static void drop(Target t){ID3D11ShaderResourceView_Release(t.srv);ID3D11RenderTargetView_Release(t.rt);ID3D11Texture2D_Release(t.tex);}
static void bind_target(Target t){
    D3D11_VIEWPORT vp={0,0,(float)t.n,(float)t.n,0,1};
    ID3D11DeviceContext_RSSetViewports(ctx,1,&vp);ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&t.rt,NULL);
}
static void draw(ID3D11VertexShader *v,ID3D11PixelShader *p){
    ID3D11DeviceContext_VSSetShader(ctx,v,NULL,0);ID3D11DeviceContext_PSSetShader(ctx,p,NULL,0);
    ID3D11DeviceContext_Draw(ctx,3,0);
}
static void readback(Target t,uint16_t *pixels){
    D3D11_TEXTURE2D_DESC d;ID3D11Texture2D_GetDesc(t.tex,&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *st=NULL;assert(SUCCEEDED(ID3D11Device_CreateTexture2D(dev,&d,NULL,&st)));
    ID3D11DeviceContext_OMSetRenderTargets(ctx,0,NULL,NULL);ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource *)st,(ID3D11Resource *)t.tex);
    D3D11_MAPPED_SUBRESOURCE m;assert(SUCCEEDED(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)st,0,D3D11_MAP_READ,0,&m)));
    for(UINT y=0;y<t.n;++y)memcpy(pixels+y*t.n*4,(const char *)m.pData+y*m.RowPitch,t.n*8);
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)st,0);ID3D11Texture2D_Release(st);
}
int main(void){
    HMODULE mod=LoadLibraryExW(L"d3dcompiler_47.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);assert(mod);
    compiler=(CompileFn)(void *)GetProcAddress(mod,"D3DCompile");assert(compiler);
    D3D_FEATURE_LEVEL level;
    assert(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,D3D11_SDK_VERSION,&dev,&level,&ctx)));
    assert(level>=D3D_FEATURE_LEVEL_11_0);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_RASTERIZER_DESC rd={0};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;rd.ScissorEnable=TRUE;
    ID3D11RasterizerState *rs=NULL;assert(SUCCEEDED(ID3D11Device_CreateRasterizerState(dev,&rd,&rs)));
    ID3D11DeviceContext_RSSetState(ctx,rs);
    D3D11_BLEND_DESC bd={0};D3D11_RENDER_TARGET_BLEND_DESC *b=&bd.RenderTarget[0];
    b->BlendEnable=TRUE;b->SrcBlend=b->SrcBlendAlpha=D3D11_BLEND_ONE;
    b->DestBlend=b->DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;b->BlendOp=b->BlendOpAlpha=D3D11_BLEND_OP_ADD;b->RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11BlendState *blend=NULL;assert(SUCCEEDED(ID3D11Device_CreateBlendState(dev,&bd,&blend)));
    ID3D11VertexShader *v1=vertex("float4 main(uint i:SV_VertexID):SV_Position{float2 p[3]={float2(-.83,.74),float2(.67,.51),float2(-.25,-.88)};return float4(p[i],.4,1);}");
    ID3D11VertexShader *v2=vertex("float4 main(uint i:SV_VertexID):SV_Position{float2 p[3]={float2(-.65,-.46),float2(.93,-.72),float2(.36,.89)};return float4(p[i],.6,1);}");
    ID3D11VertexShader *full=vertex("float4 main(uint i:SV_VertexID):SV_Position{float2 p[3]={float2(-1,1),float2(3,1),float2(-1,-3)};return float4(p[i],0,1);}");
    ID3D11PixelShader *p1=pixel("float4 main():SV_Target{return float4(.2,.1,.25,.5);}");
    ID3D11PixelShader *p2=pixel("float4 main():SV_Target{return float4(.1,.3,.2,.4);}");
    ID3D11PixelShader *combine=pixel(aznur_combine_hlsl);
    enum {N=48,L=16};
    Target base=target(N),black=target(N),white=target(N),direct=target(N),low=target(L),out=target(N);
    const FLOAT bg[]={.47f,.22f,.82f,1},zero[]={0,0,0,0},one[]={1,1,1,0};
    ID3D11DeviceContext_ClearRenderTargetView(ctx,base.rt,bg);
    Target draws[]={black,white,direct,low};const FLOAT *colors[]={zero,one,bg,bg};
    /* Reference native draw uses a DSV and ALWAYS writes depth. Private
       duplicates have no DSV. Clear depth to zero so LESS_EQUAL would fail
       for the same positive z values. Read the real native depth back. */
    D3D11_TEXTURE2D_DESC depth_desc={0};
    depth_desc.Width=depth_desc.Height=N;depth_desc.MipLevels=depth_desc.ArraySize=1;
    depth_desc.Format=DXGI_FORMAT_D32_FLOAT;depth_desc.SampleDesc.Count=1;
    depth_desc.Usage=D3D11_USAGE_DEFAULT;depth_desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D *depth=NULL;ID3D11DepthStencilView *dsv=NULL;
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(dev,&depth_desc,NULL,&depth)));
    assert(SUCCEEDED(ID3D11Device_CreateDepthStencilView(dev,(ID3D11Resource *)depth,NULL,&dsv)));
    D3D11_DEPTH_STENCIL_DESC depth_state={0};
    depth_state.DepthEnable=TRUE;depth_state.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
    depth_state.DepthFunc=D3D11_COMPARISON_ALWAYS;
    ID3D11DepthStencilState *always=NULL,*disabled=NULL;
    assert(SUCCEEDED(ID3D11Device_CreateDepthStencilState(dev,&depth_state,&always)));
    depth_state.DepthEnable=FALSE;depth_state.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    assert(SUCCEEDED(ID3D11Device_CreateDepthStencilState(dev,&depth_state,&disabled)));
    ID3D11DeviceContext_OMSetBlendState(ctx,blend,NULL,1u);
    for(unsigned i=0;i<4;++i){
        bind_target(draws[i]);
        AznurScissor clip;
        assert(aznur_scale_scissor((AznurScissor){2,3,13,14},L,L,draws[i].n,draws[i].n,&clip));
        D3D11_RECT sc={clip.left,clip.top,clip.right,clip.bottom};
        ID3D11DeviceContext_RSSetScissorRects(ctx,1,&sc);
        ID3D11DeviceContext_OMSetDepthStencilState(ctx,i==2?always:disabled,0);
        if(i==2){
            ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&draws[i].rt,dsv);
            ID3D11DeviceContext_ClearDepthStencilView(ctx,dsv,D3D11_CLEAR_DEPTH,0,0);
        }
        ID3D11DeviceContext_ClearRenderTargetView(ctx,draws[i].rt,colors[i]);draw(v1,p1);draw(v2,p2);
    }
    ID3D11DeviceContext_OMSetRenderTargets(ctx,0,NULL,NULL);
    depth_desc.Usage=D3D11_USAGE_STAGING;depth_desc.BindFlags=0;depth_desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *depth_read=NULL;
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(dev,&depth_desc,NULL,&depth_read)));
    ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource *)depth_read,(ID3D11Resource *)depth);
    D3D11_MAPPED_SUBRESOURCE dm;
    assert(SUCCEEDED(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)depth_read,0,D3D11_MAP_READ,0,&dm)));
    unsigned written=0,untouched=0;
    for(unsigned y=0;y<N;++y)for(unsigned x=0;x<N;++x){
        float z;memcpy(&z,(const char *)dm.pData+y*dm.RowPitch+x*sizeof(z),sizeof(z));
        written+=z>.3f&&z<.7f;untouched+=z==0;
        if(x<6||x>=39||y<9||y>=42)assert(z==0);
    }
    assert(written>30&&untouched>30);
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)depth_read,0);
    ID3D11Texture2D_Release(depth_read);ID3D11DepthStencilView_Release(dsv);ID3D11Texture2D_Release(depth);
    ID3D11DepthStencilState_Release(always);ID3D11DepthStencilState_Release(disabled);
    printf("WARP: native ALWAYS depth writes=%u untouched=%u; private color replays use no DSV\n",written,untouched);
    bind_target(out);D3D11_RECT full_clip={0,0,N,N};ID3D11DeviceContext_RSSetScissorRects(ctx,1,&full_clip);ID3D11DeviceContext_OMSetBlendState(ctx,NULL,NULL,UINT_MAX);
    ID3D11ShaderResourceView *views[]={base.srv,black.srv,white.srv};
    ID3D11DeviceContext_PSSetShaderResources(ctx,0,3,views);draw(full,combine);
    ID3D11ShaderResourceView *nulls[3]={0};ID3D11DeviceContext_PSSetShaderResources(ctx,0,3,nulls);
    uint16_t a[N*N*4],c[N*N*4],l[L*L*4];readback(direct,a);readback(out,c);readback(low,l);
    unsigned maxerr=0,detail=0;
    for(unsigned y=0;y<N;++y)for(unsigned x=0;x<N;++x){
        int changed=0;for(unsigned k=0;k<3;++k){
            unsigned i=(y*N+x)*4+k,j=((y/3)*L+x/3)*4+k;
            unsigned e=(unsigned)abs((int)a[i]-(int)c[i]);if(e>maxerr)maxerr=e;
            if(abs((int)c[i]-(int)l[j])>1000)changed=1;
            if(x<6||x>=39||y<9||y>=42)assert(abs((int)c[i]-(int)(bg[k]*65535.0f+.5f))<=2);
        }detail+=(unsigned)changed;
    }
    printf("WARP: 48x48 native reference max RGB error=%u/65535; pixels differing from 16x16 nearest upscale=%u\n",maxerr,detail);
    assert(maxerr<=5&&detail>30);
    ID3D11DeviceContext_ClearState(ctx);
    drop(base);drop(black);drop(white);drop(direct);drop(low);drop(out);
    ID3D11PixelShader_Release(p1);ID3D11PixelShader_Release(p2);ID3D11PixelShader_Release(combine);
    ID3D11VertexShader_Release(v1);ID3D11VertexShader_Release(v2);ID3D11VertexShader_Release(full);
    ID3D11BlendState_Release(blend);ID3D11RasterizerState_Release(rs);
    ID3D11DeviceContext_Release(ctx);ID3D11Device_Release(dev);FreeLibrary(mod);
    puts("PASS: actual output-size rasterization and production combine shader");return 0;
}

