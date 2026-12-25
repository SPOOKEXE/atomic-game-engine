#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/LocalizationService.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/Teleport.hpp>
#include <engine/script/WebSockets.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <vector>

namespace engine::script {

	namespace {
		// Disabled: presence of a tag, spelled as a boolean.
		//
		// **Structural, exactly as `Anchored` is**, and for the same reason: a
		// disabled script is a row in another archetype, so the run loop never
		// visits one. A flag on the row would have to be loaded and branched on
		// for every script in the world, every tick, to answer a question that
		// changes once in a game's life.
		// The enum a script picks a language from, spelled once.
		const core::Name &LanguageEnum() {
			static const core::Name name("ScriptLanguage");
			return name;
		}

		// One container's path, as a property.
		//
		// **A template over the two, because they are the same property twice.**
		// Two hand-written copies of a getter and a setter is where the Luau one
		// and the JavaScript one eventually disagree about what an empty path
		// means.
		template <typename Container> ecs::PropertyDescriptor ContainerProperty(const char *name) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			// **`Name`, not `String`.** `Classes::TypeOf` maps a `core::Name`
			// field to `PropertyType::Name`, and every caller sizes its buffer
			// from the type - a descriptor claiming `String` is handed a
			// `std::string` and refused by the size check, silently, which is a
			// property that reads as absent everywhere: no panel row, and
			// nothing written to a game file.
			property.Type = ecs::PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Container>()});
			property.Writes = property.Reads;

			// **Not scriptable** - `LuaSourceContainer` carries the argument.
			property.Scriptable = false;
			property.DocumentSourcePath = true;

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Container *held = store.Get<Container>(instance);
				*static_cast<core::Name *>(out) = held != nullptr ? held->Path : core::Name{};
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				Container held;
				if (const Container *current = store.Get<Container>(instance); current != nullptr) {
					held = *current;
				}
				held.Path = *static_cast<const core::Name *>(value);
				store.Set(instance, held);
				return true;
			};
			return property;
		}

		// The program this instance actually runs.
		//
		// **Reads through the selector and writes through the extension**, which
		// is the pair that makes one field usable while there are two
		// containers: an author setting `Source = "thing.js"` means "run this
		// JavaScript", and `SetSourcePath` is the one place that decides which
		// container a path belongs in.
		ecs::PropertyDescriptor SourceProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Source");
			// **`Name`, not `String`.** `Classes::TypeOf` maps a `core::Name`
			// field to `PropertyType::Name`, and every caller sizes its buffer
			// from the type - a descriptor claiming `String` is handed a
			// `std::string` and refused by the size check, silently, which is a
			// property that reads as absent everywhere: no panel row, and
			// nothing written to a game file.
			property.Type = ecs::PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Reads = &ecs::ComponentSet::Intern({
				ecs::Components::Of<LuaSourceContainer>(),
				ecs::Components::Of<JavaScriptSourceContainer>(),
				ecs::Components::Of<CodeSourceContainerSelector>(),
			});
			property.Writes = property.Reads;
			property.Scriptable = false;
			// The language-specific properties and selector carry this state.
			// Keep the alias readable so older documents still load.
			property.DocumentWritable = false;
			// With no explicit language, a matching Luau path wins the ambiguous
			// case where both language containers and the alias name one file.
			static const std::array canonical{core::Name("LuaSource")};
			property.DocumentSupersededBy = canonical;
			property.DocumentAliasRequiredBy = core::Name("Language");
			property.DocumentAliasRequiredValue = core::Name("JavaScript");
			property.DocumentAliasSatisfiedBy = core::Name("JavaScriptSource");

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				*static_cast<core::Name *>(out) = ActiveSourceOf(store, instance);
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				SetSourcePath(store, instance, *static_cast<const core::Name *>(value));
				return true;
			};
			return property;
		}

		// Which container runs, as an enum a script may set.
		ecs::PropertyDescriptor LanguageProperty() {
			ecs::EnumTable::Register(LanguageEnum().Text(), "Luau");
			ecs::EnumTable::Register(LanguageEnum().Text(), "JavaScript");

			ecs::PropertyDescriptor property;
			property.Name = core::Name("Language");
			property.Type = ecs::PropertyType::Enum;
			property.Size = sizeof(core::Name);
			property.EnumName = LanguageEnum();
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<CodeSourceContainerSelector>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto ordinal = static_cast<size_t>(ActiveLanguageOf(store, instance));
				*static_cast<core::Name *>(out) =
					ecs::EnumTable::MemberAt(core::Name("ScriptLanguage"), ordinal);
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				size_t ordinal = 0;
				if (!ecs::EnumTable::OrdinalOf(
						core::Name("ScriptLanguage"), *static_cast<const core::Name *>(value), ordinal
					)) {
					return false;
				}

				CodeSourceContainerSelector selector;
				if (const auto *current = store.Get<CodeSourceContainerSelector>(instance)) {
					selector = *current;
				}
				selector.Active = static_cast<Language>(ordinal);
				store.Set(instance, selector);
				return true;
			};
			return property;
		}

		ecs::PropertyDescriptor DisabledProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Disabled");
			property.Type = ecs::PropertyType::Bool;
			property.Size = sizeof(bool);
			property.Kind = ecs::PropertyKind::Structural;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Disabled>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				*static_cast<bool *>(out) = store.Has<Disabled>(instance);
				return true;
			};

			// Deferred by the store when this runs inside iteration, which is
			// why the kind is declared rather than inferred: a structural change
			// applied inline would move the row out from under the loop walking
			// it.
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				if (*static_cast<const bool *>(value)) {
					store.Set(instance, Disabled{});
				} else {
					store.Remove<Disabled>(instance);
				}
				return true;
			};
			return property;
		}

		// What each `LuaSourceContainer` property does, shown when Studio's name
		// cell is hovered. Applied at the end of `RegisterScriptClasses`.
		constexpr ecs::PropertyDoc SOURCE_CONTAINER_PROPERTY_DOCS[] = {
			{"Source",
			 "Path of the program that runs, from the active language; a .js path switches to JavaScript."},
			{"LuaSource", "Path of the Luau source, relative to the assets root. Scripts cannot set it."},
			{"JavaScriptSource",
			 "Path of the JavaScript source, relative to the assets root. Scripts cannot set it."},
			{"Language", "Which source runs: Luau or JavaScript."},
			{"Disabled", "Stops the script from running while set."},
		};

		// The class tree, built once for the process.
		//
		// A function-local static, so the tree exists before the first caller
		// reads an id from it and cannot be registered twice.
		ecs::ClassId RegisterScriptClasses() {
			// **Through `scene::PartClass` rather than registering `Instance`
			// again.** A script is an instance, so it derives from the same root
			// every other class does - and `Classes::Register` returning the
			// existing id for a repeated name would have hidden a second root
			// rather than prevented one.
			scene::EnsureClassTree();

			// Through the one function, so a caller that registers the class
			// tree cannot end up with a `SourceCache` the snapshot writer
			// refuses - a resource keyed by an unregistered type is minted
			// under the compiler's spelling and aborts once the table is
			// sealed, which is a crash at the first world rather than at the
			// line that caused it.
			RegisterScriptComponents();

			const ecs::ClassId instance = ecs::Classes::Find(core::Name("Instance"));

			// `LuaSourceContainer` is Roblox's own base for everything holding a
			// program, and it is worth keeping: `:IsA("LuaSourceContainer")` is
			// how a script asks "is this thing code" without enumerating the
			// leaf classes, and inheritance here is set inclusion so the query
			// costs nothing extra.
			// **The Luau container is in the class set and the JavaScript one is
			// not.** A world of Luau scripts should pay for one column, not two,
			// and `SetSourcePath` adds the other the moment a `.js` path is put
			// on an instance - the same trade `RigidBody` makes by being absent
			// from `BasePart`.
			const std::array source{ecs::Components::Of<LuaSourceContainer>()};
			const ecs::ClassId container = ecs::Classes::Register("LuaSourceContainer", instance, source);
			ecs::Classes::SetCreatable(container, false);

			// **`Disabled` is not in either class's set**, exactly as
			// `RigidBody` is not in `BasePart`'s: whether a script is disabled
			// is an archetype it moves to, so the run loop never visits a
			// disabled row rather than visiting and skipping it.
			const ecs::ClassId script = ecs::Classes::Register("Script", container, {});
			ecs::Classes::Register("LocalScript", container, {});

			// **A server `Script` never reaches a client, and nor does anything
			// under it.** No client runs one, its text is never mirrored into a
			// `Program` row, and the instance alone would still name its source
			// path and carry any `ModuleScript` children it requires - server
			// code on every client for nothing. `scene::SyncReplicate` places
			// the whole subtree like one outside every service.
			ecs::Classes::SetAuthorityOnly(script, true);

			// **A sibling of `Script`, not a kind of one, and that is what makes
			// it inert.** `ScriptsIn` collects `IsA(Script)` and
			// `IsA(LocalScript)`; a `ModuleScript` is neither, so the run loop
			// never visits one and nothing had to learn to skip it. Derived from
			// `Script` it would have run on every server by default, which is
			// the opposite of what a module is for.
			ecs::Classes::Register("ModuleScript", container, {});

			// Endpoints hold nothing of their own: the waiting calls are
			// `RemoteEvent.hpp`'s and a connection or callback is its VM's.
			ecs::Classes::Register("RemoteEvent", instance, {});
			ecs::Classes::Register("RemoteFunction", instance, {});
			ecs::Classes::Register("BindableEvent", instance, {});
			ecs::Classes::Register("BindableFunction", instance, {});

			RegisterTeleportClasses();

			RegisterTranslatorClass();
			RegisterWebSocketClasses();

			// --- Studio plugins ----------------------------------------------
			//
			// Roblox's plugin object model. Studio's plugin host builds these
			// under `PluginGuiService` and answers their methods, properties and
			// events through `HostSurface` `@Class` members, so they carry no
			// components and nothing here knows what an editor is. Registered
			// here rather than in `mono.studio` so the declarations, schema and
			// completion see them. None is creatable by a script.
			const ecs::ClassId pluginService = ecs::Classes::Register("PluginGuiService", instance, {});
			ecs::Classes::SetKind(pluginService, ecs::ClassKind::Service);
			for (const std::string_view name :
				 {"Plugin",
				  "PluginToolbar",
				  "PluginToolbarButton",
				  "PluginAction",
				  "PluginMenu",
				  "PluginMouse"}) {
				const ecs::ClassId id = ecs::Classes::Register(name, instance, {});
				ecs::Classes::SetCreatable(id, false);
			}
			ecs::Classes::SetCreatable(pluginService, false);
			ecs::EnumTable::Register("InitialDockState", "Top");
			ecs::EnumTable::Register("InitialDockState", "Bottom");
			ecs::EnumTable::Register("InitialDockState", "Left");
			ecs::EnumTable::Register("InitialDockState", "Right");
			ecs::EnumTable::Register("InitialDockState", "Float");
			for (const std::string_view tool :
				 {"None",
				  "Select",
				  "Scale",
				  "Rotate",
				  "Move",
				  "Transform",
				  "ColorPicker",
				  "MaterialPicker",
				  "Group",
				  "Ungroup"}) {
				ecs::EnumTable::Register("RibbonTool", tool);
			}

			// --- the two containers, and the switch between them --------------
			//
			// **`Source` is the active one and is what every tool already asks
			// for**, so the name stays. What changed underneath is that there
			// are two programs and something choosing between them.
			//
			// **None of the three source paths is scriptable.** A script that
			// could write another script's source is the sandbox escape that
			// makes the step budget, the memory ceiling and the host role
			// decorative - `LuaSourceContainer` carries the argument. The
			// properties panel, a game file and the Rojo sync all still write
			// them, because they are the author rather than the program.
			ecs::Classes::Computed(container, SourceProperty());
			ecs::Classes::Computed(container, ContainerProperty<LuaSourceContainer>("LuaSource"));
			ecs::Classes::Computed(
				container, ContainerProperty<JavaScriptSourceContainer>("JavaScriptSource")
			);

			// **And the one part of it a script may set.** Which language an
			// instance runs is a decision a game can legitimately make - a mod
			// swapping an implementation, a test running one behaviour twice -
			// and none of it requires reading a line of anybody's source.
			ecs::Classes::Computed(container, LanguageProperty());

			ecs::Classes::Computed(container, DisabledProperty());
			for (const ecs::PropertyDescriptor &property : ecs::Classes::Describe(container).Properties)
				(void)ecs::Classes::SetPropertiesTag(container, property.Spelling, core::Name("Scripting"));
			for (const std::string_view property : {"Language", "Disabled"})
				(void)ecs::Classes::SetPropertiesTag(container, property, core::Name("Behavior"));
			ecs::Classes::Document(container, SOURCE_CONTAINER_PROPERTY_DOCS);
			return script;
		}
	}

	core::Name ActiveSourceOf(const ecs::Store &store, ecs::Entity instance) {
		if (ActiveLanguageOf(store, instance) == Language::JavaScript) {
			const JavaScriptSourceContainer *js = store.Get<JavaScriptSourceContainer>(instance);
			return js != nullptr ? js->Path : core::Name{};
		}

		const LuaSourceContainer *lua = store.Get<LuaSourceContainer>(instance);
		return lua != nullptr ? lua->Path : core::Name{};
	}

	Language ActiveLanguageOf(const ecs::Store &store, ecs::Entity instance) {
		// **No selector means Luau**, which is what every script in this engine
		// was before there were two - so a world loaded from an older file runs
		// exactly as it did.
		const CodeSourceContainerSelector *selector = store.Get<CodeSourceContainerSelector>(instance);
		return selector != nullptr ? selector->Active : Language::Luau;
	}

	void SetSourcePath(ecs::Store &store, ecs::Entity instance, core::Name path) {
		// **The extension decides, and it decides in one place.** `LanguageOf`
		// is what says a `.ts` file is JavaScript; a caller picking the
		// container itself would be a second answer to that, and the two would
		// disagree the first time a extension was added to one of them.
		const Language language = LanguageOf(path.IsValid() ? path.Text() : std::string_view{});

		if (language == Language::JavaScript) {
			JavaScriptSourceContainer held;
			if (const auto *current = store.Get<JavaScriptSourceContainer>(instance)) {
				held = *current;
			}
			held.Path = path;
			store.Set(instance, held);
		} else {
			LuaSourceContainer held;
			if (const auto *current = store.Get<LuaSourceContainer>(instance)) {
				held = *current;
			}
			held.Path = path;
			store.Set(instance, held);
		}

		// **The selector follows the write, so one assignment does the obvious
		// thing.** An author setting `Source` to a `.js` file means "run this",
		// not "fill the JavaScript slot and go on running the Luau one".
		CodeSourceContainerSelector selector;
		if (const auto *current = store.Get<CodeSourceContainerSelector>(instance)) {
			selector = *current;
		}
		selector.Active = language;
		store.Set(instance, selector);
	}

	ecs::ClassId ScriptClass() {
		static const ecs::ClassId script = RegisterScriptClasses();
		return script;
	}

	ecs::ClassId LocalScriptClass() {
		ScriptClass();
		return ecs::Classes::Find(core::Name("LocalScript"));
	}

	namespace {
		// The player whose script `instance` is: the owner of the `Player`
		// subtree it sits in, else the player driving a character model it sits
		// in, else null. `scene::PlayerOf` answers the character half, so an
		// NPC model has no owner and its scripts behave as any other in
		// `Workspace`.
		ecs::Entity ScriptOwner(const ecs::Store &store, ecs::Entity instance) {
			const ecs::Entity player = scene::PlayerOwning(store, instance);
			if (player != ecs::NULL_ENTITY) return player;
			for (ecs::Entity at = store.ParentOf(instance); at != ecs::NULL_ENTITY; at = store.ParentOf(at)) {
				const ecs::Entity driver = scene::PlayerOf(store, at);
				if (driver != ecs::NULL_ENTITY) return driver;
			}
			return ecs::NULL_ENTITY;
		}

		// Whether `instance` sits in the container a `Player` holds under
		// `name` (`Backpack`, `StarterGear`).
		bool InPlayerContainer(
			const ecs::Store &store, ecs::Entity instance, ecs::ClassId player, std::string_view name
		) {
			const core::Name wanted(name);
			for (ecs::Entity at = instance; at != ecs::NULL_ENTITY; at = store.ParentOf(at)) {
				const ecs::Entity parent = store.ParentOf(at);
				if (parent != ecs::NULL_ENTITY && store.IsA(parent, player) &&
					store.InstanceNameOf(at) == wanted)
					return true;
			}
			return false;
		}
	}

	std::vector<ecs::Entity> ScriptsIn(ecs::Store &store, bool server, bool client) {
		ScriptClass();

		const ecs::ClassId scriptId = ecs::Classes::Find(core::Name("Script"));
		const ecs::ClassId localId = ecs::Classes::Find(core::Name("LocalScript"));
		const ecs::ClassId playerId = ecs::Classes::Find(core::Name("Player"));
		// The containers a `Script` runs in. Everything else (`ServerStorage`,
		// `ReplicatedStorage`, `Lighting`, the Starter templates, an instance
		// with no parent) is storage, as on Roblox.
		const ecs::Entity workspace = scene::WorkspaceOf(store);
		const ecs::Entity serverScripts = store.FindFirstRoot("ServerScriptService");
		// Studio's plugin host runs these itself, in the plugin's own runtime.
		const ecs::Entity plugins = store.FindFirstRoot("PluginGuiService");
		// A LocalScript runs only for the player it belongs to, so a host with
		// no `LocalPlayer` (a dedicated server, Studio Play's authority) runs
		// none outside `ReplicatedFirst`.
		const scene::LocalPlayer *viewer = store.Resource<scene::LocalPlayer>();
		const ecs::Entity self = viewer != nullptr ? viewer->Instance : ecs::NULL_ENTITY;
		const auto under = [&](ecs::Entity entity, ecs::Entity container) {
			return container != ecs::NULL_ENTITY && store.IsDescendantOf(entity, container);
		};

		const bool sharded = store.HasResource<scene::WorldShard>();
		std::vector<ecs::Entity> found;
		// **The Luau container is what every script instance has**, whichever
		// language it is set to run: it is in the class set, so this walk finds
		// a JavaScript script too - and `ActiveSourceOf` is what decides what
		// each one actually runs.
		store.Each<const LuaSourceContainer>([&](ecs::Entity entity, const LuaSourceContainer &) {
			// A disabled script is in another archetype, so this query does not
			// visit one - but the check is here anyway, because `Each` matches
			// on the container alone and a caller could add the tag to a row
			// this query already found in the same tick.
			if (store.Has<Disabled>(entity)) {
				return;
			}

			const ecs::ClassId owner = store.ClassOf(entity);
			const bool isServerScript = ecs::Classes::IsA(owner, scriptId);
			const bool isLocalScript = ecs::Classes::IsA(owner, localId);
			if (!isServerScript && !isLocalScript) return;
			if (under(entity, plugins)) return;

			// **Roblox's rule.** A `Script` runs where `IsServer()` is true, in
			// `Workspace`, `ServerScriptService` or a player's `Backpack`. A
			// `LocalScript` runs where `IsClient()` is, under this client's own
			// `Player` (`PlayerScripts`, `PlayerGui`, `Backpack`), inside the
			// character it drives, or under `ReplicatedFirst`. A single-player
			// host is both and runs both by the same rules.
			const bool serverProgram = isServerScript && server &&
									   InstanceVisibleToScript(store, entity, false) &&
									   (under(entity, workspace) || under(entity, serverScripts) ||
										InPlayerContainer(store, entity, playerId, scene::BACKPACK_NAME));
			// `StarterGear` is the template a spawn refills `Backpack` from, so
			// a LocalScript there is storage like the Starter services.
			const auto ownedHere = [&] {
				return scene::InReplicatedFirst(store, entity) ||
					   (self != ecs::NULL_ENTITY && ScriptOwner(store, entity) == self &&
						!InPlayerContainer(store, entity, playerId, scene::STARTER_GEAR_NAME));
			};
			const bool clientProgram =
				isLocalScript && client && !gui::IsPlayerGuiSource(store, entity) && ownedHere();
			if ((serverProgram && !(sharded && scene::WaitsForBirth(store, entity))) || clientProgram)
				found.push_back(entity);
		});

		// Creation order, so a world loaded the same way twice runs its scripts
		// in the same sequence. One script may build what another expects to
		// find, and an archetype-order walk would reorder itself the first time
		// an unrelated component was added to one of them.
		std::sort(found.begin(), found.end(), [](ecs::Entity left, ecs::Entity right) {
			return left.Id < right.Id;
		});
		return found;
	}

	std::vector<ecs::Entity> ClientScriptsIn(ecs::Store &store) {
		// `ScriptsIn` already applies the container rule: a client runs only
		// `ReplicatedFirst` and its own player's subtree and character, none
		// of which exists until `game::JoinNotice` names the local player.
		// A replica still receiving its joining snapshot holds part of a tree.
		// Only `ReplicatedFirst` runs before the whole tree is built, so no
		// script looks for an instance that has not arrived yet. Assets need
		// not have loaded.
		const auto *replica = store.Resource<world::Replica>();
		const bool joining = replica != nullptr && replica->Active && !replica->Joined;

		std::vector<ecs::Entity> found = ScriptsIn(store, false, true);
		if (joining)
			std::erase_if(found, [&](ecs::Entity instance) {
				return !scene::InReplicatedFirst(store, instance);
			});
		return found;
	}

	ecs::ClassId ModuleScriptClass() {
		ScriptClass();
		return ecs::Classes::Find(core::Name("ModuleScript"));
	}

	ecs::Entity
	MakeModule(ecs::Store &store, std::string_view path, std::string_view name, InstanceRange range) {
		const ecs::Entity instance = range == InstanceRange::Predicted
										 ? store.CreatePredictedInstance(ModuleScriptClass(), name)
										 : store.CreateInstance(ModuleScriptClass(), name);
		if (instance == ecs::NULL_ENTITY) {
			return ecs::NULL_ENTITY;
		}

		SetSourcePath(store, instance, core::Name(path));
		return instance;
	}

	namespace {
		// A module of a tree the host mounts, from anywhere on its disk.
		ecs::Entity MountModule(ecs::Store &store, const std::filesystem::path &file, std::string_view name) {
			const std::filesystem::path absolute = std::filesystem::absolute(file);
			(void)HoldSourceFile(store, absolute);
			return MakeModule(store, absolute.string(), name);
		}

		// The class a directory becomes.
		//
		// **A bare `Instance`, because this engine has no `Folder`.** Roblox's
		// `Folder` is a class whose whole content is "a thing with children",
		// which every instance already is here. Registering one so that a mounted
		// directory could have a familiar `ClassName` would put a class in the
		// tree that nothing else names, and a script asking `IsA("Folder")` is
		// asking a question the engine has no other reason to answer.
		ecs::ClassId ContainerClass() {
			ScriptClass();
			return ecs::Classes::Find(core::Name("Instance"));
		}

		// One directory, sorted so a mount produces the same world twice.
		//
		// `directory_iterator` yields in whatever order the filesystem hands
		// back, which differs between machines and between runs on the same
		// machine. A world whose instance ids depended on that would not replay,
		// and `ScriptsIn` sorts by id for exactly this reason.
		std::vector<std::filesystem::path> SortedEntries(const std::filesystem::path &directory) {
			std::vector<std::filesystem::path> entries;

			std::error_code failure;
			for (const auto &entry : std::filesystem::directory_iterator(directory, failure)) {
				entries.push_back(entry.path());
			}
			if (failure) {
				entries.clear();
			}

			std::sort(entries.begin(), entries.end());
			return entries;
		}

		bool IsLuau(const std::filesystem::path &path) {
			return path.extension() == ".luau" || path.extension() == ".lua";
		}
	}

	ecs::Entity MountModuleTree(
		ecs::Store &store, const std::filesystem::path &directory, std::string_view name, ecs::Entity parent
	) {
		std::error_code failure;
		if (!std::filesystem::is_directory(directory, failure)) {
			return ecs::NULL_ENTITY;
		}

		const std::vector<std::filesystem::path> entries = SortedEntries(directory);

		// **`init.luau` decides what this directory *is*, so it is found before
		// anything is created.** A directory holding one becomes a
		// `ModuleScript` with children; without one it becomes a container. Both
		// end up with the same name and the same children, which is what makes
		// the rule invisible to everything downstream.
		std::filesystem::path init;
		for (const std::filesystem::path &entry : entries) {
			if (IsLuau(entry) && entry.stem() == "init") {
				init = entry;
				break;
			}
		}

		ecs::Entity root;
		if (!init.empty()) {
			root = MountModule(store, init, name);
		} else {
			root = store.CreateInstance(ContainerClass(), name);
		}

		if (root == ecs::NULL_ENTITY) {
			return ecs::NULL_ENTITY;
		}

		size_t mounted = 0;
		for (const std::filesystem::path &entry : entries) {
			if (std::filesystem::is_directory(entry, failure)) {
				if (MountModuleTree(store, entry, entry.filename().string(), root) != ecs::NULL_ENTITY) {
					mounted++;
				}
				continue;
			}

			if (!IsLuau(entry) || entry == init) {
				continue;
			}

			const ecs::Entity module = MountModule(store, entry, entry.stem().string());
			if (module != ecs::NULL_ENTITY && store.SetParent(module, root)) {
				mounted++;
			}
		}

		// A directory with nothing in it to mount leaves no instance behind. An
		// empty container would be indistinguishable from a library whose files
		// failed to stage, and the second is worth noticing.
		if (mounted == 0 && init.empty()) {
			store.Destroy(root);
			return ecs::NULL_ENTITY;
		}

		if (parent != ecs::NULL_ENTITY && !store.SetParent(root, parent)) {
			store.Destroy(root);
			return ecs::NULL_ENTITY;
		}

		return root;
	}

	ecs::Entity MakeScript(
		ecs::Store &store, std::string_view path, std::string_view name, bool local, InstanceRange range
	) {
		const ecs::ClassId id = local ? LocalScriptClass() : ScriptClass();

		const ecs::Entity instance = range == InstanceRange::Predicted
										 ? store.CreatePredictedInstance(id, name)
										 : store.CreateInstance(id, name);
		if (instance == ecs::NULL_ENTITY) {
			return ecs::NULL_ENTITY;
		}

		SetSourcePath(store, instance, core::Name(path));
		return instance;
	}
}
