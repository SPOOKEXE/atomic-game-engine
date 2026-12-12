#pragma once

#include <engine/render/presentation/WorldPresentation.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::render {

	// Applies source-owned state before the list becomes the stable source-row prefix.
	void FinalizePresentationSourceRows(ecs::Store &store, DrawList &drawList, bool removeFullyTransparent);

	// Appends physical particle rows after the cached prefix. Returns whether
	// any row was appended.
	bool AppendPresentationDerivedRows(ecs::Store &store, DrawList &drawList);
}
