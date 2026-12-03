// Material and terrain surface evaluation, shared by the raster path
// (mesh.frag, SURFACE_FRAGMENT) and the reference path tracer (reference.comp,
// SURFACE_ALL: both the terrain and the object functions). The functions read
// surfaceIn, which the caller fills: from varyings and screen derivatives on
// the raster path, from the hit (zero derivatives) on a ray.
#ifndef SURFACE_GLSL
#define SURFACE_GLSL

struct SurfaceInput {
    // Flat world, relative to the camera, and absolute.
    vec3 relativePosition;
    vec3 worldPosition;
    // Screen derivatives of relativePosition (zero on a ray: finest mip).
    vec3 dpdx;
    vec3 dpdy;
    vec2 uv;
    // Screen derivatives for texture LOD (zero on a ray) of uv and of
    // terrainNormalUv(worldPosition). The forward raster path takes them per
    // 2x2 quad (dFdxCoarse), as the implicit LOD they replace did.
    vec2 uvDx;
    vec2 uvDy;
    vec2 terrainUvDx;
    vec2 terrainUvDy;
    vec4 tangent;
    vec3 tint;
    // Object-space height over the mesh top, 0..1 (plant base occlusion).
    float height;
    float streamFade;
    float crownVisibility;
};

SurfaceInput surfaceIn;

// ---------------------------------------------------------------- Surface

// The raster path filters by the pixel's footprint; a ray hit samples the
// finest level, and averaging many jittered samples per pixel is the
// footprint integral that mipmapping approximates.
vec4 sampleGrad(uint index, vec2 uv, vec2 dx, vec2 dy) {
    // textureGrad takes no bias: scaling the gradients by 2^bias is the same.
    float scale = exp2(pc.scene.mipBias);
    return textureGrad(textures[nonuniformEXT(index)], uv, dx * scale, dy * scale);
}

// The raster path filters by the pixel's footprint, from explicit gradients
// (the visibility resolve has no pixel quad to take them from); a ray hit
// samples the finest level, and averaging many jittered samples per pixel is
// the footprint integral that mipmapping approximates.
vec4 sampleTexture(uint index, vec2 uv) {
#ifdef SURFACE_FRAGMENT
    return sampleGrad(index, uv, surfaceIn.uvDx, surfaceIn.uvDy);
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

// The heightfield's normal from the normal map, filtered (trilinear,
// anisotropic) so distant ground doesn't alias; per pixel, because vertex
// normals would change with the LOD. Near the camera the detail
// displacement's slope is added.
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
    float weight = terrainDetailWeight(terrain, length(surfaceIn.relativePosition));
    if (weight > 0.0) {
        slope += weight * terrainDetail(surfaceIn.worldPosition.xz).yz;
    }
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}

#if defined(TERRAIN) || defined(SURFACE_ALL)
#include "grass.glsl"
// Flat ground above the snow line, fading in over 40 m.
float snowCover(vec3 normal) {
    float snowLine = pc.scene.terrain.snowLine;
    return smoothstep(snowLine, snowLine + 40.0, surfaceIn.worldPosition.y) *
           smoothstep(0.6, 0.8, normal.y);
}

// Grass, rock and snow chosen by slope and height: the terrain's fallback
// when no TerrainMaterial is set.
Surface proceduralTerrain(vec3 normal) {
    const vec3 kGrass = vec3(0.06, 0.13, 0.03);
    const vec3 kRock = vec3(0.20, 0.18, 0.16);
    const vec3 kSnow = vec3(0.80, 0.82, 0.85);

    Surface s;
    Terrain terrain = pc.scene.terrain;
    s.baseColor = mix(kRock, kGrass,
                      smoothstep(terrain.rockNormalY.x, terrain.rockNormalY.y, normal.y));
    float snow = snowCover(normal);
    s.baseColor = mix(s.baseColor, kSnow, snow);
    s.alpha = 1.0;
    s.metallic = 0.0;
    s.sunShadow = 1.0;
    s.perceptualRoughness = mix(0.9, 0.5, snow);
    s.occlusion = 1.0;
    s.microOcclusion = 1.0;
    s.emissive = vec3(0.0);
    s.normal = normal;
    return s;
}

// ---------------------------------------------------------------- Terrain
// Scanned ground layers projected in world space. Every sample uses
// explicit gradients so layers can be skipped per pixel without breaking
// mip selection. Texture coordinates come from the relative position plus
// the camera position wrapped by the layer's period (renderer_frame.cpp):
// world coordinates would lose float precision kilometers from the origin
// (stepping and jittering in motion), and everything below is periodic
// with that period, so a wrap changes nothing on screen.

struct TerrainTexel {
    vec3 baseColor;
    vec3 normal; // world space
    vec2 occlusionRoughness;
    float microOcclusion;
    float height;
};

TerrainTexel mixTexels(TerrainTexel a, TerrainTexel b, float t) {
    TerrainTexel r;
    r.baseColor = mix(a.baseColor, b.baseColor, t);
    r.normal = normalize(mix(a.normal, b.normal, t));
    r.occlusionRoughness = mix(a.occlusionRoughness, b.occlusionRoughness, t);
    r.microOcclusion = mix(a.microOcclusion, b.microOcclusion, t);
    r.height = mix(a.height, b.height, t);
    return r;
}

// Megascans ground AO also bakes the scan's large-scale occlusion (layer
// means 0.5-0.7), which the micro shadow turned into blotches across open
// ground at low sun. Relative to the layer's mean (its last mip) only the
// cavities darker than average shadow the sun.
float terrainMicroOcclusion(TerrainLayer layer, float occlusion) {
    float mean = textureLod(textures[nonuniformEXT(layer.arm)], vec2(0.5), 16.0).r;
    return mix(1.0, clamp(occlusion / max(mean, 1e-3), 0.0, 1.0), layer.occlusionStrength);
}


// Hex-tiling (Mikkelsen 2022, "Practical Real-Time Hex-Tiling", JCGT;
// ported from github.com/mmikk/hextile-demo): each point blends three
// randomly rotated and offset copies of the texture on a hex grid, so no
// repetition shows at a distance. The blend favors the brighter copy
// instead of averaging, which keeps the texture's contrast (no mush).
const float kHexFallOffContrast = 0.6;
const float kHexExponent = 7.0;
// Grid scale relative to the texture: the reference's sqrt(12) cells per
// repeat make most of the surface a blend of copies (visible ghosting); one
// cell per repeat shows seams; two keeps blend zones thin without seams.
const float kHexCellsPerRepeat = 2.0;
// The wrap period in cells: 512 columns (256 repeats along u) by 592 rows
// (592 * sqrt(3)/4 = 256.3 repeats along v). These and kHexCellsPerRepeat
// must match gpu_types.h.
const int kHexWrapColumns = 512;
const int kHexWrapRows = 592;

// Rounds toward minus infinity (b > 0); integer division truncates.
int floorDiv(int a, int b) {
    return (a >= 0 ? a : a - b + 1) / b;
}

// A cell's index wrapped to the period, centered on the origin (identity
// within half a period), so every cell's rotation and offset repeat with
// it. Moving one period along v is the lattice step (-296, 592).
ivec2 wrapHexVertex(ivec2 v) {
    int rows = floorDiv(v.y + kHexWrapRows / 2, kHexWrapRows);
    v += rows * ivec2(kHexWrapRows / 2, -kHexWrapRows);
    v.x -= floorDiv(2 * v.x + v.y + kHexWrapColumns, 2 * kHexWrapColumns) * kHexWrapColumns;
    return v;
}

// Integer hashes (terrain.glsl) of the wrapped cell index: sin-based hashes
// and the reference's mod(x * y, 2 pi) rotation amplify last-bit float
// differences, so their tiles changed with the compiler, the GPU or any
// unrelated edit. Seeds 0-3 are the detail noise's.
vec2 hexHash(ivec2 vertex) {
    return vec2(terrainHash(vertex, 16u), terrainHash(vertex, 17u));
}

