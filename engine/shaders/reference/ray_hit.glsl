// The closest surface along a ray: the placed and hand-placed objects in
// the TLAS (alpha-tested like the shadow rays) or the heightfield, with the
// attributes surface.glsl needs. For the path tracers.
#ifndef RAY_HIT_GLSL
#define RAY_HIT_GLSL
#ifndef LEAF_RAY_FLAGS
#define LEAF_RAY_FLAGS gl_RayFlagsNoneEXT
#endif
#include "stand_place.glsl"

Cover plantsAt(vec2 p) {
    LandLook land = pc.scene.radiance.land;
    return coverAt(land.cover, land.coverTints, uvec2(land.width, land.height), land.spacing, p);
}
#include "land_relief.glsl"

struct RayHit {
    bool hit;
    bool terrain;
    float t;
    vec3 position;
    // Both face the ray.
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
    uint tree;   // of a tree: one more than its record in the traced scene; objectPosition is then seen from that record's zero, in the world's directions
    vec4 soil;   // what lies on it, and how much of it that hides
    bool ground; // a tile of the land's soil
    uint tile;   // of the land, and 1; 0: none, or not looked at closely
    vec3 relief; // where on it (land_relief.glsl)
    float solid; // 1: a closed surface; less: soil and growth, whose hollows swallow its shine
};

// How solid the made land is where `rock` of it is bare.
float landSolid(float rock) { return mix(0.12, 0.6, clamp(rock, 0.0, 1.0)); }

// `mask`: kSeenMask for what the camera sees, kWholeMask for bounced light.
const uint kSeenMask = kShadowCasterMask;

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

// The same in a tile's own texels, kept in blocks (land_tile.comp); `way`: the surface's
// direction, octahedral around up.
void tileTexel(uvec2 list, vec2 at, out vec4 colour, out vec2 way) {
    ivec2 corner = ivec2(floor(at));
    vec2 f = at - vec2(corner);
    colour = vec4(0.0);
    way = vec2(0.0);
    uint read = ~0u, shares[3];
    vec4 from, to, ways;
    bool edge;
    TileTexels texels = TileTexels(list);
    for (int k = 0; k < 4; ++k) {
        uvec2 place = uvec2(clamp(corner + ivec2(k & 1, k >> 1), 0, int(kTileTexels) - 1));
        uint block = ((place.y >> 2u) * kTileBlocks + (place.x >> 2u)) * 8u;
        if (block != read) {
            read = block;
            from = unpackUnorm4x8(texels.v[block]);
            to = unpackUnorm4x8(texels.v[block + 1u]);
            uint both = texels.v[block + 3u], ends = texels.v[block + 6u];
            shares = uint[3](texels.v[block + 2u], texels.v[block + 4u], texels.v[block + 5u]);
            edge = bitfieldExtract(int(ends), 0, 16) > int(ends) >> 16;
            ways = edge ? vec4(bitfieldExtract(int(both), 0, 6), bitfieldExtract(int(both), 6, 6), bitfieldExtract(int(both), 12, 6), bitfieldExtract(int(both), 18, 6)) / 31.0 : unpackSnorm4x8(both);
        }
        uint bit = 2u * ((place.y & 3u) * 4u + (place.x & 3u));
        vec3 share = vec3((shares[0] >> bit) & 3u, (shares[1] >> bit) & 3u, (shares[2] >> bit) & 3u) / 3.0;
        if (edge) { // a direction for either side of it
            ReliefBlock relief = reliefBlock(texels, block);
            vec2 q = vec2(place & 3u);
            q = reliefTurned(relief) ? q.yx : q;
            share.yz = vec2(q.y >= reliefEdge(relief, q.x) ? 1.0 : 0.0);
        }
        float weight = ((k & 1) == 0 ? 1.0 - f.x : f.x) * ((k >> 1) == 0 ? 1.0 - f.y : f.y);
        vec4 c = mix(from, to, share.x);
        colour += weight * vec4(c.rgb * c.rgb, 2.0 * c.a);
        way += weight * mix(ways.xy, ways.zw, share.yz);
    }
}

