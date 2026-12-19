#pragma once

// Where links come nearest a box, several at once: the search a cloth step
// runs most of when a sheet lies on a table or over its edge.
//
// @tier L9 · shared

#include "Four.hpp"
#include "ParticleGeometry.hpp"

#include <engine/core/types/Vector3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace engine::deform::detail {

	// How far `p` is outside a box of half size `half` round the origin, and
	// minus how deep it is when inside.
	inline float BoxDistance(const Vector3 &half, const Vector3 &p) {
		const Vector3 q(std::abs(p.X) - half.X, std::abs(p.Y) - half.Y, std::abs(p.Z) - half.Z);
		const Vector3 outside(std::max(q.X, 0.0f), std::max(q.Y, 0.0f), std::max(q.Z, 0.0f));
		return ParticleLength(outside) + std::min(std::max({q.X, q.Y, q.Z}), 0.0f);
	}

	// A floor under `BoxDistance` anywhere along the link a to b, less what
	// rounding could take off it: on each axis the link comes no nearer the
	// box's middle than its nearer end, unless it crosses the middle. `size`
	// is the box's widest half size plus the reach the floor is tested with.
	inline float BoxDistanceFloor(const Vector3 &half, float size, const Vector3 &a, const Vector3 &b) {
		auto least = [](float u, float v) {
			return (u < 0.0f) != (v < 0.0f) ? 0.0f : std::min(std::abs(u), std::abs(v));
		};
		const float far = std::max(
			{std::abs(a.X), std::abs(a.Y), std::abs(a.Z), std::abs(b.X), std::abs(b.Y), std::abs(b.Z)}
		);
		return std::max({least(a.X, b.X) - half.X, least(a.Y, b.Y) - half.Y, least(a.Z, b.Z) - half.Z}) -
			   1e-4f * (far + size) - 1e-6f;
	}

	// Whether the link a to b lies level along a face of the box and at least
	// `reach` off it, so that no point of it measures nearer by `BoxDistance`:
	// rounding included, since every point along it has the same coordinate on
	// that axis. A link at rest on a table is so, right at the reach, where
	// BoxDistanceFloor cannot tell.
	inline bool LevelBeyond(const Vector3 &half, float reach, const Vector3 &a, const Vector3 &b) {
		return reach > 0.0f && ((a.Y == b.Y && std::abs(a.Y) - half.Y >= reach) ||
								(a.X == b.X && std::abs(a.X) - half.X >= reach) ||
								(a.Z == b.Z && std::abs(a.Z) - half.Z >= reach));
	}

	// Up to LANES links in a box's frame, searched together for the point of
	// each nearest the box. Distance to a convex box is convex along a line, so
	// a ternary search finds it. A lane's answer depends on its link alone,
	// whatever the others hold.
	class LinkSearch {
	  public:
		static constexpr size_t LANES = 8;

		size_t Count() const {
			return Used;
		}
		void Clear() {
			Used = 0;
		}
		// Takes the link a to b as the next lane.
		void Add(const Vector3 &a, const Vector3 &b) {
			const float from[3] = {a.X, a.Y, a.Z}, to[3] = {b.X, b.Y, b.Z};
			for (size_t axis = 0; axis < 3; ++axis) {
				From[axis][Used] = from[axis];
				Along[axis][Used] = to[axis] - from[axis];
			}
			++Used;
		}
		// Fills `At` (how far along its link each lane's nearest point is, 0
		// to 1) and `Distance` (that point's `BoxDistance`) for the lanes used.
		void Run(const Vector3 &half) {
			for (size_t first = 0; first < Used; first += 4)
				RunFour(half, first);
		}

		std::array<float, LANES> At{};
		std::array<float, LANES> Distance{};

	  private:
		void RunFour(const Vector3 &half, size_t first) {
			const Four zero = Four::Of(0.0f), three = Four::Of(3.0f);
			const Four h[3] = {Four::Of(half.X), Four::Of(half.Y), Four::Of(half.Z)};
			Four from[3], along[3];
			for (size_t axis = 0; axis < 3; ++axis) {
				from[axis] = Four::Load(&From[axis][first]);
				along[axis] = Four::Load(&Along[axis][first]);
			}
			auto distance = [&](Four at) {
				Four q[3], outside[3];
				for (size_t axis = 0; axis < 3; ++axis) {
					q[axis] = Four::Abs(from[axis] + along[axis] * at) - h[axis];
					outside[axis] = Four::Max(q[axis], zero);
				}
				const Four squared =
					outside[0] * outside[0] + outside[1] * outside[1] + outside[2] * outside[2];
				return Four::Sqrt(squared) + Four::Min(Four::Max(Four::Max(q[0], q[1]), q[2]), zero);
			};
			Four low = zero, high = Four::Of(1.0f);
			for (int k = 0; k < 24; ++k) {
				const Four third = (high - low) / three;
				const Four near = low + third, far = high - third;
				const Four nearer = distance(near), further = distance(far);
				high = Four::WhereUpTo(nearer, further, far, high);
				low = Four::WhereUpTo(nearer, further, low, near);
			}
			const Four at = (low + high) * Four::Of(0.5f);
			at.Store(&At[first]);
			distance(at).Store(&Distance[first]);
		}

		// Each lane's first end and the way to its other, by axis.
		std::array<std::array<float, LANES>, 3> From{};
		std::array<std::array<float, LANES>, 3> Along{};
		size_t Used = 0;
	};

	// The place along the link a to b nearest the box, 0 to 1.
	inline float NearestAlong(const Vector3 &half, const Vector3 &a, const Vector3 &b) {
		LinkSearch search;
		search.Add(a, b);
		search.Run(half);
		return search.At[0];
	}
}
