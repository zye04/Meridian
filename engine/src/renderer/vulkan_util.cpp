#include "vulkan_util.h"

#include "pipeline_registry.h"

#include <meridian/core/files.h>

#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace meridian {

namespace {
VkPipelineCache gPipelineCache = VK_NULL_HANDLE;
} // namespace

void setPipelineCache(VkPipelineCache cache) { gPipelineCache = cache; }


float halton(uint32_t index, uint32_t base) {
  float result = 0.0f;
  float fraction = 1.0f;
  while (index > 0) {
    fraction /= static_cast<float>(base);
    result += fraction * static_cast<float>(index % base);
    index /= base;
  }
  return result;
}

std::atomic<uint32_t> validationErrors{0};

VKAPI_ATTR VkBool32 VKAPI_CALL
debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
              VkDebugUtilsMessageTypeFlagsEXT,
              const VkDebugUtilsMessengerCallbackDataEXT *data, void *) {
  const bool error = severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
  if (error) {
    ++validationErrors;
  }
  std::fprintf(stderr, "[%s: Validation] %s\n", error ? "ERROR" : "WARNING",
               data->pMessage);
  return VK_FALSE;
}

namespace {
const char *nameOf(VkResult result) {
  switch (result) {
  case VK_NOT_READY: return "VK_NOT_READY";
  case VK_TIMEOUT: return "VK_TIMEOUT";
  case VK_INCOMPLETE: return "VK_INCOMPLETE";
  case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
  case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY: the GPU has no room left";
  case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
  case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST: the GPU gave up on a command";
  case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
  case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
  case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
  case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
  case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
  case VK_ERROR_OUT_OF_POOL_MEMORY: return "VK_ERROR_OUT_OF_POOL_MEMORY";
  case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
  case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
  case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
  default: return nullptr;
  }
}
} // namespace

void check(VkResult result, const char *what) {
  if (result != VK_SUCCESS) {
    const char *name = nameOf(result);
    throw std::runtime_error(std::string(what) + " failed: " + (name != nullptr ? name : "VkResult " + std::to_string(static_cast<int>(result))));
  }
}

void transitionImage(VkCommandBuffer cmd, const ImageBarrier &b) {
  VkImageMemoryBarrier2 barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
  barrier.srcStageMask = b.srcStage;
  barrier.srcAccessMask = b.srcAccess;
  barrier.dstStageMask = b.dstStage;
  barrier.dstAccessMask = b.dstAccess;
  barrier.oldLayout = b.from;
  barrier.newLayout = b.to;
  barrier.image = b.image;
  barrier.subresourceRange.aspectMask = b.aspect;
  barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
  barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

  VkDependencyInfo dependency{};
  dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  dependency.imageMemoryBarrierCount = 1;
  dependency.pImageMemoryBarriers = &barrier;
  vkCmdPipelineBarrier2(cmd, &dependency);
}

void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage,
                   VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                   VkAccessFlags2 dstAccess) {
  VkMemoryBarrier2 barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
  barrier.srcStageMask = srcStage;
  barrier.srcAccessMask = srcAccess;
  barrier.dstStageMask = dstStage;
  barrier.dstAccessMask = dstAccess;
  VkDependencyInfo dependency{};
  dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &barrier;
  vkCmdPipelineBarrier2(cmd, &dependency);
}

VkShaderModule loadShader(VkDevice device, const std::string &name) {
  const std::string path = (shaderDirectory() / (name + ".spv")).string();
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) {
    throw std::runtime_error("cannot open shader " + path);
  }

  std::vector<uint32_t> code(static_cast<size_t>(file.tellg()) /
                             sizeof(uint32_t));
  file.seekg(0);
  file.read(reinterpret_cast<char *>(code.data()),
            static_cast<std::streamsize>(code.size() * sizeof(uint32_t)));

  VkShaderModuleCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  info.codeSize = code.size() * sizeof(uint32_t);
  info.pCode = code.data();

  VkShaderModule module = VK_NULL_HANDLE;
  check(vkCreateShaderModule(device, &info, nullptr, &module),
        "vkCreateShaderModule");
  return module;
}

// Lets rays use opacity micromaps in the shaders built for it (MICROMAPS): constant 90.
const VkSpecializationInfo &micromapSwitch() {
  static const VkBool32 on = VK_TRUE;
  static const VkSpecializationMapEntry entry{90, 0, sizeof(VkBool32)};
  static const VkSpecializationInfo info{1, &entry, sizeof(on), &on};
  return info;
}

