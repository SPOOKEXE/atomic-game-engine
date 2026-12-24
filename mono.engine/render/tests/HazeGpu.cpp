// One haze in every way a frame draws a thing: a black post one, six and twenty
// kilometres off has the share of the fog's colour that its distance gives it.

#include "DisplayColour.hpp"
#include "FogRange.hpp"
#include "StageFixture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <regex>
#include <string>

TEST_SUITE_ID("engine.render.haze")
TEST_DEPENDS("engine.render.groundviews")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr float HAZE = 8'000.0f, START = 200.0f;
	constexpr std::array<float, 3> DISTANCES{1'000.0f, 6'000.0f, 20'000.0f};
	const glm::quat FACING(1, 0, 0, 0);

	struct HazeStage : Stage {
		ShaderCompiler Compiler;

		HazeStage() : Stage(240, 160) {
			View.Lighting.FogStart = START;
			// Far nearer than the posts: with haze it must play no part.
			View.Lighting.FogEnd = START + 1.0f;
			View.Lighting.HazeDistance = HAZE;
			View.Camera.FarPlane = 40'000.0f;
			View.Camera.FieldOfViewRadians = 1.0f;
			Use(Raster());
		}

		// A post as wide as it is far off, so it fills the middle of any picture.
		scene::DrawInstance &Post(float x, float z, float size, bool back = false) {
			scene::DrawInstance &post =
				Add({x, 0, z},
					back ? glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0)) : FACING,
					{size, size},
					{0, 0, 0});
			post.CastShadow = false;
			return post;
		}

		// The light in the middle of the picture once it has settled.
		glm::vec3 Middle(int frames, const std::string &name) {
			for (int frame = 0; frame < frames; ++frame)
				Draw();
			const HdrImage image = Capture("image-export");
			image.Save(name);
			return image.At(120, 80);
		}

		// The haze over what now lies `metres` off, against a picture without its colour.
		void Check(const char *way, float metres, int frames = 6) {
			View.Lighting.FogColor = {0, 0, 0};
			const std::string name = std::string("haze ") + way + " " + std::to_string(int(metres));
			const glm::vec3 bare = Middle(frames, name + " bare");
			View.Lighting.FogColor = {0.8f, 0.7f, 0.5f};
			const glm::vec3 seen = Middle(frames, name);
			const float share = 1.0f - std::exp(-(metres - START) / HAZE);
			const glm::vec3 expected =
				bare +
				share *
					glm::vec3(WorkingFromDisplay(0.8f), WorkingFromDisplay(0.7f), WorkingFromDisplay(0.5f));
			INFO(
				way << " at " << metres << " m: " << seen.r << ", " << seen.g << ", " << seen.b << " for "
					<< expected.r << ", " << expected.g << ", " << expected.b << ", bare " << bare.r << ", "
					<< bare.g << ", " << bare.b
			);
			const auto shown = [](float light) {
				return 255.0f * std::pow(std::max(light, 0.0f), 1.0f / 2.2f);
			};
			for (int channel = 0; channel < 3; ++channel)
				CHECK(std::abs(shown(seen[channel]) - shown(expected[channel])) <= 1.0f);
		}
	};
}

