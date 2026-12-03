// The far field at load (setPlacement): each far-field prototype's 1 m
// template comes from its meshes' far voxels (the cluster build voxelized
// them, ClusterLod::farBricks; farBakeGridFromVoxels), filtered on the CPU
// to the three levels (filterFarTemplate). farfield_splat.comp then
// splats the placed table level by level: occupancy (read back; the CPU
// allocates the brick columns), fixed-point accumulation into transient
// buffers, pack. Debug builds compare sample cells with the CPU replica
// (splatFarField) and print a hash of the result.
#include "renderer_impl.h"

#include <meridian/far_forest/far_forest.h>
#include <meridian/far_forest/forest_patch.h>
#include <meridian/placement/placement.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>

namespace meridian {
namespace {

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
constexpr double kMiB = 1.0 / (1 << 20);
// Column bases count from this far below the heightfield's minimum: a
// tree's lowest voxels can reach below its origin by half a voxel (8 m at
// L2) plus its sink depth.
constexpr float kFarBaseMargin = 32.0f;
// A splat slice's accumulators stay within this many bytes.
// 256 MiB, not 1 GiB: the splat's transient buffers set the startup memory
// peak, and more slices cost little (decisions.md "Cull list caps from measured
// need").
constexpr VkDeviceSize kFarSliceBytes = VkDeviceSize{1} << 28;
constexpr uint64_t kFarSliceBricks =
    kFarSliceBytes / (kBrickVoxels * kFarChannels * sizeof(uint32_t));

// Dispatch dimensions for `groups` workgroups (x at most 65535).
std::array<uint32_t, 2> groups2d(uint64_t groups) {
  const auto x = static_cast<uint32_t>(std::clamp<uint64_t>(groups, 1, 65535));
  return {x, static_cast<uint32_t>((groups + x - 1) / x)};
}

// Debug: sample cells of the GPU splat against splatFarField over the cells
// within `ring` of each (every instance that can reach it): columns
// exactly; voxels within a code step (GPU log2 and division round
// differently) or 16 fixed-point units, and where well resolved, normals
// within 3 degrees and palette colors within 0.05: a voxel's mean
// albedo can sit halfway between two entries (a textured and a flat
// green differ by 0.03), and the GPU's division rounds it to either.
// cos 3 degrees: about 2 octahedral steps where the encoding is coarsest.
constexpr float kNormalTolerance = 0.99863f;
void checkFarField(const FarFieldGrid &grid, uint32_t ring,
                   const std::vector<FarTemplates> &templates, const std::vector<Vec3> &palette,
                   const std::array<float, kFarLevels> &scales,
                   const std::array<std::vector<BrickColumn>, kFarLevels> &columns,
                   const std::array<const uint32_t *, kFarLevels> &voxels,
                   const PlacedInstance *instances, const Cell *cells,
                   const std::vector<FarCell> &farCells) {
  const uint32_t cellCount = grid.cellsX * grid.cellsZ;
  std::vector<uint32_t> samples = {0};
  for (uint32_t s = 0; s < 1u << 16 && samples.size() < 9; ++s) {
    const uint32_t cell = placementHash(s, 0x6661, 0) % cellCount;
    if (farCells[cell].treeCount > 0) {
      samples.push_back(cell);
    }
  }
  uint32_t compared = 0, occupied = 0, mismatches = 0;
  for (uint32_t cell : samples) {
    const uint32_t cx = cell % grid.cellsX, cz = cell / grid.cellsX;
    const uint32_t x0 = cx >= ring ? cx - ring : 0, z0 = cz >= ring ? cz - ring : 0;
    const uint32_t x1 = std::min(cx + ring, grid.cellsX - 1);
    const uint32_t z1 = std::min(cz + ring, grid.cellsZ - 1);
    const FarFieldGrid window{grid.originX + x0 * kCellSize, grid.originZ + z0 * kCellSize,
                              grid.heightBase, x1 - x0 + 1, z1 - z0 + 1};
    std::vector<DecodedInstance> decoded;
    for (uint32_t z = z0; z <= z1; ++z) {
      for (uint32_t x = x0; x <= x1; ++x) {
        const Cell &c = cells[z * grid.cellsX + x];
        for (uint32_t i = c.firstInstance; i < c.firstInstance + c.instanceCount; ++i) {
          decoded.push_back(decodePlacedInstance(instances[i]));
        }
      }
    }
    const FarFieldCpu cpu = splatFarField(window, templates, palette, decoded, scales);
    const auto report = [&](uint32_t level, const char *what) {
      if (mismatches++ == 0) {
        std::printf("far field check: first mismatch at cell (%u, %u), level %u: %s\n", cx, cz,
                    level, what);
      }
    };
    for (uint32_t level = 0; level < kFarLevels; ++level) {
      const uint32_t n = farColumnsPerCell(level);
      for (uint32_t lz = 0; lz < n; ++lz) {
        for (uint32_t lx = 0; lx < n; ++lx) {
          const BrickColumn &g =
              columns[level][farColumnIndex(grid.cellsX, level, cx * n + lx, cz * n + lz)];
          const BrickColumn &c = cpu.columns[level][farColumnIndex(
              window.cellsX, level, (cx - x0) * n + lx, (cz - z0) * n + lz)];
          if (g.heightAndCount != c.heightAndCount) {
            report(level, "column");
            continue;
          }
          for (uint32_t i = 0; i < columnBrickCount(g) * kBrickVoxels; ++i) {
            const uint32_t a =
                farBrickVoxel(voxels[level], g.firstBrick + i / kBrickVoxels, i % kBrickVoxels);
            const uint32_t b = farBrickVoxel(cpu.voxels[level].data(),
                                             c.firstBrick + i / kBrickVoxels, i % kBrickVoxels);
            const auto byte = [](uint32_t v, uint32_t k) {
              return static_cast<int32_t>((v >> (8 * k)) & 0xFF);
            };
            ++compared;
            occupied += a != 0 ? 1 : 0;
            // Each deposit may round one fixed-point unit apart (GPU
            // normalize and cross differ in the last bit), so voxels within
            // 64 units of empty compare by extinction only.
            const Voxel va = unpackVoxel(a), vb = unpackVoxel(b);
            const float unit = 1.0f / scales[level];
            // Code 0 holds everything under the smallest code's extinction
            // (2^-10, packVoxel), so near that floor a rounding a unit apart
            // can drop one side to 0: compare both clamped to the floor.
            constexpr float kExtinctionFloor = 0x1p-10f;
            bool same = std::abs(byte(a, 0) - byte(b, 0)) <= 1 ||
                        std::abs(std::max(va.extinction, kExtinctionFloor) -
                                 std::max(vb.extinction, kExtinctionFloor)) <= 16.0f * unit;
            if (vb.extinction > 64.0f * unit) {
              const Vec3 albedo = palette[va.albedoIndex] - palette[vb.albedoIndex];
              // Normals by angle, not by octahedral byte: across the fold
              // (z < 0) one normal has several encodings bytes apart.
              same = same && dot(va.normal, vb.normal) >= kNormalTolerance &&
                     dot(albedo, albedo) < 2.5e-3f;
            }
            if (!same) {
              if (mismatches == 0) {
                const Vec3 ca = palette[va.albedoIndex], cb = palette[vb.albedoIndex];
                std::printf("far field check: GPU voxel extinction %.6g normal (%.4f %.4f %.4f) "
                            "albedo %u (%.4f %.4f %.4f), CPU %.6g (%.4f %.4f %.4f) %u (%.4f %.4f "
                            "%.4f), unit %.6g\n",
                            va.extinction, va.normal.x, va.normal.y, va.normal.z,
                            va.albedoIndex, ca.x, ca.y, ca.z, vb.extinction, vb.normal.x,
                            vb.normal.y, vb.normal.z, vb.albedoIndex, cb.x, cb.y, cb.z, unit);
              }
              report(level, "voxel");
            }
          }
        }
      }
    }
  }
  std::printf("far field check: %zu cells, %u voxels (%u occupied) compared "
              "with the CPU "
              "replica, %u mismatches\n",
              samples.size(), compared, occupied, mismatches);
  if (mismatches > 0) {
    throw std::runtime_error("GPU far field differs from the CPU replica");
  }
}

// Debug: sample shadow-like rays for the GPU farFieldTransmittance vs
// farFieldTransmittanceCpu check. Per ray: origin + start distance,
// direction + max distance. They start inside sample cells' canopy and leave
// at elevations from grazing to steep, or come down into it from above.
std::vector<std::array<float, 8>> farCheckRays(const FarFieldGrid &grid,
                                               const std::vector<FarCell> &farCells) {
  const uint32_t cellCount = grid.cellsX * grid.cellsZ;
  constexpr float kElevations[] = {0.035f, 0.09f, 0.21f, 0.52f, -0.05f};
  std::vector<std::array<float, 8>> rays;
  for (uint32_t s = 0; s < 1u << 20 && rays.size() < 256; ++s) {
    const uint32_t cell = placementHash(s, 0x7261, 0) % cellCount;
    if (farCells[cell].treeCount == 0) {
      continue;
    }
    const FarCell &far = farCells[cell];
    const float elevation = kElevations[rays.size() % std::size(kElevations)];
    const float azimuth =
        static_cast<float>(placementHash(s, 0x7261, 1) % 4096) * (6.2831853f / 4096.0f);
    const Vec3 direction{std::cos(elevation) * std::cos(azimuth), std::sin(elevation),
                         std::cos(elevation) * std::sin(azimuth)};
    Vec3 origin{grid.originX + (static_cast<float>(cell % grid.cellsX) + 0.5f) * kCellSize,
                far.bottom + 0.3f * (far.top - far.bottom),
                grid.originZ + (static_cast<float>(cell / grid.cellsX) + 0.5f) * kCellSize};
    if (elevation < 0.0f) {
      // From 2 km back along the ray, so it enters the canopy from above.
      origin = origin - direction * 2000.0f;
    }
    const float start = rays.size() % 2 == 0 ? 0.0f : 4.0f;
    rays.push_back({origin.x, origin.y, origin.z, start, direction.x, direction.y, direction.z,
                    elevation < 0.0f ? 2500.0f : 20000.0f});
  }
  return rays;
}

} // namespace

void Renderer::Impl::destroyFarField() {
  for (uint32_t level = 0; level < kFarLevels; ++level) {
    destroyBuffer(farColumns[level]);
    destroyBuffer(farVoxels[level]);
  }
  for (Buffer *buffer :
       {&farCells, &farPyramid, &farPalette, &farFieldInfo, &farCellList, &patchCells}) {
    destroyBuffer(*buffer);
  }
  destroyFarShadow();
}

// After the early clusters, so the terrain and near geometry reject hidden
// far cells by early depth testing.
void Renderer::Impl::drawFarField(VkCommandBuffer cmd) {
  if (farFieldInfo.buffer == VK_NULL_HANDLE) {
    return;
  }
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, voxelPipeline);
  vkCmdSetCullMode(cmd, VK_CULL_MODE_BACK_BIT);
  dispatch.cmdDrawMeshTasksIndirectEXT(cmd, drawCounters.buffer, offsetof(DrawCounters, farTasks),
                                       1, sizeof(DrawCounters::farTasks));
}

