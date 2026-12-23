// The land's surface as a tile's texels hold it (land_tile.comp), eight times finer than its
// triangles. The triangles only say where to look: from where a ray meets them it walks over the
// texels' heights to the surface itself, and light walks out over them again. What is seen, what
// hides what and what lies in shadow is then the same whatever the size of the triangles, and a
// tile that takes another's place changes nothing larger than a texel, about a pixel.
// (Maximum mipmaps, Tevs, Ihrke and Seidel 2008: where a ray stays over the greatest height of a
// square it crosses it in one step, so it may go far and still miss nothing.)
#ifndef LAND_RELIEF_GLSL
#define LAND_RELIEF_GLSL
#extension GL_EXT_control_flow_attributes : enable

const float kReliefDeepest = 8.0; // m, as kDeepest in land_tile.comp
const int kReliefSteps = 24, kReliefSunSteps = 14, kReliefBounceSteps = 6; // bounced light is soft: what is near counts
const float kReliefStraight = 1.5; // m a ray goes before the land is asked again how it bends
const float kReliefFar = 160.0;     // and before what is in the way is left to the triangles

// The camera's rays look closely; bounced light takes the triangles for the surface.
bool reliefSeen = false;

// The heights of a block of 4 x 4 texels. Where the surface jumps within it, it is told where the
// edge runs (packStep, land_tile.comp): on both sides of it the surface is whole, and between
// them stands a face as sharp and as straight as the edge is.
struct ReliefBlock {
    vec2 ends;   // the least and the most of it; with an edge, the higher side and the lower one
    uint bits;   // where between them each texel is; or how far on the edge is
    uint kind;   // with an edge: more about it
};
bool reliefHasEdge(ReliefBlock b) { return b.ends.x > b.ends.y; }
ReliefBlock reliefBlock(TileTexels texels, uint block) {
    ReliefBlock b;
    b.kind = texels.v[block + 6u];
    b.bits = texels.v[block + 7u];
    ivec2 ends = ivec2(bitfieldExtract(int(b.kind), 0, 16), int(b.kind) >> 16);
    b.ends = ends.x > ends.y ? vec2(ends >> 4) * (kReliefDeepest / 2047.0) : max(vec2(ends) / 32767.0, -1.0) * kReliefDeepest;
    return b;
}
uint reliefBlockAt(vec2 at) { // the block a place is in
    uvec2 c = uvec2(clamp(at * 0.25, vec2(0.0), vec2(128.0)));
    return (c.y * kTileBlocks + c.x) * 8u;
}
bool reliefTurned(ReliefBlock b) { return (b.kind & 1u) != 0u; } // the edge runs north, not east
bool reliefRises(ReliefBlock b) { return (b.kind & 2u) != 0u; }  // its higher side lies beyond it
float reliefFine(ReliefBlock b) { return exp2(-float((b.kind >> 15u & 30u) | (b.kind >> 2u & 1u)) / 3.0); }
// How far on the edge is at a place along the block, both in texels from its corner.
float reliefLine(ReliefBlock b, uint i) { // 0 to 4; the edge may be up to two texels before the block, or beyond it
    return float(i == 0u ? b.bits & 127u : i == 4u ? b.bits >> 25u : (b.bits >> (6u * i + 1u) & 63u) << 1u) / 16.0 - 2.0;
}
float reliefEdge(ReliefBlock b, float along) {
    float c = clamp(along, 0.0, 3.999);
    uint i = uint(c);
    return mix(reliefLine(b, i), reliefLine(b, i + 1u), c - float(i));
}
float reliefSide(ReliefBlock b, vec2 at) { // the height of the side a place is on
    vec2 q = reliefTurned(b) ? at.yx : at;
    return (q.y >= reliefEdge(b, q.x)) == reliefRises(b) ? b.ends.x : b.ends.y;
}
// With an edge: how far off its side's height the four texels around a place are, -1 to 1.
vec4 reliefOff(uvec2 fine, uvec2 first) {
    uint row = first.y * 4u + first.x, low = row < 8u ? fine.x : fine.y, high = row + 4u < 8u ? fine.x : fine.y;
    return vec4(low >> (4u * (row & 7u)) & 15u, low >> (4u * (row + 1u & 7u)) & 15u, high >> (4u * (row + 4u & 7u)) & 15u, high >> (4u * (row + 5u & 7u)) & 15u) / 7.5 - 1.0;
}
float reliefOffAt(uvec2 fine, vec2 at) {
    vec2 p = clamp(at, 0.0, 2.999), f = fract(p);
    vec4 off = reliefOff(fine, uvec2(p));
    return mix(mix(off.x, off.y, f.x), mix(off.z, off.w, f.x), f.y);
}
// Without: a height within the block, for all a ray needs there. `at`: from its corner.
float reliefIn(vec2 ends, uint bits, vec2 at) {
    vec2 p = clamp(at, 0.0, 2.999), f = fract(p);
    uint from = bits >> (2u * (uint(p.y) * 4u + uint(p.x)));
    vec4 share = vec4(from & 3u, (from >> 2u) & 3u, (from >> 8u) & 3u, (from >> 10u) & 3u);
    return ends.x + (ends.y - ends.x) / 3.0 * mix(mix(share.x, share.y, f.x), mix(share.z, share.w, f.x), f.y);
}

