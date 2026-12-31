#include <engine/core/FindName.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardCommons.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/world/Postbox.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::script {

	namespace {
		// Whether another shard says what is under an instance. `Workspace` is everybody's,
		// because each shard puts its own parts there.
		bool IsClosedParent(const ecs::Store &store, ecs::Entity parent) {
			return scene::IsGhost(store, parent) ||
				   (scene::IsHomeService(store, parent) && parent != scene::WorkspaceOf(store));
		}
	}

	namespace {
		// Whether scripts see an instance, for one store and one side of it, kept
		// while nothing the ancestor walk reads can have changed: `Versions` holds
		// the mutation versions of those components, and an escaped pointer to one
		// of them disables the memo. Direct mapped by entity id: a collision
		// recomputes, so it is sized above a scene of several thousand scripted
		// parts.
		struct VisibilityMemo {
			static constexpr size_t SLOTS = 16384;
			static constexpr uint32_t LAST_EPOCH = 0x7FFFFFFF;

			uint64_t Identity = 0;
			uint64_t ClassRevision = 0;
			std::array<uint64_t, 5> Versions{};
			std::array<uint64_t, SLOTS> Ids{};
			// The epoch an answer was taken in, times two, plus the answer. A
			// script that makes parts moves the key after every one, so the old
			// answers go stale by number and not by clearing every slot.
			std::array<uint32_t, SLOTS> Marks{};
			uint32_t Epoch = 0;
		};

		// The answer of `walk` for a live `instance`, from `memo` where it holds.
		// The first `Written` components are also written in place; the others are
		// marks that are only ever set and removed, which moves their version.
		template <size_t Written, class... Read, class Walk>
		bool
		Remembered(VisibilityMemo &memo, const ecs::Store &store, ecs::Entity instance, const Walk &walk) {
			// A snapshot apply writes parents as values without a reparent, so
			// the walk's own components are the key and not the tree's revision.
			const std::array<ecs::ComponentId, sizeof...(Read)> read{ecs::Components::Of<Read>()...};
			std::array<uint64_t, sizeof...(Read)> versions;
			for (size_t index = 0; index < read.size(); index++) {
				if (index < Written && store.ComponentMutationEscaped(read[index])) return walk();
				versions[index] = store.ComponentMutationVersion(read[index]);
			}
			const uint64_t classRevision = ecs::Classes::Revision();
			if (memo.Identity != store.Identity() || memo.ClassRevision != classRevision ||
				memo.Versions != versions) {
				memo.Identity = store.Identity();
				memo.ClassRevision = classRevision;
				memo.Versions = versions;
				if (++memo.Epoch > VisibilityMemo::LAST_EPOCH) {
					memo.Marks.fill(0);
					memo.Epoch = 1;
				}
			}

			const size_t slot = (instance.Id ^ (instance.Id >> 21)) % VisibilityMemo::SLOTS;
			if (memo.Ids[slot] == instance.Id && memo.Marks[slot] >> 1 == memo.Epoch)
				return (memo.Marks[slot] & 1) != 0;
			const bool visible = walk();
			memo.Ids[slot] = instance.Id;
			memo.Marks[slot] = (memo.Epoch << 1) | (visible ? 1u : 0u);
			return visible;
		}

		bool ServerVisible(const ecs::Store &store, ecs::Entity instance) {
			thread_local VisibilityMemo memo;
			return Remembered<
				3,
				ecs::InstanceClass,
				ecs::InstanceProjection,
				ecs::Hierarchy,
				ecs::ClientLocal,
				gui::PlayerGuiCopy>(memo, store, instance, [&] {
				return !ecs::IsClientLocalInstance(store, instance) && !gui::IsPlayerGuiCopy(store, instance);
			});
		}

		// A client sees its own copies, never the server rows they come from,
		// including a row whose copy the projection has not made yet.
		bool ClientVisible(const ecs::Store &store, ecs::Entity instance) {
			thread_local VisibilityMemo memo;
			return Remembered<
				2,
				ecs::Hierarchy,
				ecs::InstanceName,
				ecs::ClientLocal,
				gui::PlayerGuiSource,
				gui::PlayerGuiCopy>(memo, store, instance, [&] {
				return !gui::IsPlayerGuiSource(store, instance) &&
					   !gui::IsUnprojectedPlayerGuiRow(store, instance);
			});
		}
	}

	bool InstanceVisibleToScript(const ecs::Store &store, ecs::Entity instance, bool clientExecution) {
		if (!store.Alive(instance)) return false;
		return clientExecution || store.AdoptOnly() ? ClientVisible(store, instance)
													: ServerVisible(store, instance);
	}

	bool ArrivalReachesScripts(const ecs::Store &store, ecs::Entity instance) {
		return InstanceVisibleToScript(store, instance, false) ||
			   InstanceVisibleToScript(store, instance, true);
	}

	ecs::Entity InstanceForScriptRead(const ecs::Store &store, ecs::Entity instance, bool clientExecution) {
		if (instance == ecs::NULL_ENTITY || instance == DATA_MODEL) return instance;
		if (!clientExecution && !store.AdoptOnly()) {
			return store.Alive(instance) && ServerVisible(store, instance) ? instance : ecs::NULL_ENTITY;
		}
		if (store.Alive(instance) && ClientVisible(store, instance)) return instance;
		// A client reads a server row through its copy.
		if (!store.Alive(instance) || gui::IsPlayerGuiSource(store, instance)) {
			return gui::FindPlayerGuiCopy(store, instance);
		}
		return gui::IsUnprojectedPlayerGuiRow(store, instance) ? ecs::NULL_ENTITY : instance;
	}

	void EachInstanceChild(
		const ecs::Store &store,
		ecs::Entity instance,
		const std::function<void(ecs::Entity)> &body,
		bool clientExecution
	) {
		instance = InstanceForScriptRead(store, instance, clientExecution);
		if (instance == ecs::NULL_ENTITY) return;
		if (instance == DATA_MODEL) {
			store.EachRoot([&](ecs::Entity root) {
				if (IsGameService(store, root) && InstanceVisibleToScript(store, root, clientExecution))
					body(root);
			});
			return;
		}
		store.EachChild(instance, [&](ecs::Entity child) {
			if (InstanceVisibleToScript(store, child, clientExecution)) body(child);
		});
	}

	void EachInstanceDescendant(
		const ecs::Store &store,
		ecs::Entity instance,
		const std::function<void(ecs::Entity)> &body,
		bool clientExecution
	) {
		instance = InstanceForScriptRead(store, instance, clientExecution);
		if (instance == ecs::NULL_ENTITY) return;
		if (instance == DATA_MODEL) {
			EachInstanceChild(
				store,
				instance,
				[&](ecs::Entity service) {
					body(service);
					EachInstanceDescendant(store, service, body, clientExecution);
				},
				clientExecution
			);
			return;
		}
		store.EachDescendant(instance, [&](ecs::Entity child) {
			if (InstanceVisibleToScript(store, child, clientExecution)) body(child);
		});
	}

	namespace {
		// Which scriptable property each name read on a class resolves to,
		// null included, so a script's member reads stop scanning the class's
		// property list. Kept while `Classes::Revision` holds still, which is
		// also what keeps descriptor pointers in place; per class index, and
		// started again past a size a script's vocabulary does not reach.
		struct PropertyLookups {
			static constexpr size_t MAXIMUM = 8192;

			struct TextHash {
				using is_transparent = void;
				size_t operator()(std::string_view text) const {
					return std::hash<std::string_view>{}(text);
				}
			};
			using Names =
				std::unordered_map<std::string, const ecs::PropertyDescriptor *, TextHash, std::equal_to<>>;

			uint64_t Revision = 0;
			size_t Size = 0;
			std::vector<Names> Classes;
		};
	}

	const ecs::PropertyDescriptor *
	ScriptableProperty(const ecs::Store &store, ecs::Entity instance, std::string_view name) {
		const ecs::ClassId id = store.ClassOf(instance);
		if (!id.IsValid()) return nullptr;

		thread_local PropertyLookups lookups;
		const uint64_t revision = ecs::Classes::Revision();
		if (lookups.Revision != revision || lookups.Size >= PropertyLookups::MAXIMUM) {
			lookups.Revision = revision;
			lookups.Size = 0;
			lookups.Classes.clear();
		}
		if (lookups.Classes.size() <= id.Index) lookups.Classes.resize(static_cast<size_t>(id.Index) + 1);
		PropertyLookups::Names &names = lookups.Classes[id.Index];
		if (const auto found = names.find(name); found != names.end()) return found->second;

		const ecs::PropertyDescriptor *resolved = nullptr;
		for (const ecs::PropertyDescriptor &property : ecs::Classes::Describe(id).Properties) {
			if (property.Spelling == name) {
				resolved = property.Scriptable ? &property : nullptr;
				break;
			}
		}
		names.emplace(std::string(name), resolved);
		lookups.Size++;
		return resolved;
	}

	ScriptCapabilities PropertyCapabilities(const ecs::PropertyDescriptor &property) {
		if (property.Kind != ecs::PropertyKind::Resource || property.Reads == nullptr)
			return ScriptCapabilities::None;
		return property.Reads->Contains(ecs::Components::Of<scene::AudioState>()) ? ScriptCapabilities::Audio
																				  : ScriptCapabilities::None;
	}

	bool IsGameService(const ecs::Store &store, ecs::Entity instance) {
		if (!store.Alive(instance) || store.ParentOf(instance) != ecs::NULL_ENTITY) return false;
		if (store.Has<scene::ServiceComponent>(instance)) return true;
		// `gui` registers its service below `Instance`, with no service row.
		static const core::Name GUI_SERVICE("GuiService");
		const ecs::ClassId gui = ecs::Classes::Find(GUI_SERVICE);
		return gui.IsValid() && store.ClassOf(instance) == gui;
	}

	bool ReadInstanceProperty(
		const ecs::Store &store,
		ecs::Entity instance,
		const ecs::PropertyDescriptor &property,
		void *value,
		size_t bytes,
		bool clientExecution
	) {
		instance = InstanceForScriptRead(store, instance, clientExecution);
		if (instance == ecs::NULL_ENTITY || !property.Scriptable ||
			!store.GetProperty(instance, property, value, bytes))
			return false;
		if (property.Type == ecs::PropertyType::Reference && bytes == sizeof(ecs::Entity)) {
			auto &reference = *static_cast<ecs::Entity *>(value);
			reference = InstanceForScriptRead(store, reference, clientExecution);
			// The change signal comes when it is there: see `ChangeQueue::Poll`.
			if (world::IsArriving(store, reference)) reference = ecs::NULL_ENTITY;
			// A service is at the top of the tree, under `game`.
			static const core::Name PARENT("Parent");
			if (reference == ecs::NULL_ENTITY && property.Name == PARENT && IsGameService(store, instance))
				reference = DATA_MODEL;
		}
		return true;
	}

	bool WriteInstanceProperty(
		ecs::Store &store,
		ecs::Entity instance,
		const ecs::PropertyDescriptor &property,
		const void *value,
		size_t bytes,
		bool clientExecution
	) {
		if (!property.Scriptable || !property.Writable) return false;
		static const core::Name PARENT("Parent");
		const ecs::Entity nowhere;
		if (property.Name == PARENT && value != nullptr && bytes == sizeof(ecs::Entity) &&
			!store.Alive(*static_cast<const ecs::Entity *>(value)))
			value = &nowhere;
		else if (property.Type == ecs::PropertyType::Reference && value != nullptr &&
				 bytes == sizeof(ecs::Entity) && *static_cast<const ecs::Entity *>(value) == DATA_MODEL)
			return false;
		const bool client = clientExecution || store.AdoptOnly();
		// What another shard owns is neither written here nor given children.
		if (scene::IsGhost(store, instance) || scene::IsHomeService(store, instance) ||
			(property.Name == PARENT && value != nullptr && bytes == sizeof(ecs::Entity) &&
			 IsClosedParent(store, *static_cast<const ecs::Entity *>(value))))
			return false;
		if (!client && ecs::IsClientLocalInstance(store, instance)) return false;
		if (!client && property.Type == ecs::PropertyType::Reference && value != nullptr &&
			bytes == sizeof(ecs::Entity) &&
			ecs::IsClientLocalInstance(store, *static_cast<const ecs::Entity *>(value)))
			return false;
		if (client && property.Kind == ecs::PropertyKind::Resource && !property.PredictedWritable &&
			!property.ReplicaLocalWrite)
			return false;
		const bool owned = ecs::Store::IsPredicted(instance) && store.Alive(instance) &&
						   ecs::IsClientLocalInstance(store, instance);
		bool standaloneCamera = false;
		if (clientExecution && !store.AdoptOnly() && !owned &&
			store.ClassOf(instance) == scene::WorldCameraClass()) {
			const auto *active = store.Resource<scene::ActiveCamera>();
			const auto *local = store.Resource<scene::LocalPlayer>();
			standaloneCamera = local != nullptr && store.Alive(local->Instance) && active != nullptr &&
							   active->Entity == instance;
		}
		if ((clientExecution || store.AdoptOnly()) && !owned && !standaloneCamera &&
			!(property.PredictedWritable && ecs::Store::IsPredicted(instance)) && !property.ReplicaLocalWrite)
			return false;
		if (!owned) return store.SetProperty(instance, property, value, bytes);
		return store.SetPropertyAuthored(instance, property, value, bytes);
	}

	ecs::Entity FindInstanceChild(
		const ecs::Store &store,
		ecs::Entity instance,
		std::string_view name,
		bool recursive,
		bool clientExecution
	) {
		// A name nothing has is a name no child has.
		const core::Name wanted = core::FindName(name);
		if (!wanted.IsValid()) return ecs::NULL_ENTITY;
		// The store stops at the first match, and that is the answer unless the
		// script may not see it. Only then are all of them looked at.
		if (instance != DATA_MODEL) {
			const ecs::Entity held = InstanceForScriptRead(store, instance, clientExecution);
			if (held == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
			const ecs::Entity nearest = store.FindFirstChild(held, name, recursive);
			if (nearest == ecs::NULL_ENTITY || InstanceVisibleToScript(store, nearest, clientExecution))
				return nearest;
		}
		ecs::Entity found;
		const auto match = [&](ecs::Entity child) {
			if (found == ecs::NULL_ENTITY && store.InstanceNameOf(child) == wanted) found = child;
		};
		EachInstanceChild(store, instance, match, clientExecution);
		if (found == ecs::NULL_ENTITY && recursive)
			EachInstanceDescendant(store, instance, match, clientExecution);
		return found;
	}

	bool InstanceAlive(const ecs::Store &store, ecs::Entity instance) {
		return store.Alive(instance);
	}

	ecs::ClassId InstanceClassOf(const ecs::Store &store, ecs::Entity instance) {
		return store.ClassOf(instance);
	}

	bool InstanceIsA(const ecs::Store &store, ecs::Entity instance, ecs::ClassId wanted) {
		return store.IsA(instance, wanted);
	}

	core::Name InstanceNameOf(const ecs::Store &store, ecs::Entity instance) {
		return store.InstanceNameOf(instance);
	}

	ecs::Entity InstanceParentOf(const ecs::Store &store, ecs::Entity instance) {
		return store.ParentOf(instance);
	}

	InstanceCreateResult CreateScriptInstance(
		ecs::Store &store, std::string_view className, ecs::Entity parent, bool clientExecution
	) {
		const ecs::ClassId id = ecs::Classes::Find(core::FindName(className));
		// Under `game` and no service is loose, as it is for a written `Parent`.
		if (parent == DATA_MODEL) parent = ecs::NULL_ENTITY;
		if (!id.IsValid()) {
			return {.Failure = InstanceCreateFailure::UnknownClass};
		}
		if (!ecs::Classes::Describe(id).Creatable) {
			return {.Failure = InstanceCreateFailure::NotCreatable};
		}

		if (!clientExecution && !store.AdoptOnly() &&
			(ecs::Classes::Describe(id).RuntimeLocal || ecs::IsClientLocalInstance(store, parent)))
			return {.Failure = InstanceCreateFailure::StoreRefused};

		const bool local = clientExecution || store.AdoptOnly() || ecs::Classes::Describe(id).RuntimeLocal ||
						   ecs::IsClientLocalInstance(store, parent);
		const ecs::Entity instance =
			local ? store.CreatePredictedInstance(id, className) : store.CreateInstance(id, className);
		if (instance == ecs::NULL_ENTITY) {
			return {.Failure = InstanceCreateFailure::StoreRefused};
		}

		if (local) store.Set(instance, ecs::ClientLocal{});

		if (parent != ecs::NULL_ENTITY &&
			(IsClosedParent(store, parent) || !store.SetParent(instance, parent))) {
			store.DestroyInstance(instance);
			return {.Failure = InstanceCreateFailure::ParentRefused};
		}
		return {.Instance = instance};
	}
	ecs::Entity CloneScriptInstance(ecs::Store &store, ecs::Entity source, bool clientExecution) {
		if (!clientExecution && !store.AdoptOnly() && ecs::IsClientLocalInstance(store, source))
			return ecs::NULL_ENTITY;
		const bool local = clientExecution || store.AdoptOnly() || ecs::IsClientLocalInstance(store, source);
		const ecs::Entity copy = local ? store.ClonePredictedInstance(source) : store.CloneInstance(source);
		// Made from another shard's, it is this one's own.
		if (scene::IsGhost(store, copy)) {
			std::vector<ecs::Entity> rows{copy};
			store.EachDescendant(copy, [&](ecs::Entity below) { rows.push_back(below); });
			for (const ecs::Entity row : rows) {
				store.Remove<scene::ShardGhost>(row);
				store.Remove<scene::Suspended>(row);
			}
		}
		if (local && copy != ecs::NULL_ENTITY) {
			std::vector<ecs::Entity> pending{copy};
			while (!pending.empty()) {
				const ecs::Entity instance = pending.back();
				pending.pop_back();
				store.Set(instance, ecs::ClientLocal{});
				store.EachChild(instance, [&](ecs::Entity child) { pending.push_back(child); });
			}
		}
		return copy;
	}
}
