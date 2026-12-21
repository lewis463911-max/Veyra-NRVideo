// Video clean-up: deblock, deband and contrast-adaptive sharpening in one
// single-frame pass after the bilateral denoise (VideoDenoise.hlsl). Nothing
// here reads another frame, so the stage adds GPU time but never a frame of
// delay. Each part is skipped when its strength is zero.
//
// Decisions are made on perceptual code values (sRGB for SDR, PQ for HDR), so
// one strength means the same visible step in both. Changes are applied to the
// linear working RGB: deblock and deband blend neighbouring colours, sharpen
// scales luminance so hue and saturation stay where they were.
//
//   deblock - H.264/HEVC transforms leave steps on the 8x8 grid in flat areas
//             of a low-bitrate stream. A step on the grid that is small, with
//             both sides flat, is spread over the two pixels on each side.
//   deband  - samples two rings of four points (fixed per-pixel pattern, so it
//             never shimmers) and moves the pixel to their average only when
//             every sample sits within a few code values of it: gradients
//             lose their steps, texture and edges fail the test and stay.
//   sharpen - contrast-adaptive sharpening after AMD FidelityFX CAS (MIT, see
//             THIRD_PARTY_NOTICES.md): the gain falls where the 3x3
//             neighbourhood already has strong contrast or sits near black or
//             white, so flat areas and hard edges get less than fine texture.
//             High strengths still leave a thin light/dark rim on hard edges.
//             Pixels that deblock or deband just smoothed are not sharpened.
//   vignette - divides out the screen-edge darkening a game multiplies into
//             every frame. Its shape is learned on the CPU while playing
//             (pipeline/VignetteEstimator.h) as a natural-log gain
//                 c0 x^2 + c1 y^2 + c2 x^4 + c3 y^4 + c4 x^2 y^2 + c5 x^6 + c6 y^6
//             with x, y in [-1, 1],
//             and `vignetteRemoval` says how much of it to take away. It is a
//             plain multiply of linear light, so hue, saturation and HDR
//             highlights keep their ratios. Only darkening is removed, capped at
//             3.3x. The gain is applied first and to every neighbour sample the
//             other steps read, so their decisions see the corrected picture.
Texture2D<float4> Input : register(t0);
RWTexture2D<float4> Output : register(u0);
cbuffer Params : register(b0) {
    uint2 extent;
    float deblock;
    float deband;
    float sharpen;
    float hdrWorking;
    float2 reserved;
    float4 vignetteA;        // c0..c3
    float3 vignetteB;        // c4..c6
    float vignetteRemoval;   // 0 = off
};

// Set once per pixel in main(): the vignette is smooth, so the gain at this
// pixel stands for every neighbour the steps below read (all within 64 px).
static float gVignetteGain = 1.0;

float VignetteGain(int2 at) {
    const float2 n = (float2(at) + 0.5) / float2(extent) * 2.0 - 1.0;
    const float2 q = n * n;
    const float logGain = dot(vignetteA, float4(q.x, q.y, q.x * q.x, q.y * q.y)) +
        dot(vignetteB, float3(q.x * q.y, q.x * q.x * q.x, q.y * q.y * q.y));
    return exp(-vignetteRemoval * clamp(logGain, -1.2, 0.0));
}

static const float3 Luma709 = float3(0.2126, 0.7152, 0.0722);

