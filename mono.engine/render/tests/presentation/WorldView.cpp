#include <engine/core/Bytes.hpp>
#include <engine/core/Clock.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/environment/LightEmitter.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/LocalLight.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/weather/StatefulRuntime.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

TEST_SUITE_ID("engine.render.worldview")
TEST_DEPENDS("engine.render.worldpresentation")
TEST_DEPENDS("engine.render.spatialcanvas")
TEST_DEPENDS("engine.scene.lighting-effects")
TEST_DEPENDS("engine.weather.statefulruntime")
TEST_TIER("fast")

using namespace engine;

namespace {
	ecs::Entity AddStatefulWeather(ecs::Store &store, const weather::StatefulWeatherCheckpoint &checkpoint) {
		scene::InstallServices(store);
		const auto lighting = scene::ServiceOf(store, ecs::Classes::Find(core::Name("Lighting")));
		const auto provider =
			store.CreateInstance(ecs::Classes::Find(core::Name("WeatherCompute")), "Weather");
		REQUIRE(store.SetParent(provider, lighting));
		auto controls = *store.Get<scene::WeatherCompute>(provider);
		controls.Mode = scene::WeatherMode::Stateful;
		controls.DefinitionRevision = checkpoint.Revision;
		store.Set(provider, controls);
		scene::WeatherClock clock;
		clock.Epoch = checkpoint.Epoch;
		store.Set(provider, clock);
		store.Set(provider, checkpoint);
		return provider;
	}

	void RegisterViewClasses() {
		scene::RegisterSceneClasses();
		effects::RegisterEffectClasses();
		gui::RegisterGuiClasses();
		render::RegisterPresentationComponents();
		weather::RegisterWeatherRuntimeComponents();
		weather::RegisterStatefulWeatherComponents();
	}
	ecs::Entity PartAt(ecs::Store &store, core::Vector3 position) {
		scene::PartDesc part;
		part.Frame.Position = position;
		return scene::MakePart(store, part);
	}
}

TEST_CASE(
	"lighting effect edits refresh owned presentation data in the same frame",
	"[render][world-view][lighting-effects]"
) {
	RegisterViewClasses();
	ecs::Store store("lighting-effects");
	const auto workspace = scene::InstallServices(store);
	const auto lighting = scene::ServiceOf(store, ecs::Classes::Find(core::Name("Lighting")));
	render::WorldViewFrame frame;
	render::View view;
	view.OverrideLighting = true;
	view.Grid.Enabled = true;
	const auto collect = [&] {
		render::CollectWorldView(store, core::Name("lighting-effects"), frame);
		view.Lighting = frame.Lighting;
		return render::ScenePresentationSignaturesOf(view, {}).Objects;
	};
	const auto exercise =
		[&]<typename Effect>(
			const char *className, const char *property, float editedValue, Effect active, auto readValue
		) {
			CAPTURE(className);
			const auto baseline = collect();
			const auto child = store.CreateInstance(ecs::Classes::Find(core::Name(className)), "Effect");
			store.Set(child, active);
			CHECK(collect() == baseline);
			REQUIRE(store.SetParent(child, lighting));
			auto enabled = collect();
			CHECK(enabled != baseline);
			CHECK(readValue(frame.Lighting) == readValue(scene::LightingOf(store)));
			const auto retained = frame.Lighting;
			REQUIRE(store.SetProperty(child, core::Name(property), &editedValue, sizeof(editedValue)));
			CHECK(readValue(frame.Lighting) == readValue(retained));
			const auto edited = collect();
			CHECK(edited != enabled);
			CHECK(readValue(frame.Lighting) == editedValue);
			enabled = edited;
			const auto editedLighting = frame.Lighting;
			const bool disabled = false;
			REQUIRE(store.SetProperty(child, core::Name("Enabled"), &disabled, sizeof(disabled)));
			CHECK(readValue(frame.Lighting) == readValue(editedLighting));
			CHECK(collect() == baseline);
			const bool enable = true;
			REQUIRE(store.SetProperty(child, core::Name("Enabled"), &enable, sizeof(enable)));
			CHECK(collect() == enabled);
			REQUIRE(store.SetParent(child, workspace));
			CHECK(collect() == baseline);
			REQUIRE(store.SetParent(child, lighting));
			CHECK(collect() == enabled);
			store.DestroyInstance(child);
			CHECK(collect() == baseline);
		};
	exercise("BloomEffect", "Intensity", 0.75f, scene::BloomEffect{.Intensity = 0.5f}, [](const auto &state) {
		return state.BloomIntensity;
	});
	exercise(
		"DepthOfFieldEffect",
		"Intensity",
		0.75f,
		scene::DepthOfFieldEffect{.Intensity = 0.5f},
		[](const auto &state) { return state.DepthOfFieldIntensity; }
	);
	exercise(
		"GodRaysEffect", "Intensity", 0.75f, scene::GodRaysEffect{.Intensity = 0.5f}, [](const auto &state) {
			return state.GodRayIntensity;
		}
	);
	exercise("FogEffect", "End", 50.0f, scene::FogEffect{.Start = 5.0f, .End = 40.0f}, [](const auto &state) {
		return state.FogEnd;
	});
	exercise(
		"FogEffect", "HazeDistance", 900.0f, scene::FogEffect{.HazeDistance = 400.0f}, [](const auto &state) {
			return state.HazeDistance;
		}
	);
}

TEST_CASE(
	"generic GPU fields collect owned samples and nearest vector fields", "[render][world-view][particles]"
) {
	RegisterViewClasses();
	ecs::Store store("generic-field");
	const auto vector = store.CreateInstance(ecs::Classes::Find(core::Name("VectorField3D")), "Wind");
	scene::VectorField3D wind;
	wind.Vector = {3, 4, 5};
	store.Set(vector, wind);
	const auto field = store.CreateInstance(ecs::Classes::Find(core::Name("GpuParticleField")), "Particles");
	REQUIRE(store.SetParent(field, vector));
	scene::GpuParticleField authored;
	authored.SpawnSamples.push_back({{1, 2, 3}, 10, {4, 5, 6}, 1});
	store.Set(field, authored);
	store.Set(field, scene::Transform{core::CFrame{core::Vector3{7, 8, 9}}});
	render::WorldViewFrame frame;
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	REQUIRE(frame.GpuParticles);
	CHECK(frame.GpuParticles->Frame.Position == core::Vector3{7, 8, 9});
	CHECK(frame.GpuParticles->ForceField.Source == vector);
	CHECK(frame.GpuParticles->ForceField.Vector == core::Vector3{3, 4, 5});
	CHECK(frame.GpuParticles->Field.SpawnSamples == authored.SpawnSamples);
	CHECK(frame.GpuParticles->Source == field);
	REQUIRE(frame.GpuParticles->DefinitionRevision != 0);
	render::View view;
	view.GpuParticles = frame.GpuParticles;
	const auto signature = [&] { return render::ScenePresentationSignaturesOf(view, {}).Particles; };
	const auto original = signature();
	const uint64_t unchangedBytes = frame.CopiedParticleSampleBytes;
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	view.GpuParticles = frame.GpuParticles;
	CHECK(signature() == original);
	CHECK(frame.CopiedParticleSampleBytes == unchangedBytes);
	authored.SpawnSamples[0].Position.X = 99;
	store.Set(field, authored);
	CHECK(frame.GpuParticles->Field.SpawnSamples[0].Position.X == 1);
	const uint64_t beforeSampleEdit = frame.CopiedParticleSampleBytes;
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	CHECK(
		frame.CopiedParticleSampleBytes ==
		beforeSampleEdit + authored.SpawnSamples.size() * sizeof(scene::GpuParticleSpawnSample)
	);
	CHECK(frame.GpuParticles->Field.SpawnSamples[0].Position.X == 99);
	CHECK(view.GpuParticles->Field.SpawnSamples[0].Position.X == 1);
	view.GpuParticles = frame.GpuParticles;
	CHECK(signature() != original);
	const auto editedSamples = signature();
	auto style = authored.Styles[0];
	style.Size = 5;
	REQUIRE(scene::SetGpuParticleStyle(store, field, 0, style));
	const uint64_t beforeStyleEdit = frame.CopiedParticleSampleBytes;
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	CHECK(
		frame.CopiedParticleSampleBytes ==
		beforeStyleEdit + authored.SpawnSamples.size() * sizeof(scene::GpuParticleSpawnSample)
	);
	view.GpuParticles = frame.GpuParticles;
	CHECK(signature() != editedSamples);
	const auto editedStyle = signature();
	wind.Tangential = 50;
	store.Set(vector, wind);
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	view.GpuParticles = frame.GpuParticles;
	CHECK(signature() != editedStyle);
	const auto editedFlow = signature();
	store.AdvanceTick(1.0f / 60.0f);
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	view.GpuParticles = frame.GpuParticles;
	CHECK(signature() != editedFlow);
	const auto advanced = signature();
	store.SetFrame(1.0f / 60.0f, 1);
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	view.GpuParticles = frame.GpuParticles;
	CHECK(signature() == advanced);

	auto currentField = *store.Get<scene::GpuParticleField>(field);
	currentField.Enabled = false;
	store.Set(field, currentField);
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	CHECK_FALSE(frame.GpuParticles);
	REQUIRE(view.GpuParticles);
	CHECK(view.GpuParticles->Field.Enabled);
	CHECK(view.GpuParticles->Field.SpawnSamples[0].Position.X == 99);

	currentField.Enabled = true;
	store.Set(field, currentField);
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	REQUIRE(frame.GpuParticles);
	CHECK(frame.GpuParticles->Field.SpawnSamples == currentField.SpawnSamples);
	CHECK(frame.GpuParticles->Field.Styles[0].Size == 5);
	CHECK(frame.GpuParticles->ForceField.Tangential == 50);

	currentField.Enabled = false;
	store.Set(field, currentField);
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	CHECK_FALSE(frame.GpuParticles);
	const auto replacement =
		store.CreateInstance(ecs::Classes::Find(core::Name("GpuParticleField")), "Replacement");
	scene::GpuParticleField replacementField;
	replacementField.SpawnSamples.push_back({{8, 9, 10}, 12, {1, 1, 1}, 1});
	store.Set(replacement, replacementField);
	store.Set(replacement, scene::Transform{core::CFrame{core::Vector3{2, 3, 4}}});
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	REQUIRE(frame.GpuParticles);
	CHECK(frame.GpuParticles->Source == replacement);
	CHECK(frame.GpuParticles->Field.SpawnSamples == replacementField.SpawnSamples);
	store.Destroy(replacement);
	render::CollectWorldView(store, core::Name("generic-field"), frame);
	CHECK_FALSE(frame.GpuParticles);
}

