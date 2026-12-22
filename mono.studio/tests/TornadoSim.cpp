#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Services.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <client/Scene.hpp>
#include <cmath>
#include <filesystem>
#include <studio/PlayLink.hpp>
#include <studio/Presentation.hpp>
#include <studio/Viewports.hpp>

TEST_SUITE_ID("studio.tornado-sim")
TEST_DEPENDS("engine.examples.tornado-sim")

namespace {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	constexpr float FRAME_SECONDS = 1.0f / 60.0f;
	// How far the storm may travel between a client script's frame and a check after it.
	constexpr float STORM_STEP_METRES = 0.5f;

	Entity StormVortex(const Store &store) {
		const auto lighting = engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("Lighting")));
		const auto vortex = store.FindFirstChild(lighting, "Tornado Vortex", true);
		REQUIRE(vortex != engine::ecs::NULL_ENTITY);
		return vortex;
	}

	double StormSeconds(const Store &store) {
		const auto layer = engine::scene::WeatherLayerOf(store, StormVortex(store));
		REQUIRE(layer != engine::ecs::NULL_ENTITY);
		return engine::scene::WeatherSeconds(engine::scene::WeatherClockOf(store, layer));
	}

	engine::core::Vector3 StormPosition(const Store &store) {
		const auto field = engine::scene::VortexFieldOf(store, StormVortex(store));
		REQUIRE(field.has_value());
		return field->CentreMetres;
	}

	struct TornadoFixture {
		std::filesystem::path PreviousAssets = engine::core::Paths::Assets();
		engine::world::Universe Worlds;
		engine::world::WorldId Authority;
		studio::PlayLink Link;
		std::shared_ptr<engine::script::Runtime> AuthorityRuntime;

		TornadoFixture() {
			engine::parallel::Jobs::Start(1);
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
			const auto demo =
				engine::examples::DemosLoader().Find(engine::examples::DemoKind::World, "TornadoSim.aworld");
			REQUIRE(demo.has_value());
			std::string failure;
			Authority = engine::game::ImportWorld(Worlds, demo->Path, {}, failure);
			INFO(failure);
			REQUIRE(Authority.IsValid());
			Worlds.Enter(Authority, [&](Store &store, engine::ecs::Scheduler &systems) {
				client::InstallPresentation(store, systems);
				engine::physics::PreparePhysicsWorld(store);
				engine::physics::RegisterPhysicsSystems(systems);
				engine::weather::RegisterWeatherClockSystem(systems);
				engine::game::RecordBuiltinCollisionShapes(store);
				REQUIRE(
					studio::CreateRuntimeCamera(store, studio::DefaultViewportCamera()) !=
					engine::ecs::NULL_ENTITY
				);
				engine::script::RuntimeLimits limits;
				limits.Role = {.Server = true, .Client = true, .Studio = true};
				AuthorityRuntime = engine::game::StartWorldScripts(store, systems, limits, failure);
				INFO(failure);
				REQUIRE(AuthorityRuntime != nullptr);
				REQUIRE(failure.empty());
			});
			REQUIRE(Link.Start(Worlds, Authority, 60, failure));
			INFO(failure);
			REQUIRE(failure.empty());
			Step(90);
		}

		~TornadoFixture() {
			AuthorityRuntime.reset();
			Link.Stop(Worlds);
			engine::core::Paths::SetAssetsOverride(PreviousAssets);
			engine::parallel::Jobs::Stop();
		}

		void Step(int ticks) {
			for (int tick = 0; tick < ticks; ++tick) {
				Link.Step(Worlds, [&](engine::world::WorldId world) {
					return world == Authority ? AuthorityRuntime.get() : nullptr;
				});
				Worlds.Tick(FRAME_SECONDS);
				Worlds.Present(Link.ReplicaWorld(), FRAME_SECONDS, 1);
				INFO(AuthorityRuntime->LastError());
				REQUIRE(AuthorityRuntime->LastError().empty());
			}
		}
	};
}

