#ifndef NIGHT_GLSL
#define NIGHT_GLSL
// Sun, moon and stars as the camera sees them, behind the air. Needs
// common.glsl and atmosphere.glsl.

// The moon's seas: selenographic longitude and latitude (degrees), radius
// (degrees), how dark (0-1). The last three are bright: young craters' rays.
const vec4 kMoonSeas[] = vec4[](
    vec4(-16.0, 33.0, 19.0, 0.9), vec4(18.0, 28.0, 11.0, 1.0), vec4(31.0, 9.0, 13.0, 1.0),
    vec4(59.0, 17.0, 8.0, 1.0), vec4(51.0, -8.0, 12.0, 0.8), vec4(35.0, -15.0, 6.0, 0.8),
    vec4(-17.0, -21.0, 12.0, 0.8), vec4(-39.0, -24.0, 7.0, 0.9), vec4(-57.0, 18.0, 18.0, 0.8),
    vec4(-48.0, 0.0, 13.0, 0.8), vec4(-23.0, -10.0, 8.0, 0.9), vec4(4.0, 13.0, 5.0, 0.8),
    vec4(-30.0, 56.0, 8.0, 0.6), vec4(-5.0, 57.0, 8.0, 0.6), vec4(20.0, 56.0, 8.0, 0.6),
    vec4(-11.0, -43.0, 12.0, -0.5), vec4(-20.0, 10.0, 6.0, -0.7), vec4(-47.0, 24.0, 4.0, -0.6));

float nightHash(uvec3 v, uint k) {
    v = v * 1664525u + 1013904223u + k;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return float(v.x >> 8u) / 16777216.0;
}

float nightNoise(vec3 p) {
    ivec3 i = ivec3(floor(p));
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n = 0.0;
    for (int c = 0; c < 8; ++c) {
        ivec3 o = ivec3(c & 1, c >> 1 & 1, c >> 2);
        vec3 w = mix(1.0 - f, f, vec3(o));
        n += w.x * w.y * w.z * nightHash(uvec3(i + o + 4096), 7u);
    }
    return n;
}

// Its face for a full moon's light of 1, toward `direction`; -1 off it.
float moonFace(vec3 direction) {
    Night night = pc.scene.night;
    vec3 toMoon = night.moonDirection;
    vec3 off = (direction - toMoon * dot(direction, toMoon)) / night.moonRadius;
    float r2 = dot(off, off);
    if (night.moonRadius == 0.0 || r2 >= 1.0 || dot(direction, toMoon) < 0.0) {
        return -1.0;
    }
    float mu = sqrt(1.0 - r2);
    vec3 normal = off - toMoon * mu;
    // Dust scatters most of the light back where it came from: a full moon is
    // as bright at its edge as in the middle (Lommel-Seeliger).
    float mu0 = dot(normal, night.sunDirection);
    float lit = mu0 > 0.0 ? 2.0 * mu0 / (mu0 + mu) : 0.0;

    // Seen with north, the stars' pole, up; east on the moon is right.
    vec3 north = normalize(night.pole - toMoon * dot(night.pole, toMoon));
    vec3 east = cross(toMoon, north);
    vec3 p = vec3(dot(normal, east), dot(normal, north), mu);
    float dark = 0.0;
    for (int i = 0; i < kMoonSeas.length(); ++i) {
        vec2 at = radians(kMoonSeas[i].xy);
        vec3 center = vec3(sin(at.x) * cos(at.y), sin(at.y), cos(at.x) * cos(at.y));
        float angle = degrees(acos(clamp(dot(p, center), -1.0, 1.0)));
        angle += (nightNoise(p * 9.0) - 0.5) * 8.0;
        float in_ = 1.0 - smoothstep(0.75, 1.15, angle / kMoonSeas[i].z);
        dark = kMoonSeas[i].w > 0.0 ? max(dark, in_ * kMoonSeas[i].w) : dark + in_ * kMoonSeas[i].w * (1.0 - dark);
    }
    float albedo = 1.12 * (1.0 - 0.45 * dark) * (0.9 + 0.2 * nightNoise(p * 25.0));
    // The night side is lit by the earth, fullest when the moon is new.
    float earthshine = 1e-4 * (0.5 + 0.5 * dot(toMoon, night.sunDirection));
    return albedo * (lit + earthshine);
}

