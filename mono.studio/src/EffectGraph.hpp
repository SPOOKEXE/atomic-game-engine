#pragma once

// The graph side of the Effect Timeline panel: which effect starts what, and where one
// star turns into five.
//
// The world is the saved form. The canvas is made again from it whenever it changed, and an
// edit on the canvas is turned into instances: a wire is an `EffectEvent`, a node is an
// emitter, a light, a sound or another `VisualEffect`. So nothing here has a file format, and
// where the nodes stand is remembered by the panel alone.

#include "EffectTimeline.hpp"

#include <engine/ang/Graph.hpp>
#include <engine/ang/Registry.hpp>
#include <engine/angview/View.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace studio {
	// A part of the effects shown, or one of the effects.
	struct EffectGraphNode {
		engine::ecs::Entity Instance{};
		std::string Name{};
		// The node type of `EffectGraphTypes`.
		std::string Type{};
		// How many particles it makes or how often it happens in one play, by its events. A
		// chance counts as its share.
		double Total = 0.0;
	};

	// The events that join the same two parts in the same way.
	struct EffectGraphWire {
		engine::ang::Link Link{};
		std::vector<engine::ecs::Entity> Events{};
	};

	struct EffectGraphView {
		// The effect that starts all others, or null when nothing is shown.
		engine::ecs::Entity Root{};
		std::vector<EffectGraphNode> Nodes{};
		std::vector<EffectGraphWire> Wires{};
		// Differs when anything above does.
		uint64_t Signature = 0;
	};

	// What the panel remembers between frames.
	struct EffectGraphPanel {
		EffectGraphView Shown{};
		engine::ang::Graph Graph{};
		std::unique_ptr<engine::angview::View> Canvas{};
		// Where the author put a node, by its id.
		std::unordered_map<std::string, engine::core::Vector2> Places{};
		// What the editor had selected when the canvas last followed it.
		engine::ecs::Entity Followed{};
		bool FrameWanted = true;
	};

	// What one frame of the canvas asked for.
	struct EffectGraphAction {
		// The instance clicked: a node's, or the event of a wire.
		engine::ecs::Entity Select{};
		std::vector<engine::ang::Edit> Edits{};
	};

	// The node types: an effect, an emitter and what only happens.
	const engine::ang::Registry &EffectGraphTypes();

	// The id of an instance's node.
	std::string EffectGraphId(engine::ecs::Entity instance);

	// Reads everything `effect` starts, from the outermost effect it is in.
	EffectGraphView ReadEffectGraph(const engine::ecs::Store &store, engine::ecs::Entity effect);

	// Shows `view`, and keeps the nodes where they were. Does nothing when it is shown.
	void ShowEffectGraph(EffectGraphPanel &panel, EffectGraphView view);

	// Draws the canvas and says what the author did to it.
	//
	// @param selected The instance the editor has selected.
	EffectGraphAction DrawEffectGraph(EffectGraphPanel &panel, engine::ecs::Entity selected);

	// Makes the instances that `edits` ask for, or removes them. What cannot be done is left out,
	// and the next `ShowEffectGraph` shows the world as it is.
	//
	// @param made Set to what was made last, to be selected.
	// @return Whether the world was edited.
	bool ApplyEffectGraph(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		CommandLog &commands,
		EffectGraphPanel &panel,
		std::span<const engine::ang::Edit> edits,
		engine::ecs::Entity &made
	);
}
