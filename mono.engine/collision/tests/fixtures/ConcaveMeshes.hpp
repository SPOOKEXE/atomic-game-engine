#pragma once

// Concave meshes with a known shape, so a test can ask how far a decomposition
// strays from the solid it stands for. Every mesh is closed unless it says not.

#include <engine/core/types/Vector3.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace concave_fixture {
	using engine::core::Vector3;

	struct Mesh {
		std::vector<Vector3> Vertices;
		std::vector<uint32_t> Indices;

		void Quad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
			Indices.insert(Indices.end(), {a, b, c, a, c, d});
		}
		void Append(const Mesh &other, const Vector3 &offset) {
			const auto base = static_cast<uint32_t>(Vertices.size());
			for (const Vector3 &point : other.Vertices) {
				Vertices.push_back(point + offset);
			}
			for (const uint32_t index : other.Indices) {
				Indices.push_back(index + base);
			}
		}
	};

	// A box about the origin.
	inline Mesh Box(const Vector3 &half) {
		Mesh mesh;
		for (int corner = 0; corner < 8; corner++) {
			mesh.Vertices.push_back({
				(corner & 1) != 0 ? half.X : -half.X,
				(corner & 2) != 0 ? half.Y : -half.Y,
				(corner & 4) != 0 ? half.Z : -half.Z,
			});
		}
		mesh.Quad(0, 2, 3, 1);
		mesh.Quad(4, 5, 7, 6);
		mesh.Quad(0, 1, 5, 4);
		mesh.Quad(2, 6, 7, 3);
		mesh.Quad(0, 4, 6, 2);
		mesh.Quad(1, 3, 7, 5);
		return mesh;
	}

	// A ring about Y: `ring` is the radius of the tube's centre line, `tube` the
	// tube's own.
	inline Mesh Torus(float ring, float tube, uint32_t around = 48, uint32_t across = 16) {
		Mesh mesh;
		for (uint32_t i = 0; i < around; i++) {
			const float turn = 2.0f * std::numbers::pi_v<float> * float(i) / float(around);
			for (uint32_t j = 0; j < across; j++) {
				const float roll = 2.0f * std::numbers::pi_v<float> * float(j) / float(across);
				const float out = ring + tube * std::cos(roll);
				mesh.Vertices.push_back({out * std::cos(turn), tube * std::sin(roll), out * std::sin(turn)});
			}
		}
		for (uint32_t i = 0; i < around; i++) {
			for (uint32_t j = 0; j < across; j++) {
				const uint32_t ni = (i + 1) % around;
				const uint32_t nj = (j + 1) % across;
				mesh.Quad(i * across + j, i * across + nj, ni * across + nj, ni * across + j);
			}
		}
		return mesh;
	}

	// How far a point lies outside that ring.
	inline float OutsideTorus(const Vector3 &point, float ring, float tube) {
		const float out = std::sqrt(point.X * point.X + point.Z * point.Z) - ring;
		return std::max(0.0f, std::sqrt(out * out + point.Y * point.Y) - tube);
	}

	// Half a ball about the origin, open side up, with a wall of `wall` metres.
	// Without a wall it is a single open sheet.
	inline Mesh Bowl(float radius, float wall, uint32_t around = 32, uint32_t down = 10) {
		Mesh mesh;
		const auto shell = [&](float size, bool inward) {
			const auto base = static_cast<uint32_t>(mesh.Vertices.size());
			for (uint32_t ring = 0; ring < down; ring++) {
				const float tilt = 0.5f * std::numbers::pi_v<float> * float(ring) / float(down);
				for (uint32_t i = 0; i < around; i++) {
					const float turn = 2.0f * std::numbers::pi_v<float> * float(i) / float(around);
					mesh.Vertices.push_back({
						size * std::cos(tilt) * std::cos(turn),
						-size * std::sin(tilt),
						size * std::cos(tilt) * std::sin(turn),
					});
				}
			}
			const auto pole = static_cast<uint32_t>(mesh.Vertices.size());
			mesh.Vertices.push_back({0.0f, -size, 0.0f});
			for (uint32_t i = 0; i < around; i++) {
				const uint32_t next = (i + 1) % around;
				for (uint32_t ring = 0; ring + 1 < down; ring++) {
					const uint32_t a = base + ring * around + i;
					const uint32_t b = base + ring * around + next;
					if (inward) {
						mesh.Quad(a, a + around, b + around, b);
					} else {
						mesh.Quad(a, b, b + around, a + around);
					}
				}
				const uint32_t a = base + (down - 1) * around + i;
				const uint32_t b = base + (down - 1) * around + next;
				if (inward) {
					mesh.Indices.insert(mesh.Indices.end(), {a, pole, b});
				} else {
					mesh.Indices.insert(mesh.Indices.end(), {a, b, pole});
				}
			}
		};
		shell(radius, false);
		if (wall > 0.0f) {
			const auto inner = static_cast<uint32_t>(mesh.Vertices.size());
			shell(radius - wall, true);
			for (uint32_t i = 0; i < around; i++) {
				const uint32_t next = (i + 1) % around;
				mesh.Quad(i, inner + i, inner + next, next);
			}
		}
		return mesh;
	}

	// How far a point lies outside that bowl.
	inline float OutsideBowl(const Vector3 &point, float radius, float wall) {
		if (point.Y > 0.0f) {
			const float out = std::sqrt(point.X * point.X + point.Z * point.Z);
			const float side = std::max({0.0f, out - radius, radius - wall - out});
			return std::sqrt(side * side + point.Y * point.Y);
		}
		const float out = point.Magnitude();
		return std::max({0.0f, out - radius, radius - wall - out});
	}

	// An L in the XY plane: two arms `length` long and `thick` wide, meeting at
	// the origin corner, `depth` deep along Z.
	inline Mesh Corner(float length, float thick, float depth) {
		Mesh mesh;
		const Vector3 outline[6] = {
			{0.0f, 0.0f, 0.0f},
			{length, 0.0f, 0.0f},
			{length, thick, 0.0f},
			{thick, thick, 0.0f},
			{thick, length, 0.0f},
			{0.0f, length, 0.0f},
		};
		for (const float z : {0.0f, depth}) {
			for (const Vector3 &point : outline) {
				mesh.Vertices.push_back({point.X, point.Y, z});
			}
		}
		for (const uint32_t at : {1u, 2u, 3u, 4u}) {
			mesh.Indices.insert(mesh.Indices.end(), {0u, at + 1, at});
			mesh.Indices.insert(mesh.Indices.end(), {6u, at + 6, at + 7});
		}
		for (uint32_t at = 0; at < 6; at++) {
			const uint32_t next = (at + 1) % 6;
			mesh.Quad(at, next, next + 6, at + 6);
		}
		return mesh;
	}

	// How far a point lies outside that L.
	inline float OutsideCorner(const Vector3 &point, float length, float thick, float depth) {
		const auto outside = [&](float x, float y) {
			const float a = std::max({0.0f, -point.X, point.X - x});
			const float b = std::max({0.0f, -point.Y, point.Y - y});
			const float c = std::max({0.0f, -point.Z, point.Z - depth});
			return std::sqrt(a * a + b * b + c * c);
		};
		return std::min(outside(length, thick), outside(thick, length));
	}
}
