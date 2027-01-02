#include "PropertyTags.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/scene/Chat.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/CharacterOutfits.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/scene/environment/FallHeight.hpp>
#include <engine/scene/environment/GlobalWind.hpp>
#include <engine/scene/environment/GpuBodyField.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/environment/TimeVolume.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/scene/environment/RenderingFallback.hpp>
#include <engine/scene/environment/SunShadows.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		using ecs::Classes;
		using ecs::ClassId;
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using ecs::PropertyDescriptor;
		using ecs::PropertyKind;
		using ecs::PropertyType;
		using ecs::Store;

		// The names `ServiceScope` reads and writes as.
		//
		// Ordered to match the enum, because the conversion below is an index
		// either way and a table that drifted from the enum would rename a
		// service's audience silently.
		constexpr std::array<std::string_view, 3> SCOPES{"Shared", "Server", "Client"};
		constexpr std::array<std::string_view, 3> FINISH_OPERATIONS{"Commit", "Cancel", "Append"};

		core::Name ScopeName(ServiceScope scope) {
			const auto index = static_cast<size_t>(scope);
			return core::Name(SCOPES[index < SCOPES.size() ? index : 0]);
		}

		ServiceScope ScopeOf(core::Name name) {
			for (size_t index = 0; index < SCOPES.size(); index++) {
				if (name == core::Name(SCOPES[index])) {
					return static_cast<ServiceScope>(index);
				}
			}
			return ServiceScope::Shared;
		}

		template <auto Mask> PropertyDescriptor LightingRenderFeatureMaskProperty(const char *name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Int32;
			property.Size = sizeof(uint32_t);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<LightingServiceComponent>()});
			property.Writes = property.Reads;
			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const LightingServiceComponent *lighting = store.Get<LightingServiceComponent>(instance);
				if (lighting == nullptr) {
					return false;
				}
				*static_cast<uint32_t *>(out) = (lighting->RenderFeatures.*Mask) & ALL_RENDER_FEATURES;
				return true;
			};
			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				return ecs::EditComponent<LightingServiceComponent>(
					store, instance, [&](LightingServiceComponent &lighting) {
						lighting.RenderFeatures.*Mask =
							*static_cast<const uint32_t *>(value) & ALL_RENDER_FEATURES;
						return true;
					}
				);
			};
			return property;
		}

		// Scope, as a name rather than as a byte.
		//
		// Computed rather than a plain field, because the stored form is a
		// `uint8_t` and what a script, a properties panel and a save file all
		// want is the word. The same trade `Material` makes one file over: the
		// component holds what is cheap to iterate and the property holds what
		// is legible.
		// `Players.LocalPlayer`.
		//
		// **A property, so no binding ever learns the name.** `LuauInstances.cpp`
		// switches on `PropertyType` and nothing else - that is what makes a
		// property declared here readable from Luau, from JavaScript and in the
		// properties panel with none of them changing. A `if (name ==
		// "LocalPlayer")` in the script layer would be the second source of
		// truth the whole conversion design exists to prevent.
		//
		// **Read-only, because who you are is not yours to assign.** A script
		// setting `LocalPlayer` would be a client claiming to be somebody else,
		// which is the one thing a client must not be able to say.
		PropertyDescriptor LocalPlayerProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("LocalPlayer");
			property.Type = PropertyType::Reference;
			property.Size = sizeof(Entity);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;

			// Reads nothing on the row: the answer is a resource, because there
			// is one of it per world. An empty set rather than null, so every
			// consumer that walks `Reads` finds a set to walk.
			property.Reads = &ecs::ComponentSet::Intern({});
			property.Writes = property.Reads;

			property.Get = [](const Store &store, Entity, void *out) -> bool {
				const LocalPlayer *local = store.Resource<LocalPlayer>();

				// **Nil on a server, and that is the feature.** A `Script` that
				// reaches for it gets nothing rather than somebody else's
				// player - the mistake this separation exists to make
				// impossible.
				*static_cast<Entity *>(out) = local != nullptr ? local->Instance : NULL_ENTITY;
				return true;
			};
			return property;
		}

		// One of a player's four containers, as a reference a script can name.
		//
		// **The containers existed and nothing could name them.** `AddPlayer`
		// creates all four beside every player - `gui::Layout` draws a
		// `ScreenGui` only from `StarterGui` or from a player's `PlayerGui`, and
		// the spawn pipeline refills `Backpack` from `StarterGear` - so a script
		// wanting to reach one had to find the child by string and hope the
		// spelling matched the one the engine uses. The name constants are that
		// spelling, and these are them handed over rather than retyped.
		//
		// **A lookup rather than a stored handle**, and that is the same call
		// `Character` makes one property down: a stored entity is a second place
		// the answer lives, and it goes stale the moment somebody reparents or
		// destroys the container. Finding the child by name is one source of
		// truth and costs a walk of a player's few children.
		//
		// **Read-only, all four.** Roblox does not let a script assign any of
		// them either, and here the reason is sharper: every consumer finds the
		// container by walking the tree, so a script pointing the property
		// somewhere else would move nothing - the interface would still draw
		// from the real container and the property would describe a place it is
		// not.
		//
		// **A template over the name rather than four near-identical
		// functions.** `PropertyDescriptor::Get` is a raw function pointer, so
		// the conversion has to be captureless - which makes the container's
		// name a template argument and not a parameter. That is the same
		// constraint `Classes::ClampedProperty` is built around.
		//
		// @since v0.15
		template <const std::string_view &Container> PropertyDescriptor ContainerProperty() {
			PropertyDescriptor property;
			property.Name = core::Name(Container);
			property.Type = PropertyType::Reference;
			property.Size = sizeof(Entity);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;

			// Reads nothing on the row: the answer is a child, and children are
			// the tree rather than a component. An empty set rather than null,
			// so every consumer that walks `Reads` finds a set to walk.
			property.Reads = &ecs::ComponentSet::Intern({});
			property.Writes = property.Reads;

			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				// **Nil rather than a failure for a player who has none**, which
				// is a player some other host built without going through
				// `AddPlayer`. `if player.PlayerGui then` is how a script asks,
				// and it is the same shape `Character` answers with.
				*static_cast<Entity *>(out) = store.FindFirstChild(instance, Container);
				return true;
			};
			return property;
		}

		// `Player.UserId`, the number a game keys saved data by.
		//
		// **Read-only, for `Players.LocalPlayer`'s reason one property up: who
		// you are is not yours to assign.** A script that could write this could
		// read another player's data store entry by claiming their number, which
		// is the one thing a shared world must not let a game script do by
		// accident. The host assigns it at `AddPlayer` and nothing else may.
		//
		// @since v0.17
		PropertyDescriptor UserIdProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("UserId");
			property.Type = PropertyType::Int64;
			property.Size = sizeof(int64_t);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;
			// **Reads the row and writes nothing, and the two sets differ for
			// once.** A `.Changed` listener should hear a `UserId` that was
			// assigned, so `Reads` names the component it comes off; nothing may
			// assign it, so `Writes` is empty - which is the contradiction
			// `mono.tools/bindings` refuses when a read-only property claims a
			// write set, and it refused this one first.
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<PlayerIdentity>()});
			property.Writes = &ecs::ComponentSet::Intern({});

			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const PlayerIdentity *identity = store.Get<PlayerIdentity>(instance);
				if (identity == nullptr) {
					return false;
				}
				*static_cast<int64_t *>(out) = identity->UserId;
				return true;
			};
			return property;
		}

		// `Players.NumPlayers`, which is `#Players:GetPlayers()` without the
		// table.
		//
		// **Counted rather than kept.** A field incremented on arrival and
		// decremented on departure is a second copy of a fact the tree already
		// holds, and it is the copy that goes wrong the first time a script
		// calls `player:Destroy()` - rule 2, with a scoreboard attached. A
		// player's few siblings are a short walk.
		//
		// @since v0.17
		PropertyDescriptor NumPlayersProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("NumPlayers");
			property.Type = PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;

			// Reads nothing on the row: the answer is the tree.
			property.Reads = &ecs::ComponentSet::Intern({});
			property.Writes = property.Reads;

			property.Get = [](const Store &store, Entity, void *out) -> bool {
				*static_cast<int32_t *>(out) = static_cast<int32_t>(PlayerCount(store));
				return true;
			};
			return property;
		}

		// `Player.Character`, and the whole of what a game has to say to make a
		// body walk.
		//
		// **Writable, unlike `Players.LocalPlayer` beside it.** Roblox assigns
		// this from `Player:LoadCharacter()` and lets a game assign it directly;
		// so does this. `SetPlayerCharacter` carries the argument for what the
		// assignment does - it is the setter, not a field write, because
		// binding a model to a player is three rows and an ownership grant
		// rather than one entity handle.
		//
		// **Computed rather than a field**, because the possession is a
		// transaction and not a handle write, and because `PlayerCharacters` is
		// added to the row when the first character is assigned and is absent
		// before that, which a generated field property has no way to answer
		// nil for.
		PropertyDescriptor CharacterProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("Character");
			property.Type = PropertyType::Reference;
			property.Size = sizeof(Entity);
			property.Kind = PropertyKind::Computed;

			// Names the row the answer comes from, so a `.Changed` listener
			// fires when a player is given or loses a body. `CurrentCamera` says
			// why naming the nearest component beats naming nothing.
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<PlayerCharacters>()});
			property.Writes = property.Reads;

			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				// **Nil rather than a failure for a player who has none.** A
				// player between a death and a respawn is an ordinary state, and
				// `if player.Character then` is how a script asks about it.
				*static_cast<Entity *>(out) = CharacterOf(store, instance);
				return true;
			};

			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				return SetPlayerCharacter(store, instance, *static_cast<const Entity *>(value));
			};

			return property;
		}

		// `StarterPlayer.CharacterOutfit`: the preset name `LoadCharacter` uses.
		//
		// Stored as a `CharacterOutfit` row on the service, added on the first
		// write, so a world that never sets it stores nothing and reads
		// `Default`. Any name is accepted; `LoadCharacter` falls back to
		// `Default` for one that names no preset.
		PropertyDescriptor StarterOutfitProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("CharacterOutfit");
			property.Type = PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Structural;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<CharacterOutfit>()});
			property.Writes = property.Reads;

			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const CharacterOutfit *chosen = store.Get<CharacterOutfit>(instance);
				*static_cast<core::Name *>(out) = chosen != nullptr && chosen->Preset.IsValid()
													  ? chosen->Preset
													  : core::Name(DEFAULT_OUTFIT);
				return true;
			};

			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				ecs::WriteComponent(
					store, instance, CharacterOutfit{*static_cast<const core::Name *>(value)}
				);
				return true;
			};
			return property;
		}

		// `Player.Team`, and the only reason this class exists.
		//
		// **Writable, unlike every other reference on a `Player` but
		// `Character`.** Which side somebody is on is a decision a game script
		// makes and remakes - a round ends, an autobalance runs - where
		// `UserId`, `PlayerGui` and the rest are facts about the connection.
		// `SetPlayerTeam` is the setter rather than a field write because it
		// refuses anything that is not a live `Team`, which is where that
		// mistake is cheapest to catch.
		//
		// **Computed rather than a field**, for `Character`'s reason one
		// property up: a `Player` is registered with `PlayerIdentity` alone, so
		// `PlayerTeam` is added to the row on the first assignment and is absent
		// before it - which a generated field property has no way to answer nil
		// for.
		//
		// @since v0.15
		PropertyDescriptor TeamProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("Team");
			property.Type = PropertyType::Reference;
			property.Size = sizeof(Entity);
			property.Kind = PropertyKind::Computed;

			// Names the row the answer comes from, so a `.Changed` listener
			// fires when somebody swaps sides.
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<PlayerTeam>()});
			property.Writes = property.Reads;

			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				// **Nil rather than a failure for a player on no side**, which
				// is the state a world starts in and stays in until a game says
				// otherwise. `if player.Team then` is how a script asks.
				*static_cast<Entity *>(out) = TeamOf(store, instance);
				return true;
			};

			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				return SetPlayerTeam(store, instance, *static_cast<const Entity *>(value));
			};

			return property;
		}

		PropertyDescriptor ScopeProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("Scope");
			property.Type = PropertyType::Enum;
			property.EnumName = core::Name("ServiceScope");
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ServiceComponent>()});
			property.Writes = property.Reads;

			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const ServiceComponent *service = store.Get<ServiceComponent>(instance);
				if (service == nullptr) {
					return false;
				}
				*static_cast<core::Name *>(out) = ScopeName(service->Scope);
				return true;
			};

			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				return ecs::WriteField<&ServiceComponent::Scope>(
					store, instance, ScopeOf(*static_cast<const core::Name *>(value))
				);
			};
			return property;
		}

		PropertyDescriptor FixtureProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("Fixture");
			property.Type = PropertyType::Bool;
			property.Size = sizeof(bool);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ServiceComponent>()});
			property.Writes = &ecs::ComponentSet::Intern({});

			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const ServiceComponent *service = store.Get<ServiceComponent>(instance);
				*static_cast<bool *>(out) = service != nullptr && service->Fixture;
				return true;
			};
			return property;
		}

		// One service: what to call it, who sees it, and where it sits.
		//
		// **A table rather than thirteen registration calls**, for `input`'s
		// `BINDINGS` reason: the list of services is the thing being described,
		// and a tenth service should be a line here rather than an edit in
		// three functions. `InstallServices` walks the same table it was
		// registered from, so a class that exists and is never created is not a
		// state this can be in.
		struct ServiceDesc {
			std::string_view Name;
			ServiceScope Scope;

			// The service this one lives under, or empty for a root.
			//
			// `StarterPlayerScripts` is a child of `StarterPlayer` in Roblox
			// and it is one here. It is listed as a service rather than as an
			// ordinary folder because that is what it is - a client asks for it
			// by name.
			std::string_view Parent;
		};

		constexpr std::array<ServiceDesc, 19> SERVICES{{
			// **Workspace first, and the order matters.** These are created in
			// this order and the explorer draws roots in creation order, so
			// this is the order an author sees - Workspace at the top, exactly
			// as Studio has it.
			{"Workspace", ServiceScope::Shared, {}},
			{"Lighting", ServiceScope::Shared, {}},
			{"ReplicatedFirst", ServiceScope::Shared, {}},
			{"ReplicatedStorage", ServiceScope::Shared, {}},
			{"ServerScriptService", ServiceScope::Server, {}},
			{"ServerStorage", ServiceScope::Server, {}},
			{"StarterGui", ServiceScope::Client, {}},

			// Studio owns the history implementation, but the service belongs to
			// the client-side editing surface. The editor's plugin host supplies
			// its methods; this fixture preserves `game:GetService` identity in an
			// imported world without inventing a game-side undo stack.
			{"ChangeHistoryService", ServiceScope::Client, {}},

			// **The gear template, and it is copied on the join rather than on
			// the spawn.** Roblox clones this into `Player.StarterGear` once,
			// and refills `Backpack` from *that* on every respawn - so a tool a
			// game grants at run time is added to `StarterGear` and survives
			// dying, where one added to `Backpack` does not. Two containers,
			// two lifetimes; collapsing them is how "my tool vanished when I
			// died" happens.
			{"StarterPack", ServiceScope::Client, {}},

			{"StarterPlayer", ServiceScope::Client, {}},
			{"StarterPlayerScripts", ServiceScope::Client, "StarterPlayer"},

			// **The other half of the pair, and the difference between them is
			// *when*.** `StarterPlayerScripts` is copied once, on the join;
			// this is copied into the character model on every spawn, because
			// what it holds is a script about a body and the body is new each
			// time. A world with one container instead of two cannot express a
			// script that should survive a death.
			{"StarterCharacterScripts", ServiceScope::Client, "StarterPlayer"},

			// **`Shared`, because both halves need it and for different
			// things.** A server enumerates who is connected; a client asks
			// which of them is itself. A `Client` scope would hide the list
			// from the authority that maintains it.
			{"Players", ServiceScope::Shared, {}},

			// **`Shared`, and for exactly `Players`' reason.** A server decides
			// who is on which side and puts them there; a client asks which
			// side it is on so it can colour a name and read a scoreboard. A
			// `Client` scope would hide the list from the authority that
			// maintains it, and a `Server` one would leave a client unable to
			// answer `LocalPlayer.Team`.
			//
			// **Last, so it is last in the explorer.** These are created in the
			// order this table lists and the explorer draws roots in creation
			// order, so appending here is the same rule
			// `RegisterSceneComponents` keeps one file over.
			{"Teams", ServiceScope::Shared, {}},

			// **`Shared`, for `Teams`' reason.** The authority reads a send's
			// membership from its `ChatChannel` and `ChatMember` rows, and a
			// client lists the channels it may switch between from the same
			// rows. See `Chat.hpp`.
			{"ChatService", ServiceScope::Shared, {}},

			// **`Shared`: player-free characters and their drivers.** The
			// authority builds and drives them; a client may list the outfits
			// and read who drives a body. See `script/src/CharacterMethods.hpp`.
			{"CharacterService", ServiceScope::Shared, {}},

			// **`Shared`: the tables under it are what every client translates
			// its interface with.** The locale it answers is each viewer's own.
			// See `Localization.hpp`.
			{"LocalizationService", ServiceScope::Shared, {}},

			// **`Shared`: a client needs the grid and the cells to know what it
			// may ask for.** See `streaming/WorldStreaming.hpp`.
			{"WorldStreamingService", ServiceScope::Shared, {}},

			// **`Shared`: a sound under it is heard everywhere at one level, by
			// every client.** Its methods are `script/src/SoundService.cpp`'s.
			{"SoundService", ServiceScope::Shared, {}},
		}};

		// `workspace.CurrentCamera`: a reference over the `ActiveCamera` resource.
		//
		// **The resource is the storage and this is the only way to reach it from
		// a script**, which is the whole design. `ActiveCamera` has named the live
		// camera since v0.4 and there was no property projecting it, so a script
		// could create a `Camera` and had no way to say "look through this one" -
		// it had to be handed one by whatever built the world.
		//
		// **A read resolves the resource and a write moves it.** Not a component
		// on `Workspace`: that would be a second place the live camera is
		// recorded, and the two would disagree the first time anything set the
		// resource directly - which `client::InstallDefaultCamera` does.
		//
		// **`PropertyKind::Resource` and not `Structural`**: structural means the
		// write moves the row to another archetype, and this moves nothing. What
		// it touches is outside the entity entirely. That was recorded here in
		// prose while there was one such property; there are two now, and
		// `ecs::AuditProperties` cannot tell a setter that writes a resource from
		// a setter that forgot to mark a component without being told which this
		// is.
		PropertyDescriptor CurrentCameraProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("CurrentCamera");
			property.Type = PropertyType::Reference;
			property.Size = sizeof(ecs::Entity);
			property.Kind = PropertyKind::Resource;

			// **Names the `Camera` component rather than nothing**, which is the
			// nearest honest answer: what this projects is a resource, and
			// `Reads`/`Writes` can only name components. A `.Changed` listener on
			// this property therefore fires when a camera row is written rather
			// than when the live one changes - over-reporting, which is the
			// direction `ecs::ChangeChannel` says to err in.
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Camera>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				const ActiveCamera *active = store.Resource<ActiveCamera>();

				// A world with no live camera answers nil rather than failing.
				// `Instance.new("Camera")` before anything has been made live is
				// an ordinary state, and a getter that returned false would make
				// `workspace.CurrentCamera` an error rather than a nil.
				*static_cast<ecs::Entity *>(out) = active == nullptr ? ecs::NULL_ENTITY : active->Entity;
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				const auto camera = *static_cast<const ecs::Entity *>(value);

				// **Refused for anything that is not a camera.** Assigning a part
				// here would leave every consumer looking for a `Camera`
				// component it will not find, and each of them gives up on such a
				// row rather than drawing from it - so the view would silently
				// stop following anything and read as a renderer fault.
				//
				// Clearing is allowed: `workspace.CurrentCamera = nil` is how a
				// script says "nothing is looking".
				if (camera != ecs::NULL_ENTITY && store.Get<Camera>(camera) == nullptr) {
					return false;
				}

				ActiveCamera live;
				if (const ActiveCamera *existing = store.Resource<ActiveCamera>()) {
					// **Read-modify-write, so the aspect ratio and the matrices
					// survive.** A fresh `ActiveCamera` would reset `AspectRatio`
					// to 1, and the consumer that owns that number - a window, a
					// mirror's texture - writes it once rather than every frame.
					// A script changing camera would have squashed the view until
					// the next resize.
					live = *existing;
				}
				live.Entity = camera;
				store.SetResource(live);
				return true;
			};

			return property;
		}

		// `SoundService.Volume`: the master gain, over the `AudioState` resource.
		//
		// A read never creates the resource, and a write does. Each client's
		// level is its own to set, as its listener is.
		PropertyDescriptor MasterVolumeProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("Volume");
			property.Type = PropertyType::Float;
			property.Size = sizeof(float);
			property.Kind = PropertyKind::Resource;
			property.ReplicaLocalWrite = true;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<AudioState>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				const AudioState *audio = store.Resource<AudioState>();
				*static_cast<float *>(out) =
					audio == nullptr ? AudioState{}.MasterVolume : audio->MasterVolume;
				return true;
			};

			// Above 1 is stored as written: a mixer sums, and the clamp happens
			// once at the output stage.
			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				const float volume = *static_cast<const float *>(value);
				if (std::isnan(volume)) return false;
				const AudioState *existing = store.Resource<AudioState>();
				AudioState audio = existing == nullptr ? AudioState{} : *existing;
				audio.MasterVolume = volume;
				store.SetResource(audio);
				return true;
			};
			return property;
		}

		// `workspace.SurfaceBounces`: how deep a chain of mirrors this world
		// resolves, over the `SurfaceBounces` resource.
		//
		// **On `Workspace` because it is a statement about the scene**, and the
		// scene is what is in there. The alternative reading - that it is a
		// quality setting and belongs beside `Lighting`'s - is the one the
		// command line already had and is exactly what this replaces: a corridor
		// of facing panes needs a different number from a room with one mirror
		// in it, and which of those a world *is* is not something a session
		// picks.
		//
		// **The resource is the storage and this is the only way in**, which is
		// `CurrentCameraProperty`'s design and the reason it takes the same
		// shape: a component on `Workspace` would be a second place the number
		// lived, and the two would disagree the first time a host set the
		// resource directly.
		//
		// Zero is `AUTOMATIC_SURFACE_BOUNCES` and is the default, so a world
		// that never says anything writes nothing into its own file.
		PropertyDescriptor SurfaceBouncesProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("SurfaceBounces");
			property.Type = PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = PropertyKind::Resource;

			// **The resource's own component id, which `CurrentCamera` could
			// not name.** A resource is keyed by a component id like anything
			// else, so a `.Changed` listener on this fires when this number is
			// written and not when something adjacent is.
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SurfaceBounces>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				*static_cast<int32_t *>(out) = SurfaceBouncesOf(store);
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				// **A negative is refused rather than clamped**, because it is
				// the one value that cannot be a mistake about the ceiling: too
				// large is a world asking for more than the device will
				// allocate, which is drawn at what it can, and below zero is a
				// world asking for something the word does not mean.
				const auto levels = *static_cast<const int32_t *>(value);
				if (levels < 0) {
					return false;
				}

				store.SetResource(SurfaceBounces{levels});
				return true;
			};

			return property;
		}

		// `workspace.MaxSurfaces`: how many surface panes this world draws at
		// once, over the `SurfaceLimit` resource.
		//
		// **`SurfaceBouncesProperty`'s exact shape, and the two are a pair.**
		// Bounces is how *deep* a chain of mirrors goes and this is how *many*
		// panes are drawn at all; a world with a hall of mirrors in it turns
		// both, and a world with one mirror turns neither.
		//
		// **On `Workspace` because it is a statement about the scene**, which is
		// the argument the depth property makes at length one function up. The
		// count of mirrors a world has is not something a session picks.
		PropertyDescriptor MaxSurfacesProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("MaxSurfaces");
			property.Type = PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = PropertyKind::Resource;

			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SurfaceLimit>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				*static_cast<int32_t *>(out) = SurfaceLimitOf(store);
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				// **A negative is refused rather than clamped**, which is
				// `SurfaceBounces`' rule and holds for the same reason: too
				// large is a world asking for more than the device will
				// allocate, which is drawn at what it can, and below zero is a
				// world asking for something the word does not mean.
				//
				// **Zero is allowed and means none.** A world that wants its
				// mirrors off has to be able to say so, and that is a different
				// statement from "use the default".
				const auto panes = *static_cast<const int32_t *>(value);
				if (panes < 0) {
					return false;
				}

				store.SetResource(SurfaceLimit{panes});
				return true;
			};

			return property;
		}

		// `Workspace.Gravity`: the downward acceleration of every dynamic body,
		// in metres per second squared, over the `Gravity` resource.
		//
		// **Down only, as Roblox's is**, so the property is one number and a
		// sideways world stays a thing only C++ can author. Negative is up.
		// The resource replicates, so a script turning it mid-game reaches
		// every client and the fall each one predicts.
		PropertyDescriptor GravityProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("Gravity");
			property.Type = PropertyType::Float;
			property.Size = sizeof(float);
			property.Kind = PropertyKind::Resource;

			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Gravity>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				const Gravity *held = store.Resource<Gravity>();
				*static_cast<float *>(out) = -(held != nullptr ? *held : Gravity{}).Acceleration.Y;
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				const float down = *static_cast<const float *>(value);
				if (!std::isfinite(down)) {
					return false;
				}
				store.SetResource(Gravity{core::Vector3{0.0f, -down, 0.0f}});
				return true;
			};

			return property;
		}

		// `Workspace.FallenPartsDestroyHeight`, over the `FallHeight` resource.
		// A value that is not a number means none, as negative infinity does.
		PropertyDescriptor FallHeightProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("FallenPartsDestroyHeight");
			property.Type = PropertyType::Float;
			property.Size = sizeof(float);
			property.Kind = PropertyKind::Resource;

			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<FallHeight>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				const FallHeight *held = store.Resource<FallHeight>();
				*static_cast<float *>(out) = (held != nullptr ? *held : FallHeight{}).Lowest;
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				const float lowest = *static_cast<const float *>(value);
				store.SetResource(std::isnan(lowest) ? FallHeight{} : FallHeight{lowest});
				return true;
			};

			return property;
		}

		// `Workspace.Terrain` resolves the one generated Terrain child. Keeping
		// the reference as a tree lookup avoids storing an entity handle beside
		// the hierarchy that already owns the relationship.
		PropertyDescriptor WorkspaceTerrainProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("Terrain");
			property.Type = PropertyType::Reference;
			property.ReferenceClass = core::Name("Terrain");
			property.Size = sizeof(Entity);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ecs::Hierarchy>()});
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Get = [](const Store &store, Entity workspace, void *out) -> bool {
				const ClassId terrain = Classes::Find(core::Name("Terrain"));
				*static_cast<Entity *>(out) =
					terrain.IsValid() ? store.FindFirstChildWhichIsA(workspace, terrain) : NULL_ENTITY;
				return true;
			};
			return property;
		}

		template <auto Member> PropertyDescriptor TerrainExtentProperty(const char *name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Float;
			property.Size = sizeof(float);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Terrain>()});
			property.Writes = property.Reads;
			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const Terrain *terrain = store.Get<Terrain>(instance);
				if (terrain == nullptr) return false;
				float value = terrain->*Member;
				if constexpr (Member == &Terrain::ChunkExtent) {
					value = std::clamp(value, 0.0f, MAX_CHUNK_EXTENT);
				} else {
					value = std::max(value, 0.0f);
				}
				*static_cast<float *>(out) = value;
				return true;
			};
			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				const float authored = *static_cast<const float *>(value);
				if (!(authored >= 0.0f)) return false;
				return ecs::EditComponent<Terrain>(store, instance, [&](Terrain &terrain) {
					if constexpr (Member == &Terrain::ChunkExtent) {
						terrain.*Member = std::min(authored, MAX_CHUNK_EXTENT);
					} else {
						terrain.*Member = authored;
					}
					return true;
				});
			};
			return property;
		}

		PropertyDescriptor TerrainChunkResolutionProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("ChunkResolution");
			property.Type = PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Terrain>()});
			property.Writes = property.Reads;
			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const Terrain *terrain = store.Get<Terrain>(instance);
				if (terrain == nullptr) return false;
				*static_cast<int32_t *>(out) =
					std::min<int32_t>(terrain->ChunkResolution, MAX_CHUNK_RESOLUTION);
				return true;
			};
			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				const int32_t authored = *static_cast<const int32_t *>(value);
				if (authored < 0) return false;
				return ecs::EditComponent<Terrain>(store, instance, [&](Terrain &terrain) {
					terrain.ChunkResolution =
						static_cast<uint16_t>(std::min<int32_t>(authored, MAX_CHUNK_RESOLUTION));
					return true;
				});
			};
			return property;
		}

		// `Player.CameraMode` and `StarterPlayer.CameraMode`, by member name.
		PropertyDescriptor PlayerCameraModeProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("CameraMode");
			property.Type = PropertyType::Enum;
			property.EnumName = core::Name("CameraMode");
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<PlayerCameraSettings>()});
			property.Writes = property.Reads;
			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const auto *settings = store.Get<PlayerCameraSettings>(instance);
				if (settings == nullptr) return false;
				const core::Name member = ecs::EnumTable::MemberAt(
					core::Name("CameraMode"), static_cast<size_t>(settings->CameraMode)
				);
				if (!member.IsValid()) return false;
				*static_cast<core::Name *>(out) = member;
				return true;
			};
			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				size_t ordinal = 0;
				if (!store.Has<PlayerCameraSettings>(instance) ||
					!ecs::EnumTable::OrdinalOf(
						core::Name("CameraMode"), *static_cast<const core::Name *>(value), ordinal
					))
					return false;
				return ecs::WriteField<&PlayerCameraSettings::CameraMode>(
					store, instance, static_cast<PlayerCameraMode>(ordinal)
				);
			};
			return property;
		}

		constexpr char DEV_COMPUTER_MOVEMENT_MODE[] = "DevComputerMovementMode";
		constexpr char DEV_TOUCH_MOVEMENT_MODE[] = "DevTouchMovementMode";

		// `DevComputerMovementMode` and `DevTouchMovementMode` on `Player` and
		// `StarterPlayer`, by member name. The property and its enum share a
		// name, as Roblox's do, and the enum's ordinals are `Mode`'s.
		template <auto Field, typename Mode, const char *Spelling> PropertyDescriptor MovementModeProperty() {
			PropertyDescriptor property;
			property.Name = core::Name(Spelling);
			property.Type = PropertyType::Enum;
			property.EnumName = core::Name(Spelling);
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<PlayerCameraSettings>()});
			property.Writes = property.Reads;
			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const auto *settings = store.Get<PlayerCameraSettings>(instance);
				if (settings == nullptr) return false;
				const core::Name member =
					ecs::EnumTable::MemberAt(core::Name(Spelling), static_cast<size_t>(settings->*Field));
				if (!member.IsValid()) return false;
				*static_cast<core::Name *>(out) = member;
				return true;
			};
			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				size_t ordinal = 0;
				if (!store.Has<PlayerCameraSettings>(instance) ||
					!ecs::EnumTable::OrdinalOf(
						core::Name(Spelling), *static_cast<const core::Name *>(value), ordinal
					))
					return false;
				return ecs::WriteField<Field>(store, instance, static_cast<Mode>(ordinal));
			};
			return property;
		}

		constexpr std::array<std::string_view, 2> AMBIENT_OCCLUSION_QUALITIES{"Full", "Half"};

		// `Lighting.AmbientOcclusionQuality`, by member name. Reads `Full` for a
		// service that has never been given a choice, and the first write adds
		// the component that holds it.
		PropertyDescriptor AmbientOcclusionQualityProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("AmbientOcclusionQuality");
			property.Type = PropertyType::Enum;
			property.EnumName = core::Name("AmbientOcclusionQuality");
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<AmbientOcclusionSettings>()});
			property.Writes = property.Reads;
			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const auto *settings = store.Get<AmbientOcclusionSettings>(instance);
				const size_t index = settings == nullptr ? 0 : static_cast<size_t>(settings->Quality);
				if (index >= AMBIENT_OCCLUSION_QUALITIES.size()) return false;
				*static_cast<core::Name *>(out) = core::Name(AMBIENT_OCCLUSION_QUALITIES[index]);
				return true;
			};
			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				const core::Name named = *static_cast<const core::Name *>(value);
				for (size_t index = 0; index < AMBIENT_OCCLUSION_QUALITIES.size(); index++) {
					if (named != core::Name(AMBIENT_OCCLUSION_QUALITIES[index])) continue;
					const auto quality = static_cast<AmbientOcclusionQuality>(index);
					ecs::WriteComponent(store, instance, AmbientOcclusionSettings{quality});
					return true;
				}
				return false;
			};
			return property;
		}

		constexpr std::array<std::string_view, 3> SCREEN_SPACE_REFLECTION_QUALITIES{"Off", "Half", "Full"};

		// `Lighting.ScreenSpaceReflections`, by member name, as
		// `AmbientOcclusionQualityProperty` is. Reads `Off` for a service that
		// has never been given a choice.
		PropertyDescriptor ScreenSpaceReflectionsProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("ScreenSpaceReflections");
			property.Type = PropertyType::Enum;
			property.EnumName = core::Name("ScreenSpaceReflectionsQuality");
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Computed;
			property.Reads =
				&ecs::ComponentSet::Intern({ecs::Components::Of<ScreenSpaceReflectionSettings>()});
			property.Writes = property.Reads;
			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const auto *settings = store.Get<ScreenSpaceReflectionSettings>(instance);
				const size_t index = settings == nullptr ? 0 : static_cast<size_t>(settings->Quality);
				if (index >= SCREEN_SPACE_REFLECTION_QUALITIES.size()) return false;
				*static_cast<core::Name *>(out) = core::Name(SCREEN_SPACE_REFLECTION_QUALITIES[index]);
				return true;
			};
			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				const core::Name named = *static_cast<const core::Name *>(value);
				for (size_t index = 0; index < SCREEN_SPACE_REFLECTION_QUALITIES.size(); index++) {
					if (named != core::Name(SCREEN_SPACE_REFLECTION_QUALITIES[index])) continue;
					const auto quality = static_cast<ScreenSpaceReflectionsQuality>(index);
					ecs::WriteComponent(store, instance, ScreenSpaceReflectionSettings{quality});
					return true;
				}
				return false;
			};
			return property;
		}

		core::Name ProfileOn(const Store &store, Entity lighting) {
			if (const auto *own = store.Resource<LocalRenderingProfile>(); own && own->Profile.IsValid())
				return own->Profile;
			const auto *settings = store.Get<RenderingProfileSettings>(lighting);
			return settings == nullptr ? core::Name{} : settings->Profile;
		}

		// The light and the hour a client's script may set for its own player.
		template <class Body> void EachLocalLightingField(Body &&body) {
			body(&LightingServiceComponent::Ambient);
			body(&LightingServiceComponent::OutdoorAmbient);
			body(&LightingServiceComponent::Brightness);
			body(&LightingServiceComponent::ClockTime);
			body(&LightingServiceComponent::GeographicLatitude);
		}

		// A client's own light over the server's row, less what the server has moved since.
		LocalLighting LocalLightingOn(const Store &store, const LightingServiceComponent &row) {
			const auto *held = store.Resource<LocalLighting>();
			LocalLighting local = held != nullptr ? *held : LocalLighting{row, row};
			EachLocalLightingField([&](auto member) {
				if (row.*member == local.Authored.*member) return;
				local.Authored.*member = row.*member;
				local.Value.*member = row.*member;
			});
			return local;
		}

		// A field of `Lighting` that a client may change for its own player, whose bounds
		// are read for a number only.
		template <auto Member, ecs::Bound Low = 0.0f, ecs::Bound High = 0.0f>
		PropertyDescriptor LocalLightingProperty(const char *name) {
			using Value = std::remove_cvref_t<decltype(std::declval<LightingServiceComponent>().*Member)>;
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = std::is_same_v<Value, float> ? PropertyType::Float : PropertyType::Color3;
			static_assert(std::is_same_v<Value, float> || std::is_same_v<Value, core::Color3>);
			property.Size = sizeof(Value);
			property.Kind = PropertyKind::Field;
			property.ReplicaLocalWrite = true;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<LightingServiceComponent>()});
			property.Writes = property.Reads;
			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				const auto shown = LightingShownOn(store, instance);
				if (!shown) return false;
				*static_cast<Value *>(out) = (*shown).*Member;
				return true;
			};
			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				const auto *row = store.Get<LightingServiceComponent>(instance);
				if (row == nullptr) return false;
				Value wanted = *static_cast<const Value *>(value);
				if constexpr (std::is_same_v<Value, float>) {
					if (std::isnan(wanted)) return false;
					wanted = std::clamp(wanted, Low.Value(), High.Value());
				}
				if (store.AdoptOnly()) {
					LocalLighting local = LocalLightingOn(store, *row);
					local.Value.*Member = wanted;
					store.SetResource(local);
					return true;
				}
				return ecs::WriteField<Member>(store, instance, wanted);
			};
			return property;
		}

		// `Lighting.RenderingProfile`, a member of a set that a game's own frames join when
		// it loads. A joined machine may pick
		// its own, as a graphics menu does, which leaves the server's row alone.
		PropertyDescriptor RenderingProfileProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("RenderingProfile");
			property.Type = PropertyType::Enum;
			property.EnumName = world::RenderingProfileEnum();
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<RenderingProfileSettings>()});
			property.Writes = property.Reads;
			property.ReplicaLocalWrite = true;
			property.Get = [](const Store &store, Entity instance, void *out) -> bool {
				*static_cast<core::Name *>(out) = world::MemberOfFrame(ProfileOn(store, instance));
				return true;
			};
			property.Set = [](Store &store, Entity instance, const void *value) -> bool {
				const RenderingProfileSettings chosen{
					world::FrameOfMember(*static_cast<const core::Name *>(value))
				};
				if (store.AdoptOnly()) {
					store.SetResource(LocalRenderingProfile{chosen.Profile});
					return true;
				}
				ecs::WriteComponent(store, instance, chosen);
				return true;
			};
			return property;
		}

		// **`Lighting`'s reach, and `SurfaceBouncesProperty`'s exact shape** -
		// `scene::PostProcessing` is a resource for `ActiveCamera`'s reason,
		// so `instance` is unread here too.
		PropertyDescriptor PostProcessShaderProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("PostProcessShader");
			property.Type = PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Resource;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<PostProcessing>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				*static_cast<core::Name *>(out) = PostProcessShaderOf(store);
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				SetPostProcessShader(store, *static_cast<const core::Name *>(value));
				return true;
			};

			return property;
		}

		// What each property does, shown when Studio's name cell is hovered.
		// One table per declaring class, applied at the end of `RegisterServiceTree`.
		constexpr ecs::PropertyDoc SERVICE_PROPERTY_DOCS[] = {
			{"Scope", "Who may see this service's children: Shared, Server or Client."},
			{"Fixture", "Read-only: an author may not delete or reparent this service."},
		};

		constexpr ecs::PropertyDoc WORKSPACE_PROPERTY_DOCS[] = {
			{"CurrentCamera", "The camera the world is viewed through; only a Camera or nil may be set."},
			{"SurfaceBounces", "How many mirror-in-mirror levels the world resolves; 0 picks automatically."},
			{"MaxSurfaces", "Most surface panes drawn at once; 0 draws none."},
			{"Gravity", "Downward acceleration of every dynamic body, in metres per second squared."},
			{"FallenPartsDestroyHeight",
			 "Height below which moving bodies are removed and characters die; negative infinity is off."},
			{"Terrain", "Read-only: the world's Terrain instance."},
		};

		constexpr ecs::PropertyDoc SOUND_SERVICE_PROPERTY_DOCS[] = {
			{"Volume",
			 "Linear level of every sound in the world, over each sound's and group's own; 1 is as "
			 "authored."},
		};

		constexpr ecs::PropertyDoc TERRAIN_PROPERTY_DOCS[] = {
			{"Seed", "Seed that makes two runs generate the same ground."},
			{"Generator",
			 "The height function by name, such as Flat, Hills, Ridges or Island; unknown names give none."},
			{"Enabled", "Whether the world has generated terrain; off keeps the other settings."},
			{"ChunkExtent", "Width of one chunk, in metres, at most 1024."},
			{"VerticalExtent", "How far above and below the origin the ground may reach, in metres."},
			{"ViewDistance", "How far from a viewer chunks stay generated, in metres."},
			{"ChunkResolution", "Samples along one chunk edge, at most 1024; memory grows with its square."},
		};

		constexpr ecs::PropertyDoc PLAYERS_PROPERTY_DOCS[] = {
			{"LocalPlayer", "Read-only: this client's own Player; nil on a server."},
			{"NumPlayers", "Read-only: how many players are connected."},
			{"MaxPlayers", "Most players the world admits."},
			{"RespawnTime", "Seconds a player waits for a new character; each new Player starts from this."},
			{"CharacterAutoLoads",
			 "Gives a player a new character after losing one without a script asking."},
		};

		constexpr ecs::PropertyDoc PLAYER_PROPERTY_DOCS[] = {
			{"Character", "The model this player drives; set a model to possess it, nil for none."},
			{"PlayerGui", "Read-only: this player's PlayerGui, where their ScreenGuis are drawn from."},
			{"PlayerScripts",
			 "Read-only: this player's PlayerScripts, filled from StarterPlayerScripts on join."},
			{"Backpack", "Read-only: this player's Backpack, refilled from StarterGear on every respawn."},
			{"StarterGear", "Read-only: tools copied into Backpack on every respawn."},
			{"UserId",
			 "Read-only: the number a game keys saved data by. From 2^52 up it is the same person on every "
			 "server and after a restart; a smaller one is a guest's and only lasts for this run."},
			{"DisplayName", "Name shown for this player instead of Name."},
			{"RespawnTime", "Seconds this player waits for a new character after losing one."},
			{"LocalSimulatedNetworkLatency",
			 "Extra one-way replication delay simulated for this player, in milliseconds."},
			{"Team", "The team this player is on, or nil; decides which SpawnLocation they respawn at."},
		};

		// Authored on `StarterPlayer` and copied to each `Player` on join.
		constexpr ecs::PropertyDoc CAMERA_SETTINGS_PROPERTY_DOCS[] = {
			{"CameraMinZoomDistance",
			 "Closest the camera may zoom, in metres; at this distance it is first person."},
			{"CameraMaxZoomDistance", "Furthest the camera may zoom, in metres."},
			{"CameraMode",
			 "Classic zooms between third and first person; LockFirstPerson stays in first person."},
			{"DevEnableMouseLock", "Whether the player may toggle shift lock."},
			{"DevComputerMovementMode",
			 "How a keyboard and mouse player moves; Scriptable leaves it to the game."},
			{"DevTouchMovementMode",
			 "Which touch control the default ControlModule draws; Scriptable draws none."},
		};

		constexpr ecs::PropertyDoc STARTER_PLAYER_PROPERTY_DOCS[] = {
			{"LoadDefaultPlayerScripts",
			 "Installs the engine's default player scripts when there is no PlayerModule."},
			{"CharacterController",
			 "ModuleScript whose Step and Animate run for every character; nil for none."},
			{"CharacterOutfit", "Outfit preset new characters are dressed in; unknown names use Default."},
		};

		constexpr ecs::PropertyDoc TEAM_PROPERTY_DOCS[] = {
			{"TeamColor", "The team's colour, which a SpawnLocation's TeamColor is matched against."},
		};

		constexpr ecs::PropertyDoc CHAT_CHANNEL_PROPERTY_DOCS[] = {
			{"AutoJoin", "Makes every player a member when they join."},
			{"ReadOnly", "Only server code may post; members still receive."},
		};

		constexpr ecs::PropertyDoc CHAT_MEMBER_PROPERTY_DOCS[] = {
			{"Player", "The player this membership admits to the parent channel."},
			{"CanSend", "Whether this member may send; receiving needs only membership."},
			{"Muted", "Refuses this member's sends until cleared; they still receive."},
			{"UseDisplayName", "Names the sender by DisplayName; off names them by Name."},
		};

		constexpr ecs::PropertyDoc LIGHTING_PROPERTY_DOCS[] = {
			{"Ambient", "Light colour in shadowed areas."},
			{"OutdoorAmbient", "Ambient light colour outdoors."},
			{"Brightness", "Strength of the sun."},
			{"ClockTime", "Time of day in hours, 0 to 24, which places the sun."},
			{"GeographicLatitude", "Latitude the sun's arc is computed for, in degrees."},
			{"RenderFeatureEnableMask",
			 "Render feature bits the world requests; all are on unless something refuses them."},
			{"RenderFeatureDisableMask",
			 "Render feature bits the world is drawn without, unless a camera or a part requests them. A "
			 "refusal beats a request of the same object. MotionVectors, RayTracing, OcclusionCulling and "
			 "TwoSided are not used."},
			{"PostProcessShader", "Shader that draws the final frame; empty uses the engine's tonemap."},
			{"AmbientOcclusionQuality",
			 "Full traces every pixel; Half traces a quarter and upsamples by depth."},
			{"ScreenSpaceReflections", "Screen-space reflection quality: Off, Half or Full."},
			{"RenderingProfile",
			 "Frame this world is drawn with, such as RayTracedQuality; WorldSetting uses the world's own. "
			 "The ray tracing settings go before it. A LocalScript sets it for its own player, and that goes "
			 "before both. What the player picks in the engine's menu goes before everything a game says."},
		};

		ClassId RegisterServiceTree() {
			// The root of everything, and the components these classes are sets
			// of, both through `PartClass`. A service derives from `Instance`,
			// so registering that again here would be a second root - and
			// `Classes::Register` handing back the existing id for a repeated
			// name would have hidden it rather than refused it.
			EnsureClassTree();

			ecs::EnumTable::Register("ServiceScope", SCOPES);

			// `ChangeHistoryService:FinishRecording`'s operations. Registered
			// beside the service rather than by the editor that answers it, so
			// the bindings generator declares `Enum.FinishRecordingOperation`.
			ecs::EnumTable::Register("FinishRecordingOperation", FINISH_OPERATIONS);

			const ClassId instance = Classes::Find(core::Name("Instance"));
			const ClassId worldRoot = Classes::Find(core::Name("WorldRoot"));

			// **Abstract, and the class picker knows it by this rather than by
			// a list of names.** `Explorer.cpp` filters the palette to
			// descendants of `Instance` and then writes out the handful of
			// bases nobody can instantiate. Services are excluded as a
			// *category*, so a tenth service never touches that function - a
			// world has exactly one of each and `InstallServices` is what puts
			// it there.
			const std::array serviceSet{ecs::Components::Of<ServiceComponent>()};
			const ClassId service = Classes::Register("Service", instance, serviceSet);
			Classes::SetCreatable(service, false);

			const std::array lightingSet{
				ecs::Components::Of<ServiceComponent>(),
				ecs::Components::Of<LightingServiceComponent>(),
			};

			const std::array playersSet{
				ecs::Components::Of<ServiceComponent>(),
				ecs::Components::Of<PlayersServiceComponent>(),
			};

			const std::array starterPlayerSet{
				ecs::Components::Of<ServiceComponent>(),
				ecs::Components::Of<StarterPlayerComponent>(),
				ecs::Components::Of<PlayerCameraSettings>(),
			};

			for (const ServiceDesc &desc : SERVICES) {
				ClassId registered;
				if (desc.Name == "Workspace") {
					// Workspace is the process's WorldRoot fixture, not a generic
					// Service. It still carries ServiceComponent because fixture
					// lifetime and scope are component facts rather than ancestry.
					registered = Classes::Register(desc.Name, worldRoot, serviceSet);
				} else if (desc.Name == "Lighting") {
					registered = Classes::Register(desc.Name, service, lightingSet);
				} else if (desc.Name == "Players") {
					registered = Classes::Register(desc.Name, service, playersSet);
				} else if (desc.Name == "StarterPlayer") {
					registered = Classes::Register(desc.Name, service, starterPlayerSet);
				} else if (desc.Name == "WorldStreamingService") {
					registered = Classes::Register(
						desc.Name, service, std::array{ecs::Components::Of<StreamingSettings>()}
					);
				} else {
					registered = Classes::Register(desc.Name, service, {});
				}
				Classes::SetCreatable(registered, false);

				// The class default, not a repair after creation. This makes an
				// authored `Shared` on `ServerStorage` differ from its Server
				// default in a game file and survive the next `InstallServices`.
				ServiceComponent defaults;
				defaults.Scope = desc.Scope;
				Classes::Default(registered, defaults);
			}

			// **A `Player` is an instance, not a service.** There are many of
			// them, they come and go, and a script reaches one through
			// `Players` - which is exactly the shape the instance tree already
			// has. Derived from `Instance` rather than from `Service` so the
			// class picker's service exclusion does not hide it, and so a world
			// can hold as many as it has occupants.
			const std::array playerSet{
				ecs::Components::Of<PlayerIdentity>(),
				ecs::Components::Of<PlayerNetworkComponent>(),
				ecs::Components::Of<PlayerCameraSettings>(),
			};
			const ClassId player = Classes::Register("Player", instance, playerSet);

			// **A `Team` is an instance for `Player`'s reason**, one line up: a
			// game makes as many as it has sides, destroys them when a round
			// ends, and reaches them through `Teams`. Derived from `Instance` so
			// the class picker's service exclusion does not hide it.
			const std::array teamSet{ecs::Components::Of<Team>()};
			const ClassId team = Classes::Register("Team", instance, teamSet);

			// Chat channels and their members, instances for `Team`'s reason: a
			// game makes, mutes and removes them through the tree. See `Chat.hpp`.
			const ClassId chatChannel =
				Classes::Register("ChatChannel", instance, std::array{ecs::Components::Of<ChatChannel>()});
			Classes::Property<&ChatChannel::AutoJoin>(chatChannel, "AutoJoin");
			Classes::Property<&ChatChannel::ReadOnly>(chatChannel, "ReadOnly");
			const ClassId chatMember =
				Classes::Register("ChatMember", instance, std::array{ecs::Components::Of<ChatMember>()});
			Classes::Property<&ChatMember::Player>(chatMember, "Player");
			Classes::Property<&ChatMember::CanSend>(chatMember, "CanSend");
			Classes::Property<&ChatMember::Muted>(chatMember, "Muted");
			Classes::Property<&ChatMember::UseDisplayName>(chatMember, "UseDisplayName");

			// **The one hook a game needs to make a character walk.** Setting it
			// is what links a model to a player, and every consumer downstream -
			// the client's move submission, the host's move application, the
			// camera - reads that link rather than being told separately.
			Classes::Computed(player, CharacterProperty());

			// **The four containers a join makes**, none of which a script could
			// name before. See `ContainerProperty`.
			Classes::Computed(player, ContainerProperty<PLAYER_GUI_NAME>());
			Classes::Computed(player, ContainerProperty<PLAYER_SCRIPTS_NAME>());
			Classes::Computed(player, ContainerProperty<BACKPACK_NAME>());
			Classes::Computed(player, ContainerProperty<STARTER_GEAR_NAME>());

			Classes::Computed(player, UserIdProperty());
			Classes::Property<&PlayerIdentity::DisplayName>(player, "DisplayName");

			// **Per player as well as per world, which is Roblox's
			// arrangement.** `Players.RespawnTime` is what a new occupant starts
			// from and `Player.RespawnTime` is what that occupant actually
			// waits, so a game can hold one person out of a round without
			// changing the rule for everybody.
			Classes::Property<&PlayerIdentity::RespawnTime>(player, "RespawnTime");
			Classes::ClampedProperty<&PlayerNetworkComponent::LocalSimulatedNetworkLatency, 0.0f, 60'000.0f>(
				player, "LocalSimulatedNetworkLatency"
			);

			// **The side, and it is what decides where a respawn puts them.**
			// `FindSpawn` reads this against every `SpawnLocation` in the
			// workspace - see `Teams.hpp` - which is what keeps a team from
			// being a coloured label.
			Classes::Computed(player, TeamProperty());

			// The preset `LoadCharacter` dresses a player's new body in.
			Classes::Computed(Classes::Find(core::Name("StarterPlayer")), StarterOutfitProperty());

			// **`TeamColor` and not `Colour`**, which is the spelling rule this
			// codebase keeps: a script written against Roblox says
			// `team.TeamColor`, and a second word for one thing is the debt
			// `AGENTS.md` calls the most expensive kind. The *field* is British
			// because it is local code; the *property* is the one that crosses.
			Classes::Property<&Team::Colour>(team, "TeamColor");

			Classes::Computed(service, ScopeProperty());

			const ClassId workspace = Classes::Find(core::Name("Workspace"));
			Classes::Computed(workspace, CurrentCameraProperty());
			Classes::Computed(workspace, SurfaceBouncesProperty());
			Classes::Computed(workspace, MaxSurfacesProperty());
			Classes::Computed(workspace, GravityProperty());
			Classes::Computed(workspace, FallHeightProperty());
			RegisterRainWorkspaceProperties(workspace);
			RegisterWindWorkspaceProperties(workspace);

			Classes::Computed(workspace, WorkspaceTerrainProperty());

			const ClassId terrain = Classes::Register(
				"Terrain",
				instance,
				std::array{ecs::Components::Of<Terrain>(), ecs::Components::Of<SmoothTerrain>()}
			);
			Classes::SetCreatable(terrain, false);
			Classes::Property<&Terrain::Seed>(terrain, "Seed");
			Classes::Property<&Terrain::Generator>(terrain, "Generator");
			Classes::Property<&Terrain::Enabled>(terrain, "Enabled");
			Classes::Computed(terrain, TerrainExtentProperty<&Terrain::ChunkExtent>("ChunkExtent"));
			Classes::Computed(terrain, TerrainExtentProperty<&Terrain::VerticalExtent>("VerticalExtent"));
			Classes::Computed(terrain, TerrainExtentProperty<&Terrain::ViewDistance>("ViewDistance"));
			Classes::Computed(terrain, TerrainChunkResolutionProperty());

			// One streamed chunk of generated ground. Runtime-local so each host
			// mints its own and none is saved or sent; see `TerrainGeneration.hpp`.
			const ClassId terrainChunk = Classes::Register(
				"TerrainChunk",
				Classes::Find(core::Name("MeshPart")),
				std::array{
					ecs::Components::Of<EditableMesh>(),
					ecs::Components::Of<EditableMeshFit>(),
					ecs::Components::Of<TerrainChunk>(),
					ecs::Components::Of<HostDerived>()
				}
			);
			Classes::SetCreatable(terrainChunk, false);
			Classes::SetStudioVisible(terrainChunk, false);
			Classes::SetRuntimeLocal(terrainChunk, true);

			const ClassId players = Classes::Find(core::Name("Players"));
			Classes::Computed(players, LocalPlayerProperty());
			Classes::Computed(players, NumPlayersProperty());
			Classes::Property<&PlayersServiceComponent::MaxPlayers>(players, "MaxPlayers");
			Classes::Property<&PlayersServiceComponent::RespawnTime>(players, "RespawnTime");
			Classes::Property<&PlayersServiceComponent::CharacterAutoLoads>(players, "CharacterAutoLoads");
			Classes::Computed(service, FixtureProperty());

			const ClassId starterPlayer = Classes::Find(core::Name("StarterPlayer"));
			Classes::Property<&StarterPlayerComponent::LoadDefaultPlayerScripts>(
				starterPlayer, "LoadDefaultPlayerScripts"
			);
			Classes::Property<&StarterPlayerComponent::CharacterController>(
				starterPlayer, "CharacterController"
			);
			// The camera settings, authored on `StarterPlayer` and copied to each
			// `Player` on join.
			for (const ClassId owner : {starterPlayer, player}) {
				Classes::Property<&PlayerCameraSettings::CameraMinZoomDistance>(
					owner, "CameraMinZoomDistance"
				);
				Classes::Property<&PlayerCameraSettings::CameraMaxZoomDistance>(
					owner, "CameraMaxZoomDistance"
				);
				Classes::Computed(owner, PlayerCameraModeProperty());
				Classes::Property<&PlayerCameraSettings::DevEnableMouseLock>(owner, "DevEnableMouseLock");
				Classes::Computed(
					owner,
					MovementModeProperty<
						&PlayerCameraSettings::DevComputerMovementMode,
						ComputerMovementMode,
						DEV_COMPUTER_MOVEMENT_MODE>()
				);
				Classes::Computed(
					owner,
					MovementModeProperty<
						&PlayerCameraSettings::DevTouchMovementMode,
						TouchMovementMode,
						DEV_TOUCH_MOVEMENT_MODE>()
				);
			}

			const ClassId soundService = Classes::Find(core::Name("SoundService"));
			Classes::Computed(soundService, MasterVolumeProperty());

			const ClassId lighting = Classes::Find(core::Name("Lighting"));
			Classes::Computed(lighting, LocalLightingProperty<&LightingServiceComponent::Ambient>("Ambient"));
			Classes::Computed(
				lighting, LocalLightingProperty<&LightingServiceComponent::OutdoorAmbient>("OutdoorAmbient")
			);
			Classes::Computed(
				lighting,
				LocalLightingProperty<&LightingServiceComponent::Brightness, 0.0f, 10000.0f>("Brightness")
			);
			Classes::Computed(
				lighting,
				LocalLightingProperty<&LightingServiceComponent::ClockTime, 0.0f, 24.0f>("ClockTime")
			);
			Classes::Computed(
				lighting,
				LocalLightingProperty<&LightingServiceComponent::GeographicLatitude, -90.0f, 90.0f>(
					"GeographicLatitude"
				)
			);
			Classes::Computed(
				lighting,
				LightingRenderFeatureMaskProperty<&RenderFeaturePolicy::Enable>("RenderFeatureEnableMask")
			);
			Classes::Computed(
				lighting,
				LightingRenderFeatureMaskProperty<&RenderFeaturePolicy::Disable>("RenderFeatureDisableMask")
			);
			Classes::Computed(lighting, PostProcessShaderProperty());
			world::RegisterRenderingProfiles();
			Classes::Computed(lighting, RenderingProfileProperty());
			ecs::EnumTable::Register("AmbientOcclusionQuality", AMBIENT_OCCLUSION_QUALITIES);
			Classes::Computed(lighting, AmbientOcclusionQualityProperty());
			ecs::EnumTable::Register("ScreenSpaceReflectionsQuality", SCREEN_SPACE_REFLECTION_QUALITIES);
			Classes::Computed(lighting, ScreenSpaceReflectionsProperty());

			TagDeclaredProperties(service, core::Name("Behavior"));
			TagDeclaredProperties(workspace, core::Name("World"));
			TagDeclaredProperties(player, core::Name("Player"));
			TagDeclaredProperties(team, core::Name("Player"));
			TagDeclaredProperties(chatChannel, core::Name("Player"));
			TagDeclaredProperties(chatMember, core::Name("Player"));
			TagDeclaredProperties(terrain, core::Name("Terrain"));
			TagDeclaredProperties(players, core::Name("Player"));
			TagDeclaredProperties(starterPlayer, core::Name("Player"));
			TagDeclaredProperties(lighting, core::Name("Lighting"));
			TagDeclaredProperties(soundService, core::Name("Audio"));
			TagProperty(player, "Character", "Character");
			for (const std::string_view property : {"PlayerGui", "PlayerScripts", "Backpack", "StarterGear"})
				TagProperty(player, property, "Identity");
			for (const std::string_view property :
				 {"DisplayName", "UserId", "Team", "RespawnTime", "LocalSimulatedNetworkLatency"})
				TagProperty(player, property, "Player");
			for (const std::string_view property :
				 {"MaxPlayers", "RespawnTime", "CharacterAutoLoads", "LocalPlayer", "NumPlayers"})
				TagProperty(players, property, "Player");
			for (const std::string_view property :
				 {"Seed",
				  "Generator",
				  "Enabled",
				  "ChunkExtent",
				  "VerticalExtent",
				  "ViewDistance",
				  "ChunkResolution"})
				TagProperty(terrain, property, property == "Enabled" ? "Behavior" : "Terrain");
			for (const std::string_view property :
				 {"Ambient", "OutdoorAmbient", "Brightness", "ClockTime", "GeographicLatitude"})
				TagProperty(lighting, property, "Lighting");
			for (const std::string_view property :
				 {"RenderFeatureEnableMask",
				  "RenderFeatureDisableMask",
				  "PostProcessShader",
				  "AmbientOcclusionQuality",
				  "ScreenSpaceReflections",
				  "RenderingProfile"})
				TagProperty(lighting, property, "Rendering");
			RegisterRenderingFallbackProperty(lighting);
			RegisterRaytraceLightingProperties(lighting);
			RegisterUpscaleLightingProperties(lighting);
			RegisterSunProperties(lighting);
			RegisterBouncedLightProperties(lighting);
			for (const std::string_view property :
				 {"CurrentCamera", "SurfaceBounces", "MaxSurfaces", "Terrain", "RainExposureExtent"})
				TagProperty(workspace, property, property == "CurrentCamera" ? "Camera" : "Rendering");

			RegisterLocalizationProperties(player);
			RegisterSurfaceMaskProperties(Classes::Find(core::Name("BasePart")), terrain, workspace);
			RegisterStreamingClasses(Classes::Find(core::Name("WorldStreamingService")));
			RegisterVehicleClasses();
			RegisterSeatClass();
			RegisterRagdollClasses();
			RegisterGravityControllerClass();
			RegisterGpuBodyFieldClass();
			RegisterTimeVolumeClasses();

			Classes::Document(service, SERVICE_PROPERTY_DOCS);
			Classes::Document(workspace, WORKSPACE_PROPERTY_DOCS);
			Classes::Document(terrain, TERRAIN_PROPERTY_DOCS);
			Classes::Document(players, PLAYERS_PROPERTY_DOCS);
			Classes::Document(player, PLAYER_PROPERTY_DOCS);
			Classes::Document(player, CAMERA_SETTINGS_PROPERTY_DOCS);
			Classes::Document(starterPlayer, CAMERA_SETTINGS_PROPERTY_DOCS);
			Classes::Document(starterPlayer, STARTER_PLAYER_PROPERTY_DOCS);
			Classes::Document(team, TEAM_PROPERTY_DOCS);
			Classes::Document(chatChannel, CHAT_CHANNEL_PROPERTY_DOCS);
			Classes::Document(chatMember, CHAT_MEMBER_PROPERTY_DOCS);
			Classes::Document(lighting, LIGHTING_PROPERTY_DOCS);
			Classes::Document(soundService, SOUND_SERVICE_PROPERTY_DOCS);
			// Appended to keep existing class ids.
			RegisterTerrainClasses(instance, terrain);

			return service;
		}
	}

	ecs::ClassId ServiceClass() {
		static const ClassId service = RegisterServiceTree();
		return service;
	}

	namespace {
		// What the tree looked like when a service lookup was answered. Roots,
		// sibling order and classes move only through `Hierarchy` and
		// `InstanceClass` rows: a create, destroy, reparent or snapshot write
		// advances one of their mutation epochs, and a load or apply changes the
		// store's identity. A relocation that leaves both columns alone (a
		// component added elsewhere) keeps the answer. A `ServiceOf` answer
		// depends only on the roots of its class, so it carries the store's
		// `RootRevision` instead of the column epochs when the store has one:
		// a part made and parented under `Workspace` keeps it.
		struct TreeStamp {
			uint64_t Store = 0;
			uint64_t Parents = 0;
			uint64_t Classes = 0;
			uint64_t ClassRevision = 0;
			uint64_t Roots = 0;

			bool operator==(const TreeStamp &) const = default;
		};

		// One remembered `ServiceOf` (Parent null) or `ServiceUnder` answer.
		struct ServiceLookup {
			TreeStamp Stamp;
			uint64_t Parent = 0;
			uint32_t Class = ClassId::INVALID;
			Entity Found;
		};

		// Direct mapped per thread; a collision recomputes. Physics asks for
		// the workspace several times a tick, and a studio runs an edit and a
		// play world side by side, so a few slots cover every caller.
		constexpr size_t SERVICE_LOOKUP_SLOTS = 32;
		thread_local std::array<ServiceLookup, SERVICE_LOOKUP_SLOTS> serviceLookups{};

		// The stamp for `store` now, or nullopt when a mutable pointer to
		// either column has escaped and a write may have gone unrecorded.
		// `parent` null asks for the roots of `klass` only.
		std::optional<TreeStamp> StampOf(const Store &store, Entity parent, ClassId klass) {
			if (parent == NULL_ENTITY) {
				if (const uint64_t roots = store.RootRevision(klass); roots != 0)
					return TreeStamp{store.Identity(), 0, 0, Classes::Revision(), roots};
			}
			const ecs::ComponentId parents = ecs::Components::Of<ecs::Hierarchy>();
			const ecs::ComponentId classes = ecs::Components::Of<ecs::InstanceClass>();
			if (store.ComponentMutationEscaped(parents) || store.ComponentMutationEscaped(classes))
				return std::nullopt;
			return TreeStamp{
				store.Identity(),
				store.ComponentMutationVersion(parents),
				store.ComponentMutationVersion(classes),
				Classes::Revision(),
			};
		}

		ServiceLookup &SlotFor(const TreeStamp &stamp, Entity parent, ClassId klass) {
			uint64_t key = stamp.Store * 0x9E3779B97F4A7C15ull;
			key ^= parent.Id + 0x7F4A7C159E3779B9ull + (key << 6) + (key >> 2);
			key ^= klass.Index + 0x9E3779B97F4A7C15ull + (key << 6) + (key >> 2);
			return serviceLookups[key % SERVICE_LOOKUP_SLOTS];
		}

		// Runs `find` unless this thread already answered the same question
		// while the tree stood still.
		template <class Find>
		Entity Remembered(const Store &store, Entity parent, ClassId klass, Find &&find) {
			const std::optional<TreeStamp> stamp = StampOf(store, parent, klass);
			if (!stamp) return find();
			ServiceLookup &slot = SlotFor(*stamp, parent, klass);
			if (slot.Stamp == *stamp && slot.Parent == parent.Id && slot.Class == klass.Index)
				return slot.Found;
			const Entity found = find();
			slot = {*stamp, parent.Id, klass.Index, found};
			return found;
		}
	}

	Entity ServiceOf(const Store &store, ecs::ClassId klass) {
		if (!klass.IsValid()) {
			return NULL_ENTITY;
		}

		return Remembered(store, NULL_ENTITY, klass, [&] {
			ENGINE_HEAP_SCOPE("scene service lookup");
			Entity found = NULL_ENTITY;
			// This lookup has no mutating callback. Scan the hierarchy directly and
			// retain EachRoot's smallest-id tie-break without collecting its snapshot.
			auto &mutableStore = const_cast<Store &>(store);
			mutableStore.Each<const ecs::Hierarchy>([&](Entity root, const ecs::Hierarchy &node) {
				if (node.Parent == NULL_ENTITY && store.IsA(root, klass) &&
					(found == NULL_ENTITY || root.Id < found.Id))
					found = root;
			});
			return found;
		});
	}

	Entity ServiceUnder(const Store &store, Entity parent, ecs::ClassId klass) {
		if (parent == NULL_ENTITY || !klass.IsValid()) {
			return NULL_ENTITY;
		}
		return Remembered(store, parent, klass, [&] { return store.FindFirstChildWhichIsA(parent, klass); });
	}

	Entity WorkspaceOf(const Store &store) {
		return ServiceOf(store, Classes::Find(core::Name("Workspace")));
	}

	Entity PlayersOf(const Store &store) {
		return ServiceOf(store, Classes::Find(core::Name("Players")));
	}

	Entity StarterPlayerOf(const Store &store) {
		return ServiceOf(store, Classes::Find(core::Name("StarterPlayer")));
	}

	std::optional<LightingServiceComponent> LightingShownOn(const Store &store, Entity lighting) {
		const auto *row = store.Get<LightingServiceComponent>(lighting);
		if (row == nullptr) return std::nullopt;
		if (store.Resource<LocalLighting>() == nullptr) return *row;
		LightingServiceComponent shown = LocalLightingOn(store, *row).Value;
		shown.RenderFeatures = row->RenderFeatures;
		return shown;
	}

	core::Name RenderingProfileOf(const Store &store) {
		static const core::Name LIGHTING("Lighting");
		return ProfileOn(store, ServiceOf(store, Classes::Find(LIGHTING)));
	}

	Entity SoundServiceOf(const Store &store) {
		static const core::Name SOUND_SERVICE("SoundService");
		return ServiceOf(store, Classes::Find(SOUND_SERVICE));
	}

	bool InReplicatedFirst(const Store &store, Entity instance) {
		return InReplicatedFirst(store, instance, Classes::Find(core::Name("ReplicatedFirst")));
	}

	bool InReplicatedFirst(const Store &store, Entity instance, ecs::ClassId replicatedFirst) {
		if (!replicatedFirst.IsValid()) {
			return false;
		}

		// **Up the chain rather than down from the service**, which is
		// `ScopeOfInstance`'s walk and its argument: containment is the fact,
		// and a flag copied onto every descendant would be the one that went
		// stale on a reparent. A caller asking about many entities can resolve
		// the class once and use this overload; the answer still comes from the
		// current tree.
		//
		// Bounded by the walk itself: `SetParent` refuses a cycle, so every
		// chain ends.
		for (Entity at = instance; at != NULL_ENTITY; at = store.ParentOf(at)) {
			if (store.IsA(at, replicatedFirst)) {
				return true;
			}
		}
		return false;
	}

	bool ArrivesFirst(const Store &store, Entity instance) {
		const ClassId guiService = Classes::Find(core::Name("GuiService"));
		return store.Has<ServiceComponent>(instance) || store.IsA(instance, PlayerClass()) ||
			   (guiService.IsValid() && store.ClassOf(instance) == guiService) ||
			   InReplicatedFirst(store, instance);
	}

	ServiceScope ScopeOfInstance(const Store &store, Entity instance) {
		// **Up to the root, and the *root* is what carries the scope.** A
		// service is always a root - `InstallServices` parents eleven of them to
		// nothing and `StarterPlayerScripts` to `StarterPlayer` - so walking to
		// the top and reading there is the same answer as reading the nearest
		// service on the way, with one lookup instead of one per level.
		//
		// **Bounded by the walk itself.** A cycle in the tree is not
		// representable: `SetParent` refuses one, so every chain ends.
		Entity at = instance;
		while (at != NULL_ENTITY) {
			const Entity above = store.ParentOf(at);
			if (above == NULL_ENTITY) {
				break;
			}
			at = above;
		}

		if (at == NULL_ENTITY) {
			return ServiceScope::Shared;
		}

		const ServiceComponent *service = store.Get<ServiceComponent>(at);

		// **Shared for a root that is not a service**, which is an orphan a
		// script made and has not parented yet. See the declaration for why
		// that is the safe answer rather than the cautious one.
		return service != nullptr ? service->Scope : ServiceScope::Shared;
	}

	namespace {
		// `GuiService` is last, which `ServiceVisibleToClients` relies on.
		using VisibleServiceClasses = std::array<ClassId, 16>;

		VisibleServiceClasses ClientVisibleServiceClasses() {
			return {
				Classes::Find(core::Name("Workspace")),
				Classes::Find(core::Name("Lighting")),
				Classes::Find(core::Name("ReplicatedFirst")),
				Classes::Find(core::Name("ReplicatedStorage")),
				Classes::Find(core::Name("StarterGui")),
				Classes::Find(core::Name("StarterPack")),
				Classes::Find(core::Name("Players")),
				Classes::Find(core::Name("Teams")),
				Classes::Find(core::Name("ChatService")),
				Classes::Find(core::Name("LocalizationService")),
				Classes::Find(core::Name("WorldStreamingService")),
				Classes::Find(core::Name("SoundService")),
				// Roblox replicates it, and its `CharacterController` is the module
				// a predicting client binds.
				Classes::Find(core::Name("StarterPlayer")),
				Classes::Find(core::Name("StarterPlayerScripts")),
				Classes::Find(core::Name("StarterCharacterScripts")),
				Classes::Find(core::Name("GuiService")),
			};
		}

		bool
		ServiceVisibleToClients(const Store &store, Entity service, const VisibleServiceClasses &allowed) {
			if (std::find(allowed.begin(), allowed.end(), store.ClassOf(service)) == allowed.end())
				return false;

			const ServiceComponent *component = store.Get<ServiceComponent>(service);
			if (component == nullptr && allowed.back().IsValid() &&
				store.ClassOf(service) == allowed.back() && store.ParentOf(service) == NULL_ENTITY)
				return true;
			return component != nullptr && component->Scope != ServiceScope::Server;
		}

		Entity PrivatePlayerOwningWithClass(const Store &store, Entity instance, ClassId player) {
			if (!player.IsValid()) return NULL_ENTITY;

			Entity at = instance;
			while (at != NULL_ENTITY) {
				const Entity parent = store.ParentOf(at);
				if (parent != NULL_ENTITY && store.IsA(parent, player)) {
					const core::Name name = store.InstanceNameOf(at);
					if (name == core::Name(PLAYER_GUI_NAME) || name == core::Name(PLAYER_SCRIPTS_NAME) ||
						name == core::Name(BACKPACK_NAME) || name == core::Name(STARTER_GEAR_NAME)) {
						return parent;
					}
				}
				at = parent;
			}
			return NULL_ENTITY;
		}
	}

	namespace {
		// Whether `instance` may replicate by where it is, given the same
		// answer for its parent. The location half of `ecs::Replicate`.
		bool ReplicatedLocation(
			const Store &store,
			Entity instance,
			Entity parent,
			bool parentReplicated,
			const VisibleServiceClasses &allowed
		) {
			const ClassId klass = store.ClassOf(instance);
			const ecs::ClassInfo &described = Classes::Describe(klass);
			if (store.Has<ecs::ClientLocal>(instance) || described.RuntimeLocal) return false;
			// A server `Script` and what it holds stay with the authority.
			if (described.AuthorityOnly) return false;
			if (store.Get<ServiceComponent>(instance) != nullptr)
				return ServiceVisibleToClients(store, instance, allowed);
			// Replicas own their cameras, so the authority's camera stays here.
			if (klass == WorldCameraClass()) return false;
			const ClassId guiService = allowed.back();
			// GUI owns this service at the same layer as scene, so it cannot
			// carry scene's service component. Only the service root is
			// visible; its children are not.
			if (parent == NULL_ENTITY) return guiService.IsValid() && klass == guiService;
			if (guiService.IsValid() && store.ClassOf(parent) == guiService &&
				store.ParentOf(parent) == NULL_ENTITY)
				return false;
			return parentReplicated;
		}

		// What the instances above a row say to it, worked out once for each parent.
		// The rows of a table that stand beside each other mostly share theirs, so a
		// walk over the columns hardly ever leaves them.
		//
		// `Down(instance, above)` turns what is said to an instance into what it says
		// to its own children. `Answer{}` is what a root is told.
		template <class Answer, class Down> class FromAbove {
		  public:
			FromAbove(const Store &store, Down down) : Tree(store), Pass(std::move(down)) {}

			const Answer &Under(Entity parent) {
				if (parent == Last) return Said;
				Last = parent;
				Path.clear();
				Entity at = parent;
				auto known = Answers.end();
				while (at != NULL_ENTITY && (known = Answers.find(at.Id)) == Answers.end()) {
					Path.push_back(at);
					at = Tree.ParentOf(at);
				}
				Said = at == NULL_ENTITY ? Answer{} : known->second;
				for (size_t left = Path.size(); left > 0; left--) {
					Said = Pass(Path[left - 1], Said);
					Answers.emplace(Path[left - 1].Id, Said);
				}
				return Said;
			}

		  private:
			const Store &Tree;
			Down Pass;
			std::unordered_map<uint64_t, Answer> Answers;
			std::vector<Entity> Path;
			Entity Last = NULL_ENTITY;
			Answer Said{};
		};

		// Whether an instance carries `Replicate` and every `Replicate` on
		// its way to the root says yes.
		bool ReplicatesWithAncestors(const Store &store, Entity instance) {
			const ecs::Replicate *own = store.Get<ecs::Replicate>(instance);
			if (own == nullptr || !own->Replicates) return false;
			for (Entity at = store.ParentOf(instance); at != NULL_ENTITY; at = store.ParentOf(at)) {
				const ecs::Replicate *row = store.Get<ecs::Replicate>(at);
				if (row != nullptr && !row->Replicates) return false;
			}
			return true;
		}
	}

	size_t SyncReplicate(Store &store) {
		ENGINE_PROFILE_CAT("scene.SyncReplicate", core::ProfileCategory::ECS);

		// The walk reads parents (a reparent writes `Hierarchy`), which rows
		// carry `Hierarchy`, `InstanceClass`, `ClientLocal` and
		// `WithholdDescendants`, the values of `Replicate` and `ServiceComponent`,
		// and the class table's locality flags. A store where none of those moved
		// since its last walk has nothing to sync. Physics moving bodies between
		// tables (sleep, contact tags) does not count. Remembered per thread and
		// per store; a miss only costs a walk.
		static thread_local std::unordered_map<uint64_t, std::array<uint64_t, 7>> walked;
		const std::array<ecs::ComponentId, 6> read{
			ecs::Components::Of<ecs::Hierarchy>(),
			ecs::Components::Of<ecs::InstanceClass>(),
			ecs::Components::Of<ecs::ClientLocal>(),
			ecs::Components::Of<ecs::WithholdDescendants>(),
			ecs::Components::Of<ecs::Replicate>(),
			ecs::Components::Of<ServiceComponent>(),
		};
		bool trusted = true;
		for (const ecs::ComponentId id : read)
			trusted = trusted && !store.ComponentMutationEscaped(id);
		const auto current = [&] {
			std::array<uint64_t, 7> key{Classes::Revision()};
			for (size_t at = 0; at < read.size(); at++)
				key[at + 1] = store.ComponentMutationVersion(read[at]);
			return key;
		};
		if (trusted) {
			const auto found = walked.find(store.Identity());
			if (found != walked.end() && found->second == current()) return 0;
		}

		const auto allowed = ClientVisibleServiceClasses();

		// Whether what is under an instance may replicate. A withheld subtree is placed
		// like one outside every service, so its rows go and replication forgets it for
		// every client.
		const ClassId guiService = allowed.back();
		FromAbove<bool, std::function<bool(Entity, bool)>> shown(store, [&](Entity at, bool above) {
			const Entity parent = store.ParentOf(at);
			if (parent == NULL_ENTITY && guiService.IsValid() && store.ClassOf(at) == guiService)
				return false;
			return ReplicatedLocation(store, at, parent, above, allowed) &&
				   !store.Has<ecs::WithholdDescendants>(at);
		});

		// `ReplicatedLocation` for the rows of most tables, which only their class and
		// their parent decide.
		const ClassId camera = WorldCameraClass();
		std::optional<ClassId> asked;
		bool allows = false;
		const auto placed = [&](const ecs::Hierarchy &node, ClassId klass) {
			if (klass != asked) {
				const ecs::ClassInfo &described = Classes::Describe(klass);
				allows = !described.RuntimeLocal && !described.AuthorityOnly && klass != camera;
				asked = klass;
			}
			if (!allows) return false;
			if (node.Parent == NULL_ENTITY) return guiService.IsValid() && klass == guiService;
			return shown.Under(node.Parent);
		};

		std::vector<Entity> attach;
		std::vector<Entity> detach;
		store.Query<const ecs::Hierarchy, const ecs::InstanceClass>()
			.Without<ecs::Replicate, ecs::ClientLocal, ServiceComponent>()
			.Each([&](Entity at, const ecs::Hierarchy &node, const ecs::InstanceClass &klass) {
				if (placed(node, klass.Class)) attach.push_back(at);
			});
		// An author's false is kept wherever the instance goes.
		store.Query<const ecs::Hierarchy, const ecs::InstanceClass, const ecs::Replicate>()
			.Without<ecs::ClientLocal, ServiceComponent>()
			.Each([&](Entity at,
					  const ecs::Hierarchy &node,
					  const ecs::InstanceClass &klass,
					  const ecs::Replicate &row) {
				if (row.Replicates && !placed(node, klass.Class)) detach.push_back(at);
			});
		const auto alone = [&](Entity at, const ecs::Hierarchy &node) {
			const bool above = shown.Under(node.Parent);
			const bool replicated = ReplicatedLocation(store, at, node.Parent, above, allowed);
			const ecs::Replicate *row = store.Get<ecs::Replicate>(at);
			if (replicated && row == nullptr)
				attach.push_back(at);
			else if (!replicated && row != nullptr && row->Replicates)
				detach.push_back(at);
		};
		store.Query<const ecs::Hierarchy>().With<ServiceComponent>().Each(alone);
		store.Query<const ecs::Hierarchy>().With<ecs::ClientLocal>().Without<ServiceComponent>().Each(alone);
		// Where a row stands in its table hangs on what happened to the scene, and the
		// order of these moves shows in every walk after them.
		std::ranges::sort(attach, {}, &Entity::Id);
		std::ranges::sort(detach, {}, &Entity::Id);
		ENGINE_DELTA_ROWS(
			"scene.replicate.sync", store.CountMatching<ecs::Hierarchy>(), attach.size() + detach.size()
		);

		// Structural changes after the walk, never during it.
		for (const Entity entity : attach)
			store.Set(entity, ecs::Replicate{});
		for (const Entity entity : detach)
			store.Remove<ecs::Replicate>(entity);
		if (trusted) {
			// A store seen once and gone is a few bytes; the table is cleared
			// rather than allowed to grow without bound.
			if (walked.size() > 256) walked.clear();
			walked[store.Identity()] = current();
		}
		return attach.size() + detach.size();
	}

	bool VisibleToClients(const Store &store, Entity instance) {
		return store.Alive(instance) && ReplicatesWithAncestors(store, instance);
	}

	void SelectVisibleToPlayer(
		const Store &store, Entity player, std::span<const Entity> instances, std::span<uint8_t> accepted
	) {
		if (instances.size() != accepted.size()) {
			std::fill(accepted.begin(), accepted.end(), uint8_t{0});
			return;
		}
		if (instances.empty()) return;

		const ClassId playerClass = Classes::Find(core::Name("Player"));
		const core::Name privateNames[] = {
			core::Name(PLAYER_GUI_NAME),
			core::Name(PLAYER_SCRIPTS_NAME),
			core::Name(BACKPACK_NAME),
			core::Name(STARTER_GEAR_NAME),
		};

		// Each answer is the entity's own rows combined with its parent's
		// answer, so one pass resolves every shared ancestor once instead of
		// walking it again for each descendant. `Withheld` is a `Replicate`
		// saying no at or above the row; `Owner` is the player whose private
		// container it is under.
		struct Chain {
			bool Withheld = false;
			Entity Owner;
		};
		std::unordered_map<uint64_t, Chain> chains;
		chains.reserve(instances.size());
		std::vector<Entity> climb;
		const auto chainOf = [&](Entity start) -> Chain {
			if (start == NULL_ENTITY) return {};
			climb.clear();
			for (Entity at = start; at != NULL_ENTITY && !chains.contains(at.Id); at = store.ParentOf(at))
				climb.push_back(at);
			for (auto entry = climb.rbegin(); entry != climb.rend(); ++entry) {
				const Entity at = *entry;
				const Entity parent = store.ParentOf(at);
				const Chain above = parent == NULL_ENTITY ? Chain{} : chains.at(parent.Id);
				Chain chain;
				const ecs::Replicate *row = store.Get<ecs::Replicate>(at);
				chain.Withheld = above.Withheld || (row != nullptr && !row->Replicates);
				chain.Owner = above.Owner;
				if (playerClass.IsValid() && parent != NULL_ENTITY && store.IsA(parent, playerClass)) {
					const core::Name name = store.InstanceNameOf(at);
					if (std::ranges::find(privateNames, name) != std::end(privateNames)) chain.Owner = parent;
				}
				chains.emplace(at.Id, chain);
			}
			return chains.at(start.Id);
		};

		for (size_t index = 0; index < instances.size(); ++index) {
			const Entity instance = instances[index];
			accepted[index] = 0;
			if (!store.Alive(instance) || !store.Has<ecs::Replicate>(instance)) continue;
			const Chain own = chainOf(instance);
			if (own.Withheld) continue;
			accepted[index] = own.Owner == NULL_ENTITY || own.Owner == player;
		}
	}

	namespace {
		// Every input `SelectVisibleToPlayer` reads, folded. Zero when one of
		// them is unobserved, which disables the cache rather than freezing it.
		uint64_t ClientVisibilityStamp(const Store &store) {
			uint64_t stamp = 0;
			bool observed = true;
			const auto fold = [&]<typename T>(std::type_identity<T>) {
				observed = observed && store.Observed<T>();
				stamp = MixSignature(stamp, store.ComponentChangeVersion<T>());
				stamp = MixSignature(stamp, store.ComponentMembershipVersion<T>());
			};
			fold(std::type_identity<ecs::Hierarchy>{});
			fold(std::type_identity<ecs::InstanceClass>{});
			fold(std::type_identity<ecs::InstanceName>{});
			fold(std::type_identity<ecs::Replicate>{});
			return observed ? (stamp == 0 ? 1 : stamp) : 0;
		}
	}

	void ClientVisibilityCache::Observe(Store &store) {
		store.Observe<ecs::Hierarchy>();
		store.Observe<ecs::InstanceClass>();
		store.Observe<ecs::InstanceName>();
		store.Observe<ecs::Replicate>();
	}

	namespace {
		std::array<uint64_t, 3> VisibilityRowVersions(const Store &store) {
			return {
				store.ComponentChangeVersion<ecs::Hierarchy>(),
				store.ComponentChangeVersion<ecs::InstanceClass>(),
				store.ComponentChangeVersion<ecs::InstanceName>(),
			};
		}
		// An instance's own `Replicate` as one byte: none, replicates, or withheld.
		uint8_t ReplicateRow(const Store &store, Entity instance) {
			const ecs::Replicate *row = store.Get<ecs::Replicate>(instance);
			return row == nullptr ? 0 : (row->Replicates ? 1 : 2);
		}

		std::array<uint64_t, 2> VisibilityListVersions(const Store &store) {
			return {
				store.ComponentChangeVersion<ecs::Replicate>(),
				store.ComponentMembershipVersion<ecs::Replicate>(),
			};
		}
	}

	void ClientVisibilityCache::Select(
		const Store &store, Entity player, std::span<const Entity> instances, std::span<uint8_t> accepted
	) {
		const uint64_t stamp = ClientVisibilityStamp(store);
		const bool same = stamp != 0 && Valid && Source == store.Identity() && player == Player &&
						  accepted.size() == instances.size();
		LastReused = same && stamp == Stamp && Instances.size() == instances.size() &&
					 std::equal(instances.begin(), instances.end(), Instances.begin());
		if (LastReused) {
			std::copy(Accepted.begin(), Accepted.end(), accepted.begin());
			return;
		}

		const auto rowVersions = VisibilityRowVersions(store);
		const auto listVersions = VisibilityListVersions(store);
		const auto byId = [](Entity left, Entity right) { return left.Id < right.Id; };
		// In place only when every write since the last answer is still in the
		// change lists (no clear dropped one).
		bool incremental = same && store.ComponentClearedChangeVersion<ecs::Hierarchy>() <= RowVersions[0] &&
						   store.ComponentClearedChangeVersion<ecs::InstanceClass>() <= RowVersions[1] &&
						   store.ComponentClearedChangeVersion<ecs::InstanceName>() <= RowVersions[2] &&
						   store.ComponentClearedChangeVersion<ecs::Replicate>() <= ListVersions[0];
		static thread_local std::vector<Entity> written;
		static thread_local std::vector<Entity> roots;
		if (incremental) {
			written.clear();
			roots.clear();
			for (const auto changed :
				 {store.ChangedEntitiesOf<ecs::Hierarchy>(),
				  store.ChangedEntitiesOf<ecs::InstanceClass>(),
				  store.ChangedEntitiesOf<ecs::InstanceName>(),
				  store.ChangedEntitiesOf<ecs::Replicate>()})
				written.insert(written.end(), changed.begin(), changed.end());
			// A row gained or lost a `Replicate` without a write: compare each
			// answered row's own `Replicate` with the one it was answered with.
			if (listVersions[1] != ListVersions[1]) {
				for (size_t at = 0; at < Instances.size(); at++)
					if (store.Alive(Instances[at]) && ReplicateRow(store, Instances[at]) != Rows[at])
						written.push_back(Instances[at]);
			}
			std::sort(written.begin(), written.end(), byId);
			written.erase(std::unique(written.begin(), written.end()), written.end());
			// A written row with children that changed its own parent, name,
			// class or `Replicate` may have changed the answer for its whole
			// subtree, whose rows were not written themselves. Adding a child
			// writes the parent too, so the write alone is not enough to say
			// the subtree moved. A row this cache never answered is a root
			// whenever it has children.
			const auto classes = store.ChangedEntitiesOf<ecs::InstanceClass>();
			for (const Entity entity : written) {
				if (!store.Alive(entity) || !store.HasChildren(entity)) continue;
				const auto found = std::lower_bound(Instances.begin(), Instances.end(), entity, byId);
				if (found == Instances.end() || *found != entity) {
					roots.push_back(entity);
					continue;
				}
				const size_t at = static_cast<size_t>(found - Instances.begin());
				if (store.ParentOf(entity) != Parents[at] || store.InstanceNameOf(entity) != Names[at] ||
					ReplicateRow(store, entity) != Rows[at] ||
					std::find(classes.begin(), classes.end(), entity) != classes.end())
					roots.push_back(entity);
			}
			for (const Entity root : roots)
				store.EachDescendant(root, [](Entity below) { written.push_back(below); });
			if (!roots.empty()) {
				std::sort(written.begin(), written.end(), byId);
				written.erase(std::unique(written.begin(), written.end()), written.end());
			}
		}

		static thread_local std::vector<Entity> parents;
		static thread_local std::vector<core::Name> names;
		static thread_local std::vector<uint8_t> rows;
		parents.resize(instances.size());
		names.resize(instances.size());
		rows.resize(instances.size());
		const auto record = [&](size_t index) {
			const Entity instance = instances[index];
			const bool alive = store.Alive(instance);
			parents[index] = alive ? store.ParentOf(instance) : NULL_ENTITY;
			names[index] = alive ? store.InstanceNameOf(instance) : core::Name{};
			rows[index] = alive ? ReplicateRow(store, instance) : uint8_t{0};
		};
		if (incremental) {
			Recompute.clear();
			size_t previous = 0;
			for (size_t index = 0; index < instances.size(); index++) {
				const Entity instance = instances[index];
				while (previous < Instances.size() && Instances[previous].Id < instance.Id)
					previous++;
				const bool known = previous < Instances.size() && Instances[previous] == instance;
				if (known && !std::binary_search(written.begin(), written.end(), instance, byId)) {
					accepted[index] = Accepted[previous];
					parents[index] = Parents[previous];
					names[index] = Names[previous];
					rows[index] = Rows[previous];
				} else {
					Recompute.push_back(instance);
					record(index);
				}
			}
			Recomputed.assign(Recompute.size(), 0);
			SelectVisibleToPlayer(store, player, Recompute, Recomputed);
			size_t next = 0;
			for (size_t index = 0; index < instances.size() && next < Recompute.size(); index++)
				if (instances[index] == Recompute[next]) accepted[index] = Recomputed[next++];
		} else {
			SelectVisibleToPlayer(store, player, instances, accepted);
			for (size_t index = 0; index < instances.size(); index++)
				record(index);
		}

		Valid = stamp != 0 && accepted.size() == instances.size();
		if (!Valid) return;
		Stamp = stamp;
		Source = store.Identity();
		Player = player;
		RowVersions = rowVersions;
		ListVersions = listVersions;
		Instances.assign(instances.begin(), instances.end());
		Accepted.assign(accepted.begin(), accepted.end());
		Parents.assign(parents.begin(), parents.end());
		Names.assign(names.begin(), names.end());
		Rows.assign(rows.begin(), rows.end());
	}

	Entity PlayerOwning(const Store &store, Entity instance) {
		// **Stops at the first `Player` on the way up**, rather than walking to
		// the root and coming back down. A player's subtree is shallow - a
		// `PlayerGui` and what a script puts in it - and the answer for
		// everything else is found by reaching a root that is not a player,
		// which is the ordinary case and costs the same walk either way.
		static const core::Name PLAYER("Player");
		const ClassId player = Classes::Find(PLAYER);
		if (!player.IsValid()) {
			return NULL_ENTITY;
		}

		Entity at = instance;
		while (at != NULL_ENTITY) {
			if (store.IsA(at, player)) {
				return at;
			}
			at = store.ParentOf(at);
		}
		return NULL_ENTITY;
	}

	Entity PrivatePlayerOwning(const Store &store, Entity instance) {
		return PrivatePlayerOwningWithClass(store, instance, Classes::Find(core::Name("Player")));
	}

	namespace {
		// Whether the world holds entities that are no instance and stand in no tree.
		bool HasLooseEntities(Store &store) {
			return store.EntityCount() != store.CountMatching<ecs::Hierarchy>();
		}
	}

	void CollectClientVisibilityExceptions(Store &store, std::vector<ClientVisibilityException> &out) {
		out.clear();
		if (store.CountMatching<ServiceComponent>() == 0) return;

		// Current before it is read: what was reparented, created or retagged
		// since the last survey is placed by this, not by a stale row.
		(void)SyncReplicate(store);

		const std::array<core::Name, 4> containers{
			core::Name(PLAYER_GUI_NAME),
			core::Name(PLAYER_SCRIPTS_NAME),
			core::Name(BACKPACK_NAME),
			core::Name(STARTER_GEAR_NAME),
		};
		const ClassId player = PlayerClass();
		struct Above {
			// Somebody up there says it does not replicate.
			bool Withheld = false;
			bool UnderPlayer = false;
			// The nearest player, and the one whose private container this is in.
			Entity Owner{};
			Entity Private{};
		};
		const auto privateOwner = [&](Entity at, const Above &above) {
			const bool container =
				above.UnderPlayer &&
				std::ranges::find(containers, store.InstanceNameOf(at)) != containers.end();
			return container ? above.Owner : above.Private;
		};
		FromAbove<Above, std::function<Above(Entity, const Above &)>> tree(
			store, [&](Entity at, const Above &above) {
				const ecs::Replicate *row = store.Get<ecs::Replicate>(at);
				Above below;
				below.Withheld = above.Withheld || (row != nullptr && !row->Replicates);
				below.UnderPlayer = store.IsA(at, player);
				below.Owner = below.UnderPlayer ? at : above.Owner;
				below.Private = privateOwner(at, above);
				return below;
			}
		);
		store.Query<const ecs::Hierarchy>().Without<ecs::Replicate>().Each([&](Entity at,
																			   const ecs::Hierarchy &) {
			out.push_back({at.Id, ClientVisibilityExceptionKind::Hidden, {}});
		});
		store.Each<const ecs::Hierarchy, const ecs::Replicate>(
			[&](Entity at, const ecs::Hierarchy &node, const ecs::Replicate &row) {
				const Above &above = tree.Under(node.Parent);
				if (above.Withheld || !row.Replicates) {
					out.push_back({at.Id, ClientVisibilityExceptionKind::Hidden, {}});
				} else if (above.Owner != NULL_ENTITY && !store.IsA(at, player)) {
					const Entity owner = privateOwner(at, above);
					const auto kind = owner == NULL_ENTITY ? ClientVisibilityExceptionKind::RequirePlayer
														   : ClientVisibilityExceptionKind::OwnerOnly;
					out.push_back({at.Id, kind, owner});
				}
			}
		);
		// What is no instance replicates nowhere.
		if (HasLooseEntities(store))
			store.EachEntity([&](Entity entity) {
				if (!store.Has<ecs::Hierarchy>(entity))
					out.push_back({entity.Id, ClientVisibilityExceptionKind::Hidden, {}});
			});
		ENGINE_DELTA_ROWS("scene.visibility.collect", store.CountMatching<ecs::Hierarchy>(), out.size());
		std::sort(out.begin(), out.end(), [](const auto &left, const auto &right) {
			return left.EntityId < right.EntityId;
		});
	}

	namespace {
		ClientVisibilitySurvey::Key SurveyKey(Store &store, bool &escaped) {
			const ecs::ComponentId watched[] = {
				ecs::Components::Of<ecs::Hierarchy>(),
				ecs::Components::Of<ecs::InstanceClass>(),
				ecs::Components::Of<ecs::InstanceName>(),
				ecs::Components::Of<ecs::Replicate>(),
				ecs::Components::Of<ServiceComponent>(),
				ecs::Components::Of<ecs::ClientLocal>(),
				ecs::Components::Of<ecs::WithholdDescendants>(),
			};
			escaped = false;
			for (const ecs::ComponentId id : watched)
				escaped = escaped || store.ComponentMutationEscaped(id);
			return {
				.Identity = store.Identity(),
				.Loose = HasLooseEntities(store) ? store.LayoutRevision() : 0,
				.Parents = store.ComponentMutationVersion(watched[0]),
				.Classes = store.ComponentMutationVersion(watched[1]),
				.Names = store.ComponentMutationVersion(watched[2]),
				.Replicates = store.ComponentMutationVersion(watched[3]),
				.Services = store.ComponentMutationVersion(watched[4]),
				.Local = store.ComponentMutationVersion(watched[5]),
				.Withheld = store.ComponentMutationVersion(watched[6]),
				.ClassRevision = Classes::Revision(),
			};
		}
	}

	bool RefreshClientVisibility(Store &store, ClientVisibilitySurvey &survey) {
		bool escaped = false;
		const ClientVisibilitySurvey::Key before = SurveyKey(store, escaped);
		if (!escaped && survey.Valid && survey.Taken == before) return false;

		CollectClientVisibilityExceptions(store, survey.Exceptions);
		survey.Collections++;
		// Taken after the collection, because `SyncReplicate` inside it moves
		// the layout and the `Replicate` rows itself.
		survey.Taken = SurveyKey(store, escaped);
		survey.Valid = !escaped;
		return true;
	}

	ecs::ClassId PlayerClass() {
		ServiceClass();
		return Classes::Find(core::Name("Player"));
	}

	size_t CloneChildrenInto(Store &store, Entity source, Entity destination) {
		if (source == NULL_ENTITY || destination == NULL_ENTITY) {
			return 0;
		}

		std::vector<Entity> sources;
		store.EachChild(source, [&](Entity child) { sources.push_back(child); });

		size_t cloned = 0;
		for (const Entity child : sources) {
			const Entity copy = store.CloneInstance(child);
			if (copy == NULL_ENTITY) {
				continue;
			}
			store.SetParent(copy, destination);
			cloned++;
		}
		return cloned;
	}

	size_t ClearChildren(Store &store, Entity container) {
		if (container == NULL_ENTITY) {
			return 0;
		}

		std::vector<Entity> going;
		store.EachChild(container, [&](Entity child) { going.push_back(child); });

		for (const Entity child : going) {
			store.DestroyInstance(child);
		}
		return going.size();
	}

	size_t PlayerCount(const Store &store) {
		const Entity players = PlayersOf(store);
		if (players == NULL_ENTITY) {
			return 0;
		}

		const ecs::ClassId player = Classes::Find(core::Name("Player"));
		size_t counted = 0;
		store.EachChild(players, [&](Entity child) { counted += store.IsA(child, player) ? 1u : 0u; });
		return counted;
	}

	Entity PlayerByUserId(const Store &store, int64_t userId) {
		const Entity players = PlayersOf(store);
		if (players == NULL_ENTITY) {
			return NULL_ENTITY;
		}

		Entity found = NULL_ENTITY;
		store.EachChild(players, [&](Entity child) {
			if (found != NULL_ENTITY) {
				return;
			}
			const PlayerIdentity *identity = store.Get<PlayerIdentity>(child);
			if (identity != nullptr && identity->UserId == userId) {
				found = child;
			}
		});
		return found;
	}

	namespace {
		// Whether a player of this world has a number. The copy a neighbouring
		// shard sent does not count: its person may be on the way here.
		bool HoldsUserId(const Store &store, Entity players, int64_t userId) {
			bool held = false;
			store.EachChild(players, [&](Entity child) {
				const PlayerIdentity *identity = store.Get<PlayerIdentity>(child);
				held = held || (identity != nullptr && identity->UserId == userId && IsHere(store, child));
			});
			return held;
		}
	}

	Entity AddPlayer(Store &store, std::string_view name, bool local, int64_t userId) {
		const Entity players = PlayersOf(store);
		if (players == NULL_ENTITY) {
			// **Refused rather than furnished on the way past.** A caller adding
			// a player to a world with no `Players` has skipped
			// `InstallServices`, and quietly creating the service here would
			// make that omission invisible until something else asked for it.
			//
			// **Four different reasons return `NULL_ENTITY` from this function**
			// and a caller cannot tell them apart, so each says which.
			ENGINE_WARN("cannot add player '{}': the world has no Players service", name);
			return NULL_ENTITY;
		}

		auto *settings = store.GetMutable<PlayersServiceComponent>(players);

		// **Refused when the world is full, which is what `MaxPlayers` means.**
		// A world from before that property existed has the component with its
		// default; a `Players` with none at all is one somebody built by hand,
		// and the honest answer for it is to admit rather than to invent a cap.
		if (settings != nullptr &&
			PlayerCount(store) >= static_cast<size_t>(std::max(0, settings->MaxPlayers))) {
			ENGINE_INFO("refused player '{}': the world is at its {} player cap", name, settings->MaxPlayers);
			return NULL_ENTITY;
		}

		const Entity player = store.CreateInstance(PlayerClass(), name);
		if (player == NULL_ENTITY) {
			ENGINE_WARN("cannot add player '{}': the store refused to create the instance", name);
			return NULL_ENTITY;
		}
		ENGINE_INFO("player '{}' joined as entity {}{}", name, player.Id, local ? " (local)" : "");

		store.SetParent(player, players);

		PlayerIdentity identity;
		identity.DisplayName = core::Name(name);
		identity.RespawnTime = settings != nullptr ? settings->RespawnTime : 5.0f;

		// **Zero means "take the next one", and the counter is on the world.**
		// That is the same in two runs of one recording, which a clock or a
		// random draw would not be.
		if (userId != 0 && HoldsUserId(store, players, userId)) {
			ENGINE_WARN("player '{}' is a guest: somebody here has user id {} already", name, userId);
			userId = 0;
		}
		if (userId != 0) {
			identity.UserId = userId;
		} else if (settings != nullptr) {
			identity.UserId = settings->NextUserId++;
			// Each shard counts for itself, in numbers no other one gives.
			if (const auto *shard = store.Resource<WorldShard>())
				identity.UserId += static_cast<int64_t>(shard->Shard) << 40;
		}
		store.Set(player, identity);

		// **The four containers, because everything under a player has to be
		// somewhere and every consumer finds them by these names.**
		// `gui::Layout` draws a `ScreenGui` only from `StarterGui` or from a
		// player's `PlayerGui` - Roblox's containment rule - so a player without
		// one is a viewer that can never be shown an interface, and the symptom
		// is a black overlay rather than an error. The other three are the gear
		// pipeline and the client's own scripts.
		//
		// Made here rather than by whoever adds the player, for
		// `InstallServices`' reason: a container every consumer has to remember
		// to create is one somebody will not, and the failure is silent.
		//
		// **Plain `Instance`s rather than classes of their own.** `scene` may
		// not link `gui` - the refusal runs both ways, and `gui/AGENTS.md`
		// states this side of it - and what every containment test reads is the
		// *name*. So the spelling is what matters, and `examples/tests/Scene.cpp`
		// pins `PlayerGui` against `gui::PLAYER_GUI` from the one place both are
		// linked.
		const ecs::ClassId container = Classes::Find(core::Name("Instance"));
		for (const std::string_view label :
			 {PLAYER_GUI_NAME, PLAYER_SCRIPTS_NAME, BACKPACK_NAME, STARTER_GEAR_NAME}) {
			const Entity child = store.CreateInstance(container, std::string(label));
			if (child != NULL_ENTITY) {
				store.SetParent(child, player);
			}
		}

		// **The two copies a join makes, and neither is made again.**
		// `StarterPlayerScripts` is the client's own code and `StarterPack` is
		// the gear a game starts somebody with; a respawn refills `Backpack`
		// from what this put in `StarterGear`, which is why a tool granted at
		// run time survives a death and one dropped straight into `Backpack`
		// does not. `Services.hpp` carries the whole sequence.
		const Entity starterPlayer = ServiceOf(store, Classes::Find(core::Name("StarterPlayer")));
		if (const auto *camera = store.Get<PlayerCameraSettings>(starterPlayer)) {
			store.Set(player, *camera);
		}
		CloneChildrenInto(
			store,
			ServiceUnder(store, starterPlayer, Classes::Find(core::Name("StarterPlayerScripts"))),
			store.FindFirstChild(player, PLAYER_SCRIPTS_NAME)
		);
		CloneChildrenInto(
			store,
			ServiceOf(store, Classes::Find(core::Name("StarterPack"))),
			store.FindFirstChild(player, STARTER_GEAR_NAME)
		);

		if (local) {
			// One per world, and the last marked wins. A resource rather than a
			// tag because there is one of it - `ecs/AGENTS.md`'s rule - and
			// because "who am I" is a question with one answer.
			store.SetResource(LocalPlayer{player});
		}
		JoinChatChannels(store, player);
		return player;
	}

	Entity InstallServices(Store &store) {
		ServiceClass();

		Entity workspace = NULL_ENTITY;

		for (const ServiceDesc &desc : SERVICES) {
			// **Found before created, which is the whole of the idempotence.**
			// A world read out of a game file already has these as ordinary
			// instances - they were saved like everything else - so creating
			// them unconditionally would give an author two Workspaces, one of
			// which holds their scene and one of which is empty.
			// **Found by class, never by name, and that was a real bug.** These
			// lookups were `FindFirstRoot(desc.Name)`, so a script that renamed
			// the `Workspace` made this find nothing and mint a *second* one
			// beside the scene - see `ServiceOf`. A class survives a rename by
			// construction.
			const ClassId klass = Classes::Find(core::Name(desc.Name));

			Entity parent = NULL_ENTITY;
			if (!desc.Parent.empty()) {
				parent = ServiceOf(store, Classes::Find(core::Name(desc.Parent)));
				if (parent == NULL_ENTITY) {
					// A whole service is skipped and every later lookup for it
					// answers nothing, a long way from here.
					ENGINE_WARN(
						"service '{}' skipped: its parent '{}' is not in this world", desc.Name, desc.Parent
					);
					continue;
				}
			}

			Entity existing =
				parent == NULL_ENTITY ? ServiceOf(store, klass) : ServiceUnder(store, parent, klass);

			if (existing == NULL_ENTITY) {
				existing = store.CreateInstance(klass, desc.Name);
				if (existing == NULL_ENTITY) {
					ENGINE_WARN("service '{}' could not be created; the class is not registered", desc.Name);
					continue;
				}
				ENGINE_DEBUG("service '{}' created", desc.Name);

				if (parent != NULL_ENTITY) {
					store.SetParent(existing, parent);
				}
			}

			if (const ServiceComponent *component = store.Get<ServiceComponent>(existing);
				component != nullptr) {
				// **`Fixture` finally refuses something.** The field has said
				// since v0.7 that an author may not delete or reparent a
				// service, and nothing read it - a script could `Destroy()`
				// `Lighting` and the editor could delete it with the Delete key,
				// which is rule 6 in its plainest form. `Store::Protect` is the
				// seam and this is its only filler.
				//
				// **Here rather than at creation**, so a world read out of a
				// game file is protected too: the loop above finds those rather
				// than making them, and protection that only applied to freshly
				// minted services would hold in a new game and not in a saved
				// one - which is the worst half to be missing.
				if (component->Fixture) {
					store.Protect(existing);
				}
			}

			if (desc.Name == "Workspace") {
				workspace = existing;
			}
		}

		// Terrain is a singleton content instance rather than a service. Keep it
		// directly under Workspace so both the tree and `Workspace.Terrain` name it.
		const ClassId terrainClass = Classes::Find(core::Name("Terrain"));
		if (workspace != NULL_ENTITY && terrainClass.IsValid()) {
			std::vector<Entity> terrains;
			std::vector<Entity> namedLegacyContent;
			// Read-only, so a const term: a mutable one marks the parent column
			// escaped for the store's lifetime, which turns off the locality
			// memo every script read relies on (`ecs::IsClientLocalInstance`).
			store.Each<const ecs::Hierarchy>([&](Entity entity, const ecs::Hierarchy &node) {
				if (store.IsA(entity, terrainClass)) {
					terrains.push_back(entity);
				} else if (node.Parent == workspace &&
						   store.InstanceNameOf(entity) == core::Name("Terrain")) {
					namedLegacyContent.push_back(entity);
				}
			});
			std::sort(terrains.begin(), terrains.end(), [](Entity left, Entity right) {
				return left.Id < right.Id;
			});

			bool createdTerrain = false;
			Entity terrain = terrains.empty() ? NULL_ENTITY : terrains.front();
			if (terrain == NULL_ENTITY) {
				terrain = store.CreateInstance(terrainClass, "Terrain");
				if (terrain != NULL_ENTITY) {
					store.SetParent(terrain, workspace);
					createdTerrain = true;
				} else {
					ENGINE_WARN("Terrain fixture could not be created");
				}
			}

			if (terrain != NULL_ENTITY) {
				if (store.ParentOf(terrain) != workspace) store.SetParent(terrain, workspace);
				if (store.InstanceNameOf(terrain) != core::Name("Terrain")) {
					store.SetInstanceName(terrain, "Terrain");
				}

				// Old terrain helpers used a Folder named Terrain. Nest that authored
				// container under the new singleton so it no longer shadows the class.
				for (const Entity legacy : namedLegacyContent) {
					if (!store.SetParent(legacy, terrain)) {
						store.SetInstanceName(legacy, "LegacyTerrain");
						ENGINE_WARN("legacy Terrain content could not be nested under the Terrain fixture");
					}
				}

				// Resolve duplicate imported singletons by the lowest entity id. Move
				// their children before deleting them so nested authored content survives.
				for (size_t index = 1; index < terrains.size(); ++index) {
					const Entity duplicate = terrains[index];
					std::vector<Entity> children;
					store.EachChild(duplicate, [&](Entity child) { children.push_back(child); });
					for (const Entity child : children)
						store.SetParent(child, terrain);
					ENGINE_WARN("duplicate Terrain fixture removed from Workspace");
					store.DestroyInstance(duplicate);
				}

				if (const Terrain *legacy = store.Resource<Terrain>(); legacy != nullptr) {
					if (createdTerrain || store.Get<Terrain>(terrain) == nullptr) {
						store.Set(terrain, *legacy);
					}
					store.RemoveResource<Terrain>();
				}

				store.Protect(terrain);
			}
		}

		(void)EnsureWorldCamera(store);
		InstallChatChannels(store);

		return workspace;
	}
}
