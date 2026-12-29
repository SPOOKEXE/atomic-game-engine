// What the scene hides of what is drawn over it: beams, particles, panels, rain, far plants
// that move, and what is left out because a wall covers it. All of them ask which of two depths is
// nearer. And where the camera's own motion ends, which asks whether anything was drawn. The answers here are
// pictures, metres and counts, so none depends on how depth is stored.
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "StageFixture.hpp"
#include "foliage/FoliageDevice.hpp"
#include "foliage/FoliageShapes.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "upscale/UpscaleFrame.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.effect-depth")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr glm::quat FACING{1, 0, 0, 0};
	constexpr uint32_t WIDTH = 256, HEIGHT = 160;

	// Two peeled layers of what is drawn over the scene, exported with their metres.
	std::string Peeled() {
		std::string lines = "resource \"panel\" colour RGBA16F\nresource \"panel-z\" depth D32F\n";
		for (const std::string name : {"front", "behind"}) {
			lines += "resource \"" + name + "\" colour RGBA16F\n";
			lines += "resource \"" + name + "-metres\" colour R32F\n";
			lines += "resource \"" + name + "-z\" depth D32F\n";
			lines += "node \"" + name + "\" \"transparent-layer\" view\n";
			lines += "reads \"depth\" \"opaque-z\"\n";
			if (name == "behind") lines += "reads \"front-z\" \"previous-z\"\n";
			lines += "reads \"ordered-entities\" \"entities\"\nreads \"lod-instances\" \"instances\"\n";
			lines += "writes \"" + name + "\" \"colour\"\n";
			lines += "writes \"" + name + "-metres\" \"depth\"\n";
			lines += "writes \"" + name + "-z\" \"z\"\n";
			lines += "writes \"panel\" \"interface-colour\"\nwrites \"panel-z\" \"interface-z\"\n";
		}
		std::string text = BeforeOutput(Raster(), lines);
		for (const std::string name : {"front", "behind"})
			text += ExportNode(name + "-export", name) + "reads \"" + name + "-metres\" \"depth\"\n";
		return text;
	}

	struct Layer {
		HdrImage Colour;
		std::vector<float> Metres;
	};

	Layer CaptureLayer(Stage &stage, const char *node) {
		const uint64_t token =
			QueueResourceImage(stage.Fixture.Render, stage.View.Pipeline, core::Name(node), stage.View.Slot);
		REQUIRE(token != 0);
		REQUIRE(stage.Draw().Submitted);
		for (int tries = 0; tries < 10000; ++tries) {
			const auto taken = TakeResourceImage(stage.Fixture.Render, token);
			if (!taken) {
				SDL_Delay(1);
				continue;
			}
			REQUIRE(taken->Status == ResourceImageStatus::Ok);
			const size_t pixels = size_t(taken->Width) * taken->Height;
			REQUIRE(taken->Depth.size() == pixels * sizeof(float));
			Layer layer{{taken->Width, taken->Height, {}}, std::vector<float>(pixels)};
			std::memcpy(layer.Metres.data(), taken->Depth.data(), taken->Depth.size());
			for (size_t pixel = 0; pixel < pixels; ++pixel) {
				uint32_t pairs[2];
				std::memcpy(
					pairs,
					&taken->Pixels[pixel / taken->Width * taken->RowStride + pixel % taken->Width * 8],
					8
				);
				layer.Colour.Pixels.emplace_back(
					glm::unpackHalf2x16(pairs[0]), glm::unpackHalf2x16(pairs[1])
				);
			}
			return layer;
		}
		FAIL("no capture of " << node);
		return {};
	}

	// The first `count` numbers of a buffer the last frame wrote.
	std::vector<uint32_t> Numbers(Renderer &renderer, SDL_GPUBuffer *buffer, uint32_t count) {
		REQUIRE(count > 0);
		REQUIRE(buffer != nullptr);
		SDL_GPUDevice *const device = RendererAccess::State(renderer)->Device;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = count * uint32_t(sizeof(uint32_t));
		const auto release = [device](SDL_GPUTransferBuffer *made) {
			gpu::ReleaseTransferBuffer(device, made);
		};
		const std::unique_ptr<SDL_GPUTransferBuffer, decltype(release)> download(
			gpu::CreateTransferBuffer(device, &info), release
		);
		REQUIRE(download);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		const SDL_GPUBufferRegion source{buffer, 0, info.size};
		const SDL_GPUTransferBufferLocation destination{download.get(), 0};
		SDL_DownloadFromGPUBuffer(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		REQUIRE(fence != nullptr);
		const bool done = SDL_WaitForGPUFences(device, true, &fence, 1);
		SDL_ReleaseGPUFence(device, fence);
		REQUIRE(done);
		const auto *mapped =
			static_cast<const uint32_t *>(SDL_MapGPUTransferBuffer(device, download.get(), false));
		REQUIRE(mapped != nullptr);
		std::vector<uint32_t> found(mapped, mapped + count);
		SDL_UnmapGPUTransferBuffer(device, download.get());
		return found;
	}

	// How many survivors the last frame's occlusion test counted.
	uint32_t Survivors(Renderer &renderer) {
		const auto &state = *RendererAccess::State(renderer);
		uint32_t sum = 0;
		for (const uint32_t count : Numbers(renderer, state.Occlusion.Counts, state.OcclusionFrame.RunCount))
			sum += count;
		return sum;
	}

	// A green sheet four metres away and a red one at eight, each over the whole picture, with a
	// black wall between them on the right.
	// @param both Whether both show in the picture on the left. Panels are laid in the order they
	// are listed, so there it may be either.
	void CheckSheets(Stage &stage, bool both) {
		const HdrImage image = stage.Capture("image-export");
		const Layer front = CaptureLayer(stage, "front-export"),
					behind = CaptureLayer(stage, "behind-export");
		REQUIRE(front.Colour.Width == WIDTH);
		REQUIRE(behind.Colour.Width == WIDTH);
		size_t wrongPicture = 0, wrongFront = 0, wrongBehind = 0;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				// The wall's edge itself may go either way.
				if (x + 2 > WIDTH / 2 && x < WIDTH / 2 + 2) continue;
				const bool wall = x > WIDTH / 2;
				const size_t at = size_t(y) * WIDTH + x;
				const glm::vec3 seen = image.At(x, y), first = front.Colour.At(x, y),
								second = behind.Colour.At(x, y);
				const bool green = seen.g > 0.05f, red = seen.r > 0.05f;
				wrongPicture += wall ? !green || seen.r > 0.01f : both ? !(green && red) : !(green || red);
				wrongFront += !(first.g > 0.1f && first.r < 0.01f && std::abs(front.Metres[at] - 4) < 0.01f);
				wrongBehind +=
					wall ? !(second.r < 0.01f && second.g < 0.01f && behind.Metres[at] == 0)
						 : !(second.r > 0.1f && second.g < 0.01f && std::abs(behind.Metres[at] - 8) < 0.01f);
			}
		INFO(
			wrongPicture << " wrong in the picture, " << wrongFront << " in the front layer, " << wrongBehind
						 << " in the one behind"
		);
		CHECK(wrongPicture == 0);
		CHECK(wrongFront == 0);
		CHECK(wrongBehind == 0);
	}
}

