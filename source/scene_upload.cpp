#include "scene_upload.hpp"
#include "graphics_internal.hpp"

#include <iostream>
#include <memory>

#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace graphics {
namespace {
using internal::context;

bool createImage(VkExtent3D extent, Texture& texture) {
	const VkImageCreateInfo info{
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = VK_FORMAT_R8G8B8A8_SRGB,
		.extent = extent,
		.mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
	};
	const VmaAllocationCreateInfo allocation{
		.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
		.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
	};
	if (vmaCreateImage(context.allocator, &info, &allocation, &texture.image,
	                   &texture.allocation, nullptr) != VK_SUCCESS) return false;

	const VkImageViewCreateInfo view{
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = texture.image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = info.format,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	if (vkCreateImageView(context.device, &view, nullptr, &texture.view) != VK_SUCCESS) return false;

	const VkSamplerCreateInfo sampler{
		.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		.magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	};
	return vkCreateSampler(context.device, &sampler, nullptr, &texture.sampler) == VK_SUCCESS;
}

// Staging storage and commands only live until the startup submission completes.
struct Transfer {
	Buffer staging;
	VkCommandPool pool{};
	VkFence fence{};
	~Transfer() {
		vkDestroyFence(context.device, fence, nullptr);
		vkDestroyCommandPool(context.device, pool, nullptr);
		destroyBuffer(staging);
	}
};
} // namespace

bool uploadScene(const void* vertices, VkDeviceSize vertex_bytes, const void* indices,
                 VkDeviceSize index_bytes, Buffer& vertex, Buffer& index, Texture& texture) {
	constexpr char path[] = "assets/obama.png";
	int width, height, channels;
	std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
		stbi_load(path, &width, &height, &channels, STBI_rgb_alpha), stbi_image_free);
	if (!pixels) {
		std::cerr << path << ": " << stbi_failure_reason() << '\n';
		return false;
	}
	const VkExtent3D extent{uint32_t(width), uint32_t(height), 1};
	const VkDeviceSize pixel_bytes = VkDeviceSize(width) * height * 4;
	const VkDeviceSize pixel_offset = vertex_bytes + index_bytes; // both multiples of 4
	Transfer transfer;
	transfer.staging = createBuffer(pixel_offset + pixel_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
	vertex = createBuffer(vertex_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
	index = createBuffer(index_bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
	if (!transfer.staging.buffer || !vertex.buffer || !index.buffer || !createImage(extent, texture)) return false;
	if (!uploadToBuffer(transfer.staging, vertices, vertex_bytes) ||
	    !uploadToBuffer(transfer.staging, indices, index_bytes, vertex_bytes) ||
	    !uploadToBuffer(transfer.staging, pixels.get(), pixel_bytes, pixel_offset)) return false;
	pixels.reset();

	const VkCommandPoolCreateInfo pool{
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
		.queueFamilyIndex = context.graphics_queue_index,
	};
	if (vkCreateCommandPool(context.device, &pool, nullptr, &transfer.pool) != VK_SUCCESS) return false;
	const VkCommandBufferAllocateInfo alloc{
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = transfer.pool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
	};
	VkCommandBuffer cb;
	if (vkAllocateCommandBuffers(context.device, &alloc, &cb) != VK_SUCCESS) return false;
	const VkCommandBufferBeginInfo begin{
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
	};
	if (vkBeginCommandBuffer(cb, &begin) != VK_SUCCESS) return false;

	const VkBufferCopy vertices_copy{0, 0, vertex_bytes}, indices_copy{vertex_bytes, 0, index_bytes};
	vkCmdCopyBuffer(cb, transfer.staging.buffer, vertex.buffer, 1, &vertices_copy);
	vkCmdCopyBuffer(cb, transfer.staging.buffer, index.buffer, 1, &indices_copy);
	VkImageMemoryBarrier image{
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = texture.image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
	                     0, 0, nullptr, 0, nullptr, 1, &image);
	const VkBufferImageCopy copy{
		.bufferOffset = pixel_offset, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
		.imageExtent = extent,
	};
	vkCmdCopyBufferToImage(cb, transfer.staging.buffer, texture.image, image.newLayout, 1, &copy);

	const VkMemoryBarrier mesh{
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT,
	};
	image.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	image.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	image.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	image.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
	                     VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
	                     0, 1, &mesh, 0, nullptr, 1, &image);
	if (vkEndCommandBuffer(cb) != VK_SUCCESS) return false;
	const VkFenceCreateInfo fence{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	if (vkCreateFence(context.device, &fence, nullptr, &transfer.fence) != VK_SUCCESS) return false;
	const VkSubmitInfo submit{
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb,
	};
	if (vkQueueSubmit(context.graphics_queue, 1, &submit, transfer.fence) != VK_SUCCESS) return false;
	return vkWaitForFences(context.device, 1, &transfer.fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
}

void destroyTexture(Texture& texture) {
	vkDestroySampler(context.device, texture.sampler, nullptr);
	vkDestroyImageView(context.device, texture.view, nullptr);
	vmaDestroyImage(context.allocator, texture.image, texture.allocation);
	texture = {};
}
} // namespace graphics