TEST_CASE(
	"generic GPU field samples refresh when the source store changes", "[render][world-view][particles]"
) {
	RegisterViewClasses();
	ecs::Store first("generic-field-first");
	const auto firstField =
		first.CreateInstance(ecs::Classes::Find(core::Name("GpuParticleField")), "Particles");
	scene::GpuParticleField firstDefinition;
	firstDefinition.SpawnSamples.push_back({{1, 2, 3}, 10, {4, 5, 6}, 1});
	first.Set(firstField, firstDefinition);
	first.Set(firstField, scene::Transform{});

	render::WorldViewFrame frame;
	render::CollectWorldView(first, core::Name("same-owner"), frame);
	REQUIRE(frame.GpuParticles);
	const ecs::Entity firstSource = frame.GpuParticles->Source;

	ecs::Store second("generic-field-second");
	const auto secondField =
		second.CreateInstance(ecs::Classes::Find(core::Name("GpuParticleField")), "Particles");
	scene::GpuParticleField secondDefinition;
	secondDefinition.SpawnSamples.push_back({{9, 8, 7}, 11, {6, 5, 4}, 1});
	second.Set(secondField, secondDefinition);
	second.Set(secondField, scene::Transform{});
	CHECK(secondField == firstSource);
	const uint64_t beforeWorldSwitch = frame.CopiedParticleSampleBytes;
	render::CollectWorldView(second, core::Name("same-owner"), frame);
	REQUIRE(frame.GpuParticles);
	CHECK(frame.GpuParticles->Source == secondField);
	CHECK(frame.GpuParticles->Field.SpawnSamples == secondDefinition.SpawnSamples);
	CHECK(
		frame.CopiedParticleSampleBytes ==
		beforeWorldSwitch + secondDefinition.SpawnSamples.size() * sizeof(scene::GpuParticleSpawnSample)
	);
}

TEST_CASE(
	"current-tick draw collection ignores a stale presentation alpha", "[render][world-view][data-capture]"
) {
	RegisterViewClasses();
	ecs::Store store("current-tick-draw");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity part = PartAt(store, {10, 0, 0});
	REQUIRE(store.SetParent(part, workspace));
	REQUIRE(scene::SyncRendered(store) == 1);
	render::CollectInstances(store);
	const auto *previous = store.Get<scene::PreviousTransform>(part);
	REQUIRE(previous != nullptr);
	auto currentTickPrevious = *previous;
	currentTickPrevious.Frame.Position = {0, 0, 0};
	store.Set(part, currentTickPrevious);
	store.SetFrame(0.25f, 0.25f);
	const ecs::WorldTime before = store.Time();
	core::ByteWriter snapshotBefore;
	REQUIRE(store.Save(snapshotBefore));

	render::CollectInstances(store);
	const auto *interpolated = store.Resource<render::DrawList>();
	REQUIRE(interpolated != nullptr);
	REQUIRE(interpolated->Instances.size() == 1);
	CHECK(interpolated->Instances.front().Frame.Position.X == 2.5f);

	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	const auto *current = store.Resource<render::DrawList>();
	REQUIRE(current != nullptr);
	REQUIRE(current->Instances.size() == 1);
	CHECK(current->Instances.front().Frame.Position.X == 10.0f);
	const ecs::WorldTime after = store.Time();
	CHECK(after.Tick == before.Tick);
	CHECK(after.Elapsed == before.Elapsed);
	CHECK(after.Alpha == before.Alpha);
	core::ByteWriter snapshotAfter;
	REQUIRE(store.Save(snapshotAfter));
	CHECK(snapshotAfter.Bytes().size() == snapshotBefore.Bytes().size());
	CHECK(
		std::equal(
			snapshotAfter.Bytes().begin(),
			snapshotAfter.Bytes().end(),
			snapshotBefore.Bytes().begin(),
			snapshotBefore.Bytes().end()
		)
	);
}

TEST_CASE(
	"foreign world interface keeps spatial and player screen ownership separate", "[render][world-view]"
) {
	struct Hook : render::FrameOverlayHook {
		bool Ready = true;
		bool Layers = true;
		bool Overlay = false;
		const render::WorldInterfaceCapture *LastCapture = nullptr;
		size_t LastBatch = 0;
		uint32_t Preparations = 0, WorldDraws = 0, ScreenDraws = 0;
		bool Prepare(void *) override {
			++Preparations;
			return Ready;
		}
		bool AffectsScene() const override {
			return true;
		}
		bool HasWorldOverlay() const override {
			return Overlay;
		}
		bool SupportsWorldLayers() const override {
			return Layers;
		}
		size_t WorldBatchCount() const override {
			return 3;
		}
		uint32_t RecordWorldBatch(const render::WorldInterfaceCapture &capture, size_t batch) override {
			LastCapture = &capture;
			LastBatch = batch;
			return 2;
		}
		uint32_t
		RecordWorld(const render::WorldInterfaceCapture &, bool, render::WorldColourTarget) override {
			++WorldDraws;
			return 7;
		}
		void Record(void *, void *) override {
			++ScreenDraws;
		}
	};
	Hook spatial, screen;
	render::WorldViewInterface composed(&spatial, &screen);
	const auto recordWorld = [](render::WorldViewInterface &hook) {
		render::WorldInterfaceCapture capture;
		capture.Width = capture.Height = 10;
		return hook.RecordWorld(capture, true, render::WorldColourTarget::Display);
	};
	CHECK(composed.AffectsScene());
	const render::WorldInterfaceCapture capture;
	CHECK(composed.WorldBatchCount() == 0);
	CHECK(composed.RecordWorldBatch(capture, 1) == 0);
	REQUIRE(composed.Prepare(nullptr));
	CHECK(composed.SupportsWorldLayers());
	CHECK_FALSE(composed.HasWorldOverlay());
	spatial.Overlay = true;
	CHECK(composed.HasWorldOverlay());
	spatial.Overlay = false;
	CHECK(composed.WorldBatchCount() == 3);
	CHECK(composed.RecordWorldBatch(capture, 1) == 2);
	CHECK(spatial.LastCapture == &capture);
	CHECK(spatial.LastBatch == 1);
	CHECK(screen.LastCapture == nullptr);
	spatial.Layers = false;
	CHECK_FALSE(composed.SupportsWorldLayers());
	spatial.Layers = true;
	CHECK(recordWorld(composed) == 7);
	composed.Record(nullptr, nullptr);
	CHECK(spatial.WorldDraws == 1);
	CHECK(spatial.ScreenDraws == 0);
	CHECK(screen.WorldDraws == 0);
	CHECK(screen.ScreenDraws == 1);
	spatial.Ready = false;
	REQUIRE(composed.Prepare(nullptr));
	CHECK(composed.WorldBatchCount() == 0);
	CHECK(composed.RecordWorldBatch(capture, 2) == 0);
	CHECK(spatial.LastBatch == 1);
	CHECK(recordWorld(composed) == 0);
	composed.Record(nullptr, nullptr);
	CHECK(screen.ScreenDraws == 2);
	screen.Ready = false;
	CHECK_FALSE(composed.Prepare(nullptr));
	CHECK(recordWorld(composed) == 0);
	composed.Record(nullptr, nullptr);
	CHECK(screen.ScreenDraws == 2);
	CHECK(spatial.Preparations == 3);
	CHECK(screen.Preparations == 3);

	spatial.Ready = true;
	render::WorldViewInterface shared(&spatial, &spatial);
	REQUIRE(shared.Prepare(nullptr));
	CHECK(shared.SupportsWorldLayers());
	CHECK(shared.WorldBatchCount() == 3);
	CHECK(shared.RecordWorldBatch(capture, 2) == 2);
	CHECK(spatial.LastBatch == 2);
	CHECK(spatial.Preparations == 4);
	CHECK(recordWorld(shared) == 7);
	shared.Record(nullptr, nullptr);
	CHECK(spatial.ScreenDraws == 1);
	render::WorldViewInterface empty(nullptr, nullptr);
	CHECK_FALSE(empty.Prepare(nullptr));
	CHECK(empty.LayerAvailability(render::OverlayLayer::Screen) == render::OverlayRecordStatus::Failed);
	CHECK(empty.LayerAvailability(render::OverlayLayer::Spatial) == render::OverlayRecordStatus::Failed);
	CHECK(empty.LayerContent(render::OverlayLayer::Screen) == render::OverlayLayerContent::Empty);
	CHECK(empty.LayerContent(render::OverlayLayer::Spatial) == render::OverlayLayerContent::Empty);
	CHECK(empty.PreparationStatus() == render::OverlayRecordStatus::Complete);
	CHECK(empty.PreparedEmpty());
	uint32_t emptyDraws = 1;
	CHECK(
		empty.RecordWorldChecked(capture, false, render::WorldColourTarget::Display, emptyDraws) ==
		render::OverlayRecordStatus::Complete
	);
	CHECK(emptyDraws == 0);
	CHECK(empty.RecordChecked(nullptr, nullptr) == render::OverlayRecordStatus::Complete);
	CHECK_FALSE(empty.AffectsScene());
	CHECK(empty.SupportsWorldLayers());
	CHECK(empty.WorldBatchCount() == 0);
	CHECK(empty.RecordWorldBatch(capture, 0) == 0);
	CHECK(recordWorld(empty) == 0);
	empty.Record(nullptr, nullptr);
}

