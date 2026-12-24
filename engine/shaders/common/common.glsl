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
const uint kMaterialAlphaMask = 2u;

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

// Per render pixel, two uvec4 (debug_id.glsl writeDebugLight).
layout(buffer_reference, std430) buffer DebugLightBuffer {
    uvec4 pixels[];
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

// One per uploaded mesh. Its geometry lives in the shared vertex and index
// pools. Must match MeshInfo in C++.
const uint kDrawBuckets = 4u;
const uint kDrawBucketBlended = 4u;

struct MeshInfo {
    // Bounding sphere in model space, for culling.
    vec3 boundsCenter;
    float boundsRadius;
    uint firstIndex;
    uint indexCount;
    int vertexOffset;
    uint materialIndex;
    // Cluster draw list (see cluster_cull.comp); kDrawBucketBlended is drawn from
    // the CPU, sorted back to front.
    uint drawBucket;
    // Its cluster LOD hierarchy (none for blended meshes) and that
    // hierarchy's DAG levels (ClusterLevelBuffer).
    uint firstCluster;
    uint clusterCount;
    uint firstLevel;
    uint levelCount;
    // Half size of the bounding box (centred on boundsCenter).
    float halfExtentX;
    float halfExtentY;
    float halfExtentZ;
    // uv = uvOffset + uvScale * the vertex's unorm16 pair.
    vec2 uvOffset;
    vec2 uvScale;
    float uvPerMetre; // on average over its surface, at size 1
    float spare[3];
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

// Up to 128 triangles of one level of a mesh's LOD DAG, in mesh space.
// Must match ClusterInfo in C++ (see meridian::Cluster).
// Voxel clusters replace each other at this multiple of the LOD threshold
// (pixels per voxel edge at the switch to a coarser level): coverage-built
// foliage fills its crown's volume, so finer voxels cost the cube. The group
// where triangles give way to voxels keeps the threshold itself; the cut
// stays exact because the first voxel group's error is at least
// kVoxelPixels x its triangles' (cluster.cpp). Must match cluster.h (CPU
// reference: clusterThresholds).
const float kVoxelPixels = 2.0;

struct ClusterInfo {
    // Culling sphere.
    vec3 boundsCenter;
    float boundsRadius;
    // LOD spheres of the coarser replacement (error FLT_MAX if none) and of
    // the finer group this cluster replaces (error -1 for original geometry).
    vec3 selfCenter;
    float selfRadius;
    vec3 refinedCenter;
    float refinedRadius;
    float selfError;
    float refinedError;
    // Into ClusterVertexBuffer (mesh-local vertex indices) and
    // ClusterTriangleBuffer (three 8-bit cluster-local indices per uint).
    uint firstVertex;
    uint firstTriangle;
    uint vertexCount;
    uint triangleCount;
    // The mesh it belongs to: placed instances name only a prototype.
    uint mesh;
    // A voxel cluster's lattice edge (> 0; firstTriangle and triangleCount
    // are then its bricks, voxel_lod.glsl, vertexCount is 1 when the group
    // it replaces is triangles and firstVertex is its coverage seed,
    // voxel_bricks.comp); 0 for triangles, -1 for triangles
    // whose group voxel clusters replace.
    float voxelEdge;
};

layout(buffer_reference, std430) readonly buffer ClusterBuffer {
    ClusterInfo clusters[];
};

// A node of a BVH over one DAG level's cluster groups. Must match
// ClusterNodeInfo in C++ (see meridian::ClusterBvhNode). Leaves' children
// are clusters, inner nodes' children nodes.
struct ClusterNodeInfo {
    // Encloses the LOD spheres of every cluster below, with their largest
    // self error.
    vec3 lodCenter;
    float lodRadius;
    // Encloses the culling spheres of every cluster below.
    vec3 boundsCenter;
    float boundsRadius;
    float lodError;
    uint firstChild;
    uint childCount;
    uint leaf;
};

layout(buffer_reference, std430) readonly buffer ClusterNodeBuffer {
    ClusterNodeInfo nodes[];
};

// One DAG level of a mesh. Must match ClusterLevelGpu in C++ (see
// meridian::ClusterLevelInfo).
struct ClusterLevelGpu {
    uint rootNode;
    float minError;
    float maxError;
    float minGroupRadius;
};

layout(buffer_reference, std430) readonly buffer ClusterLevelBuffer {
    ClusterLevelGpu levels[];
};

layout(buffer_reference, std430) readonly buffer ClusterVertexBuffer {
    uint vertices[];
};

layout(buffer_reference, std430) readonly buffer ClusterTriangleBuffer {
    uint triangles[];
};

// Culled clusters, kDrawBuckets lists per culling phase of
// kMaxDrawnClusters entries each.
const uint kMaxDrawnClusters = 1u << 21;

// Entries are (instance id | terrain sun code << 24, cluster index); the code
// is 0 (shadowed) or 1 (lit) where cluster_cull.comp traced the terrain.
layout(buffer_reference, std430) buffer DrawListBuffer {
    uvec2 entries[];
};
const uint kTerrainSunPerFragment = 255u;

// One per hand-placed instance (id < kPlacedBase). Must match InstanceData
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

// One placed object (id >= kPlacedBase). Must match PlacedInstance in
// placement.h: rotation xy, then z | scale (half float) << 16, where
// rotation is a unit quaternion's x, y, z in snorm16 (w >= 0 rebuilt).
struct PlacedInstance {
    float positionX;
    float positionY;
    float positionZ;
    uint rotationXY;
    uint rotationZScale;
    uint prototype;
};

layout(buffer_reference, std430) buffer PlacedInstanceBuffer {
    PlacedInstance placed[];
};

// A 64 m placement cell (x/z bounds from its index in the grid): the height
// range of its instances' bounding spheres and its run of the placed table.
// Must match Cell in C++.
struct Cell {
    float minY;
    float maxY;
    uint firstInstance;
    uint instanceCount;
};

layout(buffer_reference, std430) buffer CellBuffer {
    Cell cells[];
};

// Must match kCellSize in placement.h.
const float kCellSize = 64.0;

// A placed prototype. Must match PrototypeInfo in C++: its meshes
// (PrototypeMeshBuffer from firstMesh; a ray hit's geometry index counts
// from there), their bounding sphere and BLAS and its draw distance (0:
// none).
struct PrototypeInfo {
    uint firstMesh;
    uint meshCount;
    // Its TLAS records' instance mask (gpu_types.h).
    uint tlasMask;
    // Base colour multiplier, RGB8 over 0..2 (unpackPrototypeTint).
    uint tint;
    vec3 boundsCenter;
    float boundsRadius;
    uvec2 blasAddress;
    uint plant; // its MovingPlant + 1; 0: it stands still
    float maxDrawDistance;
};

vec3 unpackPrototypeTint(uint tint) {
    return unpackUnorm4x8(tint).rgb * 2.0;
}

layout(buffer_reference, std430) readonly buffer PrototypeBuffer {
    PrototypeInfo prototypes[];
};

layout(buffer_reference, std430) readonly buffer PrototypeMeshBuffer {
    uint meshes[];
};

vec4 placedRotation(PlacedInstance instance) {
    vec3 xyz = vec3(unpackSnorm2x16(instance.rotationXY),
                    unpackSnorm2x16(instance.rotationZScale).x);
    float w = sqrt(max(0.0, 1.0 - dot(xyz, xyz)));
    return normalize(vec4(xyz, w));
}

float placedScale(PlacedInstance instance) {
    return unpackHalf2x16(instance.rotationZScale >> 16u).x;
}

vec3 rotateByQuaternion(vec4 q, vec3 v) {
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

mat4 placedTransform(PlacedInstance instance) {
    vec4 q = placedRotation(instance);
    float s = placedScale(instance);
    return mat4(vec4(rotateByQuaternion(q, vec3(s, 0.0, 0.0)), 0.0),
                vec4(rotateByQuaternion(q, vec3(0.0, s, 0.0)), 0.0),
                vec4(rotateByQuaternion(q, vec3(0.0, 0.0, s)), 0.0),
                vec4(instance.positionX, instance.positionY, instance.positionZ, 1.0));
}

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

// Must match GpuTerrainLayer in C++.
struct TerrainLayer {
    uint baseColor;
    uint normal;
    uint arm;
    uint height;
    float tileSize;
    float heightScale;
    // The camera position wrapped by the layer's period (renderer_frame.cpp).
    float offset[3];
    float occlusionStrength;
    float albedoScale[3];
};

layout(buffer_reference, std430) readonly buffer HeightPyramidBuffer {
    uint minMax[];
};

// Selected terrain nodes, (level, x, z) packed by terrain.glsl.
layout(buffer_reference, std430) buffer TerrainNodeBuffer {
    uvec2 nodes[];
};

// Must match GpuTerrain in C++.
struct Terrain {
    // Grouped by role (TerrainRole), rock last.
    TerrainLayer layers[16];
    // Per role: its first layer | variant count << 8.
    uint roles[9];
    uint layerCount;
    // A TerrainMaterial is set (procedural colors otherwise).
    uint enabled;
    float snowLine;
    // Bindless textures (material.glsl): the samples (R16_UNORM, row 0 =
    // north; height = minHeight + sample * heightScale) and the normal map
    // (RG16_SNORM normal x and z, mipmapped, mirrored-repeat sampler).
    uint heightTexture;
    uint normalTexture;
    // Min/max pyramid levels >= 1 (min | max << 16), level k starting at
    // pyramidOffsets[k].
    HeightPyramidBuffer pyramid;
    TerrainNodeBuffer nodes;
    uint pyramidOffsets[16];
    uint pyramidLevels;
    uint width;
    uint height;
    float spacing;
    float minHeight;
    float heightScale;
    // Level 0's LOD range (m); each level doubles it.
    float lodRange0;
    uint rootLevel;
    // The camera's x/z wrapped by the mix noise's period (renderer_frame.cpp).
    vec2 noiseOffset;
    // Ground turns to rock from normal.y = y down to x (kRockNormalY).
    vec2 rockNormalY;
    // The forest floor (surface.glsl forestDensity), when forestEnabled: the
    // forest layer's density per geo texel (bindless, linear clamp);
    // forestEnabled 2: the floor under closed canopy only.
    uint forestTexture;
    uint forestEnabled;
    // The sward (surface.glsl swardDensity), when swardEnabled: its
    // placement layer's density per geo texel (bindless, linear clamp).
    uint swardTexture;
    uint swardEnabled;
    // Multiplies the detail relief (terrain_detail.glsl); 0 = off.
    float detailScale;
    // TerrainMaterial::sward (surface.glsl applySward); depth 0 = off.
    float swardClumpSize;
    float swardDepth;
    float swardExtinction;
    float swardTransmission;
    float swardFullDistance;
    float swardColor[3];
    float swardCoverScale;
    float swardCanopy;
    float swardMottle;
    uint swardNearScale;
    float swardFarDistance;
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

#include "terrain_detail.glsl"
#include "placement.glsl"

// Streamed placement (renderer_placement.cpp): per streamed layer its
// (full density distance, draw distance), per ring instance its dither
// threshold | streamed layer << 16, and per streamed cell record its cell
// coordinates.
layout(buffer_reference, std430) readonly buffer StreamLayerBuffer {
    vec2 layers[];
};

layout(buffer_reference, std430) readonly buffer StreamThresholdBuffer {
    uint thresholds[];
};

layout(buffer_reference, std430) readonly buffer StreamCoordBuffer {
    ivec2 coords[];
};

const uint kShadowCascades = 8u;
// Cascades past this radius cast trees as far cells (shadow_cascades.h
// kFarCellCascadeRadius); the last one within it is 1280 m in both layouts.
const float kFarCellCascadeRadius = 1280.0;

// Must match GpuSunShadowCascade / GpuSunShadows in gpu_types.h. origin is
// the cascade's center relative to the camera; u, v span the map, d points
// away from the sun.
struct SunShadowCascade {
    vec3 origin;
    float halfSize;
    float texel;
    float depthNear;
    float depthFar;
    uint texture;
    float radius;
    uint valid;
};

struct SunShadows {
    SunShadowCascade cascades[kShadowCascades];
    vec3 u;
    vec3 v;
    vec3 d;
};

// Declared here, defined in farfield.glsl by the shaders that read it.
layout(buffer_reference) buffer FarFieldBuffer;
// Defined in gi.glsl.
layout(buffer_reference) buffer GiBuffer;

layout(buffer_reference, std430) readonly buffer TerrainShadowBuffer {
    vec2 texels[];
};

// The far shadow map: two 16-bit depths per word (far_forest.h).
layout(buffer_reference, std430) readonly buffer FarShadowTexelBuffer {
    uint words[];
};

// Plants that move in the wind (moving.glsl). Must match GpuMovingPart,
// GpuMovingPlant, GpuMovingGeometry and GpuMoving in C++.
struct MovingPart {
    vec3 pivot;
    uint parent;
    vec3 toLoad;
    uint axis;
    float compliance;
    float frequency;
    uvec2 blas;
    uint firstGeometry;
    uint pad0;
    uint pad1;
    uint pad2;
};
struct MovingPlant {
    uint firstPart; // the ground's; the moving ones follow
    uint partCount; // without the ground
    uint stem;      // the part that moves at any distance; 0: none
    uint pad;
};
layout(buffer_reference, std430) readonly buffer MovingPartBuffer {
    MovingPart parts[];
};
layout(buffer_reference, std430) readonly buffer MovingPlantBuffer {
    MovingPlant plants[];
};
// Per part and mesh in it (a part BLAS's geometries): the mesh and its first
// index in MovingBuffer::indices.
layout(buffer_reference, std430) readonly buffer MovingGeometryBuffer {
    uvec2 geometries[];
};
// Per part record of the TLAS: the placed instance and its part.
layout(buffer_reference, std430) buffer MovingRecordBuffer {
    uvec2 records[];
};
layout(buffer_reference, std430) readonly buffer MovingBuffer {
    MovingPartBuffer parts;
    MovingPlantBuffer plants;
    MovingGeometryBuffer geometries;
    IndexBuffer indices;
    MovingRecordBuffer records;
    float reach;    // plants this near move part by part (m)
    float strength; // of the wind speed
};

// Declared here, defined in voxel_lod.glsl.
layout(buffer_reference) buffer VoxelPoolBuffer;

layout(buffer_reference, std430) buffer VoxelInstanceBuffer {
    uvec2 entries[];
};

layout(buffer_reference, std430) readonly buffer VoxelCounterBuffer {
    uint counters[];
};

layout(buffer_reference, std430) buffer FarCellListBuffer {
    uint entries[];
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
    // All view matrices here leave out the camera translation: they take
    // positions relative to the camera (world - cameraPosition, or
    // previousCameraPosition for the previous ones), which stay precise
    // far from the origin.
    // Jittered for temporal anti-aliasing; used to rasterize.
    mat4 viewProjection;
    // Without jitter, this frame and last frame; used for motion vectors.
    mat4 currentViewProjection;
    mat4 previousViewProjection;
    vec3 sunDirection;
    // Added to material texture LODs (textureMipBias: sharper when the
    // render size is below the display size).
    float mipBias;
    vec3 sunIlluminance;
    uint frameIndex;
    vec3 cameraPosition;
    float sunAngularRadius;
    vec3 previousCameraPosition;
    // 1: the sun sample uses a per-pixel, per-frame hash (Ray Reconstruction
    // needs uncorrelated noise); 0: interleaved gradient noise.
    uint whiteNoise;
    // Device address of the scene's top-level acceleration structure.
    uvec2 tlas;
    // Written by last frame's exposure pass; the scene is shaded with it
    // ("pre-exposure") so the HDR target holds display-range values.
    ExposureBuffer exposure;
    SkyIrradianceBuffer skyIrradiance;
    vec2 inverseResolution;
    // Shared geometry pools and the GPU scene tables.
    VertexBuffer vertices;
    IndexBuffer indices;
    MeshBuffer meshes;
    InstanceBuffer instances;
    MaterialBuffer materials;
    uint instanceCount;
    uint pad1;
    // Camera-relative planes (xyz normal, w distance), inside where >= 0.
    vec4 frustumPlanes[6];
    AtmosphereParameters atmosphere;
    Terrain terrain;
    // For occlusion culling: unjittered view (this frame's and last frame's,
    // which made the pyramid phase 0 tests against) and the projection's
    // x/y scale and near plane.
    mat4 view;
    mat4 previousView;
    vec2 projectionScale;
    float nearPlane;
    // LOD selection: the largest allowed simplification error on screen.
    float lodErrorPixels;
    ClusterBuffer clusters;
    ClusterVertexBuffer clusterVertices;
    ClusterTriangleBuffer clusterTriangles;
    DrawListBuffer drawLists;
    // Placement (setPlacement): the placed table and the cells, row-major
    // from the north-west; cell (cellGrid.x + column, cellGrid.y + row)
    // spans [cell, cell + 1) * 64 m.
    PlacedInstanceBuffer placedInstances;
    CellBuffer cells;
    ivec2 cellGrid;
    uvec2 cellGridSize;
    PrototypeBuffer prototypes;
    PrototypeMeshBuffer prototypeMeshes;
    // Static placed instances (ids kPlacedBase + [0, placedCount)); the
    // streamed ring follows them.
    uint placedCount;
    // Cells: the largest layer draw distance (0: some layer has none) and
    // how far instances' bounds reach past their cell horizontally.
    float cellDrawDistance;
    float cellMargin;
    // Whether farField is set: cells past the far switch draw their voxels.
    uint farFieldEnabled;
    // The ring's instances and the streamed cell records (which follow the
    // grid's cells in `cells`). Visibility: ids (static + ring), then the
    // grid cells and the streamed records.
    uint ringCount;
    uint streamRecordCount;
    // Effects: extra mip bias of the alpha cut-out test (mesh.frag DEPTH_ONLY).
    float cutoutMipBias;
    // Effects: the GI probes' canopy clumping index (gi_probes.comp).
    float giCanopyClumping;
    StreamLayerBuffer streamLayers;
    StreamThresholdBuffer streamThresholds;
    StreamCoordBuffer streamCoords;
    ClusterNodeBuffer clusterNodes;
    ClusterLevelBuffer clusterLevels;
    // Effects (renderer.h): parallax depth multiplier (0 = off), parallax
    // self-shadow on/off, micro shadow strength, contact shadow length multiplier.
    float parallaxDepthScale;
    float parallaxSelfShadow;
    float microShadowStrength;
    float contactLengthScale;
    // The global wind, this frame's and last frame's (for motion vectors).
    Wind wind;
    Wind previousWind;
    Weather weather;
    Clouds clouds;
    // The far field (farfield.glsl) and the far cells the cell cull appends
    // for voxel.mesh: cell | level << 30, one entry per cell.
    FarFieldBuffer farField;
    FarCellListBuffer farCellList;
    // Whether receivers beyond kFarShadowDistance (lighting.glsl) trace the
    // far field instead of the TLAS's far-field trees.
    uint voxelFarShadows;
    // GI (gi.glsl): 0 off, 1 probes.
    uint giMode;
    GiBuffer gi;
    // The far shadow map receivers read (must match SceneData): texels, the
    // frame (axes, minima, texel and depth in m, size), whether it serves.
    FarShadowTexelBuffer farShadowTexels;
    float farShadowU[3];
    float farShadowV[3];
    float farShadowD[3];
    float farShadowMinU, farShadowMinV, farShadowMinD;
    float farShadowTexel, farShadowDepth;
    uint farShadowWidth, farShadowHeight;
    uint farShadowMode;
    // Renderer::setFoliageRoughnessFloor (cluster_shading.glsl, voxel_shading.glsl).
    float foliageRoughnessFloor;
    // Raster sun shadows (SceneData in gpu_types.h).
    uint shadowView;
    float orthoPixelsPerMeter;
    uint shadowMode;
    float shadowDrawMargin;
    SunShadows sunShadows;
    // The voxel pools, the voxel lists (per phase, entries (instance, voxel
    // cluster), then bricks, then voxels) and the DrawCounters
    // (voxel_instance.mesh's counts); voxelLod: voxel clusters replace
    // triangles (0: triangles everywhere, 1: on; voxelLodAt).
    VoxelPoolBuffer voxelPools;
    VoxelInstanceBuffer voxelInstances;
    VoxelCounterBuffer drawCounters;
    uint voxelLod;
    // The terrain shadow-height map (terrain_shadow.comp; must match
    // SceneData): whether it serves, texels (height, occluder distance), the
    // window's origin (x, z), axes away from the sun and across it, texel
    // meters, size, the penumbra width per meter of occluder distance.
    uint terrainShadowMode;
    TerrainShadowBuffer terrainShadowTexels;
    vec2 terrainShadowOrigin;
    vec2 terrainShadowAlong;
    vec2 terrainShadowAcross;
    float terrainShadowTexel;
    uint terrainShadowSize;
    float terrainShadowPenumbra;
    // 1 in the coarsest cascade's copy: trees cast as far cells.
    uint shadowFarCells;
    // Debug only (debug_id.glsl): solo/hide (mode << 30 | target id) and
    // the per-pixel light split; 0 and null unless a debug view, the report
    // or a filter is on.
    uint debugFilter;
    uint debugLightStride;
    DebugLightBuffer debugLight;
    // The main view keeps the triangles of instances within this many
    // meters (voxelLodAt; 0: voxels wherever the LOD cut picks them).
    float voxelNear;
    // The main view's voxel coverage rule, jitter phase and phases per
    // cycle (voxel_lod.glsl voxelDrawsWhole).
    uint voxelCoverage;
    // Renderer::setFoliageSpecularAa (lighting.glsl specularAaRoughness).
    uint foliageSpecularAa;
    // Renderer::setLeafLight (lighting.glsl setLeafLight).
    uint leafLight;
    uint pad6;
    // Renderer::setCrownFill (lighting.glsl addCrownFill).
    uint crownFill;
    float voxelSelfShadow;
    // Renderer::setCascadeBlend: the share of each cascade's radius over
    // which it fades into the next (lighting.glsl cascadeVisibility).
    float cascadeBlend;
    // The far window of the shadow-height map (same axes and penumbra):
    // texels, origin, texel meters, size.
    TerrainShadowBuffer terrainShadowFarTexels;
    vec2 terrainShadowFarOrigin;
    float terrainShadowFarTexel;
    uint terrainShadowFarSize;
    // GiMode::Hybrid: last frame's near field in textures[] (and + 1).
    uint nearField;
    float shadowCasterRadius;
    // Renderer::setVoxelFine (voxelPixelsAt; 0: kVoxelPixels everywhere).
    float voxelFine;
    // Renderer::setVoxelLeafAmbient (voxel_shading.glsl): 1 takes leaf
    // voxels' canopy term from the crown ellipsoid near the switch.
    uint voxelLeafAmbient;
    // Renderer::setSkyReflection (lighting.glsl addAmbientLight).
    uint skyReflection;
    // Renderer::setShadeLight.
    uint shadeLight;
    // Effects::farMatte (voxel_shading.glsl voxelFarMatte).
    uint farMatte;
    // Effects::groundCanopy (gi_probes.comp).
    uint groundCanopy;
    MovingBuffer moving; // set while plants move in the TLAS
    Night night;
    RadianceCache radiance;
};

// Raster shadow cascades (lighting.glsl cascadeCoords, cascadeFiltered): the
// normal offset in texels, and the 3x3 tent's half width in texels.
const float kShadowNormalOffset = 1.5;
const float kShadowTentHalfWidth = 1.5;

bool isLeafMesh(SceneBuffer scene, MeshInfo mesh) {
    return scene.materials.materials[mesh.materialIndex].diffuseTransmission > 0.0;
}

// Largest axis scale of a transform: a conservative bound under
// non-uniform scale.
float maxScale(mat4 transform) {
    mat3 m = mat3(transform);
    return sqrt(max(dot(m[0], m[0]), max(dot(m[1], m[1]), dot(m[2], m[2]))));
}

// One instance id space for culling, draw lists, visibility and the TLAS
// custom index: ids below kPlacedBase index InstanceBuffer, ids from it the
// placed table. Must match kPlacedBase in C++.
const uint kPlacedBase = 65536u;
// The forest patches' instance (cell_cull.comp): identity, the patch
// clusters sit on the world lattice. The last id below the placed table;
// hand-placed instances stop before it. Must match kPatchInstance in C++.
const uint kPatchInstance = kPlacedBase - 1u;

struct LoadedInstance {
    mat4 transform;
    // maxScale(transform).
    float scale;
    // A mesh index, or a prototype index when placed.
    uint meshOrPrototype;
    bool placed;
    // Streamed instances: the shrink factor (streamFade), 1 otherwise.
    float fade;
};

// A streamed instance (a ring id) thins out with distance and shrinks to
// nothing before it is dropped (streamFade), and sits on the displayed
// terrain: the raster terrain adds detail noise near the camera, which
// short plants would sink under. Every user of loadInstance sees the same
// scale and position, so culling, drawing and motion vectors agree.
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

void applyStreaming(SceneBuffer scene, uint ring, inout LoadedInstance loaded) {
    uint tag = scene.streamThresholds.thresholds[ring];
    vec2 layer = scene.streamLayers.layers[tag >> 16u];
    vec3 position = loaded.transform[3].xyz;
    float distanceToCamera = length(position - scene.cameraPosition);
    float keep = streamKeepFraction(distanceToCamera, layer.x, layer.y);
    float factor = streamFade(keep, float(tag & 0xFFFFu) / 65536.0);
    loaded.transform[0].xyz *= factor;
    loaded.transform[1].xyz *= factor;
    loaded.transform[2].xyz *= factor;
    loaded.scale *= factor;
    loaded.fade = factor;
    float weight = factor > 0.0 ? terrainDetailWeight(scene.terrain, distanceToCamera) : 0.0;
    if (weight > 0.0) {
        loaded.transform[3].y += weight * terrainDetail(position.xz).x;
    }
}

LoadedInstance loadInstance(SceneBuffer scene, uint id) {
    LoadedInstance loaded;
    if (id >= kPlacedBase) {
        uint index = id - kPlacedBase;
        PlacedInstance placed = scene.placedInstances.placed[index];
        loaded.transform = placedTransform(placed);
        loaded.scale = placedScale(placed);
        loaded.meshOrPrototype = placed.prototype;
        loaded.placed = true;
        loaded.fade = 1.0;
        if (index >= scene.placedCount) {
            applyStreaming(scene, index - scene.placedCount, loaded);
        }
        return loaded;
    }
    if (id == kPatchInstance) {
        loaded.transform = mat4(1.0);
        loaded.scale = 1.0;
        loaded.meshOrPrototype = 0u;
        loaded.placed = false;
        loaded.fade = 1.0;
        return loaded;
    }
    InstanceData instance = scene.instances.instances[id];
    loaded.transform = instance.transform;
    loaded.scale = maxScale(instance.transform);
    loaded.meshOrPrototype = instance.meshIndex;
    loaded.placed = false;
    loaded.fade = 1.0;
    return loaded;
}

// Whether voxel clusters may replace an instance's triangles in this view:
// the main view keeps the triangles of instances within voxelNear, the
// cascades keep their voxel casters (CPU reference: meridian::voxelsAt).
// Pixels per voxel edge where an instance's voxel levels give way to
// coarser ones (CPU reference: voxelPixelsAt): kVoxelPixels, or in the main
// view with voxelFine M, 1 within M of the camera rising to kVoxelPixels at
// 2M. Uniform over an instance, so its cut still covers it once; at 1 its
// first voxel level draws (at kVoxelPixels the level after it does).
float voxelPixelsAt(SceneBuffer scene, vec3 instanceOrigin) {
    if (scene.voxelFine <= 0.0 || scene.shadowView != 0u) {
        return kVoxelPixels;
    }
    return clamp(distance(instanceOrigin, scene.cameraPosition) / scene.voxelFine, 1.0,
                 kVoxelPixels);
}

bool voxelLodAt(SceneBuffer scene, vec3 instanceOrigin) {
    return scene.voxelLod != 0u &&
           (scene.shadowView != 0u ||
            distance(instanceOrigin, scene.cameraPosition) > scene.voxelNear);
}

// The mesh of an instance's BLAS geometry (a ray hit's geometry index):
// hand-placed instances have one mesh, placed ones their prototype's.
uint instanceMesh(SceneBuffer scene, uint id, uint geometry) {
    if (id < kPlacedBase) {
        return scene.instances.instances[id].meshIndex;
    }
    uint prototype = scene.placedInstances.placed[id - kPlacedBase].prototype;
    return scene.prototypeMeshes.meshes[scene.prototypes.prototypes[prototype].firstMesh +
                                        geometry];
}

// TLAS custom indices from here on are records of moving parts.
// Must match kMovingBase in C++.
const uint kMovingBase = 1u << 23;
// From here on, tiles of the land. Must match kLandBase in C++.
const uint kLandBase = kMovingBase + (1u << 22);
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
        hit.instance = kPatchInstance;
        hit.part = 0u;
        hit.mesh = (customIndex - kStandBase) % kStandMeshes;
        uint first = scene.meshes.meshes[hit.mesh].firstIndex + primitive * 3u;
        hit.vertices = uvec3(scene.indices.indices[first], scene.indices.indices[first + 1u],
                             scene.indices.indices[first + 2u]);
    } else if (customIndex >= kMovingBase) {
        MovingBuffer moving = scene.moving;
        uvec2 record = moving.records.records[customIndex - kMovingBase];
        hit.instance = kPlacedBase + record.x;
        hit.part = record.y;
        PrototypeInfo prototype =
            scene.prototypes.prototypes[scene.placedInstances.placed[record.x].prototype];
        MovingPlant plant = moving.plants.plants[prototype.plant - 1u];
        uvec2 entry = moving.geometries.geometries
                          [moving.parts.parts[plant.firstPart + record.y].firstGeometry + geometry];
        hit.mesh = entry.x;
        uint first = entry.y + primitive * 3u;
        hit.vertices = uvec3(moving.indices.indices[first], moving.indices.indices[first + 1u],
                             moving.indices.indices[first + 2u]);
    } else {
        hit.instance = customIndex;
        hit.part = 0u;
        hit.mesh = instanceMesh(scene, customIndex, geometry);
        uint first = scene.meshes.meshes[hit.mesh].firstIndex + primitive * 3u;
        hit.vertices = uvec3(scene.indices.indices[first], scene.indices.indices[first + 1u],
                             scene.indices.indices[first + 2u]);
    }
    hit.vertices += uint(scene.meshes.meshes[hit.mesh].vertexOffset);
    return hit;
}

// Curvature as a display warp: the world stays flat (lighting, shadow rays,
// the TLAS), but rasterized positions drop by d^2 / 2R below the camera's
// horizontal plane, so far ground sinks under the horizon and meets the
// spherical atmosphere. `relative` is relative to the camera it is seen from.
float curvatureDrop(SceneBuffer scene, vec3 relative) {
    if (scene.shadowView != 0u) {
        return 0.0;
    }
    return dot(relative.xz, relative.xz) / (2000.0 * scene.atmosphere.bottomRadius);
}

vec4 displayedPosition(SceneBuffer scene, vec3 relative) {
    return vec4(relative.x, relative.y - curvatureDrop(scene, relative), relative.z, 1.0);
}

// Whether a box relative to the camera, as displayed under the curvature
// warp, touches the view frustum: the drop is smallest at the box's nearest
// point and largest at its farthest corner.
bool displayedBoxInFrustum(SceneBuffer scene, vec3 lo, vec3 hi) {
    vec2 nearest = max(max(lo.xz, -hi.xz), vec2(0.0));
    vec2 farthest = max(abs(lo.xz), abs(hi.xz));
    lo.y -= curvatureDrop(scene, vec3(farthest.x, 0.0, farthest.y));
    hi.y -= curvatureDrop(scene, vec3(nearest.x, 0.0, nearest.y));
    for (int i = 0; i < 6; ++i) {
        vec4 plane = scene.frustumPlanes[i];
        vec3 farthestAlong = mix(lo, hi, greaterThanEqual(plane.xyz, vec3(0.0)));
        if (dot(plane.xyz, farthestAlong) + plane.w < 0.0) {
            return false;
        }
    }
    return true;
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

// Shaders with their own push constants (cull.comp) define
// MERIDIAN_CUSTOM_PUSH_CONSTANTS before including this file.
#ifndef MERIDIAN_CUSTOM_PUSH_CONSTANTS
layout(push_constant) uniform PushConstants {
    SceneBuffer scene;
    // The cluster draw list mesh.mesh draws.
    uint drawList;
    // A pass's own value (PushConstants::value).
    float value;
} pc;
#endif

// Sun shadow rays (lighting.glsl, cluster_cull.comp's per-cluster terrain
// march).
const float kShadowRayBias = 0.05;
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

// Picks a direction inside the sun's disk. One ray per pixel per frame;
// accumulated over frames this gives penumbrae that widen with distance from
// the occluder, like real sun shadows.
vec3 sampleSunDirection(SceneBuffer scene, vec2 pixel) {
    if (scene.whiteNoise != 0u) {
        uvec3 h = pcg3d(uvec3(uvec2(pixel), scene.frameIndex));
        return sunDiskDirection(scene, float(h.x >> 8u) * (1.0 / 16777216.0),
                                float(h.y >> 8u) * (1.0 / 16777216.0));
    }
    return sunDiskDirection(scene, interleavedGradientNoise(pixel, scene.frameIndex),
                            interleavedGradientNoise(pixel + vec2(17.0, 31.0),
                                                     scene.frameIndex));
}
