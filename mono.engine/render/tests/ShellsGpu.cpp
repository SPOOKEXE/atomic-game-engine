// Surfaces drawn in layers, `#pragma shells`: the coat stands off the body, takes fewer
// layers the further off it is and stays the same thing to look at while it does.

#include "RendererTestHooks.hpp"
#include "StageFixture.hpp"

#include <engine/render/resources/MeshTable.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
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

	// The same mesh as streams of floats.
	PackedMeshData Packed(const assets::MeshData &mesh) {
		PackedMeshData packed;
		const auto count = uint32_t(mesh.Vertices.size());
		packed.VertexCount = count;
		packed.Indices = mesh.Indices;
		packed.Vertices.resize(size_t(count) * 32);
		for (uint32_t at = 0; at < count; ++at) {
			const assets::MeshVertex &vertex = mesh.Vertices[at];
			std::memcpy(packed.Vertices.data() + at * 12, &vertex.Position, 12);
			std::memcpy(packed.Vertices.data() + count * 12 + at * 12, &vertex.Normal, 12);
			std::memcpy(packed.Vertices.data() + count * 24 + at * 8, &vertex.TexCoord, 8);
		}
		const PackedMeshFormat floats = PackedMeshFormat::Float32;
		packed.Streams[0] = PackedMeshStream{0, count * 12, count * 3, 3, floats};
		packed.Streams[1] = PackedMeshStream{count * 12, count * 12, count * 3, 3, floats};
		packed.Streams[2] = PackedMeshStream{count * 24, count * 8, count * 2, 2, floats};
		packed.Minimum = {-0.5f, -0.5f, -0.5f};
		packed.Maximum = {0.5f, 0.5f, 0.5f};
		return packed;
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
		// How much a pixel differs from the next beside it, as a share of their light.
		double Rough = 0.0;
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
				if (x > 0) seen.Rough += std::abs(light - image.At(x - 1, y).g);
				if (y != image.Height / 2) continue;
				left = std::min(left, x);
				right = std::max(right, x);
			}
		seen.Wide = right > left ? right - left : 0;
		seen.Rough /= std::max(seen.Light, 1e-6);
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
	// In flower it has petals: far more red and blue against the green than leaves have.
	REQUIRE(hedge.FindTexture("scatter") == 0);
	ball.MaterialTexture0 = core::Name(scene::FindScatterPreset("Blossom")->Text);
	const Seen blooming = picture("flowers");
	ball.MaterialTexture0 = {};
	CHECK(blooming.Light > leaves.Light * 1.1);
	fresh();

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

