#pragma once

// Which system a piece of work belongs to, for whoever counts what a system holds.
//
// Every `ENGINE_PROFILE` scope states a category. The frame graph keeps it for as long as
// it records, which is while a panel is open. Memory made before that has an owner too, so
// the thread remembers the system it works for in every build, and a heap tag the system
// it was opened for.
//
// @tier L0 · shared

#include <engine/core/FrameGraph.hpp>

#include <cstdint>
#include <string_view>

namespace engine::core {
	// Whether a scope of this category says for which system it works. General engine work
	// and waiting belong to whichever system asked for them.
	//
	// @since v0.28
	constexpr bool NamesSystem(ProfileCategory category) {
		return category != ProfileCategory::Engine && category != ProfileCategory::Idle &&
			   category != ProfileCategory::Gpu && category < ProfileCategory::Count;
	}

	// The system the calling thread works for: the category of the innermost open scope that
	// names one, and `Engine` outside of all. Known in every build, recording or not.
	//
	// @threadsafe
	// @since v0.28
	ProfileCategory CurrentSystem();

	// The system a heap tag was opened for, or that of the nearest tag above it with one.
	// `Engine` without the allocator hooks.
	//
	// @param node An index in the tree of `HeapProfile`.
	// @threadsafe
	// @since v0.28
	ProfileCategory SystemOfHeapTag(uint32_t node);

	// Files the heap tag open on this thread under `system`, provided it is the one named
	// `name`. A tag of that name already filed under another system stays there, and the
	// thread goes on in a tag of its own beside it.
	//
	// `FrameGraph::Scope` does this for the tag its macro opened. Call it after an
	// `ENGINE_HEAP_SCOPE` that stands for a system by itself.
	//
	// @since v0.28
	void FileHeapTag(std::string_view name, ProfileCategory system);
}
