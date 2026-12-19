// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by the SourceDeflicker* passes ("画面防闪烁"). Flicker is measured and averaged in a
// perceptual signal of the linear working RGB (SDR: 1 = white; HDR: scRGB, 1 = 80 cd/m2):
// SDR takes the square root, as the original LxDeflicker does; HDR takes a per-channel ST.2084
// PQ curve. Both keep the sign, so colours outside BT.709 (negative scRGB components) survive.
// The frame history holds this signal in R10G10B10A2_UNORM: HDR over [-1, 1] (all of PQ,
// 10000 cd/m2), SDR over [-1.25, 1.25] (linear values up to about 1.56).
float3 DeflickerPq(float3 v) {
    const float3 y = pow(saturate(abs(v) * 0.008), 2610.0 / 16384.0);
    return sign(v) * pow((3424.0 / 4096.0 + (2413.0 / 128.0) * y) / (1.0 + (2392.0 / 128.0) * y), 2523.0 / 32.0);
}
float3 DeflickerPqInverse(float3 s) {
    const float3 p = pow(saturate(abs(s)), 32.0 / 2523.0);
    return sign(s) * 125.0 * pow(max(p - 3424.0 / 4096.0, 0.0) / max(2413.0 / 128.0 - (2392.0 / 128.0) * p, 1e-6), 16384.0 / 2610.0);
}
float3 DeflickerSignal(float3 v, bool hdr) { return hdr ? DeflickerPq(v) : sign(v) * sqrt(abs(v)); }
float3 DeflickerLinear(float3 s, bool hdr) { return hdr ? DeflickerPqInverse(s) : sign(s) * s * s; }
float DeflickerSpan(bool hdr) { return hdr ? 1.0 : 1.25; }
float3 DeflickerPack(float3 s, bool hdr) { return saturate(s / (2.0 * DeflickerSpan(hdr)) + 0.5); }
float3 DeflickerUnpack(float3 u, bool hdr) { return (u - 0.5) * (2.0 * DeflickerSpan(hdr)); }
