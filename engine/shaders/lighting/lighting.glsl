// What light on a surface needs wherever it is followed: which leaves a ray meets, the BRDF, and the
// haze before what is seen. Include after common.glsl, atmosphere.glsl, material.glsl and
// terrain.glsl, with GL_EXT_ray_query enabled.
#ifndef LIGHTING_GLSL
#define LIGHTING_GLSL

#include "weather.glsl"
#include "clouds.glsl"

// The pixel the froxel lookups (aerial perspective) take: the fragment's,
// or a compute shader's own (reference.comp defines it first).
#ifndef SHADING_PIXEL
#define SHADING_PIXEL gl_FragCoord.xy
#endif

const float kMinPerceptualRoughness = 0.045;

// ---------------------------------------------------------------- Rays

// Only opaque and alpha-masked instances cast shadows (see buildTlas). Must match gpu_types.h.
const uint kShadowCasterMask = 0x01u;
// Everything with its plants whole, none in the pieces that move in the wind: rays
// sort through those pieces' many boxes for most of their time.
const uint kWholeMask = 0x08u;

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

// ---------------------------------------------------------------- Haze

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