TEST_CASE("a wall hides the beams, particles and panels behind it, layer by layer", "[render][gpu]") {
	Stage stage(WIDTH, HEIGHT);
	stage.Use(Peeled());
	stage.Add({20, 0, -6}, FACING, {40, 40}, {0, 0, 0});

	SECTION("beams") {
		std::vector<effects::RibbonVertex> vertices;
		std::vector<effects::RibbonRun> runs;
		// The near one first, so that the order they are drawn in cannot pass for depth.
		for (const auto &[away, colour] : {std::pair{4.0f, 0x8000FF00u}, std::pair{8.0f, 0x800000FFu}}) {
			effects::RibbonRun run{};
			run.First = uint32_t(vertices.size());
			run.Count = 4;
			runs.push_back(run);
			for (const float x : {-30.0f, 30.0f})
				for (const float y : {30.0f, -30.0f})
					vertices.push_back({{x, y, -away}, {x > 0 ? 1.0f : 0.0f, y > 0 ? 0.0f : 1.0f}, colour});
		}
		stage.View.RibbonVertices = vertices;
		stage.View.RibbonRuns = runs;
		CheckSheets(stage, true);
	}

	SECTION("panels") {
		gui::RegisterGuiClasses();
		ecs::Store store("effect-depth-panels");
		InterfacePass interface;
		const auto backend = stage.Fixture.Render.Backend();
		REQUIRE(interface.Initialise(backend.Device, backend.ColourFormat));
		gui::DrawList list;
		for (const auto &[away, colour] :
			 {std::pair{4.0f, core::Color3{0, 1, 0}}, std::pair{8.0f, core::Color3{1, 0, 0}}}) {
			const ecs::Entity host = store.CreateInstance(gui::GuiClass("SurfaceGui"), "Panel");
			gui::SpatialCanvas canvas;
			canvas.Size = {100, 100};
			canvas.Origin = {-30, 30, -away};
			canvas.AxisX = {60, 0, 0};
			canvas.AxisY = {0, -60, 0};
			canvas.Normal = {0, 0, 1};
			store.Set(host, canvas);
			gui::DrawCommand paint;
			paint.Collector = host;
			paint.Spatial = true;
			paint.Bounds = {{0, 0}, {100, 100}};
			paint.Clip = paint.Bounds;
			paint.Tint = colour;
			list.Commands.push_back(paint);
		}
		interface.Submit(list, {WIDTH, HEIGHT}, {WIDTH, HEIGHT}, store);
		stage.Interface = &interface;
		CheckSheets(stage, false);
		stage.Interface = nullptr;
	}

	SECTION("particles") {
		if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
		ecs::Store store("effect-depth-particles");
		effects::RegisterEffectClasses();
		effects::InstallParticles(store, 256, 256);
		store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
		for (const auto &[away, colour] :
			 {std::pair{4.0f, core::Color3{0, 1, 0}}, std::pair{8.0f, core::Color3{1, 0, 0}}}) {
			scene::PartDesc description;
			description.Simulated = false;
			description.Frame.Position = {0, 0, -away};
			description.Size = {0.01f, 0.01f, 0.01f};
			const ecs::Entity part = scene::MakePart(store, description);
			const ecs::Entity emitter =
				store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
			REQUIRE(store.SetParent(emitter, part));
			auto &settings = *store.GetMutable<effects::ParticleEmitter>(emitter);
			settings.Rate = 0;
			settings.Lifetime = core::NumberRange{1000, 1000};
			settings.Speed = core::NumberRange{0, 0};
			settings.Size = core::NumberSequence{40};
			settings.Transparency = core::NumberSequence{0.5f};
			settings.Colour = core::ColorSequence{colour};
			settings.LightInfluence = 0;
			settings.LightEmission = 0;
			REQUIRE(effects::EmitParticles(store, emitter, 1));
		}
		ParticleFrame particles;
		const auto step = [&](float seconds) {
			scene::ResolveAttachments(store);
			effects::RefreshEmitters(store);
			(void)effects::StepParticles(store, seconds);
			store.ClearChanges();
			CollectParticleBatches(store, particles);
			stage.View.Particles = particles.Batches;
			stage.View.ParticleRevision = particles.Revision;
			stage.View.ParticleLayoutRevision = particles.LayoutRevision;
			stage.View.ParticleResidentRevision = particles.ResidentRevision;
			stage.View.ParticleBlocks = particles.BlockCount;
			stage.View.ParticlePool = particles.Pool;
			stage.View.ParticleOrigin = particles.Origin;
			stage.View.ParticleDelta = seconds;
		};
		for (int frame = 0; frame < 3; ++frame) {
			step(1.0f / 60.0f);
			stage.Draw();
		}
		step(0.0f);
		CheckSheets(stage, true);
	}
}

