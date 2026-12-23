#include <engine/ecs/Store.hpp>
#include <engine/scene/streaming/ShardCommons.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/script/EcsInstanceMethods.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ShardCopies.hpp>

#include <algorithm>
#include <array>

namespace engine::script {
	void RaiseUnlessHome(ScriptCall &call, std::string_view what) {
		const auto *shard = call.World().Resource<scene::WorldShard>();
		if (shard == nullptr || shard->IsHome()) return;
		const std::string why =
			std::string(what) + " the same in all shards, and '" +
			std::string(shard->Table.NameOf(0).Text()) +
			"' owns them. Set them there, or send that shard a message with MessagingService";
		call.Raise(why.c_str());
	}

	std::string ShardCopyRefusal(const ecs::Store &store, ecs::Entity instance) {
		if (scene::IsHomeService(store, instance)) {
			const auto *shard = store.Resource<scene::WorldShard>();
			return "'" + std::string(store.InstanceNameOf(instance).Text()) + "' belongs to '" +
				   std::string(shard->Table.NameOf(0).Text()) +
				   "', which all shards share. Write it there, or send that shard a message with "
				   "MessagingService";
		}
		if (!scene::IsGhost(store, instance)) return {};
		return "'" + std::string(store.InstanceNameOf(instance).Text()) + "' is a copy, and '" +
			   scene::GhostOwnerOf(store, instance) +
			   "' owns it. Write it there, or send that shard a message with MessagingService";
	}

	std::string ShardCopyRefusal(const ecs::Store &store, ecs::Entity instance, std::string_view method) {
		// Each shard works with a service as its own, but does not change what it is.
		if (scene::IsHomeService(store, instance)) {
			constexpr std::array<std::string_view, 4> WRITES{
				"SetAttribute", "AddTag", "RemoveTag", "SetMinutes"
			};
			if (std::ranges::any_of(WRITES, [&](std::string_view prefix) {
					return method.starts_with(prefix);
				}))
				return ShardCopyRefusal(store, instance);
			return {};
		}
		if (!scene::IsGhost(store, instance)) return {};
		// Beside `Get`, `Find` and the like. `Clone` makes something of this shard's own.
		// `LoadCharacter` asks the shard that has the player.
		constexpr std::array<std::string_view, 16> READS{
			"LoadCharacter",
			"WaitForChild",
			"Clone",
			"To",
			"From",
			"Raycast",
			"Overlap",
			"Blockcast",
			"Sphere",
			"Shapecast",
			"Capsule",
			"Query",
			"Sample",
			"Fire",
			"Invoke",
			"Display"
		};
		if (ReadOnlyMethodName(method) ||
			std::ranges::any_of(READS, [&](std::string_view prefix) { return method.starts_with(prefix); }))
			return {};
		return ShardCopyRefusal(store, instance);
	}
}