VkPipeline buildGraphicsPipeline(VkDevice device, const PipelineDesc &desc) {
  VkShaderModule vertModule = loadShader(
      device, desc.meshShader ? desc.meshShader : desc.vertexShader);
  VkShaderModule fragModule =
      desc.fragmentShader ? loadShader(device, desc.fragmentShader) : VK_NULL_HANDLE;

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage =
      desc.meshShader ? VK_SHADER_STAGE_MESH_BIT_EXT : VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertModule;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = fragModule;
  stages[1].pName = "main";
  stages[1].pSpecializationInfo = &micromapSwitch();

  // Vertices are read in the shader through a buffer address ("vertex
  // pulling"), so the fixed-function vertex input stays empty.
  VkPipelineVertexInputStateCreateInfo vertexInput{};
  vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

  VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
  inputAssembly.sType =
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

  VkPipelineViewportStateCreateInfo viewportState{};
  viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  viewportState.viewportCount = 1;
  viewportState.scissorCount = 1;

  VkPipelineRasterizationStateCreateInfo rasterizer{};
  rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
  rasterizer.cullMode = VK_CULL_MODE_NONE;
  rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  rasterizer.lineWidth = 1.0f;
  rasterizer.depthBiasEnable = desc.dynamicDepthBias;

  VkPipelineMultisampleStateCreateInfo multisample{};
  multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

  // Reverse-Z: nearer surfaces have larger depth values.
  VkPipelineDepthStencilStateCreateInfo depthStencil{};
  depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  const bool depthTest =
      desc.depthTest && desc.depthFormat != VK_FORMAT_UNDEFINED;
  depthStencil.depthTestEnable = depthTest;
  depthStencil.depthWriteEnable =
      depthTest && !desc.alphaBlend && !desc.depthEqualNoWrite;
  depthStencil.depthCompareOp = desc.depthEqualNoWrite
                                    ? VK_COMPARE_OP_EQUAL
                                    : VK_COMPARE_OP_GREATER_OR_EQUAL;

  VkPipelineColorBlendAttachmentState blendAttachment{};
  blendAttachment.colorWriteMask =
      VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
      VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  std::vector<VkPipelineColorBlendAttachmentState> blendAttachments(
      desc.colorFormats.size(), blendAttachment);
  if (desc.alphaBlend) {
    VkPipelineColorBlendAttachmentState &color = blendAttachments[0];
    color.blendEnable = VK_TRUE;
    color.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    color.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    color.colorBlendOp = VK_BLEND_OP_ADD;
    color.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    color.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    color.alphaBlendOp = VK_BLEND_OP_ADD;
    // Attachment 1 (motion) stays untouched; attachment 2 is the
    // transparency mask, the most covering blended surface wins.
    for (size_t i = 1; i < blendAttachments.size(); ++i) {
      blendAttachments[i].colorWriteMask = 0;
    }
    if (blendAttachments.size() > 2) {
      VkPipelineColorBlendAttachmentState &mask = blendAttachments[2];
      mask.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
      mask.blendEnable = VK_TRUE;
      mask.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
      mask.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
      mask.colorBlendOp = VK_BLEND_OP_MAX;
      mask.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      mask.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      mask.alphaBlendOp = VK_BLEND_OP_MAX;
    }
    // Attachment 6, the sun light: the surface behind shows through by
    // (1 - coverage), and so does its sun.
    if (blendAttachments.size() > 6) {
      VkPipelineColorBlendAttachmentState &sun = blendAttachments[6];
      sun.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT;
      sun.blendEnable = VK_TRUE;
      sun.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
      sun.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      sun.colorBlendOp = VK_BLEND_OP_ADD;
      sun.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
      sun.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      sun.alphaBlendOp = VK_BLEND_OP_ADD;
    }
  } else if (blendAttachments.size() > 2) {
    blendAttachments[2].colorWriteMask = 0;
  }

  if (desc.noColorWrites) {
    for (auto &attachment : blendAttachments) {
      attachment.colorWriteMask = 0;
    }
  }
  for (size_t i = 0; i < blendAttachments.size(); ++i) {
    if ((desc.colorWriteMaskBits >> i & 1u) == 0) {
      blendAttachments[i].colorWriteMask = 0;
    }
  }

  VkPipelineColorBlendStateCreateInfo colorBlend{};
  colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  colorBlend.attachmentCount = static_cast<uint32_t>(blendAttachments.size());
  colorBlend.pAttachments = blendAttachments.data();

  // Viewport and scissor are set per frame, so a resize doesn't need a new
  // pipeline.
  VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                    VK_DYNAMIC_STATE_SCISSOR,
                                    VK_DYNAMIC_STATE_CULL_MODE,
                                    VK_DYNAMIC_STATE_DEPTH_BIAS};
  VkPipelineDynamicStateCreateInfo dynamicState{};
  dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynamicState.dynamicStateCount = 2 + (desc.dynamicCullMode ? 1 : 0);
  if (desc.dynamicDepthBias) {
    dynamicStates[dynamicState.dynamicStateCount++] = VK_DYNAMIC_STATE_DEPTH_BIAS;
  }
  dynamicState.pDynamicStates = dynamicStates;

  VkPipelineRenderingCreateInfo renderingInfo{};
  renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
  renderingInfo.colorAttachmentCount =
      static_cast<uint32_t>(desc.colorFormats.size());
  renderingInfo.pColorAttachmentFormats = desc.colorFormats.data();
  renderingInfo.depthAttachmentFormat = desc.depthFormat;

  VkGraphicsPipelineCreateInfo pipelineInfo{};
  pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pipelineInfo.pNext = &renderingInfo;
  pipelineInfo.stageCount = desc.fragmentShader ? 2 : 1;
  pipelineInfo.pStages = stages;
  // Mesh pipelines have no vertex input or input assembly.
  pipelineInfo.pVertexInputState = desc.meshShader ? nullptr : &vertexInput;
  pipelineInfo.pInputAssemblyState = desc.meshShader ? nullptr : &inputAssembly;
  pipelineInfo.pViewportState = &viewportState;
  pipelineInfo.pRasterizationState = &rasterizer;
  pipelineInfo.pMultisampleState = &multisample;
  pipelineInfo.pDepthStencilState = &depthStencil;
  pipelineInfo.pColorBlendState = &colorBlend;
  pipelineInfo.pDynamicState = &dynamicState;
  pipelineInfo.layout = desc.layout;

  VkPipeline pipeline = VK_NULL_HANDLE;
  VkResult result = vkCreateGraphicsPipelines(device, gPipelineCache, 1,
                                              &pipelineInfo, nullptr, &pipeline);
  vkDestroyShaderModule(device, vertModule, nullptr);
  if (fragModule) {
    vkDestroyShaderModule(device, fragModule, nullptr);
  }
  check(result, "vkCreateGraphicsPipelines");
  return pipeline;
}

