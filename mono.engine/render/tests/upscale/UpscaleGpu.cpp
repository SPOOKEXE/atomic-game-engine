// The `velocity` and `upscale` nodes inside a whole frame on a real device,
// measured against the same scene drawn four times as large and averaged down.

#include "../StageFixture.hpp"
#include "UpscaleFrame.hpp"

#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>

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
}

TEST_CASE("a still scene drawn small settles on the large picture", "[render][gpu][upscale][.]") {
	Stage stage(WIDTH, HEIGHT);
	Dress(stage);
	const HdrImage truth = Truth(stage);
	// Native without any antialiasing, for scale.
	stage.Use(PlainFrame());
	const HdrImage plain = stage.Capture("image-export");
	const float native = DisplayError(plain, truth);
	plain.Save("upscale-still-native");
	truth.Save("upscale-still-truth");
	std::array<float, 3> errors{};
	const std::array methods{"fsr1", "temporal", "fsr2"};
	for (size_t index = 0; index < methods.size(); ++index) {
		stage.Use(Frame(methods[index], 0.5f));
		stage.View.Slot = 10 + index;
		stage.Draw();
		const float first = DisplayError(stage.Capture("image-export"), truth);
		for (int frame = 0; frame < 96; ++frame)
			stage.Draw();
		const HdrImage settled = stage.Capture("image-export");
		errors[index] = DisplayError(settled, truth);
		settled.Save(std::string("upscale-still-") + methods[index]);
		// Still means still: the next frame may not shimmer.
		const float shimmer = DisplayError(stage.Capture("image-export"), settled);
		UNSCOPED_INFO(
			methods[index] << ": first " << first << ", settled " << errors[index] << ", shimmer " << shimmer
		);
		CHECK(shimmer < 0.02f);
	}
	INFO("native " << native);
	CHECK(errors[1] < 0.5f * errors[0]);
	CHECK(errors[2] < 0.6f * errors[0]);
	CHECK(errors[1] < native);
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
