// Where a particle's picture sinks into the ground or into water, a `DepthFade` takes the hard
// line away. The halo about a particle fades with it.

#include "../RenderFixture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <span>
#include <string>

TEST_SUITE_ID("engine.render.particle-fade-gpu")
TEST_DEPENDS("engine.render.particleorigingpu")
TEST_DEPENDS("engine.render.water")

TEST_CASE("a particle fades in front of ground and of water", "[render][gpu][particles][water][.]") {
	using namespace engine;
	using namespace engine::render;
	constexpr uint32_t SIZE = 240;
	const core::Name world("particle-fade-world"), name("particle-fade");
	test::FixtureDevice device;
	device.Initialise();
	if (!device.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(name, graph));

	ecs::Store store("particle-fade");
	scene::RegisterSceneClasses();
	water::RegisterWaterTypes();
	effects::RegisterEffectClasses();
	effects::InstallParticles(store, 4096, 4096);
	store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
	const ecs::Entity workspace = scene::InstallServices(store);

	// One white square four metres wide that stands still and faces the eye. The ground, or
	// the water, cuts it 1.1 metres under its middle.
	scene::PartDesc description;
	description.Simulated = false;
	description.Frame.Position = {0, 0, -10};
	description.Size = {0.01f, 0.01f, 0.01f};
	const ecs::Entity part = scene::MakePart(store, description);
	REQUIRE(store.SetParent(part, workspace));
	const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
	REQUIRE(store.SetParent(emitter, part));
	{
		auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
		settings->Rate = 0;
		settings->Lifetime = core::NumberRange{1000, 1000};
		settings->Speed = core::NumberRange{0, 0};
		settings->Size = core::NumberSequence{4};
		settings->LightInfluence = 0;
	}

	// Nothing is lit, so the ground and the water are black.
	std::array<scene::DrawInstance, 1> rows;
	rows[0].Source = 10;
	rows[0].Frame.Position = {0, -2, 0};
	rows[0].HalfExtent = {200, 1, 200};
	rows[0].Tint = {0, 0, 0};
	const SceneTarget target{SIZE, SIZE};
	View view;
	view.World = 743;
	view.WorldName = world;
	view.Pipeline = name;
	view.Target = &target;
	view.Instances = rows;
	view.CameraFrame = core::CFrame::LookAt({0, 5, 0}, {0, 0, -10});
	view.Camera.FieldOfViewRadians = 0.6981317f;
	view.OverrideLighting = true;
	view.Lighting.Direct = {0, 0, 0};
	view.Lighting.Ambient = view.Lighting.OutdoorAmbient = {0, 0, 0};
	view.Lighting.FogEnd = 100000;

	ParticleFrame particles;
	// The brightness down the middle column, from the middle of the square on.
	const auto column = [&](const char *label, float fade) {
		REQUIRE(store.SetProperty(emitter, core::Name("DepthFade"), &fade, sizeof(fade)));
		SyncWater(device.Render, store, world);
		for (int frame = 0; frame < 4; ++frame) {
			const float seconds = frame == 0 ? 1.0f / 60.0f : 0.0f;
			scene::ResolveAttachments(store);
			effects::RefreshEmitters(store);
			(void)effects::StepParticles(store, seconds);
			store.ClearChanges();
			CollectParticleBatches(store, particles);
			view.Particles = particles.Batches;
			view.ParticleRevision = particles.Revision;
			view.ParticleLayoutRevision = particles.LayoutRevision;
			view.ParticleResidentRevision = particles.ResidentRevision;
			view.ParticleBlocks = particles.BlockCount;
			view.ParticlePool = particles.Pool;
			view.ParticleOrigin = particles.Origin;
			view.ParticleDelta = seconds;
			view.Damage = {.Scene = true, .Objects = true, .Environment = true};
			OverlayImage overlay;
			REQUIRE(device.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		}
		const auto image = test::CaptureSlot(device.Render, view.Slot, SIZE, SIZE);
		// Set to a folder, each picture is kept there to look at.
		if (const char *folder = std::getenv("MONO_WATER_IMAGES"))
			test::WriteImagePreview(
				std::filesystem::path(folder) / ("fade-" + std::string(label) + ".ppm"), image.View()
			);
		std::array<int, SIZE / 2> green;
		for (uint32_t row = 0; row < SIZE / 2; ++row)
			green[row] = std::to_integer<int>(
				image.Bytes[(SIZE / 2 + row) * image.RowStrideBytes + (SIZE / 2) * 4 + 1]
			);
		return green;
	};
	const auto hardest = [](const auto &line) {
		int most = 0;
		for (size_t row = 1; row < line.size(); ++row)
			most = std::max(most, std::abs(line[row] - line[row - 1]));
		return most;
	};
	const auto check = [&](const char *place) {
		INFO(place);
		const std::string hard = std::string(place) + "-hard", soft = std::string(place) + "-soft";
		const auto whole = column(hard.c_str(), 0.0f), faded = column(soft.c_str(), 2.0f);
		INFO("hardest edge " << hardest(whole) << ", with a fade " << hardest(faded));
		CHECK(hardest(whole) > 120);
		CHECK(hardest(faded) < 60);
		// Away from the ground nothing changes, and nothing shows below the line.
		CHECK(faded[0] == whole[0]);
		CHECK(faded.back() == whole.back());
		for (size_t row = 0; row < whole.size(); ++row)
			CHECK(faded[row] <= whole[row]);
	};

	REQUIRE(effects::EmitParticles(store, emitter, 1));
	check("ground");
	view.Camera.Projection = scene::CameraProjection::Orthographic;
	view.Camera.OrthographicSize = 8.0f;
	check("ground-parallel");
	view.Camera.Projection = scene::CameraProjection::Perspective;

	// A small square with a halo: the glow lies on the square, thins out from its middle on and
	// is seen beyond its edge, and the ground hides both.
	{
		const auto set = [&](const char *property, float value) {
			REQUIRE(store.SetProperty(emitter, core::Name(property), &value, sizeof(value)));
		};
		store.GetMutable<effects::ParticleEmitter>(emitter)->Size = core::NumberSequence{1};
		const auto bare = column("bare", 0.0f);
		set("HaloSize", 4.0f);
		set("HaloStrength", 0.5f);
		const auto glowing = column("halo", 0.0f), faded = column("halo-soft", 2.0f);
		const auto edge = size_t(std::ranges::find(bare, 0) - bare.begin());
		REQUIRE(edge > 4);
		REQUIRE(edge + 8 < bare.size());
		CHECK(glowing[0] >= bare[0]);
		CHECK(glowing[edge + 1] > 40);
		CHECK(glowing[edge + 1] < bare[0]);
		CHECK(glowing.back() == bare.back());
		for (size_t row = edge + 1; row < glowing.size(); ++row) {
			CHECK(glowing[row] <= glowing[row - 1]);
			CHECK(faded[row] <= glowing[row]);
		}
		CHECK(faded[edge + 1] < glowing[edge + 1]);
		set("HaloSize", 0.0f);
		store.GetMutable<effects::ParticleEmitter>(emitter)->Size = core::NumberSequence{4};
	}

	// The water stands where the ground was, and the ground lies three metres under it.
	rows[0].Frame.Position = {0, -5, 0};
	const ecs::Entity lake = store.CreateInstance(scene::WaterBodyClass(), "Lake");
	auto *body = store.GetMutable<scene::WaterBody>(lake);
	body->Shape = scene::WaterShape::Rectangle;
	body->Size = {300, 3, 300};
	body->Level = -1.0f;
	store.GetMutable<scene::WaterWaves>(lake)->Model = scene::WaterWaveModel::Calm;
	auto *look = store.GetMutable<scene::WaterAppearance>(lake);
	look->Colour = {0, 0, 0};
	look->Foam = look->Ripples = 0;
	REQUIRE(store.SetParent(lake, workspace));
	check("water");
}
