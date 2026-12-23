#pragma once

// The foliage brush: where a stroke puts plants, and the panel that holds its
// settings. A brush writes the batches of one `FoliageField`, and one stroke is
// one undo step.

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/world/Universe.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {
	enum class FoliageBrushMode : uint8_t {
		// Fills the ground under the brush with plants as far apart as their
		// species asks. Going over a place again adds none.
		Scatter,
		// One plant for a click.
		Place,
		Erase,
	};

	struct FoliageBrushSettings {
		FoliageBrushMode Mode = FoliageBrushMode::Scatter;
		// Metres.
		float Radius = 8.0f;
		// The part of the places a species could stand in that get a plant.
		float Density = 1.0f;
		// Another number strews the same ground another way.
		uint32_t Seed = 1;
		// Whether erasing takes only the picked species.
		bool OnlySpecies = true;
	};

	// Ground under a point, in the world.
	struct FoliageGround {
		engine::core::Vector3 Position;
		engine::core::Vector3 Normal{0.0f, 1.0f, 0.0f};
	};

	// Drops every point straight down for `reach` metres. Nothing where there is no
	// ground, or where the point is inside something solid.
	using FoliageGroundUnder = std::function<
		std::vector<std::optional<FoliageGround>>(std::span<const engine::core::Vector3> from, float reach)>;

	// The ground of a world: whatever a script's raycast hits. Indexes a world that
	// does not run first.
	FoliageGroundUnder FoliageGroundOf(engine::ecs::Store &store);

	// One plant of a species standing on `ground`, turned and sized by chance from
	// `seed`, in the field's frame.
	engine::scene::FoliageInstance StandFoliage(
		const engine::scene::FoliageSpecies &species,
		const engine::core::CFrame &field,
		const FoliageGround &ground,
		uint32_t seed
	);

	// The plants a scatter dab adds round a world point.
	//
	// Every spot of ground is decided by the seed and its place alone, so the edge
	// of one dab and the start of the next agree. Points are dropped from half the
	// headroom over the ground that `at` is part of, so a dab under a roof, a bridge
	// or in a cave stays under it.
	//
	// @param headroom Free metres above `at`. A radius or more is open sky.
	// @param standing The field's batches. Plants of the same species keep their
	//                 distance from the new ones.
	std::vector<engine::scene::FoliageInstance> ScatterFoliage(
		const engine::scene::FoliageSpecies &species,
		engine::core::Name name,
		const engine::core::CFrame &field,
		std::span<const engine::scene::FoliageBatch> standing,
		const FoliageGround &at,
		float headroom,
		const FoliageBrushSettings &settings,
		const FoliageGroundUnder &ground
	);

	// What the panel and the brush remember between frames.
	struct FoliageBrushPanel {
		FoliageBrushSettings Brush;
		// The field painted into and the species painted with, by handle.
		engine::ecs::Entity Field;
		engine::ecs::Entity Species;
		std::string Status;

		// The stroke that is held down.
		struct Stroke {
			bool Active = false;
			size_t Viewport = 0;
			engine::world::WorldId World;
			engine::ecs::Entity Field;
			// Where the last dab was, so holding still does nothing.
			std::optional<engine::core::Vector3> Last;
			std::vector<engine::scene::FoliageBatch> Before;
			size_t Added = 0;
			size_t Erased = 0;
			// Whether the field had no room for some of it.
			bool Refused = false;

			// What the panel says of it, or nothing when it did nothing.
			std::string Describe() const;

			// Takes the brush to `at` and dabs there, unless the last dab was too
			// near for another.
			//
			// @return Whether it dabbed.
			bool
			Dab(engine::ecs::Store &store,
				engine::ecs::Entity species,
				const FoliageGround &at,
				const FoliageBrushSettings &settings);
		} Held;
	};

	// What one dab did.
	struct FoliageDab {
		size_t Added = 0;
		size_t Erased = 0;
		// Whether there were plants to add and the field took none of them, because
		// they would pass the most plants or batches a field holds.
		bool Refused = false;
	};

	// Makes one dab of a stroke in the world.
	FoliageDab DabFoliage(
		engine::ecs::Store &store,
		engine::ecs::Entity field,
		engine::ecs::Entity species,
		const FoliageGround &at,
		const FoliageBrushSettings &settings
	);
}
