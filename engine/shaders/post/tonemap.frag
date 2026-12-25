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
    float over = abs(stops) - (post.eye.on != 0u && stops > 0.0 ? post.eye.brightFrom : post.localFrom);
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

// What is about a pixel wide flickers while it moves over the pixels, in the exact picture too: bright, then spread over two.
// Softened a little it is calm, and what is wider than two stays (docs/decisions.md, "Calm while moving"). `much`: 1 is the
// quadratic B-spline, an eighth from either side. Averaged as bright as it is seen, or a glint would spread.
vec3 softened(ivec2 pixel, float much) {
    ivec2 last = textureSize(resolved, 0) - 1;
    float beside = 0.125 * much, middle = 1.0 - 2.0 * beside;
    vec3 t = vec3(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec3 c = max(texelFetch(resolved, clamp(pixel + ivec2(x, y), ivec2(0), last), 0).rgb, 0.0);
            t += (x == 0 ? middle : beside) * (y == 0 ? middle : beside) * sqrt(c / (1.0 + c));
        }
    }
    t = min(t, 0.9999);
    return t * t / (1.0 - t * t);
}

// A picture made up from a smaller one lacks a quarter of its finest contrast, and moving a third
// more, since it is made from earlier ones that were moved along. As much as is missing against the
// reference tracer comes back here: contrast-adaptive sharpening (the cross of AMD's CAS, sharpen.comp), on the picture alone, never on what the
// next one is made from. Less than 0: softened by so much instead.
vec3 sharpened(ivec2 pixel) {
    vec3 color = texelFetch(resolved, pixel, 0).rgb;
    vec2 moving = unpackHalf2x16(post.motionSharpness); // how much; frames a second
    if (moving.x == 0.0 && post.restSharpness == 0.0) {
        return color;
    }
    ivec2 size = textureSize(resolved, 0), render = textureSize(sceneMotion, 0);
    // By how fast it goes over the screen, in pixels a second: grass that sways slowly is as sharp as what rests. The fastest of
    // five, or thin things would have edges of their own.
    ivec2 there_ = ivec2((vec2(pixel) + 0.5) * vec2(render) / vec2(size));
    float moves = 0.0;
    for (int k = 0; k < 5; ++k) {
        ivec2 at = clamp(there_ + ivec2[5](ivec2(0), ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1))[k], ivec2(0), render - 1);
        moves = max(moves, length(texelFetch(sceneMotion, at, 0).xy * vec2(size)));
    }
    float much = mix(post.restSharpness, moving.x, smoothstep(45.0, 270.0, moves * moving.y));
    if (much < 0.0) {
        return softened(pixel, min(-much, 1.0));
    }
    if (much <= 0.0) {
        return color;
    }
    const vec3 kBright = vec3(0.2126, 0.7152, 0.0722);
    float here = dot(color, kBright), least = here, most = here, sum = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 beside = clamp(pixel + ivec2[4](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1))[k], ivec2(0), size - 1);
        float there = dot(texelFetch(resolved, beside, 0).rgb, kBright);
        least = min(least, there);
        most = max(most, there);
        sum += there;
    }
    // Within 0 and 1 as CAS wants it, near how bright it is seen.
    float a = sqrt(here / (1.0 + here)), low = sqrt(least / (1.0 + least)), high = sqrt(most / (1.0 + most)), around = sqrt(0.25 * sum / (1.0 + 0.25 * sum));
    float weight = -sqrt(clamp(min(low, 1.0 - high) / max(high, 1e-4), 0.0, 1.0)) * 0.125 * much;
    float sharp = clamp((a + 4.0 * weight * around) / (1.0 + 4.0 * weight), 0.8 * low, min(1.25 * high, 0.999));
    float light = sharp * sharp / (1.0 - sharp * sharp);
    return color * (here > 1e-6 ? light / here : 1.0);
}

// With the eye used to the light of the place (exposure.comp, adaptWhite).
vec3 usedTo(vec3 color) {
    const mat3 kToCones = mat3(0.302793, 0.153808, 0.027981, 0.602330, 0.777315, 0.147870, 0.070430, 0.085346, 0.908918);
    const mat3 kFromCones = inverse(kToCones);
    return max(kFromCones * (vec3(post.exposure.whiteGain[0], post.exposure.whiteGain[1], post.exposure.whiteGain[2]) * (kToCones * color)), 0.0);
}

// Colours as strong as they look where there is more light than on a screen (eye.h, hunt()): times
// post.exposure.chroma at the same lightness and hue, in OKLab; what is strong already gains less.
vec3 asOutThere(vec3 color) {
    const mat3 kToLms = mat3(0.4122214708, 0.2119034982, 0.0883024619, 0.5363325363, 0.6806995451, 0.2817188376, 0.0514459929, 0.1073969566, 0.6299787005);
    const mat3 kToLab = mat3(0.2104542553, 1.9779984951, 0.0259040371, 0.7936177850, -2.4285922050, 0.7827717662, -0.0040720468, 0.4505937099, -0.8086757660);
    const mat3 kFromLab = mat3(1.0, 1.0, 1.0, 0.3963377774, -0.1055613458, -0.0894841775, 0.2158037573, -0.0638541728, -1.2914855480);
    const mat3 kFromLms = mat3(4.0767416621, -1.2684380046, -0.0041960863, -3.3077115913, 2.6097574011, -0.7034186147, 0.2309699292, -0.3413193965, 1.7076147010);
    vec3 lab = kToLab * pow(max(kToLms * color, 0.0), vec3(1.0 / 3.0));
    float strong = length(lab.yz) / max(lab.x, 1e-4) / 0.35;
    lab.yz *= 1.0 + (post.exposure.chroma - 1.0) / (1.0 + strong * strong);
    vec3 lms = kFromLab * lab;
    return max(kFromLms * (lms * lms * lms), 0.0);
}

void main() {
    vec3 color = nightSight(sharpened(ivec2(gl_FragCoord.xy)));
    if (post.eye.lightKnown != 0u) {
        color = usedTo(color);
    }
    if (post.eye.on != 0u) {
        color = asOutThere(color);
    }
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
