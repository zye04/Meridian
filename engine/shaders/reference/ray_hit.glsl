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
    float terrainT = terrainRayFinest(pc.scene, origin, direction, groundFinest, objectT);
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
