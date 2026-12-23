// The closest surface along a ray: the placed and hand-placed objects in
// the TLAS (alpha-tested like the shadow rays) or the heightfield, with the
// attributes surface.glsl needs. For the path tracers.
#ifndef RAY_HIT_GLSL
#define RAY_HIT_GLSL
#ifndef LEAF_RAY_FLAGS
#define LEAF_RAY_FLAGS gl_RayFlagsNoneEXT
#endif
#include "stand_place.glsl"

struct RayHit {
    bool hit;
    bool terrain;
    float t;
    vec3 position;
    // Both face the ray, as mesh.frag flips them for back faces.
    vec3 geometricNormal;
    vec3 normal;
    vec2 uv;
    vec4 tangent;
    uint materialIndex;
    vec3 tint;
    float height;
    float uvPerMetre; // the triangle's average
    uint instance;    // 24-bit id
    uint part;        // of a moving plant, or 0
    vec3 objectPosition;
    vec3 stalk;  // what stands on the land: its axis, one metre of its own long; its foot is in objectPosition (x, height over it, z)
    vec4 soil;   // what lies on it, and how much of it that hides
    bool ground; // a tile of the land's soil
    float solid; // 1: a closed surface; less: soil and growth, whose hollows swallow its shine
};

// How solid the made land is where `rock` of it is bare.
float landSolid(float rock) { return mix(0.12, 0.6, clamp(rock, 0.0, 1.0)); }

// `mask`: kSeenMask for what the camera sees, kWholeMask for bounced light.
const uint kSeenMask = kShadowCasterMask | kFarFieldCasterMask;

// The finest ground that matters to the ray, as a share of the way there; 0: all.
float groundFinest = 0.0;

// Colour, shade (w) and direction between the four texels around `at` in a picture of `size`,
// wrapping if asked; `first`: where the picture begins.
void rockTexel(uvec2 list, uint first, uvec2 size, vec2 at, bool wraps, out vec4 colour, out vec3 normal) {
    ivec2 corner = ivec2(floor(at));
    vec2 f = at - vec2(corner);
    colour = vec4(0.0);
    normal = vec3(0.0);
    for (int k = 0; k < 4; ++k) {
        ivec2 place = corner + ivec2(k & 1, k >> 1);
        place = wraps ? place & ivec2(size - 1u) : clamp(place, ivec2(0), ivec2(size) - 1);
        RockTexel texel = RockTexels(list).texels[first + uint(place.y) * size.x + uint(place.x)];
        float weight = ((k & 1) == 0 ? 1.0 - f.x : f.x) * ((k >> 1) == 0 ? 1.0 - f.y : f.y);
        vec4 c = unpackUnorm4x8(texel.colour);
        colour += weight * vec4(c.rgb * c.rgb, 2.0 * c.a);
        normal += weight * fromOctahedral(unpackSnorm2x16(texel.normal));
    }
}

// The same in a tile's own texels, kept in blocks (land_tile.comp); `slant`: the surface's
// direction along the tile's plane and up it.
void tileTexel(uvec2 list, uvec2 size, vec2 at, out vec4 colour, out vec2 slant) {
    ivec2 corner = ivec2(floor(at));
    vec2 f = at - vec2(corner);
    colour = vec4(0.0);
    slant = vec2(0.0);
    uint read = ~0u, shares[3];
    vec4 from, to, slants;
    for (int k = 0; k < 4; ++k) {
        uvec2 place = uvec2(clamp(corner + ivec2(k & 1, k >> 1), ivec2(0), ivec2(size) - 1));
        uint block = ((place.y >> 2u) * ((size.x + 3u) >> 2u) + (place.x >> 2u)) * 6u;
        if (block != read) {
            read = block;
            TileTexels texels = TileTexels(list);
            from = unpackUnorm4x8(texels.v[block]);
            to = unpackUnorm4x8(texels.v[block + 1u]);
            slants = unpackSnorm4x8(texels.v[block + 3u]);
            shares = uint[3](texels.v[block + 2u], texels.v[block + 4u], texels.v[block + 5u]);
        }
        uint bit = 2u * ((place.y & 3u) * 4u + (place.x & 3u));
        vec3 share = vec3((shares[0] >> bit) & 3u, (shares[1] >> bit) & 3u, (shares[2] >> bit) & 3u) / 3.0;
        float weight = ((k & 1) == 0 ? 1.0 - f.x : f.x) * ((k >> 1) == 0 ? 1.0 - f.y : f.y);
        vec4 c = mix(from, to, share.x);
        colour += weight * vec4(c.rgb * c.rgb, 2.0 * c.a);
        slant += weight * mix(slants.xy, slants.zw, share.yz);
    }
}

