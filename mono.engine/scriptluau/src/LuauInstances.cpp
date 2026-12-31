#include "LuauBindings.hpp"

#include <engine/core/Log.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Video.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/ShardCopies.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/Subtree.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/CellState.hpp>

#include <algorithm>
#include <cstdint>
#include <lualib.h>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	namespace {
		using core::Name;
		using ecs::Entity;
		using ecs::PropertyDescriptor;
		using ecs::PropertyType;
		using ecs::Store;
		void PushInstance(lua_State *state, Entity entity);

		// The world every instance in this VM belongs to.
		//
		// Reached through the context on a light-userdata upvalue rather than a
		// global, so two runtimes over two worlds cannot reach each other's
		// store - the mistake a file-static would make available.
		Store &InstanceStoreOf(lua_State *state) {
			return *UpvalueContext(state).World;
		}

		Entity &CheckedInstanceStorage(lua_State *state, int index) {
			void *value = lua_touserdatatagged(state, index, TAG_INSTANCE);
			if (value == nullptr) {
				luaL_typeerrorL(state, index, "Instance");
			}
			return *static_cast<Entity *>(value);
		}

		Entity CheckInstance(lua_State *state, int index) {
			Entity &instance = CheckedInstanceStorage(state, index);
			const bool builtin = &instance == ContextOf(state).WorkspaceHandle;
			// Only the builtin service follows replica arrival or a reminted scene.
			// Ordinary instances retain their exact authored generation.
			if (builtin)
				instance = scene::WorkspaceOf(*ContextOf(state).World);
			else if (&instance == ContextOf(state).SoundServiceHandle)
				instance = scene::SoundServiceOf(*ContextOf(state).World);
			return instance;
		}

		bool IsRemoteEvent(const Store &store, Entity instance) {
			return store.IsA(instance, ecs::Classes::Find(core::Name("RemoteEvent")));
		}

		// The methods only the live Workspace answers. `OpenWorkspace` makes the table.
		void PushWorkspaceMethods(lua_State *state) {
			lua_getfield(state, LUA_REGISTRYINDEX, "engine.workspace.methods");
		}

		// This world's builtin `Workspace`, including a scene arriving after VM startup.
		//
		// The registry preserves builtin identity while its handle resolves the
		// current canonical service, including a scene whose handles were reminted.
		Entity WorkspaceEntity(lua_State *state) {
			lua_getfield(state, LUA_REGISTRYINDEX, "engine.workspace");
			Entity workspace = ecs::NULL_ENTITY;
			if (lua_touserdatatagged(state, -1, TAG_INSTANCE) != nullptr) {
				workspace = CheckInstance(state, -1);
			}
			lua_pop(state, 1);
			return workspace;
		}

		// Whether instances of a class may be the Workspace service. Asked for each
		// child of a list, and those are mostly of one class, so the last class that
		// is not a Workspace is remembered.
		bool MayBeWorkspace(LuauContext &context, ecs::ClassId id) {
			const uint64_t revision = ecs::Classes::Revision();
			if (id == context.PlainClass && revision == context.PlainClassRevision) return false;
			static const core::Name WORKSPACE("Workspace");
			if (ecs::Classes::IsA(id, ecs::Classes::Find(WORKSPACE))) return true;
			context.PlainClass = id;
			context.PlainClassRevision = revision;
			return false;
		}

		// Pushes the one userdata this VM holds for `entity`, making it on first use.
		//
		// A weak-valued registry table keyed by the entity id keeps the value
		// while any script references it, so `rawequal` and table keys hold
		// across every path that returns an instance. The current Workspace
		// always comes back as the builtin `workspace` global.
		void PushInstance(lua_State *state, Entity entity) {
			if (entity == DATA_MODEL) {
				lua_getfield(state, LUA_REGISTRYINDEX, "engine.game");
				return;
			}
			// `WorkspaceOf` scans every root, so it is asked only about an
			// instance of the Workspace class: the one that can be the service.
			LuauContext &context = ContextOf(state);
			const Store *world = context.World;
			if (entity != ecs::NULL_ENTITY && world != nullptr &&
				MayBeWorkspace(context, world->ClassOf(entity))) {
				lua_getfield(state, LUA_REGISTRYINDEX, "engine.workspace");
				if (lua_touserdatatagged(state, -1, TAG_INSTANCE) != nullptr &&
					entity == scene::WorkspaceOf(*world)) {
					return;
				}
				lua_pop(state, 1);
			}
			lua_getref(state, context.InstanceCacheRef);
			const bool cached = lua_istable(state, -1);
			if (cached) {
				GetWideKey(state, -1, entity.Id);
				if (lua_touserdatatagged(state, -1, TAG_INSTANCE) != nullptr) {
					lua_remove(state, -2);
					return;
				}
				lua_pop(state, 1);
			}
			// The service comes back as its global, so a table key made from one
			// finds the other. Asked only when no userdata is held yet.
			const bool soundService = context.SoundServiceHandle != nullptr && world != nullptr &&
									  entity != ecs::NULL_ENTITY && entity == scene::SoundServiceOf(*world);
			if (soundService) {
				lua_getfield(state, LUA_REGISTRYINDEX, "engine.soundservice");
				(void)CheckInstance(state, -1);
			} else {
				void *memory = NewTypedUserdata(state, sizeof(Entity), TAG_INSTANCE, "Instance");
				*static_cast<Entity *>(memory) = entity;
			}
			if (cached) {
				lua_pushvalue(state, -1);
				SetWideKey(state, -3, entity.Id);
				lua_remove(state, -2);
			} else {
				lua_remove(state, -2);
			}
		}

		// --- marshalling -----------------------------------------------------
		//
		// **A switch over `PropertyType` and nothing else.** No property is
		// named here and none ever should be: a property `scene` declares
		// tomorrow is readable and writable from Luau today, because this code
		// only ever learned the shapes a value can have.

		// **Both halves live at the bottom of this file and are declared in
		// `LuauBindings.hpp`.** They used to be file-local and took a
		// `PropertyDescriptor`, which was right while a property was the only
		// thing with a `PropertyType`. It is not: v0.12's ECS surface marshals
		// the same value types for a **component field**, which is not a
		// property and has no descriptor. Taking the type and the enum name
		// instead of the descriptor is what keeps that one switch rather than
		// two that agree until somebody edits one.

		// The method table, built once and shared by every instance.
		//
		// On the metatable rather than on each userdata, for the reason the
		// JavaScript side puts accessors on a prototype: a scene of five hundred
		// parts would otherwise carry five hundred copies of one closure.
		void PushMethods(lua_State *state) {
			lua_getref(state, ContextOf(state).InstanceMethodsRef);
		}

		// --- the metatable ---------------------------------------------------

		// The signals every instance answers, by name, sorted so `FindSignal`
		// can binary search it. One row per spelling: `MouseButton1Click` and
		// `Activated` are one signal under two names, and the `OnMouse*` rows
		// are the older aliases the JavaScript surface also keeps.
		//
		// **Offered on every instance rather than gated by class.** Nothing
		// fires a `PlayerAdded` at anything but `Players`, or a `DragStart` at
		// anything but a `UIDragDetector`, so a connection elsewhere is inert by
		// construction. A class test would run on every field access in the
		// world to turn a signal that never fires into an error.
		//
		// **Not `InputChanged`.** `gui::Router` produces pointer motion only,
		// and `MouseMoved` carries it with a position.
		//
		// This table is also what `LuauInstanceSignalNames` hands the editor,
		// so the vocabulary and the lookup cannot drift apart.
		struct SignalMember {
			std::string_view Name;
			SignalKind Kind;
		};

		constexpr SignalMember SIGNAL_MEMBERS[] = {
			{"Activated", SignalKind::GuiActivated},
			{"AncestryChanged", SignalKind::AncestryChanged},
			{"BudgetPressureChanged", SignalKind::BudgetPressureChanged},
			{"CellActivated", SignalKind::CellActivated},
			{"CellDeactivated", SignalKind::CellDeactivated},
			{"CellFailed", SignalKind::CellFailed},
			{"CellResumed", SignalKind::CellResumed},
			{"CellSuspended", SignalKind::CellSuspended},
			{"CharacterAdded", SignalKind::CharacterAdded},
			{"CharacterRemoving", SignalKind::CharacterRemoving},
			{"CharacterRosterChanged", SignalKind::CharacterRosterChanged},
			{"ChildAdded", SignalKind::ChildAdded},
			{"ChildRemoved", SignalKind::ChildRemoved},
			{"Deactivated", SignalKind::ToolDeactivated},
			{"DescendantAdded", SignalKind::DescendantAdded},
			{"DescendantRemoving", SignalKind::DescendantRemoving},
			{"DidLoop", SignalKind::AnimationDidLoop},
			{"Died", SignalKind::HumanoidDied},
			{"DragContinue", SignalKind::GuiDragContinue},
			{"DragEnd", SignalKind::GuiDragEnded},
			{"DragStart", SignalKind::GuiDragBegan},
			{"FocusLost", SignalKind::GuiFocusLost},
			{"Focused", SignalKind::GuiFocused},
			{"FreeFalling", SignalKind::HumanoidFreeFalling},
			{"InputBegan", SignalKind::GuiInputBegan},
			{"InputChanged", SignalKind::GuiInputChanged},
			{"InputEnded", SignalKind::GuiInputEnded},
			{"InsertRequested", SignalKind::GuiNodeInsertRequested},
			{"Interacted", SignalKind::AffordanceInteracted},
			{"Jumping", SignalKind::HumanoidJumping},
			{"MessageReceived", SignalKind::TextChatMessageReceived},
			{"MouseButton1Click", SignalKind::GuiActivated},
			{"MouseButton1Down", SignalKind::GuiMouseButton1Down},
			{"MouseButton1Up", SignalKind::GuiMouseButton1Up},
			{"MouseButton2Click", SignalKind::GuiMouseButton2Click},
			{"MouseButton2Down", SignalKind::GuiMouseButton2Down},
			{"MouseButton2Up", SignalKind::GuiMouseButton2Up},
			{"MouseEnter", SignalKind::GuiMouseEnter},
			{"MouseLeave", SignalKind::GuiMouseLeave},
			{"MouseMoved", SignalKind::GuiMouseMoved},
			{"OnMouse1Changed", SignalKind::GuiMouseButton1Changed},
			{"OnMouse1Down", SignalKind::GuiMouseButton1Down},
			{"OnMouse1Up", SignalKind::GuiMouseButton1Up},
			{"OnMouse2Changed", SignalKind::GuiMouseButton2Changed},
			{"OnMouse2Down", SignalKind::GuiMouseButton2Down},
			{"OnMouse2Up", SignalKind::GuiMouseButton2Up},
			{"OnParticleCollision", SignalKind::ParticleCollision},
			{"OnTeleport", SignalKind::PlayerTeleport},
			{"OriginMoved", SignalKind::OriginMoved},
			{"PlatformStanding", SignalKind::HumanoidPlatformStanding},
			{"PlayerAdded", SignalKind::PlayerAdded},
			{"PlayerEnteredRegion", SignalKind::PlayerEnteredRegion},
			{"PlayerLeftRegion", SignalKind::PlayerLeftRegion},
			{"PlayerRemoving", SignalKind::PlayerRemoving},
			{"RegionChanged", SignalKind::TerrainRegionChanged},
			{"RegionLeaving", SignalKind::RegionLeaving},
			{"RegionReady", SignalKind::RegionReady},
			{"Running", SignalKind::HumanoidRunning},
			{"SendingMessage", SignalKind::TextChatSendingMessage},
			{"StateChanged", SignalKind::HumanoidStateChanged},
			{"Stopped", SignalKind::AnimationStopped},
			{"TouchEnded", SignalKind::TouchEnded},
			{"Touched", SignalKind::Touched},
		};

		static_assert(
			std::ranges::is_sorted(SIGNAL_MEMBERS, {}, &SignalMember::Name),
			"SIGNAL_MEMBERS must stay sorted by name for FindSignal"
		);

		// The signal a member name means, or null when it names none. A binary
		// search over `SIGNAL_MEMBERS`: about five comparisons on the path every
		// property read takes, where a chain of ifs took one per signal.
		const SignalMember *FindSignal(std::string_view name) {
			const auto found = std::ranges::lower_bound(SIGNAL_MEMBERS, name, {}, &SignalMember::Name);
			return found != std::end(SIGNAL_MEMBERS) && found->Name == name ? found : nullptr;
		}

		// Raises unless this runtime was granted what a property needs.
		void RequirePropertyAccess(lua_State *state, const PropertyDescriptor &property) {
			const ScriptCapabilities needed = PropertyCapabilities(property);
			if (HasCapabilities(ContextOf(state).Access, needed)) return;
			const std::string_view capability = CapabilityName(needed);
			luaL_errorL(
				state,
				"'%s' requires the '%.*s' script capability",
				property.Name.Text().data(),
				static_cast<int>(capability.size()),
				capability.data()
			);
		}

		// --- members by atom ------------------------------------------------
		//
		// `part:GetAttribute(name)` asks `__index` for `GetAttribute`, which
		// tried every signal name, the class's properties and the other-class
		// methods before it reached the method table, and hashed the name again
		// to look it up there. `part.Transparency` took the same signal tests
		// and a hash before it found the property. What wins depends only on
		// the name and the class, so the answer is kept per class and atom.

		constexpr uint8_t ROUTE_UNKNOWN = 0;
		constexpr uint8_t ROUTE_METHOD = 1;
		constexpr uint8_t ROUTE_PROPERTY = 2;
		constexpr uint8_t ROUTE_INDEX = 3;
		constexpr int METHOD_REF_UNKNOWN = -2;

		// Whether a branch that comes before the property and method lookups
		// in `InstanceIndex` or `InstanceNewIndex` may claim `name`. Every
		// signal name counts whatever the class, since some of them depend on
		// a component rather than the class.
		bool NameIsSpecial(std::string_view name) {
			if (name == "Changed" || name == "Event" || name == "OnServerEvent" || name == "OnClientEvent" ||
				name == "CurrentCamera" || name == "Source")
				return true;
			if (name.starts_with("On") && name.ends_with("Invoke")) return true;
			return VideoSignalNamed(name).has_value() || SoundSignalNamed(name).has_value() ||
				   IsWebSocketSignalName(name) || FindSignal(name);
		}

		// The registry ref of the closure `atom` names in the table `push` puts on
		// the stack, or `LUA_NOREF`. `refs` keeps the answers for that table.
		int MethodRef(lua_State *state, std::vector<int> &refs, int atom, void (*push)(lua_State *)) {
			if (refs.size() <= static_cast<size_t>(atom)) refs.resize(MethodAtomCount(), METHOD_REF_UNKNOWN);
			int &ref = refs[static_cast<size_t>(atom)];
			if (ref != METHOD_REF_UNKNOWN) return ref;
			const std::string name(MethodAtomName(atom));
			push(state);
			lua_getfield(state, -1, name.c_str());
			ref = lua_isfunction(state, -1) ? lua_ref(state, -1) : LUA_NOREF;
			lua_pop(state, 2);
			return ref;
		}

		// What a live, classed `instance` answers for `atom`: the shared
		// method, a scriptable property, or neither, which takes the full
		// lookup. The property is the one `ScriptableProperty` finds.
		const LuauContext::InstanceRoute &
		RouteOf(lua_State *state, const Store &store, Entity instance, int atom) {
			static constexpr LuauContext::InstanceRoute FULL{nullptr, LUA_NOREF, ROUTE_INDEX};
			const ecs::ClassId id = store.ClassOf(instance);
			if (!id.IsValid()) return FULL;
			LuauContext &context = ContextOf(state);
			if (const uint64_t revision = ecs::Classes::Revision();
				context.InstanceRoutesRevision != revision) {
				context.InstanceRoutes.clear();
				context.InstanceRoutesRevision = revision;
			}
			std::vector<std::vector<LuauContext::InstanceRoute>> &routes = context.InstanceRoutes;
			if (routes.size() <= id.Index) routes.resize(static_cast<size_t>(id.Index) + 1);
			std::vector<LuauContext::InstanceRoute> &row = routes[id.Index];
			if (row.size() <= static_cast<size_t>(atom)) row.resize(MethodAtomCount());
			LuauContext::InstanceRoute &route = row[static_cast<size_t>(atom)];
			if (route.Kind != ROUTE_UNKNOWN) {
				if (route.Only == ecs::NULL_ENTITY || route.Only == instance) return route;
				// A scene that arrives may bring the Workspace back under another handle.
				if (instance != WorkspaceEntity(state)) return FULL;
				route.Only = instance;
				return route;
			}
			route.Kind = ROUTE_INDEX;
			const std::string_view name = MethodAtomName(atom);
			if (NameIsSpecial(name)) return route;
			if (const PropertyDescriptor *property = ScriptableProperty(store, instance, name)) {
				route.Property = property;
				route.Kind = ROUTE_PROPERTY;
			} else if (!IsOtherClassMethod(store, instance, name)) {
				route.Method = MethodRef(state, context.InstanceMethodRefs, atom, PushMethods);
				if (route.Method == LUA_NOREF && instance == WorkspaceEntity(state)) {
					route.Method = MethodRef(state, context.WorkspaceMethodRefs, atom, PushWorkspaceMethods);
					route.Only = instance;
				}
				if (route.Method != LUA_NOREF) route.Kind = ROUTE_METHOD;
			}
			return route;
		}

		// The route for the key at index two on a held instance, or null when
		// the key has no atom or the instance takes the full lookup: the game,
		// a destroyed instance or a classless one.
		const LuauContext::InstanceRoute *KeyRoute(lua_State *state, const Store &store, Entity held) {
			int atom = -1;
			if (lua_tostringatom(state, 2, &atom) == nullptr || atom < 0) return nullptr;
			if (held == DATA_MODEL || !store.Alive(held)) return nullptr;
			const LuauContext::InstanceRoute &route = RouteOf(state, store, held, atom);
			return route.Kind == ROUTE_INDEX ? nullptr : &route;
		}

		// Pushes a property's value, which `InstanceIndex` has found.
		int PushInstanceProperty(
			lua_State *state,
			const Store &store,
			Entity instance,
			const PropertyDescriptor &property,
			bool clientExecution,
			const char *field
		) {
			RequirePropertyAccess(state, property);

			// **The one type that cannot ride the shared byte buffer**, and
			// it is worth saying why rather than leaving it to look like an
			// inconsistency. Every other property is trivially copyable, so
			// a `descriptor.Get` into raw bytes is a copy into storage that
			// needed no construction. A `PropertyType::String` value owns an
			// allocation and its getter *assigns* - assigning into
			// uninitialised bytes is undefined behaviour, not a fast path.
			//
			// So this one gets a real object to be assigned into. The cost
			// is one `std::string` on the stack, on the path that already
			// scanned a class's property list.
			if (property.Type == PropertyType::String) {
				std::string text;
				if (!ReadInstanceProperty(store, instance, property, &text, sizeof(text), clientExecution)) {
					luaL_errorL(state, "could not read '%s'", field);
				}
				lua_pushlstring(state, text.data(), text.size());
				return 1;
			}

			// Sized from the descriptor rather than from a guess, so this
			// cannot be the place a size mismatch is introduced.
			// **Through the descriptor this function already found**, not
			// through its name. The by-name overload would call
			// `Classes::Describe` and scan the class's property list a
			// second time, for a descriptor that is in scope - which is
			// half the class-table traffic of a scripted frame.
			alignas(16) unsigned char bytes[WIDEST_PROPERTY] = {};
			if (property.Size > sizeof(bytes) ||
				!ReadInstanceProperty(store, instance, property, bytes, property.Size, clientExecution)) {
				luaL_errorL(state, "could not read '%s'", field);
			}

			if (!PushPropertyValue(state, property.Type, property.EnumName, bytes)) {
				luaL_errorL(state, "'%s' has no script representation", field);
			}
			return 1;
		}

		// Raises for what another shard owns, with its name.
		void RaiseForShardCopy(lua_State *state, const Store &store, Entity instance) {
			if (const std::string refusal = ShardCopyRefusal(store, instance); !refusal.empty())
				luaL_errorL(state, "%s", refusal.c_str());
		}

		// Writes the value at index three to a property `InstanceNewIndex`
		// has found on a live instance.
		void WriteInstancePropertyFrom(
			lua_State *state,
			Store &store,
			Entity instance,
			const PropertyDescriptor &property,
			bool clientExecution,
			const char *field
		) {
			if (!property.Writable) {
				luaL_errorL(state, "'%s' is read-only", field);
			}
			RequirePropertyAccess(state, property);

			// The write half of the same exception - see the getter above.
			// `luaL_checklstring` rather than `luaL_checkstring`, so an embedded
			// zero in a string a script built survives instead of truncating the
			// value at it.
			if (property.Type == PropertyType::String) {
				(void)ReplaceTraceback(state, 3);
				size_t length = 0;
				const char *text = luaL_checklstring(state, 3, &length);
				const std::string value(text, length);

				if (!WriteInstanceProperty(
						store, instance, property, &value, sizeof(value), clientExecution
					)) {
					RaiseForShardCopy(state, store, instance);
					luaL_errorL(state, "could not write '%s'", field);
				}
				return;
			}

			alignas(16) unsigned char bytes[WIDEST_PROPERTY] = {};
			if (property.Size > sizeof(bytes) ||
				!ReadPropertyValue(state, 3, property.Type, property.EnumName, bytes)) {
				luaL_errorL(state, "'%s' cannot take that value", field);
			}

			// A refusal is an error rather than a silent no-op. A replica
			// rejecting the write is the case that matters: a script author
			// cannot tell "rejected" from "applied and then overwritten by the
			// next delta" without being told.
			//
			// The write itself refuses what another shard owns, so only a refused
			// one pays for finding out why.
			if (!WriteInstanceProperty(store, instance, property, bytes, property.Size, clientExecution)) {
				RaiseForShardCopy(state, store, instance);
				if (store.AdoptOnly()) {
					luaL_errorL(
						state,
						"'%s' cannot be set here: this world is a replica, and the authority owns it. "
						"Test RunService:IsServer() first",
						field
					);
				}
				luaL_errorL(state, "could not set '%s'", field);
			}
		}

		int InstanceIndex(lua_State *state) {
			Store &store = InstanceStoreOf(state);
			const Entity held = CheckInstance(state, 1);
			const LuauContext::InstanceRoute *route = KeyRoute(state, store, held);
			if (route != nullptr && route->Kind == ROUTE_METHOD) {
				lua_getref(state, route->Method);
				return 1;
			}
			const HostRole role = ExecutionRole(state);
			const bool clientExecution = role.Client && !role.Server;
			const char *field = luaL_checkstring(state, 2);
			if (route != nullptr && InstanceForScriptRead(store, held, clientExecution) == held)
				return PushInstanceProperty(state, store, held, *route->Property, clientExecution, field);
			const std::string_view name(field);

			// **A destroyed instance has a nil parent for good**, which is how a
			// script that held on to one finds out. It keeps its name until its
			// removal is delivered, so a `ChildRemoved` handler can read the
			// child it was handed. See `DepartedInstances`.
			if (held == DATA_MODEL) {
				if (PushGameMember(state, name)) return 1;
			} else if (!store.Alive(held)) {
				if (name == "Parent") {
					lua_pushnil(state);
					return 1;
				}
				if (const DepartedInstance *departed = ContextOf(state).Departed.Find(held);
					departed != nullptr && name == "Name") {
					const std::string_view text = departed->Name.Text();
					lua_pushlstring(state, text.data(), text.size());
					return 1;
				}
			}

			const Entity instance = InstanceForScriptRead(store, held, clientExecution);

			// **Signals before the property lookup**, because none of them is a
			// property and never will be: they project onto no component, and
			// declaring one for scripts alone is the change `script/AGENTS.md`
			// says to refuse. `Changed` first as the one every script reaches for.
			if (name == "Changed") {
				PushSignal(state, SignalKind::Changed, instance);
				return 1;
			}
			if (name == "Event" && store.IsA(instance, ecs::Classes::Find(core::Name("BindableEvent")))) {
				PushSignal(state, SignalKind::BindableEvent, instance);
				return 1;
			}
			if (InvokeKindNamed(store, instance, name).has_value())
				luaL_errorL(state, "%s can only be assigned, not read", field);
			if (name == "OnServerEvent" && IsRemoteEvent(store, instance)) {
				PushSignal(state, SignalKind::RemoteEvent, instance);
				return 1;
			}
			if (name == "OnClientEvent" && IsRemoteEvent(store, instance)) {
				PushSignal(state, SignalKind::RemoteClientEvent, instance);
				return 1;
			}
			if (const std::optional<SignalKind> video = VideoSignalNamed(name);
				video.has_value() && store.Has<gui::VideoSource>(instance)) {
				PushSignal(state, *video, instance);
				return 1;
			}
			if (const std::optional<SignalKind> sound = SoundSignalNamed(name);
				sound.has_value() && store.Has<scene::Sound>(instance)) {
				PushSignal(state, *sound, instance);
				return 1;
			}
			if (const std::optional<SignalKind> socket = WebSocketSignalNamed(store, instance, name)) {
				PushSignal(state, *socket, instance);
				return 1;
			}
			if (const SignalMember *signal = FindSignal(name)) {
				PushSignal(state, signal->Kind, instance);
				return 1;
			}

			if (const PropertyDescriptor *property = ScriptableProperty(store, instance, field))
				return PushInstanceProperty(state, store, instance, *property, clientExecution, field);

			// A method next. One that belongs to another class gives way to a
			// host member of this one, such as `Plugin:Activate`.
			if (IsOtherClassMethod(store, instance, name) && PushHostMember(state, instance, name)) return 1;
			PushMethods(state);
			lua_getfield(state, -1, field);
			if (!lua_isnil(state, -1)) {
				lua_remove(state, -2);
				return 1;
			}
			lua_pop(state, 2);

			// `Source` is the program text, and PluginSecurity as in Roblox.
			// Before children, so a child called `Source` cannot shadow it.
			if (name == "Source" && IsSourceContainer(store, instance)) {
				if (!HasCapabilities(ContextOf(state).Access, ScriptCapabilities::PluginHost)) {
					luaL_errorL(state, "%s", SOURCE_NEEDS_PLUGIN);
				}
				std::string text;
				std::string error;
				if (!ReadScriptSourceText(store, instance, text, error))
					luaL_errorL(state, "%s", error.c_str());
				lua_pushlstring(state, text.data(), text.size());
				return 1;
			}

			// A member the host declared for this class, such as a plugin's
			// `CreateToolbar` or a button's `Click`. After the engine's own
			// members, so a host cannot shadow one, and before children.
			if (PushHostMember(state, instance, name)) {
				return 1;
			}

			// --- what only the Workspace answers ----------------------------
			//
			// **A second table rather than more entries in the shared one.**
			// `Raycast` is a query against a world and `CurrentCamera` is which
			// eye is live; offering either on a `Folder` would be offering an
			// answer that means nothing. They were on the world object before
			// this and they stay together now that the world object is gone -
			// what changed is which instance they hang off, not what they are.
			//
			// Checked after the shared methods and before a child by name, so
			// the precedence is the one two comments in this file already
			// argue for: a part called `CurrentCamera` must not shadow the
			// property.
			if (instance == WorkspaceEntity(state)) {
				if (name == "CurrentCamera") {
					PushCurrentCamera(state);
					return 1;
				}

				PushWorkspaceMethods(state);
				lua_getfield(state, -1, field);
				if (!lua_isnil(state, -1)) {
					lua_remove(state, -2);
					return 1;
				}
				lua_pop(state, 2);
			}

			// **And finally a child by name.** `workspace.Baseplate` is how a
			// Roblox script reaches one, and it is last rather than first
			// deliberately: a child named `Size` must not shadow the property,
			// or a scene could break every script that touched it by adding a
			// part with an unlucky name.
			const Entity child = FindInstanceChild(store, instance, name, false, clientExecution);
			if (child != ecs::NULL_ENTITY) {
				PushInstance(state, child);
				return 1;
			}

			if (held == DATA_MODEL) luaL_errorL(state, "game has no member '%s'", field);
			luaL_errorL(state, "'%s' is not a valid member of this instance", field);
		}

		int InstanceNewIndex(lua_State *state) {
			RequireWorldWritable(state, "property assignment");
			Store &store = InstanceStoreOf(state);
			const Entity instance = CheckInstance(state, 1);
			const LuauContext::InstanceRoute *route = KeyRoute(state, store, instance);
			const char *field = luaL_checkstring(state, 2);
			const HostRole role = ExecutionRole(state);
			const bool clientExecution = role.Client && !role.Server;
			if (route != nullptr && route->Kind == ROUTE_PROPERTY) {
				WriteInstancePropertyFrom(state, store, instance, *route->Property, clientExecution, field);
				return 0;
			}
			if (instance == DATA_MODEL) luaL_errorL(state, "game's '%s' cannot be assigned", field);

			// The other half of the Workspace's own members. Before the property
			// lookup rather than after it only because there is no property of
			// this name to find; the read path checks in the same order for the
			// same reason.
			if (std::string_view(field) == "CurrentCamera" && instance == WorkspaceEntity(state)) {
				SetCurrentCamera(state, 3);
				return 0;
			}

			if (std::string_view(field) == "Source" && IsSourceContainer(store, instance)) {
				if (!HasCapabilities(ContextOf(state).Access, ScriptCapabilities::PluginHost)) {
					luaL_errorL(state, "%s", SOURCE_NEEDS_PLUGIN);
				}
				size_t length = 0;
				const char *text = luaL_checklstring(state, 3, &length);
				std::string error;
				if (!WriteScriptSourceText(store, instance, std::string_view(text, length), error)) {
					luaL_errorL(state, "%s", error.c_str());
				}
				return 0;
			}

			// Nothing is left of a destroyed instance to change, so a late write
			// is dropped, as Roblox's reaches an object nobody can see. Putting
			// it back in the tree is the one request that has to be refused.
			if (!store.Alive(instance)) {
				if (std::string_view(field) != "Parent" || lua_isnil(state, 3)) return 0;
				luaL_errorL(state, "a destroyed instance cannot be given a Parent");
			}

			if (WriteInvokeCallback(state, instance, field, 3)) return 0;

			const PropertyDescriptor *property = ScriptableProperty(store, instance, field);
			if (property == nullptr && WriteHostMember(state, instance, field, 3)) {
				return 0;
			}
			if (property == nullptr) {
				luaL_errorL(state, "'%s' is not a valid member of this instance", field);
			}
			WriteInstancePropertyFrom(state, store, instance, *property, clientExecution, field);
			return 0;
		}

		// `part:Method(...)`. A method the route knows takes this call's frame
		// with no `__index` call before it; any other name is looked up as
		// `__index` would and called, which is what the VM did before the
		// metatable had a `__namecall`.
		int InstanceNamecall(lua_State *state) {
			int atom = -1;
			const char *name = lua_namecallatom(state, &atom);
			if (name == nullptr) luaL_errorL(state, "a method call needs a name");
			const Store &store = *ContextOf(state).World;
			const Entity held = CheckInstance(state, 1);
			if (atom >= 0 && held != DATA_MODEL && store.Alive(held)) {
				if (const LuauContext::InstanceRoute &route = RouteOf(state, store, held, atom);
					route.Kind == ROUTE_METHOD) {
					lua_getref(state, route.Method);
					return ContinueAsCFunction(state);
				}
			}
			lua_getfield(state, 1, name);
			if (lua_iscfunction(state, -1)) return ContinueAsCFunction(state);
			// A script function, such as a host's, or a callable value: called
			// from here, so it cannot yield.
			const int count = lua_gettop(state) - 1;
			lua_insert(state, 1);
			lua_call(state, count, LUA_MULTRET);
			return lua_gettop(state);
		}

		// The VM's entries for an instance field or method whose name has an
		// atom: the same handlers, reached without the generic metatable walk.
		// The frame's function is the profiled `__index` or `__newindex`.
		void InstanceDirectIndex(lua_State *state, void *, int, uint16_t *, int) {
			(void)InvokeProfiledBinding(state);
		}
		void InstanceDirectNewIndex(lua_State *state, void *, int, uint16_t *, int) {
			(void)InvokeProfiledBinding(state);
		}
		int InstanceDirectNamecall(lua_State *state, void *, int, uint16_t *, int) {
			return InstanceNamecall(state);
		}

		int InstanceToString(lua_State *state) {
			Store &store = InstanceStoreOf(state);
			const Entity instance = CheckInstance(state, 1);
			if (instance == DATA_MODEL) {
				lua_pushstring(state, DATA_MODEL_NAME);
				return 1;
			}
			core::Name name;
			if (store.Alive(instance)) {
				name = InstanceNameOf(store, instance);
			} else if (const DepartedInstance *departed = ContextOf(state).Departed.Find(instance)) {
				name = departed->Name;
			}
			// A metamethod has to answer with a string, so a name that is gone is
			// spelled as what happened to it.
			const std::string_view text = store.Alive(instance) || name.IsValid() ? name.Text() : "destroyed";
			lua_pushlstring(state, text.data(), text.size());
			return 1;
		}

		// Two handles onto one entity are one instance. Without this,
		// `part.Parent.Parent == workspace` would be false for an object a
		// script had never seen before, because each read mints a new userdata.
		int InstanceEqual(lua_State *state) {
			lua_pushboolean(state, CheckInstance(state, 1) == CheckInstance(state, 2));
			return 1;
		}

		int InstanceNew(lua_State *state) {
			RequireWorldWritable(state, "Instance.new");
			Store &store = InstanceStoreOf(state);
			const char *className = luaL_checkstring(state, 1);
			const Entity parent = lua_isnoneornil(state, 2) ? ecs::NULL_ENTITY : CheckInstance(state, 2);
			const HostRole role = ExecutionRole(state);
			const bool clientExecution = role.Client && !role.Server;
			const InstanceCreateResult created =
				CreateScriptInstance(store, className, parent, clientExecution);

			if (created.Failure == InstanceCreateFailure::UnknownClass) {
				luaL_errorL(state, "'%s' is not a registered class", className);
			}
			if (created.Failure == InstanceCreateFailure::NotCreatable) {
				luaL_errorL(state, "'%s' is not a creatable class", className);
			}
			if (created.Failure == InstanceCreateFailure::StoreRefused) {
				if (store.AdoptOnly()) {
					luaL_errorL(
						state,
						"cannot create a '%s' here: this world is a replica and may not mint entities",
						className
					);
				}
				luaL_errorL(state, "could not create a '%s'", className);
			}
			if (created.Failure == InstanceCreateFailure::ParentRefused) {
				RaiseForShardCopy(state, store, parent);
				luaL_errorL(state, "could not parent the new '%s'", className);
			}

			// **The second argument, which Roblox has and v0.5 did not.**
			// `Instance.new("Part", workspace)` is one call rather than two, and
			// the difference is not only brevity: a part created and parented in
			// one statement is never briefly an orphan, so nothing that walks
			// the tree can observe the half-built state.
			//
			// **Omitting it leaves the instance parented to nothing**, which is
			// Roblox's behaviour and now means what it says: the part exists, it
			// is fully formed, no draw list contains it and no walk of the tree
			// reaches it until somebody sets `.Parent`. That is what makes an
			// object usable as pure data - a template, a marker, a thing a
			// script holds and never shows.
			PushInstance(state, created.Instance);
			return 1;
		}
	}

	// --- attributes -----------------------------------------------------------
	//
	// **The four attribute methods are `ScriptMethods.cpp`'s now**, and the
	// marshalling that served them went with them: `LuauCall.cpp` reads a Luau
	// value into an `ecs::AttributeValue` and pushes one back, which is the same
	// conversion said in one language rather than the whole method. See
	// `ScriptCall.hpp` for why a method became data the way a property already
	// was.

	// --- marshalling, shared with the ECS surface ---------------------------
	//
	// **The type and the enum name, never a descriptor.** A property has one and
	// a component field does not, and both carry exactly the same values - so a
	// second switch for fields would be the duplicate `script/AGENTS.md` calls
	// the marshalling design's whole reason for existing.

	bool PushPropertyValue(lua_State *state, ecs::PropertyType type, core::Name enumName, const void *bytes) {
		using core::Name;
		using ecs::Entity;
		using ecs::PropertyType;

		switch (type) {
		case PropertyType::Bool:
			lua_pushboolean(state, *static_cast<const bool *>(bytes));
			return true;
		case PropertyType::Float:
			lua_pushnumber(state, *static_cast<const float *>(bytes));
			return true;
		case PropertyType::Double:
			lua_pushnumber(state, *static_cast<const double *>(bytes));
			return true;
		case PropertyType::Int32:
			lua_pushinteger(state, *static_cast<const int32_t *>(bytes));
			return true;
		case PropertyType::Int64:
			lua_pushnumber(state, static_cast<double>(*static_cast<const int64_t *>(bytes)));
			return true;
		case PropertyType::Name:
			// Text, never the interned id. A number that means a string in
			// one process and a different string in the next is the whole
			// hazard `core::Name` exists around.
			lua_pushstring(state, static_cast<const Name *>(bytes)->Text().data());
			return true;
		case PropertyType::String:
			// **Never reached, and refused rather than handled.** The caller
			// takes a `std::string` down its own path before it gets here,
			// because these `bytes` are uninitialised storage and a
			// `std::string` cannot be assigned into that. Returning false
			// makes a future caller that forgot the branch fail loudly
			// rather than corrupt a heap.
			return false;
		case PropertyType::Enum:
			// An `EnumItem`, not a string - that is the whole difference
			// this type buys. The value is an interned `Name` exactly as
			// `PropertyType::Name` is; what changes is that userland gets a
			// value it can compare against `Enum.AlphaMode.Transparency` and be
			// told when it is wrong.
			PushEnumItem(state, enumName, *static_cast<const Name *>(bytes));
			return true;
		case PropertyType::Vector3:
			PushVector3(state, *static_cast<const core::Vector3 *>(bytes));
			return true;
		case PropertyType::Color3:
			*PushColor3(state) = *static_cast<const core::Color3 *>(bytes);
			return true;
		case PropertyType::CFrame:
			*PushCFrame(state) = *static_cast<const core::CFrame *>(bytes);
			return true;
		case PropertyType::Vector2:
			*PushVector2(state) = *static_cast<const core::Vector2 *>(bytes);
			return true;
		case PropertyType::UDim:
			*PushUDim(state) = *static_cast<const core::UDim *>(bytes);
			return true;
		case PropertyType::UDim2:
			*PushUDim2(state) = *static_cast<const core::UDim2 *>(bytes);
			return true;
		case PropertyType::Rect:
			*PushRect(state) = *static_cast<const core::Rect *>(bytes);
			return true;
		case PropertyType::NumberRange:
			*PushNumberRange(state) = *static_cast<const core::NumberRange *>(bytes);
			return true;
		case PropertyType::NumberSequence:
			*PushNumberSequence(state) = *static_cast<const core::NumberSequence *>(bytes);
			return true;
		case PropertyType::ColorSequence:
			*PushColorSequence(state) = *static_cast<const core::ColorSequence *>(bytes);
			return true;
		case PropertyType::Ray:
			PushDataValue(state, *static_cast<const core::Ray *>(bytes));
			return true;
		case PropertyType::Reference: {
			// **Nil, and this is where "an orphan is not in the world"
			// begins.** This used to hand back `workspace` for a null
			// reference, because `workspace` *was* the world and a root
			// therefore belonged to it. Now `workspace` is an instance like
			// any other, `Workspace` is somewhere a thing can be parented,
			// and having no parent is an ordinary state a script can both
			// produce and read back - which is what makes
			// `Instance.new("Part")` an object nothing draws and nothing
			// lists until somebody says where it goes.
			const Entity referenced = *static_cast<const Entity *>(bytes);
			if (referenced == ecs::NULL_ENTITY) {
				lua_pushnil(state);
			} else {
				PushInstance(state, referenced);
			}
			return true;
		}
		case PropertyType::Opaque:
			break;
		}
		return false;
	}

	bool
	ReadPropertyValue(lua_State *state, int index, ecs::PropertyType type, core::Name enumName, void *out) {
		using core::Name;
		using ecs::Entity;
		using ecs::PropertyType;

		switch (type) {
		case PropertyType::Bool:
			*static_cast<bool *>(out) = lua_toboolean(state, index) != 0;
			return true;
		case PropertyType::Float:
			*static_cast<float *>(out) = static_cast<float>(luaL_checknumber(state, index));
			return true;
		case PropertyType::Double:
			*static_cast<double *>(out) = luaL_checknumber(state, index);
			return true;
		case PropertyType::Int32:
			*static_cast<int32_t *>(out) = luaL_checkinteger(state, index);
			return true;
		case PropertyType::Int64:
			*static_cast<int64_t *>(out) = static_cast<int64_t>(luaL_checknumber(state, index));
			return true;
		case PropertyType::Name:
			if (lua_isnil(state, index)) {
				*static_cast<Name *>(out) = Name{};
				return true;
			}
			*static_cast<Name *>(out) = Name(luaL_checkstring(state, index));
			return true;
		case PropertyType::String:
			// Refused here for `PushValue`'s reason, and the caller's own
			// branch is what actually serves this type.
			return false;
		case PropertyType::Enum:
			// **A string is accepted as well as an `EnumItem`**, because
			// `part.AlphaMode = "Transparency"` is what Roblox accepts and what a
			// migrating script already contains. What is refused is a
			// member of the *wrong* enum, which is the error a bare string
			// could never have caught.
			return ReadEnumValue(state, index, enumName, *static_cast<Name *>(out));
		case PropertyType::Vector3:
			*static_cast<core::Vector3 *>(out) = CheckVector3(state, index);
			return true;
		case PropertyType::Color3:
			*static_cast<core::Color3 *>(out) = CheckColor3(state, index);
			return true;
		case PropertyType::CFrame:
			*static_cast<core::CFrame *>(out) = CheckCFrame(state, index);
			return true;
		case PropertyType::Vector2:
			*static_cast<core::Vector2 *>(out) = CheckVector2Value(state, index);
			return true;
		case PropertyType::UDim:
			*static_cast<core::UDim *>(out) = CheckUDim(state, index);
			return true;
		case PropertyType::UDim2:
			*static_cast<core::UDim2 *>(out) = CheckUDim2(state, index);
			return true;
		case PropertyType::Rect:
			*static_cast<core::Rect *>(out) = CheckRect(state, index);
			return true;
		case PropertyType::NumberRange:
			*static_cast<core::NumberRange *>(out) = CheckNumberRange(state, index);
			return true;

		// **Placement-new, where every case above assigns.** `out` is
		// uninitialised stack bytes, and assigning a 328-byte value over it is
		// harmless only because these types are trivially copyable - which
		// they are, and which the caller's zeroed buffer already relies on.
		// Written as a plain assignment for the same reason as the rest: one
		// shape, so a future non-trivial member is caught by the compiler here
		// rather than by a corrupt gradient.
		case PropertyType::NumberSequence:
			*static_cast<core::NumberSequence *>(out) = CheckNumberSequence(state, index);
			return true;
		case PropertyType::ColorSequence:
			*static_cast<core::ColorSequence *>(out) = CheckColorSequence(state, index);
			return true;
		case PropertyType::Ray: {
			ScriptValue read;
			const core::Ray *ray = ReadDataValue(state, index, read) ? read.As<core::Ray>() : nullptr;
			if (ray == nullptr) luaL_typeerrorL(state, index, "Ray");
			const core::Ray held = *ray;
			read = {};
			*static_cast<core::Ray *>(out) = held;
			return true;
		}
		case PropertyType::Reference:
			// `part.Parent = nil` detaches. `part.Parent = workspace` is now
			// an ordinary instance reference and needs no case of its own -
			// which is the whole of what collapsing the two notions of "the
			// workspace" bought.
			if (lua_isnil(state, index)) {
				*static_cast<Entity *>(out) = ecs::NULL_ENTITY;
				return true;
			}
			*static_cast<Entity *>(out) = CheckInstance(state, index);
			return true;
		case PropertyType::Opaque:
			break;
		}
		return false;
	}

	void PushInstanceValue(lua_State *state, ecs::Entity instance) {
		PushInstance(state, instance);
	}

	std::vector<std::string_view> LuauInstanceSignalNames() {
		std::vector<std::string_view> names{"Changed"};
		names.reserve(std::size(SIGNAL_MEMBERS) + 1);
		for (const SignalMember &signal : SIGNAL_MEMBERS) {
			names.push_back(signal.Name);
		}
		return names;
	}

	void OpenInstances(lua_State *state) {
		LuauContext &context = ContextOf(state);

		// The per-VM identity cache `PushInstance` reads: entity id to userdata,
		// weak in its values so an instance no script holds can be collected.
		lua_newtable(state);
		lua_newtable(state);
		lua_pushstring(state, "v");
		lua_setfield(state, -2, "__mode");
		lua_setmetatable(state, -2);
		context.InstanceCacheRef = lua_ref(state, -1);
		lua_pop(state, 1);

		// The method table, in the registry so `__index` hands back one shared
		// closure per method rather than building one per access.
		//
		// **Empty when it is made, and that is the change v0.18 finished.** This
		// file used to build twenty `lua_CFunction`s into it and the neutral layer
		// appended to what was left; there is no Luau-only instance method any
		// more, so the table is created here and filled entirely by
		// `InstallLuauNeutralMethods` and by `LuauEcs`, which appends five of its
		// own.
		//
		// **The editor reads this same table back**, rather than a list of method
		// names kept beside it: `LuauRuntime::Vocabulary` walks this registry
		// entry, so a method added to `ScriptMethods.cpp` is offered in the script
		// editor with nothing else changing.
		lua_newtable(state);
		lua_pushvalue(state, -1);
		ContextOf(state).InstanceMethodsRef = lua_ref(state, -1);
		lua_pop(state, 1);
		lua_setfield(state, LUA_REGISTRYINDEX, "engine.instance.methods");

		// One trampoline per row - see `ScriptCall.hpp`.
		InstallLuauNeutralMethods(state);

		luaL_newmetatable(state, "Instance");

		lua_pushlightuserdata(state, &context);
		lua_pushcclosure(state, InstanceIndex, "__index", 1);
		lua_setfield(state, -2, "__index");

		lua_pushlightuserdata(state, &context);
		lua_pushcclosure(state, InstanceNewIndex, "__newindex", 1);
		lua_setfield(state, -2, "__newindex");

		lua_pushlightuserdata(state, &context);
		lua_pushcclosure(state, InstanceToString, "__tostring", 1);
		lua_setfield(state, -2, "__tostring");

		lua_pushcfunction(state, InstanceEqual, "__eq");
		lua_setfield(state, -2, "__eq");

		// Unprofiled: the method it hands the frame to keeps its own span.
		lua_pushcclosurek(state, InstanceNamecall, "__namecall", 0, nullptr);
		lua_setfield(state, -2, "__namecall");

		// Hidden, for the reason the value types hide theirs: a metatable a
		// script can reach is one it can rewrite, and then every instance in
		// the world changes behaviour underneath everything holding one.
		lua_pushstring(state, "Instance");
		lua_setfield(state, -2, "__metatable");

		// What `typeof` reads - see `LuauValues.cpp`'s `Install`.
		lua_pushstring(state, "Instance");
		lua_setfield(state, -2, "__type");

		lua_getuserdatametatable(state, TAG_INSTANCE);
		const bool tagged = lua_istable(state, -1);
		lua_pop(state, 1);
		if (tagged) {
			lua_pop(state, 1);
		} else {
			lua_setuserdatametatable(state, TAG_INSTANCE);
		}
		lua_registeruserdatadirectaccess(
			state, TAG_INSTANCE, InstanceDirectIndex, InstanceDirectNewIndex, InstanceDirectNamecall
		);

		lua_newtable(state);
		lua_pushlightuserdata(state, &context);
		lua_pushcclosure(state, InstanceNew, "new", 1);
		lua_setfield(state, -2, "new");
		lua_setglobal(state, "Instance");
	}

	std::string PumpChanges(lua_State *state) {
		LuauContext &context = ContextOf(state);
		context.Changes.Poll(*context.World);
		if (context.Changes.Empty()) {
			return {};
		}

		std::string firstError;
		context.Changes.Drain([&](ecs::Entity instance, core::Name property) {
			// **Both signals, from one queue entry.** `.Changed` takes the
			// property's name and `GetPropertyChangedSignal` takes nothing,
			// which is Roblox's split and the reason the second exists at all -
			// a handler that only cares about one property should not be called
			// for every other one and made to filter.
			//
			// A signal with no connection is skipped before its argument is built:
			// most queued changes have no listener of either kind.
			if (ContextOf(state).Signals.Connected(SignalKind::Changed, instance)) {
				lua_pushstring(state, property.Text().data());
				const std::string changed = FireSignal(state, SignalKind::Changed, instance, 1);
				if (firstError.empty()) {
					firstError = changed;
				}
			}

			LuauContext &live = ContextOf(state);
			if (!live.Signals.Connected(SignalKind::PropertyChanged, instance)) return;
			live.Signals.Fire(SignalKind::PropertyChanged, instance, [&](const Connection &connection) {
				if (connection.Property != property) {
					return;
				}

				PushLuauValue(state, connection.Callback);
				std::string failure = ResumeLuauValue(state, 0, 0, "a property listener failed");
				if (firstError.empty()) firstError = std::move(failure);
			});
		});
		return firstError;
	}

	std::string PumpTree(lua_State *state) {
		LuauContext &context = ContextOf(state);
		if (!context.World->TreeObserved()) {
			return {};
		}

		// **Taken, not read.** A handler may reparent something, and a swap
		// leaves the store's list empty before the first one runs - so the move
		// it makes belongs to the next delivery instead of being appended to
		// the list being walked.
		std::vector<ecs::TreeChange> changes;
		context.World->TakeTreeChanges(changes, &context);

		// The names recorded so far stay readable until this delivery ends.
		context.Departed.Begin();
		struct FinishDeparted {
			DepartedInstances &Departed;
			~FinishDeparted() {
				Departed.Finish();
			}
		} finish{context.Departed};

		if (changes.empty()) {
			return {};
		}

		std::string firstError;
		const auto note = [&](std::string message) {
			if (firstError.empty() && !message.empty()) {
				firstError = std::move(message);
			}
		};

		// A signal nobody connected to fires nothing, so its arguments are
		// never pushed. Churn reparents thousands of instances a second that no
		// script listens to, and each push is a cache lookup or a new userdata.
		// Read per signal rather than once per delivery: a handler may connect
		// to a later one.
		const auto listened = [&context](SignalKind kind, Entity subject) {
			return context.Signals.Count(kind, subject) != 0;
		};

		for (const ecs::TreeChange &change : changes) {
			// **The parent's signals first, then the subtree's.** Roblox orders
			// them the same way, and a handler that reads `Parent` from an
			// `AncestryChanged` should see the move already finished - which it
			// does here whatever the order, because the delivery is a whole
			// tick after the write.
			if (change.From != ecs::NULL_ENTITY && listened(SignalKind::ChildRemoved, change.From)) {
				PushInstance(state, change.Instance);
				note(FireSignal(state, SignalKind::ChildRemoved, change.From, 1));
			}

			if (change.To != ecs::NULL_ENTITY && ArrivalReachesScripts(*context.World, change.Instance)) {
				if (listened(SignalKind::ChildAdded, change.To)) {
					PushInstance(state, change.Instance);
					note(FireSignal(state, SignalKind::ChildAdded, change.To, 1, {}, change.Instance));
				}

				// **`PlayerAdded` is that same arrival, filtered.** Fired here
				// rather than anywhere else because a player joining *is* a
				// reparent - `scene::AddPlayer` puts the instance under the
				// service - so a separate recording would be a second place the
				// same fact lived, and the two would come apart the first time
				// something parented a player by hand.
				if (listened(SignalKind::PlayerAdded, change.To) &&
					HasPlayerJoined(*context.World, change.To, change.Instance)) {
					PushInstance(state, change.Instance);
					note(FireSignal(state, SignalKind::PlayerAdded, change.To, 1, {}, change.Instance));
				}

				// `DescendantAdded` is every ancestor's, not just the new
				// parent's - that is the whole difference between it and
				// `ChildAdded`. Walked upwards from the parent, which is a
				// handful of steps rather than a search. It stops at the first
				// ancestor the old parent shares, which already had it.
				for (Entity above = change.To; above != ecs::NULL_ENTITY;
					 above = InstanceParentOf(*context.World, above)) {
					if (change.From != ecs::NULL_ENTITY &&
						context.World->IsDescendantOf(change.From, above)) {
						break;
					}
					if (!listened(SignalKind::DescendantAdded, above)) continue;
					PushInstance(state, change.Instance);
					note(FireSignal(state, SignalKind::DescendantAdded, above, 1, {}, change.Instance));
				}

				// `game` is above every root, and hears what enters the tree.
				if (listened(SignalKind::DescendantAdded, DATA_MODEL) &&
					!UnderDataModel(*context.World, change.From) &&
					UnderDataModel(*context.World, change.Instance)) {
					PushInstance(state, change.Instance);
					note(FireSignal(state, SignalKind::DescendantAdded, DATA_MODEL, 1, {}, change.Instance));
				}
			}

			// **The instance and everything under it**, because an ancestry
			// change is inherited: moving a model changes the ancestry of every
			// part in it, and a script watching a part has no way to know its
			// model moved otherwise.
			const auto ancestry = [&](Entity subject) {
				if (!listened(SignalKind::AncestryChanged, subject)) return;
				PushInstance(state, subject);
				PushInstance(state, InstanceParentOf(*context.World, subject));
				note(FireSignal(state, SignalKind::AncestryChanged, subject, 2));
			};

			ancestry(change.Instance);
			EachDescendant(*context.World, change.Instance, ancestry);
		}

		return firstError;
	}

	std::string PumpChildWaiters(lua_State *state) {
		LuauContext &context = ContextOf(state);
		if (context.Waiters.Empty()) {
			return {};
		}

		std::vector<ChildWaiters::Resumption> ready;
		context.Waiters.Advance(*context.World, context.Clock.Now(*context.World), ready);

		std::string firstError;
		for (const ChildWaiters::Resumption &resumption : ready) {
			const auto waiting = context.AwaitedChildren.find(resumption.Waiter);
			if (waiting == context.AwaitedChildren.end()) {
				continue;
			}

			lua_State *thread = waiting->second;
			context.AwaitedChildren.erase(waiting);

			const auto held = context.Threads.find(thread);
			if (held == context.Threads.end()) {
				continue;
			}
			const CallbackRef reference = held->second;
			context.Threads.erase(held);

			// One value, and nil for a wait that ran out - which is what Roblox's
			// timeout form answers and what `if child then` reads.
			if (resumption.Met) {
				lua_pushboolean(thread, *resumption.Met ? 1 : 0);
			} else if (resumption.Child == ecs::NULL_ENTITY) {
				lua_pushnil(thread);
			} else {
				PushInstanceValue(thread, resumption.Child);
			}

			// **A yield here is success rather than failure**, for the reason
			// `PumpDeliveries` gives: a resumed script may wait again - on
			// another child, on a bus reply, on `task.wait` - and reading an
			// error message off a thread that merely suspended is reading
			// whatever the yield left on its stack. The old reference goes either
			// way, because whatever it suspended on has registered a fresh one.
			const int status = lua_resume(thread, nullptr, 1);
			if (status != LUA_OK && status != LUA_YIELD) {
				std::string failure = ReportFailedThread(thread, "a resumed WaitForChild failed");
				if (firstError.empty()) firstError = std::move(failure);
			}

			ReleaseLuauValue(state, reference);
		}

		return firstError;
	}

	std::string PumpCharacters(lua_State *state, uint64_t &cursor) {
		LuauContext &context = ContextOf(state);

		std::vector<scene::CharacterChange> changes;
		scene::TakeCharacterChanges(*context.World, cursor, changes);
		if (changes.empty()) {
			return {};
		}

		std::string firstError;
		for (const scene::CharacterChange &change : changes) {
			// **A model that has gone is not reported here**, and the two halves
			// are disjoint rather than one covering for the other: a body
			// destroyed already fired `CharacterRemoving` synchronously from
			// `OnDescendantRemoving` with the instance still readable, and a body
			// that arrived and went inside one tick is one no handler could act
			// on. What is left is the release that did not destroy -
			// `player.Character = nil` - which the hook cannot see. A roster
			// change carries no model to its handler and fires either way.
			const bool roster = change.Kind == scene::CharacterChangeKind::Roster;
			if (!roster && !InstanceAlive(*context.World, change.Character)) {
				continue;
			}

			std::string failed;
			if (change.Kind == scene::CharacterChangeKind::Roster) {
				failed = FireSignal(state, SignalKind::CharacterRosterChanged, change.Player, 0);
			} else {
				PushInstance(state, change.Character);
				failed = FireSignal(
					state,
					change.Kind == scene::CharacterChangeKind::Added ? SignalKind::CharacterAdded
																	 : SignalKind::CharacterRemoving,
					change.Player,
					1
				);
			}
			if (firstError.empty() && !failed.empty()) {
				firstError = failed;
			}
		}
		return firstError;
	}

	std::string PumpAnimationEvents(lua_State *state, uint64_t &cursor) {
		LuauContext &context = ContextOf(state);
		const std::vector<scene::AnimationEvent> events = scene::TakeAnimationEvents(*context.World, cursor);

		std::string firstError;
		for (const scene::AnimationEvent &event : events) {
			// A handler earlier in this loop may have destroyed the track.
			if (!InstanceAlive(*context.World, event.Track)) {
				continue;
			}
			std::string failed;
			switch (event.Kind) {
			case scene::AnimationEventKind::MarkerReached: {
				const std::string_view name = event.Marker.Text();
				lua_pushlstring(state, name.data(), name.size());
				failed = FireSignal(state, SignalKind::AnimationMarkerReached, event.Track, 1, event.Marker);
				break;
			}
			case scene::AnimationEventKind::DidLoop:
				failed = FireSignal(state, SignalKind::AnimationDidLoop, event.Track, 0);
				break;
			case scene::AnimationEventKind::Stopped:
				failed = FireSignal(state, SignalKind::AnimationStopped, event.Track, 0);
				break;
			}
			if (firstError.empty() && !failed.empty()) {
				firstError = std::move(failed);
			}
		}
		return firstError;
	}

	std::string PumpVideoEvents(lua_State *state, uint64_t &cursor) {
		LuauContext &context = ContextOf(state);
		std::string firstError;
		for (const gui::VideoEvent &event : gui::TakeVideoEvents(*context.World, cursor)) {
			// A handler earlier in this loop may have destroyed the element.
			if (!InstanceAlive(*context.World, event.Instance)) {
				continue;
			}
			const std::string_view video = event.Video.Text();
			lua_pushlstring(state, video.data(), video.size());
			std::string failed = FireSignal(state, VideoSignalOf(event.Kind), event.Instance, 1);
			if (firstError.empty() && !failed.empty()) {
				firstError = std::move(failed);
			}
		}
		return firstError;
	}

	std::string PumpSoundEvents(lua_State *state, uint64_t &cursor) {
		LuauContext &context = ContextOf(state);
		std::string firstError;
		for (const scene::SoundEvent &event : scene::TakeSoundEvents(*context.World, cursor)) {
			if (!InstanceAlive(*context.World, event.Instance)) continue;
			const std::string_view clip =
				event.SoundId.IsValid() ? event.SoundId.Text() : std::string_view("");
			lua_pushlstring(state, clip.data(), clip.size());
			const bool looped = event.Kind == scene::SoundEventKind::DidLoop;
			if (looped) lua_pushnumber(state, static_cast<double>(event.Loops));
			std::string failed = FireSignal(state, SoundSignalOf(event.Kind), event.Instance, looped ? 2 : 1);
			if (firstError.empty() && !failed.empty()) firstError = std::move(failed);
		}
		return firstError;
	}

	std::string PumpCharacterStates(lua_State *state, scene::CharacterStateCursor &cursor) {
		LuauContext &context = ContextOf(state);
		const std::vector<scene::CharacterStateEvent> events =
			scene::TakeCharacterStateEvents(*context.World, cursor);

		std::string firstError;
		const auto note = [&](std::string failed) {
			if (firstError.empty() && !failed.empty()) firstError = std::move(failed);
		};
		const auto pushName = [&](core::Name name) {
			const std::string_view text = name.IsValid() ? name.Text() : std::string_view("");
			lua_pushlstring(state, text.data(), text.size());
		};
		const auto toggle = [&](SignalKind kind, ecs::Entity subject, bool active) {
			lua_pushboolean(state, active);
			note(FireSignal(state, kind, subject, 1));
		};
		for (const scene::CharacterStateEvent &event : events) {
			// A handler earlier in this loop may have destroyed the humanoid.
			if (!InstanceAlive(*context.World, event.Humanoid)) continue;
			const CharacterStateSignals signals = CharacterStateSignalsOf(event);
			pushName(event.From);
			pushName(event.To);
			note(FireSignal(state, SignalKind::HumanoidStateChanged, event.Humanoid, 2));
			if (signals.LeftJumping) toggle(SignalKind::HumanoidJumping, event.Humanoid, false);
			if (signals.LeftFreefall) toggle(SignalKind::HumanoidFreeFalling, event.Humanoid, false);
			if (signals.LeftPlatformStand)
				toggle(SignalKind::HumanoidPlatformStanding, event.Humanoid, false);
			if (signals.Died) note(FireSignal(state, SignalKind::HumanoidDied, event.Humanoid, 0));
			if (signals.EnteredJumping) toggle(SignalKind::HumanoidJumping, event.Humanoid, true);
			if (signals.EnteredFreefall) toggle(SignalKind::HumanoidFreeFalling, event.Humanoid, true);
			if (signals.EnteredPlatformStand)
				toggle(SignalKind::HumanoidPlatformStanding, event.Humanoid, true);
			if (signals.Running) {
				lua_pushnumber(state, signals.RunningSpeed);
				note(FireSignal(state, SignalKind::HumanoidRunning, event.Humanoid, 1));
			}
		}
		return firstError;
	}

	std::string PumpStreamingEvents(lua_State *state, scene::StreamingEventCursor &cursor) {
		LuauContext &context = ContextOf(state);
		const scene::StreamingNews news = scene::TakeStreamingNews(*context.World, cursor);
		const std::string place(scene::StreamedPlaceOf(*context.World));
		std::string firstError;
		const auto fire = [&](SignalKind kind, int arguments) {
			const ecs::Entity service = scene::WorldStreamingServiceOf(*context.World);
			std::string failed = FireSignal(state, kind, service, arguments);
			if (firstError.empty() && !failed.empty()) firstError = std::move(failed);
		};
		for (const scene::StreamingEvent &event : news.Events) {
			if (const auto kind = RegionSignalOf(event.Kind)) {
				const bool aboutPlayer = event.Player != ecs::NULL_ENTITY;
				const auto push = [&](Entity about) {
					if (InstanceAlive(*context.World, about))
						PushInstance(state, about);
					else
						lua_pushnil(state);
				};
				if (aboutPlayer) push(event.Player);
				push(event.Region);
				fire(*kind, aboutPlayer ? 2 : 1);
				continue;
			}
			const std::string cell = world::CellNameOf(place, event.Coordinate);
			lua_pushlstring(state, cell.data(), cell.size());
			if (event.Kind == scene::StreamingEventKind::Failed) {
				lua_pushstring(state, world::Describe(event.Failure));
				fire(SignalKind::CellFailed, 2);
				continue;
			}
			if (event.Kind == scene::StreamingEventKind::Suspended) {
				fire(SignalKind::CellSuspended, 1);
				continue;
			}
			if (event.Kind == scene::StreamingEventKind::Resumed) {
				lua_pushnumber(state, scene::SecondsAway(*context.World, event));
				fire(SignalKind::CellResumed, 2);
				continue;
			}
			lua_pushnumber(state, static_cast<double>(event.Revision));
			fire(
				event.Kind == scene::StreamingEventKind::Activated ? SignalKind::CellActivated
																   : SignalKind::CellDeactivated,
				2
			);
		}
		if (news.UnderPressure) {
			lua_pushboolean(state, *news.UnderPressure);
			fire(SignalKind::BudgetPressureChanged, 1);
		}
		return firstError;
	}

	std::string PumpTerrainRegions(lua_State *state, uint64_t &cursor) {
		const ecs::Store &store = *ContextOf(state).World;
		std::string firstError;
		std::vector<scene::TerrainRegionKey> changed;
		scene::TakeTerrainRegionChanges(store, cursor, changed);
		const ecs::Entity terrain = scene::TerrainInstanceOf(store);
		if (!ContextOf(state).Signals.Connected(SignalKind::TerrainRegionChanged, terrain)) return firstError;
		for (const scene::TerrainRegionKey &key : changed) {
			const std::string name = scene::TerrainRegionName(key);
			lua_pushlstring(state, name.data(), name.size());
			std::string failed = FireSignal(state, SignalKind::TerrainRegionChanged, terrain, 1);
			if (firstError.empty()) firstError = std::move(failed);
		}
		return firstError;
	}

	std::string PumpGuiEvents(lua_State *state, std::span<const gui::GuiEvent> events) {
		if (events.empty()) {
			return {};
		}

		LuauContext &context = ContextOf(state);

		std::string firstError;
		const auto note = [&](std::string message) {
			if (firstError.empty()) {
				firstError = std::move(message);
			}
		};
		const auto fireInput = [&](SignalKind kind, const gui::GuiEvent &event) {
			PushInputObject(state, GuiReport(event, context.World->Resource<scene::InputState>()));
			note(FireSignal(state, kind, event.Instance, 1));
		};

		for (const gui::GuiEvent &event : events) {
			// **An element may have been destroyed since the router named it.**
			// The events were produced from the previous frame's compiled list
			// and a handler earlier in *this* loop may have deleted what a later
			// one is about - which is the ordinary case for a close button, not
			// an edge one. Firing at a dead entity would push a userdata for a
			// row that is gone.
			if (!InstanceAlive(*context.World, event.Instance)) {
				continue;
			}

			switch (event.Kind) {
			case gui::EventKind::MouseEnter:
			case gui::EventKind::MouseLeave:
			case gui::EventKind::MouseMoved: {
				// `(x, y)` in canvas pixels, which is Roblox's signature.
				const SignalKind kind = event.Kind == gui::EventKind::MouseEnter ? SignalKind::GuiMouseEnter
										: event.Kind == gui::EventKind::MouseLeave
											? SignalKind::GuiMouseLeave
											: SignalKind::GuiMouseMoved;
				lua_pushnumber(state, event.Position.X);
				lua_pushnumber(state, event.Position.Y);
				note(FireSignal(state, kind, event.Instance, 2));
				if (event.Kind == gui::EventKind::MouseMoved) {
					fireInput(SignalKind::GuiInputChanged, event);
				}
				break;
			}

			case gui::EventKind::Scrolled:
				fireInput(SignalKind::GuiInputChanged, event);
				break;

			case gui::EventKind::InputBegan:
				fireInput(SignalKind::GuiInputBegan, event);
				note(FireSignal(state, SignalKind::GuiMouseButton1Down, event.Instance, 0));
				break;

			case gui::EventKind::InputEnded:
				fireInput(SignalKind::GuiInputEnded, event);
				note(FireSignal(state, SignalKind::GuiMouseButton1Up, event.Instance, 0));
				break;

			case gui::EventKind::MouseButton2Began:
				fireInput(SignalKind::GuiInputBegan, event);
				note(FireSignal(state, SignalKind::GuiMouseButton2Down, event.Instance, 0));
				break;

			case gui::EventKind::MouseButton2Ended:
				fireInput(SignalKind::GuiInputEnded, event);
				note(FireSignal(state, SignalKind::GuiMouseButton2Up, event.Instance, 0));
				break;

			case gui::EventKind::MouseButton2Activated:
				note(FireSignal(state, SignalKind::GuiMouseButton2Click, event.Instance, 0));
				break;

			case gui::EventKind::MouseButton1Changed:
			case gui::EventKind::MouseButton2Changed: {
				const SignalKind kind = event.Kind == gui::EventKind::MouseButton1Changed
											? SignalKind::GuiMouseButton1Changed
											: SignalKind::GuiMouseButton2Changed;
				lua_pushnumber(state, event.Position.X);
				lua_pushnumber(state, event.Position.Y);
				note(FireSignal(state, kind, event.Instance, 2));
				break;
			}

			case gui::EventKind::Activated:
				note(FireSignal(state, SignalKind::GuiActivated, event.Instance, 0));
				break;

			case gui::EventKind::Focused:
				note(FireSignal(state, SignalKind::GuiFocused, event.Instance, 0));
				break;

			case gui::EventKind::DragBegan:
			case gui::EventKind::DragContinue:
			case gui::EventKind::DragEnded: {
				// **`(x, y)` of the pointer, then how far it has come.** Roblox
				// hands a drag handler an input object; this engine has no such
				// type, and four numbers is what a handler actually reads off
				// one - where the pointer is and what the gesture has amounted
				// to. `gui::EventKind::DragBegan` says the same at the source.
				const SignalKind kind = event.Kind == gui::EventKind::DragBegan ? SignalKind::GuiDragBegan
										: event.Kind == gui::EventKind::DragContinue
											? SignalKind::GuiDragContinue
											: SignalKind::GuiDragEnded;
				lua_pushnumber(state, event.Position.X);
				lua_pushnumber(state, event.Position.Y);
				lua_pushnumber(state, event.Local.X);
				lua_pushnumber(state, event.Local.Y);
				note(FireSignal(state, kind, event.Instance, 4));
				break;
			}

			case gui::EventKind::NodeInsertRequested: {
				// Where the node goes in the canvas's node coordinates, the
				// pointer, the port a dropped wire came from or nil, then the
				// wire whose `+` was pressed or nil.
				lua_pushnumber(state, event.Local.X);
				lua_pushnumber(state, event.Local.Y);
				lua_pushnumber(state, event.Position.X);
				lua_pushnumber(state, event.Position.Y);
				if (event.Port != ecs::NULL_ENTITY && InstanceAlive(*context.World, event.Port)) {
					PushInstance(state, event.Port);
				} else {
					lua_pushnil(state);
				}
				if (event.Link != ecs::NULL_ENTITY && InstanceAlive(*context.World, event.Link)) {
					PushInstance(state, event.Link);
				} else {
					lua_pushnil(state);
				}
				note(FireSignal(state, SignalKind::GuiNodeInsertRequested, event.Instance, 6));
				break;
			}

			case gui::EventKind::FocusReleased:
				// **`enterPressed`, read off the event rather than assumed.**
				// Roblox's first argument, which a handler written
				// `function(enterPressed)` reads - see `SignalKind::GuiFocusLost`
				// for why the second argument it also declares is not here. True
				// when Return released the box and false when a press elsewhere
				// did, which is the difference `GuiEvent::Entered` carries.
				lua_pushboolean(state, event.Entered ? 1 : 0);
				note(FireSignal(state, SignalKind::GuiFocusLost, event.Instance, 1));
				break;
			}
		}

		return firstError;
	}

	void OpenWorkspace(lua_State *state, ecs::Store &store) {
		// **Idempotent, and called here so that a world always has one.** A
		// world read out of a game file brings its own services; a world built
		// by hand or by a test has none, and a `workspace` global that resolved
		// to nothing would make every script in the engine fail at its first
		// `.Parent`. `InstallServices` finds before it creates, so this is a
		// lookup on the common path.
		//
		// It hands back the `Workspace` because that is what callers want next,
		// which is exactly this call site.
		// **A replica is not asked, because asking is what logs.** Its fixtures
		// arrive from the authority, and `Store::MayMintAuthoritative` reports a
		// refused mint at error level once per store - so a client that opened a
		// VM over its replica said "refusing CreateInstance" on every join, which
		// reads as a fault and is the ordinary state of a world that owns
		// nothing. Whatever the authority has already sent is what this resolves
		// to, and a null one is a world whose first snapshot has not landed:
		// `workspace` then finds no children rather than crashing.
		Entity workspace = store.AdoptOnly() ? scene::WorkspaceOf(store) : scene::InstallServices(store);
		if (workspace == ecs::NULL_ENTITY) {
			workspace = scene::WorkspaceOf(store);
		}

		PushInstance(state, workspace);

		// Kept in the registry as well as in a global, so `game.Workspace`,
		// the `Parent` getter and the member lookup all hand back *the same*
		// instance rather than three userdata that merely compare equal.
		ContextOf(state).WorkspaceHandle = lua_touserdatatagged(state, -1, TAG_INSTANCE);
		lua_pushvalue(state, -1);
		lua_setfield(state, LUA_REGISTRYINDEX, "engine.workspace");
		lua_setglobal(state, "workspace");

		// The table `InstanceIndex` consults for the two members only the
		// Workspace has. Created empty here and filled by `OpenQueries`, which
		// runs after this - `LuauBindings.hpp` states that ordering, and it is why
		// the table has to exist by the time this returns.
		lua_newtable(state);
		lua_setfield(state, LUA_REGISTRYINDEX, "engine.workspace.methods");
	}

	void OpenSoundService(lua_State *state) {
		// Minted here rather than through `PushInstance`, which would hand back
		// one shared null handle in a replica that has no services yet.
		void *memory = NewTypedUserdata(state, sizeof(Entity), TAG_INSTANCE, "Instance");
		*static_cast<Entity *>(memory) = ecs::NULL_ENTITY;
		ContextOf(state).SoundServiceHandle = memory;
		(void)CheckInstance(state, -1);
		lua_pushvalue(state, -1);
		lua_setfield(state, LUA_REGISTRYINDEX, "engine.soundservice");
		lua_setglobal(state, "SoundService");
	}

	ecs::Entity CheckInstanceArgument(lua_State *state, int index) {
		return CheckInstance(state, index);
	}

	void ReadInstanceArrayArgument(lua_State *state, int index, std::vector<ecs::Entity> &out) {
		luaL_checktype(state, index, LUA_TTABLE);
		index = lua_absindex(state, index);
		const int count = lua_objlen(state, index);
		out.clear();
		out.reserve(static_cast<size_t>(count));
		if (count == 0) return;

		lua_getfield(state, LUA_REGISTRYINDEX, "engine.workspace");
		const void *builtin = lua_touserdatatagged(state, -1, TAG_INSTANCE);
		lua_pop(state, 1);
		ecs::Entity workspace = ecs::NULL_ENTITY;
		bool resolvedWorkspace = false;

		// Raw reads and tag checks cannot invoke scripts, so this proof ends with the array.
		for (int at = 1; at <= count; at++) {
			lua_rawgeti(state, index, at);
			ecs::Entity &stored = CheckedInstanceStorage(state, -1);
			if (&stored == builtin) {
				if (!resolvedWorkspace) {
					workspace = scene::WorkspaceOf(*ContextOf(state).World);
					resolvedWorkspace = true;
				}
				stored = workspace;
			} else if (&stored == ContextOf(state).SoundServiceHandle) {
				stored = scene::SoundServiceOf(*ContextOf(state).World);
			}
			const ecs::Entity instance = stored;
			lua_pop(state, 1);
			out.push_back(instance);
		}
	}

}
