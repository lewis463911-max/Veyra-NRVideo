#pragma once

#include <cstdint>

namespace veyra::pipeline {

// FlowAdapt.hlsl at equal extents is a bit-exact copy:
//   at = min(uint((pixel + 0.5) * source / out), source - 1) == pixel
//   output = input[pixel] * (out / source) == input[pixel]
// The index stays within a few float32 ulps of pixel + 0.5 for every extent a
// D3D12 texture can have, and an R16G16_FLOAT vector scaled by out and divided
// by the same value rounds back to itself. A same-size CopyResource of the same
// format therefore writes the same texels as the scale dispatch.
inline bool flowAdaptIsCopy(uint32_t sourceW, uint32_t sourceH, uint32_t outW, uint32_t outH) {
    return sourceW != 0u && sourceH != 0u && sourceW == outW && sourceH == outH;
}

// CopyResource needs whole-resource agreement, and the scale dispatch writes the
// `outW` x `outH` region only: copy only when both textures are exactly that
// region, single-mip, single-slice and of one format.
struct FlowTextureShape {
    uint64_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    uint32_t mips = 0;
    uint32_t slices = 0;
};

inline bool flowCopyCompatible(const FlowTextureShape& source, const FlowTextureShape& output, uint32_t outW, uint32_t outH) {
    return outW != 0u && outH != 0u &&
           source.width == outW && source.height == outH &&
           output.width == outW && output.height == outH &&
           source.format != 0u && source.format == output.format &&
           source.mips == 1u && output.mips == 1u &&
           source.slices == 1u && output.slices == 1u;
}

}
