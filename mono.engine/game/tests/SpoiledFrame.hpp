#pragma once

// Messages of a shard with one value in them that no body can have.

#include <engine/core/types/CFrame.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace spoiled_frame {
	// The same bytes, but the frame of what stands at `at` is no rotation.
	inline std::vector<std::byte>
	WithoutRotation(std::span<const std::byte> bytes, engine::core::Vector3 at) {
		std::vector<std::byte> bad(bytes.begin(), bytes.end());
		const std::array<float, 3> place{at.X, at.Y, at.Z};
		bool found = false;
		for (size_t start = 0; start + sizeof(engine::core::CFrame) <= bad.size(); start++) {
			if (std::memcmp(bad.data() + start, place.data(), sizeof(place)) != 0) continue;
			engine::core::CFrame frame;
			frame.QuaternionW = std::numeric_limits<float>::quiet_NaN();
			std::memcpy(
				bad.data() + start + offsetof(engine::core::CFrame, QuaternionW),
				&frame.QuaternionW,
				sizeof(float)
			);
			found = true;
		}
		REQUIRE(found);
		return bad;
	}
}
