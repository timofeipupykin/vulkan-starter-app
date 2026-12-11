#include "application.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <iostream>
#include <utility>
#include <vector>

#include <imgui.h>

#include "graphics.hpp"
#include "math.hpp"
#include "shadow_map.hpp"

namespace application {

namespace {

struct Vertex {
	math::vec3 position;
	math::vec3 normal;
	float u, v;
};

// Must match shaders/uniforms.glsl (std140 layout).
// vec3 is aligned to 16 bytes but takes 12, so a float fits right after it; otherwise padding is needed.
struct Uniforms {
	math::mat4 model;            //   0
	math::mat4 view_projection;  //  64
	math::vec3 camera_position;  // 128
	float _pad0;                 // 140: next vec3 must start at 144
	math::vec3 ambient_color;    // 144
	float ambient_intensity;     // 156
	math::vec3 light_direction;  // 160: where the light goes, unit length
	float light_intensity;       // 172
	math::vec3 light_color;      // 176
	float _pad1;                 // 188
	math::vec3 specular_color;   // 192
	float shininess;             // 204
	math::mat4 light_view_projection;
	float material[4];           // RGB albedo, texture weight
};

static_assert(sizeof(Uniforms) == 288);
static_assert(offsetof(Uniforms, camera_position) == 128);
static_assert(offsetof(Uniforms, ambient_color) == 144);
static_assert(offsetof(Uniforms, light_direction) == 160);
static_assert(offsetof(Uniforms, light_color) == 176);
static_assert(offsetof(Uniforms, specular_color) == 192);

static_assert(offsetof(Uniforms, light_view_projection) == 208);
static_assert(offsetof(Uniforms, material) == 272);

struct Camera {
	math::vec3 position = {0.0f, 2.0f, 6.0f};
	float yaw_deg = 0.0f;     // rotation around Y: 0 looks along -Z, > 0 turns left
	float pitch_deg = -18.0f; // > 0 looks up, < 0 looks down
	float fov_deg = 60.0f;
};

// Parameters controlled from the UI
float clear_color[3] = {0.1f, 0.1f, 0.12f};
float rotation_speed = 0.5f; // radians per second

Camera camera;

math::vec3 ambient_color = {1.0f, 1.0f, 1.0f};
float ambient_intensity = 0.32f;

math::vec3 light_direction = {-1.5f, -1.0f, -0.5f}; // normalized in update()
math::vec3 light_color = {1.0f, 0.95f, 0.9f};
float light_intensity = 1.0f;

math::vec3 specular_color = {0.5f, 0.5f, 0.5f};
float shininess = 64.0f;

float rotation_angle = 0.0f;
double previous_time = -1.0;

struct SceneObject {
	uint32_t first_index;
	uint32_t index_count;
	float x;
	bool floor;
};
SceneObject objects[3];
graphics::ShadowMap shadow_map;
int shadow_resolution_level = 2; // 256 << 2 = 1024 pixels
bool shadow_resize_failed = false;
float shadow_half_width = 8.0f;
float depth_bias = 2.0f;

Uniforms uniforms;
graphics::Texture portrait;
uint32_t uniform_stride;

graphics::Buffer vertex_buffer;
graphics::Buffer index_buffer;
graphics::Buffer uniform_buffer;

VkDescriptorSetLayout descriptor_set_layout;
VkDescriptorPool descriptor_pool;
VkDescriptorSet descriptor_set;

VkPipelineLayout pipeline_layout;
VkPipeline pipeline;
VkPipeline shadow_pipeline;

// Regular square pyramid: base 2x2 at y = -0.75, apex at y = 0.75.
// Origin is in the middle of the height, so the pyramid rotates around itself.
// Each face is a convex polygon of corner indices, counter-clockwise when looking from outside.
// Every face gets its own vertices with the face normal, so the faces are lit flat.
void buildPyramid(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) {
	const math::vec3 corners[] = {
		{-1.0f, -0.75f, -1.0f}, // 0: base
		{ 1.0f, -0.75f, -1.0f}, // 1: base
		{ 1.0f, -0.75f,  1.0f}, // 2: base
		{-1.0f, -0.75f,  1.0f}, // 3: base
		{ 0.0f,  0.75f,  0.0f}, // 4: apex
	};

	const std::vector<uint32_t> faces[] = {
		{0, 4, 1},    // side -Z
		{1, 4, 2},    // side +X
		{2, 4, 3},    // side +Z
		{3, 4, 0},    // side -X
		{0, 1, 2, 3}, // base, looks down
	};

	for (const std::vector<uint32_t>& face : faces) {
		const math::vec3 a = corners[face[0]];
		const math::vec3 b = corners[face[1]];
		const math::vec3 c = corners[face[2]];

		// Counter-clockwise from outside, so the cross product points outwards
		const math::vec3 normal = math::normalize(math::cross(b - a, c - a));

		const uint32_t first = uint32_t(vertices.size());

		constexpr float side_uv[][2] = {{1, 1}, {0.5f, 0}, {0, 1}};
		constexpr float base_uv[][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
		const auto* uv = face.size() == 3 ? side_uv : base_uv;
		for (size_t i = 0; i < face.size(); ++i) {
			vertices.push_back({corners[face[i]], normal, uv[i][0], uv[i][1]});
		}

		// Triangle fan: (0, 1, 2), (0, 2, 3), ...
		for (uint32_t i = 1; i + 1 < face.size(); ++i) {
			indices.insert(indices.end(), {first, first + i, first + i + 1});
		}
	}
}

// Direction from the UI may be zero: fall back to "straight down" instead of NaN
math::vec3 safeDirection(math::vec3 direction) {
	if (math::length(direction) < 1e-4f) {
		return {0.0f, -1.0f, 0.0f};
	}
	return math::normalize(direction);
}

void updateShadowDescriptor() {
	const VkDescriptorImageInfo depth_info{shadow_map.texture.sampler, shadow_map.texture.view,
	                                       VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
	const VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = descriptor_set, .dstBinding = 2,
		 .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &depth_info};
	vkUpdateDescriptorSets(graphics::internal::context.device, 1, &write, 0, nullptr);
}

bool resizeShadowMap(uint32_t resolution) {
	auto& context = graphics::internal::context;
	graphics::ShadowMap replacement{};
	if (!replacement.create(resolution) || vkQueueWaitIdle(context.graphics_queue) != VK_SUCCESS) {
		graphics::destroyTexture(replacement.texture);
		return false;
	}
	std::swap(shadow_map, replacement);
	updateShadowDescriptor();
	graphics::destroyTexture(replacement.texture);
	return true;
}

bool createDescriptorSet() {
	auto& context = graphics::internal::context;

	const VkDescriptorSetLayoutBinding bindings[] = {
		{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};

	const VkDescriptorSetLayoutCreateInfo set_layout = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = std::size(bindings),
		.pBindings = bindings,
	};

	if (vkCreateDescriptorSetLayout(context.device, &set_layout, nullptr,
	                                &descriptor_set_layout) != VK_SUCCESS) {
		std::cerr << "Failed to create Vulkan descriptor set layout\n";
		return false;
	}

	const VkDescriptorPoolSize sizes[] = {
		{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1},
		{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2},
	};

	const VkDescriptorPoolCreateInfo pool = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = 1,
		.poolSizeCount = 2,
		.pPoolSizes = sizes,
	};

	if (vkCreateDescriptorPool(context.device, &pool, nullptr, &descriptor_pool) != VK_SUCCESS) {
		std::cerr << "Failed to create Vulkan descriptor pool\n";
		return false;
	}

	const VkDescriptorSetAllocateInfo allocate = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		.descriptorPool = descriptor_pool,
		.descriptorSetCount = 1,
		.pSetLayouts = &descriptor_set_layout,
	};

