#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Services.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Input.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace engine::inputactions {

	namespace {
		// What the systems keep beside the actions, so the class itself knows
		// nothing of a store.
		struct WorldActions {
			InputActions Actions;
			// The write epochs the map instances were last looked at, and each one with
			// the text it was read from: any text in the world moves the first, and only
			// a map's own text makes it be read again.
			//@{
			struct MapRead {
				ecs::Entity Instance;
				std::string Name;
				std::string Source;
				std::optional<MapDefinition> Map;
			};
			uint64_t MapsSeen = 0;
			std::vector<MapRead> MapsRead;
			//@}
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

		// Moves when any text, name or parent does, so an unchanged world looks for no
		// maps.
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

			std::vector<WorldActions::MapRead> read;
			bool changed = false;
			// Where the map after the last one found was: the next one, unless maps moved.
			auto next = world.MapsRead.begin();
			for (const ecs::Entity instance : InputActionMaps(store)) {
				WorldActions::MapRead &row = read.emplace_back();
				row.Instance = instance;
				(void)store.GetProperty(instance, core::Name("Value"), &row.Source, sizeof(row.Source));
				row.Name = store.GetFullName(instance);
				const auto held =
					next != world.MapsRead.end() && next->Instance == instance
						? next
						: std::ranges::find(world.MapsRead, instance, &WorldActions::MapRead::Instance);
				if (held != world.MapsRead.end()) next = held + 1;
				if (held != world.MapsRead.end() && held->Source == row.Source) {
					row.Map = std::move(held->Map);
					changed = changed || held->Name != row.Name ||
							  held - world.MapsRead.begin() != static_cast<ptrdiff_t>(read.size()) - 1;
					continue;
				}
				changed = true;
				std::vector<MapIssue> issues;
				row.Map = ParseMap(row.Source, issues);
				if (!row.Map)
					ENGINE_WARN(
						"InputActionMap '{}' is ignored: {} {}",
						row.Name,
						issues.front().Where,
						issues.front().Message
					);
			}
			changed = changed || read.size() != world.MapsRead.size();
			world.MapsRead = std::move(read);
			if (!changed) return;

			struct Found {
				std::string Owner;
				const MapDefinition *Map = nullptr;
			};
			std::vector<Found> found;
			for (const WorldActions::MapRead &row : world.MapsRead) {
				// The number keeps two maps of one path apart and in order.
				if (row.Map)
					found.push_back({"map " + std::to_string(found.size()) + " " + row.Name, &*row.Map});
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
				if (held != nullptr && *held == *found[index].Map) continue;
				std::vector<MapIssue> issues;
				if (!world.Actions.SetLayer(
						found[index].Owner, static_cast<int32_t>(index), *found[index].Map, issues
					))
					ENGINE_WARN(
						"{} does not fit the maps under it: {} {}",
						found[index].Owner,
						issues.front().Where,
						issues.front().Message
					);
			}
		}

		// The interface that shows the touch controls, or null.
		ecs::Entity TouchGuiOf(const ecs::Store &store) {
			const auto *player = store.Resource<scene::LocalPlayer>();
			if (player == nullptr || !store.Alive(player->Instance)) return ecs::NULL_ENTITY;
			const ecs::Entity playerGui = store.FindFirstChild(player->Instance, "PlayerGui");
			return playerGui == ecs::NULL_ENTITY ? playerGui : store.FindFirstChild(playerGui, TOUCH_GUI);
		}

		// Whether something in front of the touch controls takes a finger. What shows a
		// control is not in front of it.
		bool IsOverTouchControls(const ecs::Store &store, const InputActions &actions, core::Vector2 point) {
			if (!gui::ScreenTakesInputAt(store, point)) return false;
			const ecs::Entity shown = TouchGuiOf(store);
			ecs::Entity target = gui::ScreenTargetAt(store, point);
			if (shown == ecs::NULL_ENTITY || target == ecs::NULL_ENTITY ||
				!store.IsDescendantOf(target, shown))
				return true;
			while (store.ParentOf(target) != shown)
				target = store.ParentOf(target);
			const std::string name(store.InstanceNameOf(target).Text());
			return std::ranges::none_of(actions.Map().Touch, [&name](const TouchControlDefinition &row) {
				return name == row.Name + "Button" || name == row.Name + "Base" || name == row.Name + "Knob";
			});
		}

		// Where the interface has the button of a control.
		std::optional<DrawnTouchButton> DrawnButton(const ecs::Store &store, std::string_view name) {
			const ecs::Entity shown = TouchGuiOf(store);
			if (shown == ecs::NULL_ENTITY) return std::nullopt;
			const ecs::Entity button = store.FindFirstChild(shown, std::string(name) + "Button");
			const auto *look = store.Get<gui::Element>(button);
			if (look == nullptr) return std::nullopt;
			if (!look->Visible) return DrawnTouchButton{{}, {}, false};
			gui::ScreenElement drawn;
			if (!gui::ScreenElementOf(store, button, drawn)) return std::nullopt;
			return DrawnTouchButton{drawn.Visible.Min, drawn.Visible.Max, true};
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
			host.Screen = TouchScreenOf(store);
			host.TouchFront.Takes = [&store, &world](const core::Vector2 &point) {
				return IsOverTouchControls(store, world.Actions, point);
			};
			host.TouchFront.Drawn = [&store](std::string_view name) { return DrawnButton(store, name); };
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

	TouchScreen TouchScreenOf(const ecs::Store &store) {
		TouchScreen screen;
		const auto *areas = store.Get<gui::ScreenAreas>(gui::GuiServiceOf(store));
		const auto take = [](const core::Rect &area, core::Vector2 &low, core::Vector2 &size) {
			low = area.Min;
			size = area.Max - area.Min;
		};
		if (areas != nullptr) {
			take(areas->Of(gui::ScreenInsets::CoreUISafeInsets), screen.Low, screen.Size);
			take(areas->Of(gui::ScreenInsets::None), screen.WholeLow, screen.WholeSize);
		}
		if (screen.Size.X > 0.0f && screen.Size.Y > 0.0f) return screen;
		// Nobody has laid an interface out here yet.
		const auto *shown = store.Resource<scene::ActiveCamera>();
		if (shown == nullptr) return screen;
		const auto high = static_cast<float>(shown->ViewportHeight);
		const core::Vector2 whole{high * shown->AspectRatio, high};
		screen = {};
		screen.Size = whole;
		screen.WholeSize = whole;
		return screen;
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
