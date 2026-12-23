// The path tracer: one path per call, with next-event estimation to the sun,
// the sky's lookups and the raster path's materials. Shared by the reference
// (reference.comp) and the real-time renderer (path_trace.frag).
//
// The including shader defines PATH_MODE and PATH_FRAME (the random
// sequence's frame), and includes the scene, surface and ray_hit files first.
// With SURFACE_FRAGMENT, textures are read at the ray cone's footprint
// (pathCone); without it, at their finest level.
#ifndef PATH_TRACING_GLSL
#define PATH_TRACING_GLSL

#ifdef SURFACE_FRAGMENT
#include "radiance_cache.glsl"
#include "moving.glsl"
#include "stand_place.glsl"
#endif

// ReferenceMode in renderer.h.
const uint kReferenceRadiance = 0u;
const uint kReferenceAlbedo = 1u;
const uint kReferenceWhite = 2u;
const uint kReferenceLeaf = 3u;
const uint kReferenceSun = 4u;
const float kRayLength = 1.0e6;
// The ground in plain grey, to judge its shape (LandSettings::grey).
const uint kGreyTerrain = 2u;
const vec3 kGreyGround = vec3(0.3);
// Terrain in what its own causes laid on it (ground_cover.h).
const uint kMadeTerrain = 3u;

float landNoise(vec2 p) {
    vec2 cell = floor(p), f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    vec4 h = fract(sin(vec4(dot(cell, vec2(127.1, 311.7)), dot(cell + vec2(1.0, 0.0), vec2(127.1, 311.7)),
                            dot(cell + vec2(0.0, 1.0), vec2(127.1, 311.7)), dot(cell + 1.0, vec2(127.1, 311.7)))) * 43758.5453);
    return mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y) * 2.0 - 1.0;
}

// The rock's beds around a height across them, averaged over `wide` metres.
vec4 landBand(LandLook land, float height, float wide) {
    // Down to the level of two bands: each reads two.
    float level = clamp(log2(max(wide / land.bandStep, 1.0)), 0.0, float(max(findMSB(land.bandCount), 2)) - 2.0);
    vec4 result = vec4(0.0);
    for (uint k = 0u; k < 2u; ++k) {
        uint l = uint(level) + k, count = land.bandCount >> l, first = 2u * land.bandCount - ((2u * land.bandCount) >> l);
        float at = clamp((height - land.bandBottom) / (land.bandStep * float(1u << l)) - 0.5, 0.0, float(count) - 1.001);
        vec4 band = mix(land.bands.bands[first + uint(at)], land.bands.bands[first + uint(at) + 1u], fract(at));
        result += band * (k == 0u ? 1.0 - fract(level) : fract(level));
    }
    return result;
}

// Colour of the land at `position`, seen `wide` metres to a pixel; `normal` takes the beds' ledges.
float landBare = 0.0; // how much of the last landColour() is rock
vec3 landColour(vec3 position, float wide, inout vec3 normal) {
    LandLook land = pc.scene.radiance.land;
    vec2 at = clamp(position.xz / land.spacing + 0.5 * vec2(land.width, land.height) - 0.5, vec2(0.0),
                    vec2(land.width, land.height) - 1.001);
    uvec2 corner = uvec2(at);
    vec2 f = at - vec2(corner);
    vec4 cover = vec4(0.0);
    for (uint k = 0u; k < 4u; ++k) {
        uvec2 place = corner + uvec2(k & 1u, k >> 1u);
        vec4 texel = unpackUnorm4x8(land.colours.colours[place.y * land.width + place.x]);
        cover += vec4(texel.rgb * texel.rgb, texel.a) * ((k & 1u) == 0u ? 1.0 - f.x : f.x) * ((k >> 1u) == 0u ? 1.0 - f.y : f.y);
    }
    // What lies between the map's texels and a pixel.
    float fine = landNoise(position.xz * 0.9) * (1.0 - smoothstep(0.3, 1.0, wide)) + landNoise(position.xz * 2.7) * (1.0 - smoothstep(0.1, 0.35, wide)) +
                 landNoise(position.xz * 8.0) * (1.0 - smoothstep(0.03, 0.12, wide));
    vec3 colour = cover.rgb * (1.0 + 0.13 * fine);
    float bare = smoothstep(0.25, 0.75, cover.a + 0.12 * fine);
    landBare = bare;
    if (bare > 0.0) {
        float upright = sqrt(max(1.0 - normal.y * normal.y, 0.0));
        float height = position.y - dot(land.dip, position.xz) + 0.3 * landNoise(position.xz * 0.11);
        float covered = max(wide * max(upright, 0.2), land.bandStep);
        vec4 band = landBand(land, height, covered);
        float ledge = (landBand(land, height + covered, covered).w - landBand(land, height - covered, covered).w) / (2.0 * covered);
        normal = normalize(normal - vec3(0.0, clamp(ledge, -1.2, 1.2) * bare * upright, 0.0));
        // Blocks of it, each turned a little its own way, as long as they can be told apart.
        float apart = 1.0 - smoothstep(0.4, 1.6, covered);
        if (apart > 0.0) {
            float run = abs(normal.x) > abs(normal.z) ? position.z : position.x, tall = 0.9;
            float row = floor(height / tall), column = floor(run / 1.5 + 0.5 * landNoise(vec2(row * 7.3, run * 0.21)) + fract(row * 0.618));
            vec3 turn = fract(sin(vec3(row * 12.99 + column * 78.23, row * 39.35 + column * 11.14, row * 73.16 + column * 52.24)) * 43758.5453) - 0.5;
            normal = normalize(normal + 0.55 * apart * bare * turn);
            band.rgb *= 1.0 + 0.25 * apart * turn.y;
        }
        float weather = landNoise(position.xz * 0.06 + position.y * 0.013) + 0.6 * landNoise(vec2(position.x + position.z, position.y * 0.15) * 0.31) * (1.0 - smoothstep(1.5, 6.0, wide));
        colour = mix(colour, band.rgb * (1.0 + 0.16 * weather + 0.13 * fine), bare);
    }
    return colour;
}


