#include "veyra/pipeline/FlowAdaptPolicy.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAIL %s\n", what);
    }
}
using veyra::pipeline::flowAdaptIsCopy;
using veyra::pipeline::flowCopyCompatible;
using veyra::pipeline::FlowTextureShape;

// FlowAdapt.hlsl's index and scale, in float32 as the shader computes them.
uint32_t adaptIndex(uint32_t pixel, uint32_t source, uint32_t out) {
    const float at = (float(pixel) + 0.5f) * float(source) / float(out);
    const uint32_t index = uint32_t(at);
    return index < source - 1u ? index : source - 1u;
}
}

int main() {
    check(flowAdaptIsCopy(1920, 1080, 1920, 1080), "equal extents are a copy");
    check(flowAdaptIsCopy(3840, 2160, 3840, 2160), "4K equal extents are a copy");
    check(!flowAdaptIsCopy(1920, 1080, 3840, 2160), "an upscale still runs the shader");
    check(!flowAdaptIsCopy(3840, 2160, 1920, 1080), "a reduction still runs the shader");
    check(!flowAdaptIsCopy(0, 1080, 0, 1080), "a zero extent is not a copy");

    // The identity the copy relies on: every output pixel samples its own texel.
    bool identity = true;
    for (uint32_t extent : {64u, 720u, 1080u, 1440u, 2160u, 3840u, 5120u, 7680u, 16384u})
        for (uint32_t pixel = 0; pixel < extent && identity; ++pixel)
            identity = adaptIndex(pixel, extent, extent) == pixel;
    check(identity, "equal extents sample each pixel's own texel");
    bool unchanged = true;
    for (uint32_t extent : {1080u, 2160u, 3840u})
        for (float v : {0.0f, -0.0f, 0.25f, -3.5f, 1.0f / 1024.0f, 6.1035156e-05f, 1234.5f, -65504.0f}) {
            const float scaled = v * float(extent) / float(extent);
            unchanged = unchanged && std::memcmp(&scaled, &v, sizeof v) == 0;
        }
    check(unchanged, "equal extents scale each vector by exactly one");

    const FlowTextureShape flow{3840, 2160, 34u, 1u, 1u};  // DXGI_FORMAT_R16G16_FLOAT
    check(flowCopyCompatible(flow, flow, 3840, 2160), "matching flow textures copy");
    check(!flowCopyCompatible(flow, FlowTextureShape{3840, 2160, 35u, 1u, 1u}, 3840, 2160), "another format does not copy");
    check(!flowCopyCompatible(flow, FlowTextureShape{4096, 2160, 34u, 1u, 1u}, 3840, 2160), "a larger output keeps the region dispatch");
    check(!flowCopyCompatible(FlowTextureShape{1, 1, 34u, 1u, 1u}, flow, 3840, 2160), "a placeholder source does not copy");
    check(!flowCopyCompatible(flow, FlowTextureShape{3840, 2160, 34u, 2u, 1u}, 3840, 2160), "a mip chain does not copy");
    check(!flowCopyCompatible(flow, flow, 0, 2160), "an empty region does not copy");

    std::printf("%s flow adapt policy\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
