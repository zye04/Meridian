// Every live pipeline with what it was made from, so edited shaders can be
// swapped in while the engine runs (Renderer::buildChangedShaders).
//
// The handle createGraphicsPipeline and createComputePipeline return stays
// the pipeline's name for its whole life; bindPipeline binds the newest build
// behind it. So nothing that holds a pipeline has to know about reloading.
#pragma once

#include "vulkan_util.h"

#include <meridian/renderer/shader_reload.h>

namespace meridian {

// What vulkan_util.cpp builds with (no registration).
VkPipeline buildGraphicsPipeline(VkDevice device, const PipelineDesc &desc);
VkPipeline buildComputePipeline(VkDevice device, const char *shader, VkPipelineLayout layout);

void bindPipeline(VkCommandBuffer cmd, VkPipelineBindPoint bindPoint, VkPipeline pipeline);
void destroyPipeline(VkDevice device, VkPipeline pipeline);

// Builds a new version of each live pipeline whose compiled shaders changed on
// disk. Safe beside the render thread, which waits if it creates or destroys
// a pipeline meanwhile. All or nothing: after an error nothing is swapped.
ShaderReload buildChangedPipelines();
// Binds the versions built last from now on. The GPU must be idle.
void swapChangedPipelines();

} // namespace meridian