float PqEncode(float nits) {
    const float y = pow(saturate(nits / 10000.0), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
}
float PqDecode(float e) {
    const float p = pow(saturate(e), 1.0 / 78.84375);
    return 10000.0 * pow(max(p - 0.8359375, 0.0) / max(18.8515625 - 18.6875 * p, 1e-6), 1.0 / 0.1593017578125);
}
// Linear working value (SDR: 1 = white; HDR: scRGB, 1 = 80 nit) to code value.
float Encode(float v) {
    v = max(v, 0.0);
    if (hdrWorking > 0.5) return PqEncode(v * 80.0);
    return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
}
float Decode(float e) {
    if (hdrWorking > 0.5) return PqDecode(e) / 80.0;
    e = max(e, 0.0);
    return e <= 0.04045 ? e / 12.92 : pow((e + 0.055) / 1.055, 2.4);
}
float3 Encode3(float3 c) { return float3(Encode(c.r), Encode(c.g), Encode(c.b)); }
float EncodeLuma(float3 c) { return Encode(dot(c, Luma709)); }

float4 Fetch(int2 p) {
    const float4 v = Input.Load(int3(clamp(p, int2(0, 0), int2(extent) - 1), 0));
    return float4(v.rgb * gVignetteGain, v.a);
}

float Hash(uint2 p, uint salt) {
    uint h = p.x * 1973u + p.y * 9277u + salt * 26699u + 1u;
    h ^= h >> 16u; h *= 0x7feb352du; h ^= h >> 15u; h *= 0x846ca68bu; h ^= h >> 16u;
    return float(h & 0xFFFFFFu) / 16777216.0;
}

// One axis of the 8x8 grid. Returns the linear change for this pixel and,
// in `amount`, how strongly the edge was treated (0..1).
float3 DeblockAxis(int2 at, bool vertical, float codeStep, out float amount) {
    amount = 0.0;
    const int pos = vertical ? at.y : at.x;
    const int size = int(vertical ? extent.y : extent.x);
    const int m = pos & 7;
    if (m > 1 && m < 6) return 0.0;
    // First pixel after the block boundary this pixel belongs to.
    const int b = m >= 6 ? pos - m + 8 : pos - m;
    if (b <= 1 || b + 1 >= size) return 0.0;
    const int2 axis = vertical ? int2(0, 1) : int2(1, 0);
    const int2 origin = vertical ? int2(at.x, 0) : int2(0, at.y);
    const float3 p1 = Fetch(origin + axis * (b - 2)).rgb;
    const float3 p0 = Fetch(origin + axis * (b - 1)).rgb;
    const float3 q0 = Fetch(origin + axis * b).rgb;
    const float3 q1 = Fetch(origin + axis * (b + 1)).rgb;
    const float ep1 = EncodeLuma(p1), ep0 = EncodeLuma(p0), eq0 = EncodeLuma(q0), eq1 = EncodeLuma(q1);
    const float jump = abs(eq0 - ep0);
    // Strength 1 treats steps up to 12 code values; each side must be flatter
    // than a third of that (H.264's alpha/beta test).
    const float alpha = deblock * 12.0 * codeStep + codeStep;
    const float beta = alpha / 3.0;
    if (jump < 0.5 * codeStep || jump >= alpha || abs(ep1 - ep0) >= beta || abs(eq1 - eq0) >= beta) return 0.0;
    amount = 1.0 - smoothstep(0.6 * alpha, alpha, jump);
    const int distance = m >= 6 ? b - pos : pos - b + 1;
    const float share = (distance == 1 ? 0.25 : 0.125) * amount;
    // Left/top side moves towards q0, right/bottom towards p0.
    return (m >= 6 ? 1.0 : -1.0) * share * (q0 - p0);
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const int2 at = int2(id.xy);
    if (any(id.xy >= extent)) return;
    [branch] if (vignetteRemoval > 0.0) gVignetteGain = VignetteGain(at);
    float4 source = Input.Load(int3(at, 0));
    source.rgb *= gVignetteGain;
    const float codeStep = hdrWorking > 0.5 ? 1.0 / 1023.0 : 1.0 / 255.0;
    float3 color = source.rgb;
    float smoothed = 0.0;

    [branch] if (deblock > 0.0) {
        float h, v;
        const float3 change = DeblockAxis(at, false, codeStep, h) + DeblockAxis(at, true, codeStep, v);
        color += change * min(1.0, 2.0 * deblock);
        smoothed = max(h, v);
    }

    [branch] if (deband > 0.0) {
        float3 coded = Encode3(color);
        const float threshold = (0.25 + 3.0 * deband) * codeStep;
        const float radius = clamp(lerp(12.0, 32.0, deband) * float(extent.y) / 1080.0, 4.0, 64.0);
        float accepted = 0.0;
        [unroll]
        for (uint ring = 0; ring < 2; ++ring) {
            const float r = radius * (ring + 1) * 0.5 * (0.5 + 0.5 * Hash(id.xy, ring * 2u));
            float s, c;
            sincos(6.2831853 * Hash(id.xy, ring * 2u + 1u), s, c);
            const int2 o1 = int2(round(float2(c, s) * r));
            const int2 o2 = int2(-o1.y, o1.x);
            const float3 s0 = Fetch(at + o1).rgb, s1 = Fetch(at - o1).rgb;
            const float3 s2 = Fetch(at + o2).rgb, s3 = Fetch(at - o2).rgb;
            const float3 d = max(max(abs(Encode3(s0) - coded), abs(Encode3(s1) - coded)),
                                 max(abs(Encode3(s2) - coded), abs(Encode3(s3) - coded)));
            const float worst = max(d.r, max(d.g, d.b));
            // Soft acceptance: no hard switch between smoothed and untouched.
            const float w = saturate((threshold - worst) / (0.5 * threshold));
            if (w <= 0.0) break;
            color = lerp(color, 0.25 * (s0 + s1 + s2 + s3), w);
            coded = Encode3(color);
            accepted = max(accepted, w);
        }
        smoothed = max(smoothed, accepted);
    }

    [branch] if (sharpen > 0.0 && smoothed < 1.0) {
        // 3x3 neighbourhood:  a b c / d e f / g h i
        const float a = saturate(EncodeLuma(Fetch(at + int2(-1, -1)).rgb));
        const float b = saturate(EncodeLuma(Fetch(at + int2(0, -1)).rgb));
        const float c = saturate(EncodeLuma(Fetch(at + int2(1, -1)).rgb));
        const float d = saturate(EncodeLuma(Fetch(at + int2(-1, 0)).rgb));
        const float e = saturate(EncodeLuma(source.rgb));
        const float f = saturate(EncodeLuma(Fetch(at + int2(1, 0)).rgb));
        const float g = saturate(EncodeLuma(Fetch(at + int2(-1, 1)).rgb));
        const float h = saturate(EncodeLuma(Fetch(at + int2(0, 1)).rgb));
        const float i = saturate(EncodeLuma(Fetch(at + int2(1, 1)).rgb));
        float mn = min(min(min(b, d), min(e, f)), h);
        float mx = max(max(max(b, d), max(e, f)), h);
        mn += min(mn, min(min(a, c), min(g, i)));
        mx += max(mx, max(max(a, c), max(g, i)));
        const float amp = sqrt(saturate(min(mn, 2.0 - mx) / max(mx, 1e-5)));
        const float weight = amp * (-1.0 / lerp(8.0, 5.0, sharpen));
        const float sharpened = saturate(((b + d + f + h) * weight + e) / (1.0 + 4.0 * weight));
        // The slider also blends towards the CAS result, so low values stay
        // subtle: CAS alone is already a moderate sharpen at its lowest setting.
        const float target = Decode(lerp(e, sharpened, sharpen * (1.0 - smoothed)));
        const float gain = target - Decode(e);
        const float lum = dot(color, Luma709);
        // Luminance ratio keeps hue; near black an additive grey step is safer.
        if (lum > 1e-4) color *= clamp((lum + gain) / lum, 0.25, 4.0);
        else color += gain;
    }

    Output[at] = float4(color, source.a);
}
