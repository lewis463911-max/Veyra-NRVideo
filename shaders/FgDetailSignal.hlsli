// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by the FgDetail* passes ("补帧细节匹配"). Detail is measured and changed in a
// perceptual signal: sRGB (outputMode 0) and ST.2084 PQ (outputMode 2) output frames already
// are one; scRGB (outputMode 1, linear, 1 = 80 cd/m2) is taken through a per-channel,
// sign-preserving PQ curve without a gamut change, so the round trip is exact and colours
// outside BT.709 / BT.2020 are kept.
float3 FgDetailPq(float3 v) {
    const float3 y=pow(saturate(abs(v)*0.008),2610.0/16384.0);
    return sign(v)*pow((3424.0/4096.0+(2413.0/128.0)*y)/(1.0+(2392.0/128.0)*y),2523.0/32.0);
}
float3 FgDetailPqInverse(float3 s) {
    const float3 p=pow(saturate(abs(s)),32.0/2523.0);
    return sign(s)*125.0*pow(max(p-3424.0/4096.0,0.0)/max(2413.0/128.0-(2392.0/128.0)*p,1e-6),16384.0/2610.0);
}
float3 FgDetailToSignal(float3 v, uint outputMode) { return outputMode==1u ? FgDetailPq(v) : v; }
float3 FgDetailFromSignal(float3 s, uint outputMode) { return outputMode==1u ? FgDetailPqInverse(s) : s; }