// Rock at `local`, from its tile's place; `normal`: the triangles' own, then the surface's.
// Fronts take the tile's texels, sides the scan as seen from the side.
void rockHit(LandTile tile, vec3 local, inout vec3 normal, out vec3 colour, out float solid) {
    bool level = tile.along.x > 1.5;
    vec3 along = level ? vec3(1.0, 0.0, 0.0) : vec3(tile.along.x, 0.0, tile.along.y);
    vec3 above = level ? vec3(0.0, 0.0, -1.0) : vec3(0.0, 1.0, 0.0);
    vec3 forward = level ? vec3(0.0, 1.0, 0.0) : vec3(-along.z, 0.0, along.x);
    vec3 at = vec3(dot(local, along), dot(local, above), dot(local, forward));
    vec3 n = vec3(dot(normal, along), dot(normal, above), dot(normal, forward));
    vec4 front;
    vec2 slant;
    tileTexel(uvec2(tile.texels), uvec2(tile.size & 0xffffu, tile.size >> 16u), at.xy / tile.step - vec2(tile.first & 0xffffu, tile.first >> 16u), front, slant);
    vec3 frontNormal = along * slant.x + above * slant.y + forward * sqrt(max(1.0 - dot(slant, slant), 1e-4));
    colour = front.rgb;
    solid = landSolid(level ? 0.0 : 1.0);
    // sideShare() and sideWear() in land_tiles.cpp
    float side = front.a < 0.02 ? 1.0 : smoothstep(0.35, 0.65, n.z);
    if (side == 1.0) {
        normal = normalize(frontNormal);
        return;
    }
    vec3 place = vec3(tile.corner[0], tile.corner[1], tile.corner[2]) + at;
    bool across = abs(n.x) > abs(n.y);
    vec2 uv = across ? vec2(place.z + 0.7 * place.x, -place.y) : vec2(place.x, place.z + 0.7 * place.y);
    if (level) {
        uv = across ? vec2(place.y + 0.7 * place.x, -place.z) : vec2(place.x + 0.7 * place.y, -place.z);
    }
    uint halved = uint(log2(max(tile.step * float(tile.wearSize) / tile.wearMetres, 1.0)) + 0.5);
    uint row = max(tile.wearSize >> halved, 4u);
    vec4 worn;
    vec3 grain;
    rockTexel(uvec2(tile.wear), (tile.wearSize * tile.wearSize - row * row) / 3u * 4u, uvec2(row), uv / tile.wearMetres * float(row) - 0.5, true, worn, grain);
    vec3 u = across ? (level ? above : forward) : along, v = level ? -forward : across ? -above : forward;
    u -= normal * dot(normal, u);
    v -= normal * dot(normal, v);
    vec3 sideNormal = normalize(normal * max(grain.z, 0.1) + u * grain.x + v * grain.y);
    colour = mix(worn.rgb * front.a, front.rgb, side);
    normal = normalize(mix(sideNormal, normalize(frontNormal), side));
}

