// Elgato 4K Pro tuning (include/veyra/source/Elgato4KPro.h): name matching and
// the clean-up values applied by the capture dialog's 4K Pro card.
#include "veyra/source/Elgato4KPro.h"

#include <cstdio>

using namespace veyra::source;

namespace {
int failures = 0;
void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}
} // namespace

int main() {
    check(isElgato4KPro(L"Game Capture 4K Pro"), "DirectShow filter name");
    check(isElgato4KPro(L"Elgato 4K Pro"), "vendor-prefixed name");
    check(isElgato4KPro(L"ELGATO GAME CAPTURE 4K PRO"), "case-insensitive");
    check(isElgato4KPro(L"Elgato 4K Pro (2)"), "second instance suffix");
    check(!isElgato4KPro(L"Game Capture 4K60 Pro MK.2"), "not the 4K60 Pro MK.2");
    check(!isElgato4KPro(L"Game Capture 4K60 Pro"), "not the 4K60 Pro");
    check(!isElgato4KPro(L"Game Capture 4K X"), "not the 4K X");
    check(!isElgato4KPro(L"Game Capture 4K S"), "not the 4K S");
    check(!isElgato4KPro(L"USB3.0 Capture 4K Pro"), "generic card with a similar name");
    check(!isElgato4KPro(L"Elgato 4K Professional"), "word boundary after 'pro'");
    check(!isElgato4KPro(L""), "empty name");

    const auto sdr = elgato4KProCleanup(false);
    const auto hdr = elgato4KProCleanup(true);
    check(sdr.valid() && hdr.valid(), "values are in range");
    check(!sdr.denoiseActive() && !hdr.denoiseActive(), "no bilateral denoise on an uncompressed source");
    check(sdr.sharpChroma && hdr.sharpChroma, "guided chroma on for 4:2:0 modes");
    check(sdr.deblock == 0 && hdr.deblock == 0, "no deblock without a codec");
    check(sdr.deband > 0 && hdr.deband == 0, "deband only for 8-bit");
    check(sdr.sharpen > 0 && sdr.sharpen <= 0.3f && hdr.sharpen == sdr.sharpen, "light sharpen in both");
    check(sdr.autoRange && hdr.autoRange, "black-level guard on (the engine skips it for HDR)");
    check(sdr.usesCleanup(), "stored with the v38 clean-up fields");
    check(kElgato4KProBuffer == CaptureBufferMode::Minimum, "single capture buffer");

    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
