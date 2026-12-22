// Vignette removal learner (pipeline/VignetteEstimator.h). Synthetic play:
// a textured, wrap-around world seen through a moving camera, a known
// vignette multiplied in, encoded to the 8-bit luma codes the graph samples.
#include "veyra/pipeline/VignetteEstimator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <future>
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

// Darkening the game lays over the top and bottom, as a function of height.
double bands(double depth, double v) {
    const double t = std::clamp((std::abs(v) - 0.35) / 0.65, 0.0, 1.0);
    return 1.0 - depth * t * t;
}

struct Scene {
    double depth = 0.45;        // of the game's bands at the screen edge
    bool pq = true;             // HDR10 codes, else SDR
    bool minimap = true;        // fixed, lower left
    bool car = false;           // dark car in the middle of every frame
    double road = 0;            // how much darker the bottom of every frame is
    int bandsUntil = 1 << 30;   // frame at which the bands go away
};
struct Result { double edge, middle, trueEdge, trueMiddle, agreement; bool ready; };

Result play(const Scene& scene, int frames, unsigned seed) {
    const auto world = makeWorld(seed);
    std::mt19937 rng(seed * 7 + 1);
    std::normal_distribution<double> n(0, 1);
    VignetteEstimator e;
    constexpr unsigned W = VignetteEstimator::kWidth, H = VignetteEstimator::kHeight;
    std::vector<uint8_t> codes(W * H);
    double x = 100, y = 60, vx = 2, vy = 0.5, exposure = 0, carX = 0, carY = 0;
    for (int f = 0; f < frames; ++f) {
        vx = std::clamp(vx + 0.3 * n(rng), -6.0, 6.0);
        vy = std::clamp(vy + 0.15 * n(rng), -3.0, 3.0);
        x += vx; y += vy;
        exposure = std::clamp(exposure + 0.01 * n(rng), -0.7, 0.7);
        carX = std::clamp(carX + 0.01 * n(rng), -0.15, 0.15);
        carY = std::clamp(carY + 0.01 * n(rng), -0.1, 0.1);
        for (unsigned j = 0; j < H; ++j)
            for (unsigned i = 0; i < W; ++i) {
                const double u = double(i) / W * 2 - 1, v = double(j) / H * 2 - 1;
                // The camera sees 256x144 world texels through the 64x36 grid.
                int wx = int(std::floor(x + i * 4.0)), wy = int(std::floor(y + j * 4.0));
                wx = ((wx % kWorld) + kWorld) % kWorld; wy = ((wy % kWorld) + kWorld) % kWorld;
                const bool hud = scene.minimap && i >= 2 && i < 12 && j >= 28 && j < 35;
                double logL = world[wy * kWorld + wx] + exposure;
                if (scene.car) {
                    const double cu = (u - carX) / 0.45, cv = (v - carY) / 0.5;
                    logL -= 1.0 * std::exp(-(cu * cu + cv * cv));
                }
                if (v > 0) logL -= scene.road * v;
                if (hud) logL = 0.3 * std::sin(i * 1.7 + j * 0.9);
                const double gain = hud ? 1.0 : bands(f < scene.bandsUntil ? scene.depth : 0.0, v);
                double code;
                if (scene.pq) code = 64.0 + 876.0 * pqEncode(100.0 * std::exp(logL) * gain);   // 10-bit limited
                else code = 64.0 + 876.0 * std::pow(std::clamp(0.35 * std::exp(logL) * gain, 0.0, 1.0), 1.0 / 2.4);
                codes[j * W + i] = uint8_t(std::clamp(std::lround(code / 4.0), 0L, 255L));
            }
        e.observe(codes.data(), scene.pq ? VignetteEstimator::Transfer::Pq : VignetteEstimator::Transfer::Sdr, true);
    }
    const double depth = frames <= scene.bandsUntil ? scene.depth : 0.0;
    return {std::exp(e.logGain(-1.0)), std::exp(e.logGain(0.7)), bands(depth, -1.0), bands(depth, 0.7), e.agreement(), e.ready()};
}

void report(const char* name, const Result& r) {
    std::printf("  %s: edge %.3f (true %.3f) at 0.7 %.3f (true %.3f) agreement %.2f ready=%d\n",
                name, r.edge, r.trueEdge, r.middle, r.trueMiddle, r.agreement, r.ready);
}
// Within `share` of the true darkening, in log terms.
bool close(double estimate, double truth, double share) {
    return std::abs(std::log(estimate) - std::log(truth)) <= share * std::abs(std::log(truth)) + 0.02;
}
} // namespace

int main() {
    // The scenes are independent, so they run side by side.
    auto start = [](Scene s, int frames, unsigned seed) { return std::async(std::launch::async, play, s, frames, seed); };
    auto hdr = start({}, 3000, 3);
    auto sdr = start({.pq = false}, 3000, 9);
    auto car = start({.car = true}, 3000, 5);
    auto none = start({.depth = 0}, 3000, 11);
    auto carOnly = start({.depth = 0, .car = true}, 3000, 13);
    auto roadOnly = start({.depth = 0, .road = 0.8}, 3000, 15);
    auto gone = start({.bandsUntil = 2000}, 5000, 17);
    {
        const auto r = hdr.get(); report("bands, HDR, minimap", r);
        check(r.ready, "bands: estimator becomes ready");
        check(close(r.edge, r.trueEdge, 0.35), "bands: edge within 35% of the true darkening");
    }
    {
        const auto r = sdr.get(); report("bands, SDR", r);
        check(close(r.edge, r.trueEdge, 0.35), "SDR: edge within 35% of the true darkening");
    }
    {
        const auto r = car.get(); report("bands, car in the middle", r);
        check(close(r.edge, r.trueEdge, 0.5), "bands are still found with a dark car in the middle of every frame");
    }
    {
        const auto r = none.get(); report("no bands", r);
        check(r.edge > 0.92, "no bands: the picture stays as it is");
    }
    {
        const auto r = carOnly.get(); report("no bands, car in the middle", r);
        check(r.edge > 0.92, "a dark car in the middle is not taken for bands");
    }
    {
        const auto r = roadOnly.get(); report("no bands, dark road", r);
        check(r.edge > 0.85, "a dark road at the bottom alone is not taken for bands");
    }
    {
        const auto r = gone.get(); report("bands gone for 50 s", r);
        check(r.edge > 0.92, "the correction lets go after the bands disappear");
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
