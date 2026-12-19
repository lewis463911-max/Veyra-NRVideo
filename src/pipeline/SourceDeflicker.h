// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "veyra/pipeline/GpuPassUtils.h"

#include <cstdint>

namespace veyra::pipeline {

// Real-frame anti-flicker ("画面防闪烁"), ported from 8BiTw0LF/Veyra-NRVideo_Linux 0de87b61
// (linux/shaders/LxDeflicker.hlsl). Calms pixels that flicker from one real frame to the next
// (fences, wires, foliage, crawling distant detail) without adding a frame of delay: the three
// frames this frame, the one before and the one before that are averaged 1-2-1 only where the
// brightness goes up and down again, along the optical flow. See SourceDeflicker.hlsl.
//
// Runs once per real frame on the converted source (srcRgba_), right after the optical flow
// and before the clean-up node, NR, SR and frame generation, and writes the frame in place
// (only the calmed pixels). Three dispatches:
//   store  (source size): this frame into a ring of three 10-bit perceptual history frames;
//   motion (flow size):   own vector / surroundings consensus and their trust;
//   main   (source size): the flicker test and the 1-2-1 average.
// History is dropped on every graph reset (seek, scene cut, PTS gap, capture drop, resize,
// source switch, pause/resume) and whenever a frame arrives without this pair's flow, so a
// frame from before a discontinuity is never averaged in.
class SourceDeflicker {
public:
    SourceDeflicker() = default;
    ~SourceDeflicker() = default;
    SourceDeflicker(const SourceDeflicker&) = delete;
    SourceDeflicker& operator=(const SourceDeflicker&) = delete;

    // width/height: source extent; flowW/flowH: optical-flow extent. hdr: scRGB working space.
    bool initialize(ID3D12Device* device, uint32_t width, uint32_t height,
                    uint32_t flowW, uint32_t flowH, bool hdr);

    // frame: the converted source, read and written in place (R16G16B16A16_FLOAT, UAV).
    // flow/confidence: the graph's optical flow (current -> previous, flow pixels) and its
    // confidence, refreshed every frame.
    void createViews(ID3D12Device* device, DescriptorStager& stager, ID3D12Resource* frame,
                     ID3D12Resource* flow, ID3D12Resource* confidence);

    // Records this real frame. frameIndex: the graph's real-frame counter (a gap is a reset).
    // haveFlow: flow/confidence hold this frame's flow to the previous real frame. strength
    // 0..1 (live); 0 keeps the history but changes nothing. Returns true when pixels could change.
    bool record(ID3D12GraphicsCommandList* list, StateTracker& tracker, uint64_t frameIndex,
                bool reset, bool haveFlow, float strength);

    static uint64_t estimatedVramBytes(uint32_t width, uint32_t height, uint32_t flowW, uint32_t flowH);

private:
    static constexpr unsigned kHistory = 3;
    static constexpr unsigned kMotion = 2;
    uint32_t width_ = 0, height_ = 0, flowW_ = 0, flowH_ = 0;
    bool hdr_ = false;
    ID3D12Resource* frame_ = nullptr;
    ID3D12Resource* flow_ = nullptr;
    ID3D12Resource* confidence_ = nullptr;
    ComPtr<ID3D12Resource> history_[kHistory];
    ComPtr<ID3D12Resource> motion_[kMotion], trust_[kMotion];
    ComputePass store_, motionPass_, main_;
    unsigned newest_ = 0;        // history slot of the newest stored frame
    unsigned newestMotion_ = 0;  // motion slot of the newest flow
    unsigned stored_ = 0;        // consecutive frames in the history (at most kHistory)
    bool previousMotion_ = false; // motion_[newestMotion_] is the previous frame's flow
    bool started_ = false;
    uint64_t lastFrame_ = 0;
    bool loggedFirst_ = false;
};

} // namespace veyra::pipeline
