// AmbientLight: how the ambient-edges bars turn what the work frame holds into
// linear light and back into the output encoding. Shared by the glow
// (PresentBlit.hlsl, AmbientEdge) and the real-scenery history composite
// (EdgeHistoryComposite.hlsl), so both bar fills encode exactly alike.
// Flags as in PresentBlit's srcDims.z: 1 = sRGB encode, 4 = PQ encode,
// 8 = SDR white in HDR, 32 = source holds PQ codes, 4096 = output holds PQ
// codes, 8192 = output is linear scRGB (neither = SDR sRGB codes unless flag 1
// encodes from linear).
#ifndef AMBIENT_LIGHT_HLSLI
#define AMBIENT_LIGHT_HLSLI
// Include HdrColor.hlsli first (it has no include guard).

float SrgbToLinear(float c){return c<=0.04045?c/12.92:pow((c+0.055)/1.055,2.4);}
float LinearToSrgb(float c){c=max(c,0.0);return c<=0.0031308?c*12.92:1.055*pow(c,1.0/2.4)-0.055;}

// Work-frame values -> linear light (scRGB units in HDR, 1.0 = 80 nits).
float3 AmbientDecode(float3 color,uint flags)
{
    const bool pqCodes=(flags&(32|4096))!=0;
    const bool srgbCodes=!pqCodes&&!(flags&1)&&!(flags&8192);
    if(pqCodes)color=HdrDecodePq(color);
    else if(srgbCodes)color=float3(SrgbToLinear(color.r),SrgbToLinear(color.g),SrgbToLinear(color.b));
    if(flags&8)color*=203.0/80.0;
    return color;
}

// In HDR, scale the colour so its brightest channel stays at or below `cap`
// (scRGB units): bar light never outshines the picture or flashes.
float3 AmbientCap(float3 color,uint flags,float cap)
{
    if(flags&(4|4096|8192)){const float peak=max(color.r,max(color.g,color.b));if(peak>cap)color*=cap/peak;}
    return color;
}

// Linear light -> the output encoding.
float3 AmbientEncode(float3 color,uint flags)
{
    const bool pqCodes=(flags&(32|4096))!=0;
    const bool srgbCodes=!pqCodes&&!(flags&1)&&!(flags&8192);
    if(flags&(4|4096))color=HdrEncodePq(color);
    else if((flags&1)||srgbCodes)color=float3(LinearToSrgb(color.r),LinearToSrgb(color.g),LinearToSrgb(color.b));
    return color;
}
#endif
