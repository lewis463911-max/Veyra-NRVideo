// SPDX-License-Identifier: GPL-3.0-or-later
// SourceDeflicker ("画面防闪烁", step 3 of 3): calms real-frame pixels that flicker from one
// frame to the next (thin lines, fences, wires, foliage, crawling distant detail) and leaves
// everything else untouched. Ported from 8BiTw0LF/Veyra-NRVideo_Linux 0de87b61
// (linux/shaders/LxDeflicker.hlsl, GPL-3.0, VeyAmux for Linux).
//
// The original's test, unchanged: a pixel flickers when its brightness goes up and then down
// again (or down, then up) over three frames by more than a threshold and this frame matches
// the one two frames back (an on/off pattern). Only there the three frames are averaged 1-2-1,
// which turns an on/off flicker into its steady middle value, clamped to this frame's 3x3
// neighbourhood (widened by half the flicker) so a wrong vector cannot drag old content along.
// Two hypotheses are tried and the one that shows the flicker more clearly wins. No frame of
// delay: only this frame and the two before it are read.
//
// Adapted to this pipeline:
//   - Runs at the source size right after the input conversion and the optical flow, before
//     the clean-up node, NR, SR and frame generation, so all of them get the calmer frame.
//   - Motion is the graph's optical flow (SourceDeflickerMotion.hlsl): the pixel's own vector,
//     or the consensus of its confident surroundings where the flow rejected it. Both hops
//     (this -> previous, previous -> the one before) follow the flow of their own frame pair.
//   - History is the raw source in a 10-bit perceptual signal (SourceDeflickerSignal.hlsli);
//     HDR works in a sign-preserving PQ signal (scRGB keeps its wide-gamut colours).
//   - The working frame is written in place, and only where a pixel is calmed.
#include "SourceDeflickerSignal.hlsli"

Texture2D<float4> currentTex : register(t0);         // history: this frame
Texture2D<float4> previousTex : register(t1);        // history: the frame before
Texture2D<float4> beforeTex : register(t2);          // history: the frame before that
Texture2D<float4> motionTex : register(t3);          // this frame -> previous (flow pixels): own.xy, surroundings.xy
Texture2D<float2> trustTex : register(t4);           // own trust, surroundings trust
Texture2D<float4> previousMotionTex : register(t5);  // previous -> the one before
Texture2D<float2> previousTrustTex : register(t6);
RWTexture2D<float4> outputTex : register(u0);        // the working frame (srcRgba_), written where calmed
SamplerState pointClamp : register(s0);
SamplerState linearClamp : register(s1);
cbuffer Constants : register(b0) {
    uint width, height;   // source extent
    uint flowW, flowH;    // optical-flow extent
    float threshold;      // flicker amplitude (signal luma) where calming starts; full at twice
    float strength;       // 0..1, user slider
    uint hdr;             // 1: scRGB working space (PQ signal)
    uint pad0;
};

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

bool Inside(float2 q, float2 size) { return all(q >= 0.0) && all(q <= size); }

// One flow field at `pos` (source pixels): its own vector when that is trusted more than the
// surroundings' consensus, else the consensus. Source pixels out, trust in `t`.
float2 Hop(Texture2D<float4> motion, Texture2D<float2> trust, float2 pos, float2 size, float2 scale, out float t) {
    const float2 uv = pos / size;
    const float4 m = motion.SampleLevel(pointClamp, uv, 0);
    const float2 k = trust.SampleLevel(pointClamp, uv, 0);
    if (k.x >= k.y) { t = k.x; return m.xy * scale; }
    t = k.y;
    return m.zw * scale;
}