mat2 hexRotation(ivec2 vertex) {
    float angle = (terrainHash(vertex, 18u) * 2.0 - 1.0) * kPi;
    float c = cos(angle);
    float s = sin(angle);
    return mat2(c, -s, s, c);
}

// Applies the same tile placement to every map of a layer.
struct HexTiles {
    vec2 uv[3];
    vec2 dx[3];
    vec2 dy[3];
    mat2 rotation[3];
    vec3 barycentric;
};

HexTiles hexTiles(vec2 uv, vec2 dx, vec2 dy) {
    vec2 skewed = (uv * kHexCellsPerRepeat) * mat2(1.0, -0.57735027, 0.0, 1.15470054);
    ivec2 base = ivec2(floor(skewed));
    vec3 t = vec3(fract(skewed), 0.0);
    t.z = 1.0 - t.x - t.y;
    float s = step(0.0, -t.z);
    float s2 = 2.0 * s - 1.0;
    ivec2 is = ivec2(s);

    HexTiles tiles;
    tiles.barycentric = vec3(-t.z * s2, s - t.y * s2, s - t.x * s2);
    ivec2 vertices[3] = ivec2[3](base + is, base + ivec2(is.x, 1 - is.y),
                                 base + ivec2(1 - is.x, is.y));
    for (int i = 0; i < 3; ++i) {
        vec2 center = (vec2(vertices[i]) * mat2(1.0, 0.5, 0.0, 1.0 / 1.15470054)) /
                      kHexCellsPerRepeat;
        ivec2 wrapped = wrapHexVertex(vertices[i]);
        // A period along v isn't a whole number of texture repeats, so the
        // copy is placed from the wrapped cell's center.
        vec2 wrappedCenter = (vec2(wrapped) * mat2(1.0, 0.5, 0.0, 1.0 / 1.15470054)) /
                             kHexCellsPerRepeat;
        mat2 rotation = hexRotation(wrapped);
        tiles.uv[i] = rotation * (uv - center) + wrappedCenter + hexHash(wrapped);
        tiles.dx[i] = rotation * dx;
        tiles.dy[i] = rotation * dy;
        tiles.rotation[i] = rotation;
    }
    return tiles;
}

// A scan's normal map also holds bumps about the size of the tile. Once a
// pixel covers a good part of a tile, only those remain after filtering and
// they repeat as a visible grid, so normals fade out with the footprint
// (in tiles).
float normalFade(vec2 dx, vec2 dy) {
    return 1.0 - smoothstep(0.02, 0.2, max(length(dx), length(dy)));
}

// Tangent-space normal as a height derivative, the form that blends and
// rotates correctly (Mikkelsen's surface gradient framework).
vec2 normalToDerivative(vec3 n) {
    vec3 a = abs(n);
    return -n.xy / max(a.z, max(a.x, a.y) / 128.0);
}

// World offset of the parallax hit; every layer is sampled there (set by
// terrainSurface before the layers are read).
vec3 terrainParallax = vec3(0.0);

vec3 layerPosition(TerrainLayer layer) {
    return surfaceIn.relativePosition + vec3(layer.offset[0], layer.offset[1], layer.offset[2]) +
           terrainParallax;
}

// Top-down projection, uv = (x, -z): tangent +X, bitangent -Z, normal +Y.
TerrainTexel samplePlanar(TerrainLayer layer, vec3 normal, vec3 dpdx, vec3 dpdy) {
    float scale = 1.0 / layer.tileSize;
    vec3 position = layerPosition(layer);
    HexTiles tiles = hexTiles(vec2(position.x, -position.z) * scale,
                              vec2(dpdx.x, -dpdx.z) * scale,
                              vec2(dpdy.x, -dpdy.z) * scale);

    vec3 colors[3];
    vec3 luminance;
    for (int i = 0; i < 3; ++i) {
        colors[i] = sampleGrad(layer.baseColor, tiles.uv[i], tiles.dx[i], tiles.dy[i]).rgb;
        luminance[i] = dot(colors[i], vec3(0.299, 0.587, 0.114));
    }
    // One set of weights for every map keeps color, height and normals of
    // the layer coherent.
    vec3 w = mix(vec3(1.0), luminance, kHexFallOffContrast) *
             pow(tiles.barycentric, vec3(kHexExponent));
    w /= w.x + w.y + w.z;
    // Inside a cell one copy dominates; skipping the others' remaining
    // maps saves most of the cost with no visible change.
    w *= step(0.02, w);
    w /= w.x + w.y + w.z;

    TerrainTexel texel;
    texel.baseColor = colors[0] * w.x + colors[1] * w.y + colors[2] * w.z;
    texel.occlusionRoughness = vec2(0.0);
    texel.height = 0.0;
    vec2 derivative = vec2(0.0);
    for (int i = 0; i < 3; ++i) {
        if (w[i] == 0.0) {
            continue;
        }
        texel.occlusionRoughness +=
            sampleGrad(layer.arm, tiles.uv[i], tiles.dx[i], tiles.dy[i]).rg * w[i];
        texel.height += sampleGrad(layer.height, tiles.uv[i], tiles.dx[i], tiles.dy[i]).r * w[i];
        vec3 n = sampleGrad(layer.normal, tiles.uv[i], tiles.dx[i], tiles.dy[i]).xyz * 2.0 - 1.0;
        // OpenGL-style maps point green up the image, which is -v here.
        n.y = -n.y;
        // Back from the tile's rotated frame to the layer's.
        derivative += (normalToDerivative(n) * tiles.rotation[i]) * w[i];
    }
    derivative *= normalFade(tiles.dx[0], tiles.dy[0]);
    vec3 n = normalize(vec3(-derivative, 1.0));
    vec3 t = normalize(vec3(1, 0, 0) - normal * normal.x);
    texel.normal = normalize(mat3(t, cross(normal, t), normal) * n);
    texel.microOcclusion = terrainMicroOcclusion(layer, texel.occlusionRoughness.x);
    texel.occlusionRoughness.x = mix(1.0, texel.occlusionRoughness.x, layer.occlusionStrength);
    texel.baseColor *= vec3(layer.albedoScale[0], layer.albedoScale[1], layer.albedoScale[2]);
    return texel;
}

// One hex-tiled side projection of the triplanar rock (same weights as
// samplePlanar). n is in the map's frame: u across, green up the image.
void sampleHexSide(TerrainLayer layer, vec2 uv, vec2 dx, vec2 dy, out vec3 color, out vec2 arm,
                   out float height, out vec3 n) {
    HexTiles tiles = hexTiles(uv, dx, dy);
    vec3 colors[3];
    vec3 luminance;
    for (int i = 0; i < 3; ++i) {
        colors[i] = sampleGrad(layer.baseColor, tiles.uv[i], tiles.dx[i], tiles.dy[i]).rgb;
        luminance[i] = dot(colors[i], vec3(0.299, 0.587, 0.114));
    }
    vec3 w = mix(vec3(1.0), luminance, kHexFallOffContrast) *
             pow(tiles.barycentric, vec3(kHexExponent));
    w /= w.x + w.y + w.z;
    w *= step(0.02, w);
    w /= w.x + w.y + w.z;

    color = colors[0] * w.x + colors[1] * w.y + colors[2] * w.z;
    arm = vec2(0.0);
    height = 0.0;
    vec2 derivative = vec2(0.0);
    for (int i = 0; i < 3; ++i) {
        if (w[i] == 0.0) {
            continue;
        }
        arm += sampleGrad(layer.arm, tiles.uv[i], tiles.dx[i], tiles.dy[i]).rg * w[i];
        height += sampleGrad(layer.height, tiles.uv[i], tiles.dx[i], tiles.dy[i]).r * w[i];
        vec3 tn = sampleGrad(layer.normal, tiles.uv[i], tiles.dx[i], tiles.dy[i]).xyz * 2.0 - 1.0;
        // The tiles rotate in (u, v); the map's green points along -v.
        tn.y = -tn.y;
        derivative += (normalToDerivative(tn) * tiles.rotation[i]) * w[i];
    }
    derivative *= normalFade(tiles.dx[0], tiles.dy[0]);
    vec3 nv = normalize(vec3(-derivative, 1.0));
    n = vec3(nv.x, -nv.y, nv.z);
}

