#include "shadow_map.hpp"
#include "graphics_internal.hpp"

#include <array>
#include <iostream>

namespace graphics {

constexpr VkImageSubresourceRange depth_range{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
constexpr VkPipelineStageFlags depth_tests =
	VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
constexpr VkImageLayout attachment_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
constexpr VkImageLayout sampled_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

bool ShadowMap::create(uint32_t resolution) {
	extent = {resolution, resolution};
	auto& ctx = internal::context;
	constexpr VkFormatFeatureFlags2 required = VK_FORMAT_FEATURE_2_DEPTH_STENCIL_ATTACHMENT_BIT |
		VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT;
	for (auto candidate : std::array{VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
		VkFormatProperties3 features{.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
		VkFormatProperties2 properties{.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &features};
		vkGetPhysicalDeviceFormatProperties2(ctx.physical_device, candidate, &properties);
		if ((features.optimalTilingFeatures & required) == required) {
			format = candidate;
			break;
		}
	}
	if (format == VK_FORMAT_UNDEFINED) {
		std::cerr << "No depth attachment format supports shadow comparison sampling\n";
		return false;
	}

	const VkImageCreateInfo image{
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
		.format = format, .extent = {extent.width, extent.height, 1},
		.mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
	};
	const VmaAllocationCreateInfo allocation{
		.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
	};
	if (vmaCreateImage(ctx.allocator, &image, &allocation, &texture.image,
	                   &texture.allocation, nullptr) != VK_SUCCESS) return false;
	const VkImageViewCreateInfo view{
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = texture.image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = depth_range,
	};
	if (vkCreateImageView(ctx.device, &view, nullptr, &texture.view) != VK_SUCCESS) return false;
	const VkSamplerCreateInfo sampler{
		.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		.magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.compareEnable = VK_TRUE, .compareOp = VK_COMPARE_OP_LESS,
	};
	return vkCreateSampler(ctx.device, &sampler, nullptr, &texture.sampler) == VK_SUCCESS;
}

void ShadowMap::begin(VkCommandBuffer cb) {
	const bool first = layout == VK_IMAGE_LAYOUT_UNDEFINED;
	const VkImageMemoryBarrier barrier{
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.srcAccessMask = first ? VkAccessFlags{} : VkAccessFlags{VK_ACCESS_SHADER_READ_BIT},
		.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
		.oldLayout = layout, .newLayout = attachment_layout,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = texture.image, .subresourceRange = depth_range,
	};
	vkCmdPipelineBarrier(cb, first ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
	                     depth_tests, 0, 0, nullptr, 0, nullptr, 1, &barrier);
	const VkRenderingAttachmentInfo attachment{
		.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
		.imageView = texture.view, .imageLayout = attachment_layout,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		.clearValue = {.depthStencil = {1.0f, 0}},
	};
	const VkRenderingInfo rendering{
		.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, extent},
		.layerCount = 1, .pDepthAttachment = &attachment,
	};
	vkCmdBeginRendering(cb, &rendering);
	layout = attachment_layout;
}

void ShadowMap::end(VkCommandBuffer cb) {
	vkCmdEndRendering(cb);
	const VkImageMemoryBarrier barrier{
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
		.oldLayout = layout, .newLayout = sampled_layout,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = texture.image, .subresourceRange = depth_range,
	};
	vkCmdPipelineBarrier(cb, depth_tests, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
	                     0, 0, nullptr, 0, nullptr, 1, &barrier);
	layout = sampled_layout;
}
} // namespace graphics
