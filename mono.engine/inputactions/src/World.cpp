#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Services.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/Input.hpp>

#include <algorithm>
#include <array>
#include <functional>
#include <string>

namespace engine::inputactions {

	namespace {
		// What the systems keep beside the actions, so the class itself knows
		// nothing of a store.
		struct WorldActions {
			InputActions Actions;
			// The map instances last read, by what decides them.
			uint64_t MapsSeen = 0;
			// Layers made of instances.
			std::vector<std::string> MapLayers;
			// Contexts that end with an instance, and owners that end by themselves.
			//@{
			struct TiedContext {
				uint64_t Token = 0;
				ecs::Entity Holder;
			};
			struct TiedOwner {
				uint64_t Owner = 0;
				std::weak_ptr<const int> Life;
				std::string Layer;
			};
			std::vector<TiedContext> Contexts;
			std::vector<TiedOwner> Owners;
			//@}
			// Whether a host ever fed this world, and whether it did since the last
			// tick.
			//@{
			bool Hosted = false;
			bool Fresh = false;
			//@}
		};

		// This client's own input is not part of the world it plays.
		void WriteNothing(core::ByteWriter &, const void *, size_t) {}
		void ReadNothing(core::ByteReader &, void *destination, size_t count) {
			auto *worlds = static_cast<WorldActions *>(destination);
			for (size_t index = 0; index < count; index++)
				worlds[index] = {};
		}

		uint64_t Mix(uint64_t digest, uint64_t value) {
			digest = (digest ^ value) * 0xBF58476D1CE4E5B9ull;
			return digest ^ (digest >> 29);
		}

		// Moves when any text, name or parent does, so an unchanged world parses
		// nothing.
		uint64_t MapVersions(ecs::Store &store) {
			uint64_t versions = Mix(1, store.Identity());
			for (const std::string_view name : {"scene.TextContent", "ecs.Hierarchy", "ecs.InstanceName"}) {
				const ecs::ComponentId component = ecs::Components::Find(core::Name(name));
				if (!component.IsValid()) continue;
				store.Observe(component);
				versions = Mix(versions, store.ComponentChangeVersion(component));
				versions = Mix(versions, store.ComponentMembershipVersion(component));
			}
			return versions == 0 ? 1 : versions;
		}

		void ReadMaps(ecs::Store &store, WorldActions &world) {
			const uint64_t versions = MapVersions(store);
			if (versions == world.MapsSeen) return;
			world.MapsSeen = versions;

			struct Found {
				std::string Owner;
				MapDefinition Map;
			};
			std::vector<Found> found;
			for (const ecs::Entity instance : InputActionMaps(store)) {
				std::string source;
				(void)store.GetProperty(instance, core::Name("Value"), &source, sizeof(source));
				const std::string name = store.GetFullName(instance);
				std::vector<MapIssue> issues;
				std::optional<MapDefinition> map = ParseMap(source, issues);
				if (!map) {
					ENGINE_WARN(
						"InputActionMap '{}' is ignored: {} {}",
						name,
						issues.front().Where,
						issues.front().Message
					);
					continue;
				}
				// The number keeps two maps of one path apart and in order.
				found.push_back({"map " + std::to_string(found.size()) + " " + name, std::move(*map)});
			}
			std::vector<std::string> owners;
			for (const Found &row : found)
				owners.push_back(row.Owner);
			for (const std::string &old : world.MapLayers) {
				if (std::ranges::count(owners, old) == 0) (void)world.Actions.RemoveLayer(old);
			}
			world.MapLayers = std::move(owners);
			for (size_t index = 0; index < found.size(); index++) {
				const MapDefinition *held = world.Actions.Layer(found[index].Owner);
				if (held != nullptr && *held == found[index].Map) continue;
				std::vector<MapIssue> issues;
				if (!world.Actions.SetLayer(
						found[index].Owner, static_cast<int32_t>(index), std::move(found[index].Map), issues
					))
					ENGINE_WARN(
						"{} does not fit the maps under it: {} {}",
						found[index].Owner,
						issues.front().Where,
						issues.front().Message
					);
			}
		}

		void Feed(ecs::Store &store, WorldActions &world, const HardwareInput &hardware, bool rowMotion) {
			HostInput host;
			host.Input = store.Resource<scene::InputState>();
			host.Controllers = store.Resource<scene::ControllerState>();
			host.Touches = store.Resource<scene::TouchState>();
			host.Sources = hardware.Sources;
			host.Keyboard = hardware.Keyboard;
			host.Pointer = hardware.Pointer;
			host.Gamepads = hardware.Gamepads;
			host.Tapped = hardware.Tapped;
			host.Nanoseconds = hardware.Nanoseconds;
			host.RowMotion = rowMotion;
			const ecs::WorldTime &time = store.Time();
			host.PresentSeconds =
				time.Elapsed + static_cast<double>(time.Alpha) * static_cast<double>(time.Delta);
			host.Typing = gui::FocusedTextBox(store) != ecs::NULL_ENTITY;
			host.InterfaceTakes = [&store](const core::Vector2 &point) {
				return gui::ScreenTakesInputAt(store, point);
			};
			world.Actions.Feed(host);
		}

		// Takes back what belonged to somebody who has gone.
		void Reap(const ecs::Store &store, WorldActions &world) {
			std::erase_if(world.Contexts, [&](const WorldActions::TiedContext &tied) {
				if (store.Alive(tied.Holder)) return false;
				(void)world.Actions.PopContext(tied.Token);
				return true;
			});
			std::erase_if(world.Owners, [&](const WorldActions::TiedOwner &tied) {
				if (!tied.Life.expired()) return false;
				world.Actions.ReleaseOwner(tied.Owner);
				(void)world.Actions.RemoveLayer(tied.Layer);
				return true;
			});
		}