// Triplanar projection with the Whiteout normal blend and per-side handedness
// correction (Ben Golus, "Normal Mapping for a Triplanar Shader"). The sides
// are hex-tiled so cliffs show no tile grid; the top keeps plain tiles with a
// 4x macro sample far away (its uv, (x, z), doesn't match the hex row
// period). `scaleMul` must be a whole number: it scales the uv, and the
// wrapped offsets stay seamless only for whole multiples of the hex period.
TerrainTexel sampleTriplanar(TerrainLayer layer, float scaleMul, vec3 normal, vec3 dpdx,
                             vec3 dpdy) {
    float scale = scaleMul / layer.tileSize;
    vec3 blend = pow(abs(normal), vec3(4.0));
    blend /= blend.x + blend.y + blend.z;
    blend *= step(0.01, blend);
    blend /= blend.x + blend.y + blend.z;
    vec3 axisSign = vec3(normal.x < 0.0 ? -1.0 : 1.0, normal.y < 0.0 ? -1.0 : 1.0,
                         normal.z < 0.0 ? -1.0 : 1.0);
    // Flipping u on the back sides keeps the textures unmirrored.
    vec2 flip[3] = vec2[3](vec2(axisSign.x, 1.0), vec2(axisSign.y, 1.0),
                           vec2(-axisSign.z, 1.0));
    // v runs against the world axis so green (up the image, -v) points
    // along +y on the sides and +z on top, as the Whiteout swizzles expect;
    // it also keeps cliffs upright.
    const vec2 kV = vec2(1.0, -1.0);
    vec3 position = layerPosition(layer);
    vec2 uvs[3] = vec2[3](position.zy * kV, position.xz * kV, position.xy * kV);
    vec2 dxs[3] = vec2[3](dpdx.zy * kV, dpdx.xz * kV, dpdx.xy * kV);
    vec2 dys[3] = vec2[3](dpdy.zy * kV, dpdy.xz * kV, dpdy.xy * kV);

    TerrainTexel texel;
    texel.baseColor = vec3(0.0);
    texel.occlusionRoughness = vec2(0.0);
    texel.height = 0.0;
    vec3 tangentNormals[3] = vec3[3](vec3(0.0, 0.0, 1.0), vec3(0.0, 0.0, 1.0), vec3(0.0, 0.0, 1.0));
    for (int axis = 0; axis < 3; ++axis) {
        if (blend[axis] == 0.0) {
            continue;
        }
        vec2 uv = uvs[axis] * flip[axis] * scale;
        vec2 dx = dxs[axis] * flip[axis] * scale;
        vec2 dy = dys[axis] * flip[axis] * scale;
        vec3 color;
        vec2 arm;
        float height;
        vec3 n;
        if (axis == 1) {
            color = sampleGrad(layer.baseColor, uv, dx, dy).rgb;
            // Far away the top's tiles repeat as a grid: the base color mixes
            // in the same texture at 4x the tile size (a whole number of
            // repeats per wrap period), and the tile-sized bumps of the
            // normal map fade sooner than on the hex-tiled layers.
            float far = smoothstep(0.01, 0.06, max(length(dx), length(dy)));
            if (far > 0.0) {
                vec3 macro = sampleGrad(layer.baseColor, uv * 0.25 + 0.5, dx * 0.25, dy * 0.25).rgb;
                color = mix(color, macro, 0.7 * far);
            }
            arm = sampleGrad(layer.arm, uv, dx, dy).rg;
            height = sampleGrad(layer.height, uv, dx, dy).r;
            n = sampleGrad(layer.normal, uv, dx, dy).xyz * 2.0 - 1.0;
            n.xy *= 1.0 - far;
        } else {
            sampleHexSide(layer, uv, dx, dy, color, arm, height, n);
        }
        texel.baseColor += color * blend[axis];
        texel.occlusionRoughness += arm * blend[axis];
        texel.height += height * blend[axis];
        n.x *= flip[axis].x;
        tangentNormals[axis] = n;
    }
    vec3 nx = tangentNormals[0];
    vec3 ny = tangentNormals[1];
    vec3 nz = tangentNormals[2];
    nx = vec3(nx.xy + normal.zy, abs(normal.x) * nx.z * axisSign.x);
    ny = vec3(ny.xy + normal.xz, abs(normal.y) * ny.z * axisSign.y);
    nz = vec3(nz.xy + normal.xy, abs(normal.z) * nz.z * axisSign.z);
    texel.normal = normalize(nx.zyx * blend.x + ny.xzy * blend.y + nz.xyz * blend.z);
    texel.microOcclusion = terrainMicroOcclusion(layer, texel.occlusionRoughness.x);
    texel.occlusionRoughness.x = mix(1.0, texel.occlusionRoughness.x, layer.occlusionStrength);
    texel.baseColor *= vec3(layer.albedoScale[0], layer.albedoScale[1], layer.albedoScale[2]);
    return texel;
}

// Height-based blend weight of b over a (Mishkinis, "Advanced Terrain
// Texture Splatting"): near the border the taller texel wins, so needles
// fill the gaps between stones instead of cross-fading.
float heightBlend(float heightA, float heightB, float t, float kDepth) {
    float top = max(heightA + 1.0 - t, heightB + t) - kDepth;
    float a = max(heightA + 1.0 - t - top, 0.0);
    float b = max(heightB + t - top, 0.0);
    return b / (a + b);
}

// Repeats every `period` cells: lattice points are wrapped to the period,
// centered on the origin, then hashed as integers (see hexHash).
float periodicHash(ivec2 cell, int period, uint seed) {
    ivec2 wrapped = ivec2(cell.x - period * floorDiv(cell.x + period / 2, period),
                          cell.y - period * floorDiv(cell.y + period / 2, period));
    return terrainHash(wrapped, seed);
}

float valueNoise(vec2 p, int period, uint seed) {
    ivec2 cell = ivec2(floor(p));
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(periodicHash(cell, period, seed),
                   periodicHash(cell + ivec2(1, 0), period, seed), f.x),
               mix(periodicHash(cell + ivec2(0, 1), period, seed),
                   periodicHash(cell + ivec2(1, 1), period, seed), f.x),
               f.y);
}

// The ground's noise cell (m) and its wrap in cells; must match
// gpu_types.h. Every octave's scale divides or multiplies the wrap evenly.
const float kNoiseCell = 40.0;
const int kNoiseWrapCells = 100;
// swardGrain's contrast at full strength (fitted against the reference's
// band contrast, decisions.md "Sward grain").
const float kSwardGrainAmplitude = 0.6;

// Value noise in kNoiseCell units at `scale` cells per cell (scale * 100
// must be a whole number).
float groundNoise(vec2 p, float scale, uint seed) {
    return valueNoise(p * scale, int(round(float(kNoiseWrapCells) * scale)), seed);
}

// Two octaves, the second on the lattice turned 45 degrees (and scaled by
// sqrt 2): it maps the wrap's lattice onto itself, so the sum stays periodic,
// and the two grids' axes don't line up. Contrast re-expanded around 0.5.
float rotatedFbm(vec2 p, float scale, uint seed) {
    vec2 r = vec2(p.x + p.y, p.y - p.x);
    float n = 0.6 * groundNoise(p, scale, seed) + 0.4 * groundNoise(r, scale, seed + 50u);
    return clamp(0.5 + (n - 0.5) * 1.5, 0.0, 1.0);
}