void Renderer::Impl::buildFarField(std::span<const Prototype> prototypes,
                                   std::span<const PlacementLayer> layers,
                                   const std::vector<uint32_t> &offsets) {
  destroyFarField();
  std::vector<uint8_t> far(prototypes.size(), 0);
  float scaleMin = std::numeric_limits<float>::max(), scaleMax = 0.0f;
  uint32_t pointsPerCell = 0;
  for (const PlacementLayer &layer : layers) {
    if (layer.farField) {
      for (const auto &[prototype, weight] : layer.prototypes) {
        far[prototype] = 1;
      }
      scaleMin = std::min(scaleMin, layer.scaleMin);
      scaleMax = std::max(scaleMax, layer.scaleMax);
      pointsPerCell += ditherPointCount(layer.footprint);
    }
  }
  if (pointsPerCell == 0) {
    return;
  }
  VkDevice dev = device.device;
  const auto loadStart = Clock::now();

  // ------------------------------------------------------------ Templates

  // Each far prototype's 1 m template from its meshes' far voxels (the
  // cluster build voxelized them; slot = mesh, up to kFarSlots, the rest
  // share the last slot), one palette entry per slot.
  constexpr uint32_t kFarSlots = 8;
  std::vector<FarTemplates> templates(prototypes.size());
  std::vector<FarSlotColor> colors;
  std::vector<float> transmissionFactors;
  std::vector<FarBakeGrid> bakes;
  const auto bakeStart = Clock::now();
  for (uint32_t p = 0; p < prototypes.size(); ++p) {
    if (!far[p]) {
      continue;
    }
    const auto meshCount = static_cast<uint32_t>(prototypes[p].meshes.size());
    const uint32_t slots = std::min(meshCount, kFarSlots);
    std::vector<VoxelGrid> grids(slots);
    std::vector<float> slotTransmission(slots, 0.0f);
    for (uint32_t m = 0; m < meshCount; ++m) {
      const uint32_t index = prototypes[p].meshes[m].index;
      const MeshFarVoxels &source = meshFarVoxels[index];
      VoxelGrid grid = unpackVoxelBricks(source.bricks, source.voxels, kFarTemplateVoxel);
      const uint32_t slot = std::min(m, slots - 1);
      grids[slot].edge = kFarTemplateVoxel;
      grids[slot].bricks.insert(grids[slot].bricks.end(), grid.bricks.begin(), grid.bricks.end());
      slotTransmission[slot] =
          std::max(slotTransmission[slot], materials[meshes[index].materialIndex].diffuseTransmission);
    }
    const auto paletteBase = static_cast<uint32_t>(colors.size());
    if (paletteBase + slots > 256) {
      throw std::runtime_error("far field palette exceeds 256 entries");
    }
    colors.resize(paletteBase + slots);
    transmissionFactors.insert(transmissionFactors.end(), slotTransmission.begin(),
                               slotTransmission.end());
    const FarBakeGrid grid =
        farBakeGridFromVoxels(grids, static_cast<uint8_t>(paletteBase),
                              std::span(colors).subspan(paletteBase));
    if (grid.extinction.empty()) {
      std::fprintf(stderr, "Far field: prototype %u has no far voxels (not voxelized)\n", p);
      continue;
    }
    FarTemplates &t = templates[p];
    t = filterFarTemplate(grid);
    bakes.push_back(grid);
    std::printf("Far field template: prototype %u, %ux%ux%u m; %zu/%zu/%zu template voxels "
                "L0/L1/L2\n",
                p, grid.size[0], grid.size[1], grid.size[2], t[0].voxels.size(),
                t[1].voxels.size(), t[2].voxels.size());
  }
  for (size_t i = 0; i < kFarClumpingZeniths.size(); ++i) {
    farClumping[i] = farClumpingIndex(bakes, kFarVoxelSize[0], kFarClumpingZeniths[i]);
  }
  const double bakeMs = msSince(bakeStart);
  std::printf("Far field clumping index (L0 boxes, %zu prototypes): %.3f / %.3f / %.3f at zenith 0 / 45 / 75 deg\n",
              bakes.size(), farClumping[0], farClumping[1], farClumping[2]);
  const auto paletteSize = static_cast<uint32_t>(colors.size());

  const auto makeLayout = [&](uint32_t bytes, bool materials) {
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, bytes};
    const VkDescriptorSetLayout setLayouts[] = {atmosphereSetLayout, materialSetLayout};
    VkPipelineLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    info.setLayoutCount = materials ? 2 : 0;
    info.pSetLayouts = setLayouts;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    check(vkCreatePipelineLayout(dev, &info, nullptr, &layout), "vkCreatePipelineLayout");
    return layout;
  };
  // Entries 0..paletteSize-1: (reflected diffuse rgb, diffuse transmission
  // factor); entries paletteSize..: (transmitted rgb, 0), the factor times
  // the transmission colour (farfield.glsl).
  std::vector<Vec3> palette(paletteSize, Vec3{0.5f, 0.5f, 0.5f});
  std::vector<float> paletteData, transmittedData;
  for (uint32_t e = 0; e < paletteSize; ++e) {
    Vec3 transmitted{};
    if (colors[e].coverage > 0.0) {
      const auto inverse = static_cast<float>(1.0 / colors[e].coverage);
      palette[e] = colors[e].albedo * inverse;
      transmitted = colors[e].transmission * inverse;
    }
    paletteData.insert(paletteData.end(),
                       {palette[e].x, palette[e].y, palette[e].z, transmissionFactors[e]});
    transmittedData.insert(transmittedData.end(),
                           {transmitted.x, transmitted.y, transmitted.z, 0.0f});
  }
  paletteData.insert(paletteData.end(), transmittedData.begin(), transmittedData.end());

  // ---------------------------------------------------------------- Splat

  std::vector<FarTemplateInfo> infos(prototypes.size() * kFarLevels);
  std::vector<FarTemplateVoxel> templateVoxels;
  std::array<float, kFarLevels> maxExtinction{};
  // How far a template's deposits reach horizontally from the instance's
  // origin (the trilinear splat adds a voxel, diagonally).
  float reach = 0.0f;
  for (uint32_t p = 0; p < prototypes.size(); ++p) {
    for (uint32_t level = 0; level < kFarLevels; ++level) {
      const FarTemplate &t = templates[p][level];
      FarTemplateInfo &info = infos[p * kFarLevels + level];
      info.centerMin = t.centerMin;
      info.centerMax = t.centerMax;
      info.firstVoxel = static_cast<uint32_t>(templateVoxels.size());
      info.voxelCount = static_cast<uint32_t>(t.voxels.size());
      templateVoxels.insert(templateVoxels.end(), t.voxels.begin(), t.voxels.end());
      for (const FarTemplateVoxel &v : t.voxels) {
        maxExtinction[level] = std::max(maxExtinction[level], v.extinction);
        const float horizontal = std::sqrt(v.center.x * v.center.x + v.center.z * v.center.z);
        reach = std::max(reach, horizontal * scaleMax + std::sqrt(2.0f) * kFarVoxelSize[level]);
      }
    }
  }
  if (templateVoxels.empty()) {
    std::printf("Far field: the bake found no geometry\n");
    return;
  }
  // Cells within `ring` of a voxel's cell hold every instance that can reach
  // it; the fixed-point scale assumes all of their trees in one voxel.
  const auto ring = static_cast<uint32_t>(std::ceil(reach / kCellSize));
  const uint32_t instancesPerVoxel = pointsPerCell * (2 * ring + 1) * (2 * ring + 1);
  std::array<float, kFarLevels> scales{};
  for (uint32_t level = 0; level < kFarLevels; ++level) {
    // 1.001: the half-float scale rounds up by at most 2^-11.
    scales[level] = farFixedScale(maxExtinction[level], scaleMin * 0.999f, scaleMax * 1.001f,
                                  instancesPerVoxel);
  }

  const PlacementGrid &pg = placementGrid;
  const FarFieldGrid grid{static_cast<float>(pg.firstX) * kCellSize,
                          static_cast<float>(pg.firstZ) * kCellSize,
                          heightfield.minHeight - kFarBaseMargin, pg.columns, pg.rows};
  const uint32_t cellCount = grid.cellsX * grid.cellsZ;

  Buffer templateBuffer = uploadStorage(infos.data(), infos.size() * sizeof(infos[0]));
  Buffer templateVoxelBuffer =
      uploadStorage(templateVoxels.data(), templateVoxels.size() * sizeof(templateVoxels[0]));
  farPalette = uploadStorage(paletteData.data(), paletteData.size() * sizeof(float));
  constexpr VkBufferUsageFlags kUsage =
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
      VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  // Per cell: the tallest tree (float bits); then the lost-deposit count.
  const VkDeviceSize cellDataBytes = (VkDeviceSize{cellCount} + 1) * sizeof(uint32_t);
  Buffer cellData = createBuffer(cellDataBytes, kUsage, 0);
  const VkDeviceSize maxOccupancyBytes =
      VkDeviceSize{cellCount} * farColumnsPerCell(0) * farColumnsPerCell(0) * 2 * sizeof(uint32_t);
  Buffer readback =
      createBuffer(maxOccupancyBytes + cellDataBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                   VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);

  VkPipelineLayout splatLayout = makeLayout(sizeof(FarSplatConstants), false);
  VkPipeline occupancyPipeline = createComputePipeline(dev, "farfield_occupancy.comp", splatLayout);
  VkPipeline accumulatePipeline =
      createComputePipeline(dev, "farfield_accumulate.comp", splatLayout);
  VkPipeline maskPipeline = createComputePipeline(dev, "farfield_mask.comp", splatLayout);
  VkPipeline packPipeline = createComputePipeline(dev, "farfield_pack.comp", splatLayout);

  FarSplatConstants constants;
  constants.placed = placedInstances.address;
  constants.templates = templateBuffer.address;
  constants.templateVoxels = templateVoxelBuffer.address;
  constants.palette = farPalette.address;
  constants.cellData = cellData.address;
  constants.originX = grid.originX;
  constants.originZ = grid.originZ;
  constants.heightBase = grid.heightBase;
  constants.cellsX = grid.cellsX;
  constants.cellsZ = grid.cellsZ;
  constants.paletteSize = paletteSize;
  const auto layerCount = static_cast<uint32_t>(layers.size());
  // Instances are in cell order, so a slice of cell rows needs only the
  // rows within the instances' reach (one more row as margin).
  const auto instancesFromRow = [&](uint32_t row) {
    return offsets[size_t{std::min(row, grid.cellsZ)} * grid.cellsX * layerCount];
  };

  std::array<std::vector<BrickColumn>, kFarLevels> columns;
  std::array<uint32_t, kFarLevels> brickCounts{}, occupiedColumns{}, sliceCounts{};
  std::array<uint64_t, kFarLevels> poolWords{};
  std::array<double, kFarLevels> splatMs{};
  std::vector<float> cellBottom(cellCount, std::numeric_limits<float>::max());
  std::vector<float> cellTop(cellCount, -std::numeric_limits<float>::max());
  VkDeviceSize peakTransient = 0, peakAllocated = 0, peakAll = 0;
  const auto samplePeak = [&](VkDeviceSize transient) {
    peakTransient = std::max(peakTransient, transient);
    const MemoryUse use = memoryUse();
    peakAllocated = std::max(peakAllocated, use.deviceLocal);
    peakAll = std::max(peakAll, use.all);
  };
  const VkDeviceSize fixedTransient =
      templateBuffer.size + templateVoxelBuffer.size + cellData.size + readback.size;
  const auto *mapped = static_cast<const uint32_t *>(readback.mapped);
  for (uint32_t level = 0; level < kFarLevels; ++level) {
    const auto start = Clock::now();
    const uint32_t n = farColumnsPerCell(level);
    const size_t columnCount = size_t{cellCount} * n * n;
    const VkDeviceSize occupancyBytes = columnCount * 2 * sizeof(uint32_t);
    Buffer occupancy = createBuffer(occupancyBytes, kUsage, 0);
    constants.columns = occupancy.address;
    constants.level = level;
    constants.count = placedCount;
    constants.fixedScale = scales[level];
    submitNow([&](VkCommandBuffer cmd) {
      vkCmdFillBuffer(cmd, occupancy.buffer, 0, VK_WHOLE_SIZE, 0xFFFFFFFFu);
      if (level == 0) {
        vkCmdFillBuffer(cmd, cellData.buffer, 0, VK_WHOLE_SIZE, 0);
      }
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, occupancyPipeline);
      vkCmdPushConstants(cmd, splatLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants),
                         &constants);
      const auto occupancyGroups = groups2d((uint64_t{placedCount} + 63) / 64);
      vkCmdDispatch(cmd, occupancyGroups[0], occupancyGroups[1], 1);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                    VK_ACCESS_2_TRANSFER_READ_BIT);
      const VkBufferCopy copy{0, 0, occupancyBytes};
      vkCmdCopyBuffer(cmd, occupancy.buffer, readback.buffer, 1, &copy);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    });
    check(vmaInvalidateAllocation(allocator, readback.allocation, 0, VK_WHOLE_SIZE),
          "vmaInvalidateAllocation");
    destroyBuffer(occupancy);
    std::vector<uint32_t> loHi(columnCount * 2);
    for (size_t c = 0; c < columnCount; ++c) {
      loHi[2 * c] = mapped[2 * c];
      loHi[2 * c + 1] = ~mapped[2 * c + 1];
      if (loHi[2 * c] != UINT32_MAX) {
        const size_t cell = c / (n * n);
        cellBottom[cell] =
            std::min(cellBottom[cell], grid.heightBase + loHi[2 * c] * kFarHeightUnit);
        cellTop[cell] = std::max(cellTop[cell], grid.heightBase + loHi[2 * c + 1] * kFarHeightUnit);
      }
    }
    uint32_t &brickTotal = brickCounts[level];
    columns[level] = farBrickColumns(loHi, level, brickTotal);
    for (const BrickColumn &column : columns[level]) {
      occupiedColumns[level] += columnBrickCount(column) > 0 ? 1 : 0;
    }
    farColumns[level] =
        uploadStorage(columns[level].data(), columns[level].size() * sizeof(BrickColumn));

    // Slices of cell rows, each with its own accumulators.
    const std::vector<uint32_t> rows =
        farSliceRows(columns[level], level, grid.cellsX, grid.cellsZ, kFarSliceBricks);
    const size_t columnsPerRow = size_t{grid.cellsX} * n * n;
    std::vector<uint32_t> sliceBricks(rows.size() - 1, 0);
    uint32_t maxSliceBricks = 0;
    for (size_t sl = 0; sl + 1 < rows.size(); ++sl) {
      for (size_t c = rows[sl] * columnsPerRow; c < rows[sl + 1] * columnsPerRow; ++c) {
        sliceBricks[sl] += columnBrickCount(columns[level][c]);
      }
      maxSliceBricks = std::max(maxSliceBricks, sliceBricks[sl]);
    }
    sliceCounts[level] = static_cast<uint32_t>(sliceBricks.size());
    const VkDeviceSize maxAccumulatorBytes =
        VkDeviceSize{maxSliceBricks} * kBrickVoxels * kFarChannels * sizeof(uint32_t);
    if (maxAccumulatorBytes > maxBufferSize ||
        VkDeviceSize{maxSliceBricks} * kBrickVoxels * kFarChannels > UINT32_MAX) {
      throw std::runtime_error("far field accumulators exceed the largest buffer");
    }
    Buffer accumulators = createBuffer(std::max<VkDeviceSize>(maxAccumulatorBytes, 4), kUsage, 0);
    Buffer headers = createBuffer(
        std::max<VkDeviceSize>(VkDeviceSize{maxSliceBricks} * sizeof(BrickHeader), 4), kUsage,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    auto *headerWords = static_cast<uint32_t *>(headers.mapped);
    constants.columns = farColumns[level].address;
    constants.accumulators = accumulators.address;
    constants.headers = headers.address;

    // The level's headers (firstVoxel absolute in the pool) and, per slice,
    // its occupied voxels.
    std::vector<uint32_t> poolHeaders(size_t{brickTotal} * kBrickHeaderWords, 0);
    std::vector<Buffer> chunks;
    std::vector<uint64_t> chunkWords;
    uint64_t voxelTotal = 0;
    uint32_t firstBrick = 0;
    VkDeviceSize chunkBytes = 0;
    for (size_t sl = 0; sl + 1 < rows.size(); ++sl) {
      const uint32_t count = sliceBricks[sl];
      if (count == 0) {
        continue;
      }
      constants.firstBrick = firstBrick;
      constants.rowBegin = rows[sl];
      constants.rowEnd = rows[sl + 1];
      const uint32_t rowA = rows[sl] > ring + 1 ? rows[sl] - ring - 1 : 0;
      const uint32_t firstInstance = instancesFromRow(rowA);
      const uint32_t instanceCount = instancesFromRow(rows[sl + 1] + ring + 1) - firstInstance;
      FarSplatConstants accumulate = constants;
      accumulate.placed =
          placedInstances.address + VkDeviceSize{firstInstance} * sizeof(PlacedInstance);
      accumulate.count = instanceCount;
      FarSplatConstants perBrick = constants;
      perBrick.count = count;
      samplePeak(fixedTransient + accumulators.size + headers.size + chunkBytes);
      submitNow([&](VkCommandBuffer cmd) {
        vkCmdFillBuffer(cmd, accumulators.buffer, 0,
                        VkDeviceSize{count} * kBrickVoxels * kFarChannels * sizeof(uint32_t), 0);
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        if (instanceCount > 0) {
          vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, accumulatePipeline);
          vkCmdPushConstants(cmd, splatLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(accumulate),
                             &accumulate);
          const auto instanceGroups = groups2d(instanceCount);
          vkCmdDispatch(cmd, instanceGroups[0], instanceGroups[1], 1);
          memoryBarrier(
              cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
              VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, maskPipeline);
        vkCmdPushConstants(cmd, splatLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(perBrick),
                           &perBrick);
        const auto brickGroups = groups2d(count); // one workgroup per brick
        vkCmdDispatch(cmd, brickGroups[0], brickGroups[1], 1);
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                      VK_ACCESS_2_HOST_READ_BIT);
      });
      check(vmaInvalidateAllocation(allocator, headers.allocation, 0, VK_WHOLE_SIZE),
            "vmaInvalidateAllocation");
      // Scan the occupied counts: firstVoxel relative to this slice's voxels
      // for the pack, absolute (after every header) in the level's pool.
      uint32_t sliceVoxels = 0;
      for (uint32_t b = 0; b < count; ++b) {
        const uint32_t lo = headerWords[b * kBrickHeaderWords];
        const uint32_t hi = headerWords[b * kBrickHeaderWords + 1];
        uint32_t *out = &poolHeaders[size_t{firstBrick + b} * kBrickHeaderWords];
        out[0] = lo;
        out[1] = hi;
        out[2] = static_cast<uint32_t>(size_t{brickTotal} * kBrickHeaderWords + voxelTotal +
                                       sliceVoxels);
        headerWords[b * kBrickHeaderWords + 2] = sliceVoxels;
        sliceVoxels += static_cast<uint32_t>(std::popcount(lo) + std::popcount(hi));
      }
      check(vmaFlushAllocation(allocator, headers.allocation, 0, VK_WHOLE_SIZE),
            "vmaFlushAllocation");
      if (sliceVoxels > 0) {
        Buffer chunk = createBuffer(VkDeviceSize{sliceVoxels} * sizeof(uint32_t), kUsage, 0);
        perBrick.voxels = chunk.address;
        submitNow([&](VkCommandBuffer cmd) {
          vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, packPipeline);
          vkCmdPushConstants(cmd, splatLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(perBrick),
                             &perBrick);
          const auto brickGroups = groups2d(count);
          vkCmdDispatch(cmd, brickGroups[0], brickGroups[1], 1);
          memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                        VK_ACCESS_2_TRANSFER_READ_BIT);
        });
        chunkBytes += chunk.size;
        chunks.push_back(chunk);
        chunkWords.push_back(sliceVoxels);
      }
      voxelTotal += sliceVoxels;
      firstBrick += count;
    }
    destroyBuffer(accumulators);
    destroyBuffer(headers);

    // The pool: every header, then the slices' voxels in order.
    poolWords[level] = size_t{brickTotal} * kBrickHeaderWords + voxelTotal;
    if (poolWords[level] > UINT32_MAX || poolWords[level] * sizeof(uint32_t) > maxBufferSize) {
      throw std::runtime_error("far field bricks exceed the largest buffer");
    }
    farVoxels[level] =
        createBuffer(std::max<VkDeviceSize>(poolWords[level] * sizeof(uint32_t), 4), kUsage, 0);
    Buffer headerUpload;
    if (brickTotal > 0) {
      headerUpload = createBuffer(poolHeaders.size() * sizeof(uint32_t),
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                  VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                      VMA_ALLOCATION_CREATE_MAPPED_BIT);
      std::memcpy(headerUpload.mapped, poolHeaders.data(), headerUpload.size);
      check(vmaFlushAllocation(allocator, headerUpload.allocation, 0, VK_WHOLE_SIZE),
            "vmaFlushAllocation");
    }
    samplePeak(fixedTransient + chunkBytes + headerUpload.size);
    submitNow([&](VkCommandBuffer cmd) {
      if (brickTotal > 0) {
        const VkBufferCopy copy{0, 0, poolHeaders.size() * sizeof(uint32_t)};
        vkCmdCopyBuffer(cmd, headerUpload.buffer, farVoxels[level].buffer, 1, &copy);
      }
      VkDeviceSize at = poolHeaders.size() * sizeof(uint32_t);
      for (size_t i = 0; i < chunks.size(); ++i) {
        const VkBufferCopy copy{0, at, chunkWords[i] * sizeof(uint32_t)};
        vkCmdCopyBuffer(cmd, chunks[i].buffer, farVoxels[level].buffer, 1, &copy);
        at += copy.size;
      }
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                        VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT |
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
    });
    for (Buffer &chunk : chunks) {
      destroyBuffer(chunk);
    }
    if (brickTotal > 0) {
      destroyBuffer(headerUpload);
    }
    splatMs[level] = msSince(start);
  }

  // Tallest trees and lost deposits.
  submitNow([&](VkCommandBuffer cmd) {
    const VkBufferCopy copy{0, 0, cellDataBytes};
    vkCmdCopyBuffer(cmd, cellData.buffer, readback.buffer, 1, &copy);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  });
  check(vmaInvalidateAllocation(allocator, readback.allocation, 0, VK_WHOLE_SIZE),
        "vmaInvalidateAllocation");
  const uint32_t lostDeposits = mapped[cellCount];
  std::vector<FarCell> farCellData(cellCount);
  uint32_t treeCells = 0;
  for (uint32_t c = 0; c < cellCount; ++c) {
    FarCell &cell = farCellData[c];
    cell.bottom = cellBottom[c];
    cell.top = cellTop[c];
    for (uint32_t l = 0; l < layerCount && layers[l].farField; ++l) {
      cell.treeCount += offsets[c * layerCount + l + 1] - offsets[c * layerCount + l];
    }
    std::memcpy(&cell.treeHeight, &mapped[c], sizeof(float));
    treeCells += cell.treeCount > 0 ? 1 : 0;
  }
  destroyBuffer(readback);
  destroyBuffer(cellData);
  vkDestroyPipeline(dev, occupancyPipeline, nullptr);
  vkDestroyPipeline(dev, accumulatePipeline, nullptr);
  vkDestroyPipeline(dev, maskPipeline, nullptr);
  vkDestroyPipeline(dev, packPipeline, nullptr);
  vkDestroyPipelineLayout(dev, splatLayout, nullptr);
  farCells = uploadStorage(farCellData.data(), farCellData.size() * sizeof(FarCell));

  // The canopy top pyramid: level k is the max over 2^k x 2^k cells.
  GpuFarField info;
  std::vector<float> pyramid;
  {
    std::vector<float> level = cellTop;
    uint32_t width = grid.cellsX, height = grid.cellsZ;
    while (width > 1 || height > 1) {
      const uint32_t w = (width + 1) / 2, h = (height + 1) / 2;
      std::vector<float> next(size_t{w} * h, -std::numeric_limits<float>::max());
      for (uint32_t z = 0; z < height; ++z) {
        for (uint32_t x = 0; x < width; ++x) {
          float &top = next[size_t{z / 2} * w + x / 2];
          top = std::max(top, level[size_t{z} * width + x]);
        }
      }
      info.pyramidOffsets[++info.pyramidLevels] = static_cast<uint32_t>(pyramid.size());
      pyramid.insert(pyramid.end(), next.begin(), next.end());
      level = std::move(next);
      width = w;
      height = h;
    }
    if (pyramid.empty()) {
      pyramid.push_back(cellTop[0]);
    }
  }
  farPyramid = uploadStorage(pyramid.data(), pyramid.size() * sizeof(float));
  for (uint32_t level = 0; level < kFarLevels; ++level) {
    info.columns[level] = farColumns[level].address;
    info.voxels[level] = farVoxels[level].address;
  }
  info.cells = farCells.address;
  info.pyramid = farPyramid.address;
  info.palette = farPalette.address;
  info.originX = grid.originX;
  info.originZ = grid.originZ;
  info.heightBase = grid.heightBase;
  info.cellsX = grid.cellsX;
  info.cellsZ = grid.cellsZ;
  info.paletteSize = paletteSize;
  farFieldInfo = uploadStorage(&info, sizeof(info));
  farCellList = createBuffer(VkDeviceSize{cellCount} * sizeof(uint32_t),
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                 VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                             0);

  VkDeviceSize resident = farCells.size + farPyramid.size + farPalette.size + farFieldInfo.size +
                          createFarShadow(grid, farCellData);
  for (uint32_t level = 0; level < kFarLevels; ++level) {
    resident += farColumns[level].size + farVoxels[level].size;
  }
  const double splatTotal = splatMs[0] + splatMs[1] + splatMs[2];
  const auto voxelsIn = [&](uint32_t level) {
    return static_cast<unsigned long long>(poolWords[level] -
                                           uint64_t{brickCounts[level]} * kBrickHeaderWords);
  };
  std::printf("Far field: bricks L0/L1/L2 %u/%u/%u (occupied voxels %llu/%llu/%llu) in "
              "%u/%u/%u columns, %u cells with trees, splat slices %u/%u/%u; resident "
              "%.0f MiB "
              "(bricks %.0f/%.0f/%.0f, columns %.0f/%.0f/%.0f); peak transient %.0f "
              "MiB, "
              "device memory allocated at peak %.0f MiB (all heaps %.0f MiB); templates %.0f ms, splat %.0f ms "
              "(L0/L1/L2 %.0f/%.0f/%.0f), total %.0f ms; %u lost deposits\n",
              brickCounts[0], brickCounts[1], brickCounts[2], voxelsIn(0), voxelsIn(1), voxelsIn(2),
              occupiedColumns[0], occupiedColumns[1], occupiedColumns[2], treeCells, sliceCounts[0],
              sliceCounts[1], sliceCounts[2], resident * kMiB, farVoxels[0].size * kMiB,
              farVoxels[1].size * kMiB, farVoxels[2].size * kMiB, farColumns[0].size * kMiB,
              farColumns[1].size * kMiB, farColumns[2].size * kMiB, peakTransient * kMiB,
              peakAllocated * kMiB, peakAll * kMiB, bakeMs, splatTotal, splatMs[0], splatMs[1], splatMs[2],
              msSince(loadStart), lostDeposits);

  destroyBuffer(templateBuffer);
  destroyBuffer(templateVoxelBuffer);

  if (kEnableValidation) {
    const VkDeviceSize instanceBytes = VkDeviceSize{placedCount} * sizeof(PlacedInstance);
    const VkDeviceSize cellBytes = VkDeviceSize{cellCount} * sizeof(Cell);
    VkDeviceSize total = instanceBytes + cellBytes;
    for (uint32_t level = 0; level < kFarLevels; ++level) {
      total += farVoxels[level].size;
    }
    Buffer check = createBuffer(total, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                                    VMA_ALLOCATION_CREATE_MAPPED_BIT);
    submitNow([&](VkCommandBuffer cmd) {
      VkDeviceSize at = 0;
      const auto copy = [&](const Buffer &source, VkDeviceSize bytes) {
        const VkBufferCopy region{0, at, bytes};
        vkCmdCopyBuffer(cmd, source.buffer, check.buffer, 1, &region);
        at += bytes;
      };
      copy(placedInstances, instanceBytes);
      copy(cells, cellBytes);
      for (uint32_t level = 0; level < kFarLevels; ++level) {
        copy(farVoxels[level], farVoxels[level].size);
      }
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    });
    vmaInvalidateAllocation(allocator, check.allocation, 0, VK_WHOLE_SIZE);
    const auto *bytes = static_cast<const uint8_t *>(check.mapped);
    std::array<const uint32_t *, kFarLevels> voxels{};
    uint64_t hash = 0xcbf29ce484222325ull;
    VkDeviceSize at = instanceBytes + cellBytes;
    for (uint32_t level = 0; level < kFarLevels; ++level) {
      voxels[level] = reinterpret_cast<const uint32_t *>(bytes + at);
      hash = fnv1a(hash, columns[level].data(), columns[level].size() * sizeof(BrickColumn));
      hash = fnv1a(hash, bytes + at, farVoxels[level].size);
      at += farVoxels[level].size;
    }
    std::printf("far field hash 0x%016llx\n", static_cast<unsigned long long>(hash));
    // What the brick count holds: bricks with no occupied voxel are
    // footprint slack (the rotated hull's AABB plus the trilinear margin).
    std::printf("far field bricks (empty, occupied voxels per brick):");
    for (uint32_t level = 0; level < kFarLevels; ++level) {
      uint64_t empty = 0, occupied = 0;
      for (uint32_t brick = 0; brick < brickCounts[level]; ++brick) {
        const uint32_t *header = voxels[level] + size_t{brick} * kBrickHeaderWords;
        const auto count =
            static_cast<uint32_t>(std::popcount(header[0]) + std::popcount(header[1]));
        empty += count == 0 ? 1 : 0;
        occupied += count;
      }
      std::printf(" L%u %llu (%.1f%%), %.1f", level, static_cast<unsigned long long>(empty),
                  100.0 * static_cast<double>(empty) / std::max(brickCounts[level], 1u),
                  static_cast<double>(occupied) / std::max(brickCounts[level], 1u));
    }
    std::printf("\n");
    checkFarField(grid, ring, templates, palette, scales, columns, voxels,
                  reinterpret_cast<const PlacedInstance *>(bytes),
                  reinterpret_cast<const Cell *>(bytes + instanceBytes), farCellData);

    // farFieldTransmittance (farfield.glsl) against the CPU replica on the
    // same bricks.
    FarFieldCpu cpu;
    cpu.origin = {grid.originX, grid.heightBase, grid.originZ};
    cpu.cellsX = grid.cellsX;
    cpu.cellsZ = grid.cellsZ;
    cpu.heightBase = grid.heightBase;
    for (uint32_t level = 0; level < kFarLevels; ++level) {
      cpu.columns[level] = columns[level];
      cpu.voxels[level].assign(voxels[level], voxels[level] + poolWords[level]);
      cpu.brickCount[level] = brickCounts[level];
    }
    destroyBuffer(check);
    checkFarShadow(cpu);
    const std::vector<std::array<float, 8>> rays = farCheckRays(grid, farCellData);
    const auto rayCount = static_cast<uint32_t>(rays.size());
    Buffer rayBuffer = uploadStorage(rays.data(), rays.size() * sizeof(rays[0]));
    Buffer results = createBuffer(rayCount * sizeof(float),
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                  VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                                      VMA_ALLOCATION_CREATE_MAPPED_BIT);
    VkPipelineLayout checkLayout = makeLayout(sizeof(FarCheckConstants), false);
    VkPipeline checkPipeline = createComputePipeline(dev, "farfield_check.comp", checkLayout);
    const FarCheckConstants constants{farFieldInfo.address, rayBuffer.address, results.address,
                                      rayCount, 0};
    submitNow([&](VkCommandBuffer cmd) {
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, checkPipeline);
      vkCmdPushConstants(cmd, checkLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants),
                         &constants);
      vkCmdDispatch(cmd, (rayCount + 63) / 64, 1, 1);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                    VK_ACCESS_2_HOST_READ_BIT);
    });
    vmaInvalidateAllocation(allocator, results.allocation, 0, VK_WHOLE_SIZE);
    const auto *gpu = static_cast<const float *>(results.mapped);
    float largest = 0.0f;
    uint32_t partial = 0;
    for (uint32_t i = 0; i < rayCount; ++i) {
      const std::array<float, 8> &ray = rays[i];
      const float expected = farFieldTransmittanceCpu(cpu, {ray[0], ray[1], ray[2]},
                                                      {ray[4], ray[5], ray[6]}, ray[3], ray[7],
                                                      nullptr);
      largest = std::max(largest, std::abs(gpu[i] - expected));
      partial += expected > 1e-3f && expected < 0.999f ? 1 : 0;
    }
    std::printf("far field ray check: %u rays (%u partly transmitted) compared "
                "with the CPU "
                "replica, max difference %.2g\n",
                rayCount, partial, largest);
    vkDestroyPipeline(dev, checkPipeline, nullptr);
    vkDestroyPipelineLayout(dev, checkLayout, nullptr);
    destroyBuffer(results);
    destroyBuffer(rayBuffer);
    if (largest > 1e-3f) {
      throw std::runtime_error("GPU far field transmittance differs from the CPU replica");
    }
  }
}

