// How much cloud lies between a point and the sun, all layers together. Points
// under a layer read it from two maps, fine near the camera and coarse far off
// (cloud_shade.comp), laid where the way to the sun enters the layer and moving
// with the wind; others ask the layer's light grid. Include after
// cloud_volume.glsl, with `textures` declared.
#ifndef CLOUD_SHADE_GLSL
#define CLOUD_SHADE_GLSL

const int kCloudShadeSize = 1024; // texels; must match gpu_types.h
const vec2 kCloudShadeTexel = vec2(25.0, 160.0); // m
// Texels this near a window's edge may still be another place's: a camera on the
// move brings them in faster than their turn comes (drawCloudShade).
const float kCloudShadeEdge = 0.06;

// Toward the sun, held above the horizon as cloudLayerShade does.
vec3 cloudShadeSun() {
    vec3 sun = pc.scene.sunDirection;
    return normalize(vec3(sun.x, max(sun.y, 0.02), sun.z));
}

float cloudShade(vec3 world) {
    vec3 sun = cloudShadeSun();
    vec2 along = sun.xz / max(sun.y, 0.02);
    float depth = 0.0;
    for (int l = 0; l < int(pc.scene.clouds.grownLayers); ++l) {
        CloudLayer layer = pc.scene.clouds.grown.layers[l];
        if (world.y > layer.top) {
            continue;
        }
        if (world.y <= layer.bottom) {
            vec2 enters = world.xz + along * (layer.bottom - world.y);
            bool found = false;
            for (int m = 0; m < 2 && !found; ++m) {
                vec2 uv = (enters - layer.shadeCorner[m]) / (float(kCloudShadeSize) * kCloudShadeTexel[m]);
                if (all(greaterThan(uv, vec2(kCloudShadeEdge))) && all(lessThan(uv, vec2(1.0 - kCloudShadeEdge)))) {
                    depth += textureLod(textures[pc.scene.clouds.shade + uint(m)], uv + layer.shadeBase[m], 0.0)[l];
                    found = true;
                }
            }
            if (found) {
                continue;
            }
        }
        depth += cloudLayerSunDepth(l, world);
    }
    return depth;
}

#endif