// The ground's patch and border-edge noise. A single lattice of value noise,
// thresholded, draws blocky axis-aligned borders, so both are rotated fBm of
// one shared domain warp (+-30 m, periodic noise, so still periodic).
void groundPatches(vec2 p, out float patches, out float edge) {
    vec2 warp = vec2(groundNoise(p, 0.5, 40u), groundNoise(p, 0.5, 41u)) - 0.5;
    vec2 q = p + 1.5 * warp;
    patches = rotatedFbm(q, 1.0, 21u);
    edge = (rotatedFbm(q, 8.0, 23u) - 0.5) * 0.5;
}

// The forest layer's density at this pixel, 0..1: placement.comp's
// PLACEMENT_FOREST bake (the trees' integer rule at each geo texel's centre)
// filtered bilinearly. -1 without a forest layer or outside the
// heightfield's crop, where nothing is placed.
float forestDensity(Terrain terrain) {
    vec2 size = vec2(terrain.width, terrain.height);
    vec2 halfSize = 0.5 * (size - 1.0) * terrain.spacing;
    if (terrain.forestEnabled == 0u ||
        any(greaterThan(abs(surfaceIn.worldPosition.xz), halfSize))) {
        return -1.0;
    }
    vec2 uv = (surfaceIn.worldPosition.xz / terrain.spacing + 0.5 * size) / size;
    return textureLod(textures[terrain.forestTexture], uv, 0.0).r;
}

// The sward's placement layer's density at this pixel, 0..1 (the same bake
// as forestDensity, 8-bit); 0 without one or outside the crop.
float swardDensity(Terrain terrain) {
    vec2 size = vec2(terrain.width, terrain.height);
    vec2 halfSize = 0.5 * (size - 1.0) * terrain.spacing;
    if ((terrain.swardEnabled & 1u) == 0u ||
        any(greaterThan(abs(surfaceIn.worldPosition.xz), halfSize))) {
        return 0.0;
    }
    vec2 uv = (surfaceIn.worldPosition.xz / terrain.spacing + 0.5 * size) / size;
    return textureLod(textures[terrain.swardTexture], uv, 0.0).r;
}

// Laplacian of the ground height (1/m) over ~24 m, from the normal map's
// divergence: > 0 in hollows and valley bottoms, < 0 on ridges. On the
// Napf's ground under 12 degrees the 10th/90th percentiles are about
// -0.02/+0.017 (at 12 m steps from the 2 m data).
float groundCurvature(Terrain terrain) {
    const float kStep = 12.0;
    vec2 size = vec2(float(terrain.width), float(terrain.height));
    vec2 uv = (surfaceIn.worldPosition.xz / terrain.spacing + 0.5 * (size - 1.0) + 0.5) / size;
    vec2 d = kStep / terrain.spacing / size;
    uint t = terrain.normalTexture;
    float lod = log2(kStep / terrain.spacing);
    float dx = textureLod(textures[t], uv + vec2(d.x, 0.0), lod).r -
               textureLod(textures[t], uv - vec2(d.x, 0.0), lod).r;
    float dz = textureLod(textures[t], uv + vec2(0.0, d.y), lod).g -
               textureLod(textures[t], uv - vec2(0.0, d.y), lod).g;
    return -(dx + dz) / (2.0 * kStep);
}

// b over a by height (heightBlend); a is skipped while hasA is false.
TerrainTexel overlay(TerrainTexel a, bool hasA, TerrainTexel b, float t, float depth) {
    return hasA ? mixTexels(a, b, heightBlend(a.height, b.height, t, depth)) : b;
}

// The role's variant (an index into the layers) picked by ~200 m noise, and
// the blend toward the next one.
uint roleVariant(uint role, vec2 p, out float t) {
    uint first = pc.scene.terrain.roles[role] & 0xFFu;
    uint count = pc.scene.terrain.roles[role] >> 8u;
    float n = clamp((groundNoise(p, 0.2, 30u + role) - 0.2) / 0.6, 0.0, 0.9999) * float(count);
    uint i = uint(n);
    t = i + 1u < count ? smoothstep(0.8, 1.0, fract(n)) : 0.0;
    return first + i;
}

// Rock's two variants cross-fade over ~40 m noise, so both show within one
// cliff; the second is sampled at twice the scale so their features never
// line up.
float rockVariantBlend(vec2 p) {
    return smoothstep(0.3, 0.7, groundNoise(p, 1.0, 38u));
}

// Strata bands (brightness and a slight warm/cool shift along a warped
// height) and moss in the dark crevices and on the ledges of the rock.
void weatherRock(inout TerrainTexel texel, vec2 p) {
    float warp = (groundNoise(p, 1.0, 42u) - 0.5) * 24.0 + (groundNoise(p, 4.0, 43u) - 0.5) * 4.0;
    float y = surfaceIn.worldPosition.y + warp;
    // Value noise along the height, not sines: regular stripes read as paint.
    float band = 2.0 * (0.6 * valueNoise(vec2(y / 9.0, 0.5), 1 << 20, 45u) +
                        0.4 * valueNoise(vec2(y / 3.1, 0.5), 1 << 20, 46u)) - 1.0;
    texel.baseColor *= 1.0 + 0.1 * band;
    texel.baseColor *= 1.0 + 0.04 * band * vec3(1.0, 0.0, -1.0);

    float hollow = 1.0 - smoothstep(0.3, 0.6, texel.occlusionRoughness.x);
    float ledge = 0.7 * smoothstep(0.3, 0.6, texel.normal.y);
    float patches = smoothstep(0.35, 0.65, groundNoise(p, 4.0, 44u));
    float moss = 0.6 * max(hollow, ledge) * patches;
    texel.baseColor = mix(texel.baseColor, vec3(0.05, 0.07, 0.03), moss);
    texel.occlusionRoughness.y = mix(texel.occlusionRoughness.y, 1.0, moss);
}

// Near a variant border the next one is height-blended in. Layers are read
// straight from the scene buffer: indexing a local copy of Terrain with a
// dynamic index spills the whole struct to scratch memory (2-3x the
// terrain's cost).
TerrainTexel sampleRole(uint role, vec2 p, vec3 normal, vec3 dpdx, vec3 dpdy) {
    bool triplanar = role == 8u;
    float t;
    uint index;
    if (triplanar) {
        index = pc.scene.terrain.roles[role] & 0xFFu;
        t = (pc.scene.terrain.roles[role] >> 8u) > 1u ? rockVariantBlend(p) : 0.0;
    } else {
        index = roleVariant(role, p, t);
    }
    TerrainTexel texel;
    if (t < 1.0) {
        TerrainLayer layer = pc.scene.terrain.layers[index];
        texel = triplanar ? sampleTriplanar(layer, 1.0, normal, dpdx, dpdy)
                          : samplePlanar(layer, normal, dpdx, dpdy);
    }
    if (t > 0.0) {
        TerrainLayer layer = pc.scene.terrain.layers[index + 1u];
        TerrainTexel next = triplanar ? sampleTriplanar(layer, 2.0, normal, dpdx, dpdy)
                                      : samplePlanar(layer, normal, dpdx, dpdy);
        texel = overlay(texel, t < 1.0, next, t, 0.2);
    }
    if (triplanar) {
        weatherRock(texel, p);
    }
    return texel;
}

// Parallax occlusion mapping (Tatarchuk 2006) on one hex-tiled layer's
// height map, the tiles' placement fixed at the unshifted position.
// Grazing views are capped at 5x the depth.
const float kParallaxMinNoV = 0.2;

