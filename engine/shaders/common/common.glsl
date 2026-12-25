// Shared by all mesh shaders. Layouts must match Vertex, SceneData and
// PushConstants in C++.
#extension GL_EXT_buffer_reference : require
#include "exposure.glsl"

// Cap on pre-exposed colour written to the FP16 HDR targets (max ~65504),
// per channel so hue is kept.
const float kMaxExposedLuminance = 60000.0;

// A vertex as loadVertex decodes it (the pool holds 20 B PackedVertex).
struct Vertex {
    vec3 position;
    float uvX;
    vec3 normal;
    float uvY;
    // xyz: tangent direction; w: bitangent sign (glTF/MikkTSpace convention).
    vec4 tangent;
    // COLOR_0 alpha: multiplies the base colour alpha of a masked material.
    float alpha;
};

// glTF metallic-roughness material. Must match GpuMaterial in C++.
const uint kNoTexture = 0xFFFFFFFFu;

struct Material {
    vec4 baseColorFactor;
    vec3 emissiveFactor;
    float metallicFactor;
    float roughnessFactor;
    float normalScale;
    float occlusionStrength;
    float alphaCutoff;
    uint baseColorTexture;
    uint metallicRoughnessTexture;
    uint normalTexture;
    uint occlusionTexture;
    uint emissiveTexture;
    uint flags;
    float diffuseTransmission;
    uint diffuseTransmissionColorTexture;
    vec3 diffuseTransmissionColor;
};

layout(buffer_reference, std430) readonly buffer MaterialBuffer {
    Material materials[];
};

// PackedVertex (vertex_pack.h), five words per vertex; read with loadVertex.
layout(buffer_reference, std430) readonly buffer VertexBuffer {
    uint words[];
};

layout(buffer_reference, std430) readonly buffer IndexBuffer {
    uint indices[];
};

struct MeshInfo {
    vec3 boundsCenter;
    float boundsRadius;
    uint firstIndex;
    uint indexCount;
    int vertexOffset;
    uint materialIndex;
    // Half of the bounding box, which quantizes the vertices (vertex_pack.h).
    float halfExtentX;
    float halfExtentY;
    float halfExtentZ;
    float uvPerMetre; // on average over its surface, at size 1
    // uv = uvOffset + uvScale * the vertex's unorm16 pair.
    vec2 uvOffset;
    vec2 uvScale;
};

