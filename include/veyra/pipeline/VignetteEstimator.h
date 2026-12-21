#pragma once
// Learns a game's screen-edge vignette while it is played, so the clean-up
// node can divide it back out (VideoCleanup.hlsl).
//
// A vignette is a fixed darkening that the game multiplies into every frame:
//     I(x, y, t) = R(x, y, t) * g(x, y)
// so in log luminance it is a fixed offset, log g, added to a scene that keeps
// changing. Levels alone cannot separate the two (a sky is brighter at the top
// in every frame), but the scene's brightness *differences* between
// neighbouring points average out over minutes of camera movement while the
// vignette's do not. The estimator fits
//     log g = c1 x^2 + c2 y^2 + c3 x^4 + c4 y^4 + c5 x^2 y^2 + c6 x^6 + c7 y^6
// with x, y in [-1, 1]
// to the differences between adjacent points of the graph's 64x36 CPU luma
// sample (the one RangeGuard and the scene detector already read), so it costs
// no GPU work, no readback and no frame of delay. The model is symmetric about
// both screen axes and is 0 at the centre, covers round and screen-shaped
// (elliptical) vignettes, and has nothing to say about a constant offset,
// which differences cannot see.
//
// Samples that would bias the fit are left out:
//  - static points (HUD, minimap, letterbox bars): their differences repeat
//    every frame instead of averaging out. A point is static when its log
//    luminance has varied little over the last few seconds.
//  - pairs near the centre, where the player character or car sits in most
//    frames; the vignette is near 0 there anyway.
//  - near-black and clipped samples, and large steps (object edges), which are
//    scene, not vignette.
// Old evidence fades as about a minute's worth of new evidence arrives, so a
// scene with a different look is followed without the picture pumping.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace veyra::pipeline {

class VignetteEstimator {
public:
    static constexpr unsigned kWidth = 64, kHeight = 36, kTerms = 7;
    enum class Transfer : uint8_t { Sdr = 0, Pq, Hlg };

    // Tunables, exposed for the tests.
    static constexpr double kMemoryPairs = 1.0e6;           // ~1 min of daylight play at 60 fps
    static constexpr double kStatsAlpha = 1.0 / 128.0;      // point variance memory
    static constexpr double kStaticVariance = 0.004;        // log-luma sd < ~0.063
    static constexpr unsigned kWarmupFrames = 128;          // before static points are known
    static constexpr double kMaxStep = 0.35;                // larger steps are edges
    static constexpr double kCentreRadius2 = 0.16;          // r < 0.4: both points skipped
    static constexpr double kReadyWeight = 40000.0;         // pair samples before applying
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
        auto pair = [&](unsigned a, unsigned b) {
            if (!usable[a] || !usable[b]) return;
            if (radius2_[a] < kCentreRadius2 && radius2_[b] < kCentreRadius2) return;
            const double step = double(value[b]) - double(value[a]);
            std::array<double, kTerms> d{};
            double predicted = 0;
            for (unsigned k = 0; k < kTerms; ++k) { d[k] = basis_[b][k] - basis_[a][k]; predicted += d[k] * solved_[k]; }
            // Edges are rejected around the current estimate, not around 0:
            // a cut at a fixed +-limit would pull every estimate towards no
            // vignette at all.
            if (std::abs(step - predicted) > kMaxStep) return;
            for (unsigned r = 0; r < kTerms; ++r) {
                rhs_[r] += d[r] * step;
                for (unsigned c = r; c < kTerms; ++c) normal_[r][c] += d[r] * d[c];
            }
            weight_ += 1.0;
            ++pairs;
        };
        if (frames_ > kWarmupFrames) {
            for (unsigned y = 0; y < kHeight; ++y)
                for (unsigned x = 0; x < kWidth; ++x) {
                    const unsigned i = y * kWidth + x;
                    if (x + 1 < kWidth) pair(i, i + 1);
                    if (y + 1 < kHeight) pair(i, i + kWidth);
                }
        }
        lastPairs_ = pairs;
        // Forget by evidence, not by time: a dark scene with few usable pairs
        // keeps the shape it learned in daylight instead of drifting.
        const double forget = std::max(0.0, 1.0 - double(pairs) / kMemoryPairs);
        for (auto& row : normal_) for (auto& v : row) v *= forget;
        for (auto& v : rhs_) v *= forget;
        weight_ *= forget;
        if (frames_ % kSolveEvery == 0 && weight_ >= kReadyWeight) solve();
    }

    bool ready() const { return ready_; }
    uint64_t frames() const { return frames_; }
    double weight() const { return weight_; }
    unsigned lastPairs() const { return lastPairs_; }
    // Coefficients of the applied (smoothed) natural-log gain.
    const std::array<float, kTerms>& coefficients() const { return applied_; }
    // Natural log of the learned gain at normalised position x, y in [-1, 1],
    // limited the way the shader limits it (only darkening is removed).
    double logGain(double x, double y) const {
        const double q = x * x, r = y * y;
        const double v = applied_[0] * q + applied_[1] * r + applied_[2] * q * q + applied_[3] * r * r + applied_[4] * q * r +
            applied_[5] * q * q * q + applied_[6] * r * r * r;
        return std::clamp(v, kMinLogGain, 0.0);
    }

