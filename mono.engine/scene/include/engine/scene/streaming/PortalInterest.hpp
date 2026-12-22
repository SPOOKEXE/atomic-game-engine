#pragma once

// Which cells are wanted on the far side of a wormhole, and when one may be
// stepped out of.
//
// A viewer that sees a mouth also wants what is behind it, and a body about to
// go through needs the floor it lands on. Both are ordinary interest sources
// placed at the far mouth, so they are served, counted against budgets and cut
// short like any other. The far side of a mouth into another world is that
// world's to stream.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellDemand.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// Mouths one line of sight is followed through.
	inline constexpr uint32_t PORTAL_INTEREST_DEPTH = 3;
	// Far sides one source may ask for.
	inline constexpr size_t PORTAL_INTEREST_VIEWS = 8;
	// The smallest share of the view a mouth has to fill, as the square of its
	// radius over its distance, multiplied along a line of sight.
	inline constexpr float PORTAL_INTEREST_COVER = 1.0f / 4'096.0f;
	// Metres around a mouth's lens that must be loaded before anything leaves it.
	inline constexpr float PORTAL_ARRIVAL_MARGIN = 4.0f;

	// What following mouths came to, over every source that did.
	struct PortalClosure {
		// Far sides asked for as a view, and as somewhere to arrive.
		uint32_t Views = 0;
		uint32_t Arrivals = 0;
		// The most mouths seen through in a row.
		uint32_t Deepest = 0;
		// Mouths reached a second time, which end that line of sight.
		uint32_t Cycles = 0;
		// Mouths too small on screen to follow.
		uint32_t Hidden = 0;
		// Far sides left out because a source had as many as it may.
		uint32_t Clipped = 0;
	};

	// Appends the far sides of every mouth the sources from `first` on can see or
	// are about to enter.
	//
	// A camera, a Studio preview and a character see through a mouth, and what is
	// left of their range after the walk to it is the range on the far side. A
	// mouth is followed once for each source, along the line of sight with the
	// most range left. A character near a mouth also asks for the far side's
	// collision at `Gameplay`. `AppendViewerInterest` and
	// `AppendCharacterInterest` call this for what they add.
	//
	// @param first Where in `sources` to start reading.
	// @param closure Added to, when there is one.
	void AppendPortalInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		size_t first,
		std::vector<world::InterestSource> &sources,
		PortalClosure *closure = nullptr
	);

	// Appends what another world sees of this one: the surroundings of every mouth
	// that leads to one, and what is seen through other mouths from there.
	//
	// For whoever looks at this world from outside without a body in it: the
	// process that draws its side of a window, and a client on its way here.
	void AppendWindowInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		std::vector<world::InterestSource> &out,
		PortalClosure *closure = nullptr
	);

	// Whether everything declared around a place is in this world right now, so
	// a body can be put there. Always true for a world that does not stream, and
	// scenery is never waited for.
	//
	// @param reach  Metres around `at` that have to be loaded.
	// @param player Who it is for, or null for something that is nobody's. A group
	//               region also has to be open to them (`IsRegionOpen`).
	bool IsRegionLoaded(
		const ecs::Store &store, const core::Vector3 &at, float reach, ecs::Entity player = ecs::NULL_ENTITY
	);
}
