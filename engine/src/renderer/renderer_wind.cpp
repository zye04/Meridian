// The wind field on the GPU (wind_field.h, wind.glsl).
#include "pipeline_registry.h"
#include "renderer_impl.h"

#include <meridian/math/half.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace meridian {
void Renderer::setWindSources(std::span<const WindSource> sources) {
  const size_t count = std::min<size_t>(sources.size(), kMaxWindSources);
  impl_->windField.sources.assign(sources.begin(), sources.begin() + ptrdiff_t(count));
}

Vec3 Renderer::windAt(Vec3 position) const {
  const float ground = impl_->heights().samples.empty()
                           ? 0.0f
                           : impl_->heights().heightAt(position.x, position.z);
  return impl_->windField.at(impl_->air, position, std::max(position.y - ground, 0.0f));
}

void Renderer::Impl::uploadWindLand(const Heightfield &field) {
  const auto start = std::chrono::steady_clock::now();
  destroyBuffer(windLand);
  destroyBuffer(windCover);
  windField.cover = {};
  windField.land = field.samples.empty() ? WindLand{} : bakeWindLand(field);
  gpuWindField = {};
  const WindLand &land = windField.land;
  if (land.size == 0) {
    return;
  }
  const auto halves = [](float a, float b) {
    return uint32_t(floatToHalf(a)) | uint32_t(floatToHalf(b)) << 16;
  };
  std::vector<GpuWindLand> texels(land.flow.size());
  for (size_t i = 0; i < texels.size(); ++i) {
    texels[i].flowXX = halves(land.flow[i][0], land.flow[i][1]);
    texels[i].flowZZ = halves(land.flow[i][2], land.flow[i][3]);
    texels[i].slope = halves(land.slope[i][0], land.slope[i][1]);
    for (uint32_t d = 0; d < 8; ++d) {
      texels[i].open[d / 4] |= uint32_t(std::lround(land.open[i][d] * 255.0f)) << (8 * (d % 4));
    }
  }
  windLand = uploadStorage(texels.data(), texels.size() * sizeof(GpuWindLand));
  gpuWindField.landPeriod[0] = land.periodX;
  gpuWindField.landPeriod[1] = land.periodZ;
  gpuWindField.landSize = land.size;
  gpuWindField.land = windLand.address;
  std::printf("Wind over the land: %u x %u cells of %.1f m, %.0f ms\n", land.size, land.size,
              land.periodX / float(land.size),
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                  .count());
}

void Renderer::Impl::updateWind(FrameData &frame, Vec3 sunDirection) {
  air.heating = slopeHeating(sunDirection.y, weather.coverage);
  wind.heating = air.heating;
  gpuWindField.sourceCount = uint32_t(windField.sources.size());
  for (size_t i = 0; i < windField.sources.size(); ++i) {
    const WindSource &s = windField.sources[i];
    gpuWindField.sources[i] = {{s.position.x, s.position.y, s.position.z, s.radius},
                               {s.velocity.x, s.velocity.y, s.velocity.z, s.outward},
                               {s.swirl, 0.0f, 0.0f, 0.0f}};
  }
  // Land and cover are the same for both; a replaced one's buffer is gone.
  previousWindField.land = gpuWindField.land;
  previousWindField.cover = gpuWindField.cover;
  if (previousWindField.landSize != gpuWindField.landSize ||
      previousWindField.coverWidth != gpuWindField.coverWidth || !historyValid) {
    previousWindField = gpuWindField;
  }
  auto *fields = static_cast<GpuWindField *>(frame.windField.mapped);
  fields[0] = gpuWindField;
  fields[1] = previousWindField;
  check(vmaFlushAllocation(allocator, frame.windField.allocation, 0, VK_WHOLE_SIZE),
        "vmaFlushAllocation");
  previousWindField = gpuWindField;
  wind.field = frame.windField.address;
  previousWind.field = frame.windField.address + sizeof(GpuWindField);
}

} // namespace meridian
