// Signal Station (Interface.luau): the screen HUD card, the controls panel, the
// per-player list and the world collectors, each checked after the scene and
// its client companion have run.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.interface")
TEST_DEPENDS("engine.scripthost.scripting")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::examples::ExamplePath;

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	// Loads the scene as a host that also draws the screen, so the companion
	// runs and owns the handlers on the player's copy of the HUD.
	std::shared_ptr<engine::script::Runtime>
	LoadWithClient(Store &store, Scheduler &systems, std::string &error) {
		std::shared_ptr<engine::script::Runtime> runtime;
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		if (!engine::examples::LoadScene(
				store, systems, ExamplePath("Interface.luau"), error, &runtime, &limits
			))
			return nullptr;
		return runtime;
	}

	// The local player's viewer-local copy of the GUI element named `name`,
	// which is what a client script writes and the player's screen draws.
	Entity PlayerGuiElement(Store &store, std::string_view name) {
		const auto *local = store.Resource<engine::scene::LocalPlayer>();
		if (local == nullptr) return NULL_ENTITY;
		const Entity playerGui = store.FindFirstChild(local->Instance, "PlayerGui");
		Entity found = NULL_ENTITY;
		store.EachDescendant(playerGui, [&](Entity entity) {
			if (found == NULL_ENTITY && store.InstanceNameOf(entity) == Name(name) &&
				engine::gui::IsPlayerGuiCopy(store, entity))
				found = entity;
		});
		return found;
	}

	size_t CountPlayerGuiElements(Store &store, std::string_view name) {
		size_t found = 0;
		store.Each<const engine::gui::Element>([&](Entity entity, const engine::gui::Element &) {
			if (store.InstanceNameOf(entity) == Name(name) && engine::gui::IsPlayerGuiCopy(store, entity))
				found++;
		});
		return found;
	}

	Entity InWorkspace(Store &store, std::string_view name) {
		const Entity workspace = engine::scene::WorkspaceOf(store);
		return workspace == NULL_ENTITY ? NULL_ENTITY : store.FindFirstChild(workspace, name);
	}

	std::string TextOf(Store &store, Entity entity) {
		const auto *label = store.Get<engine::gui::Label>(entity);
		return label == nullptr ? std::string() : label->Text;
	}
}

TEST_CASE(
	"the interface HUD card builds, connects its buttons and closes alone",
	"[examples][scene][gui][interface]"
) {
	const StagedAssets assets;
	Store store("interface");
	Scheduler systems;

	std::string error;
	const auto runtime = LoadWithClient(store, systems, error);
	INFO(error);
	REQUIRE(runtime != nullptr);
	REQUIRE(runtime->Heartbeat(0.0f));
	INFO(runtime->LastError());

	CHECK(CountPlayerGuiElements(store, "Confirm") == 1);
	CHECK(CountPlayerGuiElements(store, "Cancel") == 1);
	for (int index = 1; index <= 6; index++) {
		CHECK(CountPlayerGuiElements(store, "Swatch" + std::to_string(index)) == 1);
	}
	const Entity dragSelector = PlayerGuiElement(store, "DragSelector");
	REQUIRE(dragSelector != NULL_ENTITY);
	const Entity dragDetector = store.FindFirstChild(dragSelector, "DragDetector");
	REQUIRE(dragDetector != NULL_ENTITY);
	CHECK(store.Get<engine::gui::DragDetector>(dragDetector) != nullptr);

	// The companion connected the buttons and wrote the click count onto the
	// player's copy.
	const Entity hint = PlayerGuiElement(store, "Hint");
	REQUIRE(hint != NULL_ENTITY);
	CHECK(TextOf(store, hint).find("0 clicks") != std::string::npos);

	engine::gui::Screen display;
	display.Width = 1920.0f;
	display.Height = 1080.0f;
	CHECK(engine::gui::Layout(store, display) > 0);

	// The list layout owns the height and the anchor keeps the card centred
	// vertically against the left edge.
	const Entity card = PlayerGuiElement(store, "Card");
	REQUIRE(card != NULL_ENTITY);
	const auto *cardElement = store.Get<engine::gui::Element>(card);
	REQUIRE(cardElement != nullptr);
	CHECK(cardElement->Automatic == engine::gui::AutomaticSize::Y);
	const auto *cardPlacement = store.Get<engine::gui::Resolved>(card);
	REQUIRE(cardPlacement != nullptr);
	CHECK(cardPlacement->AbsoluteSize.Y == Approx(402.0f));
	CHECK(cardPlacement->AbsolutePosition.X == Approx(16.0f));
	CHECK(cardPlacement->AbsolutePosition.Y == Approx((1080.0f - 402.0f) * 0.5f));

	const auto *placed = store.Get<engine::gui::Resolved>(hint);
	REQUIRE(placed != nullptr);
	CHECK(placed->Rendered);
	CHECK(placed->AbsoluteSize.X > 0.0f);
	REQUIRE(PlayerGuiElement(store, "Close") != NULL_ENTITY);

	// Disabling every copy of the card's collector stops its layout and leaves
	// the controls panel, a separate collector, on screen.
	size_t screens = 0;
	store.Each<engine::gui::Layer>([&](Entity entity, engine::gui::Layer &layer) {
		if (store.InstanceNameOf(entity) != Name("InterfaceExample")) return;
		CHECK(layer.Enabled);
		layer.Enabled = false;
		screens++;
	});
	REQUIRE(screens > 0);
	engine::gui::Layout(store, display);
	CHECK_FALSE(store.Get<engine::gui::Resolved>(hint)->Rendered);
	const Entity panel = PlayerGuiElement(store, "InteractionPanel");
	REQUIRE(panel != NULL_ENTITY);
	CHECK(store.Get<engine::gui::Resolved>(panel)->Rendered);
}

