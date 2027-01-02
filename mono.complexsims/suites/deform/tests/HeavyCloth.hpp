#pragma once

// Cloth and soft bodies as these cases were measured: under a fall of 196.2, which
// is twenty times what the engine gives a new one. Make a row through this wherever
// a case does not set `Gravity` itself, or its numbers mean nothing.

#include <engine/ecs/Store.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/SoftBody.hpp>

namespace engine::deform::test {
	inline constexpr core::Vector3 HEAVY_GRAVITY{0.0f, -196.2f, 0.0f};

	template <class... Rows> void PullHard(ecs::Store &store, ecs::Entity made) {
		const auto pull = [&]<class Row>() {
			if (store.Has<Row>(made)) store.GetMutable<Row>(made)->Gravity = HEAVY_GRAVITY;
		};
		(pull.template operator()<Rows>(), ...);
	}

	// `CreateInstance`, and the row it made pulled at `HEAVY_GRAVITY`. A
	// `MeshSoftBody` keeps its zero.
	inline ecs::Entity MakeHeavy(ecs::Store &store, ecs::ClassId id) {
		const ecs::Entity made = store.CreateInstance(id);
		PullHard<scene::ClothGroup, scene::ClothStrand, scene::MeshCloth, scene::SoftBody, scene::SoftTissue>(
			store, made
		);
		return made;
	}
}
