#include "RootScope.hpp"

#include "StaticColliders.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>

#include <algorithm>
#include <vector>

namespace engine::physics {

	namespace {
		// Every root's state is derived from the tree, so a snapshot carries
		// none of it and a load starts each root fresh.
		void WriteRootWorlds(core::ByteWriter &, const void *, size_t) {}

		void ReadRootWorlds(core::ByteReader &, void *destination, size_t count) {
			auto *worlds = static_cast<PhysicsRootWorlds *>(destination);
			for (size_t index = 0; index < count; index++)
				worlds[index] = PhysicsRootWorlds{};
		}

		bool RootWorldsRegistered() {
			static const core::Name name{PHYSICS_ROOT_WORLDS_COMPONENT};
			return ecs::Components::Find(name).IsValid();
		}

		const PhysicsRootState *SubRootState(const ecs::Store &store, ecs::Entity root) {
			if (!RootWorldsRegistered()) return nullptr;
			const PhysicsRootWorlds *worlds = store.Resource<PhysicsRootWorlds>();
			if (worlds == nullptr) return nullptr;
			const auto found = worlds->Roots.find(root.Id);
			return found == worlds->Roots.end() ? nullptr : &found->second;
		}
	}

	void RegisterPhysicsRootWorlds() {
		ecs::Components::Register<PhysicsRootWorlds>(
			PHYSICS_ROOT_WORLDS_COMPONENT, WriteRootWorlds, ReadRootWorlds
		);
	}

	PhysicsScope PrimaryScope(ecs::Store &store) {
		PhysicsScope scope;
		// First: the only lookup that may add a resource.
		scope.Joints = PreparedJointStateMutable(store);
		scope.Root = scene::WorkspaceOf(store);
		scope.Primary = true;
		scope.World = PreparedWorldMutable(store);
		scope.Budget = PreparedWorkBudgetMutable(store);
		return scope;
	}

	PhysicsScope RootScope(ecs::Entity root, PhysicsRootState &state) {
		PhysicsScope scope;
		scope.Root = root;
		scope.Primary = false;
		scope.World = &state.World;
		scope.Budget = &state.Budget;
		scope.Joints = &state.Joints;
		return scope;
	}

	const PhysicsWorld *WorldOfRoot(const ecs::Store &store, ecs::Entity root) {
		if (root == ecs::NULL_ENTITY || root == scene::WorkspaceOf(store)) return PreparedWorld(store);
		const PhysicsRootState *state = SubRootState(store, root);
		return state == nullptr ? nullptr : &state->World;
	}

	const PhysicsWorld *PhysicsWorldOfRoot(const ecs::Store &store, ecs::Entity root) {
		return WorldOfRoot(store, root);
	}

	const PhysicsWorld *WorldOfBody(const ecs::Store &store, ecs::Entity body) {
		if (const auto *member = store.Get<scene::PhysicsRootMember>(body)) {
			const PhysicsRootState *state = SubRootState(store, member->Root);
			return state == nullptr ? nullptr : &state->World;
		}
		if (store.Has<scene::OutsideWorld>(body)) return nullptr;
		return PreparedWorld(store);
	}

	PhysicsWorld *WorldOfBodyMutable(ecs::Store &store, ecs::Entity body) {
		return const_cast<PhysicsWorld *>(WorldOfBody(store, body));
	}

	PhysicsRootWorlds *SyncPhysicsRoots(ecs::Store &store) {
		const bool registered = RootWorldsRegistered();
		PhysicsRootWorlds *worlds = registered ? store.ResourceMutable<PhysicsRootWorlds>() : nullptr;
		const ecs::Entity workspace = scene::WorkspaceOf(store);
		// The common case: Workspace is the only root and nothing was kept.
		const size_t roots = store.Query<const scene::PhysicsRoot>().Count();
		const size_t wanted =
			roots - (workspace != ecs::NULL_ENTITY && store.Has<scene::PhysicsRoot>(workspace));
		if (wanted == 0) {
			if (worlds != nullptr && !worlds->Roots.empty()) {
				for (const auto &[root, state] : worlds->Roots)
					ENGINE_INFO("physics root {} detached; its physics world is dropped", root);
				worlds->Roots.clear();
				worlds->Changed = {};
				ForgetRootStatics(store);
			}
			return nullptr;
		}
		if (worlds == nullptr) {
			RegisterPhysicsRootWorlds();
			store.SetResource(PhysicsRootWorlds{});
			worlds = store.ResourceMutable<PhysicsRootWorlds>();
		}
		static thread_local std::vector<uint64_t> live;
		live.clear();
		store.Query<const scene::PhysicsRoot>().Each([&](ecs::Entity root, const scene::PhysicsRoot &) {
			if (root != workspace) live.push_back(root.Id);
		});
		std::sort(live.begin(), live.end());
		// Drop roots that are gone, then start the new ones fresh.
		for (auto at = worlds->Roots.begin(); at != worlds->Roots.end();) {
			if (std::binary_search(live.begin(), live.end(), at->first)) {
				++at;
				continue;
			}
			ENGINE_INFO("physics root {} detached; its physics world is dropped", at->first);
			at = worlds->Roots.erase(at);
		}
		for (const uint64_t root : live) {
			if (worlds->Roots.contains(root)) continue;
			worlds->Roots.try_emplace(root);
			ENGINE_INFO("physics root {} attached; its physics world starts fresh", root);
		}
		return worlds;
	}
}