float paintedGrowth = 0.0; // how much of the last place painted is plants
// How much brighter plants are than their colour alone, as the sun stands to the eye: with it
// behind, none of their shadows are seen; against it, some light comes through them. Fitted to
// the real ones (scripts/same.sh in the night's folder).
float growthShine(vec3 toEye, vec3 toSun) {
    float c = dot(toEye, toSun), apart = acos(clamp(c, -1.0, 1.0));
    return 1.08 + 0.29 * c + 0.88 * exp(-apart / 0.3);
}

#ifdef SURFACE_FRAGMENT
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer LandCauses { uint v[]; };

// What stands on the land too far away to be there for the rays, painted where it stands: each
// thing by itself while a pixel can tell, then the share of the ground they cover.
vec4 standCauses(vec2 p) {
    LandLook land = pc.scene.radiance.land;
    vec2 at = clamp(p / land.spacing + 0.5 * vec2(land.width, land.height) - 0.5, vec2(0.0), vec2(land.width, land.height) - 1.001);
    uvec2 corner = uvec2(at);
    vec2 f = at - vec2(corner);
    vec4 sum = vec4(0.0);
    for (uint n = 0u; n < 4u; ++n) {
        sum += unpackUnorm4x8(LandCauses(land.causes).v[(corner.y + (n >> 1u)) * land.width + corner.x + (n & 1u)]) *
               (((n & 1u) == 0u ? 1.0 - f.x : f.x) * ((n >> 1u) == 0u ? 1.0 - f.y : f.y));
    }
    return sum * vec4(90.0, 1.0, 1.0, 1.0);
}

// Which of the four kinds of rays this one is (seenBy), 0x10 to 0x80; 0: bounced light.
uint seenBit = 0u;

