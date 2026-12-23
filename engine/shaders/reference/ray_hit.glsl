// The closest surface along a ray: the placed and hand-placed objects in
// the TLAS (alpha-tested like the shadow rays) or the heightfield, with the
// attributes surface.glsl needs. For the path tracers.
#ifndef RAY_HIT_GLSL
#define RAY_HIT_GLSL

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
};

// `mask`: kSeenMask for what the camera sees, kWholeMask for bounced light.
const uint kSeenMask = kShadowCasterMask | kFarFieldCasterMask;

// The finest ground that matters to the ray, as a share of the way there; 0: all.
float groundFinest = 0.0;

// What the ground speed test's triangles are: ground takes the terrain's material, its
// own normal left in `tangent`; anything on it a plain material, and in
// `objectPosition` how far it moved since last frame.
bool groundIsMesh() {
    return (pc.scene.radiance.on & 2u) != 0u;
}

// Colour, shade (w) and direction between the four texels around `at`, rows of `row`,
// wrapping if asked; `first`: where the picture begins.
void rockTexel(uvec2 list, uint first, uint row, vec2 at, bool wraps, out vec4 colour, out vec3 normal) {
    ivec2 corner = ivec2(floor(at));
    vec2 f = at - vec2(corner);
    colour = vec4(0.0);
    normal = vec3(0.0);
    for (int k = 0; k < 4; ++k) {
        ivec2 place = corner + ivec2(k & 1, k >> 1);
        place = wraps ? place & int(row - 1u) : clamp(place, ivec2(0), ivec2(row - 1u));
        RockTexel texel = RockTexels(list).texels[first + uint(place.y) * row + uint(place.x)];
        float weight = ((k & 1) == 0 ? 1.0 - f.x : f.x) * ((k >> 1) == 0 ? 1.0 - f.y : f.y);
        vec4 c = unpackUnorm4x8(texel.colour);
        colour += weight * vec4(c.rgb * c.rgb, 2.0 * c.a);
        normal += weight * fromOctahedral(unpackSnorm2x16(texel.normal));
    }
}

// Rock at `local`, from its tile's place; `normal`: the triangles' own, then the surface's.
// Fronts take the tile's texels, sides the scan as seen from the side.
void rockHit(RockTile tile, vec3 local, inout vec3 normal, out vec3 colour) {
    const uint kTexels = 257u; // must match kRockTileTexels
    bool level = tile.along.x > 1.5;
    vec3 along = level ? vec3(1.0, 0.0, 0.0) : vec3(tile.along.x, 0.0, tile.along.y);
    vec3 above = level ? vec3(0.0, 0.0, -1.0) : vec3(0.0, 1.0, 0.0);
    vec3 forward = level ? vec3(0.0, 1.0, 0.0) : vec3(-along.z, 0.0, along.x);
    vec3 at = vec3(dot(local, along), dot(local, above), dot(local, forward));
    vec3 n = vec3(dot(normal, along), dot(normal, above), dot(normal, forward));
    vec4 front;
    vec3 frontNormal;
    rockTexel(uvec2(tile.texels), 0u, kTexels, at.xy / tile.corner.w, false, front, frontNormal);
    colour = front.rgb;
    // sideShare() and sideWear() in rock_tiles.cpp
    float side = front.a < 0.02 ? 1.0 : smoothstep(0.35, 0.65, n.z);
    if (side == 1.0) {
        normal = normalize(frontNormal);
        return;
    }
    vec3 place = tile.corner.xyz + at;
    bool across = abs(n.x) > abs(n.y);
    vec2 uv = across ? vec2(place.z + 0.7 * place.x, -place.y) : vec2(place.x, place.z + 0.7 * place.y);
    if (level) {
        uv = across ? vec2(place.y + 0.7 * place.x, -place.z) : vec2(place.x + 0.7 * place.y, -place.z);
    }
    uint halved = uint(log2(max(tile.corner.w * float(tile.wearSize) / tile.wearMetres, 1.0)) + 0.5);
    uint row = max(tile.wearSize >> halved, 4u);
    vec4 worn;
    vec3 grain;
    rockTexel(uvec2(tile.wear), (tile.wearSize * tile.wearSize - row * row) / 3u * 4u, row, uv / tile.wearMetres * float(row) - 0.5, true, worn, grain);
    vec3 u = across ? (level ? above : forward) : along, v = level ? -forward : across ? -above : forward;
    u -= normal * dot(normal, u);
    v -= normal * dot(normal, v);
    vec3 sideNormal = normalize(normal * max(grain.z, 0.1) + u * grain.x + v * grain.y);
    colour = mix(worn.rgb * front.a, front.rgb, side);
    normal = normalize(mix(sideNormal, normalize(frontNormal), side));
}