// The scan's average: its last level.
vec3 unpackRockMean(LandTile tile) {
    vec3 c = unpackUnorm4x8(RockTexels(uvec2(tile.wear)).texels[(tile.wearSize * tile.wearSize - 16u) / 3u * 4u].colour).rgb;
    return c * c;
}

// The land at `local`, from its tile's place, and `at` on the tile in texels; `normal`: the
// surface's as it lies there, then with its grain. `longest`: how far a texel is drawn out there.
// Where that is much, on the sides of blocks, the scan is worn as seen from the side. `higher`,
// `along`: where the place is on the face of a step, which has no texels of its own: the rock it
// is of lies on its higher side, and its colour is what that has over some way along the edge.
void landTexel(LandTile tile, vec3 local, vec2 at, vec2 higher, vec2 along, float longest, inout vec3 normal, out vec3 colour, out float stone) {
    vec4 front = vec4(0.0);
    vec2 way;
    bool face = along != vec2(0.0);
    [[dont_unroll]] for (int k = face ? -1 : 0; k <= (face ? 1 : 0); ++k) {
        vec4 one;
        tileTexel(uvec2(tile.texels), face ? at + 2.0 * higher + 6.0 * float(k) * along : at, one, way);
        front += face ? one / 3.0 : one;
    }
    vec3 n = fromOctahedral(way), frontNormal = vec3(n.x, n.z, -n.y);
    colour = front.rgb;
    stone = front.a;
    float side = smoothstep(1.7, 3.0, longest);
    if (side == 0.0) {
        normal = frontNormal;
        return;
    }
    // The nearest of the three planes, its picture upright.
    vec3 place = vec3(tile.corner[0], tile.corner[1], tile.corner[2]) + local, flat_ = abs(normal), u, v;
    vec2 uv;
    if (flat_.y > max(flat_.x, flat_.z)) {
        uv = place.xz;
        u = vec3(1.0, 0.0, 0.0);
        v = vec3(0.0, 0.0, 1.0);
    } else {
        bool across = flat_.x > flat_.z;
        uv = vec2(across ? place.z + 0.7 * place.x : place.x + 0.7 * place.z, -place.y);
        u = across ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        v = vec3(0.0, -1.0, 0.0);
    }
    uint halved = uint(log2(max(tile.step * tile.drawn * float(tile.wearSize) / tile.wearMetres, 1.0)) + 0.5);
    uint row = max(tile.wearSize >> halved, 4u);
    vec4 worn;
    vec3 grain;
    rockTexel(uvec2(tile.wear), (tile.wearSize * tile.wearSize - row * row) / 3u * 4u, uvec2(row), uv / tile.wearMetres * float(row) - 0.5, true, worn, grain);
    u -= normal * dot(normal, u);
    v -= normal * dot(normal, v);
    vec3 sideNormal = normalize(normal * max(grain.z, 0.1) + u * grain.x + v * grain.y);
    // Rock is the scan in its own tint; soil only takes the scan's light and dark.
    vec3 mean = unpackRockMean(tile);
    vec3 soil = front.rgb * clamp(dot(worn.rgb, vec3(0.333)) / dot(mean, vec3(0.333)), 0.4, 1.8);
    colour = mix(front.rgb, mix(soil, worn.rgb * front.a, smoothstep(0.4, 0.7, front.a)), side);
    normal = normalize(mix(frontNormal, sideNormal, side));
}

// A tile of the land: its material is plain, `tint` its colour.
// The skin of a stone the camera sees: the rock's scan at its true size, for all that is finer than
// the stone's own picture shows. It has the scan's relief: it moves as one goes by, and light has to
// pass over it, by the same rule for the sun and for all other light (leaves(), path_tracing.glsl).
bool skinOn = false; // the last hit has one
vec3 skinPlace, skinLooks, skinWeights, skinBroad; // on the stone, m; `skinBroad`: how the scan's larger forms fall there, which the stone has not
mat3 skinInto; // from the world to the stone
float skinLevel, skinCoarse, skinShare, skinHere;

vec2 skinUv(int axis, vec3 place) {
    return (axis == 0 ? vec2(place.z, -place.y) : axis == 1 ? place.xz : vec2(place.x, -place.y)) / pc.scene.radiance.land.wearMetres + 0.37 * float(axis);
}