// `direction`: the ray's; `flat_`: how steeply it meets the ground (cosine to its normal).
vec3 paintStands(vec3 position, vec3 direction, float flat_, float wide, vec3 colour) {
    paintedGrowth = 0.0;
    LandLook land = pc.scene.radiance.land;
    if (land.kindCount == 0u) {
        return colour;
    }
    vec3 eye = pc.scene.cameraPosition;
    float far = distance(position, eye), rise = max(flat_, 0.08) / sqrt(max(1.0 - flat_ * flat_, 0.01));
    vec2 onward = direction.xz / max(length(direction.xz), 1e-4);
    vec3 sun = sunDiskDirection(pc.scene, 0.5, 0.5);
    vec2 sunward = sun.xz / max(length(sun.xz), 1e-4);
    float sunRise = max(sun.y, 0.05) / max(length(sun.xz), 0.05);
    vec2 p = position.xz;
    float altitude = position.y;
    vec4 causes = vec4(0.0);
    bool known = false, bounced = seenBit == 0u;
    float relief = 0.0;
    vec3 grown = vec3(1.0);
    Stands kinds = Stands(land.kinds);
    uint stonesOf = 0u;
    vec2 stones = vec2(0.0);
    for (uint k = 0u; k < land.kindCount; ++k) {
        // From where on this ray may miss it.
        bool grows = kinds.v[k].uneven > 0.0;
        float from = bounced && grows ? kPlantsBounce : 0.78 * land.seen * kinds.v[k].seen * kinds.v[k].low;
        if (far < from || kinds.v[k].wide <= 0.0) {
            continue;
        }
        if (!known) {
            known = true;
            causes = bounced ? standCauses(p) : raggedCauses(p, standCauses(p), altitude, wide);
            if (!bounced) {
                grown = grownTint(p, wide, 1.0);
                // Clumps of it are lit on one side and dark on the other, as far as a pixel can tell.
                for (float across = 0.8; across < 8.0; across *= 2.7) {
                    float seen = 1.0 - smoothstep(0.3 * across, 0.8 * across, wide);
                    if (seen > 0.0) {
                        vec2 q = p / across;
                        relief += seen * pow(across / 0.8, -0.75) * (noise(q, 7601u) - noise(q + sunward * 0.45, 7601u));
                    }
                }
                relief *= clamp(0.55 / sunRise, 0.35, 1.0);
            }
        }
        float itsSeen = kinds.v[k].seen * land.seen;
        float share = standShare(kinds, k, p, causes, altitude, !bounced, wide);
        if (share <= 0.0) {
            continue;
        }
        StandMesh first_ = StandMeshes(land.shapes).v[kinds.v[k].firstMesh];
        float tall = (first_.high - first_.low) * (1.0 - kinds.v[k].sunk);
        float apart = 1.0 - smoothstep(0.3, 0.8, wide / kinds.v[k].every), covered = 0.0, shaded = 0.0;
        if (apart > 0.0 && kinds.v[k].stones > 0u) {
            if (stonesOf != kinds.v[k].stones) { // mostly the same ones for all
                stonesOf = kinds.v[k].stones;
                stones = standsBeside(kinds, kinds.v[k].stones - 1u, p, position.y);
            }
            share *= (1.0 - stones.x) * (1.0 + kinds.v[k].beside * stones.y);
        }
        vec3 look = vec3(kinds.v[k].look[0], kinds.v[k].look[1], kinds.v[k].look[2]);
        if (apart > 0.0) {
            // Those in the four squares nearest, in leaves, not in discs: their edge is ragged as far as it can be seen.
            float leaves = wide < 0.12 ? 0.5 * (noise(p * 14.0, 7401u) + noise(p * 31.0, 7402u)) * (1.0 - smoothstep(0.03, 0.12, wide)) : 0.0;
            leaves += wide < 0.4 ? 0.45 * noise(p * 5.0, 7403u) * (1.0 - smoothstep(0.12, 0.4, wide)) : 0.0;
            ivec2 first = ivec2(floor(p / kinds.v[k].every - 0.5));
            vec3 sum = vec3(0.0);
            float most = 0.0, open = 1.0;
            for (int n = 0; n < 4; ++n) {
                Standing one = standIn(kinds, k, first + ivec2(n & 1, n >> 1));
                if (one.luck >= share) {
                    continue;
                }
                float itsFar = distance(vec3(one.at.x, position.y, one.at.y), eye);
                bool real = bounced && grows ? itsFar < kPlantsBounce : (seenBy(one.key, itsFar / (itsSeen * one.size)) & (seenBit == 0u ? kAllSee : seenBit)) != 0u;
                if (real) {
                    continue;
                }
                // It stands up: it hides what lies behind it.
                vec2 off = p - one.at, shadow = off;
                off -= onward * clamp(dot(off, onward), 0.0, min(0.8 * tall * one.size / rise, 0.6 * kinds.v[k].every));
                float reach = kinds.v[k].wide * one.size, ragged = 0.55 * reach * leaves, soft = 0.45 * reach + wide;
                float here = clamp(kinds.v[k].dense * (1.0 + 1.1 * leaves), 0.0, 1.0) * (1.0 - smoothstep(reach - 0.4 * soft, reach + 0.6 * soft, length(off) + ragged));
                // And its shadow falls away from the sun.
                shadow += sunward * clamp(-dot(shadow, sunward), 0.0, min(0.8 * tall * one.size / sunRise, 0.8 * kinds.v[k].every));
                shaded = 1.0 - (1.0 - shaded) * (1.0 - kinds.v[k].dense * (1.0 - smoothstep(reach - 0.3 * soft, reach + 0.7 * soft, length(shadow) + ragged)));
                float[3] own = StandMeshes(land.shapes).v[kinds.v[k].firstMesh + shapeOf(kinds, k, one.key) * kinds.v[k].levels].look;
                sum += here * vec3(own[0], own[1], own[2]) * (1.0 + 0.3 * leaves);
                most += here;
                open *= 1.0 - here;
            }
            covered = 1.0 - open;
            look = mix(look, sum / max(most, 1e-4), apart * step(1e-4, most));
        }
        if (apart < 1.0) {
            float size = kinds.v[k].low * pow(kinds.v[k].high / kinds.v[k].low, 0.36);
            float area = kinds.v[k].dense * size * size * kinds.v[k].wide * (3.1416 * kinds.v[k].wide + 1.4 * tall / rise) / (kinds.v[k].every * kinds.v[k].every);
            float gone = bounced && grows ? 1.0 : smoothstep(0.78 * itsSeen * kinds.v[k].low, itsSeen * kinds.v[k].high, far), mean = gone * (1.0 - exp(-share * area));
            covered = mix(mean, covered, apart);
            shaded = mix(1.0 - exp(-gone * share * kinds.v[k].dense * size * size * kinds.v[k].wide * (3.1416 * kinds.v[k].wide + 1.4 * tall / sunRise) / (kinds.v[k].every * kinds.v[k].every)), shaded, apart);
        }
        colour = mix(colour * (1.0 - 0.55 * shaded), look * (grows ? mix(vec3(1.0), grown, kinds.v[k].uneven) : vec3(1.0)), covered);
        paintedGrowth = mix(paintedGrowth, grows ? 1.0 : 0.0, covered);
    }
    return colour * clamp(1.0 + 0.30 * relief * paintedGrowth, 0.55, 1.45);
}
#endif

// Uniform in [0, 1) from the pixel, the frame and a per-use index.
vec2 random2(uvec2 pixel, uint index) {
    uvec3 h = pcg3d(uvec3(pixel, PATH_FRAME * 64u + index));
    return vec2(h.xy >> 8u) * (1.0 / 16777216.0);
}

mat3 basisAround(vec3 n) {
    vec3 t = normalize(cross(abs(n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), n));
    return mat3(t, cross(n, t), n);
}

