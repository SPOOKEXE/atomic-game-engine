// Which things a lamp's shadow map draws: all that can darken what the lamp lights, and
// nothing beyond its reach or outside the face drawn.

#include "StageFixture.hpp"
#include "capture/LocalShadowFaces.hpp"

#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <numbers>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.lampcasters")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr float AWAY = 8.0f, BACK = 1.5f;
	const glm::vec3 LAMP{0, 0, -AWAY + BACK};

	// One mesh a thing, so that every thing is a draw of its own.
	void AddOwnMesh(Stage &stage, size_t row) {
		assets::MeshData panel;
		panel.Vertices = {
			{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
			{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
			{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
			{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}}
		};
		panel.Indices = {0, 1, 2, 0, 2, 3};
		panel.ComputeBounds();
		const core::Name name("lamp.panel" + std::to_string(row));
		REQUIRE(stage.Fixture.Render.AddMesh(name, panel));
		stage.Rows[row].Mesh = name;
	}
}

TEST_CASE("the box of a lamp's face holds all the face can light", "[render][lamp]") {
	std::mt19937 random(7);
	std::uniform_real_distribution<float> share(-1.0f, 1.0f);
	const glm::mat4 view = glm::perspectiveRH_ZO(1.0f, 1.5f, 0.1f, 500.0f);
	size_t boxed = 0, left = 0, held = 0;
	for (int turn = 0; turn < 400; ++turn) {
		LightUniforms lights;
		lights.Position[0] = {share(random) * 40, share(random) * 40, share(random) * 40 - 20, 10.0f};
		// Some are spots.
		lights.Direction[0] = {0, -1, 0, turn % 4 == 0 ? 0.8f : -1.0f};
		for (uint32_t face = 0; face < LocalShadowFaceCount(lights, 0); ++face) {
			const PictureBox box = LocalShadowFaceBox(lights, 0, face, view);
			left += !box.Any;
			boxed += box.Any && (box.High.x - box.Low.x) * (box.High.y - box.Low.y) < 0.5f;
			for (int point = 0; point < 40; ++point) {
				glm::vec3 way(share(random), share(random), share(random));
				if (glm::length(way) > 1.0f) continue;
				const glm::vec3 size = glm::abs(way);
				const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
				const bool point360 = lights.Direction[0].w <= -1.0f;
				if (point360 && face != uint32_t(axis) * 2 + (way[axis] < 0.0f ? 1 : 0)) continue;
				const glm::vec4 seen =
					view * glm::vec4(glm::vec3(lights.Position[0]) + way * lights.Position[0].w, 1.0f);
				if (seen.w < 0.1f || std::abs(seen.x) > seen.w || std::abs(seen.y) > seen.w) continue;
				const glm::vec2 at{0.5f + 0.5f * seen.x / seen.w, 0.5f - 0.5f * seen.y / seen.w};
				++held;
				if (!box.Any || at.x < box.Low.x - 1e-4f || at.y < box.Low.y - 1e-4f ||
					at.x > box.High.x + 1e-4f || at.y > box.High.y + 1e-4f)
					FAIL("face " << face << " of lamp " << turn << " lights " << at.x << ", " << at.y);
			}
		}
	}
	INFO(held << " points held, " << boxed << " small boxes, " << left << " faces left out");
	CHECK(held > 1000);
	CHECK(boxed > 100);
	CHECK(left > 100);
}

TEST_CASE("a lamp's shadow map draws what can darken its light and no more", "[render][gpu][lamp][.]") {
	Stage stage(128, 128);
	// A wall, and a lamp between it and the eye.
	stage.Add({0, 0, -AWAY}, glm::quat(1, 0, 0, 0), {40, 40}, {1, 1, 1}).CastShadow = false;
	SceneLight &lamp = stage.Lights.emplace_back();
	lamp.Position = {LAMP.x, LAMP.y, LAMP.z};
	lamp.Range = 12.0f;
	lamp.Colour = {6.0f, 6.0f, 6.0f};
	stage.Use(Raster());

	// The draws the shadows of the scene as it stands take.
	const auto shadowDraws = [&] {
		lamp.Shadows = false;
		stage.Draw();
		const uint32_t without = stage.Draw().DrawCalls;
		lamp.Shadows = true;
		stage.Draw();
		return int(stage.Draw().DrawCalls) - int(without);
	};
	// A panel between the lamp and the wall that throws its shadow on the wall at `at`.
	const auto shade = [&](glm::vec2 at, float size) -> scene::DrawInstance & {
		const glm::vec3 middle = glm::mix(LAMP, glm::vec3(at, -AWAY), 0.5f);
		return stage.Add(
			middle, glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0)), {size, size}, {0, 0, 0}
		);
	};
	const auto wallAt = [&](const HdrImage &image, glm::vec2 at) {
		const auto x = uint32_t((0.5f + at.x / (2 * AWAY)) * float(image.Width));
		const auto y = uint32_t((0.5f - at.y / (2 * AWAY)) * float(image.Height));
		return image.At(x, y).r;
	};

	const int nothing = shadowDraws();
	const HdrImage open = stage.Capture("image-export");

	// Every way round the lamp, over the middles, the edges and the corners of its faces, a
	// thing darkens the wall behind it. What it hides of the wall itself lies nearer the middle.
	for (const float reach : {1.0f, 1.5f, 3.0f})
		for (int turn = 0; turn < 8; ++turn) {
			const float angle = float(turn) * std::numbers::pi_v<float> / 4;
			const glm::vec2 way(std::cos(angle), std::sin(angle));
			const glm::vec2 at = way * reach * (turn % 2 == 0 ? 1.0f : std::numbers::sqrt2_v<float>);
			shade(at, 0.3f);
			const HdrImage shaded = stage.Capture("image-export");
			INFO(
				"on the wall at " << at.x << ", " << at.y << ": " << wallAt(shaded, at) << " of "
								  << wallAt(open, at)
			);
			CHECK(wallAt(open, at) > 0.05f);
			CHECK(wallAt(shaded, at) < 0.02f * wallAt(open, at));
			stage.Rows.pop_back();
		}

	// One in the middle of a face is drawn into that face, and costs one draw.
	shade({0, 0}, 0.3f);
	AddOwnMesh(stage, stage.Rows.size() - 1);
	CHECK(shadowDraws() == nothing + 1);
	// What is smaller than a texel there is not.
	stage.Rows.back().HalfExtent = stage.Rows.back().HalfExtent * 0.0005f;
	CHECK(shadowDraws() == nothing);
	stage.Rows.back().HalfExtent = stage.Rows.back().HalfExtent * 2000.0f;
	// On the edge of two it is drawn into both.
	stage.Rows.back().Frame.Position.X = -BACK / 2;
	CHECK(shadowDraws() == nothing + 2);

	// A town out of the lamp's reach costs its shadow nothing and changes no pixel.
	const HdrImage alone = stage.Capture("image-export");
	const size_t near = stage.Rows.size();
	for (int house = 0; house < 40; ++house) {
		const float angle = float(house) * 0.7f;
		stage.Add(
			{30.0f * std::cos(angle), 30.0f * std::sin(angle), float(house % 5) * 8.0f - 20.0f},
			glm::angleAxis(angle, glm::vec3(0, 0, 1)),
			{6, 6},
			{1, 1, 1}
		);
		AddOwnMesh(stage, stage.Rows.size() - 1);
	}
	CHECK(shadowDraws() == nothing + 2);
	const HdrImage town = stage.Capture("image-export");
	size_t changed = 0;
	for (size_t pixel = 0; pixel < town.Pixels.size(); ++pixel)
		changed += town.Pixels[pixel] != alone.Pixels[pixel];
	CHECK(changed == 0);

	// A spot lamp has one face, its cone.
	stage.Rows.resize(near);
	lamp.Direction = {0, 0, -1};
	lamp.ConeCosine = std::cos(0.5f);
	stage.Rows.back().Frame.Position.X = 0.0f;
	const int seen = shadowDraws();
	stage.Rows.back().Frame.Position.X = 3.0f;
	CHECK(shadowDraws() == seen - 1);
	lamp.ConeCosine = -1.0f;

	// A surface's own shader can bring a thing into reach that stands far off.
	const ShaderAssembly assembled = AssembleShader(
		"lamp.brought",
		"void Vertex(inout VertexInput v) { v.Position.x -= 60.0; }\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {}\n",
		{}
	);
	REQUIRE(assembled.Error.empty());
	ShaderCompiler compiler;
	const auto words = [&](const std::string &text, ShaderStage stageOf) {
		ShaderCompilation compiled = compiler.Compile(text, stageOf, "lamp.brought");
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		return std::move(compiled.SpirV);
	};
	std::vector<std::vector<uint32_t>> stages;
	for (const std::string &text : assembled.Vertex)
		stages.push_back(text.empty() ? std::vector<uint32_t>{} : words(text, ShaderStage::Vertex));
	REQUIRE(stage.Fixture.Render.AddMaterialShader(
		core::Name("lamp.brought"),
		words(assembled.Forward, ShaderStage::Fragment),
		{},
		words(assembled.GBuffer, ShaderStage::Fragment),
		stages
	));
	stage.Rows.resize(1);
	scene::DrawInstance &brought = shade({2, 0}, 0.3f);
	brought.Frame.Position.X += 60.0f;
	brought.Shader = core::Name("lamp.brought");
	CHECK(wallAt(stage.Capture("image-export"), {2, 0}) < 0.02f * wallAt(open, {2, 0}));
}

