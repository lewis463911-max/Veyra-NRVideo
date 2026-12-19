#pragma once
#include "veyra/engine/VideoDenoiseSettings.h"
#include "veyra/source/CaptureBuffer.h"

#include <string>
#include <string_view>

namespace veyra::source {
// Elgato 4K Pro (PCIe 2.0 x4, HDMI 2.1, 2024). Vendor limits, from Elgato's
// technical specifications (help.elgato.com, article 23710571317517):
//   capture  2160p60, 1440p144, 1080p240, 720p240
//   HDR      10-bit capture at 2160p60 only (Windows); higher rates are SDR 8-bit
//   pass-through up to 4K240 / 8K60 with VRR and HDR; no DSC.
// The card delivers an uncompressed HDMI picture, so the clean-up node only
// needs the controls that fix what the capture path itself loses: 4:2:0 chroma
// and 8-bit gradients. Nothing here holds a frame back.

// Matches the DirectShow filter name ("Game Capture 4K Pro", "Elgato 4K Pro")
// and never the older 4K60 Pro / 4K60 Pro MK.2 / 4K X / 4K S cards.
inline bool isElgato4KPro(std::wstring_view name) {
    std::wstring lower(name);
    for (auto& c : lower) if (c >= L'A' && c <= L'Z') c = wchar_t(c - L'A' + L'a');
    const bool elgato = lower.find(L"elgato") != std::wstring::npos || lower.rfind(L"game capture ", 0) == 0;
    if (!elgato) return false;
    for (size_t at = lower.find(L"4k pro"); at != std::wstring::npos; at = lower.find(L"4k pro", at + 1)) {
        const bool startsWord = at == 0 || lower[at - 1] == L' ' || lower[at - 1] == L'-' || lower[at - 1] == L'_';
        const size_t end = at + 6;
        const bool endsWord = end == lower.size() || lower[end] == L' ' || lower[end] == L')' || lower[end] == L'-';
        if (startsWord && endsWord) return true;
    }
    return false;
}

// Clean-up settings for this card's uncompressed HDMI picture.
//   denoise off   - the source is not noisy; bilateral NR would only soften.
//   sharpChroma   - the card's NV12 / P010 modes carry 4:2:0 colour; luma-guided
//                   reconstruction restores sharp coloured edges (HUD text, UI).
//   deblock off   - no codec between the console and the card.
//   deband        - light in 8-bit SDR (1440p144 / 1080p240 modes) where game
//                   gradients step; off for 10-bit HDR, which does not band.
//   sharpen       - light native-resolution CAS (about 1.1x fine detail).
//   autoRange     - SDR black-level guard for consoles set to the wrong RGB
//                   range; the engine never applies it on the HDR path.
inline engine::VideoDenoiseSettings elgato4KProCleanup(bool tenBit) {
    engine::VideoDenoiseSettings s;
    s.luma = 0.0f;
    s.chroma = 0.0f;
    s.sharpChroma = true;
    s.deblock = 0.0f;
    s.deband = tenBit ? 0.0f : 0.15f;
    s.sharpen = 0.25f;
    s.autoRange = true;
    return s;
}

// A PCIe card fills its DMA buffer far faster than the frame time, so a single
// buffer does not drop frames the way it can over USB at 4K, and it removes the
// queue a second and third buffer can build. Applied on the next connect.
inline constexpr CaptureBufferMode kElgato4KProBuffer = CaptureBufferMode::Minimum;
}
