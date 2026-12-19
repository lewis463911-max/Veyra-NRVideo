// EdgeResolve: once per real frame, turns the world canvases into one small bar
// texture per edge (see EdgeFill.hlsli). Texel x is the distance from the
// picture edge in canvas texels, y the picture row. Each texel gathers a
// rotated spiral of canvas taps (the fork's composite blur, near-sharp next to
// the picture, softer towards the screen edge), weighted by how fresh each
// canvas texel is: full for holdFrames real frames after it was last seen,
// then fading out over fadeFrames. The result is premultiplied: rgb = light *
// confidence, a = confidence; values stay in the work frame's own encoding,
// exactly like the ambient glow's taps. EdgeHistoryComposite decodes them.
#include "EdgeFill.hlsli"

static const int TAPS = 12;

// Freshness of one canvas texel (0 = unknown or faded out).
float Freshness(uint edge, int2 cell, float frame, float validFrom, float hold, float fade)
{
    const uint2 at = WrapCanvas(cell);
    const uint stamp = edge ? stampR[at] : stampL[at];
    if (stamp == 0 || float(stamp) < validFrom) return 0;
    return saturate(1 - (frame - float(stamp) - hold) / max(fade, 1));
}

float3 CanvasAt(uint edge, int2 cell)
{
    const uint2 at = WrapCanvas(cell);
    return edge ? canvasR[at].rgb : canvasL[at].rgb;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint edge = id.z;
    if (id.x >= ec4.x || id.y >= ec1.w) return;
    const float4 frameState = stateTex[uint2(STATE_FRAME, 0)];
    const float frame = frameState.x;
    const float validFrom = edge ? frameState.z : frameState.y;
    float4 result = 0;
    if (frame >= 1) {
        const float2 picture = float2(ec1.zw);
        const float d = float(id.x) + 0.5;
        const float2 picturePos = float2(edge ? picture.x + d : -d, float(id.y) + 0.5);
        const float4 track = stateTex[uint2(edge ? STATE_EDGE_R : STATE_EDGE_L, 0)];
        const float2 world = picturePos + track.xy; // canvas texels
        const float t = saturate(d / max(asfloat(ec4.y), 1.0));
        const float radius = lerp(ec5.x, ec5.y, t);
        const float hold = asfloat(ec4.z), fade = asfloat(ec4.w);
        // Per-texel rotation, fixed in bar space, so sparse taps read as grain.
        const float rot = 6.2831853 * frac(52.9829189 * frac(dot(float2(id.xy) + float2(edge * 37, 0), float2(0.06711056, 0.00583715))));
        float3 sum = 0;
        float weight = 0;
        [unroll] for (int i = 0; i < TAPS; ++i) {
            float s, c; sincos(i * 2.39996323 + rot, s, c);
            // Bilinear tap; each corner is weighted by its own freshness, so
            // never-seen (black) canvas texels do not darken the edge of the
            // known region.
            const float2 p = world + float2(c, s) * sqrt((i + .5) / TAPS) * radius - 0.5;
            const int2 b = int2(floor(p));
            const float2 f = p - float2(b);
            [unroll] for (uint k = 0; k < 4; ++k) {
                const int2 o = int2(k & 1, k >> 1);
                const float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y);
                const float conf = w * Freshness(edge, b + o, frame, validFrom, hold, fade);
                if (conf > 0) { sum += CanvasAt(edge, b + o) * conf; weight += conf; }
            }
        }
        const float confidence = weight / TAPS;
        if (weight > 1e-4 && confidence > 1e-3) result = float4(sum / weight * confidence, confidence);
    }
    if (edge) resolveR[id.xy] = result; else resolveL[id.xy] = result;
}
