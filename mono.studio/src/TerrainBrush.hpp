#pragma once

// The terrain brush: what one dab does to smooth ground or to painted water, where a
// pointer meets them, and what the panel remembers. One stroke is one undo step.

#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/world/Universe.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace engine::ecs {
	class Store;
}

namespace studio {
	enum class TerrainBrushMode : uint8_t {
		Raise,
		Dig,
		// Wears bumps down.
		Smooth,
		// Pulls the ground to the height the stroke began at. Of water it makes a pool that
		// is level with that height.
		Flatten,
		// Changes what the ground is made of and not its shape.
		Paint,
	};

	struct TerrainBrushSettings {
		TerrainBrushMode Mode = TerrainBrushMode::Raise;
		// What the brush shapes. Water has no layers, so nothing paints it.
		engine::scene::TerrainMatter Matter = engine::scene::TerrainMatter::Ground;
		// Metres. A box has it as half its side.
		float Radius = 8.0f;
		// How much of the radius one dab raises or digs, and how far one smooths or
		// flattens, 0 to 1.
		float Strength = 0.35f;
		// The layer that raised and painted ground is made of. Past the last one
		// it is whatever the layers' own rules say.
		uint8_t Layer = engine::scene::TERRAIN_NATURAL;
		bool Box = false;
	};

	// Ground under a pointer, relative to the world's origin.
	struct BrushGround {
		engine::core::Vector3 Position;
		engine::core::Vector3 Normal{0.0f, 1.0f, 0.0f};
	};

	// The first thing a line meets: a collider, or smooth ground, which an edit
	// world has no colliders for.
	//
	// @param ray Its direction of length one.
	std::optional<BrushGround>
	GroundUnderRay(engine::ecs::Store &store, const engine::core::Ray &ray, float reach);

	// The same for smooth ground alone, which is all a terrain brush works on.
	std::optional<BrushGround>
	SmoothGroundUnderRay(engine::ecs::Store &store, const engine::core::Ray &ray, float reach);

	// The same for what a brush of `matter` lies on: water is put on ground and on other
	// painted water, whichever comes first. A line that starts in water meets the ground.
	std::optional<BrushGround> SmoothGroundUnderRay(
		engine::ecs::Store &store,
		const engine::core::Ray &ray,
		float reach,
		engine::scene::TerrainMatter matter
	);

	// Makes one dab.
	//
	// @param level The height `Flatten` pulls to, relative to the world's origin.
	// @return False when the ground or the water did not take it.
	bool DabTerrain(
		engine::ecs::Store &store, const BrushGround &at, const TerrainBrushSettings &settings, float level
	);

	// Takes what was edited under a brush out of its pack, so that a dab goes on from it.
	//
	// @param before The ground as the stroke found it, which gets what came out: that was there
	//               all along, and undo must leave it.
	void BringUnderBrush(
		engine::ecs::Store &store,
		const BrushGround &at,
		const TerrainBrushSettings &settings,
		std::shared_ptr<const engine::scene::TerrainVolume> &before
	);

	// What the panel and the brush remember between frames.
	struct TerrainBrushPanel {
		TerrainBrushSettings Brush;
		std::string Status;

		// The stroke that is held down.
		struct Stroke {
			bool Active = false;
			size_t Viewport = 0;
			engine::world::WorldId World;
			// Where and when the last dab was.
			//@{
			std::optional<engine::core::Vector3> Last;
			double Seconds = 0.0;
			//@}
			float Level = 0.0f;
			engine::scene::TerrainMatter Matter = engine::scene::TerrainMatter::Ground;
			std::shared_ptr<const engine::scene::TerrainVolume> Before;
		} Held;
	};
}