TEST_CASE("world view owns a published replica pose and particle inputs", "[render][world-view]") {
	RegisterViewClasses();
	render::WorldViewFrame frame;
	{
		ecs::Store store("observed-source");
		const auto workspace = scene::InstallServices(store);
		const auto part = PartAt(store, {100, 0, 0});
		REQUIRE(store.SetParent(part, workspace));
		render::DrawList draw;
		draw.Instances.emplace_back();
		draw.Instances.back().Source = part.Id;
		draw.Instances.back().Frame.Position = {1, 2, 3};
		draw.JointFrames.emplace_back(core::Vector3(4, 5, 6));
		store.SetResource(std::move(draw));
		store.SetResource(scene::Sun{{0, 0, 1}, {.2f, .3f, .4f}});
		const auto emitter =
			store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")), "ObservedEmitter");
		REQUIRE(store.SetParent(emitter, part));
		auto emission = *store.Get<effects::ParticleEmitter>(emitter);
		emission.Rate = 0;
		emission.Lifetime = core::NumberRange(10, 10);
		store.Set(emitter, emission);
		effects::InstallParticles(store, 128);
		store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
		REQUIRE(effects::EmitParticles(store, emitter, 1));
		REQUIRE(effects::RefreshEmitters(store) == 1);
		store.AdvanceTick(.1);
		render::CollectWorldView(store, core::Name("source"), frame);
		REQUIRE(frame.Particles.Batches.size() == 1);
		CHECK(frame.Particles.Batches[0].SourceWorld == core::Name(store.Name()));
		CHECK(frame.Particles.Detached);
		CHECK(frame.Particles.Batches[0].Block == &frame.Particles.Blocks[0]);
		CHECK(frame.Particles.Batches[0].Block != &store.Resource<effects::ParticleSystem>()->Blocks[0]);
		CHECK(frame.Identity == store.Identity());
		CHECK(frame.Tick == store.Time().Tick);
		CHECK(frame.Seconds == store.Time().Elapsed);
		CHECK(frame.ParticleDelta == store.Time().Delta);
		store.AdvanceTick(.1f);
		render::CollectWorldView(store, core::Name("source"), frame);
		CHECK(frame.ParticleDelta == store.Time().Delta);
		render::CollectWorldView(store, core::Name("source"), frame);
		CHECK(frame.ParticleDelta == 0.0f);
	}
	// Store destruction must not invalidate the render packet.
	REQUIRE(frame.Instances.size() == 1);
	CHECK(frame.Instances[0].Frame.Position == core::Vector3(1, 2, 3));
	REQUIRE(frame.Joints.size() == 1);
	CHECK(frame.Joints[0].Position == core::Vector3(4, 5, 6));
	CHECK(frame.Lighting.Ambient == core::Color3(.2f, .3f, .4f));
	CHECK(frame.Particles.Batches[0].Block == frame.Particles.Blocks.data());
	CHECK(frame.Name == core::Name("source"));
	{
		ecs::Store replacement("observed-source");
		scene::InstallServices(replacement);
		replacement.AdvanceTick(.1f);
		replacement.AdvanceTick(.1f);
		REQUIRE(replacement.Time().Tick == frame.Tick);
		render::CollectWorldView(replacement, core::Name("source"), frame);
		CHECK(frame.ParticleDelta == replacement.Time().Delta);
	}

	ecs::Store empty("empty-destination");
	scene::InstallServices(empty);
	render::CollectWorldView(empty, core::Name("destination"), frame);
	CHECK(frame.Name == core::Name("destination"));
	CHECK(frame.Instances.empty());
	CHECK(frame.Joints.empty());
	CHECK(frame.Particles.Batches.empty());
	CHECK(frame.Slots.empty());
	CHECK_FALSE(frame.CrossWorld);
}

TEST_CASE(
	"binding an owned world packet preserves its viewing camera and body selection", "[render][world-view]"
) {
	ecs::Store ownerStore("packet-owner"), replacementStore("packet-owner");
	render::WorldViewFrame frame;
	frame.Name = core::Name("packet-owner");
	frame.Identity = ownerStore.Identity();
	frame.Seconds = 3.5;
	frame.ParticleDelta = 1.0f / 30.0f;
	frame.Instances.emplace_back();
	frame.Instances.front().Frame.Position = {1, 2, -3};
	frame.Joints.emplace_back(core::Vector3{4, 5, 6});
	frame.Lighting.Ambient = {.2f, .3f, .4f};
	render::WorldCameraFrame camera;
	camera.Lights.emplace_back();
	const std::array contentOwners{
		render::WorldContentOwner{core::Name("foreign-room"), core::Name("foreign-assets")}
	};
	render::WorldViewBinding binding{
		.World = 7,
		.Name = frame.Name,
		.Identity = ownerStore.Identity(),
		.ContentOwner = core::Name("packet-assets"),
		.ForeignContentOwners = contentOwners,
		.Pipeline = core::Name("native-packet")
	};
	render::SceneTarget target{19, 11};
	const std::array<uint32_t, 1> hiddenRows{0};
	render::View view;
	view.CameraFrame = core::CFrame(core::Vector3{8, 9, 10}) * core::CFrame::Angles(.1f, .2f, .3f);
	view.Camera.FieldOfViewRadians = .9f;
	view.Projection = glm::mat4(2);
	view.Target = &target;
	view.Slot = 3;
	view.EyeRig = 83;
	view.EyePlayer = 17;
	view.EyeHiddenRows = hiddenRows;
	view.EyeImage = 41;
	view.EyeTransparentImages = {42, 43};
	view.EyeSpatialOverlayImage = 44;
	view.EyeImageKey = core::Name("old-eye");
	view.LensPrograms = 45;
	view.LensContentOwner = core::Name("old-lenses");
	view.LensTimeSeconds = 99;
	view.World = 13;
	view.WorldName = core::Name("old-world");
	view.Pipeline = core::Name("old-pipeline");
	view.Damage.Scene = false;
	const auto before = view;
	for (int refusal = 0; refusal < 4; ++refusal) {
		CAPTURE(refusal);
		auto invalid = binding;
		if (refusal == 0) invalid.Name = {};
		if (refusal == 1) invalid.Name = core::Name("another-owner");
		if (refusal == 2) invalid.Identity = 0;
		if (refusal == 3) invalid.Identity = replacementStore.Identity();
		CHECK_FALSE(render::BindWorldView(frame, camera, invalid, view));
		CHECK(view.World == before.World);
		CHECK(view.WorldName == before.WorldName);
		CHECK(view.Pipeline == before.Pipeline);
		CHECK(view.Instances.data() == before.Instances.data());
		CHECK(view.EyeImage == before.EyeImage);
		CHECK(view.LensPrograms == before.LensPrograms);
		CHECK(view.LensTimeSeconds == before.LensTimeSeconds);
	}
	REQUIRE(render::BindWorldView(frame, camera, binding, view));
	CHECK(view.World == binding.World);
	CHECK(view.WorldName == frame.Name);
	CHECK(view.ContentOwner == binding.ContentOwner);
	CHECK(view.ContentOwnerOf(core::Name("foreign-room")) == core::Name("foreign-assets"));
	CHECK(view.Pipeline == binding.Pipeline);
	CHECK(view.Instances.data() == frame.Instances.data());
	CHECK(view.JointFrames.data() == frame.Joints.data());
	CHECK(view.Lights.data() == camera.Lights.data());
	CHECK(view.OverrideLighting);
	CHECK(view.Lighting.Ambient == frame.Lighting.Ambient);
	CHECK(view.ParticleDelta == frame.ParticleDelta);
	CHECK(view.CameraFrame.Position == before.CameraFrame.Position);
	CHECK(view.CameraFrame.Rotation() == before.CameraFrame.Rotation());
	CHECK(view.Camera.FieldOfViewRadians == before.Camera.FieldOfViewRadians);
	CHECK(view.Projection == before.Projection);
	CHECK(view.Target == before.Target);
	CHECK(view.Slot == before.Slot);
	CHECK(view.EyeRig == before.EyeRig);
	CHECK(view.EyePlayer == before.EyePlayer);
	CHECK(view.EyeHiddenRows.data() == hiddenRows.data());
	CHECK_FALSE(view.Damage.Scene);
	CHECK(view.EyeImage == 0);
	CHECK(view.EyeTransparentImages == std::array<uint64_t, 2>{});
	CHECK(view.EyeSpatialOverlayImage == 0);
	CHECK_FALSE(view.EyeImageKey.IsValid());
	CHECK(view.LensPrograms == 0);
	CHECK_FALSE(view.LensContentOwner);
	REQUIRE(view.LensTimeSeconds);
	CHECK(*view.LensTimeSeconds == 3.5f);
}

