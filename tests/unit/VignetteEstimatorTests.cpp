// Vignette removal learner (pipeline/VignetteEstimator.h). Synthetic play:
// a textured, wrap-around world seen through a moving camera, a known
// vignette multiplied in, encoded to the 8-bit luma codes the graph samples.
#include "veyra/pipeline/VignetteEstimator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using veyra::pipeline::VignetteEstimator;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

constexpr int kWorld = 512;

// Log-luminance world: smooth hills, mid-scale texture and hard-edged blocks
// (buildings, signs), periodic so every screen point sees the same mix.
std::vector<double> makeWorld(unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> phase(0, 6.2831853), amp(0.1, 0.6);
    std::vector<double> w(kWorld * kWorld, 0.0);
    for (int k = 0; k < 24; ++k) {
        const int fx = 1 + int(rng() % 24), fy = 1 + int(rng() % 24);
        const double a = amp(rng) / (1.0 + 0.1 * (fx + fy)), p = phase(rng);
        for (int y = 0; y < kWorld; ++y)
            for (int x = 0; x < kWorld; ++x) w[y * kWorld + x] += a * std::sin(6.2831853 * (fx * x + fy * y) / kWorld + p);
    }
    for (int b = 0; b < 160; ++b) {
        const int x0 = int(rng() % kWorld), y0 = int(rng() % kWorld), sx = 4 + int(rng() % 40), sy = 4 + int(rng() % 40);
        const double level = (int(rng() % 2) ? 1.0 : -1.0) * amp(rng);
        for (int y = 0; y < sy; ++y)
            for (int x = 0; x < sx; ++x) w[((y0 + y) % kWorld) * kWorld + (x0 + x) % kWorld] += level;
    }
    return w;
}

double pqEncode(double nits) {
    const double y = std::pow(std::clamp(nits / 10000.0, 0.0, 1.0), 0.1593017578125);
    return std::pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
}

enum class Shape { None, Round, Wide };
double vignette(Shape shape, double u, double v) {
    if (shape == Shape::None) return 1.0;
    if (shape == Shape::Round) {
        const double r = std::sqrt(u * u + v * v);
        const double t = std::clamp((r - 0.3) / 0.9, 0.0, 1.0);
        return 1.0 - 0.45 * t * t;
    }
    const double r = std::sqrt(u * u * (16.0 / 9.0) * (16.0 / 9.0) + v * v) / (16.0 / 9.0);
    return std::exp(-0.5 * r * r * r);
}

struct Result { double side, top, corner, trueSide, trueTop, trueCorner; bool ready; };

