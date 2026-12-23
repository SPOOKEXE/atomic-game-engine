#include <engine/ecs/Store.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/script/EcsInstanceMethods.hpp>
#include <engine/script/ShardCopies.hpp>

#include <algorithm>
#include <array>

namespace engine::script {
	std::string ShardCopyRefusal(const ecs::Store &store, ecs::Entity instance) {
		if (!scene::IsGhost(store, instance)) return {};
		return "'" + std::string(store.InstanceNameOf(instance).Text()) + "' is a copy, and '" +
			   scene::GhostOwnerOf(store, instance) +
			   "' owns it. Write it there, or send that shard a message with MessagingService";
	}

	std::string ShardCopyRefusal(const ecs::Store &store, ecs::Entity instance, std::string_view method) {
		if (!scene::IsGhost(store, instance)) return {};
		// Beside `Get`, `Find` and the like. `Clone` makes something of this shard's own.
		constexpr std::array<std::string_view, 12> READS{
			"WaitForChild", "Clone",  "To",         "From",      "Raycast",     "Overlap",
			"Blockcast",    "Sphere", "Shapecast",  "Capsule",   "Query",       "Sample"
		};
		if (ReadOnlyMethodName(method) || std::ranges::any_of(READS, [&](std::string_view prefix) {
				return method.starts_with(prefix);
			}))
			return {};
		return ShardCopyRefusal(store, instance);
	}
}
