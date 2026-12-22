// Shared by the cloud resolve and composite: their push constants and the
// reprojection of a cloud by its depth, the camera and the wind. Define
// MERIDIAN_CUSTOM_PUSH_CONSTANTS and include common.glsl first.
#ifndef CLOUDS_TEMPORAL_GLSL
#define CLOUDS_TEMPORAL_GLSL

// Must match CloudConstants in C++.
layout(push_constant) uniform CloudConstants {
    SceneBuffer scene;
    // 0 on the first frame at this resolution: no usable history.
    uint historyValid;
    // The camera is in or near the layer (half-resolution march).
    uint inLayer;
    // Sharpening of the composited clouds, 0 = off.
    float outline;
    // The view march jitters over its whole texel and picks the detail
    // noise mip by the texel's footprint (Effects::cloudFootprint).
    uint footprint;
    // Light inside clouds, for the view march and the sky capture
    // (cloudBaseLight in clouds_march.glsl).
    float baseLight;
    // The cirrus streaks' breakup (cloudCirrusBreakup in clouds_march.glsl).
    float cirrusBreakup;
    // Flat cumulus bases (cloudFlatBase in clouds.glsl).
    float flatBase;
    // The cirrus veil (cloudCirrusVeil in clouds_march.glsl).
    float cirrusVeil;
    // The longer sun march (cloudSunMarch in clouds_march.glsl).
    uint sunMarch;
    // Forward diffuse light (cloudForwardDiffuse in clouds_march.glsl).
    float forwardDiffuse;
    // Most steps through grown clouds (CloudSettings).
    uint steps;
    // Times the sky's light in grown clouds (CloudSettings).
    float skylight;
    // The view march takes one pixel of every block x block, each in its turn, in
    // one block of `rests` a frame.
    uint block;
    uint rests; // 1, 2 or 4
} pc;

// Blocks that lie in different rows of a group take different frames.
int cloudRest(int row) {
    return (pc.rests == 4u ? 2 : 1) * row % int(pc.rests);
}

// The last frame a block was marched in, this one or some before.
uint cloudMarchedIn(ivec2 block, uint frame) {
    uint own = uint(block.x + cloudRest(block.y)) % pc.rests;
    return frame - (frame % pc.rests + pc.rests - own) % pc.rests;
}

// The pixel of a block marched in that frame: Bayer's order, so that the ones
// marched lately lie evenly.
ivec2 cloudTurn(uint frame) {
    uint i = frame / pc.rests % (pc.block * pc.block);
    ivec2 offset = ivec2(0);
    for (uint side = pc.block / 2u; side > 0u; side /= 2u) {
        uint quarter = i % 4u;
        i /= 4u;
        offset += int(side) * ivec2(quarter & 1u, (quarter ^ (quarter >> 1u)) & 1u);
    }
    return offset;
}

// The unjittered view ray through uv, as the march builds it.
vec3 cloudRay(vec2 uv) {
    vec4 nearPoint = inverse(pc.scene.currentViewProjection) * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    return normalize(nearPoint.xyz / nearPoint.w);
}

// Last frame's clip position of the cloud seen at distance d (m) along this
// frame's ray: the same air, moved back by the wind displacement since then,
// seen from the previous camera, each through its own curvature warp (the
// march's rays are straight in the displayed frame). d = 0 (no cloud):
// infinitely far, so only rotation moves it, as the sky.
vec4 cloudPreviousClip(vec3 direction, float d) {
    if (d <= 0.0) {
        return pc.scene.previousViewProjection * vec4(direction, 0.0);
    }
    vec3 displayed = direction * d;
    vec3 previous = vec3(displayed.x, displayed.y + curvatureDrop(pc.scene, displayed), displayed.z) +
                    (pc.scene.cameraPosition - pc.scene.previousCameraPosition);
    previous.xz -= pc.scene.clouds.windDisplacement;
    return pc.scene.previousViewProjection * displayedPosition(pc.scene, previous);
}

#endif