// Depth below the top surface (m) at a world offset from the pixel.
float parallaxDepth(TerrainLayer layer, HexTiles tiles, vec3 weights, vec3 offset,
                    float depthMax) {
    vec2 delta = vec2(offset.x, -offset.z) / layer.tileSize;
    float height = 0.0;
    for (int i = 0; i < 3; ++i) {
        if (weights[i] != 0.0) {
            height += sampleGrad(layer.height, tiles.uv[i] + tiles.rotation[i] * delta,
                                 tiles.dx[i], tiles.dy[i]).r * weights[i];
        }
    }
    return (1.0 - height) * depthMax;
}

// The world offset where the view ray meets the layer's surface (depth at
// most depthMax); sunShadow is the sun's visibility over that point.
vec3 parallaxHit(TerrainLayer layer, vec3 normal, vec3 dpdx, vec3 dpdy, float depthMax,
                 int steps, out float sunShadow) {
    float scale = 1.0 / layer.tileSize;
    vec3 position = layerPosition(layer);
    HexTiles tiles = hexTiles(vec2(position.x, -position.z) * scale,
                              vec2(dpdx.x, -dpdx.z) * scale, vec2(dpdy.x, -dpdy.z) * scale);
    vec3 weights = pow(tiles.barycentric, vec3(kHexExponent));
    weights /= weights.x + weights.y + weights.z;
    weights *= step(0.02, weights);
    weights /= weights.x + weights.y + weights.z;

    vec3 V = normalize(-surfaceIn.relativePosition);
    float NoV = max(dot(normal, V), kParallaxMinNoV);
    float previousDepth = 0.0;
    float previousGap = parallaxDepth(layer, tiles, weights, vec3(0.0), depthMax);
    float hitDepth = 0.0;
    if (previousGap > 0.0) {
        for (int k = 1; k <= steps; ++k) {
            float rayDepth = depthMax * float(k) / float(steps);
            float surface = parallaxDepth(layer, tiles, weights, -V * (rayDepth / NoV), depthMax);
            float gap = surface - rayDepth;
            if (gap <= 0.0) {
                hitDepth = mix(previousDepth, rayDepth, previousGap / (previousGap - gap));
                break;
            }
            previousDepth = rayDepth;
            previousGap = gap;
        }
    }
    vec3 hit = -V * (hitDepth / NoV);

    sunShadow = 1.0;
    vec3 L = pc.scene.sunDirection;
    float NoL = dot(normal, L);
    if (NoL > 0.0 && hitDepth > 0.0) {
        float blocked = 0.0;
        int shadowSteps = max(steps / 2, 3);
        for (int k = 1; k <= shadowSteps; ++k) {
            float rise = hitDepth * float(k) / float(shadowSteps);
            float surface = parallaxDepth(layer, tiles, weights,
                                          hit + L * (rise / max(NoL, kParallaxMinNoV)),
                                          depthMax);
            blocked = max(blocked, (hitDepth - rise) - surface);
        }
        sunShadow = 1.0 - smoothstep(0.0, 0.2 * depthMax, blocked);
    }
    return hit;
}

// The sward over the ground (TerrainMaterial::sward; decisions.md "Far
// sward"). Seen from afar it is a turbid medium of blades, not a Lambert
// surface: single scattering of a semi-infinite canopy of randomly oriented
// bi-Lambertian leaves (Ross 1981; Shultis and Myneni 1988) sends
// c p(b) / (mu_s + mu_v) times Lambert's radiance, p the leaves' area phase
// function (sphere average 1; b the scattering angle, pi = straight back to
// the sun), c making its hemispherical reflectance Lambert's under an
// overhead sun (tools/sward-stats.py: c = 0.859 + 0.84 x transmission
// within 0.2%). Looking toward the sun shows the blades' shaded sides
// (~0.3x), with the sun behind the brightly lit ones (~2.8x). For dark
// canopies: its hemispherical reflectance is at most 4 c x albedo, so a
// sward colour above ~0.3 would reflect more than it receives.
const vec2 kSwardCanopyFit = vec2(0.859, 0.84); // c = x + y * transmission
// mu_s and mu_v floor: keeps 1 / (mu_s + mu_v) finite at the terminator and
// at grazing views (the canopy term is then at most ~20x Lambert).
const float kSwardMinCosine = 0.05;
float swardPhase(float b, float transmission) {
    float back = sin(b) - b * cos(b);
    float forward = sin(b) + (kPi - b) * cos(b); // the same at pi - b
    return 8.0 / (3.0 * kPi) * mix(back, forward, transmission);
}

float swardCanopy(vec3 normal) {
    vec3 L = pc.scene.sunDirection;
    vec3 V = normalize(-surfaceIn.relativePosition);
    float muS = max(dot(normal, L), kSwardMinCosine);
    float muV = max(dot(normal, V), kSwardMinCosine);
    float b = acos(clamp(-dot(L, V), -1.0, 1.0));
    float transmission = pc.scene.terrain.swardTransmission;
    return (kSwardCanopyFit.x + kSwardCanopyFit.y * transmission) * swardPhase(b, transmission) /
           (muS + muV);
}

// c in 0..1 says how near the surface seen at the pixel is to a
// clump's top, from two octaves of clump-sized value noise (the second on
// the lattice turned 45 degrees, as rotatedFbm). The gaps lie (1 - c) x
// depth down, and the sun and sky reach them through the blades above
// (Beer-Lambert; the sky's slant path by the diffusivity factor 1.66 of
// radiative transfer). Each term is divided by its mean over the field, so
// the sward moves light from the gaps to the tops and the ground's mean
// colour (matched to the plants by the game) holds at every distance. Under
// 10 pixels per clump c fades to its mean, gone by 4 (the finer octave by
// ~3), and its variance with it: the pattern is gone well before the
// jitter can make it crawl, and the mean stays the resolved one.
// kSwardFieldVariance is c's variance and its mean 0.5 (value noise of
// uniform hashes): tools/sward-stats.py, which also checks the log-normal
// mean below to under 1% for a <= 6.
const float kSwardFieldVariance = 0.02395;
const float kSkyDiffusivity = 1.66;
// The largest optical depth down to the gaps the log-normal mean is checked
// for (within 1%). A low sun's slant path would go past it (depth / NoL up
// to 12.5 with the game's sward), where the mean is unverified and the
// ratio gives clump tops ~80x: past this the gaps are dark anyway, so the
// sun's path is held at it.
const float kSwardMaxOpticalDepth = 6.0;
// The clump field: two octaves' weights (as rotatedFbm) and their seeds.
const vec2 kSwardOctaves = vec2(0.6, 0.4);
const uint kSwardSeed = 60u;
// Footprint (m per pixel) over the clump width where the clumps start to fade
// (10 pixels per clump) and where they are gone (4 pixels).
const vec2 kSwardFade = vec2(0.1, 0.25);
// View cosines over which the clumps fade out at grazing views, where a
// round clump is drawn 1 / muV times longer than wide: smeared streaks, not
// clumps (gone below ~4x, full above ~2x). From eye height on flat ground
// that keeps them within ~3 m and drops them by ~8 m.
const vec2 kSwardGrazing = vec2(0.2, 0.45);

// exp(-a (1 - c)) over c of variance `variance` around 0.5, and its mean.
vec2 swardTransmittance(float a, float c, float variance) {
    return vec2(exp(-a * (1.0 - c)), exp(-0.5 * a + 0.5 * a * a * variance));
}

// The share of a flat layer's specular the terrain keeps (mesh.frag). What a
// pixel sees is blades of every orientation (roughness 1), and their gloss
// leaves the canopy as its diffuse light does, through the blades above:
// 1 / (mu_s + mu_v) where a plane's goes as 1 / (4 mu_s mu_v), so the plane's
// specular is weighted by 2 mu_s mu_v / (mu_s + mu_v) (the same overhead,
// none at grazing views, where a plane's Fresnel sheen would be light the
// blades don't send).
float terrainSpecular = 1.0;

