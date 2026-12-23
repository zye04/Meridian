#version 460
#ifdef MICROMAPS
#extension GL_EXT_opacity_micromap_ray_query_mode : require
#endif
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference_uvec2 : require
// The real-time path tracer (renderer.path-tracing): one fullscreen pass in
// place of the raster scene passes. Every pixel's paths start at the camera;
// it writes the same attachments and depth as those passes, so the clouds,
// DLSS Ray Reconstruction (the denoiser) and the debug views follow as usual.
#define SURFACE_ALL
// Camera rays skim kilometres of 0.5 m cells; shadow rays rarely do.
#define TERRAIN_MARCH_STEPS 1024u
#define TERRAIN_MARCH_HIT_AT_END
#define TERRAIN_MARCH_CURVED
#define SURFACE_FRAGMENT
#ifdef MICROMAPS // set for every pipeline (vulkan_util.cpp): the GPU knows what is leaf (micromap.comp)
layout(constant_id = 90) gl_EnableOpacityMicromapEXT;
#endif
#include "common.glsl"
#include "atmosphere.glsl"
#include "night.glsl"
#include "material.glsl"
#include "terrain.glsl"
#include "lighting.glsl"
#include "placement.glsl"
#include "surface.glsl"
#include "ray_hit.glsl"
#define PATH_MODE kReferenceRadiance
// Paths of one pixel and frame draw from different sequences.
uint pathSample = 0u;
#define PATH_FRAME (pc.scene.frameIndex * 8u + pathSample)
#include "path_tracing.glsl"
#include "moving.glsl"
#include "stand_wind.glsl"
#define DEBUG_ID
#define DEBUG_ID_CONSTANTS_ONLY
#include "debug_id.glsl"

layout(location = 0) in vec3 inViewRay;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outMotion;
layout(location = 3) out vec4 outDiffuseAlbedo;
layout(location = 4) out vec4 outSpecularAlbedo;
layout(location = 5) out vec4 outNormalRoughness;
layout(location = 7) out uvec4 outDebugId;

#include "path_picture.glsl"

void main() {
    Picture picture = pictureAt(uvec2(gl_FragCoord.xy), normalize(inViewRay));
    outColor = vec4(picture.color, 1.0);
    outMotion = picture.motion;
    outDiffuseAlbedo = picture.diffuseAlbedo;
    outSpecularAlbedo = picture.specularAlbedo;
    outNormalRoughness = picture.normalRoughness;
    outDebugId = picture.debugId;
    gl_FragDepth = picture.depth;
}
