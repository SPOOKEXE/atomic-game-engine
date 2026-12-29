// The `velocity` and `upscale` nodes inside a whole frame on a real device,
// measured against the same scene drawn four times as large and averaged down.

#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "UpscaleFrame.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <tuple>
#include <vector>

TEST_SUITE_ID("engine.render.upscalegpu")
TEST_DEPENDS("engine.render.upscale")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 256, HEIGHT = 160;
	constexpr uint32_t FINE = 4;

	std::string Frame(std::string_view method, float scale) {
		return UpscaledFrame(method, scale) + ExportNode("image-export", "upscaled") +
			   ExportNode("velocity-export", "velocity");
	}

	std::string PlainFrame() {
		return graph::Write(graph::DefaultPbrDocument()) + ExportNode("image-export", "wormholed");
	}

	// Fence posts, slats and a tilted board over a floor: edges at every angle and
	// some of them thinner than a drawn pixel.
	void Dress(Stage &stage) {
		stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.5f, 0.5f, 0.55f};
		stage.View.Lighting.Direct = {1.2f, 1.1f, 1.0f};
		stage.View.Lighting.Direction = {0.4f, -0.8f, -0.45f};
		stage.Add({0, 0, -12}, glm::quat(1, 0, 0, 0), {40, 30}, {0.25f, 0.35f, 0.5f});
		stage.Add({0, -2, -6}, UPWARDS, {30, 14}, {0.6f, 0.55f, 0.45f});
		for (int post = 0; post < 14; ++post)
			stage.Add(
				{-5.2f + 0.8f * post, 0, -7}, glm::quat(1, 0, 0, 0), {0.045f, 5}, {0.95f, 0.92f, 0.85f}
			);
		for (int slat = 0; slat < 9; ++slat)
			stage.Add(
				{-2.5f, -1.4f + 0.35f * slat, -5},
				glm::angleAxis(0.2f, glm::vec3(0, 0, 1)),
				{2.2f, 0.12f},
				{0.8f, 0.2f + 0.08f * slat, 0.15f}
			);
		stage.Add(
			{2.6f, 0.2f, -5}, glm::angleAxis(0.6f, glm::vec3(0, 0, 1)), {1.6f, 1.6f}, {0.1f, 0.6f, 0.3f}
		);
	}

	// The scene as it stands, drawn large and averaged down.
	HdrImage Truth(Stage &stage) {
		const SceneTarget target = stage.Target;
		const core::Name pipeline = stage.View.Pipeline;
		stage.Target.Width = target.Width * FINE;
		stage.Target.Height = target.Height * FINE;
		stage.View.Pipeline = core::Name("truth");
		stage.View.Slot += 7;
		stage.Use(PlainFrame());
		const HdrImage large = stage.Capture("image-export");
		stage.View.Slot -= 7;
		stage.View.Pipeline = pipeline;
		stage.Target = target;
		REQUIRE(large.Width == target.Width * FINE);
		HdrImage small{target.Width, target.Height, {}};
		for (uint32_t y = 0; y < small.Height; ++y)
			for (uint32_t x = 0; x < small.Width; ++x) {
				glm::vec3 sum{0.0f};
				for (uint32_t sample = 0; sample < FINE * FINE; ++sample)
					sum += large.At(x * FINE + sample % FINE, y * FINE + sample / FINE);
				small.Pixels.emplace_back(sum / float(FINE * FINE), 1.0f);
			}
		return small;
	}
}

