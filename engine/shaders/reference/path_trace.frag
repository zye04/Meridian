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

// sky.frag without its clouds: the cloud pass draws those over it.
vec3 skyBehind(vec3 direction) {
    vec3 camera = atmospherePosition(pc.scene.cameraPosition);
    float height = length(camera);
    if (height >= pc.scene.atmosphere.topRadius) {
        return vec3(0.0);
    }
    vec3 luminance = skyLuminance(camera, direction) + sunAndMoon(camera, direction);
    return luminance * pc.scene.sunIlluminance * pc.scene.exposure.exposure;
}

// How far the wind moved the surface since last frame (world space).
vec3 windMotion(PathStart start) {
    if (!start.terrain && start.instance == kPatchInstance) {
        LandLook land = pc.scene.radiance.land;
        if (start.part == 0u || start.objectPosition.y <= 0.0) {
            return vec3(0.0);
        }
        float sway = land.stands.tints[2u * ((start.part & 0xFFFFu) - 1u) + 1u].w * land.sway;
        if (sway <= 0.0) {
            return vec3(0.0);
        }
        // As land_stands.comp leans it, now and a frame ago.
        vec2 foot = start.objectPosition.xz;
        float size = length(start.stalk), far = length(start.relative), height = unpackHalf2x16(start.part).y;
        vec2 change = standLean(pc.scene.wind, foot, height, sway, far) - standLean(pc.scene.previousWind, foot, height, sway, far);
        vec3 axis = start.stalk / size, by = vec3(change.x, 0.0, change.y);
        return (by - axis * dot(axis, by)) * size * start.objectPosition.y;
    }
    if (start.terrain || start.instance < kPlacedBase || uvec2(pc.scene.moving) == uvec2(0u)) {
        return vec3(0.0);
    }
    uint index = start.instance - kPlacedBase;
    PlacedInstance placed = pc.scene.placedInstances.placed[index];
    uint plantId = pc.scene.prototypes.prototypes[placed.prototype].plant;
    if (plantId == 0u) {
        return vec3(0.0);
    }
    MovingBuffer moving = pc.scene.moving;
    MovingPlant plant = moving.plants.plants[plantId - 1u];
    uint part = start.part == 0u ? plant.stem : start.part;
    PlantWind now = plantWind(moving, pc.scene.wind, placed, index, pc.scene.cameraPosition);
    PlantWind then = plantWind(moving, pc.scene.previousWind, placed, index,
                               pc.scene.previousCameraPosition);
    vec3 moved = applyRigid(partPose(moving, now, plant, part), start.objectPosition) -
                 applyRigid(partPose(moving, then, plant, part), start.objectPosition);
    return rotateByQuaternion(placedRotation(placed), moved * placedScale(placed));
}

void main() {
    // Packed by Renderer::Impl::drawPathTraced.
    uint maxBounces = pc.drawList & 0xFFu;
    uint samples = pc.drawList >> 8u;
    float cap = pc.value;

    vec3 direction = normalize(inViewRay);
    vec3 origin = pc.scene.cameraPosition;
    uvec2 pixel = uvec2(gl_FragCoord.xy);
    float pixelAngle = 2.0 * pc.scene.inverseResolution.y / abs(pc.scene.projectionScale.y);
#ifdef PATH_FIRST
    groundFinest = 0.25 * pixelAngle; // half a pixel shows, as noise along the ridges
#endif

    PathStart start;
    vec3 color = vec3(0.0);
    for (uint i = 0u; i < samples; ++i) {
        pathSample = i;
        pathCone = PathCone(0.0, pixelAngle);
        vec3 value = tracePath(origin, direction, pixel, maxBounces, false, cap, start);
        color += any(isnan(value)) || any(isinf(value)) ? vec3(0.0) : value;
        if (!start.hit) {
            break;
        }
    }
    color /= float(samples);

    outDebugId = uvec4(0u);
    if (!start.hit) {
        color = skyBehind(direction);
        vec4 current = pc.scene.currentViewProjection * vec4(direction, 0.0);
        vec4 previous = pc.scene.previousViewProjection * vec4(direction, 0.0);
        outMotion = (previous.xy / previous.w - current.xy / current.w) * 0.5;
        outNormalRoughness = vec4(0.0);
        gl_FragDepth = 0.0;
    } else {
        // Terrain is hit on the round planet, objects on the flat map (they
        // stand close enough).
        vec4 current = pc.scene.currentViewProjection *
                       (start.terrain ? displayedPosition(pc.scene, start.relative)
                                      : vec4(start.relative, 1.0));
        vec3 before = start.relative + (pc.scene.cameraPosition - pc.scene.previousCameraPosition) -
                      windMotion(start);
        vec4 previous = pc.scene.previousViewProjection *
                        (start.terrain ? displayedPosition(pc.scene, before) : vec4(before, 1.0));
        outMotion = (previous.xy / previous.w - current.xy / current.w) * 0.5;
        outNormalRoughness = vec4(start.normal, start.perceptualRoughness);
        gl_FragDepth = current.z / current.w;
        // No cluster: the rays hit whole meshes.
        outDebugId = uvec4((start.terrain ? kDebugTerrain : kDebugTriangles) << 24u |
                               (start.instance & 0xFFFFFFu),
                           ~0u, floatBitsToUint(length(start.relative)), start.material);
    }
    outColor = vec4(min(color, vec3(kMaxExposedLuminance)), 1.0);
    outDiffuseAlbedo = vec4(start.diffuseAlbedo, 1.0);
    outSpecularAlbedo = vec4(start.specularAlbedo, 1.0);
}
