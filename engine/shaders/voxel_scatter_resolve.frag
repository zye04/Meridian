#version 460
#extension GL_EXT_shader_image_int64 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require

layout(set = 0, binding = 1, r64ui) uniform u64image2D scatterImage;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outMotion;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    uint64_t value = imageLoad(scatterImage, p).x;
    if (value == 0ul) {
        discard;
    }
    imageStore(scatterImage, p, u64vec4(0ul));
    gl_FragDepth = uintBitsToFloat(uint(value >> 32));
    outColor = vec4(1.0, 0.0, 1.0, 1.0);
    outMotion = vec2(7.0);
}