TEST_CASE(
	"world camera layers follow explicit eyes without replacing the active camera", "[render][world-view]"
) {
	RegisterViewClasses();
	ecs::Store store("camera-layers");
	const auto workspace = scene::InstallServices(store);
	const auto active = store.CreateInstance(scene::CameraClass(), "UnrelatedEye");
	const core::CFrame activeFrame(core::Vector3(100, 100, 100));
	store.Set(active, scene::Transform{activeFrame});
	store.SetResource(scene::ActiveCamera{active});
	const auto part = PartAt(store, {0, 0, -10});
	REQUIRE(store.SetParent(part, workspace));
	const auto billboard = store.CreateInstance(gui::GuiClass("BillboardGui"), "WorldLabel");
	REQUIRE(store.SetParent(billboard, part));
	gui::Billboard label;
	label.Size = {2, 0, 2, 0};
	store.Set(billboard, label);
	const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "PlayerScreen");
	for (const auto parent : {billboard, screen}) {
		const auto rectangle = store.CreateInstance(gui::GuiClass("Frame"), "Panel");
		REQUIRE(store.SetParent(rectangle, parent));
		gui::Element element;
		element.Size = {1, 0, 1, 0};
		store.Set(rectangle, element);
		store.Set(rectangle, gui::Background{});
	}
	std::vector<ecs::Entity> pointLights, spotLights;
	pointLights.reserve(256);
	spotLights.reserve(256);
	for (size_t index = 0; index < 256; ++index) {
		const auto anchor = PartAt(store, {float(index * 20), 0, -10});
		const auto point = store.CreateInstance(ecs::Classes::Find(core::Name("PointLight")), "PointLight");
		REQUIRE(store.SetParent(point, anchor));
		pointLights.push_back(point);
		const auto spot = store.CreateInstance(ecs::Classes::Find(core::Name("SpotLight")), "SpotLight");
		REQUIRE(store.SetParent(spot, anchor));
		spotLights.push_back(spot);
	}
	for (uint32_t index = 0; index < 256; index++) {
		const auto volume = store.Create();
		store.Set(volume, scene::Volume{.Seed = index});
		store.Set(volume, scene::Transform{.Frame = core::CFrame{{0.0f, 0.0f, -10.0f - float(index)}}});
	}
	std::array<ecs::Entity, 2> ends;
	for (size_t index = 0; index < ends.size(); ++index) {
		ends[index] = store.CreateInstance(ecs::Classes::Find(core::Name("Attachment")), "BeamEnd");
		REQUIRE(store.SetParent(ends[index], part));
		scene::Attachment attachment;
		attachment.Frame.Position = {index == 0 ? -2.0f : 2.0f, 0, 0};
		store.Set(ends[index], attachment);
	}
	scene::ResolveAttachments(store);
	const auto beamEntity = store.CreateInstance(ecs::Classes::Find(core::Name("Beam")), "Beam");
	effects::Beam beam;
	beam.Attachment0 = ends[0];
	beam.Attachment1 = ends[1];
	beam.FaceCamera = true;
	beam.Width0 = beam.Width1 = 1;
	store.Set(beamEntity, beam);
	render::View eye;
	render::WorldCameraFrame first, locked, unlocked;
	render::CollectWorldCamera(store, eye, {200, 200}, first);
	REQUIRE(first.Lights.size() == render::MAX_SCENE_LIGHTS);
	REQUIRE(first.VolumeCount == scene::MAX_SCENE_VOLUMES);
	CHECK(first.Lights[0].Position.X == 0);
	REQUIRE_FALSE(first.Ribbons.Vertices.empty());
	REQUIRE_FALSE(first.SpatialCommands.Commands.empty());
	CHECK(
		std::all_of(
			first.SpatialCommands.Commands.begin(),
			first.SpatialCommands.Commands.end(),
			[&](const auto &command) { return command.Collector == billboard; }
		)
	);
	const float nearWidth = store.Get<gui::SpatialCanvas>(billboard)->Size.X;
	const auto firstVertex = first.Ribbons.Vertices[0].Position;
	const float farLight = 240.0f;
	eye.VisibilityFrame = eye.CameraFrame;
	eye.CameraFrame.Position = {farLight, 10, 10};
	render::CollectWorldCamera(store, eye, {200, 200}, locked);
	CHECK(eye.CameraFrame.Position == core::Vector3{farLight, 10, 10});
	REQUIRE(locked.Lights.size() == render::MAX_SCENE_LIGHTS);
	REQUIRE(locked.VolumeCount == scene::MAX_SCENE_VOLUMES);
	CHECK(locked.Lights[0].Position.X == 0);
	CHECK(store.Get<gui::SpatialCanvas>(billboard)->Size.X == nearWidth);
	REQUIRE_FALSE(locked.Ribbons.Vertices.empty());
	CHECK(locked.Ribbons.Vertices[0].Position == firstVertex);

	eye.VisibilityFrame.reset();
	render::CollectWorldCamera(store, eye, {200, 200}, unlocked);
	REQUIRE(unlocked.Lights.size() == render::MAX_SCENE_LIGHTS);
	REQUIRE(unlocked.VolumeCount == scene::MAX_SCENE_VOLUMES);
	CHECK(unlocked.Lights[0].Position.X == farLight);
	CHECK(first.Lights[0].Position.X == 0);
	CHECK(store.Get<gui::SpatialCanvas>(billboard)->Size.X < nearWidth);
	REQUIRE(first.SpatialCollectors.size() == 1);
	CHECK(first.SpatialCollectors[0].Collector == billboard);
	CHECK(first.SpatialCollectors[0].Canvas.Size.X == nearWidth);
	REQUIRE(unlocked.SpatialCollectors.size() == 1);
	CHECK(unlocked.SpatialCollectors[0].Canvas.Size.X < nearWidth);
	REQUIRE_FALSE(unlocked.Ribbons.Vertices.empty());
	CHECK(unlocked.Ribbons.Vertices[0].Position != firstVertex);
	CHECK(first.Ribbons.Vertices[0].Position == firstVertex);
	CHECK(store.Resource<scene::ActiveCamera>()->Entity == active);
	CHECK(store.Get<scene::Transform>(active)->Frame.Position == activeFrame.Position);
	CHECK(store.Get<scene::Transform>(active)->Frame.Rotation() == activeFrame.Rotation());

	// The commands are taken once for each list, which a mark on the held ones shows.
	unlocked.SpatialCommands.Commands[0].TextSize = 77.0f;
	render::CollectWorldCamera(store, eye, {200, 200}, unlocked);
	REQUIRE_FALSE(unlocked.SpatialCommands.Commands.empty());
	CHECK(unlocked.SpatialCommands.Commands[0].TextSize == 77.0f);
	store.Each<gui::Background>([](ecs::Entity, gui::Background &fill) { fill.Transparency = 0.25f; });
	render::CollectWorldCamera(store, eye, {200, 200}, unlocked);
	REQUIRE_FALSE(unlocked.SpatialCommands.Commands.empty());
	CHECK(unlocked.SpatialCommands.Commands[0].Transparency == 0.25f);
	CHECK(unlocked.SpatialCommands.Commands[0].TextSize != 77.0f);
	CHECK(unlocked.SpatialCommands.Commands[0].Collector == billboard);

	const char *configuredFrames = std::getenv("MONO_LIGHT_SELECTION_STRESS_FRAMES");
	if (configuredFrames == nullptr) return;
	const unsigned long requested = std::strtoul(configuredFrames, nullptr, 10);
	REQUIRE(requested > 0);
	const uint32_t frames = static_cast<uint32_t>(std::min(requested, 10'000ul));
	std::array<scene::VolumeState, scene::MAX_SCENE_VOLUMES> volumes;
	std::vector<render::SceneLight> selectedLights;
	const auto setEnabled = [&](const std::vector<ecs::Entity> &lights, bool enabled) {
		for (const ecs::Entity entity : lights) {
			auto light = *store.Get<scene::Light>(entity);
			light.Enabled = enabled;
			store.Set(entity, light);
		}
	};
	const auto measureLights = [&](const char *label) {
		const auto started = std::chrono::steady_clock::now();
		for (uint32_t frame = 0; frame < frames; frame++) {
			const core::Vector3 selectionEye = frame & 1u ? core::Vector3{farLight, 10, 10} : core::Vector3{};
			render::CollectLights(store, selectionEye, {}, selectedLights);
		}
		const double milliseconds =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		std::cout << label << " frames=" << frames << ", cpu ms/frame=" << milliseconds / double(frames)
				  << '\n';
	};
	const auto measureVolumes = [&] {
		const auto started = std::chrono::steady_clock::now();
		for (uint32_t frame = 0; frame < frames; frame++) {
			const core::Vector3 selectionEye = frame & 1u ? core::Vector3{farLight, 10, 10} : core::Vector3{};
			scene::ResolveVolumes(store, {.Eye = selectionEye}, volumes);
		}
		const double milliseconds =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		std::cout << "fog volume selection frames=" << frames
				  << ", cpu ms/frame=" << milliseconds / double(frames) << '\n';
	};
	setEnabled(pointLights, true);
	setEnabled(spotLights, false);
	measureLights("point light selection");
	setEnabled(pointLights, false);
	setEnabled(spotLights, true);
	measureLights("spot light selection");
	setEnabled(pointLights, true);
	measureLights("mixed local light selection");
	measureVolumes();
}

TEST_CASE("frozen camera GUI collection preserves snapshot bytes", "[render][world-view]") {
	RegisterViewClasses();
	ecs::Store store("frozen-camera-gui");
	const auto workspace = scene::InstallServices(store);
	const auto part = PartAt(store, {0, 0, -10});
	REQUIRE(store.SetParent(part, workspace));
	const auto billboard = store.CreateInstance(gui::GuiClass("BillboardGui"), "WorldLabel");
	REQUIRE(store.SetParent(billboard, part));
	gui::Billboard label;
	label.Size = {2, 0, 2, 0};
	store.Set(billboard, label);
	const auto panel = store.CreateInstance(gui::GuiClass("Frame"), "Panel");
	REQUIRE(store.SetParent(panel, billboard));
	gui::Element element;
	element.Size = {1, 0, 1, 0};
	store.Set(panel, element);
	store.Set(panel, gui::Background{});
	core::ByteWriter before;
	REQUIRE(store.Save(before));
	render::View eye;
	render::WorldCameraFrame captured;
	render::CollectWorldCamera(store, eye, {200, 200}, captured, true);
	core::ByteWriter after;
	REQUIRE(store.Save(after));
	CHECK(before.Bytes().size() == after.Bytes().size());
	CHECK(std::equal(before.Bytes().begin(), before.Bytes().end(), after.Bytes().begin()));
	REQUIRE_FALSE(captured.SpatialCommands.Commands.empty());
	CHECK(captured.SpatialCollectors.size() == 1);
}

TEST_CASE("camera GUI collection skips a world with no spatial collector", "[render][world-view]") {
	RegisterViewClasses();
	ecs::Store store("camera-gui-no-spatial");
	const auto workspace = scene::InstallServices(store);
	const auto part = PartAt(store, {0, 0, -10});
	REQUIRE(store.SetParent(part, workspace));
	const auto billboard = store.CreateInstance(gui::GuiClass("BillboardGui"), "WorldLabel");
	REQUIRE(store.SetParent(billboard, part));
	gui::Billboard label;
	label.Size = {2, 0, 2, 0};
	store.Set(billboard, label);
	const auto panel = store.CreateInstance(gui::GuiClass("Frame"), "Panel");
	REQUIRE(store.SetParent(panel, billboard));
	gui::Element element;
	element.Size = {1, 0, 1, 0};
	store.Set(panel, element);
	store.Set(panel, gui::Background{});

	render::View eye;
	render::WorldCameraFrame frame;
	render::CollectWorldCamera(store, eye, {200, 200}, frame);
	REQUIRE_FALSE(frame.SpatialCommands.Commands.empty());
	const uint64_t drawn = frame.Compiled.Signature();

	// The last spatial collector going must clear the commands and move the
	// signature, or the spatial pass keeps drawing the list it last took.
	store.DestroyInstance(billboard);
	render::CollectWorldCamera(store, eye, {200, 200}, frame);
	CHECK(frame.SpatialCommands.Commands.empty());
	CHECK(frame.SpatialCollectors.empty());
	CHECK(frame.Compiled.Signature() != drawn);
	CHECK(frame.Compiled.Rebuilds() == 0);

	// A screen interface alone is not compiled here; the client compiles it.
	const auto screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "Hud");
	REQUIRE(store.SetParent(screen, workspace));
	const auto hud = store.CreateInstance(gui::GuiClass("Frame"), "Panel");
	REQUIRE(store.SetParent(hud, screen));
	store.Set(hud, element);
	store.Set(hud, gui::Background{});
	render::CollectWorldCamera(store, eye, {200, 200}, frame);
	CHECK(frame.SpatialCommands.Commands.empty());
	CHECK(frame.Compiled.Rebuilds() == 0);
}

