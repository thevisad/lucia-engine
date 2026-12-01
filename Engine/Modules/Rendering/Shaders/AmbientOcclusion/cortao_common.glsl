#ifndef GE_CORTAO_COMMON_GLSL
#define GE_CORTAO_COMMON_GLSL

// Conventions between the engine and CORTAO (ThirdParty/CORTAO, unmodified).
// CORTAO works in a right-handed view space (-Z forward) and knows no jittered
// left-handed projection, so Z flips on every normal and the off-center terms of
// ge_proj change sign. Texture space is the same: y down, NDC y up (its flipY).
// The packed depth is R32F, not R32UI: the engine's border sampler has a float
// border color, and zero is CORTAO's "no surface" in both formats.

#include "AmbientOcclusion/gtao_geometry.glsl"

vec3 GE_CortaoFlipView(vec3 v) { return vec3(v.xy, -v.z); }

// The geometric normal GTAO uses (no normal buffer exists before the world pass).
vec3 GE_CortaoNormal(sampler2D depth, ivec2 pix)
{
    vec2 uv = (vec2(pix) + 0.5) / vec2(textureSize(depth, 0));
    vec3 position = GE_GtaoPosition(uv, texelFetch(depth, pix, 0).r);
    return GE_CortaoFlipView(GE_GtaoNormal(depth, uv, position));
}

// CORTAO's unproject and projection parameters from the projection the depth was
// drawn with, TAA jitter included. xy = scale, zw = offset.
vec4 GE_CortaoUnprojectParams()
{
#if CORTAO_PERSPECTIVE_PROJECTION
    vec2 inverseScale = vec2(1.0 / ge_proj[0][0], 1.0 / ge_proj[1][1]);
    vec2 offset = -ge_proj[2].xy * inverseScale;
#else
    vec2 inverseScale = vec2(ge_invProj[0][0], ge_invProj[1][1]);
    vec2 offset = ge_invProj[3].xy;
#endif
    return vec4(2.0 * inverseScale.x, -2.0 * inverseScale.y, offset.x - inverseScale.x, offset.y + inverseScale.y);
}

vec4 GE_CortaoProjectionParams()
{
#if CORTAO_PERSPECTIVE_PROJECTION
    vec2 offset = -ge_proj[2].xy;
#else
    vec2 offset = ge_proj[3].xy;
#endif
    return vec4(0.5 * ge_proj[0][0], -0.5 * ge_proj[1][1], -0.5 + 0.5 * offset.x, -0.5 - 0.5 * offset.y);
}

uint GE_CortaoPackedResolution(ivec2 size) { return uint(size.x) | (uint(size.y) << 16u); }

#endif
