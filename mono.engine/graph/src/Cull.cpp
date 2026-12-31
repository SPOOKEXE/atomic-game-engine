#include "StableFilter.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::graph {

	core::AABB BoundsOf(const scene::DrawInstance &instance) {
		// A mesh is mirrored by an extent below zero, and takes as much room as it did before.
		const core::Vector3 &half = instance.HalfExtent;
		return core::OrientedBoxBounds(
			instance.Frame, {std::abs(half.X), std::abs(half.Y), std::abs(half.Z)}
		);
	}

	bool MaySee(const Frustum &frustum, const scene::DrawInstance &instance, const core::AABB &box) {
		return frustum.Intersects(box) ||
			   (instance.SkinCount != 0 &&
				frustum.Intersects(instance.Frame.Position, 2.0f * instance.HalfExtent.Magnitude()));
	}

	SmallestSeen SmallestSeen::Of(const glm::mat4 &viewProjection, float height, float pixels) {
		SmallestSeen smallest;
		// How much of the picture's half height a unit fills at a depth of one.
		const float focal =
			glm::length(glm::vec3(viewProjection[0][1], viewProjection[1][1], viewProjection[2][1]));
		const float unit = focal * height * 0.5f;
		if (!(pixels > 0.0f) || !(unit > 0.0f) || !std::isfinite(unit)) return smallest;
		smallest.Depth = {
			viewProjection[0][3], viewProjection[1][3], viewProjection[2][3], viewProjection[3][3]
		};
		smallest.Width = pixels / unit;
		return smallest;
	}

	bool SmallestSeen::LeavesOutAll(const core::AABB &bounds, float widest) const {
		// The least deep corner. The middle of no box inside lies nearer.
		const auto nearest = [](float axis, float low, float high) {
			return axis * (axis > 0.0f ? low : high);
		};
		const float depth = nearest(Depth.x, bounds.Minimum.X, bounds.Maximum.X) +
							nearest(Depth.y, bounds.Minimum.Y, bounds.Maximum.Y) +
							nearest(Depth.z, bounds.Minimum.Z, bounds.Maximum.Z) + Depth.w;
		// A hair of room, as the sums here and in `LeavesOut` round apart.
		return Width * depth * 0.999f > widest;
	}

	bool ShowsWhenSmall(const scene::DrawInstance &instance) {
		return instance.SkinCount != 0 || instance.EmissiveStrength > 0.0f || instance.Effects.Count != 0 ||
			   instance.Effect != scene::SurfaceEffect::None || instance.Shader.IsValid() ||
			   instance.Surface >= 0 || instance.LodBillboard.IsValid();
	}

	size_t Cull(
		std::span<const scene::DrawInstance> instances, const Frustum &frustum, std::vector<uint32_t> &visible
	) {
		ENGINE_PROFILE_CAT("graph.cull", core::ProfileCategory::Render);
		ENGINE_DELTA("graph.cull");

		// Sized to the worst case once rather than grown as it fills. The worst
		// case is "everything is visible", which is also the common case for a
		// camera framing its own scene - so a reserve that assumed otherwise
		// would reallocate on exactly the frames that matter.
		detail::StableFilter(
			instances.size(),
			[](size_t index) { return static_cast<uint32_t>(index); },
			[&](uint32_t index) { return MaySee(frustum, instances[index], BoundsOf(instances[index])); },
			visible
		);

		// Outside the loop, once per view per frame. What the frustum kept
		// against what it was offered is the number that answers "is the cull
		// doing anything" and "is it doing too much".
		core::Metrics::Count("graph.cull.tested", static_cast<double>(instances.size()));
		core::Metrics::Count("graph.cull.visible", static_cast<double>(visible.size()));
		return visible.size();
	}

	bool VisiblePane(
		const glm::mat4 &camera,
		const core::Vector3 &centre,
		const core::Vector3 &first,
		const core::Vector3 &second
	) {
		// **The rectangle clipped against the clip volume, not a box around it.**
		// A box is exact per plane but not across them: a wide pane beside a
		// turned camera, part of it behind the near plane and part outside a
		// side plane, is outside no single plane and passed while none of it was
		// on screen. For a portal that is a nested capture nobody sees, and a
		// remote one is a round trip every capture of this view waits for.
		//
		// Clip space rather than world planes, because the recursion hands over
		// oblique projections and the clip volume is the same for all of them.
		// Corners in plain floats: this runs for every pane of every capture,
		// and in an unoptimised build glm's templates were most of a mirror
		// hall's frame.
		// Column-major, as glm stores it: element (column c, row r) is m[4c + r].
		const float *const m = glm::value_ptr(camera);
		const auto corner = [&](float a, float b) {
			const float x = centre.X + first.X * a + second.X * b;
			const float y = centre.Y + first.Y * a + second.Y * b;
			const float z = centre.Z + first.Z * a + second.Z * b;
			// Summed in pairs, as glm's matrix product does, so the corners
			// round exactly as they did through it.
			const auto row = [&](int at) {
				return (m[at] * x + m[4 + at] * y) + (m[8 + at] * z + m[12 + at] * 1.0f);
			};
			return glm::vec4(row(0), row(1), row(2), row(3));
		};
		// Four corners, and each of six planes adds at most one vertex.
		std::array<glm::vec4, 10> polygon{corner(1, 1), corner(1, -1), corner(-1, -1), corner(-1, 1)};
		std::array<glm::vec4, 10> clipped{};
		size_t count = 4;
		// `0 <= z <= w` under `GLM_FORCE_DEPTH_ZERO_TO_ONE`; see `FromViewProjection`.
		constexpr std::array<std::array<float, 4>, 6> planes{{
			{1, 0, 0, 1},
			{-1, 0, 0, 1},
			{0, 1, 0, 1},
			{0, -1, 0, 1},
			{0, 0, 1, 0},
			{0, 0, -1, 1},
		}};
		// A hair of slack keeps a pane exactly on a plane, which is the error
		// direction culling has to take: a hole wrongly dropped goes black for
		// a frame.
		const auto distance = [](const std::array<float, 4> &plane, const glm::vec4 &point) {
			// Paired as glm::dot pairs them.
			return ((plane[0] * point.x + plane[1] * point.y) + (plane[2] * point.z + plane[3] * point.w)) +
				   1e-5f * (std::abs(point.w) + 1.0f);
		};
		// While every plane so far kept the whole rectangle, the polygon is
		// still its four corners: a plane that keeps all of them changes
		// nothing, and one that keeps none empties it. Only a plane that cuts
		// the rectangle needs the clip below, from that plane on.
		size_t plane = 0;
		for (; plane < planes.size(); ++plane) {
			size_t inside = 0;
			for (size_t index = 0; index < 4; ++index)
				inside += distance(planes[plane], polygon[index]) >= 0 ? 1u : 0u;
			if (inside == 0) return false;
			if (inside != 4) break;
		}
		for (; plane < planes.size(); ++plane) {
			size_t kept = 0;
			for (size_t index = 0; index < count; ++index) {
				const glm::vec4 &from = polygon[index];
				const glm::vec4 &to = polygon[(index + 1) % count];
				const float fromDistance = distance(planes[plane], from);
				const float toDistance = distance(planes[plane], to);
				if (fromDistance >= 0) clipped[kept++] = from;
				if ((fromDistance >= 0) != (toDistance >= 0))
					clipped[kept++] = from + (to - from) * (fromDistance / (fromDistance - toDistance));
			}
			count = kept;
			if (count == 0) return false;
			polygon = clipped;
		}
		return true;
	}
}
