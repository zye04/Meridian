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

// ReferenceMode in renderer.h.
const uint kReferenceRadiance = 0u;
const uint kReferenceAlbedo = 1u;
const uint kReferenceWhite = 2u;
const uint kReferenceLeaf = 3u;
const uint kReferenceSun = 4u;
const float kRayLength = 1.0e6;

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
const float kDiffuseSpread = 0.25;
#endif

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
    if (hit.terrain) {
        vec3 normal = terrainNormal();
        return pc.scene.terrain.enabled != 0u ? terrainSurface(normal) : proceduralTerrain(normal);
    }
    Material material = pc.scene.materials.materials[hit.materialIndex];
    Surface s = materialSurface(material, hit.normal);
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
            transmissionColor *=
                textureLod(textures[nonuniformEXT(m.diffuseTransmissionColorTexture)], hit.uv, 0.0).rgb;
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
    float roughness = clamp(s.perceptualRoughness, kMinPerceptualRoughness, 1.0);
    l.a = roughness * roughness;
    return l;
}

vec3 specularBrdf(Lobes l, vec3 N, vec3 V, vec3 L, vec3 energyCompensation) {
    vec3 H = normalize(V + L);
    float NoV = max(dot(N, V), 1e-4);
    float NoL = clamp(dot(N, L), 0.0, 1.0);
    return distributionGgx(clamp(dot(N, H), 0.0, 1.0), l.a) *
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

// TLAS (alpha-tested) and heightfield between `origin` and the sun.
float sunRayVisibility(vec3 origin, vec3 direction) {
    rayQueryEXT query;
    rayQueryInitializeEXT(query, accelerationStructureEXT(pc.scene.tlas),
                          gl_RayFlagsTerminateOnFirstHitEXT,
                          kShadowCasterMask | kFarFieldCasterMask, origin, 0.0, direction,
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
};

// Exposed radiance (relative, in the furnace modes) along a ray from the
// camera, haze included. A path that leaves at once returns 0 and a start
// without a hit if `skyBehind` is false: the caller draws the sky. Light
// that arrives after the first surface is capped at `cap` exposed luminance
// per path (0: no cap): single very bright paths are noise no filter removes.
vec3 tracePath(vec3 origin, vec3 direction, uvec2 pixel, uint maxBounces, bool skyBehind, float cap,
               out PathStart start) {
    start = PathStart(false, false, vec3(0.0), vec3(0.0), 1.0, vec3(0.5), vec3(0.0), 0u, ~0u, 0u,
                      vec3(0.0));
    bool sunOn = PATH_MODE == kReferenceRadiance || PATH_MODE == kReferenceSun;
    vec3 radiance = vec3(0.0);
    vec3 firstRadiance = vec3(0.0); // of it, the light the first surface sent
    vec3 throughput = vec3(1.0);
    for (uint bounce = 0u; bounce < maxBounces; ++bounce) {
        RayHit hit = traceClosest(origin, direction, kRayLength);
        if (!hit.hit) {
            if (bounce == 0u && !skyBehind) {
                return vec3(0.0);
            }
            radiance += throughput * skyAlong(origin, direction);
            break;
        }
        Surface s = hitSurface(hit, direction);
        Lobes l = hitLobes(hit, s);
        vec3 N = s.normal;
        vec3 V = -direction;
        // The shading normal faces the viewer (a normal map can tilt it past).
        if (dot(N, V) < 0.0) {
            N = normalize(N - 1.01 * dot(N, V) * V);
        }
        float NoV = max(dot(N, V), 1e-4);
        vec2 dfg = textureLod(dfgLut, vec2(NoV, sqrt(l.a)), 0.0).xy;
        vec3 energyCompensation = 1.0 + l.f0 * (1.0 / max(dfg.y, 1e-4) - 1.0);
        uint r = 1u + bounce * 4u;
        if (bounce == 0u) {
            start.hit = true;
            start.terrain = hit.terrain;
            start.relative = hit.position - pc.scene.cameraPosition;
            start.normal = N;
            start.perceptualRoughness = sqrt(l.a);
            // What leaves a leaf's back counts: its light is diffuse too.
            start.diffuseAlbedo = l.diffuse + l.transmitted;
            start.specularAlbedo = mix(dfg.xxx, dfg.yyy, l.f0);
            start.instance = hit.instance;
            start.part = hit.part;
            start.objectPosition = hit.objectPosition;
            start.material = hit.terrain ? ~0u : hit.materialIndex;
        }

        if (sunOn && pc.scene.sunDirection.y > -0.05) {
            vec2 u = random2(pixel, r);
            vec3 L = sunDiskDirection(pc.scene, u.x, u.y);
            float NoL = dot(N, L);
            vec3 sun = sunAt(hit.position);
            // The lit side is the geometric normal's (mesh.frag's rule): a
            // thin surface's Lambert lobes take |N.L| where the shading
            // normal disagrees, GGX only where both face the sun.
            float NgoL = dot(hit.geometricNormal, L);
            bool thin = any(greaterThan(l.transmitted, vec3(0.0)));
            vec3 f = vec3(0.0);
            if (NgoL > 0.0 && NoL > 0.0) {
                f = l.diffuse / kPi + (l.specular ? specularBrdf(l, N, V, L, energyCompensation)
                                                  : vec3(0.0));
            } else if (NgoL > 0.0 && thin) {
                f = l.diffuse / kPi;
            } else if (NgoL < 0.0) {
                f = l.transmitted / kPi;
            }
            if (any(greaterThan(f, vec3(0.0))) && any(greaterThan(sun, vec3(0.0)))) {
                float visibility = sunRayVisibility(offsetAlong(hit, L), L);
                vec3 contribution = throughput * f * abs(NoL) * sun * visibility;
                if (PATH_MODE == kReferenceSun) {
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
        }
        if (PATH_MODE == kReferenceSun) {
            break;
        }

        // Continue: one lobe, picked by its albedo.
        const vec3 kLuminance = vec3(0.2126, 0.7152, 0.0722);
        float wd = dot(l.diffuse, kLuminance);
        float wt = dot(l.transmitted, kLuminance);
        float ws = l.specular ? dot(mix(dfg.xxx, dfg.yyy, l.f0) * energyCompensation, kLuminance) : 0.0;
        float total = wd + wt + ws;
        if (total <= 0.0) {
            break;
        }
        vec2 pick = random2(pixel, r + 1u);
        vec2 u = random2(pixel, r + 2u);
        float x = pick.x * total;
        if (x < wd) {
            direction = cosineDirection(N, u);
            throughput *= l.diffuse * (total / wd);
        } else if (x < wd + wt) {
            direction = cosineDirection(-N, u);
            throughput *= l.transmitted * (total / wt);
        } else {
            vec3 H = sampleGgxVisibleNormal(N, V, l.a, u);
            vec3 L = reflect(-V, H);
            float NoL = dot(N, L);
            if (NoL <= 0.0) {
                break;
            }
            vec3 H2 = normalize(V + L);
            vec3 F = fresnelSchlick(l.f0, clamp(dot(L, H2), 0.0, 1.0));
            float G2 = 4.0 * visibilitySmithGgxCorrelated(NoV, NoL, l.a) * NoL * NoV;
            throughput *= F * energyCompensation * (G2 / smithG1(NoV, l.a)) * (total / ws);
            direction = L;
        }
        origin = offsetAlong(hit, direction);
#ifdef SURFACE_FRAGMENT
        pathCone.width += pathCone.spread * hit.t;
        pathCone.spread = max(pathCone.spread, kDiffuseSpread * min(4.0 * l.a, 1.0));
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
        }
        return radiance * pc.scene.sunIlluminance * pc.scene.exposure.exposure;
    }
    return radiance;
}

#endif