TEST_CASE("motion vectors say where each surface came from", "[render][gpu][upscale][.]") {
	Stage stage(WIDTH, HEIGHT);
	stage.Add({0, 0, -8}, glm::quat(1, 0, 0, 0), {40, 30}, {0.5f, 0.5f, 0.5f});
	stage.Add({-1, 0, -4}, glm::quat(1, 0, 0, 0), {2, 2}, {0.9f, 0.1f, 0.1f});
	// A floor whose distance differs from line to line.
	stage.Add({0, -2, -5}, UPWARDS, {40, 6}, {0.3f, 0.3f, 0.3f});
	stage.Use(Frame("temporal", 0.5f));
	for (int frame = 0; frame < 3; ++frame) {
		const FrameResult drawn = stage.Draw();
		CHECK(drawn.Ran(core::Name("velocity")));
		CHECK(drawn.Ran(core::Name("upscale")));
	}
	const HdrImage still = stage.Capture("velocity-export");
	REQUIRE(still.Width == WIDTH / 2);
	REQUIRE(still.Height == HEIGHT / 2);
	float worst = 0.0f;
	for (const glm::vec4 &pixel : still.Pixels)
		worst = std::max({worst, std::abs(pixel.x), std::abs(pixel.y)});
	CHECK(worst < 1e-4f);

	// The near panel moves right by half a metre. At a distance the picture is twice
	// that high and `aspect` times as wide, for a field of view of 90 degrees.
	const float aspect = float(WIDTH) / float(HEIGHT);
	const uint32_t panelX = uint32_t((0.5f - 0.5f / (4 * aspect)) * still.Width);
	const uint32_t middle = still.Height / 2;
	stage.Rows[1].Frame.Position.X += 0.5f;
	const HdrImage moved = stage.Capture("velocity-export");
	const float wide = 0.5f / (2 * 4 * aspect);
	INFO(moved.At(panelX, middle).x << " for " << wide);
	CHECK(std::abs(moved.At(panelX, middle).x - wide) < 0.02f * wide);
	CHECK(std::abs(moved.At(panelX, middle).y) < 1e-3f);
	CHECK(std::abs(moved.At(4, 4).x) < 1e-4f);

	// The same step as a cut of the panel alone leaves it nothing to move from, and
	// the next step counts again.
	const auto stepped = [&](uint16_t cuts, float step) {
		stage.Rows[1].Cuts = cuts;
		stage.Rows[1].Frame.Position.X += step;
		return stage.Capture("velocity-export").At(panelX, middle).x;
	};
	CHECK(std::abs(stepped(1, -0.5f)) < 1e-4f);
	CHECK(std::abs(stepped(1, 0.5f) - wide) < 0.02f * wide);

	// The camera moves right by a quarter: everything goes left, the near panel
	// twice as far.
	stage.View.CameraFrame.Position.X += 0.25f;
	const HdrImage panned = stage.Capture("velocity-export");
	const float near = -0.25f / (2 * 4 * aspect), far = -0.25f / (2 * 8 * aspect);
	CHECK(std::abs(panned.At(panelX, middle).x - near) < 0.02f * std::abs(near));
	CHECK(std::abs(panned.At(4, 4).x - far) < 0.02f * std::abs(far));
	for (const uint32_t line : {still.Height * 3 / 4, still.Height * 7 / 8, still.Height - 2}) {
		const float distance = 2.0f / ((float(line) + 0.5f) / float(still.Height) * 2.0f - 1.0f);
		const float expected = -0.25f / (2 * distance * aspect), found = panned.At(still.Width - 4, line).x;
		INFO("line " << line << ": " << found << " for " << expected);
		CHECK(std::abs(found - expected) < 0.03f * std::abs(expected));
	}

	// A cut leaves nothing to move from.
	stage.View.CameraFrame.Position.X += 40.0f;
	const HdrImage cut = stage.Capture("velocity-export");
	worst = 0.0f;
	for (const glm::vec4 &pixel : cut.Pixels)
		worst = std::max({worst, std::abs(pixel.x), std::abs(pixel.y)});
	CHECK(worst < 1e-4f);

	// With parallel rays a step moves everything by the same part of the picture, and
	// a change of projection is a cut.
	stage.View.CameraFrame.Position.X -= 40.25f;
	stage.View.Camera.OrthographicSize = 8.0f;
	stage.View.Camera.ObliqueDistance = 4.0f;
	for (const auto projection : {scene::CameraProjection::Orthographic, scene::CameraProjection::Oblique}) {
		INFO(scene::Describe(projection));
		stage.View.Camera.Projection = projection;
		const HdrImage switched = stage.Capture("velocity-export");
		worst = 0.0f;
		for (const glm::vec4 &pixel : switched.Pixels)
			worst = std::max({worst, std::abs(pixel.x), std::abs(pixel.y)});
		CHECK(worst < 1e-4f);
		// The panel stands at the distance nothing leans at.
		const auto panel = uint32_t((0.5f + (stage.Rows[1].Frame.Position.X) / (8 * aspect)) * still.Width);
		stage.Rows[1].Frame.Position.X += 0.5f;
		const HdrImage flat = stage.Capture("velocity-export");
		CHECK(std::abs(flat.At(panel, middle).x - wide) < 0.02f * wide);
		CHECK(std::abs(flat.At(4, 4).x) < 1e-4f);
		stage.View.CameraFrame.Position.X += 0.25f;
		const HdrImage level = stage.Capture("velocity-export");
		for (const auto &[x, y] : {std::pair(panel, middle), {4u, 4u}, {still.Width - 4, still.Height - 2}}) {
			INFO(x << ", " << y << ": " << level.At(x, y).x << " for " << near);
			CHECK(std::abs(level.At(x, y).x - near) < 0.02f * std::abs(near));
		}
		stage.Rows[1].Frame.Position.X -= 0.5f;
		stage.View.CameraFrame.Position.X -= 0.25f;
	}
}

