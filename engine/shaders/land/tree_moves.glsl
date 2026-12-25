// How trees have moved since the last frame, for the denoiser: written with their records (stand_record.glsl), read where
// one is hit. What moves as parts can't be worked out from where it stands.
#ifndef TREE_MOVES_GLSL
#define TREE_MOVES_GLSL
// The first: which of the traced scene's records is the first of these. Then three for each record, half floats by rows,
// seen from its own zero: how its turn was different (three), and how far it was from here.
layout(buffer_reference, std430, buffer_reference_align = 8) buffer Moves { uvec2 v[]; };

void putMove(Moves moves, uint record, mat3 change, vec3 way) {
    for (int row = 0; row < 3; ++row) {
        moves.v[1u + 3u * record + uint(row)] = uvec2(packHalf2x16(vec2(change[0][row], change[1][row])), packHalf2x16(vec2(change[2][row], way[row])));
    }
}
// From where it is to where it was. `from`: of its record's zero, in the world's directions.
vec3 moveBack(Moves moves, uint instance, vec3 from) {
    uint at = 1u + 3u * (instance - moves.v[0].x);
    vec3 back;
    for (int row = 0; row < 3; ++row) {
        uvec2 packed = moves.v[at + uint(row)];
        back[row] = dot(vec4(unpackHalf2x16(packed.x), unpackHalf2x16(packed.y)), vec4(from, 1.0));
    }
    return back;
}
#endif
