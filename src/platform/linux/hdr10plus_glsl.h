/**
 * @file src/platform/linux/hdr10plus_glsl.h
 * @brief Reduce a full-range RGB10 PQ image without reading the image back.
 */
#pragma once

namespace egl {
  inline constexpr char hdr10plus_compute_shader[] = R"glsl(#version 430 core
layout(local_size_x = 16, local_size_y = 16) in;
layout(binding = 0) uniform sampler2D picture;
layout(std430, binding = 0) buffer Statistics {
    uint counts[1024];
    uint peaks[3];
};

// Separate shared bins reduce contention on solid-colour desktop regions.
shared uint bins[4][1024];
shared uint groupPeaks[3];

void main() {
    uint lane = gl_LocalInvocationIndex;
    for (uint bin = lane; bin < 1024u; bin += 256u) {
        for (uint shard = 0u; shard < 4u; ++shard) {
            bins[shard][bin] = 0u;
        }
    }
    if (lane < 3u) {
        groupPeaks[lane] = 0u;
    }
    barrier();

    ivec2 size = textureSize(picture, 0);
    ivec2 stepSize = ivec2(gl_NumWorkGroups * gl_WorkGroupSize);
    uvec3 localPeaks = uvec3(0u);
    for (int y = int(gl_GlobalInvocationID.y); y < size.y; y += stepSize.y) {
        for (int x = int(gl_GlobalInvocationID.x); x < size.x; x += stepSize.x) {
            vec3 pq = texelFetch(picture, ivec2(x, y), 0).rgb;
            uvec3 code = uvec3(round(clamp(pq, 0.0, 1.0) * 1023.0));
            localPeaks = max(localPeaks, code);
            atomicAdd(bins[lane % 4u][max(max(code.r, code.g), code.b)], 1u);
        }
    }
    atomicMax(groupPeaks[0], localPeaks.r);
    atomicMax(groupPeaks[1], localPeaks.g);
    atomicMax(groupPeaks[2], localPeaks.b);
    barrier();

    for (uint bin = lane; bin < 1024u; bin += 256u) {
        uint count = bins[0][bin] + bins[1][bin] + bins[2][bin] + bins[3][bin];
        if (count != 0u) {
            atomicAdd(counts[bin], count);
        }
    }
    if (lane < 3u) {
        atomicMax(peaks[lane], groupPeaks[lane]);
    }
}
)glsl";
}  // namespace egl
