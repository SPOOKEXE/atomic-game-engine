#pragma once

// The plain shapes every `engine/core/math/` function takes and returns.
//
// All are `float`, hold no pointers and have the layout their members spell, so
// an array of them is a packed stream and can be read straight out of bytes.
// `AABB` and `Ray` (`core/types/`) are part of the same vocabulary.
//
// @tier L1 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <type_traits>

namespace engine::core::math {

	// Weights of a triangle's three corners; they sum to one.
	struct Barycentric {
		float A = 1.0f;
		float B = 0.0f;
		float C = 0.0f;
	};

	// Three corners, counter-clockwise seen from the front.
	struct Triangle {
		Vector3 A;
		Vector3 B;
		Vector3 C;
	};

	// Four corners in order around the edge, counter-clockwise seen from the
	// front. Split along A to C: triangles ABC and ACD. A is (u, v) = (0, 0),
	// B (1, 0), C (1, 1) and D (0, 1).
	struct Quad {
		Vector3 A;
		Vector3 B;
		Vector3 C;
		Vector3 D;
	};

	// A straight line between two points.
	struct Segment {
		Vector3 From;
		Vector3 To;
	};

	// A point on the plane and its unit normal. A point rather than an offset
	// from the origin, which loses precision far from it.
	struct Plane {
		Vector3 Point;
		Vector3 Normal;
	};

	// A ball by its centre and radius.
	struct Sphere {
		Vector3 Centre;
		float Radius = 0.0f;
	};

	// A box turned by `Frame`, reaching `HalfExtent` from its centre along each
	// of the frame's axes.
	struct OrientedBox {
		CFrame Frame;
		Vector3 HalfExtent;
	};

	static_assert(sizeof(Barycentric) == 12 && std::is_trivially_copyable_v<Barycentric>);
	static_assert(sizeof(Triangle) == 36 && std::is_trivially_copyable_v<Triangle>);
	static_assert(sizeof(Quad) == 48 && std::is_trivially_copyable_v<Quad>);
	static_assert(sizeof(Segment) == 24 && std::is_trivially_copyable_v<Segment>);
	static_assert(sizeof(Plane) == 24 && std::is_trivially_copyable_v<Plane>);
	static_assert(sizeof(Sphere) == 16 && std::is_trivially_copyable_v<Sphere>);
	static_assert(sizeof(OrientedBox) == 40 && std::is_trivially_copyable_v<OrientedBox>);
}