// The canvases in the world are stepped here and the screen by its host, out of one
// pool. In frames as slow as these, neither may take the other's emitters for gone.
TEST_CASE("canvases in the world and the screen keep their 2D particles", "[render][world-view]") {
	RegisterViewClasses();
	ecs::Store store("camera-gui-particles");
	const auto workspace = scene::InstallServices(store);
	const auto part = PartAt(store, {0, 0, -10});
	REQUIRE(store.SetParent(part, workspace));
	const auto make = [&](const char *name, ecs::Entity parent) {
		const auto made = store.CreateInstance(ecs::Classes::Find(core::Name(name)), name);
		REQUIRE(store.SetParent(made, parent));
		return made;
	};
	const auto emitterIn = [&](ecs::Entity screen) {
		const auto panel = make("Frame", screen);
		gui::Element element;
		element.Size = {1, 0, 1, 0};
		store.Set(panel, element);
		const auto emitter = make("ParticleEmitter2D", panel);
		auto &settings = *store.GetMutable<effects::ParticleEmitter>(emitter);
		settings.Enabled = false;
		settings.Lifetime = {60.0f, 60.0f};
		REQUIRE(effects::EmitParticles(store, emitter, 7));
		return emitter;
	};
	const auto billboard = make("BillboardGui", part);
	gui::Billboard label;
	label.Size = {2, 0, 2, 0};
	store.Set(billboard, label);
	const auto inWorld = emitterIn(billboard);
	const auto onScreen =
		emitterIn(make("ScreenGui", scene::ServiceOf(store, ecs::Classes::Find(core::Name("StarterGui")))));

	render::View eye;
	render::WorldCameraFrame frame;
	gui::Compiled screen;
	gui::CompileRequest request;
	request.Display.Width = request.Display.Height = 200.0f;
	effects::InterfaceParticleFrame drawn;
	for (int slow = 0; slow < 4; slow++) {
		screen.Rebuild(store, request);
		effects::AdvanceInterfaceParticles(
			store, screen.Commands(), screen.Signature(), core::Clock::Seconds(), drawn
		);
		render::CollectWorldCamera(store, eye, {200, 200}, frame);
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
	}
	// The list of a screen has the canvases in the world too, which its pass leaves out.
	const auto shown = [&](ecs::Entity emitter) {
		uint32_t count = 0;
		for (const effects::InterfaceParticleRun &run : drawn.Runs)
			if (run.Emitter == emitter) count += run.Count;
		return count;
	};
	CHECK(shown(onScreen) == 7);
	REQUIRE(frame.InterfaceParticles.Runs.size() == 1);
	CHECK(frame.InterfaceParticles.Runs[0].Emitter == inWorld);
	CHECK(frame.InterfaceParticles.Particles.size() == 7);

	// A picture of a frozen world has them where they were.
	render::WorldCameraFrame still;
	render::CollectWorldCamera(store, eye, {200, 200}, still, true);
	REQUIRE(still.InterfaceParticles.Particles.size() == 7);
	for (size_t index = 0; index < 7; index++)
		CHECK(
			still.InterfaceParticles.Particles[index].Position ==
			frame.InterfaceParticles.Particles[index].Position
		);

	// The canvas goes, and its particles are not drawn again.
	store.DestroyInstance(billboard);
	render::CollectWorldCamera(store, eye, {200, 200}, frame);
	CHECK(frame.InterfaceParticles.Runs.empty());
}

TEST_CASE(
	"light collection keeps an offscreen light that reaches visible receivers", "[render][world-view]"
) {
	RegisterViewClasses();
	ecs::Store store("light-influence-order");
	const auto workspace = scene::InstallServices(store);

	// These sixteen lights fill the device budget, but none reaches the visible
	// receiver below.
	for (size_t index = 0; index < render::MAX_SCENE_LIGHTS; index++) {
		const auto anchor = PartAt(store, {float(index), 0.0f, 0.0f});
		REQUIRE(store.SetParent(anchor, workspace));
		const auto bulb = store.CreateInstance(ecs::Classes::Find(core::Name("PointLight")), "distractor");
		REQUIRE(store.SetParent(bulb, anchor));
		auto distractor = *store.Get<scene::Light>(bulb);
		distractor.Range = 0.01f;
		store.Set(bulb, distractor);
	}

	// This is the shape of a light copied through a portal: its source sits well
	// outside the view while its radius still reaches a floor tile in the view.
	const auto carriedAnchor = PartAt(store, {50.0f, 0.0f, -100.0f});
	REQUIRE(store.SetParent(carriedAnchor, workspace));
	const auto carried = store.CreateInstance(ecs::Classes::Find(core::Name("PointLight")), "carried");
	REQUIRE(store.SetParent(carried, carriedAnchor));
	auto light = *store.Get<scene::Light>(carried);
	light.Range = 50.0f;
	store.Set(carried, light);

	std::vector<render::SceneLight> lights;
	// The giant floor intersects every light sphere. Centre distance must break
	// that zero-distance tie deterministically in favour of the carried light.
	const std::array receivers{
		core::AABB::FromCentre({0.0f, 0.0f, -100.0f}, {1.0f, 1.0f, 1.0f}),
		core::AABB::FromCentre({0.0f, 0.0f, -100.0f}, {100.0f, 1.0f, 100.0f}),
	};
	REQUIRE(render::CollectLights(store, {}, receivers, lights) == render::MAX_SCENE_LIGHTS);
	CHECK(lights.front().Position.X == 50.0f);
	CHECK(lights.front().Position.Z == -100.0f);
	CHECK(std::any_of(lights.begin(), lights.end(), [](const render::SceneLight &candidate) {
		return candidate.Position.X == 50.0f && candidate.Position.Z == -100.0f && candidate.Range == 50.0f;
	}));
}

