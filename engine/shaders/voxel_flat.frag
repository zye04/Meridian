#version 460

// Throwaway control (voxel-scatter-test): voxel_instance.mesh's quads with
// no shading, the same two writes as voxel_scatter_resolve.frag.
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outMotion;

void main() {
    outColor = vec4(1.0, 0.0, 1.0, 1.0);
    outMotion = vec2(7.0);
}
