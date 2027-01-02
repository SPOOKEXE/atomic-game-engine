#pragma once

// Which of a world's baked boxes one view uses, for `LightProbeVolume` and `ReflectionProbe` alike.
//
// @tier L12 · client

#include <engine/core/types/Vector3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>

namespace engine::render {
	// Finds the boxes nearest the eye that `arrived` says have their picture.
	//
	// @param boxes Anything with a `Frame` and a `Size`.
	// @param out Their places in `boxes`, in that order.
	// @return How many there are.
	template <typename Box, typename Arrived, size_t Most>
	size_t NearestBoxes(
		std::span<const Box> boxes,
		const core::Vector3 &eye,
		const Arrived &arrived,
		std::array<size_t, Most> &out
	) {
		std::array<float, Most> away{};
		size_t count = 0;
		for (size_t index = 0; index < boxes.size(); ++index) {
			const Box &box = boxes[index];
			if (!arrived(box)) continue;
			const core::Vector3 in = box.Frame.PointToObjectSpace(eye);
			const float distance =
				core::Vector3{
					std::max(std::fabs(in.X) - box.Size.X * 0.5f, 0.0f),
					std::max(std::fabs(in.Y) - box.Size.Y * 0.5f, 0.0f),
					std::max(std::fabs(in.Z) - box.Size.Z * 0.5f, 0.0f)
				}
					.Magnitude();
			if (count == Most) {
				// The farthest gives its place up, and of equals the last.
				size_t farthest = 0;
				for (size_t kept = 1; kept < Most; ++kept)
					if (away[kept] >= away[farthest]) farthest = kept;
				if (distance >= away[farthest]) continue;
				std::copy(
					out.begin() + std::ptrdiff_t(farthest) + 1,
					out.end(),
					out.begin() + std::ptrdiff_t(farthest)
				);
				std::copy(
					away.begin() + std::ptrdiff_t(farthest) + 1,
					away.end(),
					away.begin() + std::ptrdiff_t(farthest)
				);
				--count;
			}
			out[count] = index;
			away[count++] = distance;
		}
		return count;
	}
}
