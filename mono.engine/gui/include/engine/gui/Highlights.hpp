#pragma once

// Which instances a `Highlight` covers, as data a renderer can match draw rows
// against.
//
// **The tree half of a highlight, and the same split `Adornments.hpp` makes.**
// A `Highlight` says what to tint and outline; turning that into pixels needs
// the adornee's drawn geometry, which is the renderer's. What is here answers
// the two questions every drawer would otherwise answer differently: what the
// highlight is about (`Adornee`, else the parent) and whether it may be drawn
// at all (enabled, and inside `Workspace`, `StarterGui`, a `PlayerGui` or
// `PluginGuiService`, the containment adornments use).
//
// `CollectHighlights` flattens every drawn highlight into a style table and a
// sorted list of the entity ids it covers. A draw row whose `Source` is in that
// list is drawn tinted and outlined; nothing here knows what a draw row is.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/gui/Enums.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::gui {

	// How many highlights draw at once in one world. Roblox's limit, and the
	// renderer's style table is sized to it; highlights past it are left out
	// in a stable order rather than flickering between frames.
	inline constexpr size_t MAX_HIGHLIGHTS = 31;

	// One drawn highlight's look, resolved from its `Highlight` component.
	struct HighlightStyle {
		// Fill tint and how opaque it is: 1 - `FillTransparency`.
		core::Color3 FillColor{1.0f, 0.0f, 0.0f};
		float FillOpacity = 0.5f;
		// Silhouette outline and how opaque it is: 1 - `OutlineTransparency`.
		core::Color3 OutlineColor{1.0f, 1.0f, 1.0f};
		float OutlineOpacity = 1.0f;
		// Whether what stands in front of the adornee hides it.
		HighlightDepthMode DepthMode = HighlightDepthMode::AlwaysOnTop;
		// Explicit padding so signing the table never reads an uninitialised byte.
		uint8_t Reserved[3] = {};
	};

	// One instance a highlight covers.
	struct HighlightSource {
		// The world the instance belongs to; invalid means the view's own.
		core::Name World;
		// The instance's entity id, compared with `scene::DrawInstance::Source`.
		uint64_t Source = 0;
		// Index into the style table.
		uint32_t Highlight = 0;
		// Explicit padding.
		uint32_t Reserved = 0;
	};

	// Every drawn highlight in a world, reused across frames.
	struct HighlightFrame {
		// One entry per drawn highlight, at most `MAX_HIGHLIGHTS`.
		std::vector<HighlightStyle> Styles;
		// Covered instances sorted by `(World, Source)`. An instance under two
		// highlights appears once, under the later one, which is the one that
		// draws over the other.
		std::vector<HighlightSource> Sources;

		// Empties both lists and keeps their capacity.
		void Clear() {
			Styles.clear();
			Sources.clear();
		}
	};

	// What a highlight is drawn over.
	//
	// `Adornee` when set, the parent when not, which is Roblox's rule. An
	// `Adornee` naming something destroyed is about nothing rather than quietly
	// falling back to the parent, for `AdorneeOf`'s reason.
	//
	// @param store     The world.
	// @param highlight The `Highlight` instance.
	// @return The adornee, or `ecs::NULL_ENTITY` when there is none.
	ecs::Entity HighlightAdornee(const ecs::Store &store, ecs::Entity highlight);

	// Whether a highlight should be drawn: enabled, with an adornee, and inside
	// one of the containers an adornment may draw from.
	//
	// @param store     The world.
	// @param highlight The `Highlight` instance.
	// @return Whether a drawer should draw it.
	bool HighlightDrawn(const ecs::Store &store, ecs::Entity highlight);

	// Collects every drawn highlight in a world.
	//
	// Highlights are taken in entity id order, so the style table and which
	// highlights fall past `MAX_HIGHLIGHTS` stay put from frame to frame. Each
	// covers its adornee and every descendant of it.
	//
	// **A mutable store even though this only reads**, for `EachAdornment`'s
	// reason: `Store::Each` defers structural changes and the deferral is state.
	//
	// @param store The world.
	// @param world The name written on each source; invalid means the view's own.
	// @param frame Cleared, then filled.
	void CollectHighlights(ecs::Store &store, core::Name world, HighlightFrame &frame);

	// Merges a second world's highlights into a frame, renumbering their
	// style indices and keeping the source list sorted. Styles past
	// `MAX_HIGHLIGHTS` are dropped with their sources.
	//
	// @param frame The frame to extend.
	// @param other The highlights to add.
	void AppendHighlights(HighlightFrame &frame, const HighlightFrame &other);
}