// The surface's height at a place on the tile, in texels, and how it goes on to either side (beside
// an edge, on its own side of it).
vec3 reliefAt(TileTexels texels, vec2 at) {
    uint block = reliefBlockAt(at);
    ReliefBlock b = reliefBlock(texels, block);
    vec2 within = at - floor(clamp(at * 0.25, vec2(0.0), vec2(128.0))) * 4.0, p = clamp(within, 0.0, 2.999), f = fract(p);
    vec4 h;
    if (reliefHasEdge(b)) {
        h = reliefSide(b, within) + reliefFine(b) * reliefOff(uvec2(texels.v[block + 4u], texels.v[block + 5u]), uvec2(p));
    } else {
        uint bits = b.bits >> (2u * (uint(p.y) * 4u + uint(p.x)));
        h = b.ends.x + (b.ends.y - b.ends.x) / 3.0 * vec4(bits & 3u, (bits >> 2u) & 3u, (bits >> 8u) & 3u, (bits >> 10u) & 3u);
    }
    return vec3(mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y), mix(h.y - h.x, h.w - h.z, f.y), mix(h.z - h.x, h.w - h.y, f.x));
}

// The smooth land under a place on a tile.
struct ReliefGround {
    float land; // altitude
    vec3 out_;
    float mean; // the triangles' height there
    vec2 rise;  // and how it goes on, a texel east and north
    vec2 slope; // how the smooth land rises, to the east and to the south
    mat3 world; // what a texel to the east, a texel to the north and a metre out are in the world
};
ReliefGround reliefGround(LandTile tile, vec3 at) {
    vec2 c = clamp(at.xy / 8.0, vec2(0.0), vec2(63.999));
    uvec2 i = uvec2(c);
    vec2 f = c - vec2(i);
    float land[4], mean[4];
    vec3 out_[4];
    for (uint k = 0u; k < 4u; ++k) {
        uint from = kTileBlocks * kTileBlocks * 8u + ((i.y + (k >> 1u)) * 65u + i.x + (k & 1u)) * 3u;
        land[k] = uintBitsToFloat(tile.texels.v[from]);
        out_[k] = fromOctahedral(unpackSnorm2x16(tile.texels.v[from + 1u]));
        mean[k] = uintBitsToFloat(tile.texels.v[from + 2u]);
    }
    ReliefGround g;
    g.land = mix(mix(land[0], land[1], f.x), mix(land[2], land[3], f.x), f.y);
    g.mean = mix(mix(mean[0], mean[1], f.x), mix(mean[2], mean[3], f.x), f.y);
    g.rise = vec2(mix(mean[1] - mean[0], mean[3] - mean[2], f.y), mix(mean[2] - mean[0], mean[3] - mean[1], f.x)) / 8.0;
    g.slope = vec2(mix(land[1] - land[0], land[3] - land[2], f.y), mix(land[0] - land[2], land[1] - land[3], f.x)) / (8.0 * tile.step);
    vec3 south = mix(out_[0], out_[1], f.x), north = mix(out_[2], out_[3], f.x);
    g.out_ = normalize(mix(south, north, f.y));
    vec3 turnEast = (mix(out_[1], out_[3], f.y) - mix(out_[0], out_[2], f.y)) / 8.0, turnNorth = (north - south) / 8.0;
    g.world = mat3(vec3(tile.step, (mix(land[1], land[3], f.y) - mix(land[0], land[2], f.y)) / 8.0, 0.0) + at.z * turnEast,
                   vec3(0.0, (mix(land[2], land[3], f.x) - mix(land[0], land[1], f.x)) / 8.0, -tile.step) + at.z * turnNorth, g.out_);
    return g;
}

