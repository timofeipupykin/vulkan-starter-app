#version 450

#extension GL_GOOGLE_include_directive : require
#include "uniforms.glsl"

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;

layout(location = 0) out vec3 v_world_position;
layout(location = 1) out vec3 v_normal;

layout(location = 2) in vec2 in_uv;
layout(location = 2) out vec2 uv;

layout(location = 3) out vec4 light_clip;

void main() {
	uv = in_uv;
	// Lighting is computed in world space, so the world position goes to the fragment shader
	vec4 world = u.model * vec4(in_position, 1.0);
	light_clip = u.light_view_projection * world;
	gl_Position = u.view_projection * world;
	v_world_position = world.xyz;

	// Model is a pure rotation, so transpose(inverse(model)) == model
	v_normal = mat3(u.model) * in_normal;
}
