#ifndef AZIMUTH_POSTFX_DOWNSAMPLE_SHADER_H
#define AZIMUTH_POSTFX_DOWNSAMPLE_SHADER_H
/* The source is the already encoded native PostFX domain (R10G10B10A2).
   The opt-in area filter averages that domain, not scene radiance or PQ.
   Integer edge weights integrate the exact source footprint, including
   noninteger ratios; the existing bilinear path remains the default. */
static const char azrp_down_shader[]=
            "#ifndef AZRP_AREA_DOWNSAMPLE\n"
            "#define AZRP_AREA_DOWNSAMPLE 0\n"
            "#endif\n"
            "Texture2D<float4> src:register(t0);\n"
            "float4 main(float4 p:SV_Position):SV_Target{\n"
            "uint w,h;src.GetDimensions(w,h);\n"
            "#if AZRP_AREA_DOWNSAMPLE\n"
            "uint2 dst=uint2(AZ_RW,AZ_RH),dim=uint2(w,h);\n"
            "uint2 pixel=uint2(p.xy);\n"
            "if(all(pixel<dst)&&all(dim>=dst)&&all(dim<=3u*dst)&&w<=3840u&&h<=2160u){\n"
            " uint2 lo=pixel*dim,hi=(pixel+1u)*dim;\n"
            " uint2 first=lo/dst,last=(hi+dst-1u)/dst;\n"
            " float4 sum=0;\n"
            " [loop] for(uint y=first.y;y<last.y;++y){\n"
            "  uint wy=min(hi.y,(y+1u)*dst.y)-max(lo.y,y*dst.y);\n"
            "  [loop] for(uint x=first.x;x<last.x;++x){\n"
            "   uint wx=min(hi.x,(x+1u)*dst.x)-max(lo.x,x*dst.x);\n"
            "   sum+=src.Load(int3(int2(x,y),0))*float(wx*wy);\n"
            "  }\n"
            " }\n"
            " return sum/float(w*h);\n"
            "}\n"
            "#endif\n"
            "float2 q=p.xy*float2((float)w/AZ_RW,(float)h/AZ_RH)-0.5;\n"
            "int2 i=int2(floor(q));float2 f=frac(q);int2 hi=int2(w-1,h-1);\n"
            "float4 a=src.Load(int3(clamp(i,int2(0,0),hi),0));\n"
            "float4 b=src.Load(int3(clamp(i+int2(1,0),int2(0,0),hi),0));\n"
            "float4 c=src.Load(int3(clamp(i+int2(0,1),int2(0,0),hi),0));\n"
            "float4 d=src.Load(int3(clamp(i+int2(1,1),int2(0,0),hi),0));\n"
            "return lerp(lerp(a,b,f.x),lerp(c,d,f.x),f.y);}\n";
#endif
