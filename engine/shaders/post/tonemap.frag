#version 460

// Display transform: one fetch from the grade LUT (grade + AgX, baked by
// grade_lut.comp), indexed by the log2 shaper of the AgX-inset colour.
// Input is already exposed (pre-exposure happens in the scene pass).

#extension GL_GOOGLE_include_directive : require
#include "grade.glsl"
#include "post.glsl"

layout(location = 0) out vec4 outColor;

vec3 linearToSrgb(vec3 c) {
    return mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055,
               step(0.0031308, c));
}

vec3 srgbToLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)),
               step(0.04045, c));
}

// Triangular-PDF noise in [-1, 1] (Gjøl, "Banding in Games", GDC 2016) from
// interleaved gradient noise (Jimenez 2014). Triangular rather than uniform
// so the noise's variance doesn't depend on the signal.
float ditherNoise(vec2 pixel) {
    float n = fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
    n = n * 2.0 - 1.0;
    return sign(n) * (1.0 - sqrt(1.0 - abs(n)));
}

// EV to add here for the brightness around: what lies more than post.localFrom stops
// from grey keeps but a share of its distance. Detail stays: only the mean of
// what is about as bright moves.
float localExposure(vec3 color, vec2 uv) {
    float place = localLightPlace(color);
    vec2 around = textureLod(localLight, vec3(uv, place), 0.0).rg;
    if (around.y <= 1e-6) {
        return 0.0;
    }
    const float kGrey = log2(0.18);
    float stops = around.x / around.y * kLocalLightRange + kLocalLightLow - kGrey;
    float over = abs(stops) - post.localFrom;
    // Eases in over a stop.
    float beyond = over <= -0.5 ? 0.0 : over >= 0.5 ? over : 0.5 * (over + 0.5) * (over + 0.5);
    return -sign(stops) * beyond * (1.0 - (stops > 0.0 ? post.localHighlights : post.localShadows));
}

// In the dark eyes see by their rods: no colour, blue-green light brighter than red.
// Between day's cones and night's rods both count: from 0.15 down to 0.0025 cd/m^2 here,
// late, as a twilight sky keeps its deep blue in every photograph.
// Scotopic light from tristimulus values: Larson, Rushmeier and Piatko 1997.
vec3 nightSight(vec3 color) {
    if (post.nightSight <= 0.0) {
        return color;
    }
    const mat3 kToXyz = mat3(0.4124, 0.2126, 0.0193, 0.3576, 0.7152, 0.1192, 0.1805, 0.0722, 0.9505);
    vec3 xyz = kToXyz * max(color, 0.0);
    // What eyes are used to here, with the light of the place itself.
    float seen = max(xyz.y, 0.02) / post.exposure.exposure; // cd/m^2
    float rods = post.nightSight * (1.0 - smoothstep(-2.6, -0.8, log(seen) / log(10.0)));
    if (rods <= 0.0) {
        return color;
    }
    float scotopic = max(xyz.y * (1.33 * (1.0 + (xyz.y + xyz.z) / max(xyz.x, 1e-9)) - 1.68), 0.0);
    // Scaled so that a white one stays as bright; taken for a pale blue (Jensen et al. 2000).
    const vec3 kNight = vec3(0.69, 1.02, 1.72);
    return mix(color, kNight * min(scotopic / 2.47, 4.0 * xyz.y), rods);
}

void main() {
    vec3 color = nightSight(texelFetch(resolved, ivec2(gl_FragCoord.xy), 0).rgb);
    if (post.localHighlights < 1.0 || post.localShadows < 1.0) {
        color *= exp2(localExposure(color, gl_FragCoord.xy / vec2(textureSize(resolved, 0))));
    }
    vec3 v = kRec709ToAgxInset * max(color, 0.0);
    vec3 t = clamp((log2(max(v, 1e-10)) - kLutMinEv) / (kLutMaxEv - kLutMinEv),
                   0.0, 1.0);
    const float n = float(kGradeLutSize);
    vec3 display = texture(gradeLut, t * (n - 1.0) / n + 0.5 / n).rgb;
    // The swapchain is sRGB, so the 8-bit steps are uniform in encoded
    // space: dither there by +-1 step, then hand the hardware linear again.
    vec3 encoded = linearToSrgb(clamp(display, 0.0, 1.0));
    encoded += ditherNoise(gl_FragCoord.xy) / 255.0;
    outColor = vec4(srgbToLinear(clamp(encoded, 0.0, 1.0)), 1.0);
}
