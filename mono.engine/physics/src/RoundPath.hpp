#pragma once

// How far a round shape goes on a straight path before it can touch a triangle, told
// without a distance search.
//
// The box round a character on fine ground holds dozens of triangles, and a search
// on a round surface closes in a little at a time. One direction along which the pair
// stays apart proves most of them missed, and orders the rest by who can be first.

#include "ShapeSupport.hpp"

#include <engine/core/math/Triangles.hpp>
#include <engine/core/types/Vector3.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::physics {

	// A sphere or a capsule on its way past the triangles of one placed mesh. Any other
	// shape is allowed and proves nothing.
	class RoundPath {
	  public:
		// @param moving The shape where it starts.
		// @param motion Where it goes, in metres.
		// @param mesh   What it may meet, which stays where it is.
		RoundPath(const ShapeInstance &moving, const core::Vector3 &motion, const ShapeInstance &mesh)
			: Mesh(mesh), Motion(motion), Offset(mesh.Frame.Position - moving.Frame.Position),
			  Radius(moving.Extent.X), Length(motion.Magnitude()),
			  Round(moving.Shape == scene::ShapeKind::Sphere || moving.Shape == scene::ShapeKind::Capsule) {
			if (!Round || mesh.Mesh == nullptr) return;
			if (moving.Shape == scene::ShapeKind::Capsule) Half = BarrelAxis(moving) * moving.Extent.Y;
			HalfSquared = Half.MagnitudeSquared();
			Clear = TOUCHING + ROUNDING * (Largest(moving.Frame.Position) + Largest(mesh.Frame.Position) +
										   Largest(mesh.Mesh->Bounds.Minimum) +
										   Largest(mesh.Mesh->Bounds.Maximum) + Radius + Length);
		}

		// What `Arrival` says of a triangle the path never meets.
		static constexpr float NEVER = std::numeric_limits<float>::max();

		// The metres of the path in which the shape does not touch the triangle. Zero
		// says nothing: the sweep has to look.
		float Arrival(const core::math::Triangle &corners) const {
			if (!Round) return 0.0f;
			const core::math::Triangle placed{Placed(corners.A), Placed(corners.B), Placed(corners.C)};

			// From the nearest point, which leaves out what lies beside the shape. A
			// nearest point that is a little off gives a weaker proof and not a wrong one.
			core::Vector3 own = OnCore((placed.A + placed.B + placed.C) * (1.0f / 3.0f));
			core::Vector3 other = core::math::triangles::ClosestPoint(own, placed);
			if (HalfSquared > 0.0f) {
				own = OnCore(other);
				other = core::math::triangles::ClosestPoint(own, placed);
			}
			const float beside = ApartFor(own - other, placed);
			if (beside == NEVER) return NEVER;

			// From the plane, which leaves out what the shape moves along.
			const core::Vector3 plane = (placed.B - placed.A).Cross(placed.C - placed.A);
			return std::max(beside, ApartFor(plane.Dot(placed.A) > 0.0f ? plane * -1.0f : plane, placed));
		}

	  private:
		// What a sweep calls a touch, a millimetre, and some more.
		static constexpr float TOUCHING = 0.0015f;
		// The rounding of a placed corner, as a share of the numbers it is made from.
		static constexpr float ROUNDING = 1e-6f;

		static float Largest(const core::Vector3 &value) {
			return std::max({std::abs(value.X), std::abs(value.Y), std::abs(value.Z)});
		}

		// A corner of the mesh as seen from the shape's start.
		core::Vector3 Placed(const core::Vector3 &point) const {
			return Offset + Mesh.Axis[0] * point.X + Mesh.Axis[1] * point.Y + Mesh.Axis[2] * point.Z;
		}

		// The point of the shape's core, a segment about its start, nearest to `point`.
		core::Vector3 OnCore(const core::Vector3 &point) const {
			if (!(HalfSquared > 0.0f)) return {};
			return Half * std::clamp(point.Dot(Half) / HalfSquared, -1.0f, 1.0f);
		}

		// The metres for which the shadows of the two on `out`, which points from the
		// triangle to the shape, stay apart.
		float ApartFor(const core::Vector3 &out, const core::math::Triangle &placed) const {
			const float size = out.Magnitude();
			if (!(size > 1e-9f)) return 0.0f;
			const core::Vector3 normal = out * (1.0f / size);
			const float surface =
				std::max({normal.Dot(placed.A), normal.Dot(placed.B), normal.Dot(placed.C)});
			const float gap = -std::abs(normal.Dot(Half)) - surface - Radius - Clear;
			if (!(gap > 0.0f)) return 0.0f;
			const float closing = -normal.Dot(Motion);
			return closing <= gap ? NEVER : gap / closing * Length;
		}

		const ShapeInstance &Mesh;
		core::Vector3 Motion;
		// The mesh's origin as seen from the shape's start.
		core::Vector3 Offset;
		// From the middle of the shape to one end of its core. Zero for a sphere.
		core::Vector3 Half;
		float HalfSquared = 0.0f;
		float Radius = 0.0f;
		float Length = 0.0f;
		// The gap below which a pair may count as touching.
		float Clear = 0.0f;
		bool Round = false;
	};
}
