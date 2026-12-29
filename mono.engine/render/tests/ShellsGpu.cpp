// Surfaces drawn in layers, `#pragma shells`: the coat stands off the body, takes fewer
// layers the further off it is and stays the same thing to look at while it does.

#include "StageFixture.hpp"

#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.shells")
TEST_DEPENDS("engine.render.shaderassembly")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	assets::MeshData Ball(uint32_t round = 48, uint32_t up = 24) {
		assets::MeshData ball;
		for (uint32_t row = 0; row <= up; ++row)
			for (uint32_t column = 0; column <= round; ++column) {
				const float down = std::numbers::pi_v<float> * float(row) / float(up);
				const float turn = 2.0f * std::numbers::pi_v<float> * float(column) / float(round);
				const core::Vector3 out{
					std::sin(down) * std::cos(turn), std::cos(down), -std::sin(down) * std::sin(turn)
				};
				ball.Vertices.push_back(
					{{out.X * 0.5f, out.Y * 0.5f, out.Z * 0.5f},
					 {out.X, out.Y, out.Z},
					 {float(column) / float(round), float(row) / float(up)}}
				);
			}
		for (uint32_t row = 0; row < up; ++row)
			for (uint32_t column = 0; column < round; ++column) {
				const uint32_t at = row * (round + 1) + column, below = at + round + 1;
				ball.Indices.insert(ball.Indices.end(), {at, below, below + 1, at, below + 1, at + 1});
			}
		ball.ComputeBounds();
		return ball;
	}

	// One of the engine's looks, compiled and installed under its own name.
	scene::MaterialLayout Install(Stage &stage, const std::string &name) {
		const auto source = scene::StockSurfaceShader(name);
		REQUIRE(source);
		const ShaderAssembly assembled = AssembleShader(name, *source, {});
		INFO(assembled.Error);
		REQUIRE(assembled.Error.empty());
		ShaderCompiler compiler;
		compiler.SetOptimise(true);
		const auto words = [&](const std::string &text, ShaderStage in) {
			ShaderCompilation compiled = compiler.Compile(text, in, name);
			INFO(compiled.Error);
			REQUIRE_FALSE(compiled.Failed);
			return std::move(compiled.SpirV);
		};
		std::vector<std::vector<uint32_t>> stages;
		for (const std::string &text : assembled.Vertex)
			stages.push_back(text.empty() ? std::vector<uint32_t>{} : words(text, ShaderStage::Vertex));
		REQUIRE(stage.Fixture.Render.AddMaterialShader(
			core::Name(name),
			words(assembled.Forward, ShaderStage::Fragment),
			{},
			words(assembled.GBuffer, ShaderStage::Fragment),
			stages,
			assembled.Shells
		));
		return scene::ParseMaterialLayout(*source);
	}

	struct Seen {
		size_t Covered = 0;
		double Light = 0.0;
		// How wide the covered part of the middle row is.
		uint32_t Wide = 0;
	};
	// Everything the ball covers: what is behind it is black.
	Seen Look(const HdrImage &image) {
		Seen seen;
		uint32_t left = image.Width, right = 0;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				const float light = image.At(x, y).g;
				if (light < 0.002f) continue;
				++seen.Covered;
				seen.Light += light;
				if (y != image.Height / 2) continue;
				left = std::min(left, x);
				right = std::max(right, x);
			}
		seen.Wide = right > left ? right - left : 0;
		return seen;
	}
}

TEST_CASE("a coat of layers stands off its body and thins out with distance", "[render][gpu][.]") {
	Stage stage(640, 480);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("shells.ball"), Ball()));
	const auto fur = Install(stage, "engine.Fur");
	const auto hedge = Install(stage, "engine.Hedge");
	stage.View.Camera.FieldOfViewRadians = 0.6f;
	stage.View.Lighting.Direct = {1.0f, 0.95f, 0.85f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};
	stage.View.Lighting.Direction = core::Vector3{0.6f, -0.7f, -0.5f}.Unit();
	stage.Use(Raster());

	stage.Add({0, 0, -5}, glm::quat(1, 0, 0, 0), {2, 2}, core::Color3{0.42f, 0.26f, 0.15f});
	scene::DrawInstance &ball = stage.Rows.front();
	ball.Mesh = core::Name("shells.ball");
	ball.HalfExtent = {1, 1, 1};
	ball.SpecularFactor = 1.0f;
	const auto set = [&](const scene::MaterialLayout &layout, const char *name, float value) {
		REQUIRE(layout.Find(name) != nullptr);
		const uint32_t at = layout.Find(name)->Offset;
		ball.MaterialParameters[at] = value;
		ball.MaterialParameterMask = static_cast<uint16_t>(ball.MaterialParameterMask | 1u << at);
	};
	uint32_t calls = 0;
	const auto picture = [&](const std::string &name) {
		calls = stage.Draw().DrawCalls;
		HdrImage image = stage.Capture("image-export");
		image.Save("shells-" + name);
		return Look(image);
	};

	const Seen bare = picture("bare");
	const uint32_t bareCalls = calls;
	REQUIRE(bare.Covered > 10000);

	ball.Shader = core::Name("engine.Fur");
	const Seen near = picture("fur");
	INFO("calls " << bareCalls << " bare, " << calls << " furred");
	CHECK(calls > bareCalls + 16);
	// It is wider by nearly the height on both sides: a tenth of the radius.
	INFO("wide " << bare.Wide << " bare, " << near.Wide << " furred");
	CHECK(near.Wide > uint32_t(float(bare.Wide) * 1.05f));
	CHECK(near.Wide < uint32_t(float(bare.Wide) * 1.13f));
	CHECK(near.Covered > bare.Covered);

	// The shapes one shader makes, for somebody to look at.
	const auto fresh = [&] { ball.MaterialParameterMask = 0; };
	set(fur, "height", 0.45f);
	set(fur, "strands", 11.0f);
	set(fur, "clump", 0.0f);
	set(fur, "taper", 0.9f);
	set(fur, "fill", 0.0f);
	set(fur, "comb", 0.8f);
	set(fur, "droop", 0.0f);
	ball.Tint = core::Color3{0.75f, 0.35f, 0.72f};
	const Seen spikes = picture("spikes");
	CHECK(spikes.Wide > uint32_t(float(bare.Wide) * 1.15f));
	fresh();
	ball.Tint = core::Color3{0.42f, 0.26f, 0.15f};
	set(fur, "height", 0.3f);
	set(fur, "tufts", 5.0f);
	set(fur, "strands", 60.0f);
	set(fur, "clump", 0.9f);
	(void)picture("wool");
	fresh();
	ball.Shader = core::Name("engine.Hedge");
	const Seen leaves = picture("hedge");
	CHECK(leaves.Covered > bare.Covered);
	(void)hedge;

	// Moving away it takes ever fewer layers and ends as the skin alone, about as bright.
	ball.Shader = core::Name("engine.Fur");
	uint32_t last = std::numeric_limits<uint32_t>::max();
	double before = 0.0;
	for (const float away : {5.0f, 20.0f, 80.0f, 130.0f, 200.0f}) {
		ball.Frame.Position.Z = -away;
		ball.HalfExtent = {1, 1, 1};
		const Seen seen = picture("away-" + std::to_string(int(away)));
		CHECK(calls <= last);
		last = calls;
		const double bright = seen.Light / double(std::max<size_t>(seen.Covered, 1));
		INFO(away << " m: " << calls << " calls, " << seen.Covered << " pixels at " << bright);
		if (before > 0.0) CHECK(std::abs(bright - before) < 0.35 * before);
		before = bright;
	}
	CHECK(last == bareCalls);
}