TEST_CASE("a strand style shapes the coat its text describes", "[render][gpu][.]") {
	Stage stage(640, 480);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("shells.ball"), Ball()));
	const auto fur = Install(stage, "engine.Fur");
	stage.View.Camera.FieldOfViewRadians = 0.6f;
	stage.View.Lighting.Direct = {1.0f, 0.95f, 0.85f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};
	stage.View.Lighting.Direction = core::Vector3{0.6f, -0.7f, -0.5f}.Unit();
	stage.Use(Raster());
	stage.Add({0, 0, -5}, glm::quat(1, 0, 0, 0), {2, 2}, core::Color3{0.42f, 0.26f, 0.15f});
	scene::DrawInstance &ball = stage.Rows.front();
	ball.Mesh = core::Name("shells.ball");
	ball.HalfExtent = {1, 1, 1};
	ball.Shader = core::Name("engine.Fur");
	REQUIRE(fur.FindTexture("strand") == 1);
	const uint32_t height = fur.Find("height")->Offset;
	uint32_t calls = 0;
	const auto picture = [&](const char *name, const char *style, float tall = 0.1f) {
		ball.MaterialParameters[height] = tall;
		ball.MaterialParameterMask = static_cast<uint16_t>(1u << height);
		ball.MaterialTexture1 = style == nullptr ? core::Name{} : core::Name(style);
		calls = stage.Draw().DrawCalls;
		HdrImage image = stage.Capture("image-export");
		image.Save(std::string("strand-") + name);
		return Look(image);
	};

	// A style that says nothing is the shader's own coat, and so is one that is refused.
	const Seen plain = picture("none", nullptr);
	const uint32_t plainCalls = calls;
	const Seen empty = picture("empty", "strand:");
	CHECK(calls == plainCalls);
	CHECK(std::abs(double(empty.Covered) - double(plain.Covered)) < 0.02 * double(plain.Covered));
	CHECK(std::abs(empty.Light - plain.Light) < 0.05 * plain.Light);
	CHECK(picture("refused", "strand:nothing=1").Covered == plain.Covered);

	// The layers and the fins are what it asks for.
	(void)picture("few", "strand:layers=8");
	CHECK(calls < plainCalls);
	const Seen finless = picture("finless", "strand:fins=0");
	CHECK(calls == plainCalls - 1);
	CHECK(finless.Covered < plain.Covered);
	const Seen accents = picture("accents", "strand:accent=1.2;accentShare=0.4");
	CHECK(accents.Covered > plain.Covered + plain.Covered / 100);
	// With no strands only the skin is left.
	const Seen shorn = picture("shorn", "strand:density=0;fill=0");
	CHECK(shorn.Wide < plain.Wide);
	CHECK(shorn.Covered < finless.Covered);

	// Shapes for somebody to look at. A star covers less than a square of the same width.
	const Seen square = picture(
		"square",
		"strand:strands=9;clump=0;uneven=0.2;fill=0;square=1;rootWidth=0.7;middleWidth=0.7;"
		"tipWidth=0.7;layers=64",
		0.4f
	);
	const Seen star = picture(
		"star",
		"strand:strands=9;clump=0;uneven=0.2;fill=0;square=-1;rootWidth=0.7;middleWidth=0.7;"
		"tipWidth=0.7;layers=64",
		0.4f
	);
	CHECK(star.Light < square.Light);
	(void)picture("blades", "strand:strands=16;clump=0;aspect=0.15;turn=1;twist=0.5;fill=0;layers=64", 0.4f);
	(void)picture("curls", "strand:strands=24;clump=0.3;curl=1;curlTurns=2;fill=0;layers=64", 0.4f);
	(void)picture(
		"biomes", "strand:tufts=6;clump=0.4;biomeClump=1;biomeLength=0.7;biomeLean=1;comb=1", 0.25f
	);
	(void)picture("spread", "strand:strands=12;clump=0;layers=20;layerCurve=1;fill=0", 0.4f);
	const Seen lying = picture(
		"lying",
		"strand:lying=1;strands=260;tufts=26;clump=0.7;uneven=0.6;rootWidth=1.1;middleWidth=0.9;"
		"tipWidth=0.2;shine=0.7"
	);
	// Its ends are ragged, so the bottom of the ball shows nothing.
	CHECK(lying.Covered < plain.Covered);
	CHECK(lying.Covered > plain.Covered / 2);
	CHECK(calls == plainCalls - 1);

	// With a picture of its way hair lies in locks all over the skin, and its fins close the outline.
	assets::TextureData way;
	way.Width = way.Height = 4;
	way.Format = assets::TextureFormat::RGBA8_LINEAR;
	for (int texel = 0; texel < 16; ++texel)
		way.Pixels.insert(way.Pixels.end(), {std::byte{255}, std::byte{128}, std::byte{255}, std::byte{255}});
	REQUIRE(stage.Fixture.Render.AddTexture(core::Name("shells.way"), way));
	ball.MaterialTexture0 = core::Name("shells.way");
	const Seen sleek = picture(
		"sleek",
		"strand:lying=1;strands=200;tufts=20;clump=0.6;comb=4;rootWidth=1.4;middleWidth=1.2;tipWidth=0.2"
	);
	CHECK(calls == plainCalls);
	CHECK(sleek.Covered > lying.Covered);
	CHECK(sleek.Covered > shorn.Covered);
	CHECK(sleek.Wide > shorn.Wide);
	// It fills its height, which strands of uneven length do not, and stays inside it.
	CHECK(sleek.Wide < uint32_t(float(plain.Wide) * 1.03f));
	const Seen cut = picture(
		"sleek-finless",
		"strand:lying=1;strands=200;tufts=20;clump=0.6;comb=4;rootWidth=1.4;middleWidth=1.2;tipWidth=0.2;"
		"fins=0"
	);
	CHECK(calls == plainCalls - 1);
	CHECK(cut.Covered < sleek.Covered);

	// Smooth strands run into one another, in every kind of coat, and a share of the locks may stay coarse.
	const std::string lies =
		"strand:lying=1;strands=60;tufts=12;clump=0.6;comb=4;rootWidth=1.4;middleWidth=1.2;"
		"tipWidth=0.2;strandTint=1;smooth=";
	const Seen coarse = picture("sleek-coarse", (lies + "0").c_str());
	const Seen brushed = picture("sleek-smooth", (lies + "1").c_str());
	const Seen mixed = picture("sleek-mixed", (lies + "1;smoothShare=0.5").c_str());
	INFO("rough " << coarse.Rough << ", mixed " << mixed.Rough << ", smooth " << brushed.Rough);
	CHECK(brushed.Rough < coarse.Rough * 0.75);
	CHECK(mixed.Rough < coarse.Rough);
	CHECK(mixed.Rough > brushed.Rough);
	CHECK(std::abs(brushed.Light - coarse.Light) < 0.25 * coarse.Light);

	// Lines and curves fill the same body, and halfway up lines are the ground that locks stand on.
	const Seen half = picture("sleek-half", (lies + "0;drawn=Both").c_str());
	const Seen drawn = picture("sleek-streaks", (lies + "0;drawn=Streaks").c_str());
	const Seen soft = picture("sleek-soft", (lies + "1;drawn=Streaks").c_str());
	const Seen curves = picture("sleek-curves", (lies + "0;drawn=Curves").c_str());
	INFO(
		"half " << half.Rough << ", streaks " << drawn.Rough << ", soft " << soft.Rough << ", curves "
				<< curves.Rough
	);
	CHECK(half.Rough != coarse.Rough);
	CHECK(drawn.Rough < coarse.Rough);
	CHECK(soft.Rough < drawn.Rough);
	CHECK(soft.Rough > 0.005);
	CHECK(curves.Rough > 0.005);
	for (const Seen &one : {half, drawn, curves}) {
		CHECK(std::abs(one.Light - coarse.Light) < 0.4 * coarse.Light);
		CHECK(one.Wide > coarse.Wide * 0.9);
	}
	// The layers left out were hidden: a coat of few shows as much as one of many.
	const Seen few = picture("curves-few", (lies + "0;drawn=Curves;layers=6").c_str());
	CHECK(std::abs(few.Light - curves.Light) < 0.08 * curves.Light);
	CHECK(few.Covered > curves.Covered * 0.96);
	// Hairs far thinner than a pixel become their mean and do not sparkle.
	const Seen thin = picture("curves-thin", (lies + "0;drawn=Curves;strands=1200;tufts=400").c_str());
	INFO("thin " << thin.Rough);
	CHECK(thin.Rough < curves.Rough);
	// The path, the clumping and the thickness of its hairs all show.
	for (const char *const other : {"path4=0.3", "clump=-1", "mixed=1", "curl=1"}) {
		INFO(other);
		CHECK(picture("curves-other", (lies + "0;drawn=Curves;" + other).c_str()).Light != curves.Light);
	}
	ball.MaterialTexture0 = {};
	for (const std::string kind :
		 {"strand:strands=40;strandTint=1;", "strand:lying=1;strands=60;strandTint=1;"}) {
		INFO(kind);
		const Seen lined = picture("lined", (kind + "smooth=0").c_str());
		const Seen even = picture("even", (kind + "smooth=1").c_str());
		CHECK(even.Rough < lined.Rough * 0.9);
	}
}

