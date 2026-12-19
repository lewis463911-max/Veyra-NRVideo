// SPDX-License-Identifier: GPL-3.0-or-later
// SourceDeflickerStore ("画面防闪烁", step 1 of 3): keeps this frame, as it arrived, for the
// next two frames' flicker test. The converted source (linear working RGB) goes into the
// history ring as its perceptual signal (SourceDeflickerSignal.hlsli), 4 bytes a pixel.
#include "SourceDeflickerSignal.hlsli"

Texture2D<float4> sourceTex : register(t0);    // the converted source frame (srcRgba_)
RWTexture2D<float4> historyOut : register(u0); // R10G10B10A2_UNORM history slot
cbuffer Constants : register(b0) {
    uint width, height;
    uint hdr;          // 1: scRGB working space (PQ signal), 0: SDR (square root)
    uint pad0;
    float pad1, pad2, pad3, pad4;
};

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= width || id.y >= height) return;
    const float4 v = sourceTex[id.xy];
    float3 s = DeflickerSignal(v.rgb, hdr != 0);
    if (any(isnan(s))) s = 0;
    historyOut[id.xy] = float4(DeflickerPack(s, hdr != 0), saturate(v.a));
}