TEST_CASE("a still scene drawn small settles on the large picture", "[render][gpu][upscale][.]") {
	Stage stage(WIDTH, HEIGHT);
	Dress(stage);
	stage.View.Camera.OrthographicSize = 9.0f;
	for (const bool parallel : {false, true}) {
		const std::string lens = parallel ? "-orthographic" : "";
		INFO("lens" << lens);
		stage.View.Camera.Projection =
			parallel ? scene::CameraProjection::Orthographic : scene::CameraProjection::Perspective;
		stage.View.Slot = parallel ? 1 : 0;
		const HdrImage truth = Truth(stage);
		// Native without any antialiasing, for scale.
		stage.Use(PlainFrame());
		const HdrImage plain = stage.Capture("image-export");
		const float native = DisplayError(plain, truth);
		plain.Save("upscale-still-native" + lens);
		truth.Save("upscale-still-truth" + lens);
		// No upscaler hands the picture on as it was drawn, whatever scale the node names.
		stage.Use(Frame("none", 0.5f));
		CHECK(DisplayError(stage.Capture("image-export"), plain) < 0.001f);
		std::array<float, 3> errors{};
		const std::array methods{"fsr1", "temporal", "fsr2"};
		for (size_t index = 0; index < methods.size(); ++index) {
			stage.Use(Frame(methods[index], 0.5f));
			stage.View.Slot = 10 + index + (parallel ? 20 : 0);
			stage.Draw();
			const float first = DisplayError(stage.Capture("image-export"), truth);
			for (int frame = 0; frame < 96; ++frame)
				stage.Draw();
			const HdrImage settled = stage.Capture("image-export");
			errors[index] = DisplayError(settled, truth);
			settled.Save(std::string("upscale-still-") + methods[index] + lens);
			// Still means still: the next frame may not shimmer.
			const float shimmer = DisplayError(stage.Capture("image-export"), settled);
			UNSCOPED_INFO(
				methods[index] << ": first " << first << ", settled " << errors[index] << ", shimmer "
							   << shimmer
			);
			CHECK(shimmer < 0.02f);
		}
		INFO("native " << native);
		CHECK(errors[1] < 0.5f * errors[0]);
		CHECK(errors[2] < 0.6f * errors[0]);
		CHECK(errors[1] < native);
	}
}

TEST_CASE("a picture built up past its view and fitted is nearer the truth", "[render][gpu][upscale][.]") {
	Stage stage(WIDTH, HEIGHT);
	Dress(stage);
	const HdrImage truth = Truth(stage);
	stage.View.Slot = 40;
	const auto settled = [&](uint32_t lines) {
		stage.View.UpscaledLines = lines;
		for (int frame = 0; frame < 96; ++frame)
			stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		// Whatever it is built up to, the view keeps its size.
		CHECK(image.Width == WIDTH);
		CHECK(image.Height == HEIGHT);
		return image;
	};
	// A half of twice the view is as many pixels as the view has.
	for (const auto &[method, scale] :
		 {std::pair("none", 1.0f), {"fsr1", 0.5f}, {"temporal", 0.5f}, {"fsr2", 0.5f}}) {
		stage.Use(Frame(method, scale));
		++stage.View.Slot;
		const float window = DisplayError(settled(0), truth);
		const HdrImage doubled = settled(HEIGHT * 2);
		const float larger = DisplayError(doubled, truth);
		const HdrImage halved = settled(HEIGHT / 2);
		const float smaller = DisplayError(halved, truth);
		// A rate at which nothing divides evenly.
		const float odd = DisplayError(settled(HEIGHT * 3 / 2 + 7), truth);
		doubled.Save(std::string("upscale-doubled-") + method);
		halved.Save(std::string("upscale-halved-") + method);
		std::printf(
			"%s built up to half %.4f, whole %.4f, one and a half %.4f, twice %.4f\n",
			method,
			smaller,
			window,
			odd,
			larger
		);
		CHECK(larger < window);
		CHECK(odd < 0.6f * smaller);
		CHECK(smaller > window);
		CHECK(smaller < 0.2f);
	}

	// Asked for with nothing else changed, the size still draws the scene again, and taking it
	// back gives the first picture.
	stage.Use(Frame("none", 1.0f));
	++stage.View.Slot;
	const HdrImage before = settled(0);
	stage.View.UpscaledLines = HEIGHT * 2;
	CHECK(stage.Draw(false).Ran(core::Name("upscale")));
	stage.Draw(false);
	CHECK_FALSE(stage.Draw(false).Ran(core::Name("upscale")));
	CHECK(DisplayError(settled(0), before) < 1e-4f);

	// A frame without the node has nothing to build up.
	stage.Use(PlainFrame());
	++stage.View.Slot;
	const HdrImage plain = settled(0);
	CHECK(DisplayError(settled(HEIGHT * 2), plain) < 1e-4f);
}

// The clock stands still here, so what FSR 2 eases by time stays as it began.
TEST_CASE("a view that began in the dark settles as it does in the light", "[render][gpu][upscale][.]") {
	const auto [method, limit] =
		GENERATE(table<const char *, float>({{"temporal", 0.004f}, {"fsr2", 0.015f}}));
	INFO(method);
	Stage stage(WIDTH, HEIGHT);
	Dress(stage);
	const auto lighting = stage.View.Lighting;
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.0f, 0.0f, 0.0f};
	stage.View.Lighting.Direct = {0.0f, 0.0f, 0.0f};
	stage.Use(Frame(method, 0.5f));
	for (int frame = 0; frame < 20; ++frame)
		stage.Draw();
	const HdrImage dark = stage.Capture("image-export");
	stage.View.Lighting = lighting;
	for (int frame = 0; frame < 120; ++frame)
		stage.Draw();
	const HdrImage after = stage.Capture("image-export");
	// The same view under another slot, which has no history.
	stage.View.Slot += 3;
	for (int frame = 0; frame < 120; ++frame)
		stage.Draw();
	const HdrImage fresh = stage.Capture("image-export");
	after.Save(std::string("upscale-from-dark-") + method);
	fresh.Save(std::string("upscale-from-light-") + method);
	REQUIRE(dark.At(WIDTH / 2, HEIGHT - 10).g < 0.05f * fresh.At(WIDTH / 2, HEIGHT - 10).g);
	size_t darker = 0;
	for (uint32_t y = 0; y < HEIGHT; ++y)
		for (uint32_t x = 0; x < WIDTH; ++x)
			darker += after.At(x, y).g < 0.7f * fresh.At(x, y).g;
	const float apart = DisplayError(after, fresh);
	std::printf("%s from the dark: %.4f apart, %zu pixels darker\n", method, apart, darker);
	CHECK(darker < 10);
	CHECK(apart < limit);
}