TEST_CASE(
	"the interface controls panel mounts labels, images and emulated buttons",
	"[examples][scene][gui][interface]"
) {
	const StagedAssets assets;
	Store store("interface_controls");
	Scheduler systems;

	std::string error;
	const auto runtime = LoadWithClient(store, systems, error);
	INFO(error);
	REQUIRE(runtime != nullptr);
	REQUIRE(runtime->Heartbeat(0.0f));
	INFO(runtime->LastError());

	const Entity panel = PlayerGuiElement(store, "InteractionPanel");
	const Entity textLabel = PlayerGuiElement(store, "ControlsTitle");
	const Entity imageLabel = PlayerGuiElement(store, "ImageLabel");
	const Entity textButton = PlayerGuiElement(store, "TextButton");
	const Entity imageButton = PlayerGuiElement(store, "ImageButton");
	const Entity textBox = PlayerGuiElement(store, "TextBox");
	const Entity status = PlayerGuiElement(store, "InteractionStatus");
	for (const Entity entity : {panel, textLabel, imageLabel, textButton, imageButton, textBox, status})
		REQUIRE(entity != NULL_ENTITY);

	const auto *picture = store.Get<engine::gui::Picture>(imageLabel);
	const auto *buttonImage = store.Get<engine::gui::Picture>(imageButton);
	REQUIRE(picture != nullptr);
	REQUIRE(buttonImage != nullptr);
	CHECK(TextOf(store, textLabel) == "CONTROLS");
	CHECK(picture->Image == Name("engine.Checker"));
	CHECK(TextOf(store, textButton) == "TEXT BUTTON");
	CHECK(buttonImage->Image == Name("engine.Checker"));
	CHECK(TextOf(store, textBox) == "TextBox component");

	// Both `EmulateClick` calls reached their handlers before anybody clicked.
	CHECK(TextOf(store, status) == "PASS  TextButton 1   ImageButton 1");
	CHECK(TextOf(store, PlayerGuiElement(store, "EventStatus")) == "READY");

	// Anchored to the bottom-right corner at a fixed size, which is what
	// `scripts/demos/ui-visual-report.py` measures.
	engine::gui::Screen display;
	display.Width = 1280.0f;
	display.Height = 720.0f;
	CHECK(engine::gui::Layout(store, display) > 0);
	const auto *placed = store.Get<engine::gui::Resolved>(panel);
	REQUIRE(placed != nullptr);
	CHECK(placed->Rendered);
	CHECK(placed->AbsolutePosition.X == Approx(1280.0f - 16.0f - 400.0f));
	CHECK(placed->AbsolutePosition.Y == Approx(720.0f - 16.0f - 340.0f));
}

