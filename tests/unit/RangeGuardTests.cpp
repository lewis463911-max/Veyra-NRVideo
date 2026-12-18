// Black-level guard (include/veyra/pipeline/RangeGuard.h): pure arithmetic on
// the 8-bit luma histogram the graph already builds, checkable without a GPU.
#include "veyra/pipeline/RangeGuard.h"

#include <cstdio>
#include <vector>

using veyra::pipeline::RangeGuard;

namespace {
int failures = 0;
void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}
// Histogram of a frame whose luma codes are spread evenly over [lo, hi], plus
// an optional share of pixels at one extra code.
std::vector<double> frame(int lo, int hi, int extraCode = -1, double extraShare = 0) {
    std::vector<double> h(256, 0.0);
    const double body = 1.0 - extraShare;
    for (int c = lo; c <= hi; ++c) h[c] += body / (hi - lo + 1);
    if (extraCode >= 0) h[extraCode] += extraShare;
    return h;
}
RangeGuard::Verdict feed(RangeGuard& g, const std::vector<double>& h, bool limited, int frames) {
    RangeGuard::Verdict v = g.verdict();
    for (int i = 0; i < frames; ++i) v = g.observe(h, limited);
    return v;
}
} // namespace

int main() {
    {
        RangeGuard g;
        // Full-range game reported as limited: dark scene with real blacks at 0-10.
        const auto dark = frame(0, 120);
        check(feed(g, dark, true, 10) == RangeGuard::Verdict::Declared, "full as limited: no verdict on a short burst");
        check(feed(g, dark, true, 20) == RangeGuard::Verdict::Full, "full as limited: sustained sub-16 blacks switch to full");
        check(feed(g, frame(16, 235), true, 600) == RangeGuard::Verdict::Full, "verdicts are one-way for the life of the graph");
    }
    {
        RangeGuard g;
        // True limited video: black floors at 16, a few codes of noise below.
        check(feed(g, frame(15, 235), true, 3600) == RangeGuard::Verdict::Declared, "limited video with near-black noise stays limited");
        // A single dark flash below 14 (1 frame in 60) is not enough.
        for (int i = 0; i < 60; ++i) {
            g.observe(frame(0, 60), true);
            feed(g, frame(16, 235), true, 59);
        }
        check(g.verdict() == RangeGuard::Verdict::Declared, "isolated sub-black frames do not flip a limited source");
    }
    {
        RangeGuard g;
        // Limited console output reported as full: dark scene sits on code 16, whites stop at 235.
        const auto floored = frame(16, 200, 16, 0.10);
        check(feed(g, floored, false, 60) == RangeGuard::Verdict::Declared, "limited as full: one second is not enough");
        check(feed(g, floored, false, 240) == RangeGuard::Verdict::Limited, "limited as full: a few seconds floored at 16 switch to limited");
    }
    {
        RangeGuard g;
        // Full-range source with true black: confirmed, never switched later.
        check(feed(g, frame(0, 255), false, 5) == RangeGuard::Verdict::Declared && g.confirmedDeclared(),
              "full source showing code 0-7 is confirmed as full");
        check(feed(g, frame(16, 200, 16, 0.10), false, 3600) == RangeGuard::Verdict::Declared,
              "a confirmed full source never switches to limited");
    }
    {
        RangeGuard g;
        // Full source with a dim scene that never reaches black: no near-black mass, no switch.
        check(feed(g, frame(40, 200), false, 3600) == RangeGuard::Verdict::Declared, "dim full-range scene without near-black stays full");
        // Bright highlights above 240 rule out limited video.
        check(feed(g, frame(16, 250, 16, 0.10), false, 3600) == RangeGuard::Verdict::Declared, "highlights above 240 keep a full source full");
    }
    {
        RangeGuard g;
        // Declared range flips (driver renegotiation): evidence restarts.
        feed(g, frame(0, 120), true, 12);
        check(feed(g, frame(0, 120), false, 1) == RangeGuard::Verdict::Declared && g.confirmedDeclared(),
              "a changed declaration discards the earlier evidence");
        check(g.observe(std::vector<double>(10, 0.1), true) == RangeGuard::Verdict::Declared, "a malformed histogram is ignored");
    }
    std::printf("range guard: %d FAILURES\n", failures);
    return failures ? 1 : 0;
}
