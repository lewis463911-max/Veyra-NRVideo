// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from jlrouzies-fr/Veyra-NRVideo 5b08d375 ("Detail match for generated frames"),
// moved out of EnhanceGraph into its own pass like FgAntiFlicker.
#include "FgDetailMatch.h"

#include "veyra/Log.h"

#include <algorithm>
#include <bit>
#include <format>
#include <vector>

namespace veyra::pipeline {
namespace {
// Energy tables: 0,1 real parity -> its energy; 2+2s generated slot s -> energy before the
// boost, 3+2s -> after it (what the next real frame is matched to). 1 SRV + 1 UAV each.
constexpr unsigned kEnergyStride = 2;
constexpr unsigned kBoostStride = 7;  // 6 SRVs + 1 UAV
constexpr unsigned kSoftenStride = 4; // 3 SRVs + 1 UAV
constexpr float kMaxGain = 3.0f;
constexpr auto kReadState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto kCommonState = D3D12_RESOURCE_STATE_COMMON;

float bits(uint32_t v) { return std::bit_cast<float>(v); }

uint64_t formatBytes(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8u;
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16u;
    default: return 4u;
    }
}
} // namespace

uint64_t FgDetailMatch::estimatedVramBytes(uint32_t workW, uint32_t workH, DXGI_FORMAT format) {
    const uint64_t gw = (uint64_t(workW) + 15u) / 16u;
    const uint64_t gh = (uint64_t(workH) + 15u) / 16u;
    return 3u * uint64_t(workW) * workH * formatBytes(format) + 4u * gw * gh * 4u;
}

bool FgDetailMatch::initialize(ID3D12Device* device, DXGI_FORMAT format, uint32_t workW, uint32_t workH,
                               unsigned outputMode, unsigned generatedCount, const char* backendName) {
    if (!device || !workW || !workH || !generatedCount || format == DXGI_FORMAT_UNKNOWN) return false;
    workW_ = workW;
    workH_ = workH;
    gridW_ = (workW + 15u) / 16u;
    gridH_ = (workH + 15u) / 16u;
    format_ = format;
    outputMode_ = outputMode;
    generatedCount_ = generatedCount;
    realValid_[0] = realValid_[1] = false;
    genValid_ = false;
    for (auto& texture : energyReal_) {
        texture = makeTexture(device, gridW_, gridH_, DXGI_FORMAT_R32_FLOAT, true);
        if (!texture) return false;
    }
    energyGen_ = makeTexture(device, gridW_, gridH_, DXGI_FORMAT_R32_FLOAT, true);
    energyGenLast_ = makeTexture(device, gridW_, gridH_, DXGI_FORMAT_R32_FLOAT, true);
    if (!energyGen_ || !energyGenLast_) return false;
    for (auto& texture : output_) {
        texture = makeTexture(device, workW_, workH_, format_, true);
        if (!texture) return false;
    }
    scratch_ = makeTexture(device, workW_, workH_, format_, true);
    if (!scratch_) return false;

    std::vector<uint8_t> cs;
    if (!energyPass_.loadShader("FgDetailEnergy.dxil", cs) ||
        !energyPass_.create(device, cs, (2u + 2u * generatedCount_) * kEnergyStride, 1u, 1u, 8u, 0u, false)) {
        return false;
    }
    if (!boostPass_.loadShader("FgDetailBoost.dxil", cs) ||
        !boostPass_.create(device, cs, generatedCount_ * kBoostStride, 6u, 1u, 8u, 0u, true)) {
        return false;
    }
    if (!softenPass_.loadShader("FgDetailSoften.dxil", cs) ||
        !softenPass_.create(device, cs, 2u * kSoftenStride, 3u, 1u, 8u, 0u, true)) {
        return false;
    }
    log::info("fg-detail-match", std::format("enabled backend={} size={}x{} grid={}x{} mode={}",
        backendName ? backendName : "unknown", workW_, workH_, gridW_, gridH_, outputMode_));
    return true;
}

void FgDetailMatch::createViews(ID3D12Device* device, DescriptorStager& stager,
                                ID3D12Resource* const (&real)[2], ID3D12Resource* const* generated) {
    real_[0] = real[0];
    real_[1] = real[1];
    const auto srv = [&](const ComputePass& pass, unsigned slot, ID3D12Resource* tex) {
        stager.stageSrv(tex, nullptr, pass.heap.Get(), slot);
    };
    const auto uav = [&](const ComputePass& pass, unsigned slot, ID3D12Resource* tex) {
        makeUav(device, tex, tex->GetDesc().Format, cpuHandleOf(pass, slot));
    };
    const auto energyTable = [&](unsigned table, ID3D12Resource* source, ID3D12Resource* target) {
        srv(energyPass_, table * kEnergyStride, source);
        uav(energyPass_, table * kEnergyStride + 1u, target);
    };
    for (unsigned p = 0; p < 2; ++p) energyTable(p, real[p], energyReal_[p].Get());
    for (unsigned slot = 0; slot < generatedCount_; ++slot) {
        energyTable(2u + slot * 2u, generated[slot], energyGen_.Get());
        energyTable(3u + slot * 2u, generated[slot], energyGenLast_.Get());
        const unsigned base = slot * kBoostStride, p = slot & 1u;
        srv(boostPass_, base + 0, generated[slot]);
        srv(boostPass_, base + 1, real[p]);
        srv(boostPass_, base + 2, real[1u - p]);
        srv(boostPass_, base + 3, energyGen_.Get());
        srv(boostPass_, base + 4, energyReal_[p].Get());
        srv(boostPass_, base + 5, energyReal_[1u - p].Get());
        uav(boostPass_, base + 6, scratch_.Get());
    }
    for (unsigned p = 0; p < 2; ++p) {
        const unsigned base = p * kSoftenStride;
        srv(softenPass_, base + 0, real[p]);
        srv(softenPass_, base + 1, energyReal_[p].Get());
        srv(softenPass_, base + 2, energyGenLast_.Get());
        uav(softenPass_, base + 3, output_[p].Get());
    }
}

