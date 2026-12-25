// What an authored pass draws at fixed places on the screen, over a scene drawn
// small and built back up while the camera turns: drops on a windscreen, frost, a
// scope's marks. The world behind has a motion the drawn thing does not share.

#include "../StageFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "UpscaleFrame.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.screenpasses")
TEST_DEPENDS("engine.render.upscale")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 256, HEIGHT = 160;
	// White squares of `DOT` pixels, one in the middle of each `CELL`.
	constexpr uint32_t DOT = 3, CELL = 16, FIRST = 7;
	// The dashboard, which goes with the camera: how far off, and its top in pixels.
	constexpr float DASHBOARD = 2.0f;
	constexpr uint32_t DASHBOARD_TOP = 120;

	void AddPass(Stage &stage, const char *name, const std::string &source) {
		ShaderCompiler compiler;
		compiler.SetOptimise(true);
		const auto assembled = AssembleShader(name, source.c_str(), {});
		INFO(assembled.Error);
		REQUIRE(assembled.Error.empty());
		const auto compiled = compiler.Compile(assembled.Forward, ShaderStage::Fragment, name);
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		std::vector<core::Name> images;
		for (const auto &image : assembled.Images)
			images.emplace_back(image);
		REQUIRE(stage.Fixture.Render.AddPassShader(core::Name(name), compiled.SpirV, {}, images));
	}

	bool InDot(uint32_t x, uint32_t y) {
		return x % CELL - FIRST < DOT && y % CELL - FIRST < DOT;
	}
}

TEST_CASE("what a pass draws on the screen stays whole while the camera turns", "[render][upscale][gpu]") {
	Stage stage(WIDTH, HEIGHT);
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {1, 1, 1};
	// Dark and light posts all the way round the eye.
	constexpr int POSTS = 90;
	for (int post = 0; post < POSTS; ++post) {
		const float turn = 2.0f * std::numbers::pi_v<float> * float(post) / float(POSTS);
		const float light = post % 2 == 0 ? 0.02f : 0.5f;
		stage.Add(
			{-8.0f * std::sin(turn), 0.0f, -8.0f * std::cos(turn)},
			glm::angleAxis(turn, glm::vec3(0, 1, 0)),
			{0.57f, 40.0f},
			{light, light * 0.9f, light * 0.6f}
		);
	}
	const size_t dashboard = stage.Rows.size();
	stage.Add({0, 0, 0}, glm::quat(1, 0, 0, 0), {8.0f, 4.0f}, {0.1f, 0.3f, 0.1f});

	// Covers the whole screen, as a film of water does, and changes only the dots. Those
	// lie behind the dashboard. The pass before it and the image it names say how bright
	// they are.
	AddPass(stage, "screen.side", "vec4 Pass(PassInput i) { return vec4(0.5); }");
	AddPass(stage, "screen.before", "vec4 Pass(PassInput i) { return vec4(2.0); }");
	AddPass(
		stage,
		"screen.dots",
		"#pragma image side\n"
		"vec4 Pass(PassInput i) {\n"
		"	vec2 off = abs(mod(i.UV * vec2(256.0, 160.0), 16.0) - 8.5);\n"
		"	bool dot = max(off.x, off.y) < 1.5 && Depth(i.UV) > 3.0;\n"
		"	return vec4(dot ? vec3(side(i.UV).r * Previous(i.UV).r) : Colour(i.UV).rgb, 1.0);\n}\n"
	);
	const auto pass = [&](size_t index, const char *shader, bool fixed) -> scene::ResolvedPass & {
		scene::ResolvedPass &row = stage.View.Lighting.Passes[index];
		row = {.Shader = core::Name(shader), .Stage = scene::PassStage::Transparent, .ScreenFixed = fixed};
		return row;
	};
	pass(0, "screen.side", false).Composite = false;
	stage.View.Lighting.Passes[0].Output = core::Name("side");
	pass(1, "screen.before", true).Composite = false;
	pass(2, "screen.dots", true);

	const auto kept = [&] {
		const auto &temporal = RendererAccess::State(stage.Fixture.Render)->Temporal;
		return temporal != nullptr && temporal->Holds(stage.View.Slot) &&
			   temporal->At(stage.View.Slot).Late.Colour.Texture != nullptr;
	};
	constexpr int TURNS = 14, LOOKED_AT = 6;
	// The camera turns five pixels a frame. Its last pictures, with the passes and without.
	const auto turned = [&](size_t passes, const std::string &frame) {
		stage.View.Lighting.PassCount = passes;
		stage.Use(frame);
		std::vector<HdrImage> images;
		int asked = 0;
		for (int step = 0; step < TURNS; ++step) {
			const glm::quat turn = glm::angleAxis(0.06f * float(step), glm::vec3(0, 1, 0));
			stage.View.CameraFrame = core::CFrame({0, 0, 0}, turn);
			// Its top is `DASHBOARD_TOP` pixels down. The view is 90 degrees high.
			const float top = -DASHBOARD * (2.0f * float(DASHBOARD_TOP) / float(HEIGHT) - 1.0f);
			const glm::vec3 at = turn * glm::vec3(0, top - 2.0f, -DASHBOARD);
			stage.Rows[dashboard].Frame = core::CFrame({at.x, at.y, at.z}, turn);
			if (step < TURNS - LOOKED_AT)
				stage.Draw();
			else
				images.push_back(stage.Capture("image-export"));
			asked += kept();
		}
		// Nothing is made for a view without such a pass or without an upscaler.
		CHECK(asked == (passes > 0 && frame.find("\"upscaled\"") != std::string::npos ? TURNS : 0));
		return images;
	};

	for (const char *const method : {"temporal", "fsr2", "none"}) {
		INFO(method);
		const bool small = std::string_view(method) != "none";
		const std::string frame =
			small ? UpscaledFrame(method, 0.5f) + ExportNode("image-export", "upscaled") : Raster();
		const std::vector<HdrImage> plain = turned(0, frame), dotted = turned(3, frame);
		dotted.back().Save(std::string("dots-") + method);
		float off = 0.0f, beside = 0.0f, over = 0.0f;
		for (size_t index = 0; index < dotted.size(); ++index)
			for (uint32_t y = 0; y < HEIGHT; ++y)
				for (uint32_t x = 0; x < WIDTH; ++x) {
					const glm::vec3 light = dotted[index].At(x, y);
					const float apart = glm::length(light - plain[index].At(x, y));
					// A drawn pixel or two at the dashboard's edge may be of either side.
					if (InDot(x, y) && y + 4 < DASHBOARD_TOP)
						off = std::max(off, glm::length(light - glm::vec3(1.0f)));
					else if (y > DASHBOARD_TOP + 4)
						over = std::max(over, apart);
					else if (!InDot(x, y))
						beside = std::max(beside, apart);
				}
		INFO(
			"a dot's light off by " << off << ", change beside them " << beside << ", on the dashboard "
									<< over
		);
		// As bright through an upscaler as without one.
		CHECK(off < 0.002f);
		CHECK(beside < 0.002f);
		CHECK(over < 0.002f);
	}
	// What the passes needed goes with them.
	stage.Use(UpscaledFrame("temporal", 0.5f));
	stage.Draw();
	CHECK(kept());
	stage.View.Lighting.PassCount = 0;
	stage.Draw();
	CHECK_FALSE(kept());
}