// The scan's height on the stone, m, as its nearest sides have it.
float skinHeight(vec3 place, float level) {
    LandLook land = pc.scene.radiance.land;
    uint row = max(land.wearSize >> uint(level + 0.5), 4u), first = (land.wearSize * land.wearSize - row * row) / 3u * 4u;
    GroundTexels heights = GroundTexels(land.wearHeights);
    float sum = 0.0;
    [[dont_unroll]] for (int axis = 0; axis < 3; ++axis) {
        if (skinWeights[axis] == 0.0) {
            continue;
        }
        vec2 at = skinUv(axis, place) * float(row) - 0.5, f = fract(at);
        uvec2 c = uvec2(ivec2(floor(at))) & (row - 1u), d = (c + 1u) & (row - 1u);
        vec4 h = vec4(unpackHalf2x16(heights.texels[first + c.y * row + c.x].y).y, unpackHalf2x16(heights.texels[first + c.y * row + d.x].y).y,
                      unpackHalf2x16(heights.texels[first + d.y * row + c.x].y).y, unpackHalf2x16(heights.texels[first + d.y * row + d.x].y).y);
        sum += skinWeights[axis] * mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y);
    }
    return sum;
}

// What it changes: the colour, and which way the surface looks. `turn`: from the stone to the world.
// `fine`, `coarse`: the finest that shows, and what the stone's own picture shows, m.
void stoneSkin(vec3 place, vec3 looks, mat3 turn, vec3 direction, float fine, float coarse, inout vec3 tint, inout vec3 normal) {
    LandLook land = pc.scene.radiance.land;
    float texel = land.wearMetres / float(land.wearSize);
    float from = log2(max(fine / texel, 1.0)), to = log2(max(coarse / texel, 1.0)), share = smoothstep(0.0, 1.0, to - from);
    if (share == 0.0) {
        return;
    }
    vec3 weights = pow(abs(looks), vec3(6.0));
    weights = max(weights / (weights.x + weights.y + weights.z) - 0.06, 0.0);
    skinWeights = weights / (weights.x + weights.y + weights.z);
    skinInto = transpose(turn);
    skinLooks = looks;
    // What it is like without what is finer than `coarse`.
    vec3 broad[3], fall = vec3(0.0);
    uint row = max(land.wearSize >> uint(to + 0.5), 4u);
    [[dont_unroll]] for (int axis = 0; axis < 3; ++axis) {
        broad[axis] = vec3(1.0);
        if (skinWeights[axis] > 0.0) {
            vec4 c;
            vec3 n;
            rockTexel(land.wear, (land.wearSize * land.wearSize - row * row) / 3u * 4u, uvec2(row), skinUv(axis, place) * float(row) - 0.5, true, c, n);
            broad[axis] = max(c.rgb, vec3(0.004));
            vec2 d = skinWeights[axis] * n.xy;
            fall += axis == 0 ? vec3(0.0, -d.y, d.x) : axis == 1 ? vec3(d.x, 0.0, d.y) : vec3(d.x, -d.y, 0.0);
        }
    }
    if (reliefSeen && land.relief != 0u) { // where the ray meets it: it goes on a little beside, and at a slant further
        vec3 way = skinInto * direction;
        float down = max(-dot(way, looks), 0.2), base = skinHeight(place, to);
        vec3 beside = (way + looks * max(-dot(way, looks), 0.0)) / down, at = place;
        [[dont_unroll]] for (int k = 0; k < 3; ++k) {
            at = mix(at, place - beside * share * (skinHeight(at, from) - base), k == 0 ? 1.0 : 0.6);
        }
        place = at;
        skinOn = true;
        skinPlace = place;
        skinBroad = fall;
        skinLevel = from;
        skinCoarse = coarse;
        skinShare = share;
        skinHere = skinHeight(place, from);
    }
    vec3 colour = vec3(0.0), change = -fall;
    [[dont_unroll]] for (int k = 0; k < 6; ++k) { // between two levels, so that none takes another's place
        int axis = k >> 1;
        float part = (k & 1) == 0 ? 1.0 - fract(from) : fract(from);
        if (skinWeights[axis] * part == 0.0) {
            continue;
        }
        row = max(land.wearSize >> (uint(from) + uint(k & 1)), 4u);
        vec4 c;
        vec3 n;
        rockTexel(land.wear, (land.wearSize * land.wearSize - row * row) / 3u * 4u, uvec2(row), skinUv(axis, place) * float(row) - 0.5, true, c, n);
        colour += skinWeights[axis] * part * clamp(c.rgb / broad[axis], vec3(0.35), vec3(2.5));
        vec2 d = skinWeights[axis] * part * n.xy;
        change += axis == 0 ? vec3(0.0, -d.y, d.x) : axis == 1 ? vec3(d.x, 0.0, d.y) : vec3(d.x, -d.y, 0.0);
    }
    tint *= mix(vec3(1.0), colour, share);
    normal = normalize(normal + share * (turn * change));
}