TEST_CASE("what a moving thing uncovers is not smeared", "[render][gpu][upscale][.]") {
	for (const char *method : {"temporal", "fsr2"}) {
		Stage stage(WIDTH, HEIGHT);
		Dress(stage);
		stage.Use(Frame(method, 0.6f));
		scene::DrawInstance &mover =
			stage.Add({-4, 0.5f, -4}, glm::quat(1, 0, 0, 0), {1.2f, 1.2f}, {1.0f, 1.0f, 0.1f});
		for (int frame = 0; frame < 40; ++frame)
			stage.Draw();
		constexpr float STEP = 0.12f;
		for (int frame = 0; frame < 30; ++frame) {
			mover.Frame.Position.X += STEP;
			stage.Draw();
		}
		mover.Frame.Position.X += STEP;
		const HdrImage image = stage.Capture("image-export");
		const HdrImage truth = Truth(stage);
		image.Save(std::string("upscale-moving-") + method);
		truth.Save(std::string("upscale-moving-truth-") + method);
		// The band it left in the last ten frames, against the rest of the image.
		const float aspect = float(WIDTH) / float(HEIGHT);
		const auto column = [&](float x) { return (0.5f + x / (4 * 2 * aspect)) * float(WIDTH); };
		const auto line = [&](float y) { return (0.5f - y / (4 * 2)) * float(HEIGHT); };
		const float left = column(mover.Frame.Position.X - 0.6f - 10 * STEP);
		const float right = column(mover.Frame.Position.X - 0.6f);
		const float trail = DisplayError(image, truth, [&](uint32_t x, uint32_t y) {
			return x > left && x + 2 < right && y > line(1.0f) && y < line(0.0f);
		});
		const float rest = DisplayError(image, truth, [&](uint32_t x, uint32_t) { return x + 4 < left; });
		INFO(method << ": trail " << trail << ", rest " << rest);
		CHECK(trail < 0.09f);
		CHECK(rest < 0.09f);
	}
}

TEST_CASE("a wire the camera passes leaves no trail behind it", "[render][gpu][upscale][.]") {
	constexpr int WIRES = 5;
	constexpr float STEP = 0.1f, DEEP = 3.0f, APART = 1.5f;
	for (const char *method : {"temporal", "fsr2"}) {
		Stage stage(WIDTH, HEIGHT);
		stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.6f, 0.6f, 0.6f};
		stage.Add({0, 0, -30}, glm::quat(1, 0, 0, 0), {90, 60}, {0.55f, 0.7f, 0.85f});
		for (int wire = 0; wire < WIRES; ++wire)
			stage.Add(
				{APART * float(wire - WIRES / 2), 0, -DEEP},
				glm::quat(1, 0, 0, 0),
				{0.08f, 9},
				{0.02f, 0.02f, 0.02f}
			);
		stage.Use(Frame(method, 0.5f));
		core::Vector3 &eye = stage.View.CameraFrame.Position;
		eye.X = -1.2f;
		for (int frame = 0; frame < 24; ++frame) {
			eye.X += STEP;
			stage.Draw();
		}
		eye.X += STEP;
		const HdrImage image = stage.Capture("image-export");
		const HdrImage truth = Truth(stage);
		image.Save(std::string("upscale-wires-") + method);
		truth.Save(std::string("upscale-wires-truth-") + method);
		// The columns each wire crossed in the last ten frames. It goes left as the
		// camera goes right.
		const float scale = 0.5f * float(HEIGHT) / DEEP;
		const auto trailed = [&](uint32_t x, uint32_t) {
			for (int wire = 0; wire < WIRES; ++wire) {
				const float at = float(WIDTH) * 0.5f + (APART * float(wire - WIRES / 2) - eye.X) * scale;
				if (float(x) > at + 4.0f && float(x) < at + 10.0f * STEP * scale) return true;
			}
			return false;
		};
		const float trail = DisplayError(image, truth, trailed);
		INFO(method << ": trail " << trail);
		CHECK(trail < 0.01f);
	}
}

