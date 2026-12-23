// Surface lighting shared by the scene's fragment shaders (mesh.frag and its
// variants, voxel.frag): sun shadow rays, the BRDF, sky ambient and aerial
// perspective. Include after common.glsl, atmosphere.glsl, material.glsl and
// terrain.glsl, with GL_EXT_ray_query enabled.
#ifndef LIGHTING_GLSL
#define LIGHTING_GLSL

#include "farfield.glsl"
#include "weather.glsl"
#include "clouds.glsl"
#include "gi.glsl"
#include "near_field.glsl"

// The pixel the froxel lookups (aerial perspective) take: the fragment's,
// or a compute shader's own (reference.comp defines it first).
#ifndef SHADING_PIXEL
#define SHADING_PIXEL gl_FragCoord.xy
#endif

const float kGroundAlbedo = 0.1;
const float kMinPerceptualRoughness = 0.045;

// ---------------------------------------------------------------- Shadows

// Only opaque and alpha-masked instances cast shadows (see buildTlas); the
// placed trees of far-field layers have their own bit. Must match
// gpu_types.h.
const uint kShadowCasterMask = 0x01u;
const uint kFarFieldCasterMask = 0x04u;
// Everything with its plants whole, none in the pieces that move in the wind: rays
// sort through those pieces' many boxes for most of their time.
const uint kWholeMask = 0x08u;
// Receivers farther from the camera than this see the far field's voxels
// instead of the trees in the TLAS or the cascades (when
// SceneData.voxelFarShadows is set): the far switch's distance for a 25 m
// tree at 1440p. One representation per ray, so no tree occludes twice.
const float kFarShadowDistance = 4000.0;

// Alpha-masked geometry is non-opaque in the acceleration structure, so the
// ray query reports each candidate hit; we accept it only where the base
// color alpha times the vertex alpha (COLOR_0) passes the material's cutoff.
// How wide the ray being traced is where it starts, and how much wider a metre on: leaves are
// tested at that size. 0, 0: at their finest.
vec2 alphaCone = vec2(0.0);

bool alphaTestCandidate(rayQueryEXT query) {
    HitTriangle triangle =
        hitTriangle(pc.scene, rayQueryGetIntersectionInstanceCustomIndexEXT(query, false),
                    rayQueryGetIntersectionGeometryIndexEXT(query, false),
                    rayQueryGetIntersectionPrimitiveIndexEXT(query, false));
    MeshInfo mesh = pc.scene.meshes.meshes[triangle.mesh];
    vec2 barycentrics = rayQueryGetIntersectionBarycentricsEXT(query, false);

    Vertex v0 = loadVertex(pc.scene, mesh, triangle.vertices.x);
    Vertex v1 = loadVertex(pc.scene, mesh, triangle.vertices.y);
    Vertex v2 = loadVertex(pc.scene, mesh, triangle.vertices.z);
    vec3 w = vec3(1.0 - barycentrics.x - barycentrics.y, barycentrics);
    vec2 uv = w.x * vec2(v0.uvX, v0.uvY) + w.y * vec2(v1.uvX, v1.uvY) +
              w.z * vec2(v2.uvX, v2.uvY);

    Material m = pc.scene.materials.materials[mesh.materialIndex];
    float alpha = m.baseColorFactor.a * (w.x * v0.alpha + w.y * v1.alpha + w.z * v2.alpha);
    if (m.baseColorTexture != kNoTexture) {
        float level = 0.0;
        if (alphaCone.x + alphaCone.y > 0.0) {
            float texels = float(textureSize(textures[nonuniformEXT(m.baseColorTexture)], 0).x) * mesh.uvPerMetre;
            level = max(log2(max((alphaCone.x + alphaCone.y * rayQueryGetIntersectionTEXT(query, false)) * texels, 1e-6)), 0.0);
        }
        alpha *= textureLod(textures[nonuniformEXT(m.baseColorTexture)], uv, level).a;
    }
    return alpha >= m.alphaCutoff;
}

// Sun visibility of a far receiver from the far shadow map: a bilinear 2x2
// depth compare. The map holds the distance along the sun of the first
// 0.5-opacity point of the bricks, so a receiver deeper than that is
// shadowed. On a surface facing the sun, neighbouring texels differ in depth
// by about texel * cot(elevation), so the receiver moves one texel off its
// surface along the normal and takes a depth bias that grows with the
// surface's slope to the sun (clamped). Texels outside the map are lit.
const float kFarShadowBias = 2.0;
const float kFarShadowMaxSlope = 4.0;

