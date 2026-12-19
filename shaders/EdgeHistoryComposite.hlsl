// EdgeHistoryComposite: draws the real-scenery bar texture (EdgeResolve, see
// EdgeFill.hlsli) over the ambient-edges glow that PresentAmbient_ps already
// put in the side bars. Drawn with source-alpha blending and scissored to the
// bars, so the picture is never touched; alpha is the history's confidence
// times the user's strength, and where it is zero the glow shows unchanged.
// The light goes through the same decode / cap / encode as the glow
// (AmbientLight.hlsli), so PQ (HDR10), scRGB and SDR outputs all match.
#include "HdrColor.hlsli"
#include "AmbientLight.hlsli"

cbuffer CompositeConstants : register(b0)
{
    // 0-19: PresentBlit's constants for this present, unchanged.
    float4 srcDims;
    float4 dstDims;
    float4 curve0;
    float4 curve1;
    float4 extras;
    // 20-23: x picture width, y bar texels resolved (both canvas texels),
    //        z strength 0..1, w picture height (canvas texels)
    float4 history;
};

Texture2D<float4> resolveL : register(t0);
Texture2D<float4> resolveR : register(t1);
SamplerState linearClamp : register(s0);

struct VSOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

VSOut vsMain(uint vertexId : SV_VertexID)
{
    VSOut o;
    const float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = uv;
    return o;
}

// Real scenery is brighter than the glow next to the picture and dims towards
// the screen edge; in HDR it never passes 200 nits (the glow: 160).
static const float DIM_NEAR = 0.9;
static const float DIM_FAR = 0.5;
static const float HDR_CAP = 2.5; // scRGB units (80 nits each)

float4 psMain(VSOut input) : SV_Target
{
    const uint flags = uint(srcDims.z + 0.5);
    // Only the native, unrotated ambient-edges blit (not the UI alpha pass).
    if (!(flags & 2048) || (flags & 256) || ((flags >> 6) & 3) != 0 || srcDims.w <= 0) discard;
    // PresentBlit's view mapping.
    const float fit = min(dstDims.x / srcDims.x, dstDims.y / srcDims.y) * srcDims.w;
    const float2 picture = srcDims.xy * fit;
    const float2 viewUv = (input.uv - .5) * dstDims.xy / picture + dstDims.zw;
    if (viewUv.x >= 0 && viewUv.x <= 1) discard;
    if (viewUv.y < 0 || viewUv.y > 1) discard;
    const uint edge = viewUv.x > 1 ? 1u : 0u;
    const float over = edge ? viewUv.x - 1 : -viewUv.x;
    const float d = over * history.x; // canvas texels from the picture edge
    if (d >= history.y) discard;
    uint width, height;
    resolveL.GetDimensions(width, height);
    const float2 at = float2(d / float(width), viewUv.y * history.w / float(height));
    const float4 h = edge ? resolveR.SampleLevel(linearClamp, at, 0) : resolveL.SampleLevel(linearClamp, at, 0);
    if (h.a <= 1e-3) discard;
    // Same 0..1 across the bar as the glow.
    const float maxOver = max(0.5 * (dstDims.x / picture.x - 1.0), 0.0) + abs(dstDims.z - 0.5);
    const float t = saturate(over / max(maxOver, 1e-4));
    float3 color = AmbientDecode(h.rgb / h.a, flags);
    color *= lerp(DIM_NEAR, DIM_FAR, smoothstep(0.0, 1.0, t));
    color = AmbientEncode(AmbientCap(color, flags, HDR_CAP), flags);
    return float4(color, saturate(h.a * history.z));
}