TEST_CASE("the lights of a crowded course are the ones a plain walk picks", "[render][world-view]") {
	RegisterViewClasses();
	ecs::Store store("light-selection");
	const auto workspace = scene::InstallServices(store);
	std::mt19937 random(11);
	const auto between = [&random](float low, float high) {
		return std::uniform_real_distribution<float>(low, high)(random);
	};
	std::vector<ecs::Entity> lamps;
	const auto addLamp = [&](core::Vector3 position, float range) {
		const auto anchor = PartAt(store, position);
		REQUIRE(store.SetParent(anchor, workspace));
		const auto lamp = store.CreateInstance(ecs::Classes::Find(core::Name("PointLight")), "Lamp");
		REQUIRE(store.SetParent(lamp, anchor));
		auto light = *store.Get<scene::Light>(lamp);
		light.Range = range;
		light.Brightness = 1.0f;
		// Says which lamp a collected light is.
		light.Colour = {float(lamps.size()), 0.0f, 0.0f};
		store.Set(lamp, light);
		ecs::AttributeValue id;
		id.Type = ecs::PropertyType::String;
		id.String = "lamp " + std::to_string(lamps.size());
		REQUIRE(ecs::SetAttribute(store, lamp, core::Name("DataFactoryId"), id));
		lamps.push_back(lamp);
	};
	for (size_t index = 0; index < 300; index++) {
		const core::Vector3 position{between(-90.0f, 90.0f), between(0.0f, 12.0f), between(-90.0f, 90.0f)};
		addLamp(position, between(1.0f, 30.0f));
		// Two in one place are told apart by which was found first.
		if (index % 5 == 0) addLamp(position, 8.0f);
		if (index % 5 == 0) addLamp(position, 8.0f);
	}

	std::vector<scene::DrawInstance> rows(700);
	for (scene::DrawInstance &row : rows) {
		row.Frame = core::CFrame(core::Vector3{between(-90.0f, 90.0f), 0.0f, between(-90.0f, 90.0f)}) *
					core::CFrame::Angles(between(-3.0f, 3.0f), between(-3.0f, 3.0f), 0.0f);
		row.HalfExtent = {between(0.1f, 2.0f), between(0.1f, 2.0f), between(0.1f, 2.0f)};
	}

	render::LightReceivers kept;
	core::CFrame eye(core::Vector3{0.0f, 5.0f, 60.0f});
	const auto seen = [&] {
		return graph::Frustum::FromViewProjection(
			scene::ResolveCamera(eye, scene::Camera{}, 1.6f).ViewProjection
		);
	};
	const auto check = [&] {
		const graph::Frustum frustum = seen();
		std::vector<core::AABB> receivers;
		for (const scene::DrawInstance &row : rows)
			if (const core::AABB box = graph::BoundsOf(row); graph::MaySee(frustum, row, box))
				receivers.push_back(box);
		const std::span<const core::AABB> collected = kept.Collect(store, rows, frustum);
		REQUIRE(std::ranges::equal(collected, receivers, [](const core::AABB &one, const core::AABB &other) {
			return one.Minimum == other.Minimum && one.Maximum == other.Maximum;
		}));

		for (const std::span<const core::AABB> boxes : {collected, std::span<const core::AABB>{}}) {
			struct Ranked {
				float Reached = 0.0f;
				float Centre = 0.0f;
				float Eye = 0.0f;
				float Tag = 0.0f;
			};
			std::vector<Ranked> expected;
			store.Each<const scene::Light>([&](ecs::Entity entity, const scene::Light &light) {
				if (!light.Enabled) return;
				const core::Vector3 at = store.Get<scene::Transform>(store.ParentOf(entity))->Frame.Position;
				Ranked ranked{.Eye = (at - eye.Position).Magnitude(), .Tag = light.Colour.R};
				ranked.Reached = ranked.Centre = boxes.empty() ? ranked.Eye : 1e30f;
				for (const core::AABB &box : boxes) {
					ranked.Reached = std::min(ranked.Reached, (at - box.ClosestPoint(at)).Magnitude());
					ranked.Centre = std::min(ranked.Centre, (at - box.Centre()).Magnitude());
				}
				ranked.Reached = std::max(ranked.Reached - light.Range, 0.0f);
				expected.push_back(ranked);
			});
			std::ranges::stable_sort(expected, [](const Ranked &left, const Ranked &right) {
				return std::tie(left.Reached, left.Centre, left.Eye) <
					   std::tie(right.Reached, right.Centre, right.Eye);
			});

			std::vector<render::SceneLight> lights, rest;
			REQUIRE(
				render::CollectLights(store, eye.Position, boxes, lights, &rest) == render::MAX_SCENE_LIGHTS
			);
			CHECK(lights.size() + rest.size() == expected.size());
			for (size_t index = 0; index < lights.size(); index++) {
				CAPTURE(index);
				CHECK(lights[index].Colour.R == expected[index].Tag);
				// What only a kept light is asked for is its own.
				CHECK(
					lights[index].DataFactoryId ==
					core::Name("lamp " + std::to_string(int(expected[index].Tag)))
				);
				CHECK(lights[index].Housing == lights[index].Position);
			}
		}
	};

	check();
	eye = eye * core::CFrame::Angles(0.0f, 0.7f, 0.0f);
	check();
	rows[5].Frame = eye * core::CFrame(core::Vector3{0.0f, 0.0f, -10.0f});
	rows.resize(500);
	check();
	for (size_t index = 0; index < lamps.size(); index += 3)
		store.GetMutable<scene::Light>(lamps[index])->Enabled = false;
	store.GetMutable<scene::Transform>(store.ParentOf(lamps[1]))->Frame.Position = {1.0f, 2.0f, 50.0f};
	check();

	// Rows that stand still are searched in a tree instead, for the same lights: with bones that
	// may take a row out of its box, looking all about, and looking where there is nothing.
	rows[7].SkinCount = 4;
	render::LightReceivers standing;
	for (size_t frame = 0; frame < 24; frame++) {
		CAPTURE(frame);
		eye = frame == 23
				  ? core::CFrame(core::Vector3{0.0f, 5000.0f, 0.0f}) * core::CFrame::Angles(1.5f, 0.0f, 0.0f)
				  : eye * core::CFrame::Angles(0.0f, 0.4f, 0.0f);
		std::vector<core::AABB> receivers;
		for (const scene::DrawInstance &row : rows)
			if (const core::AABB box = graph::BoundsOf(row); graph::MaySee(seen(), row, box))
				receivers.push_back(box);
		const std::span<const core::AABB> collected = standing.Collect(store, rows, seen(), 77);
		CHECK(collected.size() == (frame > 8 ? 0 : receivers.size()));
		std::vector<render::SceneLight> plain, found;
		(void)render::CollectLights(store, eye.Position, receivers, plain);
		(void)render::CollectLights(store, eye.Position, collected, found, nullptr, &standing);
		CHECK(std::ranges::equal(plain, found, [](const auto &one, const auto &other) {
			return one.Colour.R == other.Colour.R && one.Position == other.Position;
		}));
	}

	// Lamps mostly stand in the very middle of their part. Then only the eye tells them apart,
	// also when it turns away from all of those it had before.
	for (size_t index = 0; index < lamps.size(); index++)
		store.GetMutable<scene::Transform>(store.ParentOf(lamps[index]))->Frame.Position =
			graph::BoundsOf(rows[index % rows.size()]).Centre();
	eye = core::CFrame(core::Vector3{0.0f, 5.0f, 60.0f});
	for (size_t frame = 0; frame < 6; frame++) {
		CAPTURE(frame);
		check();
		eye = eye * core::CFrame::Angles(0.0f, frame == 3 ? 3.0f : 0.3f, 0.0f);
	}

	// Rows that are said to come and go give the boxes of a walk over all of them.
	render::LightReceivers following;
	std::vector<scene::DrawInstance> buffers[2];
	const auto same = [](std::span<const core::AABB> collected, std::span<const core::AABB> boxes) {
		return std::ranges::equal(collected, boxes, [](const core::AABB &one, const core::AABB &other) {
			return one.Minimum == other.Minimum && one.Maximum == other.Maximum;
		});
	};
	const auto boxesSeen = [&] {
		std::vector<core::AABB> boxes;
		for (const scene::DrawInstance &row : rows)
			if (const core::AABB box = graph::BoundsOf(row); graph::MaySee(seen(), row, box))
				boxes.push_back(box);
		return boxes;
	};
	(void)following.Collect(store, rows, seen(), 1000);
	for (uint64_t step = 0; step < 40; step++) {
		CAPTURE(step);
		render::WrittenRows written;
		written.From = 1000 + step;
		written.To = written.From + 1;
		written.Had = uint32_t(rows.size());
		written.Replaced = true;
		if (step % 3 != 0) {
			const size_t gone = random() % (rows.size() - 1);
			rows[gone] = rows.back();
			rows.pop_back();
			written.Add(uint32_t(gone));
		}
		if (step % 3 != 1) {
			written.Add(uint32_t(rows.size()));
			rows.push_back(rows[random() % rows.size()]);
			rows.back().Frame.Position = {between(-90.0f, 90.0f), 0.0f, between(-90.0f, 90.0f)};
		}
		std::vector<scene::DrawInstance> &next = buffers[step % 2];
		next = rows;
		CHECK(same(following.Collect(store, next, seen(), written.To, {}, &written), boxesSeen()));
	}
	// A row nobody spoke of is not looked at.
	const std::vector<core::AABB> before = boxesSeen();
	REQUIRE_FALSE(before.empty());
	const std::vector<scene::DrawInstance> stood = rows;
	for (scene::DrawInstance &row : rows)
		row.Frame.Position.Y += 0.5f;
	render::WrittenRows silent;
	silent.From = 1040;
	silent.To = 1041;
	silent.Had = uint32_t(rows.size());
	silent.Replaced = true;
	CHECK(same(following.Collect(store, rows, seen(), silent.To, {}, &silent), before));
	rows = stood;

	// Sixteen lit lamps all fit, however many are dark, so nothing has to be put in order.
	for (size_t index = 0; index < lamps.size(); index++)
		store.GetMutable<scene::Light>(lamps[index])->Enabled = index < render::MAX_SCENE_LIGHTS;
	CHECK_FALSE(render::WantsLightReceivers(store));
	CHECK(kept.Collect(store, rows, seen()).empty());
	store.GetMutable<scene::Light>(lamps[40])->Enabled = true;
	CHECK(render::WantsLightReceivers(store));
	CHECK_FALSE(kept.Collect(store, rows, seen()).empty());
}

TEST_CASE("rows at rest are collected without a copy", "[render][world-view]") {
	RegisterViewClasses();
	ecs::Store store("resting-rows");
	const core::Name owner("resting-rows");
	render::DrawList list;
	list.Instances.resize(3);
	for (size_t index = 0; index < 3; ++index)
		list.Instances[index].Source = index + 1;
	list.RowsRevision = render::NextDrawRowsRevision();
	store.SetResource(list);
	// Marks a collected row, which only a copy takes away again.
	constexpr float MARK = 77.0f;

	SECTION("in the packet") {
		render::WorldViewFrame frame;
		render::CollectWorldView(store, owner, frame);
		const uint64_t revision = frame.InstanceRevision;
		REQUIRE(revision != 0);
		REQUIRE(frame.Rows.size() == 3);
		frame.Rows[0].Frame.Position.X = MARK;
		render::CollectWorldView(store, owner, frame);
		CHECK(frame.InstanceRevision == revision);
		CHECK(frame.Rows[0].Frame.Position.X == MARK);

		store.ResourceMutable<render::DrawList>()->RowsRevision = render::NextDrawRowsRevision();
		render::CollectWorldView(store, owner, frame);
		CHECK(frame.InstanceRevision != revision);
		CHECK(frame.Rows[0].Frame.Position.X == 0.0f);

		// Nobody vouches for a list without a revision.
		store.ResourceMutable<render::DrawList>()->RowsRevision = 0;
		render::CollectWorldView(store, owner, frame);
		frame.Rows[0].Frame.Position.X = MARK;
		render::CollectWorldView(store, owner, frame);
		CHECK(frame.InstanceRevision == 0);
		CHECK(frame.Rows[0].Frame.Position.X == 0.0f);
	}
	SECTION("in the storage of a sink") {
		std::vector<scene::DrawInstance> storage(3);
		uint64_t kept = 0;
		int opened = 0;
		const render::DrawRowSink sink{
			.Open =
				[&](size_t rows, size_t) {
					++opened;
					return std::span(storage).first(rows);
				},
			.SourceWorld = owner,
			.Held =
				[&](uint64_t revision, size_t rows, size_t) {
					return kept == revision ? std::span(storage).first(rows)
											: std::span<scene::DrawInstance>{};
				},
		};
		render::WorldViewFrame frame;
		const auto collect = [&] {
			render::CollectWorldView(store, owner, frame, sink);
			kept = frame.InstanceRevision;
		};
		collect();
		CHECK(opened == 1);
		CHECK(storage[0].SourceWorld == owner);
		storage[0].Frame.Position.X = MARK;
		collect();
		CHECK(opened == 1);
		CHECK(frame.Rows.data() == storage.data());
		CHECK(storage[0].Frame.Position.X == MARK);

		store.ResourceMutable<render::DrawList>()->RowsRevision = render::NextDrawRowsRevision();
		collect();
		CHECK(opened == 2);
		CHECK(storage[0].Frame.Position.X == 0.0f);

		// What a deformer does to the rows is only known once it has met them.
		const uint64_t plain = frame.InstanceRevision;
		const auto part = store.CreateInstance(scene::PartClass(), "Skin");
		const auto tension = store.CreateInstance(ecs::Classes::Find(core::Name("Tension")), "Tension");
		REQUIRE(store.SetParent(tension, part));
		store.ResourceMutable<render::DrawList>()->Instances[1].Source = part.Id;
		store.ResourceMutable<render::DrawList>()->RowsRevision = render::NextDrawRowsRevision();
		for (int again = 1; again <= 2; ++again) {
			collect();
			REQUIRE(frame.MeshDeformers.Rows.size() == 1);
			CHECK(opened == 2 + again);
			CHECK(frame.InstanceRevision != plain);
			CHECK(storage[1].LodLevels == 1);
		}
	}
}

