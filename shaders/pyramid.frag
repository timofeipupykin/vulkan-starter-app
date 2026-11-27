#version 450

#extension GL_GOOGLE_include_directive : require
#include "uniforms.glsl"

layout(location = 0) in vec3 v_world_position;
layout(location = 1) in vec3 v_normal;

layout(location = 0) out vec4 out_color;

layout(location = 2) in vec2 uv;
layout(set = 0, binding = 1) uniform sampler2D portrait;

layout(location = 3) in vec4 light_clip;
layout(set = 0, binding = 2) uniform sampler2DShadow shadow_map;

float sunlightVisibility() {
	vec3 ndc = light_clip.xyz / light_clip.w;
	vec2 shadow_uv = ndc.xy * 0.5 + 0.5;
	if (any(lessThan(shadow_uv, vec2(0))) || any(greaterThan(shadow_uv, vec2(1))) ||
	    ndc.z < 0.0 || ndc.z >= 1.0) return 1.0;
	return textureLod(shadow_map, vec3(shadow_uv, ndc.z), 0.0);
}

void main() {
	// Interpolated normal is not unit length in general
	vec3 N = normalize(v_normal);
	vec3 V = normalize(u.camera_position - v_world_position);
	// Directional light: the same direction to the light for every point
	vec3 L = -u.light_direction;

	vec3 albedo = mix(u.material.rgb, texture(portrait, uv).rgb, u.material.a);
	vec3 color = u.ambient_color * u.ambient_intensity * albedo;

	float n_dot_l = max(dot(N, L), 0.0);

	// Light comes from the front side: diffuse + Blinn-Phong specular
	if (n_dot_l > 0.0) {
		vec3 H = normalize(L + V);
		float specular = pow(max(dot(N, H), 0.0), u.shininess);

		color += sunlightVisibility() * (albedo * n_dot_l + u.specular_color * specular) *
		         u.light_color * u.light_intensity;
	}

	out_color = vec4(color, 1.0);
}
