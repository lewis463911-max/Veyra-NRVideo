// WASAPI capture packet clock (include/veyra/source/WasapiPacketClock.h):
// drivers that report a per-packet buffer offset instead of a running device
// position (Elgato 4K Pro, field log 2026-12-19: positions only ever 0 / 480,
// ~60 audio resets per second) must not reset the audio on every packet.
#include "veyra/source/WasapiPacketClock.h"

#include <cmath>
#include <cstdio>

using veyra::source::WasapiPacketClock;

namespace {
int failures = 0;
void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}
struct Run { unsigned resets = 0, backwards = 0; double maxErrorMs = 0; };
// 48 kHz, 480-frame (10 ms) packets. `position(i)` is what the driver reports.
template<class Position, class Qpc>
Run replay(WasapiPacketClock& clock, int packets, Position position, Qpc qpcMs, double pauseAt = -1) {
    Run run;
    clock.reset(48000, 0);
    double previous = 0, pause = 0;
    for (int i = 0; i < packets; ++i) {
        if (i == pauseAt) pause = 300.0;
        const double actual = 1000.0 + 10.0 * i + pause;
        const double arrival = actual + 3.0 + 0.2 * (i % 5);
        const auto s = clock.stamp(position(i), uint64_t(std::llround(qpcMs(i, actual) * 10000)), 480, i == 0, false, arrival);
        run.resets += s.discontinuity;
        if (i > 0 && s.ptsMs <= previous) ++run.backwards;
        if (i > 0 && i != pauseAt) run.maxErrorMs = std::max(run.maxErrorMs, std::abs((s.ptsMs - previous) - 10.0));
        previous = s.ptsMs;
    }
    return run;
}
} // namespace

int main() {
    WasapiPacketClock clock;
    // Pattern seen in the field: offsets inside a two-packet buffer, 0 most often.
    auto elgato = [](int i) -> uint64_t { return (i % 8 == 1 || i % 8 == 4 || i % 8 == 6) ? 480 : 0; };
    auto goodQpc = [](int, double actual) { return actual; };
    auto futureQpc = [](int i, double actual) { return actual + (i % 2 ? 40.0 : 0.0); };

    auto a = replay(clock, 6000, elgato, goodQpc);
    std::printf("elgato goodQpc resets=%u backwards=%u maxStepErrorMs=%.4f latched=%d\n", a.resets, a.backwards, a.maxErrorMs, int(clock.positionPerPacket()));
    check(clock.positionPerPacket(), "per-packet position is detected");
    check(a.resets <= 3, "only the first packets before detection reset (was every jump)");
    check(a.backwards == 0 && a.maxErrorMs < 0.1, "timestamps stay continuous at 10 ms per packet");

    auto b = replay(clock, 6000, elgato, futureQpc);
    std::printf("elgato noisyQpc resets=%u backwards=%u maxStepErrorMs=%.4f\n", b.resets, b.backwards, b.maxErrorMs);
    check(b.resets <= 3 && b.backwards == 0, "noisy driver QPC does not bring the resets back");

    auto c = replay(clock, 600, elgato, goodQpc, 300);
    check(c.resets >= 1 && c.resets <= 4, "a real 300 ms host pause still starts a new epoch");

    auto forward = [](int i) -> uint64_t { return i < 100 ? (i % 2 ? 480 : 0) : 100000; };
    auto d = replay(clock, 102, forward, goodQpc);
    check(d.resets >= 4, "a forward position jump is still lost PCM");

    // Regular device: running position, one restart creates an epoch (unchanged).
    WasapiPacketClock regular;
    regular.reset(48000, 0);
    regular.stamp(0, 10000000, 480, false, false, 1010);
    regular.stamp(480, 10100000, 480, false, false, 1020);
    check(regular.stamp(0, 10200000, 480, false, false, 1030).discontinuity, "a single position restart still creates an epoch");
    check(!regular.positionPerPacket(), "one restart does not latch per-packet mode");
    auto running = [](int i) -> uint64_t { return uint64_t(i) * 480; };
    auto e = replay(regular, 3000, running, goodQpc);
    check(e.resets == 1 && e.backwards == 0, "a running position keeps one epoch");

    WasapiPacketClock loopback(WasapiPacketClock::Input::Loopback);
    auto f = replay(loopback, 50, elgato, goodQpc);
    check(f.resets > 3 && !loopback.positionPerPacket(), "loopback keeps its original behaviour");

    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