// The original's flicker test for one hypothesis (a = previous frame, b = the one before,
// both at this pixel): w = how sure, m = the 1-2-1 average, amp = the flicker amplitude.
void Candidate(float3 c, float3 a, float3 b, float trust, out float w, out float3 m, out float amp) {
    const float lc = dot(c, kLuma), la = dot(a, kLuma), lb = dot(b, kLuma);
    const float d1 = lc - la, d2 = la - lb;
    amp = min(abs(d1), abs(d2));
    const float repeat = saturate(1.0 - abs(lc - lb) / max(amp, 1e-4));
    w = (d1 * d2 < 0.0) ? smoothstep(threshold, threshold * 2.0, amp) * repeat * trust : 0.0;
    m = 0.25 * c + 0.5 * a + 0.25 * b;
}

// Follows vector `v` (trust `t`) into the previous frame and that frame's own motion into the
// one before, then tests for flicker. Fast motion is trusted less (as in the original).
void Evaluate(float3 c, float2 pixel, float2 v, float t, float2 size, float2 scale, bool hdrSignal,
              out float w, out float3 m, out float amp) {
    w = 0.0; m = c; amp = 0.0;
    if (!(t > 0.0)) return;
    const float2 q = pixel + v;
    if (!Inside(q, size)) return;
    float t2;
    const float2 u = Hop(previousMotionTex, previousTrustTex, q, size, scale, t2);
    const float2 r = q + u;
    if (!(t2 > 0.0) || !Inside(r, size)) return;
    const float trust = t * t2 * saturate(1.5 - length(v) / 8.0) * saturate(1.5 - length(u) / 8.0);
    const float3 a = DeflickerUnpack(previousTex.SampleLevel(linearClamp, q / size, 0).rgb, hdrSignal);
    const float3 b = DeflickerUnpack(beforeTex.SampleLevel(linearClamp, r / size, 0).rgb, hdrSignal);
    Candidate(c, a, b, trust, w, m, amp);
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= width || id.y >= height) return;
    const bool hdrSignal = hdr != 0;
    const float2 size = float2(width, height);
    const float2 scale = size / float2(max(flowW, 1u), max(flowH, 1u));
    const int2 p = int2(id.xy);
    const float4 c4 = currentTex[p];
    const float3 c = DeflickerUnpack(c4.rgb, hdrSignal);
    const float2 pixel = float2(p) + 0.5;
    const float4 mo = motionTex.SampleLevel(pointClamp, pixel / size, 0);
    const float2 tr = trustTex.SampleLevel(pointClamp, pixel / size, 0);
    const float2 own = mo.xy * scale, around = mo.zw * scale;
    float w, amp;
    float3 m;
    Evaluate(c, pixel, own, tr.x, size, scale, hdrSignal, w, m, amp);
    // The surroundings, unless they only repeat a fully trusted own vector.
    if (tr.y > 0.0 && (tr.x < 1.0 || distance(around, own) > 0.5)) {
        float w1, amp1;
        float3 m1;
        Evaluate(c, pixel, around, tr.y, size, scale, hdrSignal, w1, m1, amp1);
        if (w1 > w) { w = w1; m = m1; amp = amp1; }
    }
    if (!(w > 0.0)) return; // the working frame already holds this pixel unchanged

    // The steady middle value, clamped to what this frame's 3x3 neighbourhood allows (widened
    // by half the flicker, so a flickering area larger than 3x3 still gets calmer).
    const int2 last = int2(width, height) - 1;
    float3 lo = c, hi = c;
    [unroll] for (int j = -1; j <= 1; ++j)
        [unroll] for (int i = -1; i <= 1; ++i) {
            const float3 n = DeflickerUnpack(currentTex[clamp(p + int2(i, j), int2(0, 0), last)].rgb, hdrSignal);
            lo = min(lo, n);
            hi = max(hi, n);
        }
    m = clamp(m, lo - 0.5 * amp, hi + 0.5 * amp);
    const float3 result = DeflickerLinear(lerp(c, m, saturate(w * strength)), hdrSignal);
    if (!all(abs(result) < 65504.0)) return; // NaN / infinity: keep the frame as it is
    outputTex[p] = float4(result, c4.a);
}
