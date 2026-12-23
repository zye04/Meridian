#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
// The depth path_trace.rgen has left with each pixel's ray, into the picture's depth.
void main() {
    uvec2 pixel = uvec2(gl_FragCoord.xy);
    gl_FragDepth = pc.scene.radiance.rays.rays[pixel.y * uint(round(1.0 / pc.scene.inverseResolution.x)) + pixel.x].depth;
}