		bool ContextIsPushed(const InputActions &actions, uint64_t token) {
			for (uint8_t slot = 0; slot < MAXIMUM_SLOTS; slot++) {
				const SlotState *state = actions.Slot(slot);
				if (state != nullptr && std::ranges::count(state->Pushed, token, &ContextEntry::Token) != 0)
					return true;
			}
			return false;
		}

		void SampleTick(ecs::Store &store) {
			auto *world = store.ResourceMutable<WorldActions>();
			if (world == nullptr) return;
			Reap(store, *world);
			ReadMaps(store, *world);
			// Whoever wrote the rows without saying so is still heard: a test, or a
			// host that has just taken the world's input away.
			if (!world->Fresh) Feed(store, *world, {}, !world->Hosted);
			world->Fresh = false;
			world->Actions.AdvanceTick(store.Time().Elapsed);
		}

		void SampleFrame(ecs::Store &store) {
			auto *world = store.ResourceMutable<WorldActions>();
			if (world == nullptr) return;
			// The motion the frame's scripts are about to read, so an action and
			// `GetMouseDelta` agree to the pixel.
			std::optional<core::Vector2> motion;
			if (const auto *input = store.Resource<scene::InputState>()) motion = input->FrameMouseDelta;
			world->Actions.AdvanceFrame(motion);
		}
	}

	constexpr ecs::ComponentDoc INPUT_ACTION_DOCS[] = {
		{"inputactions.WorldActions",
		 "Resource: this client's named input actions, with their contexts, devices and players. Local to "
		 "the machine: never saved and never sent.",
		 true},
	};

	void RegisterInputActionClasses() {
		ecs::Components::Document(INPUT_ACTION_DOCS);
		(void)scene::PartClass();
		if (ecs::Components::Find(core::Name("inputactions.WorldActions")).IsValid()) return;
		ecs::Components::Register<WorldActions>("inputactions.WorldActions", WriteNothing, ReadNothing);

		const std::array text{ecs::Components::Of<scene::TextContent>()};
		const ecs::ClassId map =
			ecs::Classes::Register(MAP_CLASS, ecs::Classes::Find(core::Name("ValueBase")), text);
		ecs::Classes::Property<&scene::TextContent::Value>(map, "Value");
		constexpr ecs::PropertyDoc MAP_DOCS[] = {
			{"Value",
			 "The input action map as JSON: contexts, actions and their bindings. A map that does not "
			 "parse is ignored, with a warning."},
		};
		ecs::Classes::Document(map, MAP_DOCS);
	}

	std::vector<ecs::Entity> InputActionMaps(const ecs::Store &store) {
		std::vector<ecs::Entity> maps;
		const ecs::ClassId wanted = ecs::Classes::Find(core::Name(MAP_CLASS));
		const ecs::Entity root = store.FindFirstRoot("ReplicatedStorage");
		if (!wanted.IsValid() || root == ecs::NULL_ENTITY) return maps;
		store.EachDescendant(root, [&](ecs::Entity instance) {
			if (store.IsA(instance, wanted)) maps.push_back(instance);
		});
		std::ranges::stable_sort(maps, {}, [&store](ecs::Entity instance) {
			return std::string(store.InstanceNameOf(instance).Text());
		});
		return maps;
	}

	void InstallInputActions(ecs::Store &store, ecs::Scheduler &scheduler) {
		if (store.Resource<WorldActions>() == nullptr) {
			WorldActions world;
			store.SetResource(std::move(world));
		}
		if (scheduler.HasSystem("input-actions", ecs::Phase::Input)) return;
		scheduler.Add("input-actions", ecs::Phase::Input, SampleTick, {}, ecs::SystemLifetime::WorldBound);
		scheduler.Add(
			"input-actions.frame",
			ecs::Phase::PreRender,
			SampleFrame,
			ecs::SystemOrder{{}, {}, {"script-render-stepped"}, {}},
			ecs::SystemLifetime::WorldBound
		);
	}

	void FeedInputActions(ecs::Store &store, const HardwareInput &hardware) {
		auto *world = store.ResourceMutable<WorldActions>();
		if (world == nullptr) return;
		world->Hosted = true;
		world->Fresh = true;
		Feed(store, *world, hardware, hardware.Sources[0].Devices == nullptr);
	}

	void ReadMapsBeforeFirstTick(ecs::Store &store) {
		auto *world = store.ResourceMutable<WorldActions>();
		if (world != nullptr && world->Actions.Tick() == 0) ReadMaps(store, *world);
	}

	void TieContext(ecs::Store &store, uint64_t token, ecs::Entity holder) {
		auto *world = store.ResourceMutable<WorldActions>();
		if (world == nullptr) return;
		// The ones popped by hand go here, so a holder that lives long keeps no list.
		std::erase_if(world->Contexts, [&](const WorldActions::TiedContext &tied) {
			return !ContextIsPushed(world->Actions, tied.Token);
		});
		world->Contexts.push_back({token, holder});
	}

	void TieOwner(ecs::Store &store, uint64_t owner, std::weak_ptr<const int> life, std::string layer) {
		auto *world = store.ResourceMutable<WorldActions>();
		if (world == nullptr ||
			std::ranges::count(world->Owners, owner, &WorldActions::TiedOwner::Owner) != 0)
			return;
		world->Owners.push_back({owner, std::move(life), std::move(layer)});
	}

	InputActions *ActionsOf(ecs::Store &store) {
		auto *world = store.ResourceMutable<WorldActions>();
		return world == nullptr ? nullptr : &world->Actions;
	}

	const InputActions *ActionsOf(const ecs::Store &store) {
		const auto *world = store.Resource<WorldActions>();
		return world == nullptr ? nullptr : &world->Actions;
	}
}
