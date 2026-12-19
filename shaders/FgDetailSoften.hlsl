// SPDX-License-Identifier: GPL-3.0-or-later
// FgDetailSoften ("补帧细节匹配", real frames). Ported from jlrouzies-fr/Veyra-NRVideo
// 5b08d375 (DetailSoften.hlsl): meet the generated frames halfway. Where the last generated
// frame (after its boost) still had less fine detail than this real frame, remove that share
// of the real frame's 3x3 detail, up to 60%, times `strength`. Blocks where they already match
// are untouched, so a still or fast-moving picture keeps its full sharpness. Strength 0 copies.
#include "FgDetailSignal.hlsli"
Texture2D<float4> frameTex : register(t0);
Texture2D<float> realEnergy : register(t1);
Texture2D<float> generatedEnergy : register(t2);
RWTexture2D<float4> outputTex : register(u0);
SamplerState pointClamp : register(s0);
SamplerState linearClamp : register(s1);
cbuffer Constants : register(b0) {
    uint width, height;
    uint outputMode;
    uint gridW, gridH;
    float strength;     // 0 copies the frame
    float pad0, pad1;
};
[numthreads(16,16,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if(id.x>=width||id.y>=height)return;
    const float4 centre=frameTex[id.xy];
    if(!(strength>0)){outputTex[id.xy]=centre;return;}
    const float2 uv=(float2(id.xy)+0.5)/16.0/float2(gridW,gridH);
    const float er=realEnergy.SampleLevel(linearClamp,uv,0);
    const float eg=generatedEnergy.SampleLevel(linearClamp,uv,0);
    const float amount=clamp(1.0-sqrt((eg+1e-7)/(er+1e-7)),0.0,0.6)*strength;
    if(!(amount>0.01)){outputTex[id.xy]=centre;return;}
    const int2 p=int2(id.xy),last=int2(width,height)-1;
    const float3 c=FgDetailToSignal(centre.rgb,outputMode);
    float3 mean=0;
    [unroll] for(int y=-1;y<=1;++y)[unroll] for(int x=-1;x<=1;++x)
        mean+=FgDetailToSignal(frameTex[clamp(p+int2(x,y),int2(0,0),last)].rgb,outputMode);
    mean/=9.0;
    float3 result=FgDetailFromSignal(c-amount*(c-mean),outputMode);
    if(any(isnan(result)))result=centre.rgb;
    outputTex[id.xy]=float4(result,centre.a);
}
