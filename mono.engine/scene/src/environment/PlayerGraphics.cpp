#include <engine/scene/environment/PlayerGraphics.hpp>

#include <algorithm>
#include <array>
#include <cstddef>

namespace engine::scene {
	namespace {
		constexpr std::array<std::string_view, 5> RAY_TRACING_NAMES{
			"Game", "Off", "Performance", "Quality", "PathTraced"
		};
		constexpr std::array ALL_RAY_TRACING{
			RayTracingChoice::Game,
			RayTracingChoice::Off,
			RayTracingChoice::Performance,
			RayTracingChoice::Quality,
			RayTracingChoice::PathTraced,
		};
		static_assert(RAY_TRACING_NAMES.size() == ALL_RAY_TRACING.size());

		constexpr std::array<std::string_view, 4> QUALITY_NAMES{"Game", "Low", "Medium", "High"};
		constexpr std::array ALL_QUALITY{
			QualityLevel::Game,
			QualityLevel::Low,
			QualityLevel::Medium,
			QualityLevel::High,
		};
		static_assert(QUALITY_NAMES.size() == ALL_QUALITY.size());

		constexpr char Lowered(char letter) {
			return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
		}

		// The value whose name this is, where a value is also its place in both lists.
		template <class Value, size_t Count>
		std::optional<Value> Named(
			const std::array<std::string_view, Count> &names,
			const std::array<Value, Count> &values,
			std::string_view name
		) {
			for (size_t index = 0; index < Count; index++)
				if (std::ranges::equal(names[index], name, {}, Lowered, Lowered)) return values[index];
			return std::nullopt;
		}
	}

	std::span<const RayTracingChoice> RayTracingChoices() {
		return ALL_RAY_TRACING;
	}

	std::span<const QualityLevel> QualityLevels() {
		return ALL_QUALITY;
	}

	std::string_view NameOf(RayTracingChoice choice) {
		const size_t index = static_cast<size_t>(choice);
		return RAY_TRACING_NAMES[index < RAY_TRACING_NAMES.size() ? index : 0];
	}

	std::string_view NameOf(QualityLevel level) {
		const size_t index = static_cast<size_t>(level);
		return QUALITY_NAMES[index < QUALITY_NAMES.size() ? index : 0];
	}

	std::optional<RayTracingChoice> RayTracingChoiceNamed(std::string_view name) {
		return Named(RAY_TRACING_NAMES, ALL_RAY_TRACING, name);
	}

	std::optional<QualityLevel> QualityLevelNamed(std::string_view name) {
		return Named(QUALITY_NAMES, ALL_QUALITY, name);
	}
}
