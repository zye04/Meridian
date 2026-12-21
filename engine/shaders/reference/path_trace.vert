#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Fullscreen triangle with the view ray of each pixel's jittered sample
// position (sky.vert's is unjittered).

layout(location = 0) out vec3 outViewRay;

void main() {
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    vec2 ndc = uv * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);

    vec4 nearPoint = inverse(pc.scene.viewProjection) * vec4(ndc, 1.0, 1.0);
    outViewRay = nearPoint.xyz / nearPoint.w;
}