// Every preset grows something over the ball, and a biome lies on the picture where
// `SampleBiomes` says it lies.
TEST_CASE("a stack of biomes grows its pieces where its noise says", "[render][gpu][.]") {
	Stage stage(640, 480);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("shells.ball"), Ball()));
	const auto layout = Install(stage, "engine.Scatter");
	stage.View.Camera.FieldOfViewRadians = 0.6f;
	stage.View.Lighting.Direct = {1.0f, 0.95f, 0.85f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};
	stage.View.Lighting.Direction = core::Vector3{0.6f, -0.7f, -0.5f}.Unit();
	stage.Use(Raster());
	stage.Add({0, 0, -5}, glm::quat(1, 0, 0, 0), {2, 2}, core::Color3{0.42f, 0.4f, 0.38f});
	scene::DrawInstance &ball = stage.Rows.front();
	const core::Name flat = ball.Mesh;
	const core::Vector3 flatExtent = ball.HalfExtent;
	ball.Mesh = core::Name("shells.ball");
	ball.HalfExtent = {1, 1, 1};
	ball.Shader = core::Name("engine.Scatter");
	REQUIRE(layout.FindTexture("scatter") == 0);
	const uint32_t height = layout.Find("height")->Offset, size = layout.Find("size")->Offset;
	const auto picture = [&](std::string name, std::string_view stack, float tall, float wide = 1.0f) {
		ball.MaterialParameters[height] = tall;
		ball.MaterialParameters[size] = wide;
		ball.MaterialParameterMask = static_cast<uint16_t>(1u << height | 1u << size);
		ball.MaterialTexture0 = stack.empty() ? core::Name{} : core::Name(stack);
		// Its pieces stand once their counts have come back from the device.
		const uint64_t before = stage.Draw().Triangles;
		for (int tries = 0; !stack.empty() && tries < 200 && stage.Draw().Triangles == before; ++tries)
			SDL_Delay(1);
		HdrImage image = stage.Capture("image-export");
		std::ranges::replace(name, ' ', '-');
		image.Save("scatter-" + name);
		return image;
	};

	const Seen bare = Look(picture("bare", "", 0.2f));
	REQUIRE(bare.Covered > 10000);
	for (const scene::ScatterPreset &preset : scene::ScatterPresets()) {
		const Seen seen = Look(picture(std::string(preset.Name), preset.Text, preset.Height, preset.Size));
		INFO(preset.Name << ": " << seen.Covered << " pixels, " << bare.Covered << " bare");
		CHECK(seen.Covered > bare.Covered + bare.Covered / 200);
	}
	// Its ground alone, red where the biome is and blue where not, on a flat face.
	ball.Mesh = flat;
	ball.HalfExtent = flatExtent;
	for (const scene::ShellNoise kind :
		 {scene::ShellNoise::Smooth,
		  scene::ShellNoise::Ridges,
		  scene::ShellNoise::Cells,
		  scene::ShellNoise::Spots}) {
		const std::string noise(scene::Describe(kind));
		const std::string text = std::string(
									 "scatter:biome=Red;size=0.5;cover=0.45;edge=0.05;detail=2;warp=0.4;"
									 "ground=1,0,0;groundAmount=1;noise="
								 ) +
								 noise;
		ball.Tint = core::Color3{0.0f, 0.0f, 1.0f};
		const HdrImage image = picture(std::string("ground-") + noise, text, 0.01f);
		scene::ScatterStyle style;
		REQUIRE(scene::ParseScatterStyle(text, style));
		const float metres = 2.0f * 5.0f * std::tan(0.3f) / float(image.Height);
		uint32_t asked = 0, agreed = 0, red = 0;
		for (uint32_t y = 95; y < image.Height - 95; y += 5)
			for (uint32_t x = 175; x < image.Width - 175; x += 5) {
				const core::Vector3 place{
					(float(x) + 0.5f - float(image.Width) * 0.5f) * metres,
					(float(image.Height) * 0.5f - float(y) - 0.5f) * metres,
					0.0f
				};
				const float weight = scene::SampleBiomes(style, place, 0.0f).front();
				if (weight > 0.1f && weight < 0.9f) continue;
				const auto pixel = image.At(x, y);
				++asked;
				red += pixel.r > pixel.b;
				agreed += (pixel.r > pixel.b) == (weight > 0.5f);
			}
		INFO(noise << ": " << agreed << " of " << asked << " agree, " << red << " are red");
		CHECK(asked > 1000);
		CHECK(agreed > asked - asked / 50);
		CHECK(red > asked / 4);
		CHECK(red < asked - asked / 4);
	}
}

