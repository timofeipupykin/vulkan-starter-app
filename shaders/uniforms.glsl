// Must match struct Uniforms in source/application.cpp
layout(set = 0, binding = 0) uniform Uniforms {
	mat4 model;
	mat4 view_projection;
	vec3 camera_position;
	vec3 ambient_color;   float ambient_intensity;
	vec3 light_direction; float light_intensity;
	vec3 light_color;
	vec3 specular_color;  float shininess;
	mat4 light_view_projection;
	vec4 material; // RGB albedo and weight of portrait texture
} u;