// In the world, from the tile's place.
vec3 reliefPlace(LandTile tile, vec3 at, ReliefGround g) { return vec3(at.x * tile.step, g.land - tile.corner[1], -at.y * tile.step) + g.out_ * at.z; }

// Along a ray from a place on or over the surface: `from` in the world from the tile's place, `at`
// the same in texels and metres out. True: it meets the surface, there. False: `at` is where it
// left the relief, or the tile.
// `into`: from the world to the tile there.
bool reliefWalk(LandTile tile, vec3 from, vec3 direction, mat3 into, int level, int steps, inout vec3 at) {
    const uint kAbove = kTileBlocks * kTileBlocks * 8u + 65u * 65u * 3u;
    float top = uintBitsToFloat(tile.texels.v[kAbove + 33u * 33u + 81u]), along = 0.0, gone = 0.0, asked = 0.0;
    vec3 way = into * direction;
    for (int i = 0; i < steps; ++i) { // `level`: squares of 4, 16 and 64 texels
        if ((at.z > top && way.z >= 0.0) || any(lessThan(at.xy, vec2(0.0))) || any(greaterThan(at.xy, vec2(512.0)))) {
            return false;
        }
        float size = level == 0 ? 4.0 : level == 1 ? 16.0 : 64.0, fast = max(length(way.xy), 1e-4);
        vec2 square = floor(at.xy / size), to = ((square + step(vec2(0.0), way.xy)) * size - at.xy) / mix(way.xy, vec2(1e-6), lessThan(abs(way.xy), vec2(1e-6)));
        // To its edge and a little beyond; straight in, no further than there is relief.
        float ahead = min(max(min(to.x, to.y), 0.0) + 0.02 / fast, 2.0 * kReliefDeepest / max(abs(way.z), 1e-3));
        uvec2 c = uvec2(square);
        float highest;
        ReliefBlock b;
        uint block;
        if (level == 0) {
            block = (min(c.y, 128u) * kTileBlocks + min(c.x, 128u)) * 8u;
            b = reliefBlock(tile.texels, block);
            highest = reliefHasEdge(b) ? b.ends.x + reliefFine(b) : b.ends.y;
        } else {
            highest = uintBitsToFloat(tile.texels.v[kAbove + (level == 1 ? c.y * 33u + c.x : 33u * 33u + c.y * 9u + c.x)]);
        }
        if (min(at.z, at.z + way.z * ahead) <= highest) {
            if (level > 0) {
                --level;
                continue;
            }
            // Texel by texel.
            float n = clamp(ceil(ahead * fast * 0.6), 1.0, 4.0), before = 0.0, met = ahead / n; // (a texel is less than a pixel of what is traced)
            vec2 within = at.xy - square * 4.0;
            bool edge = reliefHasEdge(b), found = false;
            uvec2 fine = edge ? uvec2(tile.texels.v[block + 4u], tile.texels.v[block + 5u]) : uvec2(0u);
            float much = edge ? reliefFine(b) : 0.0;
            // Step by step until it is under the surface, then halfway back and forth.
            int left = int(n), halves = edge ? 4 : 3;
            [[dont_unroll]] for (int k = 0; k < 8 && (found ? halves > 0 : left > 0); ++k) {
                float s = found ? 0.5 * (before + met) : met;
                vec2 p = within + way.xy * s;
                float height;
                if (edge) {
                    height = reliefSide(b, p) + much * reliefOffAt(fine, p);
                } else {
                    height = reliefIn(b.ends, b.bits, p);
                }
                bool under = at.z + way.z * s < height;
                if (found) {
                    --halves;
                    met = under ? s : met;
                    before = under ? before : s;
                } else if (under) {
                    found = true;
                } else {
                    --left;
                    before = s;
                    met = s + ahead / n;
                }
            }
            if (found) {
                at += way * before;
                return true;
            }
        } else if (level < 2) {
            ++level;
        }
        // On, along the ray as it lies in the world: the land bends under it.
        along += ahead;
        at += way * ahead;
        gone += ahead * fast;
        if (gone > kReliefFar) {
            return false;
        }
        if (along > asked + kReliefStraight) {
            asked = along;
            ReliefGround g = reliefGround(tile, at);
            into = inverse(g.world);
            at += into * (from + direction * along - reliefPlace(tile, at, g));
            way = into * direction;
        }
    }
    return false;
}

