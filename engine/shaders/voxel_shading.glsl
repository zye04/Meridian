// A voxel of a voxel cluster: the quad voxel_instance.mesh draws for it and
// its shading (voxel_instance.frag), shared with the visibility resolve,
// which rebuilds the voxel from its index in the phase's voxel list.
// Include after voxel_lod.glsl (and lighting.glsl for the shading).
#ifndef VOXEL_SHADING_GLSL
#define VOXEL_SHADING_GLSL

#include "scene_outputs.glsl"

struct VoxelQuad {
    uvec2 clusterEntry;
    LoadedInstance instance;
    ClusterInfo cluster;
    VoxelBrick brick;
    // The voxel's index in its brick, and its centre relative to the camera
    // (flat world).
    uint i;
    vec3 local;
    vec3 relative;
    uvec4 packed;
    // (instance, terrain sun, axis word, cluster); voxel_instance.mesh adds
    // the crown fill above the terrain sun bit.
    uvec4 info;
};

// Entry `index` of the voxel list `list` (phase * 2).
VoxelQuad loadVoxelQuad(SceneBuffer scene, uint list, uint index) {
    VoxelQuad q;
    uvec2 entry = scene.voxelInstances.entries[voxelQuadListStart(list) + index];
    q.i = entry.y & 63u;
    q.clusterEntry = scene.voxelInstances.entries[entry.x & 0x7FFFFFFFu];
    q.instance = loadInstance(scene, q.clusterEntry.x);
    q.cluster = scene.clusters.clusters[q.clusterEntry.y];
    VoxelPoolBuffer pools = scene.voxelPools;
    float v = q.cluster.voxelEdge;
    q.brick = pools.bricks.bricks[entry.y >> 6];
    uint voxel = voxelSlot(q.brick, q.i);
    q.local = (vec3(voxelCoords(q.brick, q.i)) + 0.5) * v;
    q.relative = (q.instance.transform * vec4(q.local, 1.0)).xyz - scene.cameraPosition;
    q.packed = pools.voxels.voxels[voxel];
    q.info = uvec4(q.clusterEntry.x, entry.x >> 31, pools.axis.words[voxel], q.clusterEntry.y);
    return q;
}

// The voxel's (instance, terrain sun | crown, axis word, cluster): with crown
// fill on a leaf voxel, y above the terrain sun bit holds
// packHalf2x16(the crown's optical depth toward the sun, its sky visibility
// by the voxel's lobe axis), depth -1 without fill. Once per voxel:
// voxel_instance.mesh forward, the visibility resolve per pixel from the id.
// Needs crown.glsl.
uvec4 voxelShadingInfo(SceneBuffer scene, VoxelQuad q, bool cascade) {
    vec2 crown = vec2(-1.0, 1.0);
    // Fill weight 0 (near the camera, or ray-traced shadows): no fill, no work.
    if (scene.crownFill != 0u && !cascade && crownFillWeight(scene, q.relative) > 0.0) {
        MeshInfo mesh = scene.meshes.meshes[q.cluster.mesh];
        if (q.clusterEntry.x == kPatchInstance) {
            // A forest patch has no crown shape of its own: the optical
            // depths out of the patch along the axes (its axis word) stand in,
            // toward the sun and up the three directions crownVisibility
            // takes, outward by the lobe axis.
            vec3 axis = voxelLobeAxis(q.packed);
            vec2 outward = dot(axis.xz, axis.xz) > 1e-6 ? normalize(axis.xz) : vec2(0.0);
            float up = voxelBoxDepth(q.info.z, vec3(0.0, 1.0, 0.0));
            float steep = voxelBoxDepth(q.info.z, normalize(vec3(outward.x, 1.0, outward.y)));
            float low = voxelBoxDepth(q.info.z, normalize(vec3(outward.x, 0.3, outward.y)));
            crown = vec2(voxelBoxDepth(q.info.z, scene.sunDirection),
                         (exp(-up) + exp(-steep) + exp(-low)) / 3.0);
        } else if (mesh.halfExtentY >= kCrownMinHalfHeight && isLeafMesh(scene, mesh)) {
            vec3 meshSun = normalize(transpose(mat3(q.instance.transform)) * scene.sunDirection);
            crown = vec2(crownSunDepth(mesh, q.local, meshSun),
                         crownVisibility(mesh, q.local, voxelLobeAxis(q.packed)));
        }
    }
    uvec4 info = q.info;
    info.y = (packHalf2x16(crown) & ~1u) | info.y;
    return info;
}