vec3 fromOctahedral(vec2 e) {
    float z = 1.0 - abs(e.x) - abs(e.y);
    if (z < 0.0) {
        e = (1.0 - abs(e.yx)) * vec2(e.x >= 0.0 ? 1.0 : -1.0, e.y >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(vec3(e, z));
}

layout(buffer_reference, std430) readonly buffer MeshBuffer {
    MeshInfo meshes[];
};

// One per hand-placed instance (ids below kStandInstance). Must match InstanceData
// in C++.
struct InstanceData {
    mat4 transform;
    uint meshIndex;
    uint pad0;
    uint pad1;
    uint pad2;
};

layout(buffer_reference, std430) readonly buffer InstanceBuffer {
    InstanceData instances[];
};

// Must match AtmosphereParameters in C++. Distances in km, coefficients
// per km.
struct AtmosphereParameters {
    // 1/km at the four wavelengths of atmosphere.glsl.
    vec4 rayleighScattering;
    vec4 mieScattering;
    vec4 mieExtinction;
    vec4 absorptionExtinction;
    vec3 groundAlbedo;
    float miePhaseG;
    float bottomRadius;
    float topRadius;
    float rayleighDensityExpScale;
    float mieDensityExpScale;
    float mieLayerLow;
    float mieLayerHigh;
    float mieBackground;
    float mieBackgroundExpScale;
    // Ozone: densest at a height (km), falling linearly to zero on both sides.
    float ozonePeak;
    float ozoneHalfWidth;
    float aerialDistanceScale;
    float pad;
};

layout(buffer_reference, std430) readonly buffer HeightPyramidBuffer {
    uint minMax[];
};

// Must match GpuTerrain in C++.
struct Terrain {
    // Min/max pyramid levels >= 1 (min | max << 16), level k at pyramidOffsets[k].
    HeightPyramidBuffer pyramid;
    uint pyramidOffsets[16];
    uint pyramidLevels; // stored: 1..pyramidLevels
    uint enabled;       // kMadeTerrain, kGreyTerrain (path_tracing.glsl) or 0: procedural colours
    uint heightTexture; // R16_UNORM, row 0 = north
    uint normalTexture; // RG16_SNORM normal x, z; mipmapped, mirrored repeat
    uint width;
    uint height;
    float spacing;
    float minHeight;
    float heightScale;
    float snowLine;
    // Ground turns to rock from normal.y = y down to x.
    vec2 rockNormalY;
};

// What shapes the wind (wind.glsl): WindLand, WindCover and the sources.
// Must match GpuWindLand, GpuWindSource and GpuWindField in C++.
struct WindLandTexel {
    uint flowXX; // half floats: Txx, Txz
    uint flowZZ; // Tzz, height over the surroundings
    uint slope;
    uint open0, open4;
};
layout(buffer_reference, std430) readonly buffer WindLandBuffer {
    WindLandTexel texels[];
};
layout(buffer_reference, std430) readonly buffer WindCoverBuffer {
    uint air[];
};
struct WindSource {
    vec4 positionRadius;
    vec4 velocityOutward;
    vec4 swirl;
};
layout(buffer_reference, std430) readonly buffer WindFieldBuffer {
    vec2 landPeriod;
    vec2 coverOrigin;
    uint landSize; // 0: flat
    uint coverWidth, coverHeight; // 0: open ground
    float coverCell;
    WindLandBuffer land;
    WindCoverBuffer cover;
    uint sourceCount;
    uint pad0, pad1, pad2;
    WindSource sources[16];
};

// Must match GpuWind in C++; functions in wind.glsl. The weather's 10 m wind
// (direction it blows toward, xz), and how far its eddies have been carried
// (offset) and have aged (travel), in meters.
struct Wind {
    vec2 direction;
    float speed10m;
    float gustiness;
    vec2 offset;
    float travel;
    float time; // s, wrapping every kWindTimePeriod
    WindFieldBuffer field;
    float heating;
    float pad;
};
const float kWindTimePeriod = 1024.0;

// Must match GpuWeatherHistorySample in C++.
struct WeatherHistorySample {
    float travel;
    float coverage;
    float type;
    float precipitation;
};

layout(buffer_reference, std430) readonly buffer WeatherHistoryBuffer {
    WeatherHistorySample samples[];
};

// Must match GpuWeather in C++; lookup in weather.glsl. The current state;
// history oldest first, travel relative to the current travel (<= 0).
struct Weather {
    float coverage;
    float type;
    float precipitation;
    float frontLineUpwind;
    uint historyCount;
    uint pad0;
    WeatherHistoryBuffer history;
};

// Must match GpuClouds in C++; functions in clouds.glsl. Heights above sea
// level (m). The weather map covers mapSize m from mapOrigin (world xz of
// its corner). windOffset is the wind offset at the clouds' altitude modulo
// noisePeriod, which every cloud noise period divides; time is the weather
// noise's time coordinate modulo timePeriod. Periods in m; textures are
// bindless indices. The cloud shadow map (cloudShadow): orthographic along
// shadowForward (the light's travel), shadowSize m across (0 = off),
// the camera sits shadowCamera m from its center in (shadowRight, shadowUp).
// Clouds grown ahead of time (cloud_volume.glsl). Must match GpuCloudVolume.
struct CloudLevel {
    uint across;
    uint up;
    uint first;
    uint bricks;
    float cell;
    float cellUp;
};

layout(buffer_reference, std430) readonly buffer CloudVolumeBuffer {
    // In the texture table: the bricks, then the light grid.
    uint atlas;
    uint sunDepth;
    uint sunScattered;
    uint skyScattered;
    // Bricks along each side of the atlas.
    uint atlasX;
    uint atlasY;
    uint atlasZ;
    // The level the light grid is as fine as, and traced through.
    uint lightLevel;
    uint lightAcross;
    uint lightUp;
    float lightCell;
    float lightCellUp;
    // World height of the ground the clouds grew over; lowest and highest
    // cloud above it (m).
    float ground;
    float bottom;
    float top;
    float peak;
    // The wind the clouds move in, in the texture table: its cells, their size
    // and lowest floor (m), the speed (m/s) of 1 in the texture; seconds to the
    // series' next moment.
    uint wind;
    uint windAcross;
    uint windUp;
    float windCell;
    float windCellUp;
    float windFloor;
    float windPeak;
    float interval;
    // The clouds as they are now on the light grid, in the texture table.
    uint air;
    // How far clear air reaches around, there too.
    uint room;
    CloudLevel levels[5];
    uint index[];
};

// Grown clouds of one height, cut into tiles that ride with the wind; what lies on
// each, GrownCloudsBuffer.tiles says (cloud_cover.h).
struct CloudLayer {
    // Where the first tile's corner lies (world xz, m; moves with the wind).
    vec2 offset;
    // World heights that hold cloud (m).
    float bottom;
    float top;
    // Its skies' width, and how many corners of tiles 64 of it hold.
    float tileBlock;
    uint tiles;
    uint firstTile;
    uint spare;
    // Alike in all its skies: the finest cells (m), how many levels; the largest
    // extinction (1/m) of any, and the tallest cell of their light.
    float cell;
    float cellUp;
    float peak;
    float lightCellUp;
    // The way the wind blows there (xz).
    vec2 wind;
    uint levels;
    uint pad;
    // Its windows on the maps of cloud_shade.glsl, near and far: the corner (world
    // xz, m) and the texel it lies at, of all.
    vec2 shadeCorner[2];
    vec2 shadeBase[2];
};

// One series of grown clouds: the moment before now and the one after, how far
// (0-1) from one to the other (below 0: still), and the share of the light from
// above it keeps from the ground.
struct CloudSky {
    CloudVolumeBuffer volume;
    CloudVolumeBuffer next;
    float phase;
    float shade;
    uint pad0;
    uint pad1;
};

const int kMaxCloudLayers = 4;
const int kMaxCloudSkies = 12;

// Must match GpuGrownClouds in C++.
layout(buffer_reference, std430) readonly buffer GrownCloudsBuffer {
    CloudLayer layers[kMaxCloudLayers]; // the lowest first
    CloudSky skies[kMaxCloudSkies];
    uvec2 tiles[]; // CloudTile in cloud_cover.h
};

struct Clouds {
    float cumulusBottom;
    float cumulusTop;
    float stratusBottom;
    float stratusTop;
    vec2 mapOrigin;
    float mapSize;
    uint mapResolution;
    vec2 windOffset;
    float time;
    float timePeriod;
    float noisePeriod;
    float weatherCell;
    float baseNoisePeriod;
    float detailNoisePeriod;
    float curlNoisePeriod;
    uint weatherMap;
    uint baseNoise;
    uint detailNoise;
    uint curlNoise;
    uint skyCapture;
    vec2 windDisplacement;
    vec3 shadowRight;
    float shadowSize;
    vec3 shadowUp;
    uint shadowResolution;
    vec3 shadowForward;
    uint shadowMap;
    vec2 shadowCamera;
    float groundCoverage;
    float shadowStrength;
    // The grown clouds: how many layers (0 = none), the lowest first.
    uint grownLayers;
    uint eddyNoise; // cloud_noise.comp: turbulence finer than their grid
    GrownCloudsBuffer grown;
    float eddies; // times its strength
    float ground; // height (m) of the ground they grew over
    uint shade; // cloud_shade.glsl's near map in the texture table, then the far one
    float stride; // times the view march's steps in cloud
};

layout(buffer_reference, std430) readonly buffer TerrainShadowBuffer {
    vec2 texels[];
};

// Must match GpuNight. "The sun" everywhere else is the main light: at night
// the moon (MainLight in night.h). Light is relative to it.
struct Night {
    vec3 otherDirection;
    float moonRadius;
    vec3 other; // the other light's; 0: nothing to see of it
    float stars; // a lux of theirs; 0 by day
    vec3 moonDirection;
    float milkyWay;
    vec3 sunDirection;
    float turn;
    vec3 moonLuminance;
    uint moonIsMain;
    vec3 airglow;
    float pad;
    vec3 pole;
    float pad2;
};

// The path tracer's radiance cache (radiance_cache.glsl). Must match
// GpuRadianceCache.
struct RadianceCell {
    vec3 radiance;
    uint state; // samples behind it | frames without one << 16
};
layout(buffer_reference, std430) buffer RadianceKeys {
    uint keys[]; // 0: free
};
layout(buffer_reference, std430) buffer RadianceSums {
    uvec4 sums[]; // this frame's light, and how many samples
};
layout(buffer_reference, std430) buffer RadianceCells {
    RadianceCell cells[];
};
// What path_trace.frag leaves of a pixel's path for path_bounce.comp.
struct PathRay {
    vec3 origin; // to the camera
    uint direction; // packDirection; kNoPathRay: the path ended
    uvec2 through; // halves: what it carries (rgb), and PathConstants' cap
    uint spreadHaze; // halves: PathCone::spread, what the haze before it passes
    float depth; // of where it started, for the picture's (path_depth.frag)
};
const uint kNoPathRay = 0xffffffffu;
layout(buffer_reference, std430) buffer PathRayBuffer {
    PathRay rays[];
};
// The land near the eye (renderer_land.cpp).
struct LandVertex { // TileNet::Vertex
    float position[3];
    float height; // out of the smooth land
    uint cell; // where on the tile, in cells: -4 and 72 of them in 16 bits, east and north
};
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer LandVertices {
    LandVertex vertices[];
};
layout(buffer_reference, std430) readonly buffer LandIndices {
    uint indices[];
};
struct RockTexel { // must match RockTexel in rock.h
    uint colour;   // square roots of the linear reflectance, unorm8; last half its shade
    uint normal;
};
layout(buffer_reference, std430) readonly buffer RockTexels {
    RockTexel texels[];
};
// Blocks of 4 x 4 texels, eight numbers each (land_tile.comp): two colours as above, where between
// them each texel is (2 bits), least and most of its direction, octahedral around up (snorm8),
// where between those, least and most of its height, and where between those. Then three numbers
// for every corner of the triangles: the smooth land's altitude, the way out of it, their height.
// Then the greatest height of every 16 x 16 texels, of every 64 x 64, and of all.
const uint kTileTexels = 513u; // along a side
const uint kTileBlocks = 129u;
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer TileTexels {
    uint v[];
};
struct LandTile {    // must match GpuLandTile
    float corner[3]; // its place in the world
    float step;      // between texels as seen from above, m
    float drawn;     // how much longer they are on its slope
    float wearMetres;
    uint wearSize;
    uint material;
    TileTexels texels;
    RockTexels wear;
    LandVertices vertices;
    LandIndices indices;
};
layout(buffer_reference, std430) readonly buffer LandTiles {
    LandTile tiles[];
};
// A layer's scan: pairs of halves, red green, blue height; every level after the other.
layout(buffer_reference, std430, buffer_reference_align = 8) readonly buffer GroundTexels { uvec2 texels[]; };
layout(buffer_reference, std430) readonly buffer LandColours {
    uint colours[];
};
layout(buffer_reference, std430) readonly buffer LandBands {
    vec4 bands[];
};
// Two a kind of what stands on the land: tint, how much its brightness varies; grain, uneven, 0, 0.
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer StandTints { vec4 tints[]; };
layout(buffer_reference, std430) readonly buffer LandLook { // must match GpuLandLook
    LandColours colours;
    LandBands bands;
    uint width;
    uint height;
    float spacing;
    float bandBottom;
    float bandStep;
    uint bandCount;
    vec2 dip;
    StandTints stands;
    uvec2 wear; // RockTexels: the rock's scan, every level after the other
    uint wearSize;
    float wearMetres;
    uvec2 causes; // Uints, as LandMake's
    uvec2 kinds;  // Stands (stand_place.glsl)
    uint kindCount;
    float seen; // how far things are, times each kind's own
    uvec2 shapes; // StandMeshes
    float sway; // the wind's strength, for plants
    uint whole; // tiles cover all the land there is
    uint relief;
    float leafPixels; // blades and leaves thinner than so many pixels have the light of their tuft
    uvec2 fars; // FarShapes (path_tracing.glsl)
    uvec2 crumbs; // GroundTexels: what lies where nothing else does, for the dust on bare rock
    uint crumbSize;
    float crumbMetres;
    float crumbLow; // its hollows, and how much its grains stand over them, m
    float crumbSpread;
    float crumbMean[3];
    uint spare2;
    uvec2 wearHeights; // GroundTexels: the rock's scan again, with its heights
    uvec2 gusts;       // Gusts (stand_wind.glsl)
    float rockMean[3]; // colour of the rock over all its beds' tints
    uint spare3;
    LandColours fallen; // the rubble's colour, of the rock it broke from (GroundCover::fallenTexels())
    uvec2 cover;        // CoverTexels, as LandMake's
    uvec2 coverTints;
    uvec2 moves;        // Moves (tree_moves.glsl): how trees have moved since the last frame; 0: there are none
};
// What has left the land and moves by itself, by its place in the traced scene (renderer_loose.cpp).
struct LooseThing {
    vec4 now[3], before[3]; // from its own space to the world's, seen from the eye; this frame and the one before
    float soil;             // how much of what lay on it is left
    float pad[3];
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer LooseThings {
    uint first, count; // its records in the traced scene
    uint pad[2];
    LooseThing v[];
};
// RayHit.part of one: this in its lower half, its place in the upper.
const uint kLoosePart = 0xFFFFu;
struct RadianceCache {
    RadianceKeys keys;
    RadianceSums sums;
    RadianceCells cells;
    float angle; // a cell's width over its distance, at most
    uint on;
    PathRayBuffer rays;
    LandTiles ground;    // the land near the eye, tile by tile
    LandLook land;       // 0: none
    LooseThings loose;   // 0: nothing has left the land
};

layout(buffer_reference, std430) readonly buffer SceneBuffer {
    mat4 viewProjection;
    mat4 currentViewProjection; // without the jitter
    mat4 previousViewProjection;
    vec3 sunDirection;
    float mipBias;
    vec3 sunIlluminance;
    uint frameIndex;
    vec3 cameraPosition;
    float sunAngularRadius;
    vec3 previousCameraPosition;
    uint whiteNoise;
    uvec2 tlas;
    ExposureBuffer exposure;
    SkyIrradianceBuffer skyIrradiance;
    vec2 inverseResolution;
    VertexBuffer vertices;
    IndexBuffer indices;
    MeshBuffer meshes;
    InstanceBuffer instances;
    MaterialBuffer materials;
    AtmosphereParameters atmosphere;
    Terrain terrain;
    mat4 view; // without the jitter
    vec2 projectionScale;
    float nearPlane;
    // The terrain shadow-height map (renderer_terrain_shadow.cpp): whether it serves, its texels
    // (the height the terrain lets the sun through above, the distance to that occluder), the
    // window's origin (x, z), unit axes away from the sun and across it, texel metres, size
    // (square) and the penumbra's width per metre of the occluder's distance.
    uint terrainShadowMode;
    TerrainShadowBuffer terrainShadowTexels;
    vec2 terrainShadowOrigin;
    vec2 terrainShadowAlong;
    vec2 terrainShadowAcross;
    float terrainShadowTexel;
    uint terrainShadowSize;
    float terrainShadowPenumbra;
    // Its far window (same axes and penumbra); size 0: none.
    uint terrainShadowFarSize;
    TerrainShadowBuffer terrainShadowFarTexels;
    vec2 terrainShadowFarOrigin;
    float terrainShadowFarTexel;
    uint pad0;
    Wind wind;
    Wind previousWind;
    Weather weather;
    Clouds clouds;
    Night night;
    RadianceCache radiance;
};

// What a surface on the land says in place of a hand-placed instance's id. Must match C++.
const uint kStandInstance = 65535u;

// The GPU side of vertex_pack.h's unpackVertex; index includes the mesh's
// vertexOffset.
Vertex loadVertex(SceneBuffer scene, MeshInfo mesh, uint index) {
    uint base = index * 5u;
    VertexBuffer pool = scene.vertices;
    uint w0 = pool.words[base], w1 = pool.words[base + 1u], w2 = pool.words[base + 2u],
         w3 = pool.words[base + 3u], w4 = pool.words[base + 4u];
    Vertex v;
    vec3 halfExtent = vec3(mesh.halfExtentX, mesh.halfExtentY, mesh.halfExtentZ);
    v.position = mesh.boundsCenter +
                 halfExtent * vec3(unpackSnorm2x16(w0), unpackSnorm2x16(w1).x);
    v.alpha = unpackUnorm2x16(w1).y;
    v.normal = fromOctahedral(unpackSnorm2x16(w2));
    vec2 t = vec2(uvec2(w3, w3 >> 15) & 0x7FFFu) / 32767.0 * 2.0 - 1.0;
    v.tangent = vec4(fromOctahedral(t), (w3 >> 31) != 0u ? -1.0 : 1.0);
    vec2 uv = mesh.uvOffset + mesh.uvScale * unpackUnorm2x16(w4);
    v.uvX = uv.x;
    v.uvY = uv.y;
    return v;
}

// TLAS custom indices from here on are tiles of the land. Must match kLandBase in C++.
const uint kLandBase = 3u << 22;
// And from here on what stands on it: a kind times kStandMeshes, and its mesh. Must match C++.
const uint kStandBase = kLandBase + (1u << 14);
const uint kStandMeshes = 1u << 14;

// What a ray hit: the instance, its mesh, and the triangle's vertices (with
// the mesh's vertexOffset). `part` is 0 for a whole object.
struct HitTriangle {
    uint instance;
    uint part;
    uint mesh;
    uvec3 vertices;
};

HitTriangle hitTriangle(SceneBuffer scene, uint customIndex, uint geometry, uint primitive) {
    HitTriangle hit;
    if (customIndex >= kStandBase) {
        hit.instance = kStandInstance;
        hit.part = 0u;
        hit.mesh = (customIndex - kStandBase) % kStandMeshes;
        uint first = scene.meshes.meshes[hit.mesh].firstIndex + primitive * 3u;
        hit.vertices = uvec3(scene.indices.indices[first], scene.indices.indices[first + 1u],
                             scene.indices.indices[first + 2u]);
    } else {
        hit.instance = customIndex;
        hit.part = 0u;
        hit.mesh = scene.instances.instances[customIndex].meshIndex;
        uint first = scene.meshes.meshes[hit.mesh].firstIndex + primitive * 3u;
        hit.vertices = uvec3(scene.indices.indices[first], scene.indices.indices[first + 1u],
                             scene.indices.indices[first + 2u]);
    }
    hit.vertices += uint(scene.meshes.meshes[hit.mesh].vertexOffset);
    return hit;
}

// Curvature as a display warp: the world stays flat (lighting, shadow rays,
// the TLAS), but what the camera sees drops by d^2 / 2R below the camera's
// horizontal plane, so far ground sinks under the horizon and meets the
// spherical atmosphere. `relative` is relative to the camera it is seen from.
float curvatureDrop(SceneBuffer scene, vec3 relative) {
    return dot(relative.xz, relative.xz) / (2000.0 * scene.atmosphere.bottomRadius);
}

vec4 displayedPosition(SceneBuffer scene, vec3 relative) {
    return vec4(relative.x, relative.y - curvatureDrop(scene, relative), relative.z, 1.0);
}

// Per-pixel, per-frame noise: interleaved gradient (low discrepancy), or
// pcg3d white noise, which Ray Reconstruction wants (scene.whiteNoise).
float interleavedGradientNoise(vec2 pixel, uint frame) {
    pixel += 5.588238 * float(frame % 64u);
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

uvec3 pcg3d(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

// Shaders with their own push constants define
// MERIDIAN_CUSTOM_PUSH_CONSTANTS before including this file.
#ifndef MERIDIAN_CUSTOM_PUSH_CONSTANTS
layout(push_constant) uniform PushConstants {
    SceneBuffer scene;
    // Two numbers of the pass's own.
    uint drawList;
    float value;
} pc;
#endif

const float kShadowRayLength = 20000.0;

// The direction through a point of the sun's disk, from two uniform numbers
// in [0, 1) (radius, angle).
vec3 sunDiskDirection(SceneBuffer scene, float noiseRadius, float noiseAngle) {
    vec3 sun = scene.sunDirection;
    vec3 tangent = normalize(cross(abs(sun.y) < 0.99 ? vec3(0, 1, 0)
                                                      : vec3(1, 0, 0), sun));
    vec3 bitangent = cross(sun, tangent);
    float radius = tan(scene.sunAngularRadius) * sqrt(noiseRadius);
    float angle = 6.28318531 * noiseAngle;
    return normalize(sun + radius * (cos(angle) * tangent +
                                     sin(angle) * bitangent));
}