float farShadowVisibility(vec3 world, vec3 normal, float start) {
    SceneBuffer scene = pc.scene;
    float NoL = clamp(dot(normal, scene.sunDirection), 0.05, 1.0);
    float slope = min(sqrt(1.0 - NoL * NoL) / NoL, kFarShadowMaxSlope);
    float bias = start + kFarShadowBias + scene.farShadowTexel * slope;
    world += normal * scene.farShadowTexel;
    vec3 u = vec3(scene.farShadowU[0], scene.farShadowU[1], scene.farShadowU[2]);
    vec3 v = vec3(scene.farShadowV[0], scene.farShadowV[1], scene.farShadowV[2]);
    vec3 d = vec3(scene.farShadowD[0], scene.farShadowD[1], scene.farShadowD[2]);
    vec2 position = (vec2(dot(world, u), dot(world, v)) -
                     vec2(scene.farShadowMinU, scene.farShadowMinV)) / scene.farShadowTexel - 0.5;
    float receiver = dot(world, d) - scene.farShadowMinD - bias;
    ivec2 base = ivec2(floor(position));
    vec2 weight = position - vec2(base);
    float lit = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 texel = base + ivec2(i & 1, i >> 1);
        float visible = 1.0;
        if (all(greaterThanEqual(texel, ivec2(0))) &&
            all(lessThan(texel, ivec2(scene.farShadowWidth, scene.farShadowHeight)))) {
            uint index = uint(texel.y) * scene.farShadowWidth + uint(texel.x);
            uint word = scene.farShadowTexels.words[index >> 1u];
            uint q = (word >> ((index & 1u) * 16u)) & 0xFFFFu;
            visible = q >= kFarShadowStepCap ? 1.0
                      : receiver <= float(q) * (1.0 / 65534.0) * scene.farShadowDepth ? 1.0
                                                                                      : 0.0;
        }
        lit += visible * ((i & 1) != 0 ? weight.x : 1.0 - weight.x) *
               ((i >> 1) != 0 ? weight.y : 1.0 - weight.y);
    }
    return lit;
}

// Raster shadow cascades: the normal offset (in texels) fights acne on
// receivers facing away from the sun, the depth bias (in texels of depth)
// covers the filter footprint's slope; both scale with the cascade's texel.
const float kShadowDepthBias = 1.0;

// Receiver in cascade i's light space: xy = map uv, z = receiver depth. The
// cascade's fields are read in place: copying the struct to a local costs
// ~1.8 ms per frame in mesh.frag.
bool cascadeCoords(uint i, vec3 relative, vec3 normal, out vec3 coords) {
    float texel = pc.scene.sunShadows.cascades[i].texel;
    float halfSize = pc.scene.sunShadows.cascades[i].halfSize;
    vec3 p = relative + normal * (kShadowNormalOffset * texel) -
             pc.scene.sunShadows.cascades[i].origin;
    vec2 lightUv = vec2(dot(p, pc.scene.sunShadows.u), dot(p, pc.scene.sunShadows.v));
    float depthNear = pc.scene.sunShadows.cascades[i].depthNear;
    float depthFar = pc.scene.sunShadows.cascades[i].depthFar;
    coords = vec3(lightUv / halfSize * 0.5 + 0.5,
                  (depthFar - dot(p, pc.scene.sunShadows.d)) / (depthNear + depthFar));
    return all(lessThanEqual(abs(lightUv), vec2(halfSize - 2.0 * texel)));
}

// The cascades' table entries carry a depth-compare sampler, so a tap is a
// hardware bilinear 2x2 compare.
layout(set = 1, binding = 1) uniform sampler2DShadow shadowMaps[];

#ifdef VISIBILITY_RESOLVE
#define cascadeTap(map, coords) textureLod(shadowMaps[nonuniformEXT(map)], coords, 0.0)
#else
#define cascadeTap(map, coords) texture(shadowMaps[nonuniformEXT(map)], coords)
#endif