// The shading needs lighting.glsl; the mesh shader includes only the quad.
#ifdef LIGHTING_GLSL
// |N1 - N2|^2 between neighbouring voxels' lobe axes, for specular AA: a
// crown's leaves face every way, so neighbours' axes are about 60 degrees
// apart (|N1 - N2|^2 = 2 - 2 cos). The value stands for the squared normal
// change over both screen axes together (the sum the function expects).
const float kVoxelNeighbourNormalChange = 1.0;
// The forest patch voxel edge (forest_patch.h kPatchVoxelEdge): where it
// projects to kVoxelPixels x the LOD threshold the patches take over.
const float kFarMatteVoxelEdge = 4.0;

SceneOutputs shadeVoxelPixel(vec3 relative, uvec4 voxel, uvec4 info) {
    SceneBuffer scene = pc.scene;
    LoadedInstance instance = loadInstance(scene, info.x);
    ClusterInfo cluster = scene.clusters.clusters[info.w];

    mat3 linear = mat3(instance.transform);
    float scale = instance.scale;
    mat3 toLocal = transpose(linear) / (scale * scale);
    vec3 world = scene.cameraPosition + relative;
    uint axisWord = info.z;

    vec3 tint = instance.placed
        ? unpackPrototypeTint(scene.prototypes.prototypes[instance.meshOrPrototype].tint)
        : vec3(1.0);
    vec3 albedo = voxelSqrtRgb(voxel.y) * tint;
    vec3 transmitted = voxelSqrtRgb(voxel.z) * tint;
    // The aligned share of the lobe: (3 alignment - 1) / 2 of the leaves
    // face along its axis, the rest every way.
    float aligned = clamp((3.0 * voxelAlignment(voxel) - 1.0) * 0.5, 0.0, 1.0);
    // Sky visibility out of the model (up, and the four sides), as the
    // clusters' crownOcclusion (surface.glsl). With GI it applies only to the
    // share outside the probes' clipmap: inside, the probes trace the canopy.
    float up = exp(-voxelBoxDepth(axisWord, normalize(toLocal * vec3(0.0, 1.0, 0.0))));
    vec3 east = normalize(toLocal * vec3(1.0, 0.0, 0.0));
    vec3 south = normalize(toLocal * vec3(0.0, 0.0, 1.0));
    float sides = 0.25 * (exp(-voxelBoxDepth(axisWord, east)) + exp(-voxelBoxDepth(axisWord, -east)) +
                          exp(-voxelBoxDepth(axisWord, south)) + exp(-voxelBoxDepth(axisWord, -south)));
    float occlusion = mix(1.0, 0.5 * (up + sides), scene.microShadowStrength);

    Surface s;
    s.baseColor = albedo;
    s.alpha = 1.0;
    s.metallic = 0.0;
    // The leaves' normals spread around the lobe axis: their highlights
    // spread as much (Toksvig), or the flat axis glints where no leaf would.
    float roughness = voxelRoughness(voxel);
    if (isLeafMesh(scene, scene.meshes.meshes[cluster.mesh])) {
        roughness = max(roughness, scene.foliageRoughnessFloor);
    }
    float alpha = roughness * roughness;
    float spread = 2.0 * (1.0 - voxelAlignment(voxel));
    s.perceptualRoughness = sqrt(sqrt(min(alpha * alpha + spread, 1.0)));
    // Specular AA: a pixel's normals change by the change between
    // neighbouring voxels' lobe axes over the voxel's size on screen.
    if (scene.foliageSpecularAa != 0u) {
        float voxelPixels = cluster.voxelEdge * scale * abs(scene.projectionScale.y) * 0.5 /
                            (scene.inverseResolution.y * length(relative));
        s.perceptualRoughness =
            specularAaRoughness(s.perceptualRoughness,
                                kVoxelNeighbourNormalChange / max(voxelPixels * voxelPixels, 1.0));
    }
    s.occlusion = scene.giMode == 0u ? occlusion : 1.0;
    s.microOcclusion = 1.0;
    s.sunShadow = 1.0;
    s.emissive = vec3(0.0);
    // Two-sided, like the leaves the voxel averages.
    s.normal = normalize(linear * voxelLobeAxis(voxel));
    if (dot(s.normal, relative) > 0.0) {
        s.normal = -s.normal;
    }

    // Far matte: from a quarter of the patch switch distance out to it, a
    // leaf voxel turns as matte as the Megaplants far representation
    // (roughness 0.85, a fifth of the specular), so far crowns lose the
    // blue-grey sheen the patch voxels (several trees' lobes in one) never
    // had, and the two agree at the switch.
    float matte = 0.0;
    if (scene.farMatte != 0u && isLeafMesh(scene, scene.meshes.meshes[cluster.mesh])) {
        float switchDistance = kFarMatteVoxelEdge * abs(scene.projectionScale.y) * 0.5 /
                               (scene.inverseResolution.y * kVoxelPixels * scene.lodErrorPixels);
        matte = smoothstep(0.25 * switchDistance, switchDistance, length(relative));
        s.perceptualRoughness = mix(s.perceptualRoughness, max(s.perceptualRoughness, 0.85), matte);
    }
    Shading sh = beginShading(s, relative);
    if (matte > 0.0) {
        sh.f0 *= mix(1.0, 0.2, matte);
        sh.energyCompensation = 1.0 + sh.f0 * (1.0 / max(sh.dfg.y, 1e-4) - 1.0);
    }
    if (scene.leafLight != 0u && isLeafMesh(scene, scene.meshes.meshes[cluster.mesh])) {
        float leafCrownR = mix(1.0, exp(-voxelBoxDepth(axisWord, normalize(toLocal * reflect(-sh.V, sh.N)))),
                               scene.microShadowStrength);
        float leafCrown = occlusion;
        // The triangle leaves this voxel replaces take their canopy term from
        // the crown ellipsoid (cluster_shading.glsl), which leaves the outer
        // leaves about half again the ambient of the cooked depths: near the
        // switch the voxel takes theirs, fading to its own where the crown
        // fill's footprint weight does (~68 m to ~270 m).
        float far = scene.voxelLeafAmbient != 0u ? crownFootprintWeight(scene, relative) : 1.0;
        if (far < 1.0) {
            MeshInfo mesh = scene.meshes.meshes[cluster.mesh];
            vec3 local = toLocal * (world - instance.transform[3].xyz);
            // The lobe axis as cooked, not s.normal (flipped toward the camera),
            // as the triangles pass their vertex normal.
            float crown = mix(1.0, crownVisibility(mesh, local, voxelLobeAxis(voxel)),
                              scene.microShadowStrength);
            leafCrown = mix(crown, leafCrown, far);
            leafCrownR = mix(crown, leafCrownR, far);
        }
        setLeafLight(sh, albedo + transmitted, leafCrown, leafCrownR);
    }
    // The leaf light's canopy ambient holds the crown itself, GI on or off.
    if (sh.leafVisibility >= 0.0) {
        s.occlusion = 1.0;
    }
    vec3 sunRadiance = vec3(0.0);
    float fillBeam = 0.0;
    float backNoL = clamp(-dot(s.normal, sh.L), 0.0, 1.0);
    vec3 rayDirection = sampleSunDirection(scene, gl_FragCoord.xy);
    if (rayDirection.y > -sin(scene.sunAngularRadius)) {
        // The cascades hold the voxels as casters up to cascade 3 and the far
        // cells (the model's bricks) in cascade 4, ray-traced shadows the
        // model's triangles: either way the model shades itself.
        vec3 origin = world + rayDirection * (cluster.voxelEdge * scale);
        // The cascades take the voxel at its centre with no offset: one along
        // the sun moves the receiver nearer the light by a voxel edge and the
        // normal offset (~4 m in cascade 3), past its own crown's leaves in
        // front of it, and lit the leaves inside a sunlit crown (decisions.md
        // "Voxel sun lookup"); the depth bias holds the acne. The coarsest
        // cascade casts the trees as far-cell bricks, which shade a centre
        // lookup themselves: across the last cluster cascade's outer blend band the lookup
        // returns to the offset start, which the ray-traced and far-shadow
        // paths keep too.
        float offset = 1.0;
        if (scene.voxelShadowOffset == 0u && scene.shadowMode == 0u && !farShadowReceiver(origin)) {
            offset = smoothstep(kFarCellCascadeRadius * (1.0 - scene.cascadeBlend), kFarCellCascadeRadius,
                                length(relative));
        }
        // A select at the ends keeps `on` and the far range bit-exact under any
        // lowering of mix.
        vec3 lookup = offset >= 1.0 ? origin : (offset <= 0.0 ? world : mix(world, origin, offset));
        float visibility = traceSunVisibility(origin, origin, rayDirection, 0.0, false,
                                              lookup - scene.cameraPosition, rayDirection * offset);
        visibility *= float(info.y & 1u);
        // Shade light: the fill already falls off with the crown's depth
        // toward the sun (addCrownFill), so its beam leaves out the
        // self-shadow, which dimmed the shaded side's fill twice.
        fillBeam = visibility;
        if (scene.voxelSelfShadow > 0.0 && isLeafMesh(scene, scene.meshes.meshes[cluster.mesh])) {
            float self = exp(-scene.voxelSelfShadow * voxelBoxDepth(axisWord, normalize(toLocal * rayDirection)));
            visibility *= mix(1.0, self, crownFillWeight(scene, relative));
        }
        if (scene.shadeLight == 0u) {
            fillBeam = visibility;
        }
        if (sh.NoL > 0.0) {
            addSunLight(sh, visibility * aligned, 1.0);
        }
        // Light travels -L, scattered toward the camera travels -V.
        vec2 phase = leafPhaseWeights(-dot(sh.L, sh.V));
        vec3 scatteredSun = sh.sunAtSurface * (visibility * (1.0 - aligned));
        sh.diffuseLight += scatteredSun * albedo * phase.x;
        // Contact shadows remove only the reflected sun, as on triangle leaves
        // (mesh.frag), so the tiers agree at the voxel switch.
        sunRadiance = sh.diffuseLight + sh.specularLight;
        addTransmittedSun(sh, transmitted, backNoL, visibility * aligned);
        sh.diffuseLight += scatteredSun * transmitted * phase.y;
    }
#ifdef DEBUG_ID
    vec3 debugSunDiffuse = sh.diffuseLight;
    vec3 debugSunSpecular = sh.specularLight;
#endif
    vec3 specularBeforeAmbient = sh.specularLight;
    vec3 diffuseBeforeAmbient = sh.diffuseLight;
    // Motion of the flat point, each frame displayed with its own camera and
    // drop (static, so a still camera gives zero).
    vec4 current = scene.currentViewProjection * displayedPosition(scene, relative);
    vec4 previous = scene.previousViewProjection *
                    displayedPosition(scene, relative + (scene.cameraPosition -
                                                         scene.previousCameraPosition));
    nearFieldPreviousClip = previous;
    addAmbientLight(sh, s.occlusion);
    // With GI the probes stand for the crown in the diffuse term, but the sky
    // reflected along R still passes through the model: occlude it by the
    // model's optical depth along R.
    if (scene.giMode != 0u && sh.leafVisibility < 0.0) {
        vec3 R = reflect(-sh.V, sh.N);
        float crownR = exp(-voxelBoxDepth(axisWord, normalize(toLocal * R)));
        sh.specularLight = specularBeforeAmbient + (sh.specularLight - specularBeforeAmbient) *
                                                       mix(1.0, crownR, scene.microShadowStrength);
    }
    addTransmittedAmbient(sh, transmitted, s.occlusion);
    if (scene.giMode != 0u && sh.leafVisibility < 0.0) {
        sh.diffuseLight = diffuseBeforeAmbient +
                          (sh.diffuseLight - diffuseBeforeAmbient) *
                              mix(vec3(1.0), multiBounceOcclusion(occlusion, sh.diffuseColor), sh.gi.remaining);
    }
#ifdef CROWN_FILL
    // Crown fill: depth toward the sun (-1 without fill) and sky visibility,
    // packed in info.y above the terrain sun bit (voxel_instance.mesh).
    vec2 crown = unpackHalf2x16(info.y & ~1u);
    if (crown.x >= 0.0) {
        addCrownFill(sh, albedo, transmitted, crown.x, crown.y, fillBeam * crownFillWeight(scene, relative));
    }
#endif
    float hazeTransmittance;
    vec3 luminance = applyAerialPerspective(sh.diffuseLight + sh.specularLight, relative, 1.0,
                                            hazeTransmittance);
    vec3 exposure = scene.sunIlluminance * scene.exposure.exposure;
    SceneOutputs o;
    o.color = vec4(min(luminance * exposure, vec3(kMaxExposedLuminance)), 1.0);
    o.diffuseAlbedo = vec4(sh.diffuseColor, 1.0);
    o.specularAlbedo = vec4(mix(sh.dfg.xxx, sh.dfg.yyy, sh.f0), 1.0);
    o.normalRoughness = vec4(sh.N, sh.perceptualRoughness);
    o.sunLight =
        vec4(min(sunRadiance * hazeTransmittance * exposure, vec3(kMaxExposedLuminance)), 1.0);
    o.transparency = 0.0;
#ifdef DEBUG_ID
    vec3 debugScale = exposure * hazeTransmittance;
    o.debugSunDiffuse = debugSunDiffuse * debugScale;
    o.debugSunSpecular = debugSunSpecular * debugScale;
    o.debugAmbientDiffuse = (sh.diffuseLight - debugSunDiffuse) * debugScale;
    o.debugAmbientSpecular = (sh.specularLight - debugSunSpecular) * debugScale;
#endif

    o.motion = previous.xy / previous.w * 0.5 - current.xy / current.w * 0.5;
    return o;
}

#endif

#endif