// Fine-detail energy per 16px block of `source` into `target` (see FgDetailEnergy.hlsl).
// `source` keeps its state; `target` is left readable.
void FgDetailMatch::energy(ID3D12GraphicsCommandList* list, StateTracker& tracker, unsigned table,
                           ID3D12Resource* source, ID3D12Resource* target) {
    const auto sourceState = tracker.get(source);
    tracker.queueTransition(list, source, kReadState);
    tracker.queueUavAccess(list, target);
    tracker.flushBarriers(list);
    const float c[8] = {bits(workW_), bits(workH_), bits(outputMode_), 0, 0, 0, 0, 0};
    energyPass_.bind(list, c, gpuHandleOf(energyPass_, table * kEnergyStride).ptr,
                     gpuHandleOf(energyPass_, table * kEnergyStride + 1u).ptr);
    list->Dispatch(gridW_, gridH_, 1u);
    tracker.queueTransition(list, target, kReadState);
    tracker.queueTransition(list, source, sourceState);
    tracker.flushBarriers(list);
}

void FgDetailMatch::processReal(ID3D12GraphicsCommandList* list, StateTracker& tracker,
                                unsigned parity, bool reset, float strength) {
    parity &= 1u;
    if (!list || !real_[parity]) return;
    if (reset) {
        realValid_[0] = realValid_[1] = false;
        genValid_ = false;
    }
    auto* source = real_[parity];
    energy(list, tracker, parity, source, energyReal_[parity].Get());
    realValid_[parity] = true;

    auto* destination = output_[parity].Get();
    const auto sourceState = tracker.get(source);
    tracker.queueTransition(list, source, kReadState);
    tracker.queueTransition(list, energyGenLast_.Get(), kReadState);
    tracker.queueUavAccess(list, destination);
    tracker.flushBarriers(list);
    const float c[8] = {bits(workW_), bits(workH_), bits(outputMode_), bits(gridW_), bits(gridH_),
                        genValid_ ? std::clamp(strength, 0.0f, 1.0f) : 0.0f, 0, 0};
    const unsigned base = parity * kSoftenStride;
    softenPass_.bind(list, c, gpuHandleOf(softenPass_, base).ptr, gpuHandleOf(softenPass_, base + 3u).ptr);
    list->Dispatch((workW_ + 15u) / 16u, (workH_ + 15u) / 16u, 1u);
    // The presenter reads the output on its own queue: leave it in COMMON.
    tracker.queueTransition(list, destination, kCommonState);
    tracker.queueTransition(list, source, sourceState);
    tracker.flushBarriers(list);
}

void FgDetailMatch::processGenerated(ID3D12GraphicsCommandList* list, StateTracker& tracker,
                                     unsigned slot, ID3D12Resource* generated, bool reset,
                                     ID3D12Resource* predicationBuffer, UINT64 predicationOffset) {
    if (!list || slot >= generatedCount_ || !generated) return;
    if (reset || !realValid_[0] || !realValid_[1]) { genValid_ = false; return; }
    const unsigned parity = slot & 1u;
    auto* current = real_[parity];
    auto* previous = real_[1u - parity];
    if (!current || !previous) { genValid_ = false; return; }

    energy(list, tracker, 2u + slot * 2u, generated, energyGen_.Get());
    const auto currentState = tracker.get(current);
    const auto previousState = tracker.get(previous);
    tracker.queueTransition(list, generated, kReadState);
    tracker.queueTransition(list, current, kReadState);
    tracker.queueTransition(list, previous, kReadState);
    tracker.queueTransition(list, energyReal_[0].Get(), kReadState);
    tracker.queueTransition(list, energyReal_[1].Get(), kReadState);
    tracker.queueUavAccess(list, scratch_.Get());
    tracker.flushBarriers(list);
    if (predicationBuffer) {
        list->SetPredication(predicationBuffer, predicationOffset, D3D12_PREDICATION_OP_NOT_EQUAL_ZERO);
    }
    const float c[8] = {bits(workW_), bits(workH_), bits(outputMode_), bits(gridW_), bits(gridH_), kMaxGain, 0, 0};
    const unsigned base = slot * kBoostStride;
    boostPass_.bind(list, c, gpuHandleOf(boostPass_, base).ptr, gpuHandleOf(boostPass_, base + 6u).ptr);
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
    tracker.flushBarriers(list);
    // The boosted frame (or, after a predicated skip, the frame as generated) is what the
    // next real frame is matched to.
    energy(list, tracker, 3u + slot * 2u, generated, energyGenLast_.Get());
    genValid_ = true;
}

} // namespace veyra::pipeline
