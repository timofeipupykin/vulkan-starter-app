#pragma once

#include "scene_upload.hpp"

namespace graphics {

struct ShadowMap {
	VkExtent2D extent{};
	Texture texture;
	VkFormat format = VK_FORMAT_UNDEFINED;
	VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;

	bool create(uint32_t resolution);
	void begin(VkCommandBuffer cb);
	void end(VkCommandBuffer cb);
};

} // namespace graphics
