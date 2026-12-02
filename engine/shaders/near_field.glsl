// The GI near field (GiMode::Hybrid, spec 2026-12-02-ssilvb-near-field-design):
// gi_screen.comp traces a visibility bitmask at half the render size after
// contact shadows, gi_screen_filter.comp filters it, and the next frame's
// shading reads it here, reprojected by the shaded point's own last-frame
// clip position.
#ifndef NEAR_FIELD_GLSL
#define NEAR_FIELD_GLSL

// The probes' finest columns (2 m) take over by here.
const float kNearFieldFadeStart = 60.0;
const float kNearFieldFadeEnd = 100.0;

struct NearField {
    // The mean open direction, the cosine-weighted open share and the bounce
    // from the occluded share (irradiance / pi, sun illuminance 1). Stored as
    // near = (bent, view depth), bounce = (bounce, open share).
    vec3 bent;
    float visibility;
    vec3 bounce;
};

#ifndef NEAR_FIELD_PASS
// Last frame's near field at a point last seen at `previousClip`: the 2x2
// half-size texels around it, weighted bilinearly where their view depth
// agrees with the point's (upsample and disocclusion test in one; the
// tolerance widens as the surface turns from the view `V`, as the depth
// across one texel does). Open (visibility 1, no bounce) where none agrees,
// past the fade, or off.
NearField nearFieldAt(vec4 previousClip, vec3 normal, vec3 V) {
    NearField r;
    r.bent = normal;
    r.visibility = 1.0;
    r.bounce = vec3(0.0);
    if (pc.scene.giMode != 2u || previousClip.w <= 0.0) {
        return r;
    }
    float distance = previousClip.w;
    float fade = 1.0 - clamp((distance - kNearFieldFadeStart) /
                                 (kNearFieldFadeEnd - kNearFieldFadeStart), 0.0, 1.0);
    if (fade <= 0.0) {
        return r;
    }
    uint index = pc.scene.nearField;
    ivec2 size = textureSize(textures[index], 0);
    // Half texel h was traced at full pixel 2h, a quarter texel before its centre.
    vec2 position = (previousClip.xy / previousClip.w * 0.5 + 0.5) * vec2(size) - 0.25;
    ivec2 base = ivec2(floor(position));
    vec2 f = position - vec2(base);
    float tolerance = (0.03 * distance + 0.1) / max(abs(dot(normal, V)), 0.1);
    vec3 bentSum = vec3(0.0);
    vec4 bounceSum = vec4(0.0);
    float weightSum = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1);
        ivec2 texel = base + o;
        if (any(lessThan(texel, ivec2(0))) || any(greaterThanEqual(texel, size))) {
            continue;
        }
        vec4 near = texelFetch(textures[index], texel, 0);
        if (near.w <= 0.0 || abs(near.w - distance) > tolerance) {
            continue;
        }
        float w = max((o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y), 1e-3);
        bentSum += w * near.xyz;
        bounceSum += w * texelFetch(textures[index + 1u], texel, 0);
        weightSum += w;
    }
    if (weightSum <= 0.0) {
        return r;
    }
    vec4 bounce = bounceSum / weightSum;
    vec3 bent = dot(bentSum, bentSum) > 1e-12 ? normalize(bentSum) : normal;
    r.visibility = mix(1.0, clamp(bounce.a, 0.0, 1.0), fade);
    r.bent = normalize(mix(normal, bent, fade));
    r.bounce = bounce.rgb * fade;
    return r;
}
#endif

#endif