// 3x3 tent from 4 bilinear compare taps (Castano 2013, The Witness; the
// weights are the tent's integrals over each tap's footprint).
float cascadeFiltered(uint i, vec3 coords) {
    uint map = pc.scene.sunShadows.cascades[i].texture;
    float texel = pc.scene.sunShadows.cascades[i].texel;
    float depthRange = pc.scene.sunShadows.cascades[i].depthNear +
                       pc.scene.sunShadows.cascades[i].depthFar;
    vec2 size = vec2(textureSize(shadowMaps[nonuniformEXT(map)], 0));
    float receiverDepth = coords.z + kShadowDepthBias * texel / depthRange;
    vec2 st = coords.xy * size;
    vec2 base = floor(st + 0.5);
    vec2 f = st + 0.5 - base;
    base = (base - 0.5) / size;
    vec2 w0 = 3.0 - 2.0 * f;
    vec2 w1 = 1.0 + 2.0 * f;
    vec2 o0 = ((2.0 - f) / w0 - 1.0) / size;
    vec2 o1 = (f / w1 + 1.0) / size;
    float sum = w0.x * w0.y * cascadeTap(map, vec3(base + vec2(o0.x, o0.y), receiverDepth)) +
                w1.x * w0.y * cascadeTap(map, vec3(base + vec2(o1.x, o0.y), receiverDepth)) +
                w0.x * w1.y * cascadeTap(map, vec3(base + vec2(o0.x, o1.y), receiverDepth)) +
                w1.x * w1.y * cascadeTap(map, vec3(base + vec2(o1.x, o1.y), receiverDepth));
    return sum / 16.0;
}

// Sun visibility from the raster cascades for a receiver at relative (to the
// camera) with geometric normal; 1 where no cascade covers it.
float cascadeVisibility(vec3 relative, vec3 normal) {
    float distanceToCamera = length(relative);
    for (uint i = 0u; i < kShadowCascades; ++i) {
        float radius = pc.scene.sunShadows.cascades[i].radius;
        vec3 coords;
        if (pc.scene.sunShadows.cascades[i].valid == 0u || distanceToCamera >= radius ||
            !cascadeCoords(i, relative, normal, coords)) {
            continue;
        }
        float visibility = cascadeFiltered(i, coords);
        float blend = smoothstep(radius * (1.0 - pc.scene.cascadeBlend), radius,
                                 distanceToCamera);
        if (blend > 0.0 && i + 1u < kShadowCascades) {
            vec3 nextCoords;
            if (pc.scene.sunShadows.cascades[i + 1u].valid != 0u &&
                cascadeCoords(i + 1u, relative, normal, nextCoords)) {
                visibility = mix(visibility, cascadeFiltered(i + 1u, nextCoords), blend);
            }
        }
        return visibility;
    }
    return 1.0;
}

// Traces one ray toward the sun: the fraction of sunlight that arrives. 0 if
// an object (the TLAS, from origin + start direction) or the terrain (its
// heightfield, marched from marchOrigin) blocks it. The TLAS goes first:
// inside canopies it hits within a few meters, where the terrain march would
// walk the whole pyramid first. A receiver beyond kFarShadowDistance traces
// the TLAS without the far-field trees, then the far field's transmittance
// from the same start. Without marchTerrain the caller accounts for the
// terrain itself (cluster_cull.comp's per-cluster visibility).
// In raster shadow mode (shadowMode 0) objects come from the cascades at
// relative (camera-relative position) and normal instead of the ray query,
// and beyond kFarShadowDistance from nothing but the far field: the other
// casters (rocks, saplings) aren't drawn that far, and without a ray-traced
// mode there is no TLAS.
bool farShadowReceiver(vec3 origin) {
    return pc.scene.voxelFarShadows != 0u &&
           distance(origin, pc.scene.cameraPosition) > kFarShadowDistance;
}

float traceSunVisibility(vec3 origin, vec3 marchOrigin, vec3 direction, float start,
                         bool marchTerrain, vec3 relative, vec3 normal) {
    bool far = farShadowReceiver(origin);
    float objects = 1.0;
    if (pc.scene.shadowMode == 0u) {
        if (!far) {
            objects = cascadeVisibility(relative, normal);
            if (objects <= 0.0) {
                return 0.0;
            }
        }
    } else {
        rayQueryEXT query;
        rayQueryInitializeEXT(query, accelerationStructureEXT(pc.scene.tlas),
                              gl_RayFlagsTerminateOnFirstHitEXT,
                              far ? kShadowCasterMask : kShadowCasterMask | kFarFieldCasterMask,
                              origin, start, direction, kShadowRayLength);
        while (rayQueryProceedEXT(query)) {
            if (rayQueryGetIntersectionTypeEXT(query, false) ==
                    gl_RayQueryCandidateIntersectionTriangleEXT &&
                alphaTestCandidate(query)) {
                rayQueryConfirmIntersectionEXT(query);
            }
        }
        if (rayQueryGetIntersectionTypeEXT(query, true) !=
            gl_RayQueryCommittedIntersectionNoneEXT) {
            return 0.0;
        }
    }
    if (marchTerrain) {
        float terrain = terrainShadowVisibility(pc.scene, marchOrigin);
        if (terrain < 0.0) {
            terrain = terrainOccludes(pc.scene, marchOrigin, direction, kShadowRayLength) ? 0.0
                                                                                        : 1.0;
        }
        if (terrain <= 0.0) {
            return 0.0;
        }
        objects *= terrain;
    }
    if (!far) {
        return objects;
    }
    if (pc.scene.farShadowMode != 0u) {
        return objects * farShadowVisibility(origin, normal, start);
    }
    FarFieldBuffer farField = pc.scene.farField;
    return objects *
           farFieldTransmittance(farField, origin, direction, start, kShadowRayLength, false);
}