// Whether light gets out over the skin that way.
bool skinOpen(vec3 direction, int steps) {
    vec3 way = skinInto * direction;
    float rise = dot(way, skinLooks);
    if (rise <= 0.0) {
        return true; // the stone itself knows
    }
    LandLook land = pc.scene.radiance.land;
    float texel = land.wearMetres / float(land.wearSize), first = 1.5 * texel * exp2(skinLevel), last = max(min(1.5 * skinCoarse, 0.4 * skinCoarse / rise), 1.5 * first);
    vec3 beside = way - skinLooks * rise;
    [[dont_unroll]] for (int k = 0; k < steps; ++k) { // ever longer steps over ever broader ground
        float s = first * pow(last / first, float(k) / float(steps - 1));
        float over = skinHeight(skinPlace + beside * s, max(skinLevel, log2(0.35 * s / texel))) - skinHere + dot(skinBroad, beside) * s;
        if (skinShare * over > s * rise + 0.1 * first) {
            return false;
        }
    }
    return true;
}

// The colour of a stone of the land's rock against the rock's mean: it broke from the same rock
// further up as the rubble around it (GroundCover::fallen()).
vec3 fellFrom(vec3 place) {
    LandLook land = pc.scene.radiance.land;
    uvec2 at = uvec2(clamp(place.xz / land.spacing + 0.5 * vec2(land.width, land.height), vec2(0.0), vec2(land.width, land.height) - 1.0));
    vec3 root = unpackUnorm4x8(land.fallen.colours[at.y * land.width + at.x]).rgb;
    return root * root / vec3(land.rockMean[0], land.rockMean[1], land.rockMean[2]);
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

// What lies where nothing else does, between two of its levels: colour, height.
vec4 crumbsAt(LandLook land, vec2 place, float level) {
    vec4 sum = vec4(0.0);
    uint row = 0u;
    ivec2 corner;
    vec2 f;
    [[dont_unroll]] for (int n = 0; n < 8; ++n) {
        int k = n & 3;
        if (k == 0) {
            row = max(land.crumbSize >> (uint(level) + uint(n >> 2)), 4u);
            vec2 at = place / land.crumbMetres * float(row) - 0.5;
            corner = ivec2(floor(at));
            f = at - vec2(corner);
        }
        ivec2 p = (corner + ivec2(k & 1, k >> 1)) & int(row - 1u);
        uvec2 t = GroundTexels(land.crumbs).texels[(land.crumbSize * land.crumbSize - row * row) / 3u * 4u + uint(p.y) * row + uint(p.x)];
        sum += vec4(unpackHalf2x16(t.x), unpackHalf2x16(t.y)) * ((k & 1) == 0 ? 1.0 - f.x : f.x) * ((k >> 1) == 0 ? 1.0 - f.y : f.y) * (n < 4 ? 1.0 - fract(level) : fract(level));
    }
    return sum;
}

// Dust and crumbs on bare rock: the soil's own grains in the colour of the soil there. They stay
// where it is level, in some places more than in others, and where they thin out the larger ones
// are the last. `face`: which way the rock looks; `cell`: how fine it is seen, m.
void dustOn(vec3 position, vec3 face, float cell, inout vec3 tint, inout vec3 normal) {
    LandLook land = pc.scene.radiance.land;
    float lying = smoothstep(0.62, 0.92, face.y) * smoothstep(-0.7, 0.35, noise(position.x * 1.9 + position.y, position.z * 1.9, 7503u));
    if (lying <= 0.0 || land.crumbSize == 0u) {
        return;
    }
    vec2 at = clamp(position.xz / land.spacing + 0.5 * vec2(land.width, land.height) - 0.5, vec2(0.0), vec2(land.width, land.height) - 1.001);
    uvec2 corner = uvec2(at);
    vec2 f = at - vec2(corner);
    vec3 colour = vec3(0.0);
    [[dont_unroll]] for (uint k = 0u; k < 4u; ++k) {
        vec3 c = unpackUnorm4x8(land.colours.colours[(corner.y + (k >> 1u)) * land.width + corner.x + (k & 1u)]).rgb;
        colour += c * c * ((k & 1u) == 0u ? 1.0 - f.x : f.x) * ((k >> 1u) == 0u ? 1.0 - f.y : f.y);
    }
    float finest = land.crumbMetres / float(land.crumbSize), level = min(log2(max(cell / finest, 1.0)), float(findMSB(land.crumbSize)) - 2.0);
    float texel = finest * exp2(level);
    vec4 here = crumbsAt(land, position.xz, level);
    vec2 rise = vec2(crumbsAt(land, position.xz + vec2(texel, 0.0), level).a, crumbsAt(land, position.xz + vec2(0.0, texel), level).a) - here.a;
    float grain = (here.a - land.crumbLow) / land.crumbSpread;
    float share = smoothstep(-0.4, 0.4, grain - 5.5 * (1.0 - lying));
    tint = mix(tint, colour * here.rgb / vec3(land.crumbMean[0], land.crumbMean[1], land.crumbMean[2]), share);
    normal = normalize(mix(normal, normalize(face - vec3(rise.x, 0.0, rise.y) / texel), share));
}

// Where on the land the last ray met it, for painting what stands there: the tile and 1, and the texel.
uint paintTile = 0u;
vec2 paintAt = vec2(0.0), paintSlope = vec2(0.0);
// So far over the place the eye's ray has met, along reliefOut, is clear of the triangles, which may
// lie texels off the relief: from there light has to start. As in reliefOpen(). m
float paintClear = 0.0;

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
    hit.instance = kStandInstance;
    // Tiles are moved, not turned.
    vec3 p0 = vec3(v0.position[0], v0.position[1], v0.position[2]), e1 = vec3(v1.position[0], v1.position[1], v1.position[2]) - p0, e2 = vec3(v2.position[0], v2.position[1], v2.position[2]) - p0;
    hit.geometricNormal = normalize(cross(e1, e2));
    vec3 weights = vec3(1.0 - b.x - b.y, b.x, b.y);
    vec3 at = vec3((weights.x * unpackUnorm2x16(v0.cell) + weights.y * unpackUnorm2x16(v1.cell) + weights.z * unpackUnorm2x16(v2.cell)) * (8.0 * 72.0) - 8.0 * 4.0,
                   dot(weights, vec3(v0.height, v1.height, v2.height)));
    vec3 corner = vec3(tile.corner[0], tile.corner[1], tile.corner[2]);
    ReliefGround g;
    // Where triangles are no larger than a pixel (8 texels), they are fine enough.
    if (reliefSeen && pc.scene.radiance.land.relief != 0u && 4.0 * groundFinest * hit.t < 8.0 * tile.step * tile.drawn) {
        at = reliefHit(tile, at, direction, hit.t, g);
        reliefOut = g.out_;
        if (!reliefFlat) {
            reliefInto = inverse(g.world);
        }
        hit.tile = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true) - kLandBase + 1u;
        hit.relief = at;
    }
    if (hit.tile == 0u) {
        g = reliefGround(tile, at);
    } else {
        hit.position = corner + reliefPlace(tile, at, g);
        hit.t = dot(hit.position - origin, direction);
        float edge = min(min(at.x, at.y), min(512.0 - at.x, 512.0 - at.y));
        paintClear = max(g.mean - at.z, 0.0) + mix(12.0, 3.0, smoothstep(6.0, 28.0, edge)) * tile.step;
    }
    paintTile = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true) - kLandBase + 1u;
    paintAt = at.xy;
    paintSlope = g.slope;
    vec3 lies = reliefAt(tile.texels, at.xy);
    float steep = length(lies.yz) / (tile.step * tile.drawn);
    vec3 face;
    vec2 higher = vec2(0.0), along = vec2(0.0);
    bool onStep = hit.tile != 0u && reliefStep(tile.texels, tile.step, at, g, face, higher, along);
    if (hit.tile != 0u && !onStep) {
        // An upright face is a texel or two wide on the tile, and a stair where it runs across them:
        // it looks the way it goes over several.
        reliefWall = smoothstep(1.5, 4.0, steep);
        if (reliefWall > 0.0) {
            const float kOver = 2.5;
            vec2 wide = vec2(0.0);
            [[dont_unroll]] for (int k = 0; k < 4; ++k) {
                vec2 to = k < 2 ? vec2(k == 0 ? 1.0 : -1.0, 0.0) : vec2(0.0, k == 2 ? 1.0 : -1.0);
                wide += to * (reliefAt(tile.texels, at.xy + kOver * to).x / (2.0 * kOver));
            }
            // Between two heights there are only so many directions; the triangles', each the mean of
            // many texels, know it better, unless this is but a crack in something flat.
            float much = max(length(wide), 1e-6), broad = length(g.rise);
            wide = normalize(mix(wide / much, g.rise / max(broad, 1e-6), smoothstep(0.1, 0.3, broad / much) * step(0.0, dot(wide, g.rise))) + vec2(1e-5, 0.0)) * much;
            lies.yz = mix(lies.yz, wide, reliefWall);
        }
    }
    hit.normal = onStep ? face : normalize(cross(g.world[0] + g.out_ * lies.y, g.world[1] + g.out_ * lies.z));
    float stone;
    landTexel(tile, hit.position - corner, at.xy, higher, along, onStep ? 1e3 : 1.0 / max(dot(hit.normal, g.out_), 0.05), hit.normal, hit.tint, stone);
    if (stone > 0.4) {
        dustOn(hit.position, onStep ? face : normalize(cross(g.world[0] + g.out_ * lies.y, g.world[1] + g.out_ * lies.z)), 4.0 * groundFinest * hit.t, hit.tint, hit.normal);
    }
    hit.ground = stone < 0.6; // nothing grows on bare rock
    hit.solid = landSolid(smoothstep(0.4, 0.7, stone));
    if (dot(hit.geometricNormal, direction) > 0.0) {
        hit.geometricNormal = -hit.geometricNormal;
    }
    // In the relief it is the surface's own that counts.
    if (hit.tile != 0u && dot(lies.yz, lies.yz) >= 0.0) {
        vec3 own = onStep ? face : normalize(cross(g.world[0] + g.out_ * lies.y, g.world[1] + g.out_ * lies.z));
        reliefWall = onStep ? 1.0 : reliefWall;
        hit.geometricNormal = dot(own, direction) < 0.0 ? own : hit.geometricNormal;
        reliefFace = own;
    }
    // On a stone's edge the finer direction may look away from the small triangle it is read
    // for; turned around, it would look into the ground.
    if (dot(hit.normal, hit.geometricNormal) < 0.02) {
        hit.normal = hit.geometricNormal;
    }
}

