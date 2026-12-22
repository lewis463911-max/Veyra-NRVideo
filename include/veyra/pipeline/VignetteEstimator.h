#pragma once
// Learns the dark bands a game lays over the top and bottom of the screen, so
// the clean-up node can divide them back out (VideoCleanup.hlsl).
//
// Such a band is a darkening that the game multiplies into the picture:
//     I(x, y, t) = R(x, y, t) * g(y)
// so in log luminance it is an offset, log g, added to a scene that keeps
// changing. The scene's brightness differences between vertical neighbours
// average out over camera movement, the band's do not. The estimator fits
//     log g = c1 y^2 + c2 y^4 + c3 y^6,   c1, c2, c3 <= 0,   y in [-1, 1]
// to the differences between vertically adjacent points of the graph's 64x36
// CPU luma sample (the one RangeGuard and the scene detector already read), so
// it costs no GPU work, no readback and no frame of delay.
//
// The scene does not average out completely, which decides the model:
//  - Only y. A first version also fitted x and corners. In real play the dark
//    car and road in the middle of every frame looked like brighter sides, and
//    it brightened the left and right edges by up to 3.3x (GTA, 2026-12-22).
//  - No positive coefficient, so the gain can only fall towards the edge: the
//    fit cannot invent a bright or dark ring part of the way out.
//  - Both halves must agree. The top and the bottom are also fitted alone, and
//    the correction is scaled down to the weaker one: darkening at one edge
//    only is a dark road or a dark sky.
//
// Samples that would bias the fit are left out:
//  - static points (HUD, minimap, letterbox bars): their differences repeat
//    every frame instead of averaging out. A point is static when its log
//    luminance has varied little over the last few seconds.
//  - pairs near the middle row, where the player character or car sits; the
//    band is near 0 there anyway.
//  - near-black and clipped samples, and large steps (object edges), which are
//    scene, not vignette.
// Old evidence fades within seconds of play (kMemoryPairs), because the bands
// come and go with the game's situation.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace veyra::pipeline {

class VignetteEstimator {
public:
    static constexpr unsigned kWidth = 64, kHeight = 36, kTerms = 3;
    enum class Transfer : uint8_t { Sdr = 0, Pq, Hlg };

    // Tunables, exposed for the tests.
    static constexpr double kMemoryPairs = 2.5e5;           // ~4 s of daylight play at 60 fps
    static constexpr double kStatsAlpha = 1.0 / 128.0;      // point variance memory
    static constexpr double kStaticVariance = 0.004;        // log-luma sd < ~0.063
    static constexpr unsigned kWarmupFrames = 128;          // before static points are known
    static constexpr double kMaxStep = 0.35;                // larger steps are edges
    static constexpr double kCentreY2 = 0.16;               // |y| < 0.4: both points skipped
    static constexpr double kReadyWeight = 20000.0;         // pair samples before applying
    static constexpr unsigned kSolveEvery = 30;
    static constexpr double kFollow = 0.15;                 // applied coefficients' step per solve
    static constexpr double kMinLogGain = -1.2;             // never brighten an edge by more than 3.3x

    void reset() { *this = VignetteEstimator{}; }

