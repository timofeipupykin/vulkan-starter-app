#pragma once

#include "graphics.hpp"

namespace graphics {

struct Texture {
	VkImage image{};
	VmaAllocation allocation{};
	VkImageView view{};
	VkSampler sampler{};
};

// Uploads both mesh buffers and the albedo image before the first frame.
bool uploadScene(const void* vertices, VkDeviceSize vertex_bytes, const void* indices,
                 VkDeviceSize index_bytes, Buffer& vertex, Buffer& index, Texture& texture);
void destroyTexture(Texture& texture);

} // namespace graphics
