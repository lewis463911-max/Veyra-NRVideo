// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from jlrouzies-fr/Veyra-NRVideo 36c86a2a ("Highlight stabiliser for generated
// frames"), moved out of EnhanceGraph into its own pass like FgAntiFlicker.
#include "FgHighlightClamp.h"

#include "veyra/Log.h"

#include <algorithm>
#include <bit>
#include <format>
#include <vector>

namespace veyra::pipeline {
namespace {
constexpr unsigned kStride = 5; // 4 SRVs (generated, flow, current real, previous real) + 1 UAV (scratch)
constexpr unsigned kConstants = 12;
constexpr auto kReadState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

float bits(uint32_t v) { return std::bit_cast<float>(v); }

uint64_t formatBytes(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8u;
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16u;
    default: return 4u;
    }
}
} // namespace

uint64_t FgHighlightClamp::estimatedVramBytes(uint32_t workW, uint32_t workH, DXGI_FORMAT format) {
    return uint64_t(workW) * workH * formatBytes(format);
}

bool FgHighlightClamp::initialize(ID3D12Device* device, DXGI_FORMAT format, uint32_t workW, uint32_t workH,
                                  uint32_t flowW, uint32_t flowH, unsigned outputMode, unsigned generatedCount,
                                  const char* backendName) {
    if (!device || !workW || !workH || !generatedCount || format == DXGI_FORMAT_UNKNOWN) return false;
    workW_ = workW;
    workH_ = workH;
    flowW_ = flowW;
    flowH_ = flowH;
    format_ = format;
    outputMode_ = outputMode;
    generatedCount_ = generatedCount;
    scratch_ = makeTexture(device, workW_, workH_, format_, true);
    if (!scratch_) return false;
    std::vector<uint8_t> cs;
    if (!pass_.loadShader("FgHighlightClamp.dxil", cs) ||
        !pass_.create(device, cs, generatedCount_ * kStride, 4u, 1u, kConstants, 0u, true)) {
        return false;
    }
    log::info("fg-highlight", std::format("enabled backend={} size={}x{} flow={}x{} mode={}",
        backendName ? backendName : "unknown", workW_, workH_, flowW_, flowH_, outputMode_));
    return true;
}

void FgHighlightClamp::createViews(ID3D12Device* device, DescriptorStager& stager,
                                   ID3D12Resource* const (&real)[2], ID3D12Resource* const* generated,
                                   ID3D12Resource* flow) {
    real_[0] = real[0];
    real_[1] = real[1];
    flow_ = flow;
    const auto srv = [&](unsigned slot, ID3D12Resource* tex) {
        stager.stageSrv(tex, nullptr, pass_.heap.Get(), slot);
    };
    for (unsigned slot = 0; slot < generatedCount_; ++slot) {
        const unsigned base = slot * kStride, parity = slot & 1u;
        srv(base + 0, generated[slot]);
        srv(base + 1, flow_);
        srv(base + 2, real[parity]);
        srv(base + 3, real[1u - parity]);
        makeUav(device, scratch_.Get(), format_, cpuHandleOf(pass_, base + 4));
    }
}

void FgHighlightClamp::compose(ID3D12GraphicsCommandList* list, StateTracker& tracker,
                               unsigned slot, ID3D12Resource* generated, float interpT, bool flowValid,
                               float strength, ID3D12Resource* predicationBuffer,
                               UINT64 predicationOffset) {
    if (!list || slot >= generatedCount_ || !generated || !flow_) return;
    const unsigned parity = slot & 1u;
    ID3D12Resource* current = real_[parity];
    ID3D12Resource* previous = real_[1u - parity];
    if (!current || !previous) return;

    // Real frames and the flow go back to the state they were in: other passes and the
    // presenter rely on them.
    const auto currentState = tracker.get(current);
    const auto previousState = tracker.get(previous);
    const auto flowState = tracker.get(flow_);
    tracker.queueTransition(list, generated, kReadState);
    tracker.queueTransition(list, flow_, kReadState);
    tracker.queueTransition(list, current, kReadState);
    tracker.queueTransition(list, previous, kReadState);
    tracker.queueUavAccess(list, scratch_.Get());
    tracker.flushBarriers(list);

    // Brightness ramp in the output encoding (max channel): about 200 -> 500 nits for HDR
    // (PQ 0.58 -> 0.68, scRGB 2.5 -> 6.25 at 80 nits per unit), the top of the range for SDR.
    const float low = outputMode_ == 2u ? 0.58f : outputMode_ == 1u ? 2.5f : 0.75f;
    const float high = outputMode_ == 2u ? 0.68f : outputMode_ == 1u ? 6.25f : 0.9f;
    const float c[kConstants] = {
        bits(workW_), bits(workH_), bits(flowW_), bits(flowH_),
        std::clamp(interpT, 0.0f, 1.0f), flowValid ? 1.0f : 0.0f, low, high,
        std::clamp(strength, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f
    };
    if (predicationBuffer) {
        list->SetPredication(predicationBuffer, predicationOffset, D3D12_PREDICATION_OP_NOT_EQUAL_ZERO);
    }
    const unsigned base = slot * kStride;
    pass_.bind(list, c, gpuHandleOf(pass_, base).ptr, gpuHandleOf(pass_, base + 4).ptr);
    list->Dispatch((workW_ + 15u) / 16u, (workH_ + 15u) / 16u, 1u);
    tracker.queueTransition(list, scratch_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
    tracker.queueTransition(list, generated, D3D12_RESOURCE_STATE_COPY_DEST);
    tracker.flushBarriers(list);
    list->CopyResource(generated, scratch_.Get());
    if (predicationBuffer) {
        list->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
    }
    tracker.queueTransition(list, current, currentState);
    tracker.queueTransition(list, previous, previousState);
    tracker.queueTransition(list, flow_, flowState);
    tracker.flushBarriers(list);
}

} // namespace veyra::pipeline
