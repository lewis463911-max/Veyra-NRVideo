// SPDX-License-Identifier: GPL-3.0-or-later
// SourceDeflickerMotion ("画面防闪烁", step 2 of 3): the motion the flicker test may follow,
// per optical-flow pixel (flowTex_: current -> previous, flow pixels; confTex_: NvofDensify's
// cost and photometric confidence).
//
// The original LxDeflicker has its own dense estimator and trusts any short vector. The
// optical flow here rejects a vector whose colour does not match (the vector is zeroed and its
// confidence dropped), and flicker is exactly such a mismatch: a flickering pixel's own vector
// reads "still, unknown" even while the camera pans. So two hypotheses are prepared:
//   own:          this pixel's vector, trusted by its confidence;
//   surroundings: the mean of the confident vectors on two rings around it (8 at `radius`,
//                 8 at twice that, rotated half a step so a regular fence cannot hide all of
//                 them), trusted when at least two agree within about a source pixel. On a
//                 still background this is the original's "same spot without motion"
//                 hypothesis; on a pan it follows the pan.
Texture2D<float2> flowTex : register(t0);
Texture2D<float> confTex : register(t1);
RWTexture2D<float4> motionOut : register(u0); // own.xy, surroundings.xy (flow pixels)
RWTexture2D<float2> trustOut : register(u1);  // own trust, surroundings trust (R8G8_UNORM)
cbuffer Constants : register(b0) {
    uint flowW, flowH;
    float scale;   // source pixels per flow pixel (larger axis)
    float radius;  // inner ring radius, flow pixels
    float pad0, pad1, pad2, pad3;
};

static const float kConfident = 0.8;

bool Usable(float2 v) { return all(abs(v) < 65504.0); } // false for NaN and infinity

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= flowW || id.y >= flowH) return;
    const int2 p = int2(id.xy);
    const int2 last = int2(flowW, flowH) - 1;
    float2 own = flowTex[p];
    float conf = confTex[p];
    if (!Usable(own)) { own = 0; conf = 0; }
    float2 v[16];
    bool good[16];
    float2 sum = 0;
    float n = 0;
    [unroll] for (int k = 0; k < 16; ++k) {
        const float ring = k < 8 ? 1.0 : 2.0;
        const float angle = (float(k & 7) + (k < 8 ? 0.0 : 0.5)) * 0.78539816;
        const int2 q = clamp(p + int2(round(ring * radius * float2(cos(angle), sin(angle)))), int2(0, 0), last);
        v[k] = flowTex[q];
        good[k] = confTex[q] >= kConfident && Usable(v[k]);
        if (good[k]) { sum += v[k]; n += 1.0; }
    }
    const float2 mean = n > 0.0 ? sum / n : float2(0, 0);
    float spread = 0;
    [unroll] for (int j = 0; j < 16; ++j)
        if (good[j]) spread = max(spread, length(v[j] - mean));
    const float around = n > 0.0 ? saturate((n - 1.0) * 0.5) * saturate(1.5 - spread * scale) : 0.0;
    motionOut[p] = float4(own, mean);
    trustOut[p] = float2(smoothstep(0.7, 0.88, conf), around);
}
