#pragma once
#include <cmath>

namespace veyra::engine {
// The video denoise node, extended into a single-frame "clean-up" stage. Every
// control works on one frame only, so none of them holds a frame back: the
// cost is GPU time alone (see VideoCleanup.hlsl and the ingest shaders).
//   luma / chroma  - bilateral denoise (VideoDenoise.hlsl), unchanged.
//   sharpChroma    - luma-guided 4:2:0 / 4:2:2 chroma reconstruction in the
//                    ingest shader (no extra pass).
//   deblock        - softens 8x8 codec block edges in flat areas (streams).
//   deband         - smooths banding in gradients (low bitrate, 8-bit).
//   sharpen        - contrast-adaptive sharpening at the native size.
//   autoRange      - black-level guard: decode a source whose limited/full
//                    range is reported wrongly with the range its samples
//                    show (pipeline/RangeGuard.h). CPU histogram only.
// The new controls default to off, so an older preset loads unchanged.
struct VideoDenoiseSettings {
    float luma = 0.20f;
    float chroma = 0.60f;
    bool sharpChroma = false;
    float deblock = 0.0f;
    float deband = 0.0f;
    float sharpen = 0.0f;
    bool autoRange = false;

    bool operator==(const VideoDenoiseSettings&) const = default;
    static bool unit(float v) { return std::isfinite(v) && v >= 0 && v <= 1; }
    bool valid() const {
        return unit(luma) && unit(chroma) && unit(deblock) && unit(deband) && unit(sharpen);
    }
    bool denoiseActive() const { return luma > 0 || chroma > 0; }
    bool cleanupActive() const { return deblock > 0 || deband > 0 || sharpen > 0; }
    // Fields beyond the original two, stored from preset v38 / session v33.
    bool usesCleanup() const { return sharpChroma || autoRange || cleanupActive(); }
};
}