TEST_CASE("plants the wind bends carry their motion and do not smear", "[render][gpu][upscale][.]") {
	Stage stage(WIDTH, HEIGHT);
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.5f, 0.5f, 0.5f};
	stage.View.Lighting.Direct = {1.0f, 1.0f, 0.9f};
	stage.View.Lighting.Direction = {0.4f, -0.8f, -0.45f};
	stage.Add({0, 0, -14}, glm::quat(1, 0, 0, 0), {60, 40}, {0.75f, 0.8f, 0.85f});
	stage.Add({0, -2, -6}, UPWARDS, {40, 16}, {0.35f, 0.3f, 0.22f});

	scene::RegisterSceneClasses();
	ecs::Store store("upscale-plants");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	// The trees bring their own sway in the mesh, the grass takes its species'.
	const auto species = [&](const char *name, FoliageShape shape, float lean, float shake, bool own) {
		const ecs::Entity made = store.CreateInstance(scene::FoliageSpeciesClass(), name);
		store.SetParent(made, field);
		auto &look = *store.GetMutable<scene::FoliageSpecies>(made);
		look.AlphaCutoff = 0.0f;
		look.WindStrength = lean;
		look.WindFlutter = shake;
		look.Meshes[0] = core::Name(std::string("upscale-plants.") + name);
		if (own)
			for (size_t vertex = 0; vertex < shape.Mesh.Vertices.size(); ++vertex) {
				const float up = shape.Mesh.Vertices[vertex].Position[1];
				std::array<float, 4> &tissue = shape.Mesh.Attributes[1][vertex];
				tissue = {lean * up * up * 0.1f, shake * up, up, tissue[3]};
			}
		else
			shape.Mesh.Attributes[1].clear();
		REQUIRE(stage.Fixture.Render.AddMesh(look.Meshes[0], shape.Mesh));
	};
	species("Tree", FoliageTreeShape(40), 0.5f, 0.03f, true);
	species("Grass", FoliageGrassShape(14), 0.35f, 0.03f, false);
	FoliageChance chance{3};
	const auto strew = [&](const char *name, int count, float low, float high, float size) {
		std::vector<scene::FoliageInstance> plants;
		for (int plant = 0; plant < count; ++plant) {
			core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
			frame.Position = {chance(-6.0f, 6.0f), -2.0f, chance(low, high)};
			plants.push_back(
				scene::MakeFoliageInstance(
					frame, size * chance(0.8f, 1.2f), {1, 1, 1}, 1.0f, chance(0.0f, 1.0f)
				)
			);
		}
		REQUIRE(scene::AddFoliage(store, field, core::Name(name), plants));
	};
	strew("Tree", 7, -10.0f, -7.0f, 0.8f);
	strew("Grass", 160, -9.0f, -3.0f, 1.2f);
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.Foliage = fields;
	// A storm, as this picture is a fifth as wide as a window and motion shrinks with it.
	stage.View.Wind = core::Vector3{27.0f, 0.0f, 6.0f};

	double seconds = 40.0;
	const auto draw = [&](int frames) {
		for (int frame = 0; frame < frames; ++frame) {
			stage.Fixture.Render.SetAnimationTime(seconds += 1.0 / 60.0);
			stage.Draw();
		}
	};
	for (const char *method : {"temporal", "fsr2"}) {
		stage.View.Slot += 1;
		stage.Use(Frame(method, 0.5f));
		draw(48);
		stage.Fixture.Render.SetAnimationTime(seconds += 1.0 / 60.0);
		const HdrImage image = stage.Capture("image-export");
		const HdrImage truth = Truth(stage);
		stage.Use(Frame(method, 0.5f));
		draw(24);
		stage.Fixture.Render.SetAnimationTime(seconds += 1.0 / 60.0);
		const HdrImage motion = stage.Capture("velocity-export");
		image.Save(std::string("upscale-plants-") + method);
		truth.Save(std::string("upscale-plants-truth-") + method);
		// The camera stands still, so all that moves is a plant.
		size_t moving = 0;
		float most = 0.0f;
		for (const glm::vec4 &pixel : motion.Pixels) {
			const float pixels = glm::length(glm::vec2(pixel) * glm::vec2(motion.Width, motion.Height));
			moving += pixels > 0.05f;
			most = std::max(most, pixels);
		}
		const float error = DisplayError(image, truth);
		INFO(
			method << ": error " << error << ", moving " << moving << " of " << motion.Pixels.size()
				   << ", most " << most
		);
		CHECK(moving > motion.Pixels.size() / 20);
		CHECK(most < 8.0f);
		// 0.049 and 0.052 when plants write no motion.
		CHECK(error < 0.046f);
	}
}