	if (vkAllocateDescriptorSets(context.device, &allocate, &descriptor_set) != VK_SUCCESS) {
		std::cerr << "Failed to allocate Vulkan descriptor set\n";
		return false;
	}

	// Point binding 0 of the set to our uniform buffer
	const VkDescriptorBufferInfo buffer_info = {
		.buffer = uniform_buffer.buffer,
		.offset = 0,
		.range = sizeof(Uniforms),
	};

	const VkDescriptorImageInfo image_info{portrait.sampler, portrait.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	const VkWriteDescriptorSet writes[] = {
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = descriptor_set, .dstBinding = 0,
		 .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .pBufferInfo = &buffer_info},
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = descriptor_set, .dstBinding = 1,
		 .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image_info},
	};
	vkUpdateDescriptorSets(context.device, std::size(writes), writes, 0, nullptr);
	updateShadowDescriptor();

	return true;
}

bool createPipelineLayout() {
	const VkPipelineLayoutCreateInfo layout = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 1,
		.pSetLayouts = &descriptor_set_layout,
	};

	return vkCreatePipelineLayout(graphics::internal::context.device, &layout, nullptr, &pipeline_layout) == VK_SUCCESS;
}

bool createPipeline(bool shadow_only, VkPipeline& output) {
	auto& context = graphics::internal::context;

	VkShaderModule vertex_shader = graphics::createShaderModule(shadow_only ? "shaders/shadow.vert.spv" : "shaders/pyramid.vert.spv");
	VkShaderModule fragment_shader = shadow_only ? VK_NULL_HANDLE : graphics::createShaderModule("shaders/pyramid.frag.spv");

	if (vertex_shader == VK_NULL_HANDLE || (!shadow_only && fragment_shader == VK_NULL_HANDLE)) {
		vkDestroyShaderModule(context.device, vertex_shader, nullptr);
		vkDestroyShaderModule(context.device, fragment_shader, nullptr);
		return false;
	}

	const VkPipelineShaderStageCreateInfo stages[] = {
		{
			.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
			.stage = VK_SHADER_STAGE_VERTEX_BIT,
			.module = vertex_shader,
			.pName = "main",
		},
		{
			.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
			.stage = VK_SHADER_STAGE_FRAGMENT_BIT,
			.module = fragment_shader,
			.pName = "main",
		},
	};

	const VkVertexInputBindingDescription vertex_binding = {
		.binding = 0,
		.stride = sizeof(Vertex),
		.inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
	};

	const VkVertexInputAttributeDescription vertex_attributes[] = {
		{
			.location = 0,
			.binding = 0,
			.format = VK_FORMAT_R32G32B32_SFLOAT,
			.offset = offsetof(Vertex, position),
		},
		{
			.location = 1,
			.binding = 0,
			.format = VK_FORMAT_R32G32B32_SFLOAT,
			.offset = offsetof(Vertex, normal),
		},
		{.location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(Vertex, u)},
	};

	const VkPipelineVertexInputStateCreateInfo vertex_input = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
		.vertexBindingDescriptionCount = 1,
		.pVertexBindingDescriptions = &vertex_binding,
		.vertexAttributeDescriptionCount = shadow_only ? 1u : uint32_t(std::size(vertex_attributes)),
		.pVertexAttributeDescriptions = vertex_attributes,
	};

	const VkPipelineInputAssemblyStateCreateInfo input_assembly = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	};

	// Viewport and scissor are set dynamically every frame, because window can be resized
	const VkPipelineViewportStateCreateInfo viewport = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.viewportCount = 1,
		.scissorCount = 1,
	};

	const VkPipelineRasterizationStateCreateInfo rasterization = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL,
		.cullMode = VK_CULL_MODE_BACK_BIT,
		.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
		.depthBiasEnable = shadow_only,
		.lineWidth = 1.0f,
	};

	const VkPipelineMultisampleStateCreateInfo multisample = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
	};

	const VkPipelineDepthStencilStateCreateInfo depth_stencil = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
		.depthTestEnable = VK_TRUE,
		.depthWriteEnable = VK_TRUE,
		.depthCompareOp = VK_COMPARE_OP_LESS,
	};

	const VkPipelineColorBlendAttachmentState color_blend_attachment = {
		.blendEnable = VK_FALSE,
		.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
		                  VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
	};

	const VkPipelineColorBlendStateCreateInfo color_blend = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.attachmentCount = shadow_only ? 0u : 1u,
		.pAttachments = &color_blend_attachment,
	};

	const VkDynamicState dynamic_states[] = {
		VK_DYNAMIC_STATE_VIEWPORT,
		VK_DYNAMIC_STATE_SCISSOR,
		VK_DYNAMIC_STATE_DEPTH_BIAS,
	};

	const VkPipelineDynamicStateCreateInfo dynamic = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
		.dynamicStateCount = shadow_only ? 3u : 2u,
		.pDynamicStates = dynamic_states,
	};

	const VkPipelineRenderingCreateInfo rendering{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
		.depthAttachmentFormat = shadow_map.format,
	};
	const VkGraphicsPipelineCreateInfo graphics_pipeline = {
		.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.pNext = shadow_only ? &rendering : nullptr,
		.stageCount = shadow_only ? 1u : 2u,
		.pStages = stages,
		.pVertexInputState = &vertex_input,
		.pInputAssemblyState = &input_assembly,
		.pViewportState = &viewport,
		.pRasterizationState = &rasterization,
		.pMultisampleState = &multisample,
		.pDepthStencilState = &depth_stencil,
		.pColorBlendState = &color_blend,
		.pDynamicState = &dynamic,
		.layout = pipeline_layout,
		.renderPass = shadow_only ? VK_NULL_HANDLE : context.render_pass,
		.subpass = 0,
	};

	const VkResult result = vkCreateGraphicsPipelines(context.device, VK_NULL_HANDLE, 1,
	                                                  &graphics_pipeline, nullptr, &output);

	// Shader modules are only needed during pipeline creation
	vkDestroyShaderModule(context.device, vertex_shader, nullptr);
	vkDestroyShaderModule(context.device, fragment_shader, nullptr);

	if (result != VK_SUCCESS) {
		std::cerr << "Failed to create Vulkan graphics pipeline\n";
		return false;
	}

	return true;
}

