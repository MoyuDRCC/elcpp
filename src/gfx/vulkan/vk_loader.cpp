#include "vk_loader.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace el::vk {
namespace {

template <typename Fn>
bool fetchInst(const VkDispatch& vk, VkInstance inst, const char* name, Fn& out) {
    out = reinterpret_cast<Fn>(vk.getInstanceProcAddr(inst, name));
    return out != nullptr;
}

template <typename Fn>
bool fetchDev(const VkDispatch& vk, VkDevice dev, const char* name, Fn& out) {
    out = reinterpret_cast<Fn>(vk.getDeviceProcAddr(dev, name));
    return out != nullptr;
}

}  // namespace

bool VkDispatch::loadLibrary() {
    if (library) return true;
#if defined(_WIN32)
    HMODULE mod = LoadLibraryW(L"vulkan-1.dll");
    if (!mod) return false;
    getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(mod, "vkGetInstanceProcAddr"));
    if (!getInstanceProcAddr) {
        FreeLibrary(mod);
        return false;
    }
    library = mod;
#else
    void* mod = dlopen("libvulkan.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!mod) mod = dlopen("libvulkan.so", RTLD_LAZY | RTLD_LOCAL);
    if (!mod) return false;
    getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(mod, "vkGetInstanceProcAddr"));
    if (!getInstanceProcAddr) {
        dlclose(mod);
        return false;
    }
    library = mod;
#endif
    return fetchInst(*this, nullptr, "vkCreateInstance", createInstance) &&
           fetchInst(*this, nullptr, "vkEnumerateInstanceExtensionProperties", enumerateInstanceExtensionProperties);
}