TEST_CASE("the map of what the rain reaches draws what stands in it alone", "[render][gpu][rain][.]") {
	Stage stage(128, 128);
	stage.Add({0, 0, -AWAY}, glm::quat(1, 0, 0, 0), {40, 40}, {1, 1, 1}).CastShadow = false;
	stage.View.RainMillimetresPerHour = 20.0f;
	stage.View.RainDirection = {0.0f, -1.0f, 0.0f};
	stage.View.RainExposureExtentMetres = 16.0f;
	stage.Use(Raster());
	// A frame that draws the map against one that keeps it.
	const auto mapDraws = [&] {
		uint32_t least = UINT32_MAX, most = 0;
		for (int frame = 0; frame < 12; ++frame) {
			const uint32_t draws = stage.Draw().DrawCalls;
			if (frame < 4) continue;
			least = std::min(least, draws);
			most = std::max(most, draws);
		}
		return int(most - least);
	};
	const auto post = [&](glm::vec3 at) {
		stage.Add(at, glm::quat(1, 0, 0, 0), {1, 1}, {1, 1, 1}).HalfExtent = {1, 1, 1};
		AddOwnMesh(stage, stage.Rows.size() - 1);
	};
	const int nothing = mapDraws();
	post({3, 0, 3});
	CHECK(mapDraws() == nothing + 1);
	// A roof far over the map still keeps the rain off.
	post({-3, 900, 3});
	CHECK(mapDraws() == nothing + 2);
	for (int house = 0; house < 20; ++house)
		post({60.0f + float(house) * 5.0f, 0, 60});
	CHECK(mapDraws() == nothing + 2);
}
