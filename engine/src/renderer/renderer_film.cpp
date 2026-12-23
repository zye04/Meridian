// A film of what is shown, taken while the game runs as it always does: the GPU shrinks each
// finished picture to half its size and copies it out, and it is kept in memory until the end.
#include "renderer_impl.h"

#include <chrono>
#include <cstring>
#include <fstream>

namespace meridian {

struct Film {
  using Clock = std::chrono::steady_clock;
  VkExtent2D size{};
  Image small;
  std::array<Buffer, kFramesInFlight> back;
  std::array<bool, kFramesInFlight> pending{};
  std::array<float, kFramesInFlight> when{};
  std::vector<uint8_t> pixels; // all of it from the start, so that keeping one costs a copy only
  std::vector<float> times;    // seconds since the first
  Clock::time_point began;
  bool on = false;

  VkDeviceSize bytes() const { return VkDeviceSize{size.width} * size.height * 4; }
};

void Renderer::prepareFilm(size_t most) {
  Impl &r = *impl_;
  r.film = std::make_shared<Film>();
  Film &film = *r.film;
  film.size = {r.swapchain.extent.width / 2, r.swapchain.extent.height / 2};
  film.small = r.createImage(r.swapchain.image_format, {film.size.width, film.size.height, 1},
                             VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
  for (Buffer &back : film.back) {
    back = r.createBuffer(film.bytes(), VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
  }
  film.pixels.resize(film.bytes() * most);
  film.times.reserve(most);
}

void Renderer::setFilming(bool on) {
  if (impl_->film) {
    impl_->film->on = on;
  }
}

// Once the frame that last used this slot is done.
void Renderer::Impl::collectFilm(uint32_t slot) {
  Film &f = *film;
  if (!f.pending[slot]) {
    return;
  }
  f.pending[slot] = false;
  const size_t at = f.times.size() * f.bytes();
  if (at + f.bytes() > f.pixels.size()) {
    return; // full
  }
  check(vmaInvalidateAllocation(allocator, f.back[slot].allocation, 0, VK_WHOLE_SIZE), "vmaInvalidateAllocation");
  std::memcpy(f.pixels.data() + at, f.back[slot].mapped, f.bytes());
  f.times.push_back(f.when[slot]);
}

// `shown` is a colour attachment before and after.
void Renderer::Impl::recordFilm(VkCommandBuffer cmd, uint32_t slot, VkImage shown) {
  Film &f = *film;
  if (!f.on || swapchain.extent.width / 2 != f.size.width || swapchain.extent.height / 2 != f.size.height) {
    return;
  }
  const auto now = Film::Clock::now();
  if (f.times.empty() && std::ranges::none_of(f.pending, std::identity{})) {
    f.began = now;
  }
  f.when[slot] = std::chrono::duration<float>(now - f.began).count();
  f.pending[slot] = true;
  transitionImage(cmd, {shown, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT});
  transitionImage(cmd, {f.small.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COPY_BIT, 0, VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT});
  VkImageBlit blit{};
  blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  blit.srcOffsets[1] = {static_cast<int32_t>(f.size.width * 2), static_cast<int32_t>(f.size.height * 2), 1};
  blit.dstOffsets[1] = {static_cast<int32_t>(f.size.width), static_cast<int32_t>(f.size.height), 1};
  vkCmdBlitImage(cmd, shown, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, f.small.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
  transitionImage(cmd, {f.small.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT});
  transitionImage(cmd, {shown, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_BLIT_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT});
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {f.size.width, f.size.height, 1};
  vkCmdCopyImageToBuffer(cmd, f.small.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, f.back[slot].buffer, 1, &region);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
}

void Renderer::Impl::destroyFilm() {
  if (film) {
    destroyImage(film->small);
    for (Buffer &back : film->back) {
      destroyBuffer(back);
    }
    film.reset();
  }
}

bool Renderer::saveFilm(const std::filesystem::path &path) {
  Impl &r = *impl_;
  if (!r.film) {
    return false;
  }
  check(vkDeviceWaitIdle(r.device.device), "vkDeviceWaitIdle");
  Film &film = *r.film;
  // The slot used longest ago first.
  const uint32_t next = film.when[0] <= film.when[1] ? 0 : 1;
  static_assert(kFramesInFlight == 2);
  r.collectFilm(next);
  r.collectFilm(1 - next);
  std::ofstream file(path, std::ios::binary);
  const std::array<uint32_t, 3> head{film.size.width, film.size.height, static_cast<uint32_t>(film.times.size())};
  file.write(reinterpret_cast<const char *>(head.data()), sizeof(head));
  file.write(reinterpret_cast<const char *>(film.times.data()), static_cast<std::streamsize>(film.times.size() * sizeof(float)));
  file.write(reinterpret_cast<const char *>(film.pixels.data()), static_cast<std::streamsize>(film.times.size() * film.bytes()));
  r.destroyFilm();
  return file.good();
}

} // namespace meridian