TEST_CASE("plants a walker pushes over carry their motion", "[render][gpu][upscale][.]") {
	Stage stage(WIDTH, HEIGHT);
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.5f, 0.5f, 0.5f};
	stage.View.Lighting.Direct = {1.0f, 1.0f, 0.9f};
	stage.View.Lighting.Direction = {0.4f, -0.8f, -0.45f};
	stage.Add({0, 0, -14}, glm::quat(1, 0, 0, 0), {60, 40}, {0.75f, 0.8f, 0.85f});
	stage.Add({0, -2, -6}, UPWARDS, {40, 16}, {0.35f, 0.3f, 0.22f});

	scene::RegisterSceneClasses();
	ecs::Store store("upscale-trodden");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity grass = store.CreateInstance(scene::FoliageSpeciesClass(), "Grass");
	store.SetParent(grass, field);
	auto &look = *store.GetMutable<scene::FoliageSpecies>(grass);
	look.AlphaCutoff = look.WindStrength = look.WindFlutter = 0.0f;
	look.BendStrength = 1.0f;
	look.Meshes[0] = core::Name("upscale-trodden.Reed");
	// A row of broad reeds, banded so that no two parts of one look alike.
	FoliageShape reed;
	constexpr int BANDS = 8;
	constexpr float WIDE = 0.12f, TALL = 0.2f;
	FoliageChance chance{3};
	for (int band = 0; band < BANDS; ++band) {
		const float low = float(band) * TALL, high = low + TALL;
		reed.Quad(
			{core::Vector3{-WIDE, low, 0}, {WIDE, low, 0}, {WIDE, high, 0}, {-WIDE, high, 0}},
			{chance(0.05f, 1.0f), chance(0.05f, 1.0f), chance(0.05f, 1.0f)},
			true
		);
	}
	REQUIRE(stage.Fixture.Render.AddMesh(look.Meshes[0], reed.Finish().Mesh));
	std::vector<scene::FoliageInstance> plants;
	for (int plant = 0; plant < 22; ++plant)
		plants.push_back(
			scene::MakeFoliageInstance(core::CFrame({-6.3f + 0.6f * float(plant), -2.0f, -5.0f}), 1.0f)
		);
	REQUIRE(scene::AddFoliage(store, field, core::Name("Grass"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.Foliage = fields;
	stage.View.Wind = core::Vector3{};

	double seconds = 40.0;
	std::vector<FoliageBender> walker{{ecs::Entity{77}, {-1.0f, -2.0f, -5.0f}, 1.7f}};
	stage.View.FoliageBenders = walker;
	const auto step = [&](float along) {
		stage.Fixture.Render.SetAnimationTime(seconds += 1.0 / 60.0);
		walker[0].Feet.X += along;
	};
	stage.Use(Frame("temporal", 1.0f));
	for (int frame = 0; frame < 60; ++frame) {
		step(0.02f);
		stage.Draw();
	}
	const HdrImage before = Truth(stage);
	stage.Use(Frame("temporal", 1.0f));
	stage.Draw();
	step(0.3f);
	const HdrImage motion = stage.Capture("velocity-export");
	const HdrImage after = Truth(stage);
	before.Save("upscale-trodden-before");
	after.Save("upscale-trodden-after");
	REQUIRE(motion.Width == after.Width);
	REQUIRE(motion.Height == after.Height);

	// Neither the camera nor the wind moves, so what does is near the feet, and it
	// is found again in the last frame where its motion says it was.
	const glm::vec2 size(motion.Width, motion.Height);
	size_t moving = 0, elsewhere = 0;
	float most = 0.0f, followed = 0.0f, stayed = 0.0f;
	for (uint32_t y = 0; y < motion.Height; ++y)
		for (uint32_t x = 0; x < motion.Width; ++x) {
			const glm::vec2 went = glm::vec2(motion.At(x, y)) * size;
			const float pixels = glm::length(went);
			most = std::max(most, pixels);
			elsewhere += pixels > 0.05f && (x < motion.Width / 5 || x > motion.Width * 4 / 5);
			if (pixels < 1.5f) continue;
			const glm::vec2 from = glm::clamp(glm::round(glm::vec2(x, y) - went), glm::vec2(0), size - 1.0f);
			const glm::vec3 now(after.At(x, y));
			++moving;
			followed += glm::distance(now, glm::vec3(before.At(uint32_t(from.x), uint32_t(from.y))));
			stayed += glm::distance(now, glm::vec3(before.At(x, y)));
		}
	INFO(
		"followed " << followed << ", stayed " << stayed << ", moving " << moving << ", most " << most
					<< ", elsewhere " << elsewhere
	);
	CHECK(moving > 100);
	CHECK(elsewhere == 0);
	CHECK(followed < 0.5f * stayed);
}

// A picture that slides over a still wall has no motion vectors, as a wave has none.
// The mark image is how a pass that draws such a thing says so.
TEST_CASE("what is marked follows its picture and nothing else changes", "[render][gpu][upscale][.]") {
	constexpr uint32_t SIDE = 128;
	const auto slide = [](Stage &stage, uint32_t frame) {
		assets::TextureData picture;
		picture.Width = picture.Height = SIDE;
		picture.Format = assets::TextureFormat::RGBA8;
		picture.Pixels.resize(size_t(SIDE) * SIDE * 4);
		for (uint32_t y = 0; y < SIDE; ++y)
			for (uint32_t x = 0; x < SIDE; ++x) {
				// Blocks of four, in no order a history could guess.
				const uint32_t block = ((x + 2 * frame) / 4 % 32) * 2654435761u ^ (y / 4) * 40503u * 65537u;
				const auto level = std::byte((block * 2654435761u >> 31) != 0 ? 230 : 40);
				std::byte *const texel = &picture.Pixels[(size_t(y) * SIDE + x) * 4];
				texel[0] = texel[1] = texel[2] = level;
				texel[3] = std::byte{255};
			}
		REQUIRE(stage.Fixture.Render.AddTexture(core::Name("stage.sliding"), picture));
	};
	// Every lit pixel marked, or none, by how far the scene is lifted.
	const auto marking = [](std::string text, const char *exposure) {
		const size_t node = text.find("node \"temporal\"");
		REQUIRE(node != std::string::npos);
		text.insert(
			node,
			"resource \"marked\" colour R8\nnode \"marks\" \"exposure-grade\" view\nset \"exposure\" \"" +
				std::string(exposure) + "\"\nreads \"volume-lit\" \"source\"\nwrites \"marked\" \"colour\"\n"
		);
		const size_t reads = text.find("reads \"depth\"\n", text.find("node \"temporal\""));
		return text.insert(reads, "reads \"marked\" \"mark\"\n");
	};
	for (const char *method : {"temporal", "fsr2"}) {
		INFO(method);
		const auto draw = [&](const std::string &document, HdrImage &truth) {
			Stage stage(WIDTH, HEIGHT);
			stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {1, 1, 1};
			slide(stage, 0);
			stage.Add({0, 0, -8}, glm::quat(1, 0, 0, 0), {16, 16}, {1, 1, 1}).Texture =
				core::Name("stage.sliding");
			stage.Use(document);
			for (uint32_t frame = 1; frame < 48; ++frame) {
				slide(stage, frame);
				stage.Draw();
			}
			const HdrImage image = stage.Capture("image-export");
			truth = Truth(stage);
			return image;
		};
		HdrImage truth;
		const std::string plain = Frame(method, 0.5f);
		const HdrImage none = draw(plain, truth), zero = draw(marking(plain, "-16"), truth),
					   full = draw(marking(plain, "16"), truth);
		none.Save(std::string("upscale-marked-none-") + method);
		full.Save(std::string("upscale-marked-full-") + method);
		truth.Save(std::string("upscale-marked-truth-") + method);
		const float before = DisplayError(none, truth), after = DisplayError(full, truth);
		INFO("error " << before << ", marked " << after << ", zero " << DisplayError(zero, none));
		CHECK(DisplayError(zero, none) < 1e-3f);
		CHECK(after < 0.9f * before);
	}
}

TEST_CASE("each view keeps its own history and a cut starts it over", "[render][gpu][upscale][.]") {
	Stage stage(WIDTH, HEIGHT);
	Dress(stage);
	stage.Use(Frame("temporal", 0.5f));
	const auto settle = [&](size_t slot, float x) {
		stage.View.Slot = slot;
		stage.View.CameraFrame.Position.X = x;
		return stage.Draw();
	};
	// Two cameras in turn. If they shared a history each would see a cut.
	for (int frame = 0; frame < 64; ++frame) {
		settle(3, 0.0f);
		settle(4, 2.0f);
	}
	settle(3, 0.0f);
	const HdrImage together = stage.Capture("image-export");
	for (int frame = 0; frame < 64; ++frame)
		settle(5, 0.0f);
	const HdrImage alone = stage.Capture("image-export");
	CHECK(DisplayError(together, alone) < 0.01f);

	// The first frame after a cut is the first frame of a new view.
	settle(3, 60.0f);
	settle(3, 0.0f);
	stage.View.Slot = 6;
	const HdrImage fresh = stage.Capture("image-export");
	settle(3, 60.0f);
	stage.View.CameraFrame.Position.X = 0.0f;
	const HdrImage cut = stage.Capture("image-export");
	CHECK(DisplayError(cut, fresh) < 1e-3f);

	// And so does a new size.
	stage.Target.Width = WIDTH / 2;
	const HdrImage resized = stage.Capture("image-export");
	CHECK(resized.Width == WIDTH / 2);
	stage.View.Slot = 7;
	CHECK(DisplayError(resized, stage.Capture("image-export")) < 1e-3f);
}

// A lens that creeps, against the same lens held where it ends. The posts of the fence are
// thinner than a drawn pixel, so a frame without a past shows them broken.
TEST_CASE("a creeping lens keeps the detail and a scope starts over", "[render][gpu][upscale][.]") {
	constexpr int CREEP = 20;
	Stage stage(WIDTH, HEIGHT);
	Dress(stage);
	// One thin post close by, whose trail would show on the wall behind it.
	stage.Add({0.9f, 0.6f, -2.5f}, glm::quat(1, 0, 0, 0), {0.04f, 6}, {0.02f, 0.02f, 0.02f});
	const float widest = std::numbers::pi_v<float> / 2;
	size_t slot = 20;
	for (const bool parallel : {false, true}) {
		scene::Camera &lens = stage.View.Camera;
		lens.Projection =
			parallel ? scene::CameraProjection::Orthographic : scene::CameraProjection::Perspective;
		// How many times larger than at the end the picture's half height is.
		const auto open = [&](float wider) {
			lens.FieldOfViewRadians = 2.0f * std::atan(std::tan(widest * 0.5f) * wider);
			lens.OrthographicSize = 8.0f * wider;
		};
		open(1.0f);
		const HdrImage truth = Truth(stage);
		for (const char *method : {"temporal", "fsr2"}) {
			INFO(method << (parallel ? " with parallel rays" : ""));
			const std::string name = std::string(method) + (parallel ? "-parallel" : "");
			stage.Use(Frame(method, 0.5f));
			const auto fresh = [&] { stage.View.Slot = ++slot; };

			fresh();
			const HdrImage first = stage.Capture("image-export");
			for (int frame = 0; frame < CREEP + 20; ++frame)
				stage.Draw();
			const HdrImage held = stage.Capture("image-export");

			// In, out, and by 0.002 degrees a frame, which nobody sees as a zoom. How much of what a
			// held lens gains over a first frame may be missing while the lens moves: all of it
			// where every frame is a cut. FSR 2 loses posts thinner than a pixel while they move,
			// most of all with parallel rays.
			const float zooming = parallel && method == std::string_view("fsr2") ? 0.9f : 0.7f;
			for (const auto &[from, missing, way] :
				 {std::tuple(1.35f, zooming, "-in"), {0.75f, zooming, "-out"}, {1.0007f, 0.1f, "-hair"}}) {
				INFO("from " << from << " times as wide");
				fresh();
				open(from);
				for (int frame = 0; frame < 20; ++frame)
					stage.Draw();
				for (int frame = 1; frame < CREEP; ++frame) {
					open(from + (1.0f - from) * float(frame) / CREEP);
					stage.Draw();
				}
				open(1.0f);
				const HdrImage crept = stage.Capture("image-export");
				crept.Save("upscale-lens-" + name + way);

				const float raw = DisplayError(first, truth), still = DisplayError(held, truth);
				const float moving = DisplayError(crept, truth);
				// The columns the near post crossed on its way, on the wall between the fence's
				// posts, where nothing but a trail is dark.
				const float half = parallel ? 4.0f : 2.5f;
				const float metre = float(HEIGHT) * 0.5f / half;
				const float at = float(WIDTH) * 0.5f + 0.9f * metre;
				const float was = float(WIDTH) * 0.5f + 0.9f * metre / from;
				size_t ghosts = 0;
				for (uint32_t y = 4; y < HEIGHT / 3; ++y)
					for (uint32_t x = uint32_t(std::min(at, was)); float(x) < std::max(at, was); ++x)
						ghosts += std::abs(float(x) + 0.5f - at) > 4.0f &&
								  crept.At(x, y).g < 0.7f * std::min(truth.At(x, y).g, held.At(x, y).g);
				std::printf(
					"%s from %.4f: first %.4f, held %.4f, crept %.4f, %zu ghosts\n",
					name.c_str(),
					double(from),
					double(raw),
					double(still),
					double(moving),
					ghosts
				);
				CHECK(moving < still + missing * (raw - still));
				CHECK(ghosts == 0);
			}

			// A scope in one frame is the first frame of a new view.
			open(4.0f);
			stage.Draw();
			open(1.0f);
			const HdrImage scoped = stage.Capture("image-export");
			CHECK(DisplayError(scoped, first) < 1e-3f);
		}
	}
}

// Where the near and far planes lie is nothing one can see, so a walk past the fence looks
// the same while they move.
TEST_CASE("planes of the camera that move change nothing in the picture", "[render][gpu][upscale][.]") {
	constexpr int FRAMES = 24, MOVING = 8;
	Stage stage(WIDTH, HEIGHT);
	Dress(stage);
	stage.Use(Frame("temporal", 0.5f));
	// Fast enough that a depth read a quarter too near passes for a thing left behind.
	constexpr float STEP = 0.25f;
	size_t slot = 40;
	// @param grows How many times farther both planes lie from one frame to the next, in the
	// last frames. All walks end between the same planes.
	const auto walk = [&](float grows) {
		stage.View.Slot = ++slot;
		for (int left = FRAMES; left >= 0; --left) {
			const float along = std::pow(grows, -float(std::min(left, MOVING)));
			stage.View.Camera.NearPlane = 0.25f * along;
			stage.View.Camera.FarPlane = 400.0f * along;
			stage.View.CameraFrame.Position.X = -STEP * float(left);
			if (left > 0) stage.Draw();
		}
		return stage.Capture("image-export");
	};
	const HdrImage held = walk(1.0f);
	for (const float grows : {1.33f, 0.75f}) {
		const float apart = DisplayError(walk(grows), held);
		std::printf("planes times %.2f a frame: %.5f apart\n", double(grows), double(apart));
		CHECK(apart < 2e-3f);
	}
}

TEST_CASE("a still scene keeps drawing until it settles and then stops", "[render][gpu][upscale][.]") {
	Stage stage(WIDTH, HEIGHT);
	Dress(stage);
	stage.Use(Frame("temporal", 0.5f));
	stage.Draw();
	int drawn = 0;
	for (int frame = 0; frame < 200; ++frame)
		drawn += stage.Draw(false).Ran(core::Name("upscale")) ? 1 : 0;
	INFO(drawn << " frames");
	CHECK(drawn >= 32);
	CHECK(drawn < 100);
}
