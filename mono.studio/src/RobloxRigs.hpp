#pragma once

// The rigs of an imported Roblox place: `KeyframeSequence` clips and the skin
// weights of its meshes, both named by bone in the file and numbered by slot
// here.

#include <engine/assets/Animation.hpp>
#include <engine/bake/RobloxMesh.hpp>
#include <engine/bake/RobloxModel.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace engine::ecs {
	class Store;
}

namespace studio {

	// A rig's bones, by name.
	using RigSlots = std::unordered_map<std::string_view, uint16_t>;

	// The slots of the bones under `root`, which holds a bound `Skeleton`.
	RigSlots RigSlotsOf(const engine::ecs::Store &store, engine::ecs::Entity root);

	// The rig `sequence` was made for: one in the nearest model above `instance`
	// or, failing that, the one in the world that has the most of its bones. Null
	// when no rig has any.
	engine::ecs::Entity RigForSequence(
		engine::ecs::Store &store, engine::ecs::Entity instance, const engine::bake::RobloxInstance &sequence
	);

	// A `KeyframeSequence` as a clip for a rig with `slots`. A pose of weight
	// zero, or of a bone the rig lacks, is left out, and an eased pose is sampled
	// into linear keys.
	engine::assets::AnimationData
	ReadKeyframeSequence(const engine::bake::RobloxInstance &sequence, const RigSlots &slots);

	// Fills `geometry`'s skin from `mesh`. A bone the rig lacks hands its
	// vertices to the nearest one above it that the rig has, or to `fallback`.
	void SkinToRig(
		const engine::bake::RobloxMesh &mesh,
		const RigSlots &slots,
		uint16_t fallback,
		engine::scene::EditableMeshGeometry &geometry
	);
}