void groundHit(rayQueryEXT query, vec3 origin, vec3 direction, inout RayHit hit) {
    GroundPiece piece = pc.scene.radiance.ground.pieces
                            [rayQueryGetIntersectionInstanceCustomIndexEXT(query, true) - kGroundBase];
    uint first = 3u * rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
    uvec3 at = uvec3(piece.indices.indices[first], piece.indices.indices[first + 1u],
                     piece.indices.indices[first + 2u]);
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(query, true);
    vec3 w = vec3(1.0 - b.x - b.y, b);
    mat3 toWorld = mat3(rayQueryGetIntersectionObjectToWorldEXT(query, true)); // turned, not scaled
    GroundVertex v0 = piece.vertices.vertices[at.x];
    GroundVertex v1 = piece.vertices.vertices[at.y];
    GroundVertex v2 = piece.vertices.vertices[at.z];
    vec3 normal = normalize(toWorld * (w.x * fromOctahedral(unpackSnorm2x16(v0.normal)) +
                                       w.y * fromOctahedral(unpackSnorm2x16(v1.normal)) +
                                       w.z * fromOctahedral(unpackSnorm2x16(v2.normal))));
    hit.position = origin + direction * hit.t;
    hit.uv = vec2(0.0);
    hit.tangent = vec4(0.0);
    hit.tint = vec3(1.0);
    hit.height = 0.0;
    hit.uvPerMetre = 0.0;
    hit.part = 0u;
    hit.objectPosition = vec3(0.0);
    hit.materialIndex = piece.material;
    if (piece.kind == 0u) {
        hit.terrain = true;
        hit.position.y += curvatureDrop(pc.scene, hit.position - pc.scene.cameraPosition);
        hit.geometricNormal = vec3(0.0, 1.0, 0.0);
        hit.normal = hit.geometricNormal;
        hit.tangent = vec4(normal, 1.0);
        hit.instance = 0u;
        return;
    }
    hit.instance = kPatchInstance;
    hit.geometricNormal = normalize(toWorld * cross(v1.position - v0.position, v2.position - v0.position));
    hit.normal = normal;
    if (piece.kind == 2u) {
        vec3 place = vec3(rayQueryGetIntersectionObjectToWorldEXT(query, true)[3]);
        rockHit(RockTile(uvec2(piece.before)), hit.position - place, hit.normal, hit.tint);
    }
    if (dot(hit.geometricNormal, direction) > 0.0) {
        hit.geometricNormal = -hit.geometricNormal;
    }
    if (dot(hit.normal, hit.geometricNormal) < 0.0) {
        hit.normal = -hit.normal;
    }
    if (piece.kind == 1u && uvec2(piece.before) != uvec2(piece.vertices)) {
        vec3 now = w.x * v0.position + w.y * v1.position + w.z * v2.position;
        vec3 then = w.x * piece.before.vertices[at.x].position + w.y * piece.before.vertices[at.y].position +
                    w.z * piece.before.vertices[at.z].position;
        hit.objectPosition = toWorld * (now - then);
    }
}

RayHit traceClosest(vec3 origin, vec3 direction, float tMax, uint mask) {
    RayHit hit;
    hit.hit = false;
    hit.terrain = false;
    hit.part = 0u;
    hit.t = tMax;
    rayQueryEXT query;
    rayQueryInitializeEXT(query, accelerationStructureEXT(pc.scene.tlas), gl_RayFlagsNoneEXT,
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
    float terrainT = groundIsMesh() ? -1.0 : terrainRayFinest(pc.scene, origin, direction, groundFinest, objectT);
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
    if (rayQueryGetIntersectionInstanceCustomIndexEXT(query, true) >= kGroundBase) {
        hit.hit = true;
        hit.t = objectT;
        groundHit(query, origin, direction, hit);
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
    float top = mesh.boundsCenter.y + mesh.boundsRadius;
    hit.height = clamp(objectPosition.y / max(top, 1e-4), 0.0, 1.0);
    return hit;
}

#endif
