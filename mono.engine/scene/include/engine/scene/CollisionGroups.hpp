#pragma once

// A world's collision groups, and the edits that keep its colliders in step.
//
// `spatial::CollisionGroups` is the table. This is the world resource that
// holds one, saved and replicated as `scene.CollisionGroups` beside the
// `Collider::Layer` and `Collider::Mask` bits it explains.
//
// **Edit through these functions and not through the resource.** A matrix edit
// also rewrites the mask of every collider in the two groups, and removing a
// group moves its members to `Default` in the same call, so no tick ever reads
// a collider whose bits disagree with the table. Each rewrite goes through the
// store's change marks, which is what rebuilds physics pairs and wakes bodies.
//
// A collider whose mask is not its group's own, such as one a system switched
// off with an empty mask, keeps its mask.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/spatial/CollisionGroups.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	struct Collider;

	// The longest group name an edit accepts, in bytes.
	inline constexpr size_t MAXIMUM_COLLISION_GROUP_NAME = 100;

	// Why an edit to a world's collision groups was refused.
	enum class CollisionGroupStatus : uint8_t {
		Ok,
		// The name is empty or longer than `MAXIMUM_COLLISION_GROUP_NAME`.
		InvalidName,
		// All thirty-two indexes are taken.
		Full,
		// Nothing registered that name.
		Unknown,
		// Another group already has the new name.
		Taken,
		// `Default` cannot be removed or renamed.
		Reserved,
	};

	// What a status means, as a sentence fragment for an error message.
	std::string_view Describe(CollisionGroupStatus status);

	// The world's groups. A world nobody configured holds `Default` alone.
	const spatial::CollisionGroups &CollisionGroupsOf(const ecs::Store &store);

	// The group a collider is in: the lowest layer bit it holds. Invalid for a
	// collider on no layer.
	core::Name CollisionGroupOf(const ecs::Store &store, const Collider &collider);

	// Adds a group that meets every other. `Ok` when it already exists.
	CollisionGroupStatus RegisterCollisionGroup(ecs::Store &store, std::string_view name);

	// Removes a group and moves its colliders to `Default`.
	CollisionGroupStatus RemoveCollisionGroup(ecs::Store &store, std::string_view name);

	// Gives a group another name. Its colliders stay in it.
	CollisionGroupStatus RenameCollisionGroup(ecs::Store &store, std::string_view from, std::string_view to);

	// Sets whether two groups collide, and updates their colliders. The same
	// name twice sets whether a group collides with itself.
	CollisionGroupStatus SetCollisionGroupsCollidable(
		ecs::Store &store, std::string_view first, std::string_view second, bool collidable
	);

	// Puts a whole table in place, indexes included, and updates the colliders of
	// every group that changed. Members of a group the new table lacks move to
	// `Default`. For restoring a copy this world held before, as an undo does.
	void ReplaceCollisionGroups(ecs::Store &store, const spatial::CollisionGroups &groups);

	// Puts a collider in a group: its layer, and the mask the matrix gives it.
	CollisionGroupStatus
	SetCollisionGroup(const spatial::CollisionGroups &groups, Collider &collider, core::Name group);
}
