// Oriented display UV <-> oriented source UV. Keep in sync with PreviewView.
float PresentationRemapWidth(float u, float ratio) {
    const float x = 2 * u - 1;
    const float a = min(abs(x), 1.0);
    return .5 + .5 * x * ratio * rsqrt(1 + (ratio * ratio - 1) * a * a);
}

// Comfort curve (PreviewView::ComfortCurve): exact 1:1 centre |X| <= c, then
// |X| = c + u/k + b u^3 with b = (1-1/k)/(1-kc)^3. Screen u -> source u through
// the stable real root of the cubic (sinh/asinh form; no cancellation as k -> 1).
float PresentationComfortB(float k, float c) {
    const float r = 1 - k * c;
    return (1 - 1 / k) / (r * r * r);
}
float PresentationComfortRemap(float u, float k, float c) {
    if (k <= 1.0001) return u;
    const float X = 2 * u - 1;
    const float ax = abs(X);
    float S;
    if (ax <= c) S = k * ax;
    else {
        const float b = PresentationComfortB(k, c);
        const float q = sqrt(3 * k * b);
        const float x = 1.5 * (ax - c) * k * q;
        S = k * c + 2 / q * sinh(log(x + sqrt(x * x + 1)) / 3);
    }
    return .5 + .5 * (X < 0 ? -S : S);
}
// Local stretch at source u (1 inside the 1:1 centre) and its 0..1 share of the
// edge maximum, which drives the edge calming.
float PresentationComfortStretch(float s, float k, float c) {
    if (k <= 1.0001) return 1;
    const float u = max(0.0, abs(2 * s - 1) - k * c);
    return 1 + 3 * PresentationComfortB(k, c) * k * u * u;
}