TEST_CASE(
	"the interface world carries surface, billboard and nested viewport collectors",
	"[examples][scene][gui][interface]"
) {
	const StagedAssets assets;
	Store store("interface_world");
	Scheduler systems;

	std::string error;
	const auto runtime = LoadWithClient(store, systems, error);
	INFO(error);
	REQUIRE(runtime != nullptr);

	const Entity pane = InWorkspace(store, "SurfacePanel");
	const Entity marker = InWorkspace(store, "BillboardMarker");
	const Entity previewPane = InWorkspace(store, "ViewportPanel");
	REQUIRE(pane != NULL_ENTITY);
	REQUIRE(marker != NULL_ENTITY);
	REQUIRE(previewPane != NULL_ENTITY);
	REQUIRE(InWorkspace(store, "SpawnLocation") != NULL_ENTITY);

	const Entity surface = store.FindFirstChild(pane, "WorldControls");
	const Entity billboard = store.FindFirstChild(marker, "MarkerLabel");
	const Entity previewSurface = store.FindFirstChild(previewPane, "ViewportSurface");
	REQUIRE(surface != NULL_ENTITY);
	REQUIRE(billboard != NULL_ENTITY);
	REQUIRE(previewSurface != NULL_ENTITY);
	CHECK(store.Get<engine::gui::Surface>(surface) != nullptr);
	CHECK(store.Get<engine::gui::Billboard>(billboard) != nullptr);

	const Entity viewport = store.FindFirstChild(previewSurface, "NestedScene");
	REQUIRE(viewport != NULL_ENTITY);
	const auto *nested = store.Get<engine::gui::Viewport>(viewport);
	REQUIRE(nested != nullptr);
	CHECK(store.Get<engine::scene::Camera>(nested->CurrentCamera) != nullptr);
	const Entity previewWorld = store.FindFirstChild(viewport, "PreviewWorld");
	REQUIRE(previewWorld != NULL_ENTITY);
	CHECK(store.IsA(previewWorld, Classes::Find(Name("WorldRoot"))));
	CHECK(store.FindFirstChild(previewWorld, "PreviewFloor") != NULL_ENTITY);
	CHECK(store.FindFirstChild(previewWorld, "PreviewCube") != NULL_ENTITY);

	// The place is lit by the computed sky, atmosphere and clouds.
	const engine::scene::WorldLighting lighting = engine::scene::LightingOf(store);
	CHECK(lighting.EnvironmentState.HasAtmosphereCompute);
	CHECK(lighting.EnvironmentState.HasClouds);
	CHECK(lighting.EnvironmentState.Skybox == engine::scene::SkyboxSource::Compute);

	// The beacon the billboard labels moves on Heartbeat.
	const engine::core::Vector3 before = store.Get<engine::scene::Transform>(marker)->Frame.Position;
	for (int tick = 0; tick < 30; tick++)
		systems.Tick(store, 1.0f / 60.0f);
	const engine::core::Vector3 after = store.Get<engine::scene::Transform>(marker)->Frame.Position;
	CHECK(after.Y != Approx(before.Y));

	engine::gui::Screen display;
	display.Width = 1280.0f;
	display.Height = 720.0f;
	CHECK(engine::gui::Layout(store, display) > 0);
	const auto *placed = store.Get<engine::gui::Resolved>(viewport);
	REQUIRE(placed != nullptr);
	CHECK(placed->Rendered);
	CHECK(placed->AbsoluteSize.X == Approx(640.0f));
	CHECK(placed->AbsoluteSize.Y == Approx(360.0f));
}

TEST_CASE(
	"the interface player list names everybody in each player's own PlayerGui",
	"[examples][scene][players][interface]"
) {
	// The panel is built into each player's own `PlayerGui` rather than into
	// `StarterGui`, because `gui::ResetPlayerGui` clones the template at spawn
	// and a list built there is stale for ever after.
	const StagedAssets assets;
	Store store("interface_players");
	Scheduler systems;

	// Players before the script runs, which is how a hosted world is arranged:
	// the scene has to find whoever is already there.
	engine::scene::RegisterSceneComponents();
	engine::scene::InstallServices(store);
	const Entity first = engine::scene::AddPlayer(store, "Player1");
	const Entity second = engine::scene::AddPlayer(store, "Player2");
	REQUIRE(first != NULL_ENTITY);
	REQUIRE(second != NULL_ENTITY);

	std::string error;
	const auto runtime = LoadWithClient(store, systems, error);
	INFO(error);
	REQUIRE(runtime != nullptr);

	// Past the one-second repair clock. A stale table entry used to make that
	// path build another ScreenGui every time it ran.
	for (int tick = 0; tick < 70; tick++)
		systems.Tick(store, 1.0f / 60.0f);

	// The camera moving must not hide the list.
	const auto *active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	REQUIRE(active->Entity != NULL_ENTITY);
	store.Set<engine::scene::Transform>(
		active->Entity,
		engine::scene::Transform{engine::core::CFrame(engine::core::Vector3{18.0f, 9.0f, -24.0f})}
	);
	systems.Tick(store, 1.0f / 60.0f);

	for (const Entity player : {first, second}) {
		INFO(store.InstanceNameOf(player).Text());
		const Entity container = store.FindFirstChild(player, "PlayerGui");
		REQUIRE(container != NULL_ENTITY);

		// One panel per player, in that player's own container.
		size_t screens = 0;
		store.EachChild(container, [&](Entity child) {
			if (store.InstanceNameOf(child) == Name("PlayerList")) screens++;
		});
		CHECK(screens == 1);

		const Entity screen = store.FindFirstChild(container, "PlayerList");
		REQUIRE(screen != NULL_ENTITY);
		const auto *layer = store.Get<engine::gui::Layer>(screen);
		REQUIRE(layer != nullptr);
		CHECK(layer->Enabled);
		const Entity listCard = store.FindFirstChild(screen, "PlayerCard");
		REQUIRE(listCard != NULL_ENTITY);
		const Entity rows = store.FindFirstChild(listCard, "Rows");
		REQUIRE(rows != NULL_ENTITY);

		// Counted under this player's own panel, so the count means everybody
		// rather than somebody.
		size_t named = 0;
		store.EachChild(rows, [&](Entity row) {
			const Entity label = store.FindFirstChild(row, "Name");
			if (label == NULL_ENTITY) return;
			const std::string text = TextOf(store, label);
			if (text == "Player1" || text == "Player2") named++;
		});
		CHECK(named == 2);
	}
}
