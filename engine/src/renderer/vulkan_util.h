// Small Vulkan helpers shared by the renderer's source files.
#pragma once

#include <VkBootstrap.h>
#include <vulkan/vulkan.h>

#include <atomic>
#include <cstdint>
#include <span>
#include <string>

namespace meridian {

// Low-discrepancy sequence used for sub-pixel jitter; returns [0, 1).
float halton(uint32_t index, uint32_t base);

// Counts validation errors (and prints every message, like vk-bootstrap's
// default messenger) so automated runs can fail on them.
extern std::atomic<uint32_t> validationErrors;
VKAPI_ATTR VkBool32 VKAPI_CALL
debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
              VkDebugUtilsMessageTypeFlagsEXT type,
              const VkDebugUtilsMessengerCallbackDataEXT *data, void *user);

void check(VkResult result, const char *what);

struct ImageBarrier {
  VkImage image;
  VkImageAspectFlags aspect;
  VkImageLayout from;
  VkImageLayout to;
  VkPipelineStageFlags2 srcStage;
  VkAccessFlags2 srcAccess;
  VkPipelineStageFlags2 dstStage;
  VkAccessFlags2 dstAccess;
};

void transitionImage(VkCommandBuffer cmd, const ImageBarrier &b);

// A global memory barrier: everything before (srcStage/srcAccess) happens
// and is visible before everything after (dstStage/dstAccess).
void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage,
                   VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                   VkAccessFlags2 dstAccess);

// Loads build/shaders/<name>.spv (see add_shader() in engine/CMakeLists.txt).
VkShaderModule loadShader(VkDevice device, const std::string &name);
// A program of rays that follows them itself (ray queries): nothing else is called.
VkPipeline createRayPipeline(const vkb::Device &device, const vkb::DispatchTable &dispatch, const char *shader, VkPipelineLayout layout);

struct PipelineDesc {
  const char *vertexShader = nullptr; // makes its own vertices
  // Null: depth only.
  const char *fragmentShader = nullptr;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  // The scene's: 0 HDR, 1 motion, 2 transparency mask, 3-5 the denoiser's guides, 6 debug id
  // (debug_id.glsl).
  std::span<const VkFormat> colorFormats;
  VkFormat depthFormat = VK_FORMAT_UNDEFINED;
  bool depthTest = true;
  // Bit i clear: attachment i is not written.
  uint32_t colorWriteMaskBits = ~0u;
};

// The pipeline cache createGraphicsPipeline and createComputePipeline pass
// to the driver (VK_NULL_HANDLE: none). One per process; the renderer loads
// it from disk at start and saves it at exit, so pipelines compiled once
// (the debug set a click or a debug view needs, ~5 s from scratch) load
// from it in later runs.
void setPipelineCache(VkPipelineCache cache);

VkPipeline createGraphicsPipeline(VkDevice device, const PipelineDesc &desc);
VkPipeline createComputePipeline(VkDevice device, const char *shader,
                                 VkPipelineLayout layout);

} // namespace meridian