    // `codes`: 64x36 8-bit luma codes, row major (the graph's lumaSample_).
    void observe(const uint8_t* codes, Transfer transfer, bool limited) {
        if (!codes) return;
        if (transfer != transfer_ || limited != limited_ || !lutReady_) buildLut(transfer, limited);
        std::array<float, kWidth * kHeight> value{};
        std::array<bool, kWidth * kHeight> usable{};
        ++frames_;
        for (unsigned i = 0; i < kWidth * kHeight; ++i) {
            const float v = lut_[codes[i]];
            const bool ok = std::isfinite(v);
            value[i] = v;
            if (ok) {
                mean_[i] = mean_[i] + kStatsAlpha * (v - mean_[i]);
                meanSquare_[i] = meanSquare_[i] + kStatsAlpha * (double(v) * v - meanSquare_[i]);
                seen_[i] = std::min<uint32_t>(seen_[i] + 1, 1u << 30);
            }
            const double variance = meanSquare_[i] - mean_[i] * mean_[i];
            usable[i] = ok && frames_ > kWarmupFrames && seen_[i] > kWarmupFrames && variance >= kStaticVariance;
        }
        unsigned pairs = 0;
        // a is the upper point, b the one below it.
        auto pair = [&](unsigned a, unsigned b, unsigned row) {
            if (!usable[a] || !usable[b]) return;
            const auto& upper = basis_[row];
            const auto& lower = basis_[row + 1];
            if (upper[0] < kCentreY2 && lower[0] < kCentreY2) return;
            const double step = double(value[b]) - double(value[a]);
            std::array<double, kTerms> d{};
            double predicted = 0;
            for (unsigned k = 0; k < kTerms; ++k) { d[k] = lower[k] - upper[k]; predicted += d[k] * solved_[k]; }
            // Edges are rejected around the current estimate, not around 0:
            // a cut at a fixed +-limit would pull every estimate towards no
            // vignette at all.
            if (std::abs(step - predicted) > kMaxStep) return;
            Evidence& half = row + 1 <= kHeight / 2 ? top_ : bottom_;
            for (unsigned r = 0; r < kTerms; ++r) {
                half.rhs[r] += d[r] * step;
                for (unsigned c = 0; c < kTerms; ++c) half.normal[r][c] += d[r] * d[c];
            }
            half.weight += 1.0;
            ++pairs;
        };
        if (frames_ > kWarmupFrames) {
            for (unsigned y = 0; y + 1 < kHeight; ++y)
                for (unsigned x = 0; x < kWidth; ++x) pair(y * kWidth + x, (y + 1) * kWidth + x, y);
        }
        lastPairs_ = pairs;
        // Forget by evidence, not by time: a dark scene with few usable pairs
        // keeps the shape it learned in daylight instead of drifting.
        const double forget = std::max(0.0, 1.0 - double(pairs) / kMemoryPairs);
        top_.scale(forget);
        bottom_.scale(forget);
        if (frames_ % kSolveEvery == 0 && weight() >= kReadyWeight) solve();
    }

    bool ready() const { return ready_; }
    uint64_t frames() const { return frames_; }
    double weight() const { return top_.weight + bottom_.weight; }
    unsigned lastPairs() const { return lastPairs_; }
    // Coefficients of the applied (smoothed) natural-log gain.
    const std::array<float, kTerms>& coefficients() const { return applied_; }
    // Natural log of the learned gain at normalised height y in [-1, 1],
    // limited the way the shader limits it.
    double logGain(double y) const { return std::clamp(evaluate(applied_, y * y), kMinLogGain, 0.0); }
    // The latest unsmoothed fits' natural-log gain at the screen edge, for the log.
    double topEdge() const { return topEdge_; }
    double bottomEdge() const { return bottomEdge_; }
    // Share of the joint fit that is applied: 1 when both halves agree.
    double agreement() const { return agreement_; }

private:
    using Terms = std::array<double, kTerms>;
    struct Evidence {
        std::array<Terms, kTerms> normal{};
        Terms rhs{};
        double weight = 0;
        void scale(double f) {
            for (auto& row : normal) for (auto& v : row) v *= f;
            for (auto& v : rhs) v *= f;
            weight *= f;
        }
    };
    template <class T> static double evaluate(const std::array<T, kTerms>& c, double r) { return r * (c[0] + r * (c[1] + r * c[2])); }

    void buildLut(Transfer transfer, bool limited) {
        transfer_ = transfer; limited_ = limited; lutReady_ = true;
        for (unsigned code = 0; code < 256; ++code) {
            const double black = limited ? 16.0 : 0.0, white = limited ? 235.0 : 255.0;
            const double e = (double(code) - black) / (white - black);
            // Near black the 8-bit step is a large share of the value, and a
            // clipped sample has lost its true level: neither is evidence.
            if (e < 0.10 || e > 0.985) { lut_[code] = NAN; continue; }
            double linear;
            if (transfer == Transfer::Pq) {
                const double p = std::pow(e, 1.0 / 78.84375);
                linear = std::pow(std::max(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p), 1.0 / 0.1593017578125);
            } else if (transfer == Transfer::Hlg) {
                const double a = 0.17883277, b = 0.28466892, c = 0.55991073;
                linear = e <= 0.5 ? e * e / 3.0 : (std::exp((e - c) / a) + b) / 12.0;
            } else {
                linear = std::pow(e, 2.4);
            }
            lut_[code] = linear > 0 ? float(std::log(linear)) : NAN;
        }
        // A different signal is a different picture: start over.
        mean_.fill(0); meanSquare_.fill(0); seen_.fill(0);
        top_ = {}; bottom_ = {}; topEdge_ = bottomEdge_ = 0; agreement_ = 0; frames_ = 0; ready_ = false; applied_.fill(0); solved_.fill(0);
    }