// Rain falls on both sides of a wall that stands on a floor. The splashes behind it would show
// through it, from its foot up to the horizon.
TEST_CASE("a wall hides the splashes of the rain behind it", "[render][gpu]") {
	constexpr uint32_t WIDE = 480, TALL = 270;
	Stage stage(WIDE, TALL);
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Use(Raster());
	stage.View.Lighting.Ambient = {1, 1, 1};
	stage.Add({0, -1, 0}, UPWARDS, {60, 60}, {0, 0, 0});
	stage.Add({10, 1, -3}, FACING, {20, 4}, {0, 0, 0});
	stage.View.RainMillimetresPerHour = 50;
	stage.View.ParticleDelta = 1.0f / 60.0f;
	double seconds = 10.0;
	const auto rain = [&] {
		for (int frame = 0; frame < 24; ++frame) {
			stage.Fixture.Render.SetAnimationTime(seconds += 1.0 / 60.0);
			stage.View.RainSeconds = seconds;
			stage.Draw();
		}
		return stage.Capture("image-export");
	};
	const HdrImage dry = rain();
	// The drops themselves are clear and fall behind the eye. Only their splashes show.
	GpuParticleFieldView drops;
	drops.Source = ecs::Entity{5};
	drops.DefinitionRevision = 1;
	drops.Field.RequestedCount = 16384;
	drops.Field.Layers = 1;
	drops.Field.HalfExtent = {20, 20, 20};
	drops.Field.VelocityResponse = 0;
	drops.Field.Styles[0].Alpha = 0;
	drops.Field.SpawnSamples.push_back({{0, 5, 15}, 2, {0, -9, 0}, 0});
	stage.View.WeatherParticles = std::span<const GpuParticleFieldView>(&drops, 1);
	const HdrImage wet = rain();
	wet.Save("effect-depth-splashes");

	size_t open = 0, through = 0;
	const float metre = float(TALL) / 2 / 3;
	for (uint32_t y = 0; y < TALL; ++y)
		for (uint32_t x = 0; x < WIDE; ++x) {
			const bool splash = wet.At(x, y).g > dry.At(x, y).g + 0.05f;
			if (!splash) continue;
			// How high above its foot the wall is there, in metres. A splash is seven centimetres.
			const float high = 1.0f + (float(TALL) / 2 - float(y)) / metre;
			if (x < WIDE / 2 - 4)
				++open;
			else if (x > WIDE / 2 + 4 && high > 0.15f)
				++through;
		}
	INFO(open << " pixels splash in the open, " << through << " through the wall");
	CHECK(open > 100);
	CHECK(through == 0);
}