#ifdef SURFACE_FRAGMENT
// The path's ray cone: its width in metres where the ray starts, and how much
// wider it gets per metre. Textures read at that size neither shimmer nor
// touch their large levels after a diffuse bounce.
struct PathCone {
    float width;
    float spread;
};
PathCone pathCone = PathCone(0.0, 0.0);
const float kTerrainShadowDetail = 4.0; // m, a texel of its near window
const float kRadianceNear = 0.25; // of a cell
const float kDiffuseSpread = 0.25;
#endif

vec3 madeNormal = vec3(0.0, 1.0, 0.0);
// The hit's material as the raster path evaluates it.
Surface hitSurface(RayHit hit, vec3 direction) {
    surfaceIn.relativePosition = hit.position - pc.scene.cameraPosition;
    surfaceIn.worldPosition = hit.position;
    surfaceIn.dpdx = vec3(0.0);
    surfaceIn.dpdy = vec3(0.0);
    surfaceIn.uv = hit.uv;
    surfaceIn.uvDx = vec2(0.0);
    surfaceIn.uvDy = vec2(0.0);
    surfaceIn.terrainUvDx = vec2(0.0);
    surfaceIn.terrainUvDy = vec2(0.0);
#ifdef SURFACE_FRAGMENT
    {
        // The cone's ellipse on the surface: `width` across the ray's plane,
        // longer along it at grazing angles.
        float width = pathCone.width + pathCone.spread * hit.t;
        vec3 n = hit.terrain ? terrainNormal() : hit.normal;
        float cosine = max(abs(dot(n, direction)), 0.02);
        vec3 across = cross(n, direction);
        float sine = length(across);
        across = sine > 1e-3 ? across / sine : basisAround(n)[0];
        vec3 along = cross(across, n);
        surfaceIn.dpdx = across * width;
        surfaceIn.dpdy = along * (width / cosine);
        // The triangle's average texels per metre; its texture directions are
        // not known here, so the shorter axis of the ellipse stands for both.
        surfaceIn.uvDx = vec2(width * hit.uvPerMetre, 0.0);
        surfaceIn.uvDy = vec2(0.0, width * hit.uvPerMetre);
        vec2 scale = 1.0 / (pc.scene.terrain.spacing *
                            vec2(pc.scene.terrain.width, pc.scene.terrain.height));
        surfaceIn.terrainUvDx = surfaceIn.dpdx.xz * scale;
        surfaceIn.terrainUvDy = surfaceIn.dpdy.xz * scale;
    }
#endif
    surfaceIn.tangent = hit.tangent;
    surfaceIn.tint = hit.tint;
    surfaceIn.height = hit.height;
    surfaceIn.streamFade = 1.0;
    surfaceIn.crownVisibility = 1.0;
    bool madeFar = hit.terrain && pc.scene.terrain.enabled == kMadeTerrain;
#ifdef SURFACE_FRAGMENT
    vec3 made = hit.tint;
    if (madeFar || hit.ground) { // plants end before the tiles of the land do
        // Where the ground is seen flat, a pixel covers more of it.
        float wide = pathCone.width + pathCone.spread * hit.t;
        vec3 normal = hit.terrain ? terrainNormal() : hit.geometricNormal;
        float steep = max(abs(dot(normal, direction)), 0.03);
        if (madeFar) {
            made = landColour(hit.position, wide, normal);
            madeNormal = normal;
        }
        made = paintStands(hit.position, direction, steep, wide / sqrt(steep), made);
        surfaceIn.tint = made;
    }
#endif
    if (hit.terrain) {
        vec3 normal = terrainNormal();
        Surface ground;
        if (pc.scene.terrain.enabled == kGreyTerrain) {
            ground = proceduralTerrain(normal);
            ground.baseColor = kGreyGround;
            ground.perceptualRoughness = 1.0;
        } else if (pc.scene.terrain.enabled == kMadeTerrain) {
            ground = proceduralTerrain(normal);
#ifdef SURFACE_FRAGMENT
            ground.baseColor = made;
            ground.normal = madeNormal;
#else
            ground.baseColor = landColour(hit.position, 0.05, ground.normal);
#endif
            ground.perceptualRoughness = 0.95;
        } else {
            ground = pc.scene.terrain.enabled != 0u ? terrainSurface(normal) : proceduralTerrain(normal);
        }
        return ground;
    }
    Material material = pc.scene.materials.materials[hit.materialIndex];
    Surface s = materialSurface(material, hit.normal);
    s.baseColor = mix(s.baseColor, hit.soil.rgb, hit.soil.a);
    s.perceptualRoughness = mix(s.perceptualRoughness, 0.95, hit.soil.a);
    if (material.diffuseTransmission > 0.0) {
        s.perceptualRoughness = max(s.perceptualRoughness, pc.scene.foliageRoughnessFloor);
    }
    return s;
}

// What mesh.frag writes to the diffuse albedo guide: the reflected share.
vec3 diffuseAlbedo(RayHit hit, Surface s) {
    vec3 albedo = s.baseColor * (1.0 - s.metallic);
    if (!hit.terrain) {
        albedo *= 1.0 - pc.scene.materials.materials[hit.materialIndex].diffuseTransmission;
    }
    return albedo;
}