void Renderer::setForestPatches(bool enabled) { impl_->forestPatches = enabled; }

// The far prototypes' 4 m templates from their meshes' 1 m far voxels, the
// far layers' trees read back from the placed table, the bake
// (forest_patch.h), then one mesh of patch clusters on the world lattice and
// the per-cell table the cell cull reads (GpuFarField::patches).
void Renderer::buildForestPatches(std::span<const Prototype> prototypes,
                                  std::span<const PlacementLayer> layers,
                                  const std::vector<uint32_t> &offsets,
                                  const std::filesystem::path &cacheDir) {
  Impl &r = *impl_;
  if (!r.forestPatches || r.farFieldInfo.buffer == VK_NULL_HANDLE || r.placedCount == 0) {
    return;
  }
  const auto start = Clock::now();
  std::vector<PatchTemplate> templates(prototypes.size());
  uint32_t farLayers = 0;
  while (farLayers < layers.size() && layers[farLayers].farField) {
    for (const auto &[prototype, weight] : layers[farLayers].prototypes) {
      if (!templates[prototype].voxels.empty()) {
        continue;
      }
      std::vector<VoxelGrid> grids;
      for (const MeshId mesh : prototypes[prototype].meshes) {
        const Impl::MeshFarVoxels &source = r.meshFarVoxels[mesh.index];
        if (!source.bricks.empty()) {
          grids.push_back(unpackVoxelBricks(source.bricks, source.voxels, kFarTemplateVoxel));
        }
      }
      templates[prototype] = makePatchTemplate(grids);
      // The trees' voxels take their prototype's tint at shading
      // (voxel_shading.glsl), as the GPU stores it (8 bits over 0..2).
      Vec3 tint = prototypes[prototype].tint;
      for (float *c : {&tint.x, &tint.y, &tint.z}) {
        *c = std::lround(std::clamp(*c * 0.5f, 0.0f, 1.0f) * 255.0f) * (2.0f / 255.0f);
      }
      for (PatchTemplateVoxel &v : templates[prototype].voxels) {
        v.voxel.albedo = {v.voxel.albedo.x * tint.x, v.voxel.albedo.y * tint.y,
                          v.voxel.albedo.z * tint.z};
        v.voxel.transmission = {v.voxel.transmission.x * tint.x, v.voxel.transmission.y * tint.y,
                                v.voxel.transmission.z * tint.z};
      }
    }
    ++farLayers;
  }
  const double templateMs = msSince(start);

  const VkDeviceSize instanceBytes = VkDeviceSize{r.placedCount} * sizeof(PlacedInstance);
  Buffer readback = r.createBuffer(instanceBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                                       VMA_ALLOCATION_CREATE_MAPPED_BIT);
  r.submitNow([&](VkCommandBuffer cmd) {
    const VkBufferCopy copy{0, 0, instanceBytes};
    vkCmdCopyBuffer(cmd, r.placedInstances.buffer, readback.buffer, 1, &copy);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  });
  check(vmaInvalidateAllocation(r.allocator, readback.allocation, 0, VK_WHOLE_SIZE),
        "vmaInvalidateAllocation");
  const auto *placed = static_cast<const PlacedInstance *>(readback.mapped);
  const PlacementGrid &pg = r.placementGrid;
  const uint32_t cellCount = pg.columns * pg.rows;
  const auto layerCount = static_cast<uint32_t>(layers.size());
  std::vector<DecodedInstance> trees;
  std::vector<uint32_t> cellTrees(size_t{cellCount} + 1, 0);
  for (uint32_t c = 0; c < cellCount; ++c) {
    cellTrees[c] = static_cast<uint32_t>(trees.size());
    for (uint32_t i = offsets[size_t{c} * layerCount];
         i < offsets[size_t{c} * layerCount + farLayers]; ++i) {
      trees.push_back(decodePlacedInstance(placed[i]));
    }
  }
  cellTrees[cellCount] = static_cast<uint32_t>(trees.size());
  r.destroyBuffer(readback);

  const auto bakeStart = Clock::now();
  const PatchGrid grid{static_cast<float>(pg.firstX) * kCellSize,
                       static_cast<float>(pg.firstZ) * kCellSize, pg.columns, pg.rows};
  ForestPatches patches = cachedForestPatches(grid, templates, trees, cellTrees, cacheDir);
  const double bakeMs = msSince(bakeStart);

  const auto uploadStart = Clock::now();
  // A leaf material for the patch mesh: transmissive (the leaf shading) and
  // not blended (uploadMesh clusters only opaque and masked meshes).
  std::optional<MaterialId> material;
  for (uint32_t m = 0; m < r.materials.size() && !material; ++m) {
    if (r.materials[m].diffuseTransmission > 0.0f && r.materials[m].alphaMode != AlphaMode::Blend) {
      material = MaterialId{m};
    }
  }
  if (!material) {
    std::fprintf(stderr, "Forest patches: no transmissive clustered material; not built\n");
    return;
  }
  const auto clusters = static_cast<uint32_t>(patches.lod.clusters.size());
  const auto bricks = static_cast<uint32_t>(patches.lod.bricks.size());
  const auto voxels = static_cast<uint32_t>(patches.lod.voxels.size());
  const uint32_t firstCluster = r.clusterCount;
  MeshData mesh;
  mesh.vertices.resize(3);
  mesh.indices = {0, 1, 2};
  mesh.voxelSeed = 0x70617463u;
  mesh.clusters = std::move(patches.lod);
  uploadMesh(mesh, *material);
  std::vector<uint32_t> table(size_t{cellCount} * 2);
  uint32_t patchedCells = 0;
  for (uint32_t c = 0; c < cellCount; ++c) {
    table[2 * c] = firstCluster + patches.cells[c].firstCluster;
    table[2 * c + 1] = patches.cells[c].clusterCount;
    patchedCells += patches.cells[c].clusterCount > 0 ? 1 : 0;
  }
  r.patchCells = r.uploadStorage(table.data(), table.size() * sizeof(uint32_t));
  const VkDeviceAddress address = r.patchCells.address;
  r.submitNow([&](VkCommandBuffer cmd) {
    vkCmdUpdateBuffer(cmd, r.farFieldInfo.buffer, offsetof(GpuFarField, patches), sizeof(address),
                      &address);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  });
  // The upload grew the pools by up to 1.5x; give the slack back.
  r.trimPools();
  const double bytes = double(clusters) * sizeof(ClusterInfo) +
                       double(bricks) * sizeof(GpuVoxelBrick) +
                       double(voxels) * (sizeof(PackedVoxel) + sizeof(uint32_t)) +
                       double(r.patchCells.size);
  std::printf("Forest patches: %u of %u cells, %zu trees, %u clusters, %u bricks, %u voxels "
              "(%llu deposits, %llu hidden dropped, %llu thinned); %.1f MiB; templates %.0f ms, bake %.0f ms, "
              "upload %.0f ms\n",
              patchedCells, cellCount, trees.size(), clusters, bricks, voxels,
              static_cast<unsigned long long>(patches.deposits),
              static_cast<unsigned long long>(patches.droppedHidden),
              static_cast<unsigned long long>(patches.thinned), bytes * kMiB, templateMs,
              bakeMs, msSince(uploadStart));
}

} // namespace meridian