// A plant far enough off is a picture of itself, and the wind moves that picture too.
TEST_CASE("the motion of far plants stops at the wall before them", "[render][gpu]") {
	Stage stage(WIDTH, HEIGHT);
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {1, 1, 1};
	stage.Add({0, 0, -30}, FACING, {120, 80}, {0.6f, 0.7f, 0.8f});
	stage.Add({10, 0, -6}, FACING, {20, 20}, {0.4f, 0.3f, 0.2f});
	stage.Use(UpscaledFrame("temporal", 1.0f) + ExportNode("velocity-export", "velocity"));

	scene::RegisterSceneClasses();
	ecs::Store store("effect-depth-plants");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity tree = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(tree, field);
	auto &look = *store.GetMutable<scene::FoliageSpecies>(tree);
	look.AlphaCutoff = 0.0f;
	look.WindStrength = 0.5f;
	look.WindFlutter = 0.03f;
	look.ImpostorDistance = 2.0f;
	look.Meshes[0] = core::Name("effect-depth.tree");
	FoliageShape shape = FoliageTreeShape(48);
	shape.Mesh.Attributes[1].clear();
	REQUIRE(stage.Fixture.Render.AddMesh(look.Meshes[0], shape.Mesh));
	std::vector<scene::FoliageInstance> plants;
	for (const float x : {-7.0f, -4.0f, 4.0f, 7.0f}) {
		core::CFrame frame;
		frame.Position = {x, -2.5f, -12.0f};
		plants.push_back(scene::MakeFoliageInstance(frame, 1.0f));
	}
	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.Foliage = fields;
	stage.View.Wind = core::Vector3{27.0f, 0.0f, 6.0f};

	double seconds = 40.0;
	const auto draw = [&] {
		stage.Fixture.Render.SetAnimationTime(seconds += 1.0 / 60.0);
		stage.Draw();
	};
	draw(), draw();
	const RendererAccess::Impl &state = *RendererAccess::State(stage.Fixture.Render);
	for (int tries = 0; tries < 900 && state.Impostors->WorkSignature() != 0; ++tries) {
		draw();
		SDL_Delay(1);
	}
	// How long the picture took to bake may not choose the moment of the sway that is looked at.
	seconds = 50.0;
	for (int frame = 0; frame < 4; ++frame)
		draw();
	REQUIRE(state.Foliage->Counts().Impostors == 1);
	stage.Fixture.Render.SetAnimationTime(seconds += 1.0 / 60.0);
	const HdrImage motion = stage.Capture("velocity-export");
	size_t open = 0, through = 0;
	for (uint32_t y = 0; y < motion.Height; ++y)
		for (uint32_t x = 0; x < motion.Width; ++x) {
			const glm::vec2 moved = glm::vec2(motion.At(x, y)) * glm::vec2(motion.Width, motion.Height);
			if (glm::length(moved) < 0.02f) continue;
			if (x + 2 < motion.Width / 2)
				++open;
			else if (x > motion.Width / 2 + 2)
				++through;
		}
	INFO(open << " pixels move in the open, " << through << " on the wall");
	CHECK(open > 300);
	CHECK(through == 0);
}