// What light needs to know of the place the eye's ray has met, kept from there: the way into the
// tile, and whether nothing near stands out by as much as two texels, so that all light gets away.
mat3 reliefInto;
bool reliefFlat = false;
vec3 reliefOut;
vec3 reliefFace;         // the way the surface looks
float reliefWall = 0.0; // 1: an upright face

// Whether a place on the surface is on the face of a step, between its two sides: which way the
// face looks in the world, and on the tile the way to its higher side and the way along it.
bool reliefStep(TileTexels texels, float step_, vec3 at, ReliefGround g, out vec3 face, out vec2 higher, out vec2 along) {
    face = g.out_;
    higher = along = vec2(0.0);
    vec2 within = at.xy - floor(at.xy * 0.25) * 4.0, beyond = vec2(lessThan(vec2(3.6), within)) - vec2(lessThan(within, vec2(0.4)));
    [[dont_unroll]] for (int k = 0; k < 3; ++k) { // by a block's border the edge may be the next one's
        vec2 aside = k == 0 ? vec2(0.0) : k == 1 ? vec2(0.0, beyond.y) : vec2(beyond.x, 0.0);
        if (k > 0 && aside == vec2(0.0)) {
            continue;
        }
        vec2 corner = clamp(floor(at.xy * 0.25) + aside, vec2(0.0), vec2(128.0));
        uint block = (uint(corner.y) * kTileBlocks + uint(corner.x)) * 8u;
        ReliefBlock b = reliefBlock(texels, block);
        bool turned = reliefTurned(b);
        vec2 q = at.xy - 4.0 * corner;
        q = turned ? q.yx : q;
        if (!reliefHasEdge(b) || abs(q.y - reliefEdge(b, q.x)) > 0.4 || at.z > b.ends.x - 0.5 * step_ || at.z < b.ends.y + 0.5 * step_) {
            continue;
        }
        float goes = float(int(texels.v[block + 3u]) >> 24) / 127.0 * 1.5707963;
        along = vec2(cos(goes), sin(goes));
        higher = vec2(-along.y, along.x) * (reliefRises(b) ? 1.0 : -1.0);
        along = turned ? along.yx : along;
        higher = turned ? higher.yx : higher;
        face = normalize(cross(g.world[0] * along.x + g.world[1] * along.y, g.out_));
        face = dot(face, g.world[0] * higher.x + g.world[1] * higher.y) > 0.0 ? -face : face;
        return true;
    }
    return false;
}