void drawScene(VkCommandBuffer cb, VkPipeline pass_pipeline, VkExtent2D extent) {
	const VkViewport viewport = {
		.x = 0.0f,
		.y = 0.0f,
		.width = float(extent.width),
		.height = float(extent.height),
		.minDepth = 0.0f,
		.maxDepth = 1.0f,
	};

	const VkRect2D scissor = { .offset = {0, 0}, .extent = extent };

	vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pass_pipeline);
	vkCmdSetViewport(cb, 0, 1, &viewport);
	vkCmdSetScissor(cb, 0, 1, &scissor);

	const VkDeviceSize vertex_offset = 0;
	vkCmdBindVertexBuffers(cb, 0, 1, &vertex_buffer.buffer, &vertex_offset);
	vkCmdBindIndexBuffer(cb, index_buffer.buffer, 0, VK_INDEX_TYPE_UINT32);
	for (uint32_t i = 0; i < std::size(objects); ++i) {
		const uint32_t offset = i * uniform_stride;
		vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout,
		                        0, 1, &descriptor_set, 1, &offset);
		vkCmdDrawIndexed(cb, objects[i].index_count, 1, objects[i].first_index, 0, 0);
	}
}

} // namespace

bool initialize() {
	std::vector<Vertex> vertices;
	std::vector<uint32_t> indices;
	buildPyramid(vertices, indices);

	const uint32_t pyramid_count = uint32_t(indices.size());
	objects[0] = {0, pyramid_count, -1.6f, false};
	objects[1] = {0, pyramid_count,  1.6f, false};
	objects[2] = {pyramid_count, 6, 0.0f, true};
	const uint32_t first = uint32_t(vertices.size());
	const math::vec3 up{0, 1, 0};
	vertices.insert(vertices.end(), {
		{{-5, -0.76f, -5}, up, 0, 0}, {{-5, -0.76f, 5}, up, 0, 1},
		{{ 5, -0.76f,  5}, up, 1, 1}, {{ 5, -0.76f, -5}, up, 1, 0},
	});
	indices.insert(indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});

	if (!graphics::uploadScene(vertices.data(), vertices.size() * sizeof(Vertex),
	                           indices.data(), indices.size() * sizeof(uint32_t),
	                           vertex_buffer, index_buffer, portrait)) {
		std::cerr << "Failed to upload pyramid geometry or portrait\n";
		return false;
	}
	VkPhysicalDeviceProperties properties;
	vkGetPhysicalDeviceProperties(graphics::internal::context.physical_device, &properties);
	const VkDeviceSize alignment = properties.limits.minUniformBufferOffsetAlignment;
	uniform_stride = uint32_t((sizeof(Uniforms) + alignment - 1) / alignment * alignment);
	uniform_buffer = graphics::createBuffer(std::size(objects) * uniform_stride,
	                                        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
	return uniform_buffer.buffer && shadow_map.create(256u << shadow_resolution_level) && createDescriptorSet() && createPipelineLayout() &&
	       createPipeline(false, pipeline) && createPipeline(true, shadow_pipeline);
}