// The compute pass finds the pieces once, and what is drawn of them is what the slices find for
// themselves in every pixel.
TEST_CASE("pieces found ahead are the pieces the slices show", "[render][gpu][.]") {
	Stage stage(640, 480);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("shells.ball"), Ball()));
	REQUIRE(stage.Fixture.Render.AddPackedMesh(core::Name("shells.packed"), Packed(Ball())));
	const auto layout = Install(stage, "engine.Scatter");
	stage.View.Camera.FieldOfViewRadians = 0.6f;
	stage.View.Lighting.Direct = {1.0f, 0.95f, 0.85f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};
	stage.View.Lighting.Direction = core::Vector3{0.6f, -0.7f, -0.5f}.Unit();
	stage.Use(Raster());
	const glm::quat turned = glm::normalize(glm::quat(0.8f, 0.3f, -0.4f, 0.2f));
	stage.Add({0, 0, -5}, turned, {2, 2}, core::Color3{0.42f, 0.4f, 0.38f});
	scene::DrawInstance &ball = stage.Rows.front();
	ball.HalfExtent = {1, 0.8f, 1.1f};
	ball.Shader = core::Name("engine.Scatter");
	ball.MaterialParameterMask = 0;
	const auto set = [&](const char *name, float value) {
		const uint32_t at = layout.Find(name)->Offset;
		ball.MaterialParameters[at] = value;
		ball.MaterialParameterMask = static_cast<uint16_t>(ball.MaterialParameterMask | 1u << at);
	};
	set("height", 0.2f);
	const auto wear = [&](std::string_view stack) { ball.MaterialTexture0 = core::Name(stack); };

	struct Shown {
		HdrImage Image;
		uint64_t Triangles = 0;
	};
	// Draws until the counts have come back and the pieces stand, or for long enough to know that
	// they never will.
	const auto show = [&](const std::string &name, bool slices, bool stands) {
		if (slices) test_support::ScatterPointsOff.Arm();
		const uint64_t before = stage.Draw().Triangles;
		uint64_t triangles = before;
		for (int tries = 0; !slices && tries < (stands ? 2000 : 60); ++tries) {
			triangles = stage.Draw().Triangles;
			if (triangles != before) break;
			SDL_Delay(1);
		}
		Shown shown{stage.Capture("image-export"), triangles};
		shown.Image.Save("points-" + name + (slices ? "-slices" : ""));
		if (slices) test_support::ScatterPointsOff.Disarm();
		return shown;
	};
	// They are cut out of the same shapes, but each piece is one of two that were baked, turned its own
	// way. So the pictures are alike and not the same.
	constexpr std::string_view LEAVES = "scatter:piece=Leaf;shape=Ring;spacing=0.3;density=0.7;height=0.8;"
										"count=6;width=0.9;root=0.05,0.2,0.05;tip=0.2,0.6,0.1";
	constexpr std::string_view MIXED =
		"scatter:biome=Top;facing=1;noise=Everywhere|piece=Cap;shape=Cap;in=Top;"
		"spacing=0.35;density=0.8;root=0.4,0.1,0.5;tip=0.6,0.2,0.8|piece=Lawn;shape=Tuft;height=0.5;"
		"spacing=0.12;root=0.05,0.15,0.03;tip=0.3,0.6,0.1";
	// Each lies over the root of the next one, which only a depth that leans with them shows.
	constexpr std::string_view SCALES =
		"scatter:piece=Tile;shape=Scale;spacing=0.3;rows=4;height=1;width=1;"
		"leaf=0.7;point=0.8;cup=0.5;lean=0.25;root=0.02,0.1,0.02;tip=0.7,0.9,0.2";
	scene::ScatterStyle parsed;
	REQUIRE(scene::ParseScatterStyle(LEAVES, parsed));
	// A letter F with a foot under one end: it has no side that is like another one, so a drawing that
	// is mirrored or turned by either way shows. It is not turned, and its top is up the ball.
	parsed = {};
	parsed.Masks = {scene::MakeMask("Letter", 20, 6, [](float x, float y, float z) {
		if (z < 0.35f) return x < -0.3f && x > -0.8f && y < -0.3f && y > -0.8f;
		return (x < -0.35f && x > -0.85f && std::abs(y) < 0.9f) ||
			   (y > 0.4f && y < 0.85f && std::abs(x) < 0.85f) ||
			   (y > -0.3f && y < 0.1f && x < 0.3f && x > -0.85f);
	})};
	scene::ScatterPiece &letter = parsed.Pieces.emplace_back();
	letter.Name = "Letters", letter.Mask = "Letter";
	letter.Numbers.Shape = float(scene::ShellShape::Custom);
	letter.Numbers.Spacing = 0.45f, letter.Numbers.Width = 1.0f, letter.Numbers.Height = 0.7f;
	letter.Numbers.Turn = 0.0f, letter.Numbers.Lean = 0.0f;
	letter.Numbers.Root = {0.3f, 0.02f, 0.02f}, letter.Numbers.Tip = {0.9f, 0.1f, 0.05f};
	const std::string LETTERS = scene::FormatScatterStyle(parsed);
	scene::CellMask &mirrored = parsed.Masks.front();
	for (auto row = mirrored.Solid.begin(); row != mirrored.Solid.end(); row += mirrored.Cells)
		std::reverse(row, row + mirrored.Cells);
	const std::string MIRRORED = scene::FormatScatterStyle(parsed);
	std::string problem;
	const bool good = scene::ParseScatterStyle(MIXED, parsed, &problem);
	INFO(problem);
	REQUIRE(good);

	struct Worn {
		const char *Name;
		std::string_view Stack;
		const char *Mesh;
		float World;
		float Apart;
	};
	for (const Worn &look :
		 {Worn{"leaves", LEAVES, "shells.ball", 0.0f, 0.06f},
		  Worn{"mixed", MIXED, "shells.ball", 0.0f, 0.12f},
		  Worn{"packed", LEAVES, "shells.packed", 0.0f, 0.06f},
		  Worn{"scales", SCALES, "shells.ball", 0.0f, 0.118f},
		  Worn{"letters", LETTERS, "shells.ball", 0.0f, 0.09f},
		  Worn{"world", LEAVES, "shells.ball", 1.0f, 0.06f},
		  Worn{"world-mixed", MIXED, "shells.packed", 1.0f, 0.12f}}) {
		ball.Mesh = core::Name(look.Mesh);
		wear(look.Stack);
		set("world", look.World);
		const Shown slices = show(look.Name, true, false), points = show(look.Name, false, true);
		CHECK(points.Triangles != slices.Triangles);
		const Seen cut = Look(slices.Image), stood = Look(points.Image);
		const float apart = DisplayError(points.Image, slices.Image);
		INFO(
			look.Name << ": " << apart << " apart, " << stood.Covered << " pixels by points and "
					  << cut.Covered << " by slices, light " << stood.Light << " and " << cut.Light
		);
		CHECK(apart < look.Apart);
		// Points stand whole at the outline, where slices of the mesh lose what leans over it.
		CHECK(std::abs(double(stood.Covered) - double(cut.Covered)) < 0.07 * double(cut.Covered));
		CHECK(std::abs(stood.Light - cut.Light) < 0.15 * cut.Light);
	}

	// The other way round it is plainly another drawing.
	set("world", 0.0f);
	ball.Mesh = core::Name("shells.ball");
	wear(LETTERS);
	const Shown letters = show("letters", true, false);
	const float right = DisplayError(show("letters", false, false).Image, letters.Image);
	wear(MIRRORED);
	const float wrong = DisplayError(show("mirrored", false, true).Image, letters.Image);
	INFO("letters " << right << " apart, mirrored " << wrong);
	CHECK(wrong > right * 1.15f);

	// More seats than a frame may be held up for stay with the slices.
	set("world", 0.0f);
	set("size", 0.004f);
	ball.Mesh = core::Name("shells.ball");
	wear(LEAVES);
	const Shown slices = show("many", true, false), points = show("many", false, false);
	CHECK(points.Triangles == slices.Triangles);
}