TEST_CASE(
	"stateful weather packets retain owned checkpoints until their publication changes",
	"[render][world-view][weather]"
) {
	RegisterViewClasses();
	ecs::Store store("checkpoint-packet");
	const weather::StatefulWeatherCheckpoint original{10, 1, 1, {std::byte{1}, std::byte{2}, std::byte{3}}};
	const auto provider = AddStatefulWeather(store, original);
	render::WorldViewFrame frame;
	const core::Name owner("checkpoint-packet");
	const uint64_t beforeCopy = frame.CopiedCheckpointBytes;
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherCheckpoint == original.Bytes);
	CHECK(frame.CopiedCheckpointBytes == beforeCopy + original.Bytes.size());
	CHECK(frame.WeatherCheckpointTick == original.Tick);
	CHECK(frame.WeatherCheckpointEpoch == original.Epoch);
	CHECK(frame.WeatherCheckpointRevision == original.Revision);
	CHECK(frame.WeatherCheckpointSource == provider);
	const auto version = frame.WeatherCheckpointVersion;
	const auto *retained = frame.WeatherCheckpoint.data();
	const uint64_t copied = frame.CopiedCheckpointBytes;
	store.AdvanceTick(1.0f / 60.0f);
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherCheckpoint.data() == retained);
	CHECK(frame.WeatherCheckpointVersion == version);
	CHECK(frame.CopiedCheckpointBytes == copied);

	render::WorldCameraFrame camera;
	render::WorldViewBinding binding{};
	binding.World = 3;
	binding.Name = owner;
	binding.Identity = store.Identity();
	render::View view;
	REQUIRE(render::BindWorldView(frame, camera, binding, view));
	CHECK(view.WeatherCheckpoint.data() == frame.WeatherCheckpoint.data());
	CHECK(view.WeatherCheckpointVersion == version);
	CHECK(view.WeatherCheckpointTick == original.Tick);
	CHECK(view.WeatherCheckpointEpoch == original.Epoch);
	CHECK(view.WeatherCheckpointRevision == original.Revision);
	const auto beforeSignature = render::ScenePresentationSignaturesOf(view, {}).Environment;

	store.ClearChanges();
	const auto other = AddStatefulWeather(store, original);
	auto changed = original;
	changed.Bytes[0] = std::byte{9};
	store.Set(other, changed);
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherCheckpointVersion == version);
	CHECK(frame.CopiedCheckpointBytes == copied);
	CHECK(frame.WeatherCheckpoint == original.Bytes);

	store.Set(provider, changed);
	CHECK(frame.WeatherCheckpoint == original.Bytes);
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherCheckpoint == changed.Bytes);
	CHECK(frame.WeatherCheckpointVersion != version);
	CHECK(frame.CopiedCheckpointBytes == copied + changed.Bytes.size());
	REQUIRE(render::BindWorldView(frame, camera, binding, view));
	CHECK(render::ScenePresentationSignaturesOf(view, {}).Environment != beforeSignature);

	store.ClearChanges();
	changed.Bytes[1] = std::byte{8};
	store.Set(provider, changed);
	store.ClearChanges();
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherCheckpoint == changed.Bytes);
	const auto sameBytesVersion = frame.WeatherCheckpointVersion;
	store.Set(provider, changed);
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherCheckpointVersion == sameBytesVersion);
	CHECK(frame.WeatherCheckpoint.data() == retained);
}

TEST_CASE(
	"stateful weather checkpoint packets clear across source mode epoch and world replacement",
	"[render][world-view][weather]"
) {
	RegisterViewClasses();
	ecs::Store store("checkpoint-retirement");
	weather::StatefulWeatherCheckpoint checkpoint{10, 1, 1, {std::byte{1}, std::byte{2}}};
	const auto provider = AddStatefulWeather(store, checkpoint);
	render::WorldViewFrame frame;
	const core::Name owner("checkpoint-retirement");
	const auto collect = [&] { render::CollectWorldView(store, owner, frame); };
	collect();
	REQUIRE_FALSE(frame.WeatherCheckpoint.empty());
	const auto firstVersion = frame.WeatherCheckpointVersion;
	store.GetMutable<scene::WeatherClock>(provider)->Epoch = 2;
	collect();
	CHECK(frame.WeatherCheckpoint.empty());
	CHECK(frame.WeatherCheckpointVersion != firstVersion);
	CHECK(frame.WeatherCheckpointEpoch == 0);
	checkpoint.Epoch = 2;
	store.Set(provider, checkpoint);
	collect();
	CHECK(frame.WeatherCheckpoint == checkpoint.Bytes);
	CHECK(frame.WeatherCheckpointEpoch == 2);
	store.GetMutable<scene::WeatherCompute>(provider)->Mode = scene::WeatherMode::Procedural;
	collect();
	CHECK(frame.WeatherCheckpoint.empty());
	store.GetMutable<scene::WeatherCompute>(provider)->Mode = scene::WeatherMode::Stateful;
	collect();
	CHECK(frame.WeatherCheckpoint == checkpoint.Bytes);
	store.GetMutable<scene::WeatherCompute>(provider)->Enabled = false;
	collect();
	CHECK(frame.WeatherCheckpoint.empty());
	store.GetMutable<scene::WeatherCompute>(provider)->Enabled = true;
	collect();
	store.Remove<weather::StatefulWeatherCheckpoint>(provider);
	collect();
	CHECK(frame.WeatherCheckpoint.empty());
	store.Set(provider, checkpoint);
	collect();
	const auto other = AddStatefulWeather(store, checkpoint);
	store.DestroyInstance(provider);
	collect();
	CHECK(frame.WeatherCheckpointSource == other);
	CHECK(frame.WeatherCheckpoint == checkpoint.Bytes);
	const auto previousWorldVersion = frame.WeatherCheckpointVersion;
	ecs::Store replacement("checkpoint-retirement");
	AddStatefulWeather(replacement, checkpoint);
	render::CollectWorldView(replacement, owner, frame);
	CHECK(frame.Identity == replacement.Identity());
	CHECK(frame.WeatherCheckpointVersion != previousWorldVersion);
	ecs::Store empty("checkpoint-retirement");
	render::CollectWorldView(empty, owner, frame);
	CHECK(frame.WeatherCheckpoint.empty());
	CHECK(frame.WeatherCheckpointSource == ecs::NULL_ENTITY);
}

TEST_CASE(
	"hidden stateful clouds retain physical checkpoints for ground shadows", "[render][world-view][weather]"
) {
	RegisterViewClasses();
	ecs::Store store("shadow-checkpoint");
	const weather::StatefulWeatherCheckpoint checkpoint{10, 1, 1, {std::byte{1}, std::byte{2}}};
	const auto provider = AddStatefulWeather(store, checkpoint);
	store.GetMutable<scene::Clouds>(provider)->Enabled = false;
	auto *controls = store.GetMutable<scene::WeatherCompute>(provider);
	controls->ShadowsEnabled = true;
	controls->ShadowStrength = 1;
	controls->ShadowDistanceMetres = 1000;
	render::WorldViewFrame frame;
	const core::Name owner("shadow-checkpoint");
	render::CollectWorldView(store, owner, frame);
	CHECK_FALSE(frame.Lighting.EnvironmentState.CloudLayer.Enabled);
	REQUIRE(frame.WeatherCheckpoint == checkpoint.Bytes);
	CHECK(frame.WeatherCheckpointSource == provider);
	const auto version = frame.WeatherCheckpointVersion;
	const uint64_t copied = frame.CopiedCheckpointBytes;
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherCheckpointVersion == version);
	CHECK(frame.CopiedCheckpointBytes == copied);
	store.GetMutable<scene::WeatherCompute>(provider)->ShadowsEnabled = false;
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherCheckpoint.empty());
}

TEST_CASE(
	"camera weather bindings preserve authored particles and copied response lighting",
	"[render][world-view][weather]"
) {
	RegisterViewClasses();
	ecs::Store store("camera-weather-bind");
	render::WorldViewFrame frame;
	frame.Name = core::Name("camera-weather-bind");
	frame.Identity = store.Identity();
	frame.GpuParticles.emplace();
	frame.GpuParticles->Field.Seed = 11;
	render::WorldCameraFrame camera;
	camera.WeatherEffects.Precipitation.emplace();
	camera.WeatherEffects.Precipitation->Field.Seed = 55;
	camera.WeatherEffects.HasLighting = true;
	camera.WeatherEffects.Lighting = frame.Lighting;
	camera.WeatherEffects.Lighting.Ambient.R = 0.123f;
	render::WorldViewBinding binding{};
	binding.World = 1;
	binding.Name = frame.Name;
	binding.Identity = store.Identity();
	render::View view;
	REQUIRE(render::BindWorldView(frame, camera, binding, view));
	REQUIRE(view.GpuParticles);
	REQUIRE(view.WeatherParticles.size() == 1);
	CHECK(view.WeatherParticles.data() == &*camera.WeatherEffects.Precipitation);
	CHECK(view.GpuParticles->Field.Seed == 11);
	CHECK(view.WeatherParticles.front().Field.Seed == 55);
	CHECK(view.Lighting.Ambient.R == 0.123f);
	camera.WeatherEffects.Precipitation.reset();
	camera.WeatherEffects.HasLighting = false;
	REQUIRE(render::BindWorldView(frame, camera, binding, view));
	CHECK(view.WeatherParticles.empty());
	CHECK(view.Lighting.Ambient == frame.Lighting.Ambient);
}

TEST_CASE(
	"trusted weather stream names retain accepted paths while provider edits wait",
	"[render][world-view][weather]"
) {
	RegisterViewClasses();
	ecs::Store store("trusted-weather-name");
	weather::StatefulWeatherCheckpoint checkpoint{10, 1, 1, {std::byte{1}}};
	const auto provider = AddStatefulWeather(store, checkpoint);
	render::WorldViewFrame frame;
	const core::Name owner("trusted-weather-name");
	render::CollectWorldView(store, owner, frame);
	const auto currentPath = weather::WeatherLayerName(store, provider);
	REQUIRE_FALSE(currentPath.empty());
	CHECK(frame.WeatherSimulationLayer.Text() == currentPath);
	const auto initialName = frame.WeatherSimulationLayer;
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherSimulationLayer == initialName);
	scene::WeatherAcceptedDefinition accepted{*store.Get<scene::WeatherCompute>(provider), currentPath};
	accepted.Controls.TerrainRevision = 7;
	store.Set(provider, accepted);
	store.GetMutable<scene::WeatherCompute>(provider)->TerrainRevision = 19;
	const core::Name renamed("WeatherAfterBacklog");
	REQUIRE(store.SetProperty(provider, core::Name("Name"), &renamed, sizeof(renamed)));
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherSimulationLayer.Text() == currentPath);
	CHECK(frame.WeatherTerrainRevision == accepted.Controls.TerrainRevision);
	store.Remove<scene::WeatherAcceptedDefinition>(provider);
	const auto renamedPath = weather::WeatherLayerName(store, provider);
	REQUIRE(renamedPath != currentPath);
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherSimulationLayer.Text() == renamedPath);

	accepted.Layer = "Canonical.Accepted.Provider#default";
	store.Set(provider, accepted);
	render::CollectWorldView(store, owner, frame);
	CHECK(frame.WeatherSimulationLayer.Text() == accepted.Layer);
	render::WorldCameraFrame camera;
	render::WorldViewBinding binding{};
	binding.World = 3;
	binding.Name = owner;
	binding.Identity = store.Identity();
	render::View view;
	REQUIRE(render::BindWorldView(frame, camera, binding, view));
	CHECK(view.WeatherSimulationLayer == frame.WeatherSimulationLayer);
	CHECK(view.WeatherTerrainRevision == frame.WeatherTerrainRevision);
	store.GetMutable<scene::WeatherCompute>(provider)->Enabled = false;
	accepted.Controls.Enabled = false;
	store.Set(provider, accepted);
	render::CollectWorldView(store, owner, frame);
	CHECK_FALSE(frame.WeatherSimulationLayer.IsValid());
	CHECK(frame.WeatherTerrainRevision == 0);
}