TEST_CASE("Tornado Studio Play runs replicated state and local visual layers", "[slow][studio][tornado]") {
	TornadoFixture fixture;
	Entity camera;
	fixture.Worlds.Enter(fixture.Link.ReplicaWorld(), [&](Store &store) {
		CHECK(StormSeconds(store) > 0.0);
		const auto local = store.Resource<engine::scene::LocalPlayer>();
		const auto player = local != nullptr ? local->Instance : engine::ecs::NULL_ENTITY;
		const auto scripts = store.FindFirstChild(player, "PlayerScripts");
		const auto client = store.FindFirstChild(scripts, "TornadoClient", true);
		const auto selected = engine::script::ClientScriptsIn(store);
		REQUIRE(client != engine::ecs::NULL_ENTITY);
		CHECK(store.ParentOf(client) == scripts);
		CHECK(engine::scene::PlayerOwning(store, client) == player);
		CHECK(std::find(selected.begin(), selected.end(), client) != selected.end());
		CHECK(store.Get<engine::script::Program>(client) != nullptr);
		CHECK_FALSE(store.Has<engine::script::Disabled>(client));
		const auto workspace = engine::scene::WorkspaceOf(store);
		const auto prairie = store.FindFirstChild(workspace, "Storm Prairie", true);
		REQUIRE(prairie != engine::ecs::NULL_ENTITY);
		CHECK(Store::IsPredicted(prairie));
		CHECK(store.Has<engine::ecs::ClientLocal>(prairie));
		// The storm's volumes are the server's.
		for (const char *name : {"Tornado Funnel", "Tornado Dust Skirt"}) {
			INFO(name);
			const auto volume = store.FindFirstChild(workspace, name, true);
			REQUIRE(volume != engine::ecs::NULL_ENTITY);
			CHECK_FALSE(Store::IsPredicted(volume));
			REQUIRE(store.Get<engine::scene::Volume>(volume) != nullptr);
			CHECK(store.Get<engine::scene::Volume>(volume)->Density > 0.0f);
		}
		const auto playerGui = store.FindFirstChild(fixture.Link.Player(), "PlayerGui");
		REQUIRE(playerGui != engine::ecs::NULL_ENTITY);
		const auto panel = store.FindFirstChild(playerGui, "TornadoSimPanel", true);
		REQUIRE(panel != engine::ecs::NULL_ENTITY);
		CHECK(Store::IsPredicted(panel));
		REQUIRE(store.FindFirstChild(panel, "CAM ORBIT", true) != engine::ecs::NULL_ENTITY);
		REQUIRE(store.FindFirstChild(panel, "P50M", true) != engine::ecs::NULL_ENTITY);
		const auto *active = store.Resource<engine::scene::ActiveCamera>();
		REQUIRE(active != nullptr);
		camera = active->Entity;
		REQUIRE(store.Alive(camera));
		CHECK(Store::IsPredicted(camera));
		CHECK(store.InstanceNameOf(camera).Text() == "Camera");
		CHECK(store.Get<engine::scene::Camera>(camera)->Type == engine::scene::CameraType::Scriptable);
		const auto *placed = store.Get<engine::scene::Transform>(camera);
		REQUIRE(placed != nullptr);
		const auto stormOffset = StormPosition(store) - engine::core::Vector3{0, 0, 95};
		const auto expectedCamera = engine::core::CFrame::LookAt(
			engine::core::Vector3{-255, 125, -285} + stormOffset,
			engine::core::Vector3{240, 65, 95} + stormOffset
		);
		CHECK_THAT(
			placed->Frame.Position.X, Catch::Matchers::WithinAbs(expectedCamera.Position.X, STORM_STEP_METRES)
		);
		CHECK_THAT(placed->Frame.Position.Y, Catch::Matchers::WithinAbs(expectedCamera.Position.Y, .01f));
		CHECK_THAT(
			placed->Frame.Position.Z, Catch::Matchers::WithinAbs(expectedCamera.Position.Z, STORM_STEP_METRES)
		);
		CHECK((placed->Frame.LookVector() - expectedCamera.LookVector()).Magnitude() < .0001f);
		engine::render::WorldViewFrame frame;
		engine::render::CollectWorldView(store, fixture.Worlds.NameOf(fixture.Link.ReplicaWorld()), frame);
		CHECK(std::any_of(frame.Instances.begin(), frame.Instances.end(), [&](const auto &instance) {
			return instance.Source == prairie.Id;
		}));
		const auto gpuParticles = store.FindFirstChild(workspace, "TornadoParticles", true);
		REQUIRE(gpuParticles != engine::ecs::NULL_ENTITY);
		const auto *field = store.Get<engine::scene::GpuParticleField>(gpuParticles);
		REQUIRE(field != nullptr);
		CHECK(field->Styles[0].Size > field->Styles[1].Size);
		REQUIRE(frame.GpuParticles.has_value());
		CHECK(frame.GpuParticles->Source == gpuParticles);
		CHECK(frame.GpuParticles->Vortex == engine::render::VortexParticles::Generated);
		CHECK(frame.GpuParticles->VortexCount == 1);

		engine::render::View view;
		view.CameraFrame = placed->Frame;
		view.Camera = *store.Get<engine::scene::Camera>(camera);
		view.Instances = frame.Instances;
		engine::render::WorldCameraFrame layers;
		engine::render::CollectWorldCamera(store, view, {1600, 1000}, layers);
		size_t cloud = 0, debris = 0;
		for (size_t index = 0; index < layers.VolumeCount; index++) {
			if (!layers.Volumes[index].Vortex.has_value()) continue;
			(layers.Volumes[index].VortexDebris ? debris : cloud)++;
		}
		CHECK(cloud == 1);
		CHECK(debris == 1);
	});
	// The storm moves by its clock alone: nothing it is drawn from is written while it travels.
	uint64_t vortexRevision = 0, fieldRevision = 0;
	engine::core::Vector3 initialFoot;
	fixture.Worlds.Enter(fixture.Authority, [&](const Store &store) {
		vortexRevision = store.ComponentChangeVersion<engine::scene::WeatherVortex>();
		fieldRevision = store.ComponentChangeVersion<engine::scene::GpuParticleField>();
		initialFoot = StormPosition(store);
	});
	fixture.Step(30);
	fixture.Worlds.Enter(fixture.Authority, [&](const Store &store) {
		CHECK(store.ComponentChangeVersion<engine::scene::WeatherVortex>() == vortexRevision);
		CHECK(store.ComponentChangeVersion<engine::scene::GpuParticleField>() == fieldRevision);
		CHECK((StormPosition(store) - initialFoot).Magnitude() > 1.0f);
	});
	fixture.Worlds.Enter(fixture.Link.ReplicaWorld(), [&](const Store &store) {
		// The replica's clock follows real time between anchors, so only the authority's travel is exact.
		CHECK(StormSeconds(store) > 0.0);
		CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == camera);
	});
	Entity controlDriver;
	fixture.Worlds.Enter(fixture.Link.ReplicaWorld(), [&](Store &store) {
		const auto playerScripts = store.FindFirstChild(fixture.Link.Player(), "PlayerScripts");
		const auto driver = store.CreatePredictedInstance(engine::script::LocalScriptClass(), "ControlProbe");
		controlDriver = driver;
		store.Set(driver, engine::ecs::ClientLocal{});
		REQUIRE(store.SetParent(driver, playerScripts));
		engine::script::SetSourcePath(store, driver, Name("tornado-control-probe.luau"));
		store.Set(driver, engine::script::Program{Name("tornado-control-probe.luau"), R"(
local panel = game:GetService('Players').LocalPlayer.PlayerGui:FindFirstChild("TornadoSimPanel", true)
assert(panel ~= nil)
panel:FindFirstChild("P50M", true):EmulateClick()
panel:FindFirstChild("CAM ORBIT", true):EmulateClick()
script:SetAttribute("ControlsInvoked", true)
)"});
		Name path;
		std::string program;
		std::string error;
		const bool ready = engine::script::ReadProgram(store, driver, path, program, error);
		INFO(error);
		REQUIRE(ready);
		REQUIRE_FALSE(program.empty());
		const auto selected = engine::script::ClientScriptsIn(store);
		REQUIRE(std::find(selected.begin(), selected.end(), driver) != selected.end());
	});
	fixture.Step(30);
	fixture.Worlds.Enter(fixture.Link.ReplicaWorld(), [&](Store &store) {
		engine::ecs::AttributeValue invoked;
		REQUIRE(engine::ecs::GetAttribute(store, controlDriver, Name("ControlsInvoked"), invoked));
		CHECK(invoked.Bool);
		CHECK_FALSE(store.Has<engine::script::Disabled>(controlDriver));
		CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == camera);
		const auto *placed = store.Get<engine::scene::Transform>(camera);
		REQUIRE(placed != nullptr);
		const auto orbitCentre = StormPosition(store);
		CHECK_THAT(placed->Frame.Position.Y, Catch::Matchers::WithinAbs(72.0f + orbitCentre.Y, .01f));
		const auto orbitOffset = placed->Frame.Position - orbitCentre;
		CHECK_THAT(
			std::hypot(orbitOffset.X, orbitOffset.Z), Catch::Matchers::WithinAbs(205.0f, STORM_STEP_METRES)
		);
		engine::render::WorldViewFrame frame;
		engine::render::CollectWorldView(store, fixture.Worlds.NameOf(fixture.Link.ReplicaWorld()), frame);
		REQUIRE(frame.GpuParticles.has_value());
		CHECK(frame.GpuParticles->Field.RequestedCount == 50'000'000);
	});
	fixture.Worlds.Enter(fixture.Authority, [&](const Store &store) {
		const auto particles =
			store.FindFirstChild(engine::scene::WorkspaceOf(store), "TornadoParticles", true);
		REQUIRE(store.Get<engine::scene::GpuParticleField>(particles) != nullptr);
		CHECK(store.Get<engine::scene::GpuParticleField>(particles)->RequestedCount == 50'000'000);
	});
}
