// SPDX-License-Identifier: GPL-3.0-or-later
// Real-frame anti-flicker ("画面防闪烁"), ported from 8BiTw0LF/Veyra-NRVideo_Linux 0de87b61
// (linux/shaders/LxDeflicker.hlsl, GPL-3.0) to the D3D12 graph. See SourceDeflicker.h.
#include "SourceDeflicker.h"

#include "veyra/Log.h"

#include <algorithm>
#include <bit>
#include <format>
#include <vector>

namespace veyra::pipeline {
namespace {
constexpr unsigned kConstants = 8;
constexpr unsigned kStoreStride = 2;  // SRV frame, UAV history slot
constexpr unsigned kMotionStride = 4; // SRV flow, SRV confidence, UAV motion, UAV trust
constexpr unsigned kMainStride = 8;   // 7 SRVs (3 history, motion + trust, previous motion + trust), UAV frame
constexpr auto kReadState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr DXGI_FORMAT kHistoryFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
constexpr DXGI_FORMAT kMotionFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT kTrustFormat = DXGI_FORMAT_R8G8_UNORM;
// Flicker amplitude (signal luma) where calming starts; full calming at twice this. SDR uses the
// original's 0.02 in its square-root signal; HDR the PQ step that matches it at mid-tones.
constexpr float kThresholdSdr = 0.02f;
constexpr float kThresholdHdr = 0.008f;

float bits(uint32_t v) { return std::bit_cast<float>(v); }
} // namespace

uint64_t SourceDeflicker::estimatedVramBytes(uint32_t width, uint32_t height, uint32_t flowW, uint32_t flowH) {
    return uint64_t(width) * height * 4u * kHistory + uint64_t(flowW) * flowH * (8u + 2u) * kMotion;
}

bool SourceDeflicker::initialize(ID3D12Device* device, uint32_t width, uint32_t height,
                                 uint32_t flowW, uint32_t flowH, bool hdr) {
    if (!device || !width || !height || !flowW || !flowH) return false;
    width_ = width;
    height_ = height;
    flowW_ = flowW;
    flowH_ = flowH;
    hdr_ = hdr;
    for (auto& h : history_) {
        h = makeTexture(device, width_, height_, kHistoryFormat, true);
        if (!h) return false;
    }
    for (unsigned j = 0; j < kMotion; ++j) {
        motion_[j] = makeTexture(device, flowW_, flowH_, kMotionFormat, true);
        trust_[j] = makeTexture(device, flowW_, flowH_, kTrustFormat, true);
        if (!motion_[j] || !trust_[j]) return false;
    }
    std::vector<uint8_t> cs;
    if (!store_.loadShader("SourceDeflickerStore.dxil", cs) ||
        !store_.create(device, cs, kHistory * kStoreStride, 1u, 1u, kConstants)) {
        return false;
    }
    if (!motionPass_.loadShader("SourceDeflickerMotion.dxil", cs) ||
        !motionPass_.create(device, cs, kMotion * kMotionStride, 2u, 2u, kConstants)) {
        return false;
    }
    if (!main_.loadShader("SourceDeflicker.dxil", cs) ||
        !main_.create(device, cs, kHistory * kMotion * kMainStride, 7u, 1u, kConstants, 0u, true)) {
        return false;
    }
    newest_ = newestMotion_ = stored_ = 0;
    previousMotion_ = started_ = loggedFirst_ = false;
    lastFrame_ = 0;
    log::info("source-deflicker", std::format("enabled size={}x{} flow={}x{} hdr={}",
        width_, height_, flowW_, flowH_, hdr_ ? 1 : 0));
    return true;
}

void SourceDeflicker::createViews(ID3D12Device* device, DescriptorStager& stager, ID3D12Resource* frame,
                                  ID3D12Resource* flow, ID3D12Resource* confidence) {
    frame_ = frame;
    flow_ = flow;
    confidence_ = confidence;
    if (!device || !frame_ || !flow_ || !confidence_) return;
    for (unsigned k = 0; k < kHistory; ++k) {
        stager.stageSrv(frame_, nullptr, store_.heap.Get(), k * kStoreStride);
        makeUav(device, history_[k].Get(), kHistoryFormat, cpuHandleOf(store_, k * kStoreStride + 1));
    }
    for (unsigned j = 0; j < kMotion; ++j) {
        const unsigned base = j * kMotionStride;
        stager.stageSrv(flow_, nullptr, motionPass_.heap.Get(), base);
        stager.stageSrv(confidence_, nullptr, motionPass_.heap.Get(), base + 1);
        makeUav(device, motion_[j].Get(), kMotionFormat, cpuHandleOf(motionPass_, base + 2));
        makeUav(device, trust_[j].Get(), kTrustFormat, cpuHandleOf(motionPass_, base + 3));
    }
    // One table per (newest history slot k, newest motion slot j).
    for (unsigned k = 0; k < kHistory; ++k) {
        for (unsigned j = 0; j < kMotion; ++j) {
            const unsigned base = (k * kMotion + j) * kMainStride;
            const auto srv = [&](unsigned i, ID3D12Resource* tex) {
                stager.stageSrv(tex, nullptr, main_.heap.Get(), base + i);
            };
            srv(0, history_[k].Get());
            srv(1, history_[(k + kHistory - 1) % kHistory].Get());
            srv(2, history_[(k + kHistory - 2) % kHistory].Get());
            srv(3, motion_[j].Get());
            srv(4, trust_[j].Get());
            srv(5, motion_[1u - j].Get());
            srv(6, trust_[1u - j].Get());
            makeUav(device, frame_, DXGI_FORMAT_R16G16B16A16_FLOAT, cpuHandleOf(main_, base + 7));
        }
    }
}

bool SourceDeflicker::record(ID3D12GraphicsCommandList* list, StateTracker& tracker, uint64_t frameIndex,
                             bool reset, bool haveFlow, float strength) {
    if (!list || !frame_ || !flow_ || !confidence_) return false;
    // Any gap in the real-frame sequence (reset, dropped or skipped frame) starts over: an old
    // frame must never be averaged into a new picture.
    const bool continuous = started_ && !reset && frameIndex == lastFrame_ + 1u;
    started_ = true;
    lastFrame_ = frameIndex;
    if (!continuous) {
        stored_ = 0;
        previousMotion_ = false;
    }
    const auto frameState = tracker.get(frame_);
    const auto flowState = tracker.get(flow_);
    const auto confidenceState = tracker.get(confidence_);

    // 1. This frame into the history ring, before it is changed.
    const unsigned k = (newest_ + 1u) % kHistory;
    tracker.queueTransition(list, frame_, kReadState);
    tracker.queueUavAccess(list, history_[k].Get());
    tracker.flushBarriers(list);
    const float storeC[kConstants] = {bits(width_), bits(height_), bits(hdr_ ? 1u : 0u), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    store_.bind(list, storeC, gpuHandleOf(store_, k * kStoreStride).ptr, gpuHandleOf(store_, k * kStoreStride + 1).ptr);
    list->Dispatch((width_ + 15u) / 16u, (height_ + 15u) / 16u, 1u);
    tracker.queueTransition(list, history_[k].Get(), kReadState);
    newest_ = k;
    stored_ = std::min(stored_ + 1u, kHistory);

    // Without this frame's flow neither this frame nor the next can be followed back.
    if (!haveFlow) {
        previousMotion_ = false;
        tracker.queueTransition(list, frame_, frameState);
        tracker.flushBarriers(list);
        return false;
    }

    // 2. Own vector and surroundings consensus at the flow size.
    const unsigned j = 1u - newestMotion_;
    const float scale = std::max(float(width_) / float(flowW_), float(height_) / float(flowH_));
    const float radius = std::max(3.0f / std::max(scale, 1e-3f), 2.0f);
    tracker.queueTransition(list, flow_, kReadState);
    tracker.queueTransition(list, confidence_, kReadState);
    tracker.queueUavAccess(list, motion_[j].Get());
    tracker.queueUavAccess(list, trust_[j].Get());
    tracker.flushBarriers(list);
    const float motionC[kConstants] = {bits(flowW_), bits(flowH_), scale, radius, 0.0f, 0.0f, 0.0f, 0.0f};
    motionPass_.bind(list, motionC, gpuHandleOf(motionPass_, j * kMotionStride).ptr,
                     gpuHandleOf(motionPass_, j * kMotionStride + 2).ptr);
    list->Dispatch((flowW_ + 15u) / 16u, (flowH_ + 15u) / 16u, 1u);
    tracker.queueTransition(list, motion_[j].Get(), kReadState);
    tracker.queueTransition(list, trust_[j].Get(), kReadState);

    // 3. The flicker test and the 1-2-1 average, written into the frame where it calms.
    const bool calm = stored_ >= kHistory && previousMotion_ && strength > 0.0f;
    if (calm) {
        tracker.queueUavAccess(list, frame_);
        tracker.flushBarriers(list);
        const float mainC[kConstants] = {
            bits(width_), bits(height_), bits(flowW_), bits(flowH_),
            hdr_ ? kThresholdHdr : kThresholdSdr, std::clamp(strength, 0.0f, 1.0f),
            bits(hdr_ ? 1u : 0u), 0.0f
        };
        const unsigned base = (k * kMotion + j) * kMainStride;
        main_.bind(list, mainC, gpuHandleOf(main_, base).ptr, gpuHandleOf(main_, base + 7).ptr);
        list->Dispatch((width_ + 15u) / 16u, (height_ + 15u) / 16u, 1u);
        tracker.uavBarrier(list, frame_);
        if (!loggedFirst_) {
            loggedFirst_ = true;
            log::info("source-deflicker", std::format("first pass frame={} strength={:.2f}", frameIndex, strength));
        }
    }
    newestMotion_ = j;
    previousMotion_ = true;
    tracker.queueTransition(list, frame_, frameState);
    tracker.queueTransition(list, flow_, flowState);
    tracker.queueTransition(list, confidence_, confidenceState);
    tracker.flushBarriers(list);
    return calm;
}

} // namespace veyra::pipeline
