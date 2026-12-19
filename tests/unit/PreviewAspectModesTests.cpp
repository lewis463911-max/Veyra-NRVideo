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

    // Comfort adaptive-ultrawide curve.
    PreviewView comfort;
    comfort.mode = PreviewView::kAdaptiveWideMode;
    comfort.adaptiveProfile = PreviewView::kAdaptiveComfort;
    comfort.adaptiveCentre = 25;
    {
        const auto curve = comfort.comfortCurve(cw, ch, iw, ih);
        check(curve.active() && near(curve.k, 4.0f / 3, 1e-4f), "comfort k = 64:27 / 16:9");
        check(comfort.adaptiveWidthRatio(cw, ch, iw, ih) == 1.0f, "comfort does not use the classic ratio");
        check(near(curve.source(0), 0, 1e-5f) && near(curve.source(1), 1, 1e-5f), "comfort keeps both picture edges on the screen edges");
        float worst = 0, prev = -1; bool monotonic = true;
        for (int i = 0; i <= 2000; ++i) {
            const float u = i / 2000.0f, s = curve.source(u);
            worst = std::max(worst, std::abs(curve.screen(s) - u));
            if (s < prev) monotonic = false;
            prev = s;
        }
        check(worst < 1e-5f, "comfort screen<->source maps are exact inverses");
        check(monotonic, "comfort map is monotonic");
        // Exact 1:1 inside the centre: one screen pixel = one source pixel at the fitted height.
        const float du = 1.0f / cw, s0 = curve.source(.5f), s1 = curve.source(.5f + du);
        check(near((s1 - s0) * iw, du * cw * curve.k * (iw / cw), 1e-3f) && near(curve.stretch(.5f), 1, 1e-6f), "centre is exactly 1:1");
        const float edge = curve.c * .5f;   // centre zone half-width in u
        check(near(curve.stretch(curve.source(.5f + edge * .99f)), 1, 1e-6f), "whole centre zone is unstretched");
        check(near(curve.stretch(curve.source(.5f + edge + 1e-3f)), 1, 2e-3f), "stretch starts smoothly (no seam)");
        check(near(curve.stretch(1), curve.maxStretch(), 1e-4f), "edge stretch equals the reported maximum");
        PreviewView none = comfort; none.adaptiveCentre = 0;
        check(none.comfortCurve(cw, ch, iw, ih).maxStretch() < 2.001f, "comfort with no centre zone is gentler than classic at the edge (2.0x vs 2.2x)");
    }
    {
        comfort.adaptiveZoom = 10;
        const auto [zw, zh] = comfort.renderedSize(cw, ch, iw, ih);
        check(near(zw, cw) && near(zh, ch * 1.1f), "comfort zoom trims top/bottom only");
        const auto curve = comfort.comfortCurve(cw, ch, iw, ih);
        PreviewView unzoomed = comfort; unzoomed.adaptiveZoom = 0;
        check(curve.maxStretch() < unzoomed.comfortCurve(cw, ch, iw, ih).maxStretch(), "comfort zoom lowers the side stretch");
        const auto [u, v] = comfort.sourcePoint(cw / 2, ch / 2, cw, ch, iw, ih);
        check(near(u, .5f, 1e-5f) && near(v, .5f, 1e-5f), "comfort hit test centre");
        const auto [x, y] = comfort.displayPoint(1, .5f, cw, ch, iw, ih);
        check(near(x, cw, .05f) && near(y, ch / 2), "comfort right picture edge on the right screen edge");
        const auto [sx, sy] = comfort.sourcePoint(1000, 300, cw, ch, iw, ih);
        const auto [bx, by] = comfort.displayPoint(sx, sy, cw, ch, iw, ih);
        check(near(bx, 1000, .05f) && near(by, 300, .05f), "comfort hit test round trip");
    }
    {
        PreviewView narrow = comfort;
        check(!narrow.comfortCurve(1920, 1080, iw, ih).active(), "comfort is inactive on a 16:9 window");
    }

    // Ambient edges' real-scenery history (边缘画面延展): opt-in, clamped, and only
    // where there are side bars on a native, unrotated picture.
    {
        PreviewView view;
        view.mode = PreviewView::kAmbientEdgesMode;
        check(!view.edgeHistory, "scenery history is off by default");
        check(view.edgeHistoryStrength == 100, "scenery history strength defaults to 100%");
        check(view.edgeHistoryBarExtent(cw, ch, iw, ih) == 0.0f, "no history work while the option is off");
        view.edgeHistory = true;
        check(near(view.edgeHistoryBarExtent(cw, ch, iw, ih), (cw / 3840.0f - 1) * .5f, 1e-5f),
              "each bar reaches 1/6 of the picture width past it on 5120x2160");
        check(view.edgeHistoryBarExtent(1920, 1080, iw, ih) == 0.0f, "no bars on a 16:9 window, no history");
        check(view.edgeHistoryBarExtent(3844, 2160, iw, ih) == 0.0f, "bars under 4 px each are left to the glow");
        PreviewView shifted = view;
        shifted.centerX = .55f;
        check(near(shifted.edgeHistoryBarExtent(cw, ch, iw, ih), view.edgeHistoryBarExtent(cw, ch, iw, ih) + .05f, 1e-5f),
              "a panned picture widens the reach like the glow's");
        PreviewView rotated = view;
        rotated.rotateClockwise();
        check(rotated.edgeHistoryBarExtent(cw, ch, iw, ih) == 0.0f, "rotated presentation keeps the plain glow");
        PreviewView other = view;
        other.mode = PreviewView::kBalancedFillMode;
        check(other.edgeHistoryBarExtent(cw, ch, iw, ih) == 0.0f, "history belongs to ambient edges only");
        const auto [hw, hh] = view.renderedSize(cw, ch, iw, ih);
        check(near(hw, aw) && near(hh, ah), "history does not change the fitted geometry");
        check(PreviewView::clampEdgeHistoryStrength(0) == PreviewView::kEdgeHistoryStrengthMin &&
              PreviewView::clampEdgeHistoryStrength(250) == 100 && PreviewView::clampEdgeHistoryStrength(55) == 55,
              "history strength clamps to 10..100%");
        PreviewView a = view, b = view;
        b.edgeHistoryStrength = 50;
        check(!(a == b), "a strength change is a view change (the presenter re-blits)");
    }

    std::printf("%s\n", failures ? "FAILED" : "ALL PASS");
    return failures ? 1 : 0;
}