// ---------------------------------------------------------------- Surface

struct Surface {
    vec3 baseColor;
    float alpha;
    float metallic;
    float perceptualRoughness;
    float occlusion;
    // AO that drives the micro shadow (see terrainMicroOcclusion).
    float microOcclusion;
    vec3 emissive;
    vec3 normal;
    // Parallax self-shadowing of the sun (1 = lit).
    float sunShadow;
};

// ---------------------------------------------------------------- BRDF
// Filament's standard model (google/filament, shaders/src/surface_brdf.fs):
// GGX distribution, height-correlated Smith visibility, Schlick Fresnel,
// Lambert diffuse, with multiple-scattering energy compensation.

float distributionGgx(float NoH, float a) {
    float a2 = a * a;
    float f = (NoH * a2 - NoH) * NoH + 1.0;
    return a2 / (kPi * f * f);
}

float visibilitySmithGgxCorrelated(float NoV, float NoL, float a) {
    float a2 = a * a;
    float ggxL = NoV * sqrt((NoL - NoL * a2) * NoL + a2);
    float ggxV = NoL * sqrt((NoV - NoV * a2) * NoV + a2);
    return 0.5 / (ggxV + ggxL);
}

vec3 fresnelSchlick(vec3 f0, float VoH) {
    float f = pow(1.0 - VoH, 5.0);
    return f + f0 * (1.0 - f);
}

// ---------------------------------------------------------------- Ambient occlusion

// Material AO is single-bounce visibility; light also reaches a cavity
// after bouncing inside it, more so the brighter its walls. Jimenez et al.
// 2016 fit that multi-bounce visibility as a cubic in AO per albedo.
vec3 multiBounceOcclusion(float visibility, vec3 albedo) {
    vec3 a = 2.0404 * albedo - 0.3324;
    vec3 b = -4.7951 * albedo + 0.6417;
    vec3 c = 2.7552 * albedo + 0.6903;
    return max(vec3(visibility), ((visibility * a + b) * visibility + c) * visibility);
}

// Micro shadows: the AO says how much of the hemisphere the cavity leaves
// open; a cone of that aperture around the normal hides the sun once N.L
// drops below it. Chan, "Material Advances in Call of Duty: WWII" (2018),
// as in Filament.
float microShadow(float NoL, float visibility) {
    float aperture = inversesqrt(1.0 - min(visibility, 0.9999));
    float shadow = clamp(NoL * aperture, 0.0, 1.0);
    return shadow * shadow;
}

// Diffuse AO applied to a reflection lobe (Lagarde and de Rousiers 2014):
// a narrow lobe seen head-on escapes most cavities; at grazing angles or
// with rough lobes it approaches the diffuse AO.
float specularAmbientOcclusion(float NoV, float visibility, float roughness) {
    return clamp(pow(NoV + visibility, exp2(-16.0 * roughness - 1.0)) - 1.0 + visibility,
                 0.0, 1.0);
}

// ---------------------------------------------------------------- Shading
// In three steps, so the caller decides whether to trace the sun's shadow
// ray: beginShading, addSunLight (only where NoL > 0 and the surface faces
// the sun), addAmbientLight. All lighting is relative to a sun illuminance
// of 1 (as in the atmosphere LUTs) and scaled by the real sun at the end.