struct Lobes {
    vec3 diffuse;      // reflected Lambert albedo, (1 - f) x base x (1 - metallic)
    vec3 transmitted;  // f x transmission colour x (1 - metallic), Lambert on the back
    vec3 f0;
    float solid; // RayHit's: times all of the specular lobe
    float growth; // how much of it is painted plants (growthShine)
    float a;           // GGX alpha
    bool specular;
};

// The raster path's BSDF (lighting.glsl, mesh.frag): Lambert front, KHR
// diffuse transmission back, GGX specular with energy compensation; the
// raster's occlusion approximations (material AO, micro, crown, plant base)
// are left out: the path tracer sees the geometry they stand for.
Lobes hitLobes(RayHit hit, Surface s) {
    Lobes l;
    float f = 0.0;
    vec3 transmissionColor = vec3(0.0);
    if (!hit.terrain) {
        Material m = pc.scene.materials.materials[hit.materialIndex];
        f = m.diffuseTransmission;
        transmissionColor = m.diffuseTransmissionColor * hit.tint;
        if (m.diffuseTransmissionColorTexture != kNoTexture) {
#ifdef SURFACE_FRAGMENT
            transmissionColor *= textureGrad(textures[nonuniformEXT(m.diffuseTransmissionColorTexture)], hit.uv, surfaceIn.uvDx, surfaceIn.uvDy).rgb;
#else
            transmissionColor *= textureLod(textures[nonuniformEXT(m.diffuseTransmissionColorTexture)], hit.uv, 0.0).rgb;
#endif
        }
    }
    l.specular = true;
    if (PATH_MODE == kReferenceWhite || PATH_MODE == kReferenceLeaf || PATH_MODE == kReferenceSun) {
        s.baseColor = vec3(1.0);
        s.metallic = 0.0;
        l.specular = false;
        f = PATH_MODE == kReferenceLeaf && f > 0.0 ? 0.5 : 0.0;
        transmissionColor = vec3(1.0);
    }
    l.diffuse = s.baseColor * (1.0 - s.metallic) * (1.0 - f);
    l.transmitted = transmissionColor * (f * (1.0 - s.metallic));
    l.f0 = mix(vec3(0.04), s.baseColor, s.metallic);
    l.growth = hit.terrain || hit.ground ? paintedGrowth : 0.0;
    l.solid = hit.terrain && pc.scene.terrain.enabled == kMadeTerrain ? landSolid(landBare) : hit.solid;
    float roughness = clamp(s.perceptualRoughness, kMinPerceptualRoughness, 1.0);
    l.a = roughness * roughness;
    return l;
}

vec3 specularBrdf(Lobes l, vec3 N, vec3 V, vec3 L, vec3 energyCompensation) {
    vec3 H = normalize(V + L);
    float NoV = max(dot(N, V), 1e-4);
    float NoL = clamp(dot(N, L), 0.0, 1.0);
    return l.solid * distributionGgx(clamp(dot(N, H), 0.0, 1.0), l.a) *
           visibilitySmithGgxCorrelated(NoV, NoL, l.a) *
           fresnelSchlick(l.f0, clamp(dot(L, H), 0.0, 1.0)) * energyCompensation;
}

vec3 cosineDirection(vec3 n, vec2 u) {
    float r = sqrt(u.x);
    float phi = 2.0 * kPi * u.y;
    return basisAround(n) * vec3(r * cos(phi), r * sin(phi), sqrt(max(1.0 - u.x, 0.0)));
}

// GGX visible normals (Heitz 2018), V in the local frame of n.
vec3 sampleGgxVisibleNormal(vec3 n, vec3 V, float a, vec2 u) {
    mat3 frame = basisAround(n);
    vec3 v = transpose(frame) * V;
    vec3 vh = normalize(vec3(a * v.x, a * v.y, v.z));
    float lensq = vh.x * vh.x + vh.y * vh.y;
    vec3 t1 = lensq > 0.0 ? vec3(-vh.y, vh.x, 0.0) / sqrt(lensq) : vec3(1.0, 0.0, 0.0);
    vec3 t2 = cross(vh, t1);
    float r = sqrt(u.x);
    float phi = 2.0 * kPi * u.y;
    float p1 = r * cos(phi);
    float p2 = r * sin(phi);
    float sv = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - sv) * sqrt(max(1.0 - p1 * p1, 0.0)) + sv * p2;
    vec3 nh = p1 * t1 + p2 * t2 + sqrt(max(1.0 - p1 * p1 - p2 * p2, 0.0)) * vh;
    return frame * normalize(vec3(a * nh.x, a * nh.y, max(nh.z, 0.0)));
}

float smithG1(float NoX, float a) {
    float a2 = a * a;
    return 2.0 * NoX / (NoX + sqrt(a2 + (1.0 - a2) * NoX * NoX));
}

