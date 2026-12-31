#pragma once

// Decides whether ECS source changes require every draw row again, some of them, or
// only pose work.

#include <engine/ecs/Entity.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>

#include <cstddef>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::render {

	struct PresentationSourceDamage {
		bool Pose = false;
		bool Full = false;
		// Whether the look of any row was written, and whether such a write was
		// cleared before this look.
		//@{
		bool RowsWritten = false;
		bool RowsCleared = false;
		//@}
		// Whether anything gained or lost a component that rows are made from. It may be
		// a thing that is not drawn, which `CollectPresentationSourceDamage` finds out.
		bool Joined = false;
		// The drawables whose own look was written.
		std::vector<ecs::Entity> Rows{};
	};

	PresentationSourceDamage CollectPresentationSourceDamage(
		ecs::Store &store, DrawList &drawList, size_t matching, size_t skeletons, size_t bones
	);
}
