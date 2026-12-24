// What a surface is made of where a ray meets it. The functions read surfaceIn, which the caller
// fills from the hit (path_tracing.glsl hitSurface). With SURFACE_FRAGMENT textures are read as wide
// as the ray cone is there; without, at their finest level.
#ifndef SURFACE_GLSL
#define SURFACE_GLSL

struct Surface {
    vec3 baseColor;
    float metallic;
    float perceptualRoughness;
    vec3 normal; // shading normal (world space)
};

struct SurfaceInput {
    // Flat world, relative to the camera, and absolute.
    vec3 relativePosition;
    vec3 worldPosition;
    // Across the cone's footprint; zero: the finest level.
    vec3 dpdx;
    vec3 dpdy;
    vec2 uv;
    vec2 uvDx;
    vec2 uvDy;
    vec2 terrainUvDx; // of terrainNormalUv(worldPosition)
    vec2 terrainUvDy;
    vec4 tangent;
    vec3 tint;
};

SurfaceInput surfaceIn;

vec4 sampleTexture(uint index, vec2 uv) {
#ifdef SURFACE_FRAGMENT
    // textureGrad takes no bias: scaling the gradients by 2^bias is the same.
    float scale = exp2(pc.scene.mipBias);
    return textureGrad(textures[nonuniformEXT(index)], uv, surfaceIn.uvDx * scale, surfaceIn.uvDy * scale);
#else
    return textureLod(textures[nonuniformEXT(index)], uv, 0.0);
#endif
}

// The terrain normal map's uv at a flat world position.
vec2 terrainNormalUv(vec3 worldPosition) {
    Terrain terrain = pc.scene.terrain;
    vec2 size = vec2(float(terrain.width), float(terrain.height));
    return (worldPosition.xz / terrain.spacing + 0.5 * (size - 1.0) + 0.5) / size;
}

// The heightfield's normal from the normal map, filtered (trilinear, anisotropic) so distant
// ground doesn't alias.
vec3 terrainNormal() {
    Terrain terrain = pc.scene.terrain;
    vec2 uv = terrainNormalUv(surfaceIn.worldPosition);
#ifdef SURFACE_FRAGMENT
    vec2 xz = textureGrad(textures[terrain.normalTexture], uv, surfaceIn.terrainUvDx,
                          surfaceIn.terrainUvDy).rg;
#else
    vec2 xz = textureLod(textures[terrain.normalTexture], uv, 0.0).rg;
#endif
    // The sampler mirrors like the heights, but a mirrored copy's slopes
    // point the other way.
    xz *= 1.0 - 2.0 * mod(floor(uv), 2.0);
    vec2 slope = -xz / sqrt(max(1.0 - dot(xz, xz), 1e-4));
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}

// Grass, rock and snow chosen by slope and height: the ground while the land is off (land.on).
Surface proceduralTerrain(vec3 normal) {
    const vec3 kGrass = vec3(0.06, 0.13, 0.03);
    const vec3 kRock = vec3(0.20, 0.18, 0.16);
    const vec3 kSnow = vec3(0.80, 0.82, 0.85);

    Terrain terrain = pc.scene.terrain;
    // Flat ground above the snow line, fading in over 40 m.
    float snow = smoothstep(terrain.snowLine, terrain.snowLine + 40.0, surfaceIn.worldPosition.y) *
                 smoothstep(0.6, 0.8, normal.y);
    Surface s;
    s.baseColor = mix(mix(kRock, kGrass, smoothstep(terrain.rockNormalY.x, terrain.rockNormalY.y, normal.y)), kSnow, snow);
    s.metallic = 0.0;
    s.perceptualRoughness = mix(0.9, 0.5, snow);
    s.normal = normal;
    return s;
}

// The material's normal map applied to `normal` at `uv`; `normal` itself without one.
vec3 mappedNormal(Material m, vec3 normal, vec2 uv) {
    if (m.normalTexture != kNoTexture && dot(surfaceIn.tangent.xyz, surfaceIn.tangent.xyz) > 0.0) {
        vec3 t = normalize(surfaceIn.tangent.xyz - normal * dot(normal, surfaceIn.tangent.xyz));
        vec3 b = cross(normal, t) * surfaceIn.tangent.w;
        vec3 n = sampleTexture(m.normalTexture, uv).xyz * 2.0 - 1.0;
        n.xy *= m.normalScale;
        return normalize(mat3(t, b, normal) * n);
    }
    return normal;
}

Surface materialSurface(Material m, vec3 normal) {
    Surface s;
    s.baseColor = m.baseColorFactor.rgb;
    if (m.baseColorTexture != kNoTexture) {
        s.baseColor *= sampleTexture(m.baseColorTexture, surfaceIn.uv).rgb;
    }
    s.baseColor *= surfaceIn.tint;

    // glTF packs roughness in green and metalness in blue.
    s.metallic = m.metallicFactor;
    s.perceptualRoughness = m.roughnessFactor;
    if (m.metallicRoughnessTexture != kNoTexture) {
        vec4 mr = sampleTexture(m.metallicRoughnessTexture, surfaceIn.uv);
        s.perceptualRoughness *= mr.g;
        s.metallic *= mr.b;
    }
    s.normal = mappedNormal(m, normal, surfaceIn.uv);
    return s;
}

#endif