// TLAS (alpha-tested) and heightfield between `origin` and the sun. `coarse`: the
// ground's shadow from its map (4 m) where there is one, not marched for. `mask`:
// traceClosest's.
float sunRayVisibility(vec3 origin, vec3 direction, bool coarse, uint mask) {
    float ground = coarse ? terrainShadowVisibility(pc.scene, origin) : -1.0;
    if (ground == 0.0) {
        return 0.0;
    }
    rayQueryEXT query;
    rayQueryInitializeEXT(query, accelerationStructureEXT(pc.scene.tlas),
                          gl_RayFlagsTerminateOnFirstHitEXT | LEAF_RAY_FLAGS,
                          mask, origin, 0.0, direction,
                          kShadowRayLength);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) ==
                gl_RayQueryCandidateIntersectionTriangleEXT &&
            alphaTestCandidate(query)) {
            rayQueryConfirmIntersectionEXT(query);
        }
    }
    if (rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
        return 0.0;
    }
    if (ground >= 0.0) {
        return ground;
    }
    return terrainOccludes(pc.scene, origin, direction, kShadowRayLength) ? 0.0 : 1.0;
}

// Sun irradiance at `world` relative to the sun's illuminance: atmosphere
// transmittance and cloud shadow, as the raster path's sunAtSurface.
vec3 sunAt(vec3 world) {
    vec3 p = atmospherePosition(world);
    float height = length(p);
    return transmittanceToSun(height, dot(p / height, pc.scene.sunDirection)) * cloudShadow(world);
}

// The sky along a ray that leaves the scene, as the raster ambient reads it:
// the sky-view LUT behind the sky capture's clouds. No sun disk (sampled by
// next-event estimation only).
vec3 skyAlong(vec3 origin, vec3 direction) {
    if (PATH_MODE == kReferenceWhite || PATH_MODE == kReferenceLeaf) {
        return vec3(1.0);
    }
    if (PATH_MODE == kReferenceSun) {
        return vec3(0.0);
    }
    vec4 clouds = skyCaptureAt(direction);
    return skyLuminance(atmospherePosition(origin), direction) * clouds.a + clouds.rgb;
}

vec3 offsetAlong(RayHit hit, vec3 direction) {
    float eps = 1.0e-3 + 1.0e-5 * hit.t;
    // Above a heightfield is outside it, whatever the slope: a downhill ray
    // offset along -up would start under the terrain and re-hit at once.
    if (hit.terrain) {
        return hit.position + vec3(0.0, eps, 0.0);
    }
    return hit.position + hit.geometricNormal * (dot(direction, hit.geometricNormal) >= 0.0 ? eps : -eps);
}

// A surface a path has met, as it sends light back along it.
struct PathSurface {
    Lobes lobes;
    vec3 N;
    vec3 V;
    vec2 dfg;
    vec3 energyCompensation;
};

PathSurface pathSurface(RayHit hit, vec3 direction) {
    Surface s = hitSurface(hit, direction);
    PathSurface p;
    p.lobes = hitLobes(hit, s);
    p.N = s.normal;
    p.V = -direction;
    // The shading normal faces the viewer (a normal map can tilt it past).
    if (dot(p.N, p.V) < 0.0) {
        p.N = normalize(p.N - 1.01 * dot(p.N, p.V) * p.V);
    }
    p.dfg = textureLod(dfgLut, vec2(max(dot(p.N, p.V), 1e-4), sqrt(p.lobes.a)), 0.0).xy;
    p.energyCompensation = 1.0 + p.lobes.f0 * (1.0 / max(p.dfg.y, 1e-4) - 1.0);
    return p;
}

// What it sends back of the sun's light; `sun`: what arrives where nothing is in
// the way. `coarse`, `mask`: sunRayVisibility's.
vec3 sunReflected(RayHit hit, PathSurface p, vec2 u, bool coarse, uint mask, out vec3 sun) {
    Lobes l = p.lobes;
    vec3 L = sunDiskDirection(pc.scene, u.x, u.y);
    float NoL = dot(p.N, L);
    sun = sunAt(hit.position);
    // The lit side is the geometric normal's (mesh.frag's rule): a
    // thin surface's Lambert lobes take |N.L| where the shading
    // normal disagrees, GGX only where both face the sun.
    float NgoL = dot(hit.geometricNormal, L);
    bool thin = any(greaterThan(l.transmitted, vec3(0.0)));
    vec3 f = vec3(0.0);
    if (NgoL > 0.0 && NoL > 0.0) {
        f = l.diffuse / kPi * (l.growth > 0.0 ? mix(1.0, growthShine(p.V, L), l.growth) : 1.0) + (l.specular ? specularBrdf(l, p.N, p.V, L, p.energyCompensation) : vec3(0.0));
    } else if (NgoL > 0.0 && thin) {
        f = l.diffuse / kPi;
    } else if (NgoL < 0.0) {
        f = l.transmitted / kPi;
    }
    if (all(lessThanEqual(f, vec3(0.0))) || all(lessThanEqual(sun, vec3(0.0)))) {
        return vec3(0.0);
    }
    return f * abs(NoL) * sun * sunRayVisibility(offsetAlong(hit, L), L, coarse, mask);
}

