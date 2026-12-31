#pragma once

// What the Material Graph and Material Preview panels remember between frames.
// The document itself is always the world's.

#include "MaterialGraphCanvas.hpp"

#include <engine/angview/View.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/game/Values.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace studio {
	// One mistake, and the node it is on.
	struct MaterialGraphFault {
		size_t Line = 0;
		std::string Message;
	};

	// The mistakes the GLSL compiler names by the graph's own lines, as
	// `graph:12: error: ...`.
	std::vector<MaterialGraphFault> MaterialGraphFaultsOf(std::string_view log, std::string_view graph);

	struct MaterialGraphPanel {
		// --- the canvas ---
		MaterialGraphCanvas Canvas;
		std::unique_ptr<engine::angview::View> View;
		// The scope View shows.
		size_t Scope = 0;
		// The graph the canvas was read from, and the text it stands for.
		engine::ecs::Entity Graph;
		uint64_t Store = 0;
		std::string Text;
		// What other modules offer it, and the stamp that was read at.
		std::vector<MaterialGraphFunction> Library;
		uint64_t Modules = 0;
		// The document before a change still being made, such as a value being
		// dragged, so all of it is one undo step.
		std::optional<engine::game::PropertyValue> Before;

		std::vector<MaterialGraphFault> Faults;
		// The compiler's text the faults were read from.
		std::string FaultLog;
		// The field being typed in, as node and param, and its text.
		std::string DraftField;
		std::string Draft;
		std::string NewFunction;
		std::string Status;

		// --- the preview ---
		// The last frame UpdateMaterialPreview ran in.
		int Frame = -1;
		// The Material whose values the preview wears, or null for the defaults.
		engine::ecs::Entity Material;
		engine::scene::SurfaceAppearance Look;
		engine::scene::GraphPermutations Permutations;
		// What each of Permutations.Materials is called and turns on.
		std::vector<std::pair<std::string, std::string>> Instances;
		// What the shown shader was built from.
		uint64_t PreviewKey = 0;
		// A world of its own with the graph's surface and the modules it includes, whose one material
		// wears it, so that it is made the way the shaders of every other world are.
		std::unique_ptr<engine::ecs::Store> PreviewWorld;
		engine::core::Name PreviewShader;
		// Whether that world holds the graph as it stands, and not the last one that made sense.
		bool PreviewWritten = false;
		// Whether a shader of this graph is installed, so there is one to draw.
		bool PreviewReady = false;
	};
}