// The blade-field table (grass_table.comp; Effects::grassTable): its mode
// (0 off, 1 the ground under the blades is their soil, 2 the ground is the
// table) and, in mode 2, the sward's share of the pixel and its sun
// response per unit sun radiance (mesh.frag lights it with this in place
// of the surface's sun terms).
uint grassTableMode(Terrain terrain) {
    return (terrain.swardEnabled >> 1) & 3u;
}
float grassTableWeight = 0.0;
vec3 grassTableSun = vec3(0.0);

// The table at this pixel: its sun response, and the ambient albedo x
// occlusion with its weighted normal y (w).
vec3 grassTableLookup(Terrain terrain, vec3 normal, out vec4 ambient) {
    uint texture = terrain.swardEnabled >> 8;
    vec3 V = normalize(-surfaceIn.relativePosition);
    vec3 L = pc.scene.sunDirection;
    float views = float(kGrassTableViews - 1u);
    float viewCoord = sqrt(max(dot(normal, V), 0.0)) * views;
    float sunCoord = clamp(dot(normal, L), 0.0, 1.0) * float(kGrassTableSuns - 1u);
    vec3 ahead = -V - normal * dot(-V, normal);
    vec3 sun = L - normal * dot(L, normal);
    float cosAzimuth = dot(ahead, sun) * inversesqrt(max(dot(ahead, ahead) * dot(sun, sun), 1e-12));
    float azimuthCoord = acos(clamp(cosAzimuth, -1.0, 1.0)) / kPi * float(kGrassTableAzimuths - 1u);
    uint v0 = min(uint(viewCoord), kGrassTableViews - 2u);
    float f = clamp(viewCoord - float(v0), 0.0, 1.0);
    vec2 size = vec2(kGrassTableWidth, kGrassTableHeight);
    vec2 uv0 = (vec2(float(v0 * kGrassTableSuns) + sunCoord, azimuthCoord) + 0.5) / size;
    vec2 uv1 = uv0 + vec2(float(kGrassTableSuns) / size.x, 0.0);
    vec3 response = mix(textureLod(textures[texture], uv0, 0.0).rgb,
                        textureLod(textures[texture], uv1, 0.0).rgb, f);
    ivec2 a = ivec2(int(v0 * kGrassTableSuns), int(kGrassTableAzimuths));
    ambient = mix(texelFetch(textures[texture], a, 0),
                  texelFetch(textures[texture], a + ivec2(kGrassTableSuns, 0), 0), f);
    return response;
}

void applySward(inout Surface s, float cover, vec3 normal, vec2 p) {
    vec3 V = normalize(-surfaceIn.relativePosition);
    float muS = max(dot(normal, pc.scene.sunDirection), 0.0);
    float muV = max(dot(normal, V), 0.0);
    terrainSpecular = mix(1.0, 2.0 * muS * muV / max(muS + muV, 1e-4), cover);
    s.perceptualRoughness = mix(s.perceptualRoughness, 1.0, cover);
    s.sunShadow *= mix(1.0, swardCanopy(normal), cover * pc.scene.terrain.swardCanopy);
    // The sky reaches the blades seen through the ones above them: unlike
    // the sun's, whose loss the canopy term already holds, the sky's mean
    // loss stays, as the blades' own occlusion holds it up close. Its mean
    // over the whole field, so it is the same at any footprint. Shade light
    // drops it: the canopy's single scattering integrates that loss over
    // depth for every light direction, the sky's included (by reciprocity a
    // uniform sky over a canopy seen straight from above gives its
    // hemispherical reflectance under an overhead sun, Lambert's by c; other
    // views are near it, ~1.1x at 30 degrees), so the mean loss on top
    // counted the blades twice for the sky and not for the sun, and tree
    // shadows on the meadow took ~0.37x their sky. Without the mean the
    // clumps' redistribution is capped at 1: above it a clump top would take
    // more sky than the open plane (2.7x at c = 1).
    float depth = pc.scene.terrain.swardExtinction * pc.scene.terrain.swardDepth;
    if (pc.scene.shadeLight == 0u) {
        float skyMean = swardTransmittance(depth * kSkyDiffusivity, 0.5, kSwardFieldVariance).y;
        s.occlusion *= mix(1.0, skyMean, cover);
    }
    float footprint = max(length(surfaceIn.dpdx), length(surfaceIn.dpdy));
    float resolved = (1.0 - smoothstep(kSwardFade.x, kSwardFade.y,
                                       footprint / pc.scene.terrain.swardClumpSize)) *
                     smoothstep(kSwardGrazing.x, kSwardGrazing.y, muV);
    if (resolved <= 0.0) {
        return;
    }
    float scale = round(kNoiseCell / pc.scene.terrain.swardClumpSize);
    vec2 r = vec2(p.x + p.y, p.y - p.x);
    float c = kSwardOctaves.x * groundNoise(p, scale, kSwardSeed) +
              kSwardOctaves.y * groundNoise(r, scale, kSwardSeed + 1u);
    c = mix(0.5, c, resolved);
    float variance = kSwardFieldVariance * resolved * resolved;
    float NoL = max(dot(normal, pc.scene.sunDirection), kSwardMinCosine);
    vec2 sun = swardTransmittance(min(depth / NoL, kSwardMaxOpticalDepth), c, variance);
    vec2 sky = swardTransmittance(depth * kSkyDiffusivity, c, variance);
    s.sunShadow *= mix(1.0, sun.x / sun.y, cover);
    float skyShare = sky.x / sky.y;
    if (pc.scene.shadeLight != 0u) {
        skyShare = min(skyShare, 1.0);
    }
    s.occlusion *= mix(1.0, skyShare, cover);
}

// The sward's colour at a view distance: Sward::color, x swardNearScale
// near the camera when the far meadow is tinted for the air.
vec3 swardColorAt(Terrain terrain, float distanceToCamera) {
    vec3 swardColor = vec3(terrain.swardColor[0], terrain.swardColor[1], terrain.swardColor[2]);
    if (terrain.swardFarDistance > 0.0) {
        uint packed = terrain.swardNearScale;
        vec3 nearScale = vec3(packed & 1023u, (packed >> 10) & 1023u, (packed >> 20) & 1023u) / 511.5;
        float far = smoothstep(0.25 * terrain.swardFarDistance, terrain.swardFarDistance,
                               distanceToCamera);
        swardColor *= mix(nearScale, vec3(1.0), far);
    }
    return swardColor;
}

// Large-scale brightness and hue variation (~400 m and ~160 m), so no
// stretch of one layer looks uniform; p in noise cells (terrainSurface).
vec3 groundMacroTint(vec2 p) {
    float macro = 0.6 * groundNoise(p, 0.1, 24u) + 0.4 * groundNoise(p, 0.25, 25u);
    float hue = groundNoise(p, 0.25, 26u) - 0.5;
    return (0.85 + 0.3 * macro) * vec3(1.0 + 0.1 * hue, 1.0, 1.0 - 0.1 * hue);
}

// The grain of grass tufts in the sward (TerrainMaterial::swardGrain): a
// fine stipple of tufts about 2-4 pixels across at every distance (the
// reference's), plus faint metre-scale patches. The tuft octave is chosen by
// the pixel footprint and cross-faded with the next one, each octave a fixed
// world pattern, so moving changes only their weights (no swim or crawl).
// Steep ground samples it triplanar, so it doesn't stretch along slopes.
// A brightness factor around 1.
float grainTuft(vec2 q, float cell, uint seed, vec2 sunOffset) {
    float scale = kNoiseCell / cell;
    float n = groundNoise(q, scale, seed);
    // Lit on its sun side: the noise a third of a cell toward the sun is
    // lower there.
    float relief = n - groundNoise(q + sunOffset / scale, scale, seed);
    return smoothstep(0.3, 0.8, n) - 0.5 + 0.8 * relief;
}