// Turns the path to where it goes on, by one lobe picked by its albedo; false:
// it ends here.
bool pathGoesOn(PathSurface p, vec2 pick, vec2 u, inout vec3 direction, inout vec3 throughput) {
    const vec3 kLuminance = vec3(0.2126, 0.7152, 0.0722);
    Lobes l = p.lobes;
    float wd = dot(l.diffuse, kLuminance);
    float wt = dot(l.transmitted, kLuminance);
    float ws = l.specular ? dot(mix(p.dfg.xxx, p.dfg.yyy, l.f0) * p.energyCompensation, kLuminance) * l.solid : 0.0;
    float total = wd + wt + ws;
    if (total <= 0.0) {
        return false;
    }
    float x = pick.x * total;
    if (x < wd) {
        direction = cosineDirection(p.N, u);
        throughput *= l.diffuse * (total / wd);
    } else if (x < wd + wt) {
        direction = cosineDirection(-p.N, u);
        throughput *= l.transmitted * (total / wt);
    } else {
        vec3 H = sampleGgxVisibleNormal(p.N, p.V, l.a, u);
        vec3 L = reflect(-p.V, H);
        float NoL = dot(p.N, L);
        if (NoL <= 0.0) {
            return false;
        }
        float NoV = max(dot(p.N, p.V), 1e-4);
        vec3 H2 = normalize(p.V + L);
        vec3 F = l.solid * fresnelSchlick(l.f0, clamp(dot(L, H2), 0.0, 1.0));
        float G2 = 4.0 * visibilitySmithGgxCorrelated(NoV, NoL, l.a) * NoL * NoV;
        throughput *= F * p.energyCompensation * (G2 / smithG1(NoV, l.a)) * (total / ws);
        direction = L;
    }
    return true;
}

#ifdef SURFACE_FRAGMENT
// From a place on a piece of a plant that moves in the wind to the same place on
// the plant as bounced light meets it, whole (moving_pose.comp). Without, light
// left a branch from inside its other self.
vec3 toWholePlant(RayHit hit) {
    uint index = hit.instance - kPlacedBase;
    PlacedInstance placed = pc.scene.placedInstances.placed[index];
    MovingBuffer moving = pc.scene.moving;
    MovingPlant plant = moving.plants.plants[pc.scene.prototypes.prototypes[placed.prototype].plant - 1u];
    PlantWind wind = plantWind(moving, pc.scene.wind, placed, index, pc.scene.cameraPosition);
    vec3 there = applyRigid(partPose(moving, wind, plant, hit.part), hit.objectPosition);
    wind.detail = 0.0;
    vec3 whole = applyRigid(partPose(moving, wind, plant, plant.stem), hit.objectPosition);
    return rotateByQuaternion(placedRotation(placed), (whole - there) * placedScale(placed));
}
#endif

#ifdef SURFACE_FRAGMENT
// What all further bounces come to at a surface, where that is known: with
// `strict`, not for a mirror's ray, nor where the path has gone so short a way that
// the cell is mostly the surface it comes from. From a place up to half a cell off
// (`u`), so that cells' edges turn to noise.
bool rememberedLight(RayHit hit, float spread, vec2 u, bool strict, out vec3 light) {
    light = vec3(0.0);
    float cell = radianceCellSize(hit.position);
    if (strict && (hit.t <= kRadianceNear * cell || spread < 0.5 * kDiffuseSpread)) {
        return false;
    }
    vec2 aside = (u - 0.5) * cell;
    mat3 frame = basisAround(hit.geometricNormal);
    return radianceAt(hit.position + frame[0] * aside.x + frame[1] * aside.y, hit.geometricNormal, light);
}

