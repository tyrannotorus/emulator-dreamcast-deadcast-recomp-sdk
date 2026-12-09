// Vulkan for the renderer. A NextUI handheld build (DREAM_VK_RUNTIME, with VK_NO_PROTOTYPES) links no Vulkan
// loader, which not every handheld has (an H700 has none): it opens the driver as it starts (vulkan_loader.cpp), and
// the functions it calls are pointers by their own names, filled by load_global() and then load_instance(). Other
// builds link the loader as usual and use its prototypes.
#pragma once

#include <vulkan/vulkan.h>

#if defined(DREAM_VK_RUNTIME)
#include <string>

// What the driver gives before there is an instance
#define DREAM_VK_GLOBAL(X) X(vkCreateInstance) X(vkEnumerateInstanceExtensionProperties)
// Everything else the renderer calls, through the instance
#define DREAM_VK_INSTANCE(X) \
    X(vkAcquireNextImageKHR) X(vkAllocateCommandBuffers) X(vkAllocateDescriptorSets) \
    X(vkAllocateMemory) X(vkBeginCommandBuffer) X(vkBindBufferMemory) \
    X(vkBindImageMemory) X(vkCmdBeginRenderPass) X(vkCmdBindDescriptorSets) \
    X(vkCmdBindIndexBuffer) X(vkCmdBindPipeline) X(vkCmdBindVertexBuffers) \
    X(vkCmdBlitImage) X(vkCmdClearColorImage) X(vkCmdCopyBuffer) \
    X(vkCmdCopyBufferToImage) X(vkCmdCopyImageToBuffer) X(vkCmdDraw) \
    X(vkCmdDrawIndexed) X(vkCmdEndRenderPass) X(vkCmdPipelineBarrier) \
    X(vkCmdPushConstants) X(vkCmdSetScissor) X(vkCmdSetViewport) \
    X(vkCreateBuffer) X(vkCreateCommandPool) X(vkCreateDescriptorPool) \
    X(vkCreateDescriptorSetLayout) X(vkCreateDevice) X(vkCreateFence) \
    X(vkCreateFramebuffer) X(vkCreateGraphicsPipelines) X(vkCreateImage) \
    X(vkCreateImageView) X(vkCreatePipelineCache) X(vkCreatePipelineLayout) \
    X(vkCreateRenderPass) X(vkCreateSampler) X(vkCreateSemaphore) \
    X(vkCreateShaderModule) X(vkCreateSwapchainKHR) X(vkDestroyBuffer) \
    X(vkDestroyCommandPool) X(vkDestroyDescriptorPool) X(vkDestroyDescriptorSetLayout) \
    X(vkDestroyDevice) X(vkDestroyFence) X(vkDestroyFramebuffer) \
    X(vkDestroyImage) X(vkDestroyImageView) X(vkDestroyInstance) \
    X(vkDestroyPipeline) X(vkDestroyPipelineCache) X(vkDestroyPipelineLayout) \
    X(vkDestroyRenderPass) X(vkDestroySampler) X(vkDestroySemaphore) \
    X(vkDestroyShaderModule) X(vkDestroySurfaceKHR) X(vkDestroySwapchainKHR) \
    X(vkDeviceWaitIdle) X(vkEndCommandBuffer) X(vkEnumerateDeviceExtensionProperties) \
    X(vkEnumeratePhysicalDevices) X(vkFlushMappedMemoryRanges) X(vkFreeDescriptorSets) \
    X(vkFreeMemory) X(vkGetBufferMemoryRequirements) X(vkGetDeviceProcAddr) \
    X(vkGetDeviceQueue) X(vkGetImageMemoryRequirements) X(vkGetImageSubresourceLayout) \
    X(vkGetPhysicalDeviceFeatures) X(vkGetPhysicalDeviceFormatProperties) X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPipelineCacheData) X(vkGetSwapchainImagesKHR) \
    X(vkInvalidateMappedMemoryRanges) X(vkMapMemory) X(vkQueuePresentKHR) \
    X(vkQueueSubmit) X(vkResetCommandBuffer) X(vkResetFences) \
    X(vkUnmapMemory) X(vkUpdateDescriptorSets) X(vkWaitForFences)

#define DREAM_VK_DECLARE(name) extern PFN_##name name;
DREAM_VK_GLOBAL(DREAM_VK_DECLARE)
DREAM_VK_INSTANCE(DREAM_VK_DECLARE)
#undef DREAM_VK_DECLARE

namespace dream::render::vk {

// The driver opened, its global functions found. The one Deadcast names in DEADCAST_VULKAN_DRIVER (a driver's own
// library, opened without a loader: the H700's), else the system's loader, libvulkan.so.1 (the Brick's). False, and
// why in `error`, without one.
bool load_global(std::string& error);
// The rest, once the instance is made
void load_instance(VkInstance instance);

}  // namespace dream::render::vk
#endif