VkPipeline buildComputePipeline(VkDevice device, const char *shader, VkPipelineLayout layout) {
  VkShaderModule module = loadShader(device, shader);

  VkComputePipelineCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = module;
  info.stage.pName = "main";
  info.stage.pSpecializationInfo = &micromapSwitch();
  info.layout = layout;

  VkPipeline pipeline = VK_NULL_HANDLE;
  VkResult result = vkCreateComputePipelines(device, gPipelineCache, 1, &info,
                                             nullptr, &pipeline);
  vkDestroyShaderModule(device, module, nullptr);
  check(result, "vkCreateComputePipelines");
  return pipeline;
}

VkPipeline createRayPipeline(const vkb::Device &device, const vkb::DispatchTable &dispatch, const char *shader, VkPipelineLayout layout) {
  const VkShaderModule module = loadShader(device.device, shader);
  VkPipelineShaderStageCreateInfo stage{};
  stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stage.stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR;
  stage.module = module;
  stage.pName = "main";
  stage.pSpecializationInfo = &micromapSwitch();
  VkRayTracingShaderGroupCreateInfoKHR group{};
  group.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
  group.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
  group.generalShader = 0;
  group.closestHitShader = group.anyHitShader = group.intersectionShader = VK_SHADER_UNUSED_KHR;
  VkRayTracingPipelineCreateInfoKHR info{};
  info.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
  info.stageCount = 1;
  info.pStages = &stage;
  info.groupCount = 1;
  info.pGroups = &group;
  info.maxPipelineRayRecursionDepth = 1;
  info.layout = layout;
  VkPipeline pipeline = VK_NULL_HANDLE;
  const VkResult result = dispatch.createRayTracingPipelinesKHR(VK_NULL_HANDLE, gPipelineCache, 1, &info, nullptr, &pipeline);
  vkDestroyShaderModule(device.device, module, nullptr);
  check(result, "vkCreateRayTracingPipelinesKHR");
  return pipeline;
}

} // namespace meridian