// The motion a capture takes from the camera alone. The sky has none, whichever way it turns.
// The picture's height is no multiple of 64, so its depth lies in a taller image.
TEST_CASE("the camera's motion is a wall's and not the sky's", "[render][gpu]") {
	Stage stage(WIDTH, HEIGHT);
	stage.Add({-20, 0, -8}, FACING, {40, 60}, {0.4f, 0.3f, 0.2f});
	stage.Use(
		graph::Write(graph::DefaultPbrDataCaptureDocument()) +
		ExportNode("motion-export", "camera-motion-vectors")
	);
	stage.View.CameraTemporalId = "effect-depth";
	const auto look = [&](float side, float turn) {
		stage.View.CameraFrame = core::CFrame({side, 0, 0}, glm::angleAxis(turn, glm::vec3(0, 1, 0)));
		++stage.View.CameraTemporalSequence;
	};
	const auto judge = [&](const HdrImage &motion, float least, float most) {
		size_t sky = 0, wrong = 0;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const glm::vec3 moved = motion.At(x, y);
				// The wall ends within a few pixels of the middle.
				if (x > WIDTH / 2 + 12)
					sky += moved.x != 0.0f || moved.y != 0.0f;
				else if (x + 12 < WIDTH / 2)
					wrong += !(moved.x > least && moved.x < most);
			}
		INFO(sky << " pixels of sky move, " << wrong << " of the wall move wrongly");
		CHECK(sky == 0);
		CHECK(wrong == 0);
	};
	look(0, 0);
	stage.Draw();
	// A step of half a metre to the left, 8 m before the wall.
	look(-0.5f, 0);
	const float step = 0.5f / 8 * float(HEIGHT) / 2;
	judge(stage.Capture("motion-export"), step - 0.02f, step + 0.02f);
	// A turn to the left moves the middle by its tangent, and the sides by more.
	look(-0.5f, 0.05f);
	const float turned = std::tan(0.05f) * float(HEIGHT) / 2;
	judge(stage.Capture("motion-export"), turned - 0.5f, turned * 4);
}

// What a wall covers wholly is left out, and what it covers in part is not. The edge of the wall
// lies inside one block of eight pixels, and so do the boxes it cuts, so the blocks of the depth
// pyramid that decide on them hold the wall and what is beside it.
TEST_CASE("only what a wall hides wholly is left out", "[render][gpu]") {
	Stage stage(WIDTH, HEIGHT);
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.View.Lighting.Ambient = {1, 1, 1};
	const float metre = float(HEIGHT) / 2;
	const auto across = [&](float pixel, float away) { return (pixel - float(WIDTH) / 2) / metre * away; };
	const float edge = across(124, 6);
	stage.Add({edge + 10, 0, -6}, FACING, {20, 20}, {0.4f, 0.3f, 0.2f});
	const auto box = [&](float x, float y, float away, core::Color3 colour) {
		stage.Add({x, y, -away}, FACING, {6 / metre * away, 6 / metre * away}, colour);
	};
	uint32_t seen = 0, hidden = 0;
	for (int row = -2; row < 3; ++row) {
		const float up = float(row) * 16 / metre;
		box(across(124, 9), up * 9, 9, {1, 0, 0}), ++seen;
		box(across(60, 9), up * 9, 9, {0, 1, 0}), ++seen;
		box(across(170, 4), up * 4, 4, {0, 0, 1}), ++seen;
		for (const float pixel : {150.0f, 180.0f, 210.0f})
			box(across(pixel, 9), up * 9, 9, {1, 1, 1}), ++hidden;
	}
	stage.Use(Raster());
	const HdrImage all = stage.Capture("image-export");
	stage.View.Slot = 1;
	stage.Use(Raster() + "set \"culling\" \"occlusion\" \"cull-frustum\"\n");
	for (int frame = 0; frame < 2; ++frame) {
		const HdrImage culled = stage.Capture("image-export");
		const auto &plan = RendererAccess::State(stage.Fixture.Render)->OcclusionFrame;
		REQUIRE(plan.Active);
		CHECK(plan.CandidateCount == seen + hidden);
		CHECK(Survivors(stage.Fixture.Render) == seen);
		size_t apart = 0, red = 0;
		for (size_t pixel = 0; pixel < all.Pixels.size(); ++pixel) {
			apart += glm::length(glm::vec3(all.Pixels[pixel] - culled.Pixels[pixel])) > 1e-3f;
			red += culled.Pixels[pixel].r > 2 * culled.Pixels[pixel].g && culled.Pixels[pixel].g < 0.05f;
		}
		CHECK(apart == 0);
		// Half of each cut box is in the open.
		CHECK(red > 5 * 6 * 2);
	}
}