struct Shading {
    vec3 N;
    // The mesh's interpolated normal, before the normal map (N where a
    // surface has none): the horizon of the ambient reflection.
    vec3 geometricNormal;
    vec3 V;
    vec3 L;
    float NoV;
    float NoL;
    float perceptualRoughness;
    float a;
    vec3 f0;
    vec3 diffuseColor;
    vec2 dfg;
    vec3 energyCompensation;
    // The atmosphere's position of the displayed point and the sun's light
    // reaching it.
    vec3 position;
    vec3 sunAtSurface;
    // The flat world position (GI probes).
    vec3 worldPosition;
    // Diffuse and specular are kept apart: a blended surface (glass) fades
    // its diffuse with alpha but keeps its full reflection.
    vec3 diffuseLight;
    vec3 specularLight;
    // addAmbientLight's probe sample (GI on), reused by addTransmittedAmbient.
    GiSample gi;
    // Leaf light (Renderer::setLeafLight): the sun highlight's and the
    // ambient specular's scale (1 off a leaf), and for the canopy ambient
    // the crown's sky visibility (diffuse, and along R; < 0 off a leaf) and
    // the leaf's single-scattering albedo (reflected + transmitted).
    float leafSunSpecular;
    float leafAmbientSpecular;
    float leafVisibility;
    float leafVisibilityR;
    vec3 leafAlbedo;
};

// Specular antialiasing for foliage (Renderer::setFoliageSpecularAa):
// the normals a pixel covers spread its highlight, so widen alpha^2 by
// their variance (Tokuyoshi and Kaplanyan 2019, "Improved Geometric
// Specular Antialiasing"; as Filament's normalFiltering). `normalChange` is
// |dN/dx|^2 + |dN/dy|^2 per pixel.
const float kSpecularAaVariance = 0.15;
const float kSpecularAaThreshold = 0.2;
float specularAaRoughness(float perceptualRoughness, float normalChange) {
    float alpha = perceptualRoughness * perceptualRoughness;
    float kernel = min(2.0 * kSpecularAaVariance * normalChange, kSpecularAaThreshold);
    return sqrt(sqrt(clamp(alpha * alpha + kernel, 0.0, 1.0)));
}

// `relativePosition` is the flat world's, relative to the camera.
Shading beginShading(Surface s, vec3 relativePosition) {
    Shading sh;
    sh.N = s.normal;
    sh.geometricNormal = s.normal;
    sh.V = normalize(-relativePosition);
    sh.L = pc.scene.sunDirection;
    sh.NoV = max(dot(sh.N, sh.V), 1e-4);

    sh.perceptualRoughness = clamp(s.perceptualRoughness, kMinPerceptualRoughness, 1.0);
    sh.a = sh.perceptualRoughness * sh.perceptualRoughness;
    // Dielectrics reflect ~4% at normal incidence; metals tint reflection.
    sh.f0 = mix(vec3(0.04), s.baseColor, s.metallic);
    sh.diffuseColor = s.baseColor * (1.0 - s.metallic);

    sh.dfg = textureLod(dfgLut, vec2(sh.NoV, sh.perceptualRoughness), 0.0).xy;
    sh.energyCompensation = 1.0 + sh.f0 * (1.0 / max(sh.dfg.y, 1e-4) - 1.0);

    // The atmosphere is a sphere: light the point where it is displayed,
    // not the flat point d^2 / 2R above it (shadow rays stay flat).
    sh.position = atmospherePosition(
        pc.scene.cameraPosition + displayedPosition(pc.scene, relativePosition).xyz);
    float height = length(sh.position);
    vec3 up = sh.position / height;
    sh.worldPosition = pc.scene.cameraPosition + relativePosition;
    sh.sunAtSurface = transmittanceToSun(height, dot(up, sh.L)) *
                      cloudShadow(relativePosition + pc.scene.cameraPosition);

    sh.diffuseLight = vec3(0.0);
    sh.specularLight = vec3(0.0);
    sh.NoL = clamp(dot(sh.N, sh.L), 0.0, 1.0);
    sh.leafSunSpecular = 1.0;
    sh.leafAmbientSpecular = 1.0;
    sh.leafVisibility = -1.0;
    sh.leafVisibilityR = -1.0;
    sh.leafAlbedo = vec3(0.0);
    return sh;
}

// Leaf light (Renderer::setLeafLight). Measured leaf BRDFs (Bousquet et al.
// 2005, beech: Cook-Torrance, sigma ~0.35, n ~1.5, white) put the specular
// on the adaxial face; the abaxial face of tree leaves is diffuse (Habel et
// al. 2007). Leaf blades turn their adaxial face toward the light (sky), and
// a voxel's lobe axis has no sign, so triangles and voxels alike take the
// face seen as adaxial with the share 0.5 + kLeafAdaxialUp x N.y of the
// normal toward the viewer: a leaf seen from above shows its adaxial face,
// from below its abaxial one.
const float kLeafAdaxialUp = 0.5;
const uint kLeafLightGiWeighted = 2u;