// Parts of one stack and one size share their pieces, and so a draw. What tells the parts apart here is
// a wind that nobody sees.
TEST_CASE("parts that share their pieces share a draw and look the same", "[render][gpu][.]") {
	Stage stage(640, 480);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("shells.ball"), Ball()));
	const auto layout = Install(stage, "engine.Scatter");
	stage.View.Camera.FieldOfViewRadians = 0.6f;
	stage.View.Lighting.Direct = {1.0f, 0.95f, 0.85f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};
	stage.View.Lighting.Direction = core::Vector3{0.6f, -0.7f, -0.5f}.Unit();
	stage.Use(Raster());
	// Two sizes of nine by turns, further and further away, each turned its own way. No two neighbours
	// could share a draw, so all of them have to be gathered.
	constexpr int EACH = 9;
	for (int index = 0; index < 2 * EACH; ++index) {
		const bool large = index % 2 != 0;
		const int place = index / 2;
		const float far = 5.0f + 1.4f * float(place);
		const float along = (float(place % 3) - 1.0f) * 0.14f * far;
		const glm::quat turned = glm::normalize(glm::quat(0.8f, 0.1f * float(index), -0.4f, 0.2f));
		stage.Add({along, (large ? 0.1f : -0.1f) * far, -far}, turned, {2, 2}, {0.42f, 0.4f, 0.38f});
		scene::DrawInstance &ball = stage.Rows.back();
		ball.Mesh = core::Name("shells.ball");
		ball.HalfExtent = core::Vector3{1, 1, 1} * (large ? 0.4f : 0.3f);
		ball.Shader = core::Name("engine.Scatter");
		ball.MaterialTexture0 = core::Name(
			"scatter:piece=Leaf;shape=Ring;spacing=0.3;density=0.7;height=0.8;count=6;width=0.9;"
			"root=0.05,0.2,0.05;tip=0.2,0.6,0.1|piece=Lawn;shape=Tuft;height=0.5;spacing=0.12;"
			"root=0.05,0.15,0.03;tip=0.3,0.6,0.1"
		);
	}
	const auto set = [&](scene::DrawInstance &ball, const char *name, float value) {
		const uint32_t at = layout.Find(name)->Offset;
		ball.MaterialParameters[at] = value;
		ball.MaterialParameterMask = static_cast<uint16_t>(ball.MaterialParameterMask | 1u << at);
	};
	struct Shown {
		HdrImage Image;
		uint64_t Triangles = 0;
		uint32_t Draws = 0;
	};
	const auto show = [&](const char *name, float size, bool together) {
		for (size_t index = 0; index < stage.Rows.size(); ++index) {
			scene::DrawInstance &ball = stage.Rows[index];
			ball.MaterialParameterMask = 0;
			set(ball, "size", size);
			set(ball, "height", 0.2f);
			set(ball, "wind", together ? 0.0f : 1e-7f * float(index));
		}
		// The pieces stand once nothing changes for a while.
		Shown shown;
		for (int tries = 0, still = 0; tries < 2000 && still < 40; ++tries) {
			const auto drawn = stage.Draw();
			still = drawn.Triangles == shown.Triangles ? still + 1 : 0;
			shown.Triangles = drawn.Triangles;
			shown.Draws = drawn.DrawCalls;
			SDL_Delay(1);
		}
		shown.Image = stage.Capture("image-export");
		shown.Image.Save(std::string("shared-") + name + (together ? "" : "-alone"));
		return shown;
	};
	const Shown alone = show("near", 0.6f, false), together = show("near", 0.6f, true);
	const float apart = DisplayError(together.Image, alone.Image);
	INFO(apart << " apart, " << together.Draws << " draws together and " << alone.Draws << " alone");
	CHECK(Look(together.Image).Covered > 5000);
	CHECK(apart < 0.002f);
	CHECK(together.Draws * 2 < alone.Draws);

	// Pieces too small to be told apart are left out, and then size cuts no draw either.
	const Shown small = show("small", 0.01f, true);
	INFO(small.Draws << " draws and " << small.Triangles << " triangles for small pieces");
	CHECK(small.Draws < together.Draws);
	CHECK(small.Triangles < together.Triangles);
}
