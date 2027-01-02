#pragma once

// Baking animation content held by a world's instances.
//
// The assets library works on rigs and clips; a world holds `Bone` instances
// and `AnimationBuffer` bytes. These turn one into the other and back, for the
// methods scripts call and for the engine's own code.
//
// @tier L10 · shared

#include <engine/assets/Animation.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/PoseDatabase.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	// The joints of a rig in palette order, read off the `Bone` instances under
	// an entity with a `Skeleton`. Empty when the bones do not form a rig.
	std::vector<assets::MeshJoint> RigJoints(const ecs::Store &store, ecs::Entity rig);

	// The clip an `Animation` instance's buffer holds, or nothing for one that
	// names published content, which this world does not have the bytes of.
	std::optional<assets::AnimationData> ClipDataOf(const ecs::Store &store, ecs::Entity animation);

	// Creates an `Animation` holding `clip` under `parent`, with its
	// `AnimationBuffer` under it. A `bound` above zero compresses the clip to
	// within that many metres on `joints`, and keeps the plain keys when it
	// cannot. The instances are the client's own when `parent` is.
	// @return The `Animation`, or a null entity.
	ecs::Entity CreateAnimation(
		ecs::Store &store,
		ecs::Entity parent,
		std::string_view name,
		core::Name rig,
		std::span<const assets::MeshJoint> joints,
		const assets::AnimationData &clip,
		float bound
	);

	// Bakes a `MotionDatabase` from the `Animation` children it has.
	// @param looped Names of the clips whose end meets their start.
	// @param error  Why it failed, naming the clip or bone.
	bool BuildMotionDatabase(
		ecs::Store &store,
		ecs::Entity database,
		std::span<const assets::MeshJoint> joints,
		std::span<const std::string> looped,
		const assets::PoseDatabaseSettings &settings,
		std::string &error
	);

	// Fills a `MotionDatabase` with the built-in walking, moved onto `rig` by its
	// bones' names when one is given, and bakes it. Replaces children of the
	// same names.
	bool BuildLocomotionDatabase(
		ecs::Store &store, ecs::Entity database, ecs::Entity rig, float bound, std::string &error
	);
}
