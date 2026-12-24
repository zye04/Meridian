// What a pixel of the real-time path tracer gets: for the pixel shader (path_trace.frag) and the
// ray program (path_trace.rgen) alike.
struct Picture {
    vec3 color;
    vec2 motion;
    vec4 diffuseAlbedo;
    vec4 specularAlbedo;
    vec4 normalRoughness;
    float depth;
    uvec4 debugId;
};

// sky.frag without its clouds: the cloud pass draws those over it.
vec3 skyBehind(vec3 direction) {
    vec3 camera = atmospherePosition(pc.scene.cameraPosition);
    float height = length(camera);
    if (height >= pc.scene.atmosphere.topRadius) {
        return vec3(0.0);
    }
    vec3 luminance = skyLuminance(camera, direction) + sunAndMoon(camera, direction);
    return luminance * pc.scene.sunIlluminance * pc.scene.exposure.exposure;
}

// How far the surface has moved since last frame (world space): by the wind, or because it rolls.
vec3 ownMotion(PathStart start) {
    if (!start.terrain && start.instance == kPatchInstance && (start.part & 0xFFFFu) == kLoosePart) {
        LooseThings loose = pc.scene.radiance.loose;
        uint which = start.part >> 16;
        vec4 now[3] = loose.v[which].now, before[3] = loose.v[which].before;
        vec3 from = start.relative - vec3(now[0].w, now[1].w, now[2].w);
        vec3 own = (now[0].xyz * from.x + now[1].xyz * from.y + now[2].xyz * from.z) / dot(now[0].xyz, now[0].xyz); // turned and scaled alike all round
        return start.relative - vec3(dot(before[0], vec4(own, 1.0)), dot(before[1], vec4(own, 1.0)), dot(before[2], vec4(own, 1.0)));
    }
    if (!start.terrain && start.instance == kPatchInstance) {
        LandLook land = pc.scene.radiance.land;
        if (start.part == 0u || start.objectPosition.y <= 0.0) {
            return vec3(0.0);
        }
        float gives = land.stands.tints[2u * ((start.part & 0xFFFFu) - 1u) + 1u].w, sway = gives * land.sway;
        if (gives <= 0.0) {
            return vec3(0.0);
        }
        // As land_stands.comp leans it, now and a frame ago.
        vec2 foot = start.objectPosition.xz;
        float size = length(start.stalk), far = length(start.relative), height = unpackHalf2x16(start.part).y;
        uint turn = pc.scene.frameIndex & 1u;
        vec2 change = standLean(Gusts(land.gusts), turn, pc.scene.wind.time, foot, height, sway, far) + standPress(Gusts(land.gusts), turn, foot, gives) -
                      standLean(Gusts(land.gusts), turn ^ 1u, pc.scene.previousWind.time, foot, height, sway, far) - standPress(Gusts(land.gusts), turn ^ 1u, foot, gives);
        vec3 axis = start.stalk / size, by = vec3(change.x, 0.0, change.y);
        return (by - axis * dot(axis, by)) * size * start.objectPosition.y;
    }
    if (start.terrain || start.instance < kPlacedBase || uvec2(pc.scene.moving) == uvec2(0u)) {
        return vec3(0.0);
    }
    uint index = start.instance - kPlacedBase;
    PlacedInstance placed = pc.scene.placedInstances.placed[index];
    uint plantId = pc.scene.prototypes.prototypes[placed.prototype].plant;
    if (plantId == 0u) {
        return vec3(0.0);
    }
    MovingBuffer moving = pc.scene.moving;
    MovingPlant plant = moving.plants.plants[plantId - 1u];
    uint part = start.part == 0u ? plant.stem : start.part;
    PlantWind now = plantWind(moving, pc.scene.wind, placed, index, pc.scene.cameraPosition);
    PlantWind then = plantWind(moving, pc.scene.previousWind, placed, index,
                               pc.scene.previousCameraPosition);
    vec3 moved = applyRigid(partPose(moving, now, plant, part), start.objectPosition) -
                 applyRigid(partPose(moving, then, plant, part), start.objectPosition);
    return rotateByQuaternion(placedRotation(placed), moved * placedScale(placed));
}

// `direction`: through the pixel's jittered place.
Picture pictureAt(uvec2 pixel, vec3 direction) {
    // Packed by Renderer::Impl::drawPathTraced.
    uint maxBounces = pc.drawList & 0xFFu;
    uint samples = pc.drawList >> 8u;
    float cap = pc.value;

    Picture picture;
    vec3 origin = pc.scene.cameraPosition;
    float pixelAngle = 2.0 * pc.scene.inverseResolution.y / abs(pc.scene.projectionScale.y);
#ifdef PATH_FIRST
    groundFinest = 0.25 * pixelAngle; // half a pixel shows, as noise along the ridges
#endif

    PathStart start;
    vec3 color = vec3(0.0);
#ifdef MANY_SAMPLES
    for (uint i = 0u; i < samples; ++i) {
        pathSample = i;
        pathCone = PathCone(0.0, pixelAngle);
        vec3 value = tracePath(origin, direction, pixel, maxBounces, false, cap, start);
        color += any(isnan(value)) || any(isinf(value)) ? vec3(0.0) : value;
        if (!start.hit) {
            break;
        }
    }
    color /= float(samples);
#else
    // Not a loop that runs once: a GPU keeps all it knows alive around one, and took a third longer,
    // or, with its rays gathered by what they have met, twice as long.
    pathCone = PathCone(0.0, pixelAngle);
    vec3 value = tracePath(origin, direction, pixel, maxBounces, false, cap, start);
    color = any(isnan(value)) || any(isinf(value)) ? vec3(0.0) : value;
#endif

    picture.debugId = uvec4(0u);
    if (!start.hit) {
        color = skyBehind(direction);
        vec4 current = pc.scene.currentViewProjection * vec4(direction, 0.0);
        vec4 previous = pc.scene.previousViewProjection * vec4(direction, 0.0);
        picture.motion = (previous.xy / previous.w - current.xy / current.w) * 0.5;
        picture.normalRoughness = vec4(0.0);
        picture.depth = 0.0;
    } else {
        // Terrain is hit on the round planet, objects on the flat map (they
        // stand close enough).
        vec4 current = pc.scene.currentViewProjection *
                       (start.terrain ? displayedPosition(pc.scene, start.relative)
                                      : vec4(start.relative, 1.0));
        vec3 before = start.relative + (pc.scene.cameraPosition - pc.scene.previousCameraPosition) -
                      ownMotion(start);
        vec4 previous = pc.scene.previousViewProjection *
                        (start.terrain ? displayedPosition(pc.scene, before) : vec4(before, 1.0));
        picture.motion = (previous.xy / previous.w - current.xy / current.w) * 0.5;
        picture.normalRoughness = vec4(start.normal, start.perceptualRoughness);
        picture.depth = current.z / current.w;
        // No cluster: the rays hit whole meshes.
        picture.debugId = uvec4((start.terrain ? kDebugTerrain : kDebugTriangles) << 24u |
                               (start.instance & 0xFFFFFFu),
                           ~0u, floatBitsToUint(length(start.relative)), start.material);
    }
    picture.color = min(color, vec3(kMaxExposedLuminance));
    picture.diffuseAlbedo = vec4(start.diffuseAlbedo, 1.0);
    picture.specularAlbedo = vec4(start.specularAlbedo, 1.0);
    return picture;
}
