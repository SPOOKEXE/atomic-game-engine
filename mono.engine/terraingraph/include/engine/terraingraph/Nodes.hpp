#pragma once

// The nodes a land is written with.
//
// Every number between nodes is a `terrain.field`: one value for each place. An input that no
// link reaches takes the number set under the same name on its node.
//
// @tier L6 · shared

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace engine::ang {
	class Registry;
}

namespace engine::terraingraph {
	// The type of everything that runs along a link.
	inline constexpr std::string_view FIELD_TYPE = "terrain.field";

	// All nodes, for palettes, inspectors and views. Made once and never changed.
	//
	// @threadsafe
	const ang::Registry &TerrainNodes();

	// What a node does, in one sentence, or empty for one there is not.
	std::string_view NodeSummary(std::string_view id);

	// A land that ships with the engine, as a document.
	struct LandPreset {
		std::string_view Name;
		// What one sees, in one sentence.
		std::string_view Summary;
		std::string_view Text;
	};
	// By name.
	std::span<const LandPreset> LandPresets();
	const LandPreset *FindLandPreset(std::string_view name);
}
