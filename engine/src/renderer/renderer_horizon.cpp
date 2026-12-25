#include "land_horizon.h"
#include "pipeline_registry.h"
#include "vulkan_util.h"

namespace meridian {

LandHorizon::LandHorizon(Renderer::Impl &renderer) : r(renderer) {
  buffer = r.createBuffer(VkDeviceSize{kDirections} * kRings * sizeof(float), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0);
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GpuHorizonPush)};
  VkPipelineLayoutCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  info.setLayoutCount = 1;
  info.pSetLayouts = &r.materialSetLayout;
  info.pushConstantRangeCount = 1;
  info.pPushConstantRanges = &push;
  check(vkCreatePipelineLayout(r.device.device, &info, nullptr, &layout), "vkCreatePipelineLayout");
  look = createComputePipeline(r.device.device, "land_horizon.comp", layout);
}

LandHorizon::~LandHorizon() {
  r.destroyBuffer(buffer);
  destroyPipeline(r.device.device, look);
  vkDestroyPipelineLayout(r.device.device, layout, nullptr);
}

void LandHorizon::record(VkCommandBuffer cmd, Vec3 eye) {
  GpuHorizonPush push;
  push.make = r.landMake();
  push.horizon = buffer.address;
  push.eye[0] = eye.x;
  push.eye[1] = eye.y;
  push.eye[2] = eye.z;
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, look);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &r.materialSet, 0, nullptr);
  vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  vkCmdDispatch(cmd, kDirections / 32, 1, 1);
}

} // namespace meridian
