// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "veyra/pipeline/GpuPassUtils.h"

#include <cstdint>

namespace veyra::pipeline {

// Post-FG highlight stabiliser ("补帧高光稳定"), ported from jlrouzies-fr/Veyra-NRVideo
// 36c86a2a. Bright pixels of each generated frame (about 200 -> 500 nits in HDR) are
// clamped to what the two real frames around it hold at the matching place along the
// optical flow (see FgHighlightClamp.hlsl). Reduces HDR highlight shimmer through foliage.
// Runs on every in-graph FG backend (VFG, DirectML VFG, DLSS, FSR, ANR, AMF FRC, RIFE);
// present-sink XeSS FG is not supported. SDR, scRGB and HDR10 (PQ) output frames.
class FgHighlightClamp {
public:
    FgHighlightClamp() = default;
    ~FgHighlightClamp() = default;
    FgHighlightClamp(const FgHighlightClamp&) = delete;
    FgHighlightClamp& operator=(const FgHighlightClamp&) = delete;

    // outputMode: 0 SDR sRGB, 1 scRGB linear, 2 HDR10 PQ. flowW/flowH: the optical-flow
    // extent (flowTex_ holds current -> previous vectors in flow pixels).
    bool initialize(ID3D12Device* device, DXGI_FORMAT format, uint32_t workW, uint32_t workH,
                    uint32_t flowW, uint32_t flowH, unsigned outputMode, unsigned generatedCount,
                    const char* backendName);

    // real[p]: the frame FG interpolated from at parity p. Generated slot s lies between
    // real[1 - s % 2] (before) and real[s % 2] (after).
    void createViews(ID3D12Device* device, DescriptorStager& stager,
                     ID3D12Resource* const (&real)[2], ID3D12Resource* const* generated,
                     ID3D12Resource* flow);

    // Clamps `generated` (genFrame_[slot]) in place at interpolation phase interpT in (0, 1).
    // A non-zero predication value (VFG shot change) skips the pass.
    void compose(ID3D12GraphicsCommandList* list, StateTracker& tracker,
                 unsigned slot, ID3D12Resource* generated, float interpT, bool flowValid,
                 float strength, ID3D12Resource* predicationBuffer = nullptr,
                 UINT64 predicationOffset = 0);

    static uint64_t estimatedVramBytes(uint32_t workW, uint32_t workH, DXGI_FORMAT format);

private:
    uint32_t workW_ = 0, workH_ = 0, flowW_ = 0, flowH_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    unsigned outputMode_ = 0;
    unsigned generatedCount_ = 0;
    ID3D12Resource* real_[2]{};
    ID3D12Resource* flow_ = nullptr;
    ComPtr<ID3D12Resource> scratch_;
    ComputePass pass_;
};

} // namespace veyra::pipeline
