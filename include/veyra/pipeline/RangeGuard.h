#pragma once
// Black-level guard: notices a source whose declared quantisation range does
// not match its own samples, and says which range to decode it with instead.
//
// The usual capture-card fault is a console or PC sending full-range video
// (0-255) while the card or its driver reports limited range (16-235): Veyra
// then crushes everything below code 16 to black and clips the highlights.
// The opposite fault - limited video reported as full - leaves black as a
// grey 16 and white as a dull 235.
//
// Input is the 256-bin histogram of 8-bit luma codes the graph already builds
// from its 64x36 CPU sample for scene and cadence analysis, so the guard adds
// no GPU work, no readback and no frame of delay. A verdict changes the range
// used for the next frame's conversion; it is one-way for the life of a graph
// (a new source or format rebuilds the graph and starts a fresh guard), so the
// picture can never pump between two interpretations.
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace veyra::pipeline {

class RangeGuard {
public:
    enum class Verdict : uint8_t { Declared = 0, Full, Limited };

    // `histogram`: 256 bins of 8-bit luma codes, normalised to a sum of 1.
    // `declaredLimited`: the range the source reports for this frame.
    Verdict observe(const std::vector<double>& histogram, bool declaredLimited) {
        if (verdict_ != Verdict::Declared || histogram.size() != 256) return verdict_;
        if (declaredLimited != declaredLimited_ || !seen_) {
            // The source changed what it reports: earlier evidence no longer applies.
            declaredLimited_ = declaredLimited; seen_ = true; score_ = 0; confirmed_ = false;
        }
        if (confirmed_) return verdict_;
        double below = 0, nearBlack = 0, above = 0, deep = 0;
        for (std::size_t i = 0; i < kDeepBlack; ++i) deep += histogram[i];
        for (std::size_t i = 0; i < kLegalBlack - 2; ++i) below += histogram[i];
        for (std::size_t i = kLegalBlack - 2; i <= kLegalBlack + 4; ++i) nearBlack += histogram[i];
        for (std::size_t i = kLegalWhite + 6; i < 256; ++i) above += histogram[i];
        if (declaredLimited) {
            // Real limited video keeps black at 16: a visible share of codes
            // well below it means the source is really full range.
            score_ = score_ * kFullDecay + (below >= kFullShare ? 1.0 : 0.0);
            if (score_ >= kFullThreshold) verdict_ = Verdict::Full;
        } else {
            // Any true black below the legal floor proves full range for good.
            if (deep >= kDeepShare) { confirmed_ = true; return verdict_; }
            // Limited video read as full: dark scenes bottom out exactly at the
            // legal black and nothing ever passes it in either direction.
            const bool floored = below == 0 && above <= kAboveShare && nearBlack >= kNearBlackShare;
            score_ = floored ? score_ * kLimitedDecay + 1.0 : score_ * kLimitedDecay;
            if (score_ >= kLimitedThreshold) verdict_ = Verdict::Limited;
        }
        return verdict_;
    }
    Verdict verdict() const { return verdict_; }
    double score() const { return score_; }
    bool confirmedDeclared() const { return confirmed_; }

    // Tunables, exposed for the tests.
    static constexpr std::size_t kLegalBlack = 16, kLegalWhite = 235, kDeepBlack = 8;
    static constexpr double kFullShare = 0.02;        // >= 2% of samples below code 14
    static constexpr double kFullDecay = 0.99, kFullThreshold = 15.0;  // ~16 such frames close together
    static constexpr double kDeepShare = 0.005;       // 0.5% of samples below code 8
    static constexpr double kNearBlackShare = 0.03;   // >= 3% of samples within 14..20
    static constexpr double kAboveShare = 0.0;        // nothing above 240
    static constexpr double kLimitedDecay = 0.995, kLimitedThreshold = 120.0; // ~3 s at 60 fps

private:
    Verdict verdict_ = Verdict::Declared;
    bool declaredLimited_ = false, seen_ = false, confirmed_ = false;
    double score_ = 0;
};

} // namespace veyra::pipeline