// A tile of the land: its material is plain, `tint` its colour.
// What is finer in the rock's scan than `coarse`, at its true size: how much it changes the
// colour there, and which way the surface turns (`turn`: from the stone to the world).
void stoneGrain(vec3 place, vec3 looks, mat3 turn, float fine, float coarse, inout vec3 tint, inout vec3 normal) {
    LandLook land = pc.scene.radiance.land;
    float texel = land.wearMetres / float(land.wearSize);
    float from = log2(max(fine / texel, 1.0)), to = log2(max(coarse / texel, 1.0));
    if (to - from < 0.3) {
        return;
    }
    vec3 weights = pow(abs(looks), vec3(6.0));
    weights /= weights.x + weights.y + weights.z;
    vec3 colour = vec3(0.0), change = vec3(0.0);
    for (int axis = 0; axis < 3; ++axis) {
        if (weights[axis] < 0.08) {
            continue;
        }
        vec2 uv = axis == 0 ? vec2(place.z, -place.y) : axis == 1 ? place.xz : vec2(place.x, -place.y);
        vec4 c[2];
        vec3 n[2];
        for (int k = 0; k < 2; ++k) {
            uint row = max(land.wearSize >> uint((k == 0 ? from : to) + 0.5), 4u);
            rockTexel(land.wear, (land.wearSize * land.wearSize - row * row) / 3u * 4u, uvec2(row),
                      (uv / land.wearMetres + 0.37 * float(axis)) * float(row) - 0.5, true, c[k], n[k]);
        }
        colour += weights[axis] * clamp(c[0].rgb / max(c[1].rgb, vec3(0.004)), vec3(0.35), vec3(2.5));
        vec2 d = weights[axis] * (n[0].xy - n[1].xy);
        change += axis == 0 ? vec3(0.0, -d.y, d.x) : axis == 1 ? vec3(d.x, 0.0, d.y) : vec3(d.x, -d.y, 0.0);
    }
    float share = smoothstep(0.3, 1.0, to - from);
    float known = weights.x * float(weights.x >= 0.08) + weights.y * float(weights.y >= 0.08) + weights.z * float(weights.z >= 0.08);
    tint *= mix(vec3(1.0), colour / known, share);
    normal = normalize(normal + share * (turn * change));
}

// Soil and dust on a stone: it creeps up from the ground, as high as grains are thrown, and stays
// where the stone is level. `foot`: a place of the stone that is on the ground.
vec4 soilOn(vec3 position, vec3 normal, vec3 foot, float size) {
    LandLook land = pc.scene.radiance.land;
    float over = (position.y - terrainHeight(pc.scene.terrain, position.xz)) - (foot.y - terrainHeight(pc.scene.terrain, foot.xz));
    float rough = layers(position.x * 5.0 + 3.0 * position.y, position.z * 5.0 - 2.0 * position.y, 7501u, 3), patches = noise(position.x * 1.7 + position.y, position.z * 1.7, 7502u);
    float reach = 0.03 + 0.09 * sqrt(size);
    float share = 0.9 * (1.0 - smoothstep(-0.2 * reach, reach, over + 0.8 * reach * rough));
    share = max(share, 0.55 * smoothstep(0.72, 0.97, normal.y) * smoothstep(-0.15, 0.45, patches + 0.5 * rough));
    uvec2 at = uvec2(clamp(position.xz / land.spacing + 0.5 * vec2(land.width, land.height), vec2(0.0), vec2(land.width, land.height) - 1.0));
    vec3 ground = unpackUnorm4x8(land.colours.colours[at.y * land.width + at.x]).rgb;
    return vec4(ground * ground * (0.92 + 0.2 * rough), share);
}

void landHit(rayQueryEXT query, vec3 origin, vec3 direction, inout RayHit hit) {
    LandTile tile = pc.scene.radiance.ground.tiles[rayQueryGetIntersectionInstanceCustomIndexEXT(query, true) - kLandBase];
    uint first = 3u * rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
    LandVertex v0 = tile.vertices.vertices[tile.indices.indices[first]];
    LandVertex v1 = tile.vertices.vertices[tile.indices.indices[first + 1u]];
    LandVertex v2 = tile.vertices.vertices[tile.indices.indices[first + 2u]];
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(query, true);
    hit.position = origin + direction * hit.t;
    hit.uv = vec2(0.0);
    hit.tangent = vec4(0.0);
    hit.height = 0.0;
    hit.uvPerMetre = 0.0;
    hit.part = 0u;
    hit.objectPosition = vec3(0.0);
    hit.materialIndex = tile.material;
    hit.instance = kPatchInstance;
    // Tiles are moved, not turned.
    hit.geometricNormal = normalize(cross(v1.position - v0.position, v2.position - v0.position));
    hit.normal = normalize((1.0 - b.x - b.y) * fromOctahedral(unpackSnorm2x16(v0.normal)) +
                           b.x * fromOctahedral(unpackSnorm2x16(v1.normal)) + b.y * fromOctahedral(unpackSnorm2x16(v2.normal)));
    hit.ground = tile.along.x > 1.5;
    rockHit(tile, hit.position - vec3(rayQueryGetIntersectionObjectToWorldEXT(query, true)[3]), hit.normal, hit.tint, hit.solid);
    if (dot(hit.geometricNormal, direction) > 0.0) {
        hit.geometricNormal = -hit.geometricNormal;
    }
    // On a stone's edge the finer direction may look away from the small triangle it is read
    // for; turned around, it would look into the ground.
    if (dot(hit.normal, hit.geometricNormal) < 0.02) {
        hit.normal = hit.geometricNormal;
    }
}

