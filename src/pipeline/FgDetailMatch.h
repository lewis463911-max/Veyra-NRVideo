// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "veyra/pipeline/GpuPassUtils.h"

#include <cstdint>

namespace veyra::pipeline {

// Post-FG detail match ("补帧细节匹配"), ported from jlrouzies-fr/Veyra-NRVideo 5b08d375.
// On slow motion generated frames carry about half the fine detail of the real ones, so the
// output pulses soft / sharp. Per 16px block:
//   - generated frames get an unsharp boost up to sqrt(real / generated energy), at most 3x,
//     clamped to the local extremes of the generated and both real frames (FgDetailBoost);
//   - real frames give up the remaining gap (at most 60%, times strength) against the last
//     generated frame (FgDetailSoften), written to their own output texture so the
//     frame-generation inputs stay untouched.
// Runs on every in-graph FG backend; present-sink XeSS FG is not supported.
class FgDetailMatch {
public:
    FgDetailMatch() = default;
    ~FgDetailMatch() = default;
    FgDetailMatch(const FgDetailMatch&) = delete;
    FgDetailMatch& operator=(const FgDetailMatch&) = delete;

    // outputMode: 0 SDR sRGB, 1 scRGB linear, 2 HDR10 PQ.
    bool initialize(ID3D12Device* device, DXGI_FORMAT format, uint32_t workW, uint32_t workH,
                    unsigned outputMode, unsigned generatedCount, const char* backendName);

    // real[p]: the real output frame of parity p before this pass (after exclusion).
    // Generated slot s lies between real[1 - s % 2] (before) and real[s % 2] (after).
    void createViews(ID3D12Device* device, DescriptorStager& stager,
                     ID3D12Resource* const (&real)[2], ID3D12Resource* const* generated);

    // The presented real frame of a parity (softened copy).
    ID3D12Resource* output(unsigned parity) const { return output_[parity & 1u].Get(); }

    // Real frame: measure it, then write the softened copy to output(parity).
    void processReal(ID3D12GraphicsCommandList* list, StateTracker& tracker,
                     unsigned parity, bool reset, float strength);
    // Generated frame: boost its detail in place, then measure the result for the next
    // real frame. A reset frame (a copy of a real frame) is left alone and breaks the chain.
    void processGenerated(ID3D12GraphicsCommandList* list, StateTracker& tracker,
                          unsigned slot, ID3D12Resource* generated, bool reset,
                          ID3D12Resource* predicationBuffer = nullptr, UINT64 predicationOffset = 0);
    // A pair without generated frames: the next real frame is not softened.
    void noGenerated() { genValid_ = false; }

    static uint64_t estimatedVramBytes(uint32_t workW, uint32_t workH, DXGI_FORMAT format);

private:
    void energy(ID3D12GraphicsCommandList* list, StateTracker& tracker, unsigned table,
                ID3D12Resource* source, ID3D12Resource* target);

    uint32_t workW_ = 0, workH_ = 0, gridW_ = 0, gridH_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    unsigned outputMode_ = 0;
    unsigned generatedCount_ = 0;
    ID3D12Resource* real_[2]{};
    bool realValid_[2]{};
    bool genValid_ = false;

    ComPtr<ID3D12Resource> energyReal_[2];   // R32_FLOAT gridW x gridH
    ComPtr<ID3D12Resource> energyGen_, energyGenLast_;
    ComPtr<ID3D12Resource> output_[2];       // format_ workW x workH: softened real frames
    ComPtr<ID3D12Resource> scratch_;         // format_ workW x workH: boosted generated frame

    ComputePass energyPass_, boostPass_, softenPass_;
};

} // namespace veyra::pipeline
