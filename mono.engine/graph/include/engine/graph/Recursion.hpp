#pragma once

// How deep a frame looks into itself, stated in its document.
//
// Mirrors, portals, doorways and render cameras each draw the world again for a
// picture the frame then uses. The graph stays acyclic: every such view is
// planned before it is recorded, and one inner view is a level of the plan. What
// a planner may spend is set on the node that takes the pictures:
//
//     set "recursion.mirror.depth" "2" "surface-capture"
//     set "recursion.mirror.budget" "1.5" "surface-capture"
//     set "recursion.mirror.scale" "0.5" "surface-capture"
//     set "recursion.doorway.graph" "Inner" "wormholes"
//
// They are ordinary settings, so a subgraph can expose one with `parameter`. A
// frame that states none draws what it drew before they existed.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace engine::graph {
	class RenderGraph;
	struct Node;

	// What makes a frame draw the world again.
	enum class RecursionSource : uint8_t {
		// A mirror seen in the frame or in another mirror.
		Mirror,
		// A mirror seen in a view that is drawn for another world's portal.
		Portal,
		// Another world seen through a flat doorway, or through a doorway in it.
		Doorway,
		// A `RenderCamera` whose picture the frame may show.
		Camera,
	};
	inline constexpr size_t RECURSION_SOURCE_COUNT = 4;

	// The word a setting names a source by: `mirror`, `portal`, `doorway`, `camera`.
	const char *Describe(RecursionSource source);

	// What every recursion setting starts with: `recursion.mirror.depth`.
	inline constexpr std::string_view RECURSION_SETTING = "recursion.";

	// The deepest level a document may ask for, per source. A camera has no depth:
	// one that sees another shows that one's last picture, a level a frame.
	inline constexpr std::array<uint32_t, RECURSION_SOURCE_COUNT> MAX_RECURSION_DEPTH{3, 4, 12, 0};

	// The smallest scale a level may be drawn at.
	inline constexpr float LEAST_RECURSION_SCALE = 0.125f;

	// What a frame allows one source.
	struct RecursionSettings {
		// Levels of inner views. Zero leaves it to the world and the renderer.
		uint32_t Depth = 0;
		// The most pixels the inner views of one frame may cover, or zero for no limit.
		uint64_t Pixels = 0;
		// The size of each level on the one that shows it: half gives a quarter of
		// the pixels at the first level and a sixteenth at the second.
		float Scale = 1.0f;
		// The frame the inner views draw with, by its name in the same set, or
		// invalid for the one they draw with anyway. Mirrors draw forward, inside
		// the capture node, and take none.
		core::Name Graph{};

		bool operator==(const RecursionSettings &) const = default;
	};

	// One entry per source, by its value.
	using FrameRecursion = std::array<RecursionSettings, RECURSION_SOURCE_COUNT>;

	// The sources whose pictures a kind of node takes, or none.
	std::span<const RecursionSource> RecursionSourcesOf(core::Name kind);

	// Whether a source's inner views can draw with a frame of their own.
	bool TakesRecursionGraph(RecursionSource source);

	// The setting for one part of a source: `recursion.` + `mirror` + `.` + `depth`.
	std::string RecursionSettingName(RecursionSource source, std::string_view part);

	// Whether a setting names a frame of the set: `recursion.doorway.graph`.
	bool NamesRecursionGraph(core::Name setting);

	// What one node states about a source, with every number inside its range.
	RecursionSettings RecursionOf(const Node &node, RecursionSource source);

	// What a frame states, read once when it is compiled. Each source is answered
	// by the first enabled node that takes its pictures; one no node takes keeps
	// the defaults.
	FrameRecursion RecursionOf(const RenderGraph &graph);
}
