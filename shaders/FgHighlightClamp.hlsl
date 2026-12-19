// SPDX-License-Identifier: GPL-3.0-or-later
// FgHighlightClamp ("补帧高光稳定"): highlight stabiliser for generated frames.
// Ported from jlrouzies-fr/Veyra-NRVideo 36c86a2a (HighlightClamp.hlsl).
//
// Small bright details (sky through leaves, glints) are where frame generation errs most,
// and in HDR a generated highlight brighter, dimmer or displaced against the real frames
// around it reads as a shimmer at the output rate. Each bright generated pixel is clamped
// to what the two real frames hold at the matching place, found along the optical flow
// (current -> previous, flow-extent pixels, one source frame):
//   loose range: per-channel min/max of the 3x3 neighbourhoods in both real frames;
//   tight range: between the two real frames' values at the pixel itself.
// `strength` blends loose (0) to tight (1). Dark and mid-tone pixels are left untouched.
// Works in the output signal (sRGB, scRGB linear or ST.2084 PQ); only the brightness ramp
// depends on the encoding (set by the host).
Texture2D<float4> generatedTex : register(t0);
Texture2D<float2> flowTex : register(t1);      // flowW x flowH, current -> previous, flow pixels
Texture2D<float4> currentTex : register(t2);   // real frame after the generated one
Texture2D<float4> previousTex : register(t3);  // real frame before it
RWTexture2D<float4> outputTex : register(u0);
SamplerState pointClamp : register(s0);
SamplerState linearClamp : register(s1);
cbuffer Constants : register(b0) {
    uint width, height;
    uint flowW, flowH;
    float phase;      // the generated frame's time between previous (0) and current (1)
    float flowValid;  // 0: no flow this frame, the neighbourhoods are taken in place
    float brightLow, brightHigh; // brightness (max channel, output encoding) ramp where the clamp starts / is full
    float strength;
    float pad0, pad1, pad2;
};

float maxOf(float3 c) { return max(c.r, max(c.g, c.b)); }

[numthreads(16,16,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if(id.x>=width||id.y>=height)return;
    const float4 generated=generatedTex[id.xy];
    const float2 size=float2(width,height);
    const float2 pixel=float2(id.xy)+0.5;
    float2 flow=0;
    if(flowValid>0&&flowW>0&&flowH>0){
        // Flow-extent pixels -> work pixels.
        flow=flowTex.SampleLevel(linearClamp,pixel/size,0)*(size/float2(flowW,flowH));
        if(any(isnan(flow))||any(isinf(flow)))flow=0;
    }
    // What sits here at `phase` was at pixel + flow*phase before and pixel - flow*(1-phase) after.
    const float2 atPrevious=pixel+flow*phase;
    const float2 atCurrent=pixel-flow*(1-phase);
    const float3 previousCentre=previousTex.SampleLevel(linearClamp,atPrevious/size,0).rgb;
    const float3 currentCentre=currentTex.SampleLevel(linearClamp,atCurrent/size,0).rgb;
    const float3 tightLow=min(previousCentre,currentCentre),tightHigh=max(previousCentre,currentCentre);
    const float3 g=generated.rgb;
    // Bright where the generated pixel or the real frames around it are bright: catches a
    // highlight the generator invented as well as one it dimmed.
    const float bright=max(maxOf(g),maxOf(tightHigh));
    const float weight=smoothstep(brightLow,brightHigh,bright);
    if(!(weight>0)){outputTex[id.xy]=generated;return;}
    float3 low=tightLow,high=tightHigh;
    const int2 last=int2(width,height)-1;
    const int2 p0=int2(floor(atPrevious)),c0=int2(floor(atCurrent));
    [unroll] for(int y=-1;y<=1;++y)
        [unroll] for(int x=-1;x<=1;++x){
            const float3 a=previousTex[clamp(p0+int2(x,y),int2(0,0),last)].rgb;
            const float3 b=currentTex[clamp(c0+int2(x,y),int2(0,0),last)].rgb;
            low=min(low,min(a,b));high=max(high,max(a,b));
        }
    const float3 clamped=clamp(g,lerp(low,tightLow,strength),lerp(high,tightHigh,strength));
    float3 result=lerp(g,clamped,weight);
    if(any(isnan(result)))result=g;
    outputTex[id.xy]=float4(result,generated.a);
}