float leafAdaxialShare(vec3 N) {
    return clamp(0.5 + kLeafAdaxialUp * N.y, 0.0, 1.0);
}

// The leaf terms of a leaf surface (triangles or voxels): `visibility` the
// crown's sky visibility at the point, `visibilityR` along the reflection.
// Where the crown hides the sky the leaf sees its neighbours, lit by the
// same ambient and scattering `albedo` of it (one scattering).
void setLeafLight(inout Shading sh, vec3 albedo, float visibility, float visibilityR) {
    if (pc.scene.leafLight == 0u) {
        return;
    }
    float adaxial = leafAdaxialShare(sh.N);
    sh.leafSunSpecular = adaxial;
    sh.leafAmbientSpecular = adaxial;
    sh.leafVisibility = clamp(visibility, 0.0, 1.0);
    sh.leafVisibilityR = clamp(visibilityR, 0.0, 1.0);
    sh.leafAlbedo = albedo;
}

// The canopy term on a leaf's diffuse irradiance `irradiance`, the probes'
// share plus `analytic` x the share left to the fallback. GiWeighted puts
// the crown factor on the fallback's share alone (E = P + r F A): the
// probes' energy already went through the canopy and stays as it is.
vec3 leafCanopyIrradiance(Shading sh, vec3 irradiance, vec3 analytic, float visibility) {
    vec3 crown = mix(sh.leafAlbedo, vec3(1.0), visibility);
    if (pc.scene.leafLight == kLeafLightGiWeighted && pc.scene.giMode != 0u) {
        return irradiance + sh.gi.remaining * (crown - 1.0) * analytic;
    }
    return crown * irradiance;
}

// The same split on a leaf's ambient reflection: `radiance` along R, with
// `analytic` the fallback's share of it (the open sky along R, no probe
// occlusion) and `irradiance` the fallback's diffuse irradiance. Along R the
// crown shows the neighbouring leaves (albedo x irradiance / pi) where it
// hides the sky.
vec3 leafCanopyRadiance(Shading sh, vec3 radiance, vec3 analytic, vec3 irradiance, vec3 open) {
    if (pc.scene.leafLight == kLeafLightGiWeighted && pc.scene.giMode != 0u) {
        vec3 crown = mix(sh.leafAlbedo * irradiance / kPi, analytic, sh.leafVisibilityR);
        return radiance + sh.gi.remaining * (crown - analytic);
    }
    return mix(sh.leafAlbedo * open / kPi, radiance, sh.leafVisibilityR);
}

// `surfaceShadow`: the surface's own sun occlusion on top of the ray's
// `visibility` (micro shadow, parallax self-shadow); 1 where it has none.
void addSunLight(inout Shading sh, float visibility, float surfaceShadow) {
    vec3 H = normalize(sh.V + sh.L);
    float NoH = clamp(dot(sh.N, H), 0.0, 1.0);
    float LoH = clamp(dot(sh.L, H), 0.0, 1.0);

    vec3 specular = distributionGgx(NoH, sh.a) *
                    visibilitySmithGgxCorrelated(sh.NoV, sh.NoL, sh.a) *
                    fresnelSchlick(sh.f0, LoH) * sh.energyCompensation;
    vec3 sunLight = sh.sunAtSurface * (sh.NoL * visibility * surfaceShadow);
    sh.diffuseLight = sh.diffuseColor / kPi * sunLight;
    sh.specularLight = specular * sunLight * sh.leafSunSpecular;
}

// The shaded point's last-frame clip position, for the GI near field
// (near_field.glsl); the callers that have one set it before
// addAmbientLight, w 0 reads as none.
vec4 nearFieldPreviousClip = vec4(0.0);