// A unit vector in 32 bits: the octahedron unfolded.
uint packDirection(vec3 d) {
    vec2 p = d.xz / (abs(d.x) + abs(d.y) + abs(d.z));
    if (d.y < 0.0) {
        p = (1.0 - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    }
    return packSnorm2x16(p);
}

vec3 unpackDirection(uint packed) {
    vec2 p = unpackSnorm2x16(packed);
    vec3 d = vec3(p.x, 1.0 - abs(p.x) - abs(p.y), p.y);
    if (d.y < 0.0) {
        d.xz = (1.0 - abs(d.zx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.z >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(d);
}
#endif

// The first surface of a path, for the denoiser's guides, motion and depth.
struct PathStart {
    bool hit;
    bool terrain;
    vec3 relative; // to the camera
    vec3 normal;
    float perceptualRoughness;
    vec3 diffuseAlbedo;
    vec3 specularAlbedo;
    uint instance;
    uint material;
    uint part; // RayHit's
    vec3 objectPosition;
    vec3 stalk;
};

// Exposed radiance (relative, in the furnace modes) along a ray from the
// camera, haze included. A path that leaves at once returns 0 and a start
// without a hit if `skyBehind` is false: the caller draws the sky. Light
// that arrives after the first surface is capped at `cap` exposed luminance
// per path (0: no cap): single very bright paths are noise no filter removes.
vec3 tracePath(vec3 origin, vec3 direction, uvec2 pixel, uint maxBounces, bool skyBehind, float cap,
               out PathStart start) {
    start = PathStart(false, false, vec3(0.0), vec3(0.0), 1.0, vec3(0.5), vec3(0.0), 0u, ~0u, 0u,
                      vec3(0.0), vec3(0.0));
    bool sunOn = PATH_MODE == kReferenceRadiance || PATH_MODE == kReferenceSun;
    vec3 radiance = vec3(0.0);
    vec3 firstRadiance = vec3(0.0); // of it, the light the first surface sent
    vec3 throughput = vec3(1.0);
#ifdef PATH_FIRST // the rest is path_bounce.comp's
    maxBounces = 1u;
    PathRay next = PathRay(vec3(0.0), kNoPathRay, uvec2(0u), 0u, 0u);
#endif
    for (uint bounce = 0u; bounce < maxBounces; ++bounce) {
        uint mask = kSeenMask;
#ifdef SURFACE_FRAGMENT
        // Four rays beside each other are of the four kinds, and take turns.
        seenBit = bounce > 0u ? 0u : 0x10u << (((pixel.x & 1u) + 2u * (pixel.y & 1u) + PATH_FRAME) & 3u);
        mask = bounce > 0u ? kWholeMask : mask | seenBit;
#endif
        RayHit hit = traceClosest(origin, direction, kRayLength, mask);
        if (!hit.hit) {
            if (bounce == 0u && !skyBehind) {
#ifdef PATH_FIRST
                pc.scene.radiance.rays.rays[pixel.y * uint(round(1.0 / pc.scene.inverseResolution.x)) + pixel.x] =
                    next;
#endif
                return vec3(0.0);
            }
            radiance += throughput * skyAlong(origin, direction);
            break;
        }
#ifdef SURFACE_FRAGMENT
        if (bounce > 0u && pc.scene.radiance.on != 0u) {
            vec3 known;
            if (rememberedLight(hit, pathCone.spread, random2(pixel, 1u + bounce * 4u), true, known)) {
                radiance += throughput * known;
                break;
            }
        }
#endif
        PathSurface surface = pathSurface(hit, direction);
        Lobes l = surface.lobes;
        vec3 N = surface.N;
        vec2 dfg = surface.dfg;
        uint r = 1u + bounce * 4u;
        if (bounce == 0u) {
            start.hit = true;
            start.terrain = hit.terrain;
            start.relative = hit.position - pc.scene.cameraPosition;
            start.normal = N;
            start.perceptualRoughness = sqrt(l.a);
            // What leaves a leaf's back counts: its light is diffuse too.
            start.diffuseAlbedo = l.diffuse + l.transmitted;
            start.specularAlbedo = l.solid * mix(dfg.xxx, dfg.yyy, l.f0);
            start.instance = hit.instance;
            start.part = hit.part;
            start.objectPosition = hit.objectPosition;
            start.stalk = hit.stalk;
            start.material = hit.terrain ? ~0u : hit.materialIndex;
        }

        if (sunOn && pc.scene.sunDirection.y > -0.05) {
            bool coarse = false;
#ifdef SURFACE_FRAGMENT
            // In light that has bounced, or that far off, its map's detail is lost.
            coarse = bounce > 0u || pathCone.width + pathCone.spread * hit.t > kTerrainShadowDetail;
#endif
            vec3 sun;
            vec3 contribution = throughput * sunReflected(hit, surface, random2(pixel, r), coarse, mask, sun);
            if (PATH_MODE == kReferenceSun && any(greaterThan(contribution, vec3(0.0)))) {
                // The estimate over the closed form E cos / pi (no
                // visibility), for the disk sampling's normalization.
                float closed = max(dot(N, pc.scene.sunDirection), 0.0) / kPi;
                return closed > 0.0 ? contribution / (sun * closed) : vec3(0.0);
            }
            radiance += contribution;
            if (bounce == 0u) {
                firstRadiance = contribution;
            }
        }
        if (PATH_MODE == kReferenceSun) {
            break;
        }

        if (!pathGoesOn(surface, random2(pixel, r + 1u), random2(pixel, r + 2u), direction, throughput)) {
            break;
        }
        origin = offsetAlong(hit, direction);
#ifdef SURFACE_FRAGMENT
        if (hit.part != 0u && hit.instance >= kPlacedBase) {
            origin += toWholePlant(hit);
        }
        pathCone.width += pathCone.spread * hit.t;
        pathCone.spread = max(pathCone.spread, kDiffuseSpread * min(4.0 * l.a, 1.0));
#endif
#ifdef PATH_FIRST
        next.origin = origin - pc.scene.cameraPosition;
        next.direction = packDirection(direction);
        next.through = uvec2(packHalf2x16(throughput.rg), packHalf2x16(vec2(throughput.b, cap)));
        break;
#endif

        if (bounce >= 2u) {
            float q = min(max(max(throughput.r, throughput.g), throughput.b), 0.95);
            if (random2(pixel, r + 3u).x >= q) {
                break;
            }
            throughput /= q;
        }
    }
    if (PATH_MODE == kReferenceRadiance) {
        if (cap > 0.0) {
            vec3 later = radiance - firstRadiance;
            float luminance = dot(later * pc.scene.sunIlluminance, vec3(0.2126, 0.7152, 0.0722)) *
                              pc.scene.exposure.exposure;
            radiance = firstRadiance + later * min(1.0, cap / max(luminance, 1e-6));
        }
        if (start.hit) {
            float hazeTransmittance;
            radiance = applyAerialPerspective(radiance, start.relative, 1.0, hazeTransmittance);
#ifdef PATH_FIRST
            next.spreadHaze = packHalf2x16(vec2(pathCone.spread, hazeTransmittance));
#endif
        }
#ifdef PATH_FIRST
        pc.scene.radiance.rays.rays[pixel.y * uint(round(1.0 / pc.scene.inverseResolution.x)) + pixel.x] = next;
#endif
        return radiance * pc.scene.sunIlluminance * pc.scene.exposure.exposure;
    }
    return radiance;
}

#endif