float reliefHighest(TileTexels texels, vec2 at) { // of the 16 x 16 texels around a place
    uvec2 c = uvec2(clamp(at / 16.0, vec2(0.0), vec2(32.0)));
    return uintBitsToFloat(texels.v[kTileBlocks * kTileBlocks * 8u + 65u * 65u * 3u + c.y * 33u + c.x]);
}

// From where a ray meets the triangles (texels to the east and north, metres out) to the surface.
// `behind`: how far it has come, m. `ground`: the smooth land there.
vec3 reliefHit(LandTile tile, vec3 at, vec3 direction, float behind, out ReliefGround ground) {
    ground = reliefGround(tile, at);
    mat3 into = inverse(ground.world);
    vec3 way = into * direction;
    float fast = max(length(way.xy), 1e-4), over = at.z - reliefAt(tile.texels, at.xy).x;
    // What stands higher on the way here, in this square and the one before.
    float higher = max(reliefHighest(tile.texels, at.xy), reliefHighest(tile.texels, at.xy - way.xy / fast * 16.0)) - at.z;
    reliefFlat = higher < 2.0 * tile.step;
    if (reliefFlat && abs(over) < 0.5 * tile.step) {
        return vec3(at.xy, at.z - over); // nothing to see there but the surface itself
    }
    float back = higher > 0.0 ? min(min(higher / max(-way.z, 1e-3) + 0.5 * tile.step, 16.0 / fast), 0.9 * behind) : 0.0;
    reliefFlat = false;
    vec3 found = at - way * back;
    // It has to begin outside: beside an upright face that may be nearer, or further off.
    const float kElse[4] = float[4](0.45, 0.15, 1.8, 3.0);
    [[dont_unroll]] for (int i = 0; i < 4 && found.z < reliefAt(tile.texels, found.xy).x; ++i) {
        found = at - way * min(max(back, 4.0 / fast) * kElse[i], 0.9 * behind);
    }
    back = dot(at - found, way) / max(dot(way, way), 1e-8);
    if (reliefWalk(tile, reliefPlace(tile, at, ground) - direction * back, direction, into, 1, kReliefSteps, found)) {
        ground = reliefGround(tile, found);
        return found;
    }
    return vec3(at.xy, at.z - over);
}


// Whether light gets out of the relief from a place on the surface, `place` in the world. `start`:
// from where it goes on, clear of the triangles; if it doesn't get out, over the place itself.
bool reliefOpen(LandTile tile, vec3 at, vec3 place, vec3 direction, int steps, out vec3 start) {
    float edge = min(min(at.x, at.y), min(512.0 - at.x, 512.0 - at.y));
    if (reliefFlat) {
        start = place + reliefOut * (mix(12.0, 3.0, smoothstep(6.0, 28.0, edge)) * tile.step);
        return true;
    }
    // Clear of the surface, and of the stairs an upright face has.
    vec3 off = mix(reliefOut * 0.35, reliefFace * 2.0, reliefWall) * tile.step;
    vec3 q = at + reliefInto * off, corner = vec3(tile.corner[0], tile.corner[1], tile.corner[2]), from = place - corner + off;
    bool open = !reliefWalk(tile, from, direction, reliefInto, 1, steps, q);
    q = open ? q : at;
    ReliefGround g = reliefGround(tile, q);
    // The triangles may lie two texels off; by a tile's edge those of its neighbour, whose texels
    // may be several times as large, further.
    edge = min(min(q.x, q.y), min(512.0 - q.x, 512.0 - q.y));
    q.z = max(q.z, g.mean + mix(12.0, 3.0, smoothstep(6.0, 28.0, edge)) * tile.step);
    start = corner + reliefPlace(tile, q, g);
    return open;
}

#endif