TEST_CASE("a lamp lights the world from where its part is drawn", "[render][world-view]") {
	RegisterViewClasses();
	ecs::Store store("lamps-between-ticks");
	store.SetResource(render::DrawList{});
	const auto workspace = scene::InstallServices(store);
	const auto carrier = PartAt(store, {10.0f, 2.0f, 0.0f});
	REQUIRE(store.SetParent(carrier, workspace));
	const auto under = [&](const char *className, ecs::Entity parent) {
		const auto child = store.CreateInstance(ecs::Classes::Find(core::Name(className)), className);
		REQUIRE(store.SetParent(child, parent));
		return child;
	};
	const auto socket = under("Attachment", carrier);
	const core::CFrame inside(core::Vector3{0.0f, 0.0f, 0.25f});
	store.GetMutable<scene::Attachment>(socket)->Frame = inside;
	const auto bulb = under("PointLight", carrier), torch = under("SpotLight", socket);
	const auto glow = under("LightEmitter", carrier);
	// One range each tells them apart in the collected rows.
	store.GetMutable<scene::Light>(bulb)->Range = 11.0f;
	store.GetMutable<scene::Light>(torch)->Range = 12.0f;
	store.GetMutable<scene::LightEmitter>(glow)->Range = 13.0f;
	// A part shown for the first time starts where it is, so it is shown first.
	REQUIRE(scene::SyncRendered(store) == 1);

	const core::CFrame before(core::Vector3{10.0f, 2.0f, 0.0f});
	const core::CFrame now =
		core::CFrame(core::Vector3{12.0f, 2.0f, 0.0f}) * core::CFrame::Angles(0.0f, 0.8f, 0.0f);
	store.AdvanceTick(1.0f / 60.0f);
	store.Set(carrier, scene::PreviousTransform{before});
	store.Set(carrier, scene::Transform{now});
	(void)scene::ResolveAttachments(store);

	const auto check = [&](const core::CFrame &wanted) {
		std::vector<render::SceneLight> lights;
		REQUIRE(render::CollectLights(store, {}, lights) == 3);
		const auto at = [&](float range) -> const render::SceneLight & {
			const auto found = std::ranges::find(lights, range, &render::SceneLight::Range);
			REQUIRE(found != lights.end());
			return *found;
		};
		const core::Vector3 held = (wanted * inside).Position;
		CHECK((at(11.0f).Position - wanted.Position).Magnitude() < 1e-4f);
		CHECK((at(12.0f).Position - held).Magnitude() < 1e-4f);
		CHECK((at(13.0f).Position - wanted.Position).Magnitude() < 1e-4f);
		const auto face = scene::NormalOf(store.Get<scene::Light>(torch)->Face);
		CHECK((at(12.0f).Direction - wanted.VectorToWorldSpace(face)).Magnitude() < 1e-4f);
		// The part that is kept from shadowing its lamp is the drawn one too.
		for (const float range : {11.0f, 12.0f, 13.0f}) {
			CHECK(at(range).HousingReach > 0.0f);
			CHECK((at(range).Housing - wanted.Position).Magnitude() < 1e-4f);
		}
	};
	const auto drawn = [&] {
		const auto *list = store.Resource<render::DrawList>();
		REQUIRE(list->Instances.size() == 1);
		return list->Instances[0].Frame;
	};
	for (const float alpha : {0.0f, 0.25f, 0.5f, 1.0f}) {
		INFO("alpha " << alpha);
		store.SetFrame(1.0f / 240.0f, alpha);
		render::CollectInstances(store);
		REQUIRE(std::abs(drawn().Position.X - (10.0f + 2.0f * alpha)) < 1e-4f);
		check(drawn());
	}

	// A record of the world has the light at the tick, whatever is drawn.
	store.SetFrame(1.0f / 240.0f, 0.25f);
	scene::ResolvedLocalLight resolved;
	REQUIRE(
		scene::ResolveLocalLight(store, torch, *store.Get<scene::Light>(torch), resolved) ==
		scene::LocalLightRejection::None
	);
	CHECK((resolved.Position - (now * inside).Position).Magnitude() < 1e-4f);

	// A picture of the tick itself has its lamps there as well.
	{
		const scene::PictureAtTick still(store);
		render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
		REQUIRE(std::abs(drawn().Position.X - 12.0f) < 1e-4f);
		check(drawn());
	}
	CHECK(store.Time().Alpha == 0.25f);

	// A hidden part has no sure last tick, so its lamps stay at this one.
	store.SetFrame(1.0f / 240.0f, 0.25f);
	store.Remove<scene::Rendered>(carrier);
	check(now);
	store.Set(carrier, scene::Rendered{});

	// A cut has no way between its two places, so nothing is lit there.
	const core::CFrame there(
		core::Vector3{-40.0f, 6.0f, 9.0f}, core::CFrame::Angles(0.0f, 2.0f, 0.0f).Rotation()
	);
	REQUIRE(scene::CutTo(store, carrier, there));
	render::CollectInstances(store);
	CHECK((drawn().Position - there.Position).Magnitude() < 1e-4f);
	check(there);

	// What is at rest is lit by the same bits in every picture, also from an
	// attachment on an attachment.
	const auto tip = under("Attachment", socket);
	store.GetMutable<scene::Attachment>(tip)->Frame = inside;
	store.GetMutable<scene::Light>(under("PointLight", tip))->Range = 14.0f;
	std::vector<render::SceneLight> first, later;
	REQUIRE(render::CollectLights(store, {}, first) == 4);
	const auto nested = std::ranges::find(first, 14.0f, &render::SceneLight::Range);
	REQUIRE(nested != first.end());
	CHECK((nested->Position - (there * inside * inside).Position).Magnitude() < 1e-4f);
	for (const float alpha : {0.0f, 0.3f, 0.7f, 1.0f}) {
		store.SetFrame(1.0f / 240.0f, alpha);
		render::CollectInstances(store);
		REQUIRE(render::CollectLights(store, {}, later) == 4);
		for (size_t index = 0; index < first.size(); ++index) {
			CHECK(later[index].Position == first[index].Position);
			CHECK(later[index].Direction == first[index].Direction);
			CHECK(later[index].Housing == first[index].Housing);
		}
	}
}

TEST_CASE("a light field is collected as a shadow-casting light past its own part", "[render][world-view]") {
	RegisterViewClasses();
	ecs::Store store("light-field-collection");
	const auto workspace = scene::InstallServices(store);
	const auto anchor = PartAt(store, {3.0f, 1.0f, -2.0f});
	REQUIRE(store.SetParent(anchor, workspace));
	const auto field = store.CreateInstance(ecs::Classes::Find(core::Name("LightEmitter")), "glow");
	REQUIRE(store.SetParent(field, anchor));
	auto emitter = *store.Get<scene::LightEmitter>(field);
	emitter.Colour = {1.0f, 0.5f, 0.25f};
	emitter.Brightness = 4.0f;
	emitter.Range = 9.0f;
	store.Set(field, emitter);

	std::vector<render::SceneLight> lights;
	REQUIRE(render::CollectLights(store, {}, lights) == 1);
	CHECK(lights[0].Position == core::Vector3{3.0f, 1.0f, -2.0f});
	CHECK(lights[0].Range == 9.0f);
	CHECK(lights[0].Colour.G == 2.0f);
	CHECK(lights[0].Shadows);
	CHECK(lights[0].ShadowNear > store.Get<scene::Bounds>(anchor)->HalfExtent.Magnitude());
	CHECK(lights[0].Housing == lights[0].Position);
	CHECK(lights[0].HousingReach > 0.0f);
	// A lamp is as big as its part, but no wall and no speck.
	const auto sizeIn = [&](const core::Vector3 &half) {
		store.GetMutable<scene::Bounds>(anchor)->HalfExtent = half;
		REQUIRE(render::CollectLights(store, {}, lights) == 1);
		return lights[0].Radius;
	};
	const core::Vector3 was = store.Get<scene::Bounds>(anchor)->HalfExtent;
	CHECK(std::abs(sizeIn({0.1f, 0.1f, 0.1f}) - 0.138f) < 0.001f);
	CHECK(sizeIn({0.01f, 0.01f, 0.01f}) == render::SceneLight{}.Radius);
	CHECK(sizeIn({20.0f, 20.0f, 0.1f}) == 0.5f);
	sizeIn(was);

	// A lamp on an attachment is housed only while the attachment is in the part.
	const auto socket = store.CreateInstance(ecs::Classes::Find(core::Name("Attachment")), "socket");
	REQUIRE(store.SetParent(socket, anchor));
	const auto lamp = store.CreateInstance(ecs::Classes::Find(core::Name("PointLight")), "lamp");
	REQUIRE(store.SetParent(lamp, socket));
	const auto housedAt = [&](core::Vector3 position) {
		store.GetMutable<scene::Attachment>(socket)->Frame.Position =
			position - core::Vector3{3.0f, 1.0f, -2.0f};
		REQUIRE(render::CollectLights(store, {}, lights) == 2);
		const auto found = std::ranges::find_if(lights, [&](const render::SceneLight &light) {
			return (light.Position - position).Magnitude() < 1e-4f;
		});
		REQUIRE(found != lights.end());
		return found->HousingReach > 0.0f;
	};
	CHECK(housedAt({3.1f, 1.0f, -2.0f}));
	CHECK_FALSE(housedAt({3.0f, 90.0f, -2.0f}));
	store.Destroy(lamp);

	emitter.Enabled = false;
	store.Set(field, emitter);
	CHECK(render::CollectLights(store, {}, lights) == 0);
}
