// Named actions in a world: the systems, the project's map instances and the
// interface that takes a press first.

#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/inputactions/Names.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/ringbuffer_sink.h>

#include <memory>
#include <string>

TEST_SUITE_ID("engine.inputactions.world")
TEST_DEPENDS("engine.inputactions.evaluate")
TEST_DEPENDS("engine.gui.input")

using namespace engine;
using namespace engine::inputactions;
using scene::KeyCode;

namespace {
	struct World {
		ecs::Store Store{"input-actions"};
		ecs::Scheduler Systems;

		World() {
			gui::RegisterGuiClasses();
			RegisterInputActionClasses();
			(void)scene::InstallServices(Store);
			Store.SetResource(scene::InputState{});
			Store.SetResource(scene::ControllerState{});
			Store.SetResource(scene::TouchState{});
			InstallInputActions(Store, Systems);
			// Installing twice is one install.
			InstallInputActions(Store, Systems);
		}
		scene::InputState &Rows() {
			return *Store.ResourceMutable<scene::InputState>();
		}
		void Tick() {
			Systems.Tick(Store, 1.0f / 60.0f);
		}
		ActionReading Read(std::string_view action) {
			return ActionsOf(Store)->Read(0, core::Name(action));
		}
		ecs::Entity Make(ecs::ClassId type, std::string_view name, ecs::Entity parent) {
			const ecs::Entity made = Store.CreateInstance(type, name);
			Store.SetParent(made, parent);
			return made;
		}
		ecs::Entity Map(ecs::Entity parent, std::string_view name, std::string source) {
			const ecs::Entity map = Make(ecs::Classes::Find(core::Name(MAP_CLASS)), name, parent);
			REQUIRE(Store.SetProperty(map, core::Name("Value"), &source, sizeof(source)));
			return map;
		}
	};
}

TEST_CASE("rows alone drive a world's actions, and maps lie over them by name", "[inputactions]") {
	World world;
	world.Rows().Down.Set(KeyCode::W, true);
	world.Tick();
	CHECK(world.Read("Move").Value.AsVector2() == core::Vector2{0.0f, 1.0f});
	CHECK_FALSE(world.Read("Dash").Known);

	const ecs::Entity storage = world.Store.FindFirstRoot("ReplicatedStorage");
	REQUIRE(storage != ecs::NULL_ENTITY);
	const ecs::Entity second = world.Map(
		storage,
		"B",
		R"({"version": 1, "actions": [{"name": "Dash", "bindings": [{"control": "keyboard/f"}]}]})"
	);
	const ecs::Entity first = world.Map(
		storage,
		"A",
		R"({"version": 1, "actions": [{"name": "Dash", "bindings": [{"control": "keyboard/g"}]}]})"
	);
	const auto sink = std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(64);
	core::Log::Logger().sinks().push_back(sink);
	// Not a map, which costs nobody else theirs.
	(void)world.Map(storage, "C", "{");
	world.Tick();
	REQUIRE(InputActionMaps(world.Store).size() == 3);
	CHECK(InputActionMaps(world.Store).front() == first);
	world.Rows().Down.Set(KeyCode::F, true);
	world.Tick();
	CHECK(world.Read("Dash").Value.AsBoolean());
	// What was held through the change is still held.
	CHECK(world.Read("Move").Value.AsVector2() == core::Vector2{0.0f, 1.0f});

	const uint32_t revision = ActionsOf(world.Store)->MapRevision();
	world.Tick();
	CHECK(ActionsOf(world.Store)->MapRevision() == revision);
	// Text written elsewhere reads no map again: the broken one warns once for each
	// time it is written, not once a tick.
	const auto warned = [&] {
		size_t count = 0;
		for (const std::string &line : sink->last_formatted())
			count += line.find("'ReplicatedStorage.C' is ignored") != std::string::npos ? 1 : 0;
		return count;
	};
	CHECK(warned() == 1);
	const ecs::Entity other = world.Make(ecs::Classes::Find(core::Name("StringValue")), "Score", storage);
	for (int tick = 0; tick < 5; tick++) {
		std::string score = std::to_string(tick);
		REQUIRE(world.Store.SetProperty(other, core::Name("Value"), &score, sizeof(score)));
		world.Tick();
	}
	CHECK(warned() == 1);
	std::erase(core::Log::Logger().sinks(), sink);
	CHECK(ActionsOf(world.Store)->MapRevision() == revision);
	world.Store.DestroyInstance(second);
	world.Rows().Down.Set(KeyCode::F, false);
	world.Tick();
	world.Rows().Down.Set(KeyCode::F, true);
	world.Tick();
	CHECK_FALSE(world.Read("Dash").Value.AsBoolean());
	world.Rows().Down.Set(KeyCode::G, true);
	world.Tick();
	CHECK(world.Read("Dash").Value.AsBoolean());
}

