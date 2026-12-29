#pragma once

// The points of `InstanceGroup`s as rows of the ray scene, which the host builds and so
// cannot read where the device drew them.
//
//     const std::span<const scene::DrawInstance> rows = points.Join(view, revision);
//
// Rays meet the nearest `MAXIMUM_RAY_POINTS` of a view. Those are chosen again once the
// eye is an eighth nearer the furthest of them.

#include <engine/scene/DrawInstance.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	struct View;

	inline constexpr size_t MAXIMUM_RAY_POINTS = 16'384;

	class RayPoints {
	  public:
		// The view's rows with the points after them, good until the next call. `revision`
		// is as `View::InstanceRevision`, for the two together.
		std::span<const scene::DrawInstance> Join(const View &view, uint64_t &revision);

	  private:
		// Which point of which group.
		struct Chosen {
			uint32_t Group = 0, Point = 0;
		};
		void Choose(const View &view, const core::Vector3 &eye);

		std::vector<scene::DrawInstance> Rows;
		std::vector<Chosen> Picks;
		std::vector<uint8_t> Drawn;
		const scene::DrawInstance *From = nullptr;
		size_t Own = 0;
		uint64_t OwnRevision = 0;
		// Of the points alone, of all the groups, and of what was joined.
		uint64_t Points = 0, Groups = 0, Joined = 0;
		core::Vector3 Eye;
		// How far the eye may go before others are nearer. Below nought for any distance.
		float Slack = -1.0f;
	};
}