    // Least squares under c <= 0, by trying every set of non-zero terms: with
    // three terms that is seven small systems, and the best valid one is exact.
    static Terms fit(const Evidence& e) {
        Terms best{};
        double bestGain = 0;
        const double trace = e.normal[0][0] + e.normal[1][1] + e.normal[2][2];
        const double ridge = 1e-4 * trace / kTerms + 1e-9;
        for (unsigned set = 1; set < (1u << kTerms); ++set) {
            unsigned index[kTerms], n = 0;
            for (unsigned k = 0; k < kTerms; ++k) if (set >> k & 1) index[n++] = k;
            double m[kTerms][kTerms + 1]{};
            for (unsigned r = 0; r < n; ++r) {
                for (unsigned c = 0; c < n; ++c) m[r][c] = e.normal[index[r]][index[c]] + (r == c ? ridge : 0.0);
                m[r][n] = e.rhs[index[r]];
            }
            bool ok = true;
            // Positive definite, so elimination needs no pivoting.
            for (unsigned p = 0; p < n && ok; ++p) {
                if (!(m[p][p] > 1e-12)) { ok = false; break; }
                for (unsigned r = 0; r < n; ++r) {
                    if (r == p) continue;
                    const double f = m[r][p] / m[p][p];
                    for (unsigned c = p; c <= n; ++c) m[r][c] -= f * m[p][c];
                }
            }
            Terms c{};
            double gain = 0;   // drop in squared error against no vignette
            for (unsigned r = 0; r < n && ok; ++r) {
                const double v = m[r][n] / m[r][r];
                if (!std::isfinite(v) || v > 0) ok = false;
                c[index[r]] = v;
                gain += v * e.rhs[index[r]];
            }
            if (ok && gain > bestGain) { bestGain = gain; best = c; }
        }
        return best;
    }

    void solve() {
        Evidence both = top_;
        for (unsigned r = 0; r < kTerms; ++r) {
            both.rhs[r] += bottom_.rhs[r];
            for (unsigned c = 0; c < kTerms; ++c) both.normal[r][c] += bottom_.normal[r][c];
        }
        solved_ = fit(both);
        topEdge_ = evaluate(fit(top_), 1.0);
        bottomEdge_ = evaluate(fit(bottom_), 1.0);
        const double joint = evaluate(solved_, 1.0);
        agreement_ = joint < -1e-6 ? std::clamp(std::max(topEdge_, bottomEdge_) / joint, 0.0, 1.0) : 0.0;
        const double step = ready_ ? kFollow : 1.0;
        for (unsigned k = 0; k < kTerms; ++k) applied_[k] = float(applied_[k] + step * (agreement_ * solved_[k] - applied_[k]));
        ready_ = true;
    }

    // EnhanceGraph samples row y*H/36, the top of each cell, so a point sits at
    // y/36 of the frame, not at the cell centre.
    static std::array<Terms, kHeight> makeBasis() {
        std::array<Terms, kHeight> b{};
        for (unsigned y = 0; y < kHeight; ++y) {
            const double v = double(y) / kHeight * 2.0 - 1.0, r = v * v;
            b[y] = {r, r * r, r * r * r};
        }
        return b;
    }

    std::array<Terms, kHeight> basis_ = makeBasis();
    std::array<float, 256> lut_{};
    Transfer transfer_ = Transfer::Sdr;
    bool limited_ = true, lutReady_ = false, ready_ = false;
    std::array<double, kWidth * kHeight> mean_{}, meanSquare_{};
    std::array<uint32_t, kWidth * kHeight> seen_{};
    Evidence top_{}, bottom_{};
    std::array<float, kTerms> applied_{};
    Terms solved_{};
    double topEdge_ = 0, bottomEdge_ = 0, agreement_ = 0;
    uint64_t frames_ = 0;
    unsigned lastPairs_ = 0;
};

} // namespace veyra::pipeline
