#pragma once

// Materials whose look is one line of text and a few numbers of one shader: the coats of the
// Strand Editor and the stacks of the Biome Editor. Written as edits that undo knows.
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/world/World.hpp>

#include <functional>
#include <span>
#include <string>

namespace studio {
	class CommandLog;

	struct StyledMaterial {
		const char *Shader;
		// Which class is made, `Material` or one made from it.
		engine::ecs::ClassId Class = {};
		// Which texture slot holds the text, 0 or 1, and what the other one has when the Material
		// is made.
		int Slot = 0;
		std::string Text;
		engine::core::Name Other;
		// Puts the numbers over the ones that are there.
		std::function<void(std::span<float, 16> values, uint16_t &mask)> Put;
		// What undo calls it.
		const char *Description = "";
	};

	// Makes a `Material` look like that. Called inside `Universe::Enter` while a recording is open.
	//
	// @return False when nothing changed or a value was refused.
	bool WriteStyledMaterial(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity material,
		const StyledMaterial &look,
		CommandLog &commands
	);

	// Makes one called after `name` and puts it on `parts`, on the same terms.
	//
	// @return The Material, or null.
	engine::ecs::Entity CreateStyledMaterial(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		const std::string &name,
		const StyledMaterial &look,
		std::span<const engine::ecs::Entity> parts,
		CommandLog &commands
	);
}