// Boxes and walls from ten metres off to eighteen kilometres. Far off, a depth that is stored
// coarsely puts a box and the wall before it at one place, and the box is drawn for nothing. What is
// left out may never have been seen.
TEST_CASE("a far world looks the same without what its walls hide", "[render][gpu]") {
	Stage stage(WIDTH, HEIGHT);
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.View.Lighting.Ambient = {1, 1, 1};
	stage.View.Camera.NearPlane = 0.1f, stage.View.Camera.FarPlane = 100'000.0f;
	std::mt19937 random(7);
	const auto part = [&](float least, float most) {
		return least + (most - least) * float(random() >> 8) / float(1 << 24);
	};
	const auto add = [&](float away, float side, float up, float size) {
		stage.Add(
			{side * away, up * away, -away},
			FACING,
			{size * away, size * away},
			{part(0.1f, 1), part(0.1f, 1), part(0.1f, 1)}
		);
	};
	uint32_t behind = 0;
	for (int wall = 0; wall < 60; ++wall) {
		const float away = 10.0f * std::pow(1800.0f, part(0, 1));
		const float side = part(-1.4f, 1.4f), up = part(-0.9f, 0.9f);
		add(away, side, up, 0.3f);
		// Boxes a little way behind its middle, which it hides from everywhere.
		for (const float gap : {2.0f, 20.0f, 200.0f})
			add(away + gap, side * away / (away + gap), up * away / (away + gap), 0.02f), ++behind;
	}
	for (int box = 0; box < 1500; ++box) {
		const float away = 10.0f * std::pow(1800.0f, part(0, 1));
		add(away, part(-1.6f, 1.6f), part(-1, 1), part(0.005f, 0.04f));
	}
	stage.Use(Raster());
	const HdrImage all = stage.Capture("image-export");
	all.Save("far-world");
	stage.View.Slot = 1;
	stage.Use(Raster() + "set \"culling\" \"occlusion\" \"cull-frustum\"\n");
	for (int frame = 0; frame < 2; ++frame) {
		const HdrImage culled = stage.Capture("image-export");
		const auto &state = *RendererAccess::State(stage.Fixture.Render);
		REQUIRE(state.OcclusionFrame.Active);
		const uint32_t left = Survivors(stage.Fixture.Render);
		size_t apart = 0;
		for (size_t pixel = 0; pixel < all.Pixels.size(); ++pixel)
			apart += glm::length(glm::vec3(all.Pixels[pixel] - culled.Pixels[pixel])) > 1e-3f;
		INFO(left << " of " << state.OcclusionFrame.CandidateCount << " drawn, " << apart << " pixels apart");
		if (std::getenv("CULL_TABLE") != nullptr && state.OcclusionFrame.RunCount == 1) {
			// The list begins after the walls, which are drawn before anything is tested.
			const auto walls = uint32_t(stage.Rows.size()) - state.OcclusionFrame.CandidateCount;
			std::vector<uint32_t> slots =
				Numbers(stage.Fixture.Render, state.Occlusion.LateIndices, walls + left);
			slots.erase(slots.begin(), slots.begin() + walls);
			std::ranges::sort(slots);
			std::printf("cull: %u of %u drawn:", left, state.OcclusionFrame.CandidateCount);
			for (const uint32_t slot : slots)
				std::printf(" %u", slot);
			std::printf("\n");
		}
		CHECK(apart == 0);
		CHECK(left + behind <= state.OcclusionFrame.CandidateCount);
	}
}
