#ifndef CROWN_GLSL
#define CROWN_GLSL

// The crown ellipsoid, shared by mesh.mesh (crown sky visibility) and
// voxel_instance.mesh (the crown fill's depth and escape; voxels only,
// decisions.md "Crown fill"). Uncalled functions compile away: mesh.mesh's
// SPIR-V is the same as with its own copy.
// Tree crowns get no sky inside: leaves deep in the crown see the sky through
// the leaves around them. The crown is the ellipsoid inscribed in the mesh's
// bounding box, a uniform leaf medium; the visibility is its transmittance
// toward the zenith, up-and-outward and low outward (normalized units),
// averaged: a trunk under a lone crown still sees the sky below it.
// Meshes shorter than this are plant tufts (plantOcclusion in mesh.frag).
const float kCrownMinHalfHeight = 2.0;
const float kCrownDensity = 2.5;

// The path length inside the unit sphere along q + t w, t >= 0.
float crownExit(vec3 q, vec3 w) {
    float b = dot(q, w);
    float d = b * b - dot(q, q) + 1.0;
    if (d <= 0.0) {
        return 0.0;
    }
    float root = sqrt(d);
    return max(-b + root - max(-b - root, 0.0), 0.0);
}

float crownVisibility(MeshInfo mesh, vec3 position, vec3 normal) {
    vec3 halfExtent = vec3(mesh.halfExtentX, mesh.halfExtentY, mesh.halfExtentZ);
    if (halfExtent.y < kCrownMinHalfHeight) {
        return 1.0;
    }
    vec3 q = (position - mesh.boundsCenter) / max(halfExtent, vec3(1e-3));
    // Away from the crown's axis; on it (a trunk) the way the surface faces.
    vec2 outward = q.xz + 0.5 * normal.xz;
    outward = dot(outward, outward) > 1e-6 ? normalize(outward) : vec2(0.0);
    float up = crownExit(q, vec3(0.0, 1.0, 0.0));
    float steep = crownExit(q, normalize(vec3(outward.x, 1.0, outward.y)));
    float low = crownExit(q, normalize(vec3(outward.x, 0.3, outward.y)));
    return (exp(-kCrownDensity * up) + exp(-kCrownDensity * steep) +
            exp(-kCrownDensity * low)) / 3.0;
}

// The crown's optical depth from a point toward the sun (mesh space, unit
// sun), through the same uniform leaf medium as crownVisibility.
float crownSunDepth(MeshInfo mesh, vec3 position, vec3 sun) {
    vec3 halfExtent = max(vec3(mesh.halfExtentX, mesh.halfExtentY, mesh.halfExtentZ), vec3(1e-3));
    vec3 q = (position - mesh.boundsCenter) / halfExtent;
    return kCrownDensity * crownExit(q, normalize(sun / halfExtent));
}

// The crown's optical depth toward the sun from a point (as crownSunDepth)
// and the metres to where the sun ray leaves the crown (`toWorld` the
// instance's linear part, `sun` in mesh space, any length): 0, 0 outside
// it or for a mesh too short to be a crown.
vec2 crownSunPath(MeshInfo mesh, vec3 position, vec3 sun, mat3 toWorld) {
    vec3 halfExtent = max(vec3(mesh.halfExtentX, mesh.halfExtentY, mesh.halfExtentZ), vec3(1e-3));
    if (halfExtent.y < kCrownMinHalfHeight) {
        return vec2(0.0);
    }
    vec3 q = (position - mesh.boundsCenter) / halfExtent;
    vec3 w = normalize(sun / halfExtent);
    float t = crownExit(q, w);
    return vec2(kCrownDensity * t, length(toWorld * (halfExtent * w * t)));
}

// Leaf voxels only, and only where the cascades are too coarse for leaves:
// near crowns are triangles with real shadows (0.1 m texels at the
// triangle/voxel switch), and a fill on every triangle pipeline cost 1.1 ms
// at eye height even switched off. The weight follows the cascades' filter
// footprint at the receiver (the normal offset and the tent's half width, at
// the texel of the cascade a receiver that far sits in, its geometric middle
// so it is continuous across cascade boundaries): 0 in ray-traced mode, where
// the shadows resolve leaves; 0 while the footprint is
// under a leaf cluster (~68 m, past the hornbeam's 40-60 m switch band, so
// no tier difference at the switch), 1 once it passes a crown's parts
// (~270 m).
const float kCrownFillLeafCluster = 0.5;  // m
const float kCrownFillCrownPart = 2.0;    // m
// Every cascade has the same texel per metre of radius; a receiver at d sits
// in one of radius d to 4d, whose geometric middle is 2d.
const float kCascadeRadiusPerDistance = 2.0;
float crownFootprintWeight(SceneBuffer scene, vec3 relative) {
    // Read in place: a copy of the cascade struct costs (cascadeCoords).
    float texelPerMetre = scene.sunShadows.cascades[0].texel / scene.sunShadows.cascades[0].radius;
    float footprint = (kShadowNormalOffset + kShadowTentHalfWidth) * kCascadeRadiusPerDistance * texelPerMetre *
                      length(relative);
    return clamp(log2(footprint / kCrownFillLeafCluster) / log2(kCrownFillCrownPart / kCrownFillLeafCluster),
                 0.0, 1.0);
}

float crownFillWeight(SceneBuffer scene, vec3 relative) {
    return scene.shadowMode != 0u ? 0.0 : crownFootprintWeight(scene, relative);
}

#endif
