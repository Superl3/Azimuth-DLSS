#ifndef AZIMUTH_POSTFX_DOWNSAMPLE_SHADER_H
#define AZIMUTH_POSTFX_DOWNSAMPLE_SHADER_H
static const char azrp_down_shader[]=
            "Texture2D<float4> src:register(t0);"
            "float4 main(float4 p:SV_Position):SV_Target{"
            "uint w,h;src.GetDimensions(w,h);"
            "float2 q=p.xy*float2((float)w/AZ_RW,(float)h/AZ_RH)-0.5;"
            "int2 i=int2(floor(q));float2 f=frac(q);int2 hi=int2(w-1,h-1);"
            "float4 a=src.Load(int3(clamp(i,int2(0,0),hi),0));"
            "float4 b=src.Load(int3(clamp(i+int2(1,0),int2(0,0),hi),0));"
            "float4 c=src.Load(int3(clamp(i+int2(0,1),int2(0,0),hi),0));"
            "float4 d=src.Load(int3(clamp(i+1,int2(0,0),hi),0));"
            "return lerp(lerp(a,b,f.x),lerp(c,d,f.x),f.y);}";
#endif