private:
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
        for (auto& row : normal_) row.fill(0);
        rhs_.fill(0); weight_ = 0; frames_ = 0; ready_ = false; applied_.fill(0); solved_.fill(0);
    }

    void solve() {
        // Symmetric normal equations with a small ridge, Gaussian elimination
        // with partial pivoting on a 7x7 system.
        double m[kTerms][kTerms + 1];
        double trace = 0;
        for (unsigned r = 0; r < kTerms; ++r) trace += normal_[r][r];
        const double ridge = 1e-4 * trace / kTerms + 1e-9;
        for (unsigned r = 0; r < kTerms; ++r) {
            for (unsigned c = 0; c < kTerms; ++c) m[r][c] = r <= c ? normal_[r][c] : normal_[c][r];
            m[r][r] += ridge;
            m[r][kTerms] = rhs_[r];
        }
        for (unsigned col = 0; col < kTerms; ++col) {
            unsigned pivot = col;
            for (unsigned r = col + 1; r < kTerms; ++r) if (std::abs(m[r][col]) > std::abs(m[pivot][col])) pivot = r;
            if (std::abs(m[pivot][col]) < 1e-12) return;
            if (pivot != col) for (unsigned c = 0; c <= kTerms; ++c) std::swap(m[col][c], m[pivot][c]);
            for (unsigned r = 0; r < kTerms; ++r) {
                if (r == col) continue;
                const double f = m[r][col] / m[col][col];
                for (unsigned c = col; c <= kTerms; ++c) m[r][c] -= f * m[col][c];
            }
        }
        std::array<double, kTerms> solved{};
        for (unsigned k = 0; k < kTerms; ++k) {
            solved[k] = m[k][kTerms] / m[k][k];
            if (!std::isfinite(solved[k])) return;
        }
        const double step = ready_ ? kFollow : 1.0;
        for (unsigned k = 0; k < kTerms; ++k) {
            solved_[k] = solved[k];
            applied_[k] = float(applied_[k] + step * (solved[k] - applied_[k]));
        }
        ready_ = true;
    }

    // EnhanceGraph samples pixel (x*W/64, y*H/36), the top-left of each cell,
    // so a point sits at x/64 of the frame, not at the cell centre.
    static double position(unsigned i, unsigned count) { return double(i) / count * 2.0 - 1.0; }
    static std::array<std::array<double, kTerms>, kWidth * kHeight> makeBasis() {
        std::array<std::array<double, kTerms>, kWidth * kHeight> b{};
        for (unsigned y = 0; y < kHeight; ++y)
            for (unsigned x = 0; x < kWidth; ++x) {
                const double u = position(x, kWidth), v = position(y, kHeight);
                const double q = u * u, r = v * v;
                b[y * kWidth + x] = {q, r, q * q, r * r, q * r, q * q * q, r * r * r};
            }
        return b;
    }
    static std::array<double, kWidth * kHeight> makeRadius() {
        std::array<double, kWidth * kHeight> r{};
        for (unsigned y = 0; y < kHeight; ++y)
            for (unsigned x = 0; x < kWidth; ++x) {
                const double u = position(x, kWidth), v = position(y, kHeight);
                r[y * kWidth + x] = u * u + v * v;
            }
        return r;
    }

    std::array<std::array<double, kTerms>, kWidth * kHeight> basis_ = makeBasis();
    std::array<double, kWidth * kHeight> radius2_ = makeRadius();
    std::array<float, 256> lut_{};
    Transfer transfer_ = Transfer::Sdr;
    bool limited_ = true, lutReady_ = false, ready_ = false;
    std::array<double, kWidth * kHeight> mean_{}, meanSquare_{};
    std::array<uint32_t, kWidth * kHeight> seen_{};
    std::array<std::array<double, kTerms>, kTerms> normal_{};
    std::array<double, kTerms> rhs_{};
    std::array<float, kTerms> applied_{};
    std::array<double, kTerms> solved_{};
    double weight_ = 0;
    uint64_t frames_ = 0;
    unsigned lastPairs_ = 0;
};

} // namespace veyra::pipeline
