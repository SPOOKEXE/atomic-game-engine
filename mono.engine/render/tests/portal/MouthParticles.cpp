// Particles that float beyond a doorway or a round mouth show through it, where they float and
// no further: a wall there hides them, and so does the plane of the mouth they stand behind.
// So do signs, and one that stands before a mouth is not lost behind what the mouth shows.

#include "../PictureScenes.hpp"
#include "../StageFixture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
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
	for (const char *frame : {"RayTracedQuality", "PathTraced"}) {
		INFO(frame);
		stage.Use(test::Preset(frame, "set \"scale\" \"1\" \"upscale\"\n"));
		const size_t traced = green(scene::WormholeShape::Box, 4.0f, false, std::string("open ") + frame);
		CHECK(traced > drawn * 9 / 10);
		CHECK(traced < drawn * 11 / 10);
		CHECK(green(scene::WormholeShape::Box, 4.0f, true, std::string("walled ") + frame) == 0);
		CHECK(green(scene::WormholeShape::Box, -4.0f, false, std::string("behind ") + frame) == 0);
	}
}

TEST_CASE(
	"signs beyond a mouth show through it, and those before it stay", "[render][wormhole][signs][gpu]"
) {
	test::Stage stage(480, 270);
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Use(test::Raster());
	stage.View.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.3f, 0.3f, 0.3f};
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 2.0f, 6.0f}, {0.0f, 2.0f, 0.0f});

	gui::RegisterGuiClasses();
	InterfacePass interface;
	REQUIRE(interface.Initialise(
		stage.Fixture.Render.Backend().Device,
		SDL_GPUTextureFormat(stage.Fixture.Render.Backend().ColourFormat)
	));
	stage.Interface = &interface;
	ecs::Store world("mouth-signs");
	const ecs::Entity plate = world.CreateInstance(gui::GuiClass("BillboardGui"), "Plate");
	gui::DrawList list;
	gui::DrawCommand board;
	board.Kind = gui::DrawKind::Rectangle;
	board.Collector = plate;
	board.Spatial = true;
	board.Bounds = board.Clip = {{0, 0}, {100, 100}};
	// What lies under in the same plane never comes through what is drawn over it.
	board.Tint = {1, 0, 0};
	list.Commands.push_back(board);
	board.Bounds = {{3, 7}, {97, 95}};
	board.Tint = {0, 1, 0};
	list.Commands.push_back(board);

	struct Seen {
		size_t Pixels = 0;
		// Of what lies under, which shows in a rim only.
		size_t Under = 0;
		glm::vec2 Middle{0.0f};
	};
	// What of the picture is green with a plate at `at`, after enough frames for every cube.
	float wide = 1.2f;
	const auto look = [&](const core::Vector3 &at, const std::string &name = {}) {
		gui::SpatialCanvas canvas;
		canvas.Kind = gui::SpatialCanvasKind::Billboard;
		canvas.Size = {100, 100};
		canvas.BillboardStuds = {wide, wide};
		canvas.Origin = at;
		canvas.LightInfluence = 0.0f;
		world.Set(plate, canvas);
		interface.Submit(list, {480, 270}, {480, 270}, world, 1);
		for (int frame = 0; frame < 8; ++frame)
			stage.Draw();
		const test::HdrImage picture = stage.Capture("image-export");
		if (!name.empty()) picture.Save(name);
		Seen seen;
		for (size_t index = 0; index < picture.Pixels.size(); ++index) {
			const glm::vec4 &pixel = picture.Pixels[index];
			seen.Under += pixel.r > 0.05f && pixel.r > 2.0f * pixel.g && pixel.r > 2.0f * pixel.b;
			if (pixel.g < 0.05f || pixel.g < 2.0f * pixel.r || pixel.g < 2.0f * pixel.b) continue;
			++seen.Pixels;
			seen.Middle += glm::vec2(index % picture.Width, index / picture.Width);
		}
		if (seen.Pixels != 0) seen.Middle /= float(seen.Pixels);
		return seen;
	};
	const auto build = [&](scene::WormholeShape mouth, bool open, bool wall) {
		const core::Vector2 half =
			mouth == scene::WormholeShape::Box ? core::Vector2{3.0f, 1.9f} : core::Vector2{1.7f, 1.7f};
		stage.View.Lighting.WormholeCount = open ? 1 : 0;
		stage.View.Lighting.Wormholes[0] =
			test::PassageScene(mouth, {0.0f, 2.0f, 0.0f}, {BEYOND, 2.0f, 0.0f}, half);
		stage.Rows.clear();
		for (const float place : {0.0f, BEYOND})
			stage.Rows.push_back(Block(stage.Rows.size() + 1, {place, -0.5f, 0.0f}, {20.0f, 0.5f, 20.0f}));
		if (wall) stage.Rows.push_back(Block(3, {BEYOND, 2.0f, -2.0f}, {6.0f, 4.0f, 0.1f}));
		stage.View.World++;
		stage.View.WorldName = core::Name("world:signs-" + std::to_string(stage.View.World));
	};

	const core::Vector3 before{0.4f, 2.2f, 4.0f}, beyond{BEYOND, 2.0f, -4.0f};
	build(scene::WormholeShape::Sphere, false, false);
	const Seen plain = look(before, "sign alone");
	CHECK(plain.Pixels > 1000);
	for (const scene::WormholeShape mouth : {scene::WormholeShape::Box, scene::WormholeShape::Sphere}) {
		const std::string what = mouth == scene::WormholeShape::Box ? "sign doorway" : "sign mouth";
		INFO(what);
		build(mouth, true, false);
		const Seen over = look(before, what + " before");
		CHECK(over.Pixels > plain.Pixels * 98 / 100);
		CHECK(over.Pixels < plain.Pixels * 102 / 100);
		CHECK(glm::length(over.Middle - plain.Middle) < 0.5f);
		// What stands before both hides it, in a picture of a size that no depth is made in.
		stage.Rows.push_back(Block(4, {0.3f, 2.1f, 4.8f}, {0.8f, 0.8f, 0.05f}));
		CHECK(look(before, what + " behind a board").Pixels == 0);
		stage.Rows.pop_back();

		// A ball shows it smaller, and one that is too small there to read is not drawn.
		if (mouth == scene::WormholeShape::Sphere) {
			CHECK(look(beyond, what + " too small").Pixels == 0);
			wide = 5.0f;
		}
		const Seen through = look(beyond, what + " beyond");
		CHECK(through.Pixels > 200);
		// It stands still in frame after frame.
		for (int again = 0; again < 4; ++again) {
			const Seen next = look(beyond);
			CHECK(next.Pixels == through.Pixels);
			CHECK(next.Middle == through.Middle);
		}
		build(mouth, true, true);
		CHECK(look(beyond, what + " walled").Pixels == 0);
	}
	// A flat doorway shows only what lies beyond the plane of its other side.
	build(scene::WormholeShape::Box, true, false);
	CHECK(look({BEYOND, 2.0f, 4.0f}, "sign doorway behind").Pixels == 0);

	// Round the mouth, over the edges of the cube that the lens reads, it moves on without a leap and
	// keeps its size.
	build(scene::WormholeShape::Sphere, true, false);
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 2.0f, 3.2f}, {0.0f, 2.0f, 0.0f});
	wide = 3.0f;
	Seen last;
	for (int step = 0; step <= 12; ++step) {
		const float turn = glm::radians(33.0f + 2.0f * float(step));
		INFO("turned " << 33 + 2 * step);
		const Seen now = look(
			{BEYOND + 4.0f * std::sin(turn), 2.0f, -4.0f * std::cos(turn)},
			"sign round " + std::to_string(step)
		);
		CHECK(now.Pixels > 200);
		CHECK(now.Under < now.Pixels / 3);
		if (step != 0) {
			CHECK(glm::length(now.Middle - last.Middle) < 4.0f);
			CHECK(float(now.Pixels) > float(last.Pixels) * 0.85f);
			CHECK(float(now.Pixels) < float(last.Pixels) * 1.15f);
		}
		last = now;
	}
}