void shutdown() {
	auto& context = graphics::internal::context;
	vkQueueWaitIdle(context.graphics_queue);

	vkDestroyPipeline(context.device, shadow_pipeline, nullptr);
	vkDestroyPipeline(context.device, pipeline, nullptr);
	vkDestroyPipelineLayout(context.device, pipeline_layout, nullptr);

	// Destroying the pool also frees descriptor_set
	vkDestroyDescriptorPool(context.device, descriptor_pool, nullptr);
	vkDestroyDescriptorSetLayout(context.device, descriptor_set_layout, nullptr);

	graphics::destroyTexture(shadow_map.texture);
	graphics::destroyTexture(portrait);
	graphics::destroyBuffer(uniform_buffer);
	graphics::destroyBuffer(index_buffer);
	graphics::destroyBuffer(vertex_buffer);
}

void update(double time) {
	if (previous_time < 0.0) {
		previous_time = time;
	}

	const float delta_time = float(time - previous_time);
	previous_time = time;

	// Accumulate the angle, so changing the speed doesn't make the pyramid jump
	rotation_angle += delta_time * rotation_speed;

	ImGui::SetNextWindowSize(ImVec2(400.0f, 0.0f), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowCollapsed(false, ImGuiCond_Once);
	ImGui::Begin("Lab 4 - Shadow mapping");
	ImGui::ColorEdit3("Background", clear_color);
	ImGui::SliderFloat("Rotation speed", &rotation_speed, 0.0f, 3.0f);

	if (ImGui::CollapsingHeader("Shadows", ImGuiTreeNodeFlags_DefaultOpen)) {
		constexpr const char* sizes[] = {"256 x 256", "512 x 512", "1024 x 1024", "2048 x 2048", "4096 x 4096"};
		int level = shadow_resolution_level;
		if (ImGui::SliderInt("Resolution", &level, 0, int(std::size(sizes)) - 1, sizes[level], ImGuiSliderFlags_NoInput)) {
			shadow_resize_failed = !resizeShadowMap(256u << level);
			if (!shadow_resize_failed) shadow_resolution_level = level;
		}
		if (shadow_resize_failed) ImGui::TextWrapped("Could not allocate this shadow map. Previous size retained.");
		ImGui::SliderFloat("Sun half-width", &shadow_half_width, 2.0f, 12.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::Text("Projection coverage: %.1f x %.1f units", 2 * shadow_half_width, 2 * shadow_half_width);
		ImGui::SliderFloat("Depth bias", &depth_bias, 0.0f, 12.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	}

	// Ctrl+Click allows typing a value out of the slider range, AlwaysClamp forbids that
	if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::DragFloat3("Position", &camera.position.x, 0.05f);
		ImGui::SliderFloat("Yaw", &camera.yaw_deg, -180.0f, 180.0f);
		ImGui::SliderFloat("Pitch", &camera.pitch_deg, -89.0f, 89.0f, "%.1f",
		                   ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat("FOV", &camera.fov_deg, 20.0f, 120.0f, "%.1f",
		                   ImGuiSliderFlags_AlwaysClamp);
	}

	// Sections have widgets with the same labels, so each section gets its own ID
	if (ImGui::CollapsingHeader("Ambient", ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::PushID("ambient");
		ImGui::ColorEdit3("Color", &ambient_color.x);
		ImGui::SliderFloat("Intensity", &ambient_intensity, 0.0f, 1.0f);
		ImGui::PopID();
	}

	if (ImGui::CollapsingHeader("Directional light", ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::PushID("light");
		ImGui::DragFloat3("Direction", &light_direction.x, 0.02f);
		ImGui::ColorEdit3("Color", &light_color.x);
		ImGui::SliderFloat("Intensity", &light_intensity, 0.0f, 5.0f);
		ImGui::PopID();
	}

	if (ImGui::CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::ColorEdit3("Specular", &specular_color.x);
		// pow(0, 0) is undefined, so shininess is at least 1
		ImGui::SliderFloat("Shininess", &shininess, 1.0f, 256.0f, "%.1f",
		                   ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
	}

	ImGui::End();

	const VkExtent2D extent = graphics::internal::context.swapchain_extent;
	const float aspect = float(extent.width) / float(extent.height);

	// Camera in the world is translate(p) * rotateY(yaw) * rotateX(pitch),
	// view matrix is its inverse: inverse transforms in reverse order
	const math::mat4 view = math::rotateX(math::radians(-camera.pitch_deg)) *
	                        math::rotateY(math::radians(-camera.yaw_deg)) *
	                        math::translate(-camera.position);
	const math::mat4 projection = math::perspective(math::radians(camera.fov_deg), aspect,
	                                                0.1f, 100.0f);

	uniforms.model = math::rotateY(rotation_angle);
	uniforms.view_projection = projection * view;
	uniforms.camera_position = camera.position;
	uniforms.ambient_color = ambient_color;
	uniforms.ambient_intensity = ambient_intensity;
	uniforms.light_direction = safeDirection(light_direction);
	const math::vec3 direction = uniforms.light_direction;
	const math::vec3 up = std::abs(direction.y) > 0.99f ? math::vec3{0, 0, 1} : math::vec3{0, 1, 0};
	uniforms.light_view_projection = math::orthographic(shadow_half_width, 0.1f, 25.0f) *
	                                 math::lookAt(direction * -12.0f, {0, 0, 0}, up);
	uniforms.light_intensity = light_intensity;
	uniforms.light_color = light_color;
	uniforms.specular_color = specular_color;
	uniforms.shininess = shininess;
}

bool render(const graphics::internal::FrameData& fd) {
	auto& context = graphics::internal::context;

	if (fd.command_buffer == VK_NULL_HANDLE) {
		return false;
	}

	const VkCommandBuffer cb = fd.command_buffer;

	// Safe here: prepare() has already waited for the previous frame to finish on GPU
	for (size_t i = 0; i < std::size(objects); ++i) {
		Uniforms model = uniforms;
		if (objects[i].floor) {
			model.model = math::identity();
			model.material[0] = model.material[1] = model.material[2] = 0.55f;
			model.specular_color = {};
		} else {
			model.model = math::translate(objects[i].x, 0, 0) * uniforms.model;
			model.material[3] = 1.0f;
		}
		if (!graphics::uploadToBuffer(uniform_buffer, &model, sizeof(model), i * uniform_stride)) {
			std::cerr << "Failed to update scene uniforms\n";
			return false;
		}
	}

	vkResetCommandBuffer(cb, 0);

	const VkCommandBufferBeginInfo begin = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
	};

	if (vkBeginCommandBuffer(cb, &begin) != VK_SUCCESS) return false;

	shadow_map.begin(cb);
	// Slope compensation covers the depth variation across a shadow texel.
	vkCmdSetDepthBias(cb, depth_bias, 0.0f, depth_bias);
	drawScene(cb, shadow_pipeline, shadow_map.extent);
	shadow_map.end(cb);

	VkClearValue clear_values[2];
	clear_values[0].color = {{clear_color[0], clear_color[1], clear_color[2], 1.0f}};
	clear_values[1].depthStencil = {1.0f, 0};

	const VkRenderPassBeginInfo render_pass_begin = {
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.renderPass = context.render_pass,
		.framebuffer = fd.framebuffer,
		.renderArea = { .offset = {0, 0}, .extent = context.swapchain_extent },
		.clearValueCount = sizeof(clear_values) / sizeof(clear_values[0]),
		.pClearValues = clear_values,
	};

	vkCmdBeginRenderPass(cb, &render_pass_begin, VK_SUBPASS_CONTENTS_INLINE);

	drawScene(cb, pipeline, context.swapchain_extent);

	vkCmdEndRenderPass(cb);

	return vkEndCommandBuffer(cb) == VK_SUCCESS;
}

} // namespace application