TEST_CASE("a press the interface takes performs no action", "[inputactions]") {
	World world;
	(void)gui::InstallGuiServices(world.Store);
	const ecs::Entity screen =
		world.Make(gui::GuiClass("ScreenGui"), "Screen", world.Store.FindFirstRoot("StarterGui"));
	const ecs::Entity button = world.Make(gui::GuiClass("TextButton"), "Button", screen);
	gui::Element element;
	element.Size = core::UDim2{0.0f, 100.0f, 0.0f, 40.0f};
	world.Store.Set(button, element);
	gui::CompileRequest request;
	request.Display.Width = 800.0f;
	request.Display.Height = 600.0f;
	gui::Compiled list;
	(void)list.Rebuild(world.Store, request);
	const auto click = [&](core::Vector2 at) {
		world.Rows().MousePosition = at;
		world.Rows().Buttons = 1;
		FeedInputActions(world.Store, {});
		world.Tick();
		const bool fired = world.Read("Fire").Value.AsBoolean();
		world.Rows().Buttons = 0;
		FeedInputActions(world.Store, {});
		world.Tick();
		return fired;
	};
	CHECK_FALSE(click({20.0f, 20.0f}));
	CHECK(click({400.0f, 300.0f}));

	// Typing: the keys belong to the box, a key held before it had them included.
	world.Rows().Down.Set(KeyCode::W, true);
	world.Tick();
	CHECK(world.Read("Move").Value.Magnitude() > 0.0f);
	const ecs::Entity box = world.Make(gui::GuiClass("TextBox"), "Box", screen);
	REQUIRE(gui::Focus(world.Store, box));
	world.Rows().Down = {};
	world.Rows().Typing.Set(KeyCode::Space, true);
	FeedInputActions(world.Store, {});
	world.Tick();
	CHECK_FALSE(world.Read("Jump").Value.AsBoolean());
	CHECK(world.Read("Move").Value.Magnitude() == 0.0f);
}

TEST_CASE("a world nobody plays has no actions", "[inputactions]") {
	RegisterInputActionClasses();
	ecs::Store store("empty");
	CHECK(ActionsOf(store) == nullptr);
	FeedInputActions(store, {});
	CHECK(InputActionMaps(store).empty());
}

TEST_CASE("actions and controls read in the viewer's language", "[inputactions][localization]") {
	scene::RegisterSceneClasses();
	World world;
	(void)world.Map(
		world.Store.FindFirstRoot("ReplicatedStorage"),
		"Controls",
		R"({"version": 1, "actions": [
			{"name": "Leap", "displayName": "Jump", "category": "Moves", "bindings": [
				{"id": "Key", "control": "keyboard/space", "modifiers": ["keyboard/leftshift"]}]},
			{"name": "Hop", "displayName": "Jump", "bindings": [{"control": "keyboard/h"}]}]})"
	);
	REQUIRE(scene::InstallLocalizationViewer(world.Store, "en"));
	world.Tick();
	const ActionDefinition leap = *ActionsOf(world.Store)->Map().FindAction("Leap");
	const ActionDefinition hop = *ActionsOf(world.Store)->Map().FindAction("Hop");
	const std::string written = DisplayOf(leap.Bindings[0]);
	const std::string space = DisplayOf(FindControl("keyboard/space"));

	// With no table everything reads as it is written.
	const InputNames plain(world.Store);
	CHECK(plain.Action(leap) == "Jump");
	CHECK(plain.Category(leap) == "Moves");
	CHECK(plain.Category(hop).empty());
	CHECK(plain.Binding(leap.Bindings[0]) == written);
	CHECK(plain.Revision() == InputNames(world.Store).Revision());

	const ecs::Entity table = world.Make(
		ecs::Classes::Find(core::Name("LocalizationTable")),
		"Words",
		scene::LocalizationServiceOf(world.Store)
	);
	std::string rows = "Key,Source,de\ninput.Leap,Jump,Springen\ninput.Hop,Jump,Hopsen\n,Moves,Bewegung\n," +
					   space + ",Leertaste\n";
	REQUIRE(world.Store.SetProperty(table, core::Name("Value"), &rows, sizeof(rows)));
	const InputNames english(world.Store);
	CHECK(english.Revision() != plain.Revision());
	CHECK(english.Action(hop) == "Jump");

	REQUIRE(scene::SetViewerLocale(world.Store, "de"));
	const InputNames german(world.Store);
	CHECK(german.Revision() != english.Revision());
	CHECK(german.Action(leap) == "Springen");
	// Keys of their own tell two alike apart.
	CHECK(german.Action(hop) == "Hopsen");
	CHECK(german.Category(leap) == "Bewegung");
	CHECK(german.Control(FindControl("keyboard/space")) == "Leertaste");
	// The modifier has no row, and stays as it is.
	const std::string binding = german.Binding(leap.Bindings[0]);
	CHECK(binding.find("Leertaste") != std::string::npos);
	CHECK(binding.size() == written.size() - space.size() + std::string("Leertaste").size());
	// Names made earlier keep what they were made with.
	CHECK(english.Action(leap) == "Jump");
}