bool landWhole() { return pc.scene.terrain.enabled == 3u && pc.scene.radiance.land.whole != 0u; } // kMadeTerrain

RayHit traceClosest(vec3 origin, vec3 direction, float tMax, uint mask) {
    RayHit hit;
    hit.hit = false;
    hit.terrain = false;
    hit.part = 0u;
    hit.solid = 1.0;
    hit.soil = vec4(0.0);
    hit.ground = false;
    hit.t = tMax;
    rayQueryEXT query;
    rayQueryInitializeEXT(query, accelerationStructureEXT(pc.scene.tlas), LEAF_RAY_FLAGS,
                          mask, origin, 0.0, direction, tMax);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) ==
                gl_RayQueryCandidateIntersectionTriangleEXT &&
            alphaTestCandidate(query)) {
            rayQueryConfirmIntersectionEXT(query);
        }
    }
    bool object = rayQueryGetIntersectionTypeEXT(query, true) !=
                  gl_RayQueryCommittedIntersectionNoneEXT;
    float objectT = object ? rayQueryGetIntersectionTEXT(query, true) : tMax;
    // Where tiles cover the land, nothing else of it lies before them.
    float terrainT = object && landWhole() ? -1.0 : terrainRayFinest(pc.scene, origin, direction, groundFinest, objectT);
    if (terrainT >= 0.0 && terrainT < objectT) {
        hit.hit = true;
        hit.terrain = true;
        hit.t = terrainT;
        // On the flat map, where the surface is looked up.
        hit.position = origin + direction * terrainT;
        hit.position.y += terrainRayLift(pc.scene, direction, terrainT);
        if (terrainTakenFlat) { // under the ground, it would lie in its own shadow
            hit.position.y = terrainTakenHeight;
        }
        hit.geometricNormal = vec3(0.0, 1.0, 0.0);
        hit.normal = hit.geometricNormal;
        hit.uv = vec2(0.0);
        hit.tangent = vec4(0.0);
        hit.materialIndex = 0u;
        hit.tint = vec3(1.0);
        hit.height = 0.0;
        hit.uvPerMetre = 0.0;
        hit.instance = 0u;
        hit.part = 0u;
        hit.objectPosition = vec3(0.0);
        return hit;
    }
    if (!object) {
        return hit;
    }
    uint named = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
    if (named >= kLandBase && named < kStandBase) {
        hit.hit = true;
        hit.t = objectT;
        landHit(query, origin, direction, hit);
        return hit;
    }
    HitTriangle triangle =
        hitTriangle(pc.scene, rayQueryGetIntersectionInstanceCustomIndexEXT(query, true),
                    rayQueryGetIntersectionGeometryIndexEXT(query, true),
                    rayQueryGetIntersectionPrimitiveIndexEXT(query, true));
    uint id = triangle.instance;
    MeshInfo mesh = pc.scene.meshes.meshes[triangle.mesh];
    Vertex v0 = loadVertex(pc.scene, mesh, triangle.vertices.x);
    Vertex v1 = loadVertex(pc.scene, mesh, triangle.vertices.y);
    Vertex v2 = loadVertex(pc.scene, mesh, triangle.vertices.z);
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(query, true);
    vec3 w = vec3(1.0 - b.x - b.y, b);
    mat4x3 toWorld = rayQueryGetIntersectionObjectToWorldEXT(query, true);
    mat3 linear = mat3(toWorld);
    mat3 normalMatrix = transpose(inverse(linear));

    hit.hit = true;
    hit.t = objectT;
    hit.position = origin + direction * objectT;
    vec3 objectPosition = w.x * v0.position + w.y * v1.position + w.z * v2.position;
    // The winding's normal (glTF: counter-clockwise front, as the raster
    // pipeline). Seen from its back, mesh.frag flips the interpolated normal
    // (gl_FrontFacing); both then face the ray.
    hit.geometricNormal =
        normalize(normalMatrix * cross(v1.position - v0.position, v2.position - v0.position));
    hit.normal = normalize(normalMatrix * (w.x * v0.normal + w.y * v1.normal + w.z * v2.normal));
    if (dot(hit.geometricNormal, direction) > 0.0) {
        hit.geometricNormal = -hit.geometricNormal;
        hit.normal = -hit.normal;
    }
    hit.uv = w.x * vec2(v0.uvX, v0.uvY) + w.y * vec2(v1.uvX, v1.uvY) + w.z * vec2(v2.uvX, v2.uvY);
    vec2 uvEdge1 = vec2(v1.uvX, v1.uvY) - vec2(v0.uvX, v0.uvY);
    vec2 uvEdge2 = vec2(v2.uvX, v2.uvY) - vec2(v0.uvX, v0.uvY);
    float uvArea = abs(uvEdge1.x * uvEdge2.y - uvEdge1.y * uvEdge2.x);
    float area = length(cross(linear * (v1.position - v0.position),
                              linear * (v2.position - v0.position)));
    hit.uvPerMetre = sqrt(uvArea / max(area, 1e-12));
    hit.instance = id;
    hit.part = triangle.part;
    hit.objectPosition = objectPosition;
    vec4 tangent = w.x * v0.tangent + w.y * v1.tangent + w.z * v2.tangent;
    hit.tangent = vec4(linear * tangent.xyz, v0.tangent.w);
    hit.materialIndex = mesh.materialIndex;
    hit.tint = vec3(1.0);
    if (id >= kPlacedBase) {
        LoadedInstance instance = loadInstance(pc.scene, id);
        hit.tint = unpackPrototypeTint(
            pc.scene.prototypes.prototypes[instance.meshOrPrototype].tint);
    }
    if (named >= kStandBase) {
        uint kind = (named - kStandBase) / kStandMeshes;
        vec4 tint = pc.scene.radiance.land.stands.tints[2u * kind];
        vec4 more = pc.scene.radiance.land.stands.tints[2u * kind + 1u];
        float grain = more.x;
        uvec3 place = floatBitsToUint(toWorld[3]);
        uint key = (place.x ^ (place.z * 0x9E3779B1u)) * 0x85EBCA77u;
        hit.tint = tint.rgb * (1.0 + tint.a * (float((key ^ (key >> 15u)) & 0xFFFFu) / 32768.0 - 1.0));
        float foot = mesh.boundsCenter.y - mesh.halfExtentY * (1.0 - 2.0 * more.z);
        hit.stalk = toWorld[1];
        hit.objectPosition = vec3(toWorld[3].x + toWorld[1].x * foot, objectPosition.y - foot, toWorld[3].z + toWorld[1].z * foot);
        if (groundFinest > 0.0 && more.y == 0.0 && more.w == 0.0) { // a stone the camera sees
            hit.soil = soilOn(hit.position, hit.normal, vec3(hit.objectPosition.x, toWorld[3].y + toWorld[1].y * foot, hit.objectPosition.z), length(toWorld[1]) * 2.0 * mesh.halfExtentX);
        }
        hit.part = (kind + 1u) | packHalf2x16(vec2(0.0, 2.0 * mesh.halfExtentY * length(toWorld[1]))); // and its height
        if (more.y > 0.0) {
            hit.tint *= grownTint(toWorld[3].xz, 0.0, more.y);
        }
        if (grain > 0.0 && groundFinest > 0.0) { // only what the camera sees is looked at so closely
            float size = length(linear[0]);
            stoneGrain(objectPosition * size, normalize(w.x * v0.normal + w.y * v1.normal + w.z * v2.normal), linear / size,
                       4.0 * groundFinest * objectT, grain * size, hit.tint, hit.normal);
        }
    }
    float top = mesh.boundsCenter.y + mesh.boundsRadius;
    hit.height = clamp(objectPosition.y / max(top, 1e-4), 0.0, 1.0);
    return hit;
}

#endif
