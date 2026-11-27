#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace math {

constexpr float pi = std::numbers::pi_v<float>;

inline float radians(float degrees) {
	return degrees * pi / 180.0f;
}

// 3D vector: three floats in a row, like GLSL vec3 (std140 aligns it to 16 bytes, size is 12)
struct vec3 {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

static_assert(sizeof(vec3) == 12);

inline vec3 operator+(vec3 a, vec3 b) {
	return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline vec3 operator-(vec3 a, vec3 b) {
	return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline vec3 operator-(vec3 a) {
	return {-a.x, -a.y, -a.z};
}

inline vec3 operator*(vec3 a, float s) {
	return {a.x * s, a.y * s, a.z * s};
}

// |a| * |b| * cos(angle between a and b)
inline float dot(vec3 a, vec3 b) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Perpendicular to both a and b, direction by the right-hand rule
inline vec3 cross(vec3 a, vec3 b) {
	return {
		a.y * b.z - a.z * b.y,
		a.z * b.x - a.x * b.z,
		a.x * b.y - a.y * b.x,
	};
}

inline float length(vec3 v) {
	return std::sqrt(dot(v, v));
}

// v must not be zero
inline vec3 normalize(vec3 v) {
	return v * (1.0f / length(v));
}

// 4x4 matrix stored column by column (column-major), like GLSL mat4
class mat4 {
public:
	static constexpr size_t dim = 4;

	float& operator()(size_t row, size_t col) {
		return m_[col * dim + row];
	}

	float operator()(size_t row, size_t col) const {
		return m_[col * dim + row];
	}

private:
	std::array<float, dim * dim> m_{};
};

inline mat4 identity() {
	mat4 tmp;
	tmp(0, 0) = 1.0f;
	tmp(1, 1) = 1.0f;
	tmp(2, 2) = 1.0f;
	tmp(3, 3) = 1.0f;
	return tmp;
}

inline mat4 operator*(const mat4& a, const mat4& b) {
	mat4 tmp;
	for (size_t row = 0; row < mat4::dim; ++row) {
		for (size_t col = 0; col < mat4::dim; ++col) {
			for (size_t k = 0; k < mat4::dim; ++k) {
				tmp(row, col) += a(row, k) * b(k, col);
			}
		}
	}
	return tmp;
}

inline mat4 translate(float x, float y, float z) {
	mat4 tmp = identity();
	tmp(0, 3) = x;
	tmp(1, 3) = y;
	tmp(2, 3) = z;
	return tmp;
}

inline mat4 translate(vec3 v) {
	return translate(v.x, v.y, v.z);
}

// Rotation around X axis, angle in radians
inline mat4 rotateX(float angle) {
	const float c = std::cos(angle);
	const float s = std::sin(angle);
	mat4 tmp = identity();
	tmp(1, 1) = c; tmp(1, 2) = -s;
	tmp(2, 1) = s; tmp(2, 2) = c;
	return tmp;
}

// Rotation around Y axis, angle in radians
inline mat4 rotateY(float angle) {
	const float c = std::cos(angle);
	const float s = std::sin(angle);
	mat4 tmp = identity();
	tmp(0, 0) = c;  tmp(0, 2) = s;
	tmp(2, 0) = -s; tmp(2, 2) = c;
	return tmp;
}

inline mat4 lookAt(vec3 eye, vec3 target, vec3 up) {
	const vec3 forward = normalize(target - eye);
	const vec3 right = normalize(cross(forward, up));
	const vec3 vertical = cross(right, forward);
	const vec3 axes[] = {right, vertical, -forward};
	mat4 result = identity();
	for (size_t row = 0; row < 3; ++row) {
		result(row, 0) = axes[row].x;
		result(row, 1) = axes[row].y;
		result(row, 2) = axes[row].z;
		result(row, 3) = -dot(axes[row], eye);
	}
	return result;
}

inline mat4 orthographic(float half_width, float near_z, float far_z) {
	mat4 result = identity();
	result(0, 0) = 1.0f / half_width;
	result(1, 1) = -1.0f / half_width;
	result(2, 2) = 1.0f / (near_z - far_z);
	result(2, 3) = near_z / (near_z - far_z);
	return result;
}

// Perspective projection for Vulkan: camera looks along -Z,
// clip space Y points down and depth is mapped to [0, 1]
inline mat4 perspective(float fov_y, float aspect, float near_z, float far_z) {
	const float f = 1.0f / std::tan(fov_y / 2.0f);
	mat4 tmp;
	tmp(0, 0) = f / aspect;
	tmp(1, 1) = -f;
	tmp(2, 2) = far_z / (near_z - far_z);
	tmp(2, 3) = near_z * far_z / (near_z - far_z);
	tmp(3, 2) = -1.0f;
	return tmp;
}

} // namespace math