float grainOnPlane(vec2 q, float footprint, vec2 sunOffset) {
    const float kFinest = 0.125; // m
    // At most 32 m cells (2 x cell at the cross-fade): every octave's
    // lattice then divides the 4 km noise wrap, so crossing it never pops.
    // Past that the tufts fade out rather than stay finer than the pixel.
    float rawLevel = log2(2.0 * footprint / kFinest);
    float level = clamp(rawLevel, 0.0, 8.0);
    float i = floor(level);
    float f = level - i;
    float cell = kFinest * exp2(i);
    uint seed = 70u + uint(i);
    float t = grainTuft(q, cell, seed, sunOffset) * (1.0 - f);
    if (f > 0.0) {
        t += grainTuft(q, 2.0 * cell, seed + 1u, sunOffset) * f;
    }
    t *= 1.0 - smoothstep(8.0, 9.0, rawLevel);
    // The metre-scale patches, faint.
    float patches = groundNoise(q, kNoiseCell / 4.0, 69u) - 0.5;
    return t + 0.25 * patches;
}

vec3 swardGrain(vec2 p, vec3 normal, float strength) {
    float footprint = max(length(surfaceIn.dpdx), length(surfaceIn.dpdy));
    // Side planes only where they weigh: gentle meadow samples one plane.
    vec3 w = pow(abs(normal), vec3(4.0));
    w /= w.x + w.y + w.z;
    w = max(w - 0.1, 0.0);
    w /= w.x + w.y + w.z;
    float g = 0.0;
    if (w.y > 0.0) {
        g += w.y * grainOnPlane(p, footprint, pc.scene.sunDirection.xz * 0.33);
    }
    float y = surfaceIn.worldPosition.y / kNoiseCell;
    if (w.x > 0.0) {
        g += w.x * grainOnPlane(vec2(p.y, y), footprint, vec2(0.0));
    }
    if (w.z > 0.0) {
        g += w.z * grainOnPlane(vec2(p.x, y), footprint, vec2(0.0));
    }
    // Dark between tufts, a little greener where lit.
    return vec3(1.0) + strength * kSwardGrainAmplitude * g * vec3(1.0, 1.1, 0.9);
}

// Each role's weight from the ground's shape, the forest layer and noise,
// stacked bottom to top in TerrainRole order (grass at the bottom, rock on
// top) with height blends; ~5 m edge noise makes the borders irregular. A
// role is only sampled where it shows: weight above 0 and nothing above it
// at full weight.
Surface terrainSurface(vec3 normal) {
    const vec3 kSnow = vec3(0.80, 0.82, 0.85);
    vec3 dpdx = surfaceIn.dpdx;
    vec3 dpdy = surfaceIn.dpdy;
    Terrain terrain = pc.scene.terrain;

    vec2 p = (surfaceIn.relativePosition.xz + terrain.noiseOffset) / kNoiseCell;
    float patches;
    float edge;
    groundPatches(p, patches, edge);
    float curvature = groundCurvature(terrain);
    float flatGround = smoothstep(0.93, 0.98, normal.y);
    float belowRock = 1.0 - smoothstep(terrain.rockNormalY.y, terrain.rockNormalY.y + 0.08,
                                       normal.y);
    float rock = 1.0 - smoothstep(terrain.rockNormalY.x, terrain.rockNormalY.y, normal.y);

    float w[9];
    w[0] = 1.0;
    w[1] = flatGround * smoothstep(0.006, 0.015, curvature + edge * 0.01) * smoothstep(0.42, 0.62, patches + curvature * 10.0);
    w[2] = flatGround * smoothstep(0.02, 0.04, curvature + edge * 0.02);
    w[3] = max(belowRock, smoothstep(0.03, 0.06, -curvature + edge * 0.02)) *
           smoothstep(0.42, 0.62, patches - curvature * 10.0 + edge * 0.5);
    float forest = forestDensity(terrain);
    // Path where the trees thin out at the edge; full floor from 0.6 of
    // the trees' density in (cluster noise keeps it under 1 inside, and a
    // partial floor would blend, and pay for, several layers).
    // Closed-only: the meadow's grass reaches lone and edge trees' trunks.
    bool closedOnly = terrain.forestEnabled == 2u;
    w[4] = forest < 0.0 ? 0.0 : smoothstep(closedOnly ? 0.4 : 0.0, closedOnly ? 0.6 : 0.2, forest + edge * 0.5);
    w[5] = forest < 0.0 ? 0.0 : smoothstep(closedOnly ? 0.6 : 0.2, closedOnly ? 0.85 : 0.6, forest + edge);
    w[6] = (1.0 - flatGround) * smoothstep(0.045, 0.08, curvature + edge * 0.03);
    w[7] = (1.0 - smoothstep(terrain.rockNormalY.y, terrain.rockNormalY.y + 0.04, normal.y)) *
           smoothstep(0.3, 0.5, patches + edge);
    w[8] = rock;

    int start = 0;
    for (int r = 8; r > 0; --r) {
        if (w[r] >= 1.0) {
            start = r;
            break;
        }
    }
    // POM on the dominant layer's height; every layer is then sampled at
    // the shifted position, so the blends agree with it. Rock (triplanar)
    // has none: three projections would triple the march.
    float sunShadow = 1.0;
    int dominant = 0;
    for (int r = 8; r > 0; --r) {
        if (w[r] >= 0.5) {
            dominant = r;
            break;
        }
    }
    if (dominant != 8) {
        float variantBlend;
        uint index = roleVariant(uint(dominant), p, variantBlend) + (variantBlend >= 0.5 ? 1u : 0u);
        TerrainLayer layer = pc.scene.terrain.layers[index];
        // The largest shift in pixels (of the pixel's longer axis): parallax
        // fades out below ~1 pixel (3 cm of depth at ~40 m, 1 cm at ~10 m)
        // and needs a step per ~2 pixels (the secant refines between them).
        float NoV = max(dot(normal, normalize(-surfaceIn.relativePosition)), kParallaxMinNoV);
        float depthMax = layer.heightScale * pc.scene.parallaxDepthScale;
        float pixels = depthMax * sqrt(max(1.0 - NoV * NoV, 0.0)) / NoV /
                       max(max(length(dpdx), length(dpdy)), 1e-6);
        float fade = smoothstep(0.5, 1.5, pixels) * (1.0 - clamp(w[8], 0.0, 1.0));
        // The march sees one layer: fade the relief out toward where the
        // dominant role or variant switches, so it doesn't jump there.
        float above = 0.0;
        for (int r = dominant + 1; r < 9; ++r) {
            above = max(above, w[r]);
        }
        float coverage = (dominant > 0 ? smoothstep(0.5, 0.75, w[dominant]) : 1.0) *
                         (1.0 - smoothstep(0.25, 0.5, above));
        fade *= coverage * (1.0 - smoothstep(0.25, 0.5, min(variantBlend, 1.0 - variantBlend)));
        if (fade > 0.0) {
            float shadow;
            int steps = clamp(int(ceil(0.5 * pixels * fade)), 2, 12);
            terrainParallax = parallaxHit(layer, normal, dpdx, dpdy, depthMax * fade,
                                          steps, shadow);
            sunShadow = pc.scene.parallaxSelfShadow != 0.0 ? mix(1.0, shadow, fade) : 1.0;
        }
    }

    TerrainTexel ground;
    bool has = false;
    for (int r = start; r < 9; ++r) {
        float t = clamp(w[r], 0.0, 1.0);
        if (t > 0.0) {
            ground = overlay(ground, has, sampleRole(uint(r), p, normal, dpdx, dpdy), t,
                             r < 6 ? 0.3 : 0.1);
            has = true;
        }
    }

    // Where the sward grows, the ground shows it as its plants thin out:
    // past their draw range whatever layer lies under them is hidden.
    float full = pc.scene.terrain.swardFullDistance / max(length(surfaceIn.relativePosition), 1e-3);
    float sward = pc.scene.terrain.swardDepth > 0.0
                      ? (1.0 - exp(-swardDensity(terrain) * terrain.swardCoverScale)) *
                            (1.0 - min(full * full, 1.0))
                      : 0.0;
    uint tableMode = grassTableMode(terrain);
    if (tableMode != 0u) {
        // Where the blades grow (grass_patches.comp grassCover): without a
        // bake, ground gentler than ~35 degrees; the blades reach the camera.
        float ny = max(normal.y, 1e-3);
        sward = (terrain.swardEnabled & 1u) != 0u
                    ? 1.0 - exp(-swardDensity(terrain) * terrain.swardCoverScale)
                    : 1.0 - smoothstep(0.6, 0.75, sqrt(1.0 - ny * ny) / ny);
    }
    vec3 swardColor = tableMode != 0u
                          ? vec3(terrain.swardColor[0], terrain.swardColor[1], terrain.swardColor[2])
                          : swardColorAt(terrain, length(surfaceIn.relativePosition));
    ground.baseColor = mix(ground.baseColor, swardColor, sward);
    // Uneven growth: 25 m and 8 m patches of lusher and drier sward, the
    // hollows lusher; each octave fades out before it gets under ~8 pixels
    // so the mottling never shimmers.
    if (terrain.swardMottle > 0.0 && sward > 0.0 && tableMode == 0u) {
        float footprint = max(length(surfaceIn.dpdx), length(surfaceIn.dpdy));
        float coarse = 1.0 - smoothstep(1.5, 3.0, footprint);
        float fine = 1.0 - smoothstep(0.5, 1.0, footprint);
        float t = 0.5 + 1.0 * coarse * (rotatedFbm(p, 1.6, 41u) - 0.5) +
                  0.7 * fine * (groundNoise(p, 5.0, 42u) - 0.5) - 25.0 * curvature;
        vec3 tint = mix(vec3(0.5, 0.652, 0.909), vec3(1.5, 1.348, 1.091), clamp(t, 0.0, 1.0));
        ground.baseColor *= mix(vec3(1.0), tint, terrain.swardMottle * sward);
    }

    if (sward > 0.0 && (terrain.swardNearScale >> 30) != 0u && tableMode == 0u) {
        ground.baseColor *= swardGrain(p, normal, float(terrain.swardNearScale >> 30) / 3.0 * sward);
    }
    ground.baseColor *= groundMacroTint(p);

    Surface s;
    s.baseColor = ground.baseColor;
    s.occlusion = ground.occlusionRoughness.x;
    s.microOcclusion = ground.microOcclusion;
    s.perceptualRoughness = ground.occlusionRoughness.y;
    s.normal = ground.normal;
    float snow = snowCover(normal);
    s.baseColor = mix(s.baseColor, kSnow, snow);
    s.perceptualRoughness = mix(s.perceptualRoughness, 0.5, snow);
    s.normal = normalize(mix(s.normal, normal, snow));
    s.sunShadow = mix(sunShadow, 1.0, snow);
    sward *= 1.0 - snow;
    if (sward > 0.0 && tableMode != 0u) {
        // The table's soil: flat Lambert (the blades' shadows on it come from
        // the contact shadows up close, from the table past them).
        s.normal = normalize(mix(s.normal, normal, sward));
        s.sunShadow = mix(s.sunShadow, 1.0, sward);
        s.occlusion = mix(s.occlusion, 1.0, sward);
        s.microOcclusion = mix(s.microOcclusion, 1.0, sward);
        terrainSpecular = 1.0 - sward;
    }
    if (sward > 0.0 && tableMode == 2u) {
        // The blades' mean in place of the sward: the table's ambient albedo
        // (the macro tint as on the blades) on its bent normal, leaning
        // toward the viewer as the blades seen are turned to it.
        vec4 ambient;
        grassTableSun = grassTableLookup(terrain, normal, ambient) * groundMacroTint(p);
        grassTableWeight = sward;
        vec3 toViewer = normalize(-surfaceIn.relativePosition);
        vec3 across = toViewer - normal * dot(toViewer, normal);
        across = dot(across, across) > 1e-8 ? normalize(across) : vec3(0.0);
        float ny = clamp(ambient.w, 0.0, 1.0);
        vec3 bent = normalize(normal * ny + across * sqrt(1.0 - ny * ny));
        s.baseColor = mix(s.baseColor, ambient.rgb * groundMacroTint(p), sward);
        s.occlusion = mix(s.occlusion, 1.0, sward);
        s.perceptualRoughness = mix(s.perceptualRoughness, kBladeRoughness, sward);
        s.normal = normalize(mix(s.normal, bent, sward));
    } else if (sward > 0.0 && tableMode == 0u) {
        applySward(s, sward, normal, p);
    }
    s.alpha = 1.0;
    s.metallic = 0.0;
    s.emissive = vec3(0.0);
    return s;
}