TEST_CASE("the haze over a post is one line, however the post is drawn", "[render][gpu][haze]") {
	HazeStage stage;
	SECTION("surfaces") {
		const auto assembled = AssembleShader(
			"haze", "void Surface(SurfaceInput i, inout SurfaceOutput o) {\n	o.Albedo = vec3(0);\n}\n", {}
		);
		REQUIRE(assembled.Error.empty());
		const auto forward = stage.Compiler.Compile(assembled.Forward, ShaderStage::Fragment, "haze");
		const auto gbuffer = stage.Compiler.Compile(assembled.GBuffer, ShaderStage::Fragment, "haze");
		INFO(forward.Error << gbuffer.Error);
		REQUIRE(stage.Fixture.Render.AddMaterialShader(core::Name("haze"), forward.SpirV, {}, gbuffer.SpirV));
		for (const float metres : DISTANCES) {
			stage.Rows.clear();
			stage.Post(0, -metres, metres);
			stage.Check("a surface", metres);
			stage.Rows[0].Transparency = 0.002f;
			stage.Check("a clear surface", metres);
			stage.Rows[0].Shader = core::Name("haze");
			stage.Check("a clear authored surface", metres);
			stage.Rows[0].Transparency = 0.0f;
			stage.Check("an authored surface", metres);
		}
	}
	SECTION("traced light") {
		stage.Use(Preset("Path Traced", "set \"scale\" \"1\" \"upscale\"\n"));
		for (const float metres : DISTANCES) {
			stage.Rows.clear();
			stage.Post(0, -metres, metres);
			stage.Check("a traced surface", metres, 24);
		}
	}
	SECTION("behind a mirror") {
		scene::SurfacePane pane;
		pane.Centre = {0, 0, -3};
		pane.Normal = {0, 0, 1};
		pane.First = {5, 0, 0};
		pane.Second = {0, 2, 0};
		pane.FarPlane = stage.View.Camera.FarPlane;
		const auto eye = scene::ReflectCamera(pane, stage.View.CameraFrame, {});
		REQUIRE(eye.Renders);
		SurfaceView surface;
		surface.Frame = eye.Frame;
		surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
		surface.PaneCentre = pane.Centre;
		surface.PaneNormal = pane.Normal;
		surface.PaneFirst = pane.First;
		surface.PaneSecond = pane.Second;
		surface.PaneFar = pane.FarPlane;
		surface.Width = 640;
		surface.Height = 256;
		stage.View.Surfaces = {&surface, 1};
		for (const float metres : DISTANCES) {
			stage.Rows.clear();
			stage.Post(0, metres - 6.0f, metres, true);
			scene::DrawInstance &mirror = stage.Add({0, 0, -3}, FACING, {10, 4}, {1, 1, 1});
			mirror.Surface = 0;
			mirror.CastShadow = false;
			stage.Check("a post in a mirror", metres);
		}
	}
	SECTION("through a doorway and a round mouth") {
		scene::WormholeState pair;
		pair.FrameA = core::CFrame{core::Vector3{0, 0, -3}};
		pair.FrameB = core::CFrame{core::Vector3{100'000, 0, -3}};
		pair.EntityA = 71;
		pair.EntityB = 72;
		stage.View.Lighting.WormholeCount = 1;
		for (const float metres : DISTANCES) {
			stage.Rows.clear();
			stage.Post(100'000, -metres, metres);
			pair.Shape = scene::WormholeShape::Box;
			pair.Size = {3, 1.9f, 0.01f};
			pair.Depth = pair.Softness = 0.01f;
			stage.View.Lighting.Wormholes[0] = pair;
			stage.Check("a post through a doorway", metres);
			pair.Shape = scene::WormholeShape::Sphere;
			pair.Size = {1.7f, 1.7f, 1.7f};
			pair.Depth = 0.3f;
			pair.Softness = 0.1f;
			stage.View.Lighting.Wormholes[0] = pair;
			stage.Check("a post through a round mouth", metres);
		}
	}
	SECTION("particles") {
		if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
		// No particle is wider than 64 metres, so the lens is narrow.
		stage.View.Camera.FieldOfViewRadians = 0.02f;
		scene::RegisterSceneClasses();
		effects::RegisterEffectClasses();
		for (const float metres : DISTANCES) {
			ecs::Store store("haze-particles");
			effects::InstallParticles(store, 4'096, 4'096);
			store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
			scene::PartDesc description;
			description.Simulated = false;
			description.Frame.Position = {0.0f, 0.0f, -metres};
			description.Size = {0.02f, 0.02f, 0.02f};
			const ecs::Entity part = scene::MakePart(store, description);
			const ecs::Entity emitter =
				store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
			REQUIRE(store.SetParent(emitter, part));
			auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
			settings->Rate = 60.0f;
			settings->Lifetime = core::NumberRange{100.0f, 100.0f};
			settings->Speed = core::NumberRange{0.0f, 0.0f};
			settings->Size = core::NumberSequence{60.0f};
			settings->Transparency = core::NumberSequence{0.0f};
			settings->Colour = core::ColorSequence{core::Color3{0, 0, 0}};
			// A world of its own each time, so none shows the particles of the one before.
			stage.View.World++;
			stage.View.WorldName = core::Name("world:haze-" + std::to_string(stage.View.World));
			ParticleFrame particles;
			stage.Rows.clear();
			for (int tick = 0; tick < 30; ++tick) {
				scene::ResolveAttachments(store);
				effects::RefreshEmitters(store);
				(void)effects::StepParticles(store, 1.0f / 60.0f);
				CollectParticleBatches(store, particles);
				stage.View.Particles = particles.Batches;
				stage.View.ParticleRevision = particles.Revision;
				stage.View.ParticleLayoutRevision = particles.LayoutRevision;
				stage.View.ParticleResidentRevision = particles.ResidentRevision;
				stage.View.ParticleBlocks = particles.BlockCount;
				stage.View.ParticlePool = particles.Pool;
				stage.View.ParticleOrigin = particles.Origin;
				stage.View.ParticleDelta = 1.0f / 60.0f;
				stage.Draw();
			}
			stage.View.ParticleDelta = 0.0f;
			stage.Check("a particle", metres);
			stage.View.Particles = {};
			stage.View.ParticlePool = stage.View.ParticleBlocks = 0;

			stage.View.GpuParticles.emplace();
			auto &field = stage.View.GpuParticles->Field;
			field.RequestedCount = 4'096;
			field.VelocityResponse = 0;
			field.Styles[0] = {.Colour = {0, 0, 0}, .Alpha = 1, .Size = 60, .Acceleration = {}};
			field.HalfExtent = {30'000, 30'000, 30'000};
			for (int sample = 0; sample < 256; ++sample)
				field.SpawnSamples.push_back({{0, 0, -metres}, 600, {}, 0});
			stage.View.ParticleDelta = 0.25f;
			for (int tick = 0; tick < 8; ++tick)
				stage.Draw();
			stage.View.ParticleDelta = 0.0f;
			stage.Check("a particle of a field", metres);
			stage.View.GpuParticles.reset();
		}
	}
	SECTION("water") {
		// Seen from straight above, too deep to show its bed: that has haze of its own.
		ecs::Store store("haze-water");
		scene::RegisterSceneClasses();
		water::RegisterWaterTypes();
		const ecs::Entity workspace = scene::InstallServices(store);
		const ecs::Entity lake = store.CreateInstance(scene::WaterBodyClass(), "Lake");
		store.GetMutable<scene::WaterBody>(lake)->Shape = scene::WaterShape::Rectangle;
		store.GetMutable<scene::WaterBody>(lake)->Size = {1'000, 900, 1'000};
		store.GetMutable<scene::WaterWaves>(lake)->Height = 0.0f;
		REQUIRE(store.SetParent(lake, workspace));
		SyncWater(stage.Fixture.Render, store, stage.View.WorldName);
		stage.View.Camera.FieldOfViewRadians = 0.04f;
		stage.Add({0, -850, 0}, UPWARDS, {1'000, 1'000}, {0, 0, 0});
		for (const float metres : DISTANCES) {
			stage.View.CameraFrame = core::CFrame({0, metres, 0}, UPWARDS);
			stage.Check("water", metres);
		}
	}
}

// The line is easy to write again in a shader, and one that has its own shows a post in
// another haze than what stands beside it.
TEST_CASE("no shader has a fog line of its own", "[render][haze]") {
	CHECK(FogRangeOf(10.0f, 90.0f, 0.0f, 5.0f) == glm::vec2(15.0f, 95.0f));
	CHECK(FogRangeOf(10.0f, 90.0f, 400.0f, 5.0f) == glm::vec2(15.0f, -400.0f));
	const std::filesystem::path root = engine::testing::SourceRoot() / "mono.engine";
	// Taking the start of a fog from something is what every such line does.
	const std::regex own(R"(-\s*[\w.]*[Ff]og\w*\.x\b)");
	REQUIRE(std::regex_search(std::string("(away - pass.Fog.x) / 4.0"), own));
	size_t read = 0, users = 0;
	for (const auto &entry : std::filesystem::recursive_directory_iterator(root)) {
		const std::string kind = entry.path().extension().string();
		if (kind != ".glsl" && kind != ".frag" && kind != ".comp" && kind != ".vert") continue;
		std::ifstream file(entry.path(), std::ios::binary);
		const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
		INFO(entry.path().string());
		CHECK_FALSE(std::regex_search(text, own));
		users += text.find("FogShare(") != std::string::npos ? 1 : 0;
		++read;
	}
	CHECK(read > 100);
	// All that shade something with fog, and the file with the line itself.
	CHECK(users >= 13);
}