// Ambient from the sky (clouds included). Diffuse: sky irradiance from
// above, light bounced off the ground from below. Specular: the sky in the
// reflected direction with the sky capture's clouds over it, blurred toward
// the irradiance as roughness grows (until reflections are ray traced).
void addAmbientLight(inout Shading sh, float occlusion) {
    vec3 skyIrradiance = pc.scene.skyIrradiance.irradiance;
    vec3 groundIrradiance =
        kGroundAlbedo * (sh.sunAtSurface * max(sh.L.y, 0.0) + skyIrradiance);
    vec3 diffuseIrradiance = mix(groundIrradiance, skyIrradiance, sh.N.y * 0.5 + 0.5);
    vec3 R = reflect(-sh.V, sh.N);
    vec3 roughIrradiance = skyIrradiance;
    float nearVisibility = 1.0;
    vec3 analytic = diffuseIrradiance;
    if (pc.scene.giMode != 0u) {
        sh.gi = giSample(sh.worldPosition, sh.N);
        diffuseIrradiance = giIrradiance(sh.gi, sh.N, diffuseIrradiance);
        if (pc.scene.giMode == 2u) {
            // The near field lets the probes through where it is open, along
            // its bent normal (as Lumen's short-range AO on its screen
            // probes), and adds the bounce it saw where it is not.
            NearField near = nearFieldAt(nearFieldPreviousClip, sh.N, sh.V);
            if (sh.leafVisibility >= 0.0) {
                // A leaf's canopy term already closes the crown around it (and
                // lights the closed share by its neighbours): take the tighter
                // of the two, not their product.
                sh.leafVisibility = min(sh.leafVisibility, near.visibility);
            } else {
                // The material's occlusion (a tuft's darker base, baked
                // crevices) sees the same near blades the trace does: the
                // tighter of the two, not their product, as for leaves. The
                // closed share is lit by the bounce, which is the occluders'
                // outgoing light with all its bounces: no multi-bounce fit
                // on top.
                vec3 open = min(vec3(near.visibility), multiBounceOcclusion(occlusion, sh.diffuseColor));
                nearVisibility = min(near.visibility, occlusion);
                occlusion = 1.0;
                vec3 probeNormal = normalize(mix(near.bent, sh.N, near.visibility));
                diffuseIrradiance = giIrradiance(sh.gi, probeNormal, analytic) * open +
                                    near.bounce * kPi;
            }
        }
        roughIrradiance = giIrradiance(sh.gi, R, skyIrradiance);
    }
    vec4 cloudsInR = skyCaptureAt(R);
    // Where the probes see less than the open sky and ground would along R
    // (under a canopy), the sharp sky reflection is occluded as much.
    float skyOcclusion = 1.0;
    if (pc.scene.giMode != 0u) {
        vec3 open = mix(groundIrradiance, skyIrradiance, R.y * 0.5 + 0.5);
        const vec3 kLuminance = vec3(0.2126, 0.7152, 0.0722);
        skyOcclusion = clamp(dot(roughIrradiance, kLuminance) / max(dot(open, kLuminance), 1e-6),
                             0.0, 1.0);
    }
    float rough = sh.a;
    if ((pc.scene.skyReflection & 1u) != 0u) {
        rough = mix(rough, 1.0, smoothstep(0.3, 0.4, sh.perceptualRoughness));
    }
    vec3 sharpSky = skyLuminance(sh.position, R) * cloudsInR.a + cloudsInR.rgb;
    vec3 skyRadiance = mix(sharpSky * skyOcclusion, roughIrradiance / kPi, rough);
    if (sh.leafVisibility >= 0.0) {
        // Lit by the ambient that reaches this point (the probes' or the sky's).
        vec3 open = diffuseIrradiance;
        diffuseIrradiance = leafCanopyIrradiance(sh, open, analytic, sh.leafVisibility);
        skyRadiance = leafCanopyRadiance(sh, skyRadiance, mix(sharpSky, skyIrradiance / kPi, rough),
                                         analytic, open);
    }
    vec3 specularReflectance = mix(sh.dfg.xxx, sh.dfg.yyy, sh.f0) * sh.energyCompensation;
    float specularOcclusion = specularAmbientOcclusion(sh.NoV, occlusion * nearVisibility, sh.a);
    if ((pc.scene.skyReflection & 2u) != 0u) {
        // Filament's horizon fading: a normal-mapped R below the mesh's own
        // surface sees the surface, not the sky.
        float horizon = clamp(1.0 + dot(R, sh.geometricNormal), 0.0, 1.0);
        specularOcclusion *= horizon * horizon;
    }
    sh.diffuseLight += sh.diffuseColor / kPi * diffuseIrradiance *
                       multiBounceOcclusion(occlusion, sh.diffuseColor);
    sh.specularLight += specularReflectance * skyRadiance *
                        multiBounceOcclusion(specularOcclusion, sh.f0) * sh.leafAmbientSpecular;
}

// Thin-surface diffuse transmission (KHR_materials_diffuse_transmission):
// light through the back face, `transmitted` = factor x transmission colour.
// The caller scales the front's diffuse colour by (1 - factor).
void addTransmittedSun(inout Shading sh, vec3 transmitted, float backNoL, float visibility) {
    sh.diffuseLight += transmitted / kPi * sh.sunAtSurface * (backNoL * visibility);
}