// `pixel`: how wide one is (radians).
vec3 starLight(vec3 direction, float pixel) {
    Night night = pc.scene.night;
    // Turned back to where the stars are fixed.
    vec3 x = normalize(cross(night.pole, vec3(1.0, 0.0, 0.0)));
    vec3 y = cross(night.pole, x);
    float c = cos(night.turn), s = sin(night.turn);
    vec3 d = vec3(dot(direction, x) * c + dot(direction, y) * s,
                  dot(direction, y) * c - dot(direction, x) * s, dot(direction, night.pole));

    // A star or none in each cell of a cube around the camera, a degree wide.
    const float kCells = 90.0;
    vec3 a = abs(d);
    uint axis = a.x > a.y && a.x > a.z ? 0u : a.y > a.z ? 1u : 2u;
    vec2 onFace = axis == 0u ? d.yz / a.x : axis == 1u ? d.xz / a.y : d.xy / a.z;
    uint face = axis * 2u + (d[axis] > 0.0 ? 1u : 0u);
    vec2 cell = floor((onFace * 0.5 + 0.5) * kCells);
    uvec3 id = uvec3(uvec2(cell), face);
    vec3 light = vec3(0.0);
    // 10^(0.74 + 0.49 m) stars are brighter than magnitude m.
    const float kFaintest = 7.5;
    float share = pow(10.0, 0.74 + 0.49 * kFaintest) / (6.0 * kCells * kCells);
    // Cells toward a cube's corners cover less sky.
    vec2 middle = (cell + 0.5) / kCells * 2.0 - 1.0;
    share *= 1.91 * pow(1.0 + dot(middle, middle), -1.5);
    if (nightHash(id, 1u) < share) {
        float magnitude = max(kFaintest + log(max(nightHash(id, 2u), 1e-7)) / log(10.0) / 0.49, -1.4);
        vec2 at = (cell + 0.2 + 0.6 * vec2(nightHash(id, 3u), nightHash(id, 4u))) / kCells * 2.0 - 1.0;
        float side = d[axis] > 0.0 ? 1.0 : -1.0;
        vec3 star = normalize(axis == 0u ? vec3(side, at) : axis == 1u ? vec3(at.x, side, at.y)
                                                                       : vec3(at, side));
        // A point's light, spread over about a pixel.
        float width = 0.6 * pixel;
        vec3 off = d - star;
        float spread = exp(-0.5 * dot(off, off) / (width * width)) / (2.0 * kPi * width * width);
        // From orange to blue; most look white.
        float warmth = nightHash(id, 5u);
        vec3 color = mix(vec3(0.75, 0.9, 1.45), vec3(1.4, 0.95, 0.6), warmth * warmth);
        light = color * 2.54e-6 * pow(10.0, -0.4 * magnitude) * spread;
    }
    vec3 stars = light * night.stars;

    // The Milky Way: a band thick toward its middle, split by dust.
    const vec3 kNorth = vec3(-0.8677, -0.1981, 0.4560);
    const vec3 kMiddle = vec3(-0.0549, -0.8734, -0.4839);
    float latitude = asin(clamp(dot(d, kNorth), -1.0, 1.0));
    float toMiddle = 0.5 + 0.5 * dot(d, kMiddle);
    float cloudy = 0.6 * nightNoise(d * 9.0) + 0.3 * nightNoise(d * 21.0) + 0.1 * nightNoise(d * 47.0);
    float wide = mix(0.12, 0.24, toMiddle * toMiddle);
    float band = exp(-0.5 * latitude * latitude / (wide * wide));
    float bend = latitude - 0.06 * (nightNoise(d * 4.0) - 0.5);
    float dust = exp(-0.5 * bend * bend / 0.0025) * smoothstep(0.35, 0.65, cloudy) * toMiddle;
    stars += vec3(1.05, 1.0, 0.95) * night.milkyWay * band * mix(0.25, 1.0, toMiddle * toMiddle) *
             (0.5 + cloudy) * (1.0 - 0.85 * dust);
    return stars;
}

// Relative to the main light's illuminance, dimmed by the air. The stars come
// later (stars.comp).
vec3 sunAndMoon(vec3 camera, vec3 direction) {
    if (raySphereIntersectNearest(camera, direction, pc.scene.atmosphere.bottomRadius) >= 0.0) {
        return vec3(0.0);
    }
    Night night = pc.scene.night;
    float height = length(camera);
    vec3 up = camera / height;
    vec3 light = vec3(0.0);
    float moon = moonFace(direction);
    if (moon >= 0.0) {
        light = moon * night.moonLuminance;
    }
    light *= transmittanceToSun(height, dot(up, direction));
    // The sun's illuminance spread over its disk. When the moon is the main
    // light the sun is far under the horizon.
    float radius = pc.scene.sunAngularRadius;
    if (night.moonIsMain == 0u && dot(direction, pc.scene.sunDirection) > cos(radius)) {
        light = transmittanceToSun(height, dot(up, pc.scene.sunDirection)) / (kPi * radius * radius);
    }
    return light;
}
#endif
