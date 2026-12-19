// Ultrawide aspect modes without spatial warping (include/veyra/engine/PreviewView.h):
// ambient edges keeps the fitted geometry, balanced fill splits the gap between
// one uniform stretch and a vertical crop.
#include "veyra/engine/PreviewView.h"

#include <cmath>
#include <cstdio>

using veyra::engine::PreviewView;

namespace {
int failures = 0;
void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}
bool near(float a, float b, float tol = .5f) { return std::abs(a - b) <= tol; }
} // namespace

int main() {
    constexpr float cw = 5120, ch = 2160, iw = 3840, ih = 2160;
    PreviewView fit;
    const auto [fw, fh] = fit.renderedSize(cw, ch, iw, ih);

    PreviewView ambient;
    ambient.mode = PreviewView::kAmbientEdgesMode;
    const auto [aw, ah] = ambient.renderedSize(cw, ch, iw, ih);
    check(near(aw, fw) && near(ah, fh), "ambient edges keeps the fit geometry");
    check(near(aw, 3840) && near(ah, 2160), "ambient edges leaves 16:9 at 3840x2160 on 5120x2160");
    check(ambient.adaptiveWidthRatio(cw, ch, iw, ih) == 1.0f, "ambient edges applies no width remap");

    PreviewView balanced;
    balanced.mode = PreviewView::kBalancedFillMode;
    const auto [bw, bh] = balanced.renderedSize(cw, ch, iw, ih);
    const float k = (cw / ch) / (iw / ih);
    check(near(bw, cw), "balanced fill always fills the width");
    check(near(bh, ch * std::sqrt(k)), "50% splits the gap evenly between stretch and crop");
    const float stretch = (bw / iw) / (bh / ih);
    check(near(stretch, std::sqrt(k), .001f), "uniform stretch is sqrt(k) at 50%");
    check(balanced.adaptiveWidthRatio(cw, ch, iw, ih) == 1.0f, "balanced fill applies no width remap");

    balanced.balancedStretch = 0;
    auto [cw0, ch0] = balanced.renderedSize(cw, ch, iw, ih);
    check(near(cw0 / ch0, iw / ih, .001f), "0% is a pure crop (picture keeps 16:9)");
    balanced.balancedStretch = 100;
    auto [cw1, ch1] = balanced.renderedSize(cw, ch, iw, ih);
    check(near(cw1, cw) && near(ch1, ch), "100% is a pure stretch to the window");

    balanced.balancedStretch = 50;
    const auto [nw, nh] = balanced.renderedSize(1920, 1080, iw, ih);
    check(near(nw, 1920) && near(nh, 1080), "a 16:9 window is unchanged");
    const auto [tw, th] = balanced.renderedSize(1080, 1920, iw, ih);
    const auto [tfw, tfh] = fit.renderedSize(1080, 1920, iw, ih);
    check(near(tw, tfw) && near(th, tfh), "a window narrower than the picture falls back to fit");

    balanced.zoom = 1.2f;
    const auto [zw, zh] = balanced.renderedSize(cw, ch, iw, ih);
    check(near(zw, bw * 1.2f, 1) && near(zh, bh * 1.2f, 1), "user zoom scales balanced fill");

    // Hit tests map through the same uniform transform (centre maps to centre).
    balanced.zoom = 1;
    const auto [u, v] = balanced.sourcePoint(cw / 2, ch / 2, cw, ch, iw, ih);
    check(near(u, .5f, 1e-4f) && near(v, .5f, 1e-4f), "centre of the screen is the centre of the picture");
    const auto [x, y] = balanced.displayPoint(1, .5f, cw, ch, iw, ih);
    check(near(x, cw) && near(y, ch / 2), "right picture edge lands on the right screen edge");

    std::printf("%s\n", failures ? "FAILED" : "ALL PASS");
    return failures ? 1 : 0;
}
