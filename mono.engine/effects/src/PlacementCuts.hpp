#pragma once

// Whether what hangs on a part has gone a way or was put elsewhere by a cut.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>

#include <cstdint>

namespace engine::effects {
	// How often `scene::CutTo` has moved the part that something hangs on. Between
	// two places taken at different counts there is no way.
	//
	// @param holder The part, or an attachment on it at any depth.
	inline uint32_t CutsOf(const ecs::Store &store, ecs::Entity holder) {
		core::CFrame local;
		if (store.Get<scene::Attachment>(holder) != nullptr)
			holder = scene::AttachmentPart(store, holder, local);
		const auto *cut = store.Get<scene::PlacementCut>(holder);
		return cut == nullptr ? 0 : cut->Count;
	}
}