#ifdef CROWN_FILL
// Crown fill (Renderer::setCrownFill): sun light scattered between a
// crown's leaves, which the GI probes (2-32 m columns, 4 m far-field voxels:
// a crown's size) do not resolve. Leaves next to the crown's sunlit surface
// see it most: the light they and their neighbours scatter falls off with
// the crown's optical depth toward the sun as the beam does (exp(-depth); the
// path tracer's indirect sun at o4 sits on the crown tops, 0.0103 against
// 0.0014 on the shaded sides and 0.0008 in the gaps, decisions.md "Crown
// fill"). Leaves scatter albedo (reflected + transmitted) and recollide
// inside the crown with the chance it doesn't escape (spectral invariant,
// as the probes' leaf hits in gi_probes.comp). `beam` is the sun that
// reaches the leaf itself (its own visibility, no second lookup), so a
// crown in another's or a hill's shadow gets none. The fill alone is capped
// at the leaf's reflected share of the sun (what direct sun gives its
// sunward face); a sunlit leaf gets direct sun plus fill, up to ~2x its
// direct reflection in green near the surface. kCrownFillStrength was fitted
// to the tracer's whole missing ambient (sky + indirect), ~1.7x what the
// neighbours' single-scattered sun can deliver: the fill also stands in for
// missing sky light, shaped and gated as sun (decisions.md "Crown fill").

const float kCrownFillMaxRecollision = 0.95;
// Calibrated against the path tracer at o4 (decisions.md "Crown fill"),
// re-fitted with the GI canopy clumping on: the crown tops' ambient 0.38 ->
// 0.95 of the tracer's, shade 0.74 -> 0.87, gaps 0.93 -> 1.01.
const float kCrownFillStrength = 2.0;
void addCrownFill(inout Shading sh, vec3 reflected, vec3 transmitted, float sunDepth, float escape,
                  float beam) {
    if (pc.scene.crownFill == 0u || sh.L.y <= 0.0 || beam <= 0.0) {
        return;
    }
    vec3 albedo = reflected + transmitted;
    float recollision = min(1.0 - escape, kCrownFillMaxRecollision);
    vec3 scattered = kCrownFillStrength * exp(-sunDepth) * albedo * albedo / (1.0 - recollision * albedo);
    sh.diffuseLight += min(scattered, reflected) / kPi * sh.sunAtSurface * beam;
}
#endif

// After addAmbientLight: a thin surface's two sides read the same probes, so
// its sample serves the back direction too.
void addTransmittedAmbient(inout Shading sh, vec3 transmitted, float occlusion) {
    vec3 skyIrradiance = pc.scene.skyIrradiance.irradiance;
    vec3 groundIrradiance =
        kGroundAlbedo * (sh.sunAtSurface * max(sh.L.y, 0.0) + skyIrradiance);
    vec3 backIrradiance = mix(groundIrradiance, skyIrradiance, -sh.N.y * 0.5 + 0.5);
    vec3 analytic = backIrradiance;
    if (pc.scene.giMode != 0u) {
        backIrradiance = giIrradiance(sh.gi, -sh.N, backIrradiance);
    }
    if (sh.leafVisibility >= 0.0) {
        backIrradiance = leafCanopyIrradiance(sh, backIrradiance, analytic, sh.leafVisibility);
    }
    sh.diffuseLight += transmitted / kPi * backIrradiance *
                       multiBounceOcclusion(occlusion, sh.diffuseColor);
}

// Aerial perspective: haze between the camera and the point as displayed
// (`relativePosition` is the flat world's). `transmittance` is what the haze
// lets through of the light from the point, on average over the colors.
vec3 applyAerialPerspective(vec3 luminance, vec3 relativePosition, float coverage,
                            out float transmittance) {
    float distanceKm = length(displayedPosition(pc.scene, relativePosition).xyz) * 0.001 *
                       pc.scene.atmosphere.aerialDistanceScale;
    float slice = distanceKm / kAerialPerspectiveKmPerSlice;
    float weight = 1.0;
    if (slice < 0.5) {
        // Fade in over the first half slice instead of jumping.
        weight = clamp(slice * 2.0, 0.0, 1.0);
        slice = 0.5;
    }
    float w = sqrt(slice / kAerialPerspectiveSlices);
    vec3 haze, through;
    aerialPerspective(SHADING_PIXEL * pc.scene.inverseResolution, w, haze, through);
    through = mix(vec3(1.0), through, weight);
    transmittance = dot(through, vec3(1.0 / 3.0));
    return luminance * through + haze * (weight * coverage);
}

#endif