bool VkDispatch::loadInstance(VkInstance instance) {
    if (!instance || !getInstanceProcAddr) return false;
    bool ok = true;
    ok &= fetchInst(*this, instance, "vkDestroyInstance", destroyInstance);
    ok &= fetchInst(*this, instance, "vkEnumeratePhysicalDevices", enumeratePhysicalDevices);
    ok &= fetchInst(*this, instance, "vkGetPhysicalDeviceProperties", getPhysicalDeviceProperties);
    ok &= fetchInst(*this, instance, "vkGetPhysicalDeviceFeatures", getPhysicalDeviceFeatures);
    ok &= fetchInst(*this, instance, "vkGetPhysicalDeviceMemoryProperties", getPhysicalDeviceMemoryProperties);
    ok &= fetchInst(*this, instance, "vkGetPhysicalDeviceFormatProperties", getPhysicalDeviceFormatProperties);
    ok &= fetchInst(*this, instance, "vkGetPhysicalDeviceQueueFamilyProperties", getPhysicalDeviceQueueFamilyProperties);
    ok &= fetchInst(*this, instance, "vkEnumerateDeviceExtensionProperties", enumerateDeviceExtensionProperties);
    ok &= fetchInst(*this, instance, "vkCreateDevice", createDevice);
    ok &= fetchInst(*this, instance, "vkGetDeviceProcAddr", getDeviceProcAddr);
    ok &= fetchInst(*this, instance, "vkDestroySurfaceKHR", destroySurfaceKHR);
    ok &= fetchInst(*this, instance, "vkGetPhysicalDeviceSurfaceSupportKHR", getPhysicalDeviceSurfaceSupportKHR);
    ok &= fetchInst(*this, instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", getPhysicalDeviceSurfaceCapabilitiesKHR);
    ok &= fetchInst(*this, instance, "vkGetPhysicalDeviceSurfaceFormatsKHR", getPhysicalDeviceSurfaceFormatsKHR);
    ok &= fetchInst(*this, instance, "vkGetPhysicalDeviceSurfacePresentModesKHR", getPhysicalDeviceSurfacePresentModesKHR);
#if defined(_WIN32)
    fetchInst(*this, instance, "vkCreateWin32SurfaceKHR", createWin32SurfaceKHR);
#else
    fetchInst(*this, instance, "vkCreateXlibSurfaceKHR", createXlibSurfaceKHR);
#endif
    return ok;
}

bool VkDispatch::loadDevice(VkDevice device) {
    if (!device || !getDeviceProcAddr) return false;
    bool ok = true;
    ok &= fetchDev(*this, device, "vkDestroyDevice", destroyDevice);
    ok &= fetchDev(*this, device, "vkGetDeviceQueue", getDeviceQueue);
    ok &= fetchDev(*this, device, "vkDeviceWaitIdle", deviceWaitIdle);
    ok &= fetchDev(*this, device, "vkCreateSwapchainKHR", createSwapchainKHR);
    ok &= fetchDev(*this, device, "vkDestroySwapchainKHR", destroySwapchainKHR);
    ok &= fetchDev(*this, device, "vkGetSwapchainImagesKHR", getSwapchainImagesKHR);
    ok &= fetchDev(*this, device, "vkAcquireNextImageKHR", acquireNextImageKHR);
    ok &= fetchDev(*this, device, "vkQueuePresentKHR", queuePresentKHR);
    ok &= fetchDev(*this, device, "vkAllocateMemory", allocateMemory);
    ok &= fetchDev(*this, device, "vkFreeMemory", freeMemory);
    ok &= fetchDev(*this, device, "vkMapMemory", mapMemory);
    ok &= fetchDev(*this, device, "vkUnmapMemory", unmapMemory);
    ok &= fetchDev(*this, device, "vkCreateBuffer", createBuffer);
    ok &= fetchDev(*this, device, "vkDestroyBuffer", destroyBuffer);
    ok &= fetchDev(*this, device, "vkGetBufferMemoryRequirements", getBufferMemoryRequirements);
    ok &= fetchDev(*this, device, "vkBindBufferMemory", bindBufferMemory);
    ok &= fetchDev(*this, device, "vkCreateImage", createImage);
    ok &= fetchDev(*this, device, "vkDestroyImage", destroyImage);
    ok &= fetchDev(*this, device, "vkGetImageMemoryRequirements", getImageMemoryRequirements);
    ok &= fetchDev(*this, device, "vkBindImageMemory", bindImageMemory);
    ok &= fetchDev(*this, device, "vkCreateImageView", createImageView);
    ok &= fetchDev(*this, device, "vkDestroyImageView", destroyImageView);
    ok &= fetchDev(*this, device, "vkCreateSampler", createSampler);
    ok &= fetchDev(*this, device, "vkDestroySampler", destroySampler);
    ok &= fetchDev(*this, device, "vkCreateShaderModule", createShaderModule);
    ok &= fetchDev(*this, device, "vkDestroyShaderModule", destroyShaderModule);
    ok &= fetchDev(*this, device, "vkCreateDescriptorSetLayout", createDescriptorSetLayout);
    ok &= fetchDev(*this, device, "vkDestroyDescriptorSetLayout", destroyDescriptorSetLayout);
    ok &= fetchDev(*this, device, "vkCreateDescriptorPool", createDescriptorPool);
    ok &= fetchDev(*this, device, "vkDestroyDescriptorPool", destroyDescriptorPool);
    ok &= fetchDev(*this, device, "vkAllocateDescriptorSets", allocateDescriptorSets);
    ok &= fetchDev(*this, device, "vkFreeDescriptorSets", freeDescriptorSets);
    ok &= fetchDev(*this, device, "vkUpdateDescriptorSets", updateDescriptorSets);
    ok &= fetchDev(*this, device, "vkCreatePipelineLayout", createPipelineLayout);
    ok &= fetchDev(*this, device, "vkDestroyPipelineLayout", destroyPipelineLayout);
    ok &= fetchDev(*this, device, "vkCreatePipelineCache", createPipelineCache);
    ok &= fetchDev(*this, device, "vkDestroyPipelineCache", destroyPipelineCache);
    ok &= fetchDev(*this, device, "vkGetPipelineCacheData", getPipelineCacheData);
    ok &= fetchDev(*this, device, "vkCreateRenderPass", createRenderPass);
    ok &= fetchDev(*this, device, "vkDestroyRenderPass", destroyRenderPass);
    ok &= fetchDev(*this, device, "vkCreateFramebuffer", createFramebuffer);
    ok &= fetchDev(*this, device, "vkDestroyFramebuffer", destroyFramebuffer);
    ok &= fetchDev(*this, device, "vkCreateGraphicsPipelines", createGraphicsPipelines);
    ok &= fetchDev(*this, device, "vkDestroyPipeline", destroyPipeline);
    ok &= fetchDev(*this, device, "vkCreateCommandPool", createCommandPool);
    ok &= fetchDev(*this, device, "vkDestroyCommandPool", destroyCommandPool);
    ok &= fetchDev(*this, device, "vkAllocateCommandBuffers", allocateCommandBuffers);
    ok &= fetchDev(*this, device, "vkResetCommandBuffer", resetCommandBuffer);
    ok &= fetchDev(*this, device, "vkBeginCommandBuffer", beginCommandBuffer);
    ok &= fetchDev(*this, device, "vkEndCommandBuffer", endCommandBuffer);
    ok &= fetchDev(*this, device, "vkCreateSemaphore", createSemaphore);
    ok &= fetchDev(*this, device, "vkDestroySemaphore", destroySemaphore);
    ok &= fetchDev(*this, device, "vkCreateFence", createFence);
    ok &= fetchDev(*this, device, "vkDestroyFence", destroyFence);
    ok &= fetchDev(*this, device, "vkWaitForFences", waitForFences);
    ok &= fetchDev(*this, device, "vkResetFences", resetFences);
    ok &= fetchDev(*this, device, "vkQueueSubmit", queueSubmit);
    ok &= fetchDev(*this, device, "vkCmdBeginRenderPass", cmdBeginRenderPass);
    ok &= fetchDev(*this, device, "vkCmdEndRenderPass", cmdEndRenderPass);
    ok &= fetchDev(*this, device, "vkCmdBindPipeline", cmdBindPipeline);
    ok &= fetchDev(*this, device, "vkCmdSetViewport", cmdSetViewport);
    ok &= fetchDev(*this, device, "vkCmdSetScissor", cmdSetScissor);
    ok &= fetchDev(*this, device, "vkCmdBindDescriptorSets", cmdBindDescriptorSets);
    ok &= fetchDev(*this, device, "vkCmdPushConstants", cmdPushConstants);
    ok &= fetchDev(*this, device, "vkCmdBindVertexBuffers", cmdBindVertexBuffers);
    ok &= fetchDev(*this, device, "vkCmdDraw", cmdDraw);
    ok &= fetchDev(*this, device, "vkCmdPipelineBarrier", cmdPipelineBarrier);
    ok &= fetchDev(*this, device, "vkCmdCopyBufferToImage", cmdCopyBufferToImage);
    ok &= fetchDev(*this, device, "vkCmdClearColorImage", cmdClearColorImage);
    return ok;
}

void VkDispatch::unload() {
    if (!library) return;
#if defined(_WIN32)
    FreeLibrary(static_cast<HMODULE>(library));
#else
    dlclose(library);
#endif
    *this = VkDispatch{};
}

}  // namespace el::vk