Result play(Shape shape, bool pq, bool hud, int frames, unsigned seed) {
    const auto world = makeWorld(seed);
    std::mt19937 rng(seed * 7 + 1);
    std::normal_distribution<double> n(0, 1);
    VignetteEstimator e;
    std::vector<uint8_t> codes(VignetteEstimator::kWidth * VignetteEstimator::kHeight);
    double x = 100, y = 60, vx = 2, vy = 0.5, exposure = 0;
    for (int f = 0; f < frames; ++f) {
        vx = std::clamp(vx + 0.3 * n(rng), -6.0, 6.0);
        vy = std::clamp(vy + 0.15 * n(rng), -3.0, 3.0);
        x += vx; y += vy;
        exposure = std::clamp(exposure + 0.01 * n(rng), -0.7, 0.7);
        for (unsigned j = 0; j < VignetteEstimator::kHeight; ++j)
            for (unsigned i = 0; i < VignetteEstimator::kWidth; ++i) {
                const double u = double(i) / VignetteEstimator::kWidth * 2 - 1, v = double(j) / VignetteEstimator::kHeight * 2 - 1;
                // The camera sees 256x144 world texels through the 64x36 grid.
                int wx = int(std::floor(x + i * 4.0)), wy = int(std::floor(y + j * 4.0));
                wx = ((wx % kWorld) + kWorld) % kWorld; wy = ((wy % kWorld) + kWorld) % kWorld;
                double logL = world[wy * kWorld + wx] + exposure;
                // Fixed minimap in the lower left: never moves.
                if (hud && i >= 2 && i < 12 && j >= 28 && j < 35) logL = 0.3 * std::sin(i * 1.7 + j * 0.9);
                const double gain = (hud && i >= 2 && i < 12 && j >= 28 && j < 35) ? 1.0 : vignette(shape, u, v);
                double code;
                if (pq) code = 64.0 + 876.0 * pqEncode(100.0 * std::exp(logL) * gain);   // 10-bit limited
                else code = 64.0 + 876.0 * std::pow(std::clamp(0.35 * std::exp(logL) * gain, 0.0, 1.0), 1.0 / 2.4);
                codes[j * VignetteEstimator::kWidth + i] = uint8_t(std::clamp(std::lround(code / 4.0), 0L, 255L));
            }
        e.observe(codes.data(), pq ? VignetteEstimator::Transfer::Pq : VignetteEstimator::Transfer::Sdr, true);
    }
    const double xe = -1.0, ye = -1.0;   // outermost samples (left and top edge)
    return {std::exp(e.logGain(xe, 0)), std::exp(e.logGain(0, ye)), std::exp(e.logGain(xe, ye)),
            vignette(shape, xe, 0), vignette(shape, 0, ye), vignette(shape, xe, ye), e.ready()};
}

void report(const char* name, const Result& r) {
    std::printf("  %s: side %.3f (true %.3f) top %.3f (true %.3f) corner %.3f (true %.3f) ready=%d\n",
                name, r.side, r.trueSide, r.top, r.trueTop, r.corner, r.trueCorner, r.ready);
}
// Within `share` of the true darkening, in log terms.
bool close(double estimate, double truth, double share) {
    return std::abs(std::log(estimate) - std::log(truth)) <= share * std::abs(std::log(truth)) + 0.02;
}
} // namespace

int main() {
    {
        const auto r = play(Shape::Round, true, true, 6000, 3);
        report("round, HDR, minimap", r);
        check(r.ready, "round vignette: estimator becomes ready");
        check(close(r.side, r.trueSide, 0.35) && close(r.top, r.trueTop, 0.35), "round vignette: edges within 35% of the true darkening");
        check(r.corner < 0.85, "round vignette: corners are found dark");
    }
    {
        const auto r = play(Shape::Wide, true, true, 6000, 5);
        report("wide, HDR, minimap", r);
        check(close(r.side, r.trueSide, 0.35), "wide vignette: left/right within 35% of the true darkening");
        check(r.top > r.side, "wide vignette: top/bottom less dark than the sides");
    }
    {
        const auto r = play(Shape::Round, false, false, 6000, 9);
        report("round, SDR", r);
        check(close(r.side, r.trueSide, 0.35) && close(r.top, r.trueTop, 0.35), "SDR: edges within 35% of the true darkening");
    }
    {
        const auto r = play(Shape::None, true, true, 6000, 11);
        report("no vignette, HDR, minimap", r);
        check(r.side > 0.95 && r.top > 0.95 && r.corner > 0.93, "no vignette: nothing is brightened (static minimap ignored)");
    }
    {
        VignetteEstimator e;
        std::vector<uint8_t> still(VignetteEstimator::kWidth * VignetteEstimator::kHeight);
        for (unsigned i = 0; i < still.size(); ++i) still[i] = uint8_t(60 + (i * 37) % 120);
        for (int f = 0; f < 4000; ++f) e.observe(still.data(), VignetteEstimator::Transfer::Pq, true);
        check(!e.ready() && e.lastPairs() == 0, "still picture: every point is static, nothing is learned");
    }
    std::printf("%s\n", failures ? "FAILED" : "ALL PASSED");
    return failures ? 1 : 0;
}