#endif // TERRAIN

#if !defined(TERRAIN) || defined(SURFACE_ALL)
// The Megascans plants ship no AO: darken toward the base of the tuft. Leaf
// materials (diffuse transmission) only; the micro shadow Effects strength
// scales it.
float plantOcclusion(Material m) {
    if (m.diffuseTransmission <= 0.0) {
        return 1.0;
    }
    return mix(1.0, mix(1.0, 0.25 + 0.75 * smoothstep(0.0, 0.85, surfaceIn.height), surfaceIn.streamFade),
               pc.scene.microShadowStrength);
}

// Ambient only: the sun has its own shadow test. GI probes trace the canopy
// already, so applying the crown on top would occlude it twice.
float crownOcclusion() {
    if (pc.scene.giMode != 0u) {
        return 1.0;
    }
    return mix(1.0, surfaceIn.crownVisibility, pc.scene.microShadowStrength);
}
#endif

// The material's normal map applied to `normal` at `uv` (surfaceIn's
// tangent and texture gradients); `normal` itself without one.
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
    vec4 baseColor = m.baseColorFactor;
    if (m.baseColorTexture != kNoTexture) {
        baseColor *= sampleTexture(m.baseColorTexture, surfaceIn.uv);
    }
#if !defined(TERRAIN) || defined(SURFACE_ALL)
    baseColor.rgb *= surfaceIn.tint;
#endif
    s.baseColor = baseColor.rgb;
    s.alpha = baseColor.a;

    // glTF packs roughness in green and metalness in blue.
    s.metallic = m.metallicFactor;
    s.perceptualRoughness = m.roughnessFactor;
    if (m.metallicRoughnessTexture != kNoTexture) {
        vec4 mr = sampleTexture(m.metallicRoughnessTexture, surfaceIn.uv);
        s.perceptualRoughness *= mr.g;
        s.metallic *= mr.b;
    }

    s.occlusion = 1.0;
    if (m.occlusionTexture != kNoTexture) {
        s.occlusion = mix(1.0, sampleTexture(m.occlusionTexture, surfaceIn.uv).r,
                          m.occlusionStrength);
    }
#if !defined(TERRAIN) || defined(SURFACE_ALL)
    s.occlusion *= plantOcclusion(m);
#endif
    s.microOcclusion = s.occlusion;

    s.sunShadow = 1.0;
    s.emissive = m.emissiveFactor;
    if (m.emissiveTexture != kNoTexture) {
        s.emissive *= sampleTexture(m.emissiveTexture, surfaceIn.uv).rgb;
    }

    s.normal = mappedNormal(m, normal, surfaceIn.uv);
    return s;
}


#endif