bool landWhole() { return pc.scene.terrain.enabled == 3u && pc.scene.radiance.land.whole != 0u; } // kMadeTerrain

// Bounced light meets the coarsest of the land's tiles (LandStream::writeRecords), the eye finer ones
// too. Where the coarse one lies higher, light starts under it: it goes out through the underside.
// The land alone has one; all else is met from both sides.
bool bouncedRays = false;
uint landSides() { return bouncedRays ? gl_RayFlagsCullBackFacingTrianglesEXT : 0u; }

RayHit traceClosest(vec3 origin, vec3 direction, float tMax, uint mask) {
    skinOn = false;
    paintTile = 0u;
    paintClear = 0.0;
    RayHit hit;
    hit.hit = false;
    hit.terrain = false;
    hit.part = 0u;
    hit.solid = 1.0;
    hit.soil = vec4(0.0);
    hit.ground = false;
    hit.tile = 0u;
    hit.tree = 0u;
    hit.t = tMax;
    rayQueryEXT query;
    rayQueryInitializeEXT(query, accelerationStructureEXT(pc.scene.tlas), LEAF_RAY_FLAGS | landSides(),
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
#ifdef SORTED
    if (reliefSeen) { // the eye's rays go on together with those that have met the same: sky, land near and far, plants, stones
        uint what = 0u;
        if (object) {
            uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
            what = id < kStandBase ? (objectT < 12.0 ? 1u : objectT < 60.0 ? 2u : 3u) : pc.scene.radiance.land.stands.tints[2u * ((id - kStandBase) / kStandMeshes) + 1u].y > 0.0 ? 4u : 5u;
        }
        reorderThreadNV(what, 3u);
    }
#endif
    // Where tiles cover the land there is nothing else of it. (They lie a little under or over its
    // map: a ray that leaves them for the sky would meet that from below.)
    float terrainT = landWhole() ? -1.0 : terrainRayFinest(pc.scene, origin, direction, groundFinest, objectT);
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
    // The winding's normal (glTF: counter-clockwise front); seen from its back, both are turned
    // to face the ray.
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
    if (named >= kStandBase) {
        uint kind = (named - kStandBase) / kStandMeshes;
        vec4 tint = pc.scene.radiance.land.stands.tints[2u * kind];
        vec4 more = pc.scene.radiance.land.stands.tints[2u * kind + 1u];
        float grain = more.x;
        uint own = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(query, true); // land_stands.comp
        hit.tint = tint.rgb * (1.0 + tint.a * (float(own) / 8388608.0 - 1.0));
        if (grain > 0.0) {
            hit.tint *= fellFrom(vec3(toWorld[3].x, toWorld[3].y, toWorld[3].z));
        }
        float foot = mesh.boundsCenter.y - mesh.halfExtentY * (1.0 - 2.0 * more.z);
        hit.stalk = toWorld[1];
        hit.objectPosition = vec3(toWorld[3].x + toWorld[1].x * foot, objectPosition.y - foot, toWorld[3].z + toWorld[1].z * foot);
        // A stone the camera sees. Not a tree: each length of its trunk would have the soil of its own foot on it.
        if (groundFinest > 0.0 && more.y == 0.0 && more.w == 0.0 && Stands(pc.scene.radiance.land.kinds).v[kind].parts == 0u) {
            hit.soil = soilOn(hit.position, hit.normal, vec3(hit.objectPosition.x, toWorld[3].y + toWorld[1].y * foot, hit.objectPosition.z), length(toWorld[1]) * 2.0 * mesh.halfExtentX);
        }
        hit.part = (kind + 1u) | packHalf2x16(vec2(0.0, 2.0 * mesh.halfExtentY * length(toWorld[1]))); // and its height
        if (more.y == 0.0 && more.w == 0.0 && pc.scene.radiance.land.moves != uvec2(0u) && Stands(pc.scene.radiance.land.kinds).v[kind].parts != 0u) {
            hit.tree = rayQueryGetIntersectionInstanceIdEXT(query, true) + 1u;
            hit.objectPosition = hit.position - toWorld[3];
        }
        LooseThings loose = pc.scene.radiance.loose;
        if (uvec2(loose) != uvec2(0u)) {
            uint which = rayQueryGetIntersectionInstanceIdEXT(query, true) - loose.first;
            if (which < loose.count) {
                hit.part = kLoosePart | which << 16;
                hit.soil.a *= loose.v[which].soil;
            }
        }
        if (more.y > 0.0) {
            hit.tint *= grownTint(toWorld[3].xz, 0.0, more.y);
        }
        Stands kinds = Stands(pc.scene.radiance.land.kinds);
        if ((kinds.v[kind].covers[0] | kinds.v[kind].covers[1]) != 0u) {
            hit.tint *= plantsAt(toWorld[3].xz).tint;
        }
        if (grain > 0.0 && groundFinest > 0.0) { // only what the camera sees is looked at so closely
            float size = length(linear[0]);
            stoneSkin(objectPosition * size, normalize(w.x * v0.normal + w.y * v1.normal + w.z * v2.normal), linear / size, direction,
                      4.0 * groundFinest * objectT, grain * size, hit.tint, hit.normal);
        }
    }
    float top = mesh.boundsCenter.y + mesh.boundsRadius;
    hit.height = clamp(objectPosition.y / max(top, 1e-4), 0.0, 1.0);
    return hit;
}

#endif
