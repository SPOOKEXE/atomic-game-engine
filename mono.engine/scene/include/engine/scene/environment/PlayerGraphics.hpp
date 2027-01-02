#pragma once

// What the person at this machine chose about the picture, over the game's own wishes.
//
// Only a host writes it. No property, function or service reads or writes it, so a game learns
// no more than what is really drawn.
//
// @tier L7 · shared

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace engine::scene {
	// How the player wants rays used. Settings files write `NameOf`, never the number.
	//
	// @since v0.29
	enum class RayTracingChoice : uint8_t {
		// The game's own frame and its `RaytraceOptions`.
		Game,
		// No rays. `render::WorldFrameOf` says what is drawn in their place.
		Off,
		Performance,
		Quality,
		PathTraced,
	};

	// How much of what a game asked for is drawn. `render::QualityScalesOf` holds the numbers.
	//
	// @since v0.29
	enum class QualityLevel : uint8_t {
		// Exactly what the game asked for.
		Game,
		Low,
		Medium,
		High,
	};

	// Resource: the player's choices for a world on this machine. A world without one is drawn as
	// its game asks. Never saved or sent.
	//
	// @since v0.29
	struct PlayerGraphics {
		RayTracingChoice RayTracing = RayTracingChoice::Game;
		QualityLevel Quality = QualityLevel::Game;

		bool operator==(const PlayerGraphics &) const = default;
	};

	// Every choice, in the order a menu lists them.
	//@{
	std::span<const RayTracingChoice> RayTracingChoices();
	std::span<const QualityLevel> QualityLevels();
	//@}

	// The name of a choice, as it is spelled here.
	//@{
	std::string_view NameOf(RayTracingChoice choice);
	std::string_view NameOf(QualityLevel level);
	//@}

	// The choice of this name, in any case, or nothing.
	//@{
	std::optional<RayTracingChoice> RayTracingChoiceNamed(std::string_view name);
	std::optional<QualityLevel> QualityLevelNamed(std::string_view name);
	//@}
}
