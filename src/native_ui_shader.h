#ifndef AZIMUTH_NATIVE_UI_SHADER_H
#define AZIMUTH_NATIVE_UI_SHADER_H
/* Actual output-resolution suffix, not estimated alpha or a sharpen pass.
   All three inputs have output dimensions and are in the pre-Final domain.
   Only the original HDR Final later applies the game curve/levels/PQ. */
static const char aznur_combine_hlsl[]=
"Texture2D<float4> baseImage:register(t0);\n"
"Texture2D<float4> blackImage:register(t1);\n"
"Texture2D<float4> whiteImage:register(t2);\n"
"float4 main(float4 p:SV_Position,float2 uv:TEXCOORD0):SV_Target{\n"
" int3 q=int3(int2(p.xy),0);\n"
" float4 b=baseImage.Load(q),lo=blackImage.Load(q),hi=whiteImage.Load(q);\n"
" return float4(saturate(min(hi.rgb,lo.rgb+(1-saturate(lo.a))*b.rgb)),b.a);\n"
"}\n";
#endif
