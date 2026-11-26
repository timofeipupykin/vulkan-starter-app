#pragma once

#include <vulkan/vulkan_core.h>

#include <vk_mem_alloc.h>

namespace graphics {

struct Buffer {
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;
};

// Reads SPIR-V file (path is relative to the working directory)
VkShaderModule createShaderModule(const char* path);

// Creates host-visible storage by default, or GPU storage for transfer destinations
Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool device_local = false);
bool uploadToBuffer(const Buffer& buffer, const void* data, VkDeviceSize size, VkDeviceSize offset = 0);
void destroyBuffer(Buffer& buffer);

} // namespace graphics
