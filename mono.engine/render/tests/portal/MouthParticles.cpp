// Particles that float beyond a doorway or a round mouth show through it, where they float and
// no further: a wall there hides them, and so does the plane of the mouth they stand behind.

#include "../PictureScenes.hpp"
#include "../StageFixture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.mouthparticles")

namespace {
	constexpr float BEYOND = 300.0f;

	scene::DrawInstance Block(uint64_t source, core::Vector3 at, core::Vector3 half) {
		scene::DrawInstance row;
		row.Source = source;
		row.Texture = core::Name("stage.white");
		row.Frame.Position = at;
		row.HalfExtent = half;
		row.Tint = {0.5f, 0.5f, 0.5f};
		row.SpecularFactor = 0.0f;
		return row;
	}

	// A cloud of still green particles at a place, stepped until they are there.
	struct Cloud {
		ecs::Store World{"mouth-particles"};
		ParticleFrame Rows;

		explicit Cloud(const core::Vector3 &at) {
			effects::InstallParticles(World, 4'096, 4'096);
			World.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
			scene::PartDesc description;
			description.Simulated = false;
			description.Frame.Position = at;
			description.Size = {0.02f, 0.02f, 0.02f};
			const ecs::Entity part = scene::MakePart(World, description);
			const ecs::Entity emitter =
				World.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
			REQUIRE(World.SetParent(emitter, part));
			auto *settings = World.GetMutable<effects::ParticleEmitter>(emitter);
			settings->Rate = 60.0f;
			settings->Lifetime = core::NumberRange{100.0f, 100.0f};
			settings->Speed = core::NumberRange{0.0f, 0.0f};
			settings->Size = core::NumberSequence{2.0f};
			settings->Transparency = core::NumberSequence{0.0f};
			settings->Colour = core::ColorSequence{core::Color3{0, 1, 0}};
		}

		void Step(test::Stage &stage) {
			scene::ResolveAttachments(World);
			effects::RefreshEmitters(World);
			(void)effects::StepParticles(World, 1.0f / 60.0f);
			CollectParticleBatches(World, Rows);
			stage.View.Particles = Rows.Batches;
			stage.View.ParticleRevision = Rows.Revision;
			stage.View.ParticleLayoutRevision = Rows.LayoutRevision;
			stage.View.ParticleResidentRevision = Rows.ResidentRevision;
			stage.View.ParticleBlocks = Rows.BlockCount;
			stage.View.ParticlePool = Rows.Pool;
			stage.View.ParticleOrigin = Rows.Origin;
			stage.View.ParticleDelta = 1.0f / 60.0f;
		}
	};
}

TEST_CASE("particles beyond a doorway or a mouth show through it", "[render][wormhole][particles][gpu]") {
	test::Stage stage(320, 180);
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Use(test::Raster());
	stage.View.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.3f, 0.3f, 0.3f};
	stage.View.Lighting.WormholeCount = 1;
	scene::RegisterSceneClasses();
	effects::RegisterEffectClasses();

	// How many pixels of the opening are green with the cloud `metres` before the far mouth.
	const auto green = [&](scene::WormholeShape mouth, float metres, bool wall, const std::string &name) {
		const core::Vector2 half =
			mouth == scene::WormholeShape::Box ? core::Vector2{3.0f, 1.9f} : core::Vector2{1.7f, 1.7f};
		stage.View.Lighting.Wormholes[0] =
			test::PassageScene(mouth, {0.0f, 2.0f, 0.0f}, {BEYOND, 2.0f, 0.0f}, half);
		stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 2.0f, 5.0f}, {0.0f, 2.0f, 0.0f});
		stage.Rows.clear();
		for (const float place : {0.0f, BEYOND})
			stage.Rows.push_back(Block(stage.Rows.size() + 1, {place, -0.5f, 0.0f}, {20.0f, 0.5f, 20.0f}));
		if (wall) stage.Rows.push_back(Block(3, {BEYOND, 2.0f, -2.0f}, {6.0f, 4.0f, 0.1f}));
		// A world of its own each time, so none shows the particles of the one before.
		stage.View.World++;
		stage.View.WorldName = core::Name("world:mouth-" + std::to_string(stage.View.World));
		Cloud cloud({BEYOND, 2.0f, -metres});
		for (int tick = 0; tick < 30; ++tick) {
			cloud.Step(stage);
			stage.Draw();
		}
		const test::HdrImage picture = stage.Capture("image-export");
		picture.Save(name);
		stage.View.Particles = {};
		stage.View.ParticlePool = stage.View.ParticleBlocks = 0;
		size_t count = 0;
		for (const glm::vec4 &pixel : picture.Pixels)
			count += pixel.g > 0.05f && pixel.g > 2.0f * pixel.r && pixel.g > 2.0f * pixel.b;
		return count;
	};
	for (const scene::WormholeShape mouth : {scene::WormholeShape::Box, scene::WormholeShape::Sphere}) {
		const std::string what = mouth == scene::WormholeShape::Box ? "doorway" : "mouth";
		INFO(what);
		CHECK(green(mouth, 4.0f, false, what + " open") > 40);
		CHECK(green(mouth, 4.0f, true, what + " walled") == 0);
	}
	// A flat doorway shows only what lies beyond the plane of its other side.
	CHECK(green(scene::WormholeShape::Box, -4.0f, false, "doorway behind") == 0);

	// Rays go by particles, so over what they see through a doorway these are drawn.
	const size_t drawn = green(scene::WormholeShape::Box, 4.0f, false, "doorway open");
	for (const char *frame : {"Ray Traced Quality", "Path Traced"}) {
		INFO(frame);
		stage.Use(test::Preset(frame, "set \"scale\" \"1\" \"upscale\"\n"));
		const size_t traced = green(scene::WormholeShape::Box, 4.0f, false, std::string("open ") + frame);
		CHECK(traced > drawn * 9 / 10);
		CHECK(traced < drawn * 11 / 10);
		CHECK(green(scene::WormholeShape::Box, 4.0f, true, std::string("walled ") + frame) == 0);
		CHECK(green(scene::WormholeShape::Box, -4.0f, false, std::string("behind ") + frame) == 0);
	}
}
