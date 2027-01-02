#include <engine/render/presentation/QualityScales.hpp>

#include <algorithm>
#include <array>
#include <cstddef>

namespace engine::render {
	namespace {
		constexpr std::array<QualityScales, 4> SCALES{{
			{},
			{.Detail = 0.5f,
			 .Cover = 0.6f,
			 .FarGrass = 0.0f,
			 .Thinned = 0.5f,
			 .Shadows = 0.4f,
			 .FineShadows = 0.0f},
			{.Detail = 0.8f, .Cover = 0.85f, .Shadows = 0.75f},
			{.Detail = 1.25f, .Shadows = 1.25f},
		}};
		static_assert(SCALES[size_t(scene::QualityLevel::Game)] == QualityScales{});
		static_assert(SCALES.size() == size_t(scene::QualityLevel::High) + 1);
	}

	const QualityScales &QualityScalesOf(scene::QualityLevel level) {
		return SCALES[std::min(size_t(level), SCALES.size() - 1)];
	}
}
