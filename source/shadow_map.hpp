#pragma once

#include "scene_upload.hpp"

namespace graphics {

struct ShadowMap {
	static constexpr VkExtent2D extent{1024, 1024};
	Texture texture;
	VkFormat format = VK_FORMAT_UNDEFINED;
	VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;

	bool create();
	void begin(VkCommandBuffer cb);
	void end(VkCommandBuffer cb);
};

} // namespace graphics
