// Shared by the cloud resolve and composite: their push constants and the
// reprojection of a cloud by its depth, the camera and the wind. Define
// MERIDIAN_CUSTOM_PUSH_CONSTANTS and include common.glsl first.
#ifndef CLOUDS_TEMPORAL_GLSL
#define CLOUDS_TEMPORAL_GLSL

// The blocks marched this frame (clouds_plan.comp), after the size of the dispatch
// that does.
layout(buffer_reference, std430, buffer_reference_align = 4) buffer CloudMarchList {
    uint groups;
    uint groupsY;
    uint groupsZ;
    uint count;
    uint blocks[]; // x | y << 16
};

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
    // this share of the blocks a frame.
    uint block;
    float share; // up to 1
    CloudMarchList list;
    // How many times that may be halved where clouds are even and change little.
    uint restMost;
    // The shares of all frames so far, added up (modulo 8).
    float shares;
    // Which layers are marched, a bit each.
    uint layers;
    // High clouds far above have a picture of their own (clouds_march.comp): 0 there is
    // none, 1 this is it, 2 it goes with this one.
    uint far;
    // So many of the last frames together moved the view less than half a pixel.
    uint stillFor;
} pc;

// What is known of a block: how many times it was marched (15 bits), the last frame
// it was (14 bits), and how many times its share of frames is halved.
uint cloudBlockTurn(uint state) {
    return state & 0x7fffu;
}

// Set while all of a block of the far clouds' picture is hidden (clouds_plan.comp).
const uint kCloudBlockHidden = 0x8000u;

bool cloudBlockFresh(uint state) {
    return (state >> 16u & 0x3fffu) == (pc.scene.frameIndex & 0x3fffu);
}

// Frames since it was marched.
uint cloudBlockAge(uint state) {
    return (pc.scene.frameIndex - (state >> 16u)) & 0x3fffu;
}

uint cloudBlockState(uint turn, uint halved) {
    return (turn & 0x7fffu) | (pc.scene.frameIndex & 0x3fffu) << 16u | halved << 30u;
}

// Whether a block has its turn: as the shares add up, each block's comes round once
// for every whole one, blocks spread evenly over the frames between.
bool cloudBlockDue(uint state, uint order) {
    float halved = exp2(-float(min(state >> 30u, pc.restMost)));
    return fract(pc.shares * halved + (float(order) + 0.5) / 64.0) < pc.share * halved;
}

// 0-63, each once in 8 x 8 blocks, those side by side far apart: the blocks of any
// stretch of it, a half or an eighth, lie evenly.
uint cloudBlockOrder(ivec2 block) {
    uint order = 0u;
    for (int bit = 0; bit < 3; ++bit) {
        uint x = uint(block.x) >> bit & 1u;
        uint y = uint(block.y) >> bit & 1u;
        order |= ((x ^ y) << 1u | y) << (2 * (2 - bit));
    }
    return order;
}

// The pixel of a block marched at a turn: Bayer's order, so that the ones marched
// lately lie evenly.
ivec2 cloudTurn(uint turn) {
    uint i = turn % (pc.block * pc.block);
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
