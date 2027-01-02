// The sun's highlight, held against rays: the light of the stored surfaces and that of
// the forward pass must agree with the reference how bright a shiny thing is.

#include "StageFixture.hpp"
#include "raytrace/Truth.hpp"

#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.sunhighlight")
TEST_DEPENDS("engine.render.raytrace.node")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr std::array ROUGHNESSES{0.2f, 0.5f, 0.9f};
	constexpr size_t COLUMNS = ROUGHNESSES.size();

	// A ball of radius one half with the normals of a true sphere.
	assets::MeshData HighlightBall() {
		constexpr uint32_t ROUND = 96, UP = 48;
		assets::MeshData ball;
		for (uint32_t row = 0; row <= UP; ++row)
			for (uint32_t column = 0; column <= ROUND; ++column) {
				const float down = std::numbers::pi_v<float> * float(row) / UP;
				const float turn = 2.0f * std::numbers::pi_v<float> * float(column) / ROUND;
				const core::Vector3 out{
					std::sin(down) * std::cos(turn), std::cos(down), -std::sin(down) * std::sin(turn)
				};
				ball.Vertices.push_back(
					{{out.X * 0.5f, out.Y * 0.5f, out.Z * 0.5f},
					 {out.X, out.Y, out.Z},
					 {float(column) / ROUND, float(row) / UP}}
				);
			}
		for (uint32_t row = 0; row < UP; ++row)
			for (uint32_t column = 0; column < ROUND; ++column) {
				const uint32_t at = row * (ROUND + 1) + column, below = at + ROUND + 1;
				ball.Indices.insert(ball.Indices.end(), {at, below, below + 1, at, below + 1, at + 1});
			}
		ball.ComputeBounds();
		return ball;
	}

	// Two rows of balls, rougher to the right: gold above, black plastic below, so what
	// is seen of the lower row is its highlight alone.
	void ShowBalls(Stage &stage) {
		REQUIRE(stage.Fixture.Render.AddMesh(core::Name("highlight.ball"), HighlightBall()));
		assets::TextureData even;
		even.Width = even.Height = 1;
		even.Format = assets::TextureFormat::RGBA8_LINEAR;
		for (size_t index = 0; index < ROUGHNESSES.size(); ++index) {
			even.Pixels.assign(4, std::byte(std::lround(ROUGHNESSES[index] * 255.0f)));
			REQUIRE(
				stage.Fixture.Render.AddTexture(core::Name("highlight.rough" + std::to_string(index)), even)
			);
		}
		for (const bool metal : {true, false})
			for (size_t index = 0; index < ROUGHNESSES.size(); ++index) {
				scene::DrawInstance &ball = stage.Add(
					{1.2f * (float(index) - 1.0f), metal ? 0.6f : -0.6f, -6.0f},
					glm::quat(1, 0, 0, 0),
					{1.0f, 1.0f},
					metal ? core::Color3{1.0f, 0.77f, 0.34f} : core::Color3{0.0f, 0.0f, 0.0f}
				);
				ball.Mesh = core::Name("highlight.ball");
				ball.RoughnessMap = core::Name("highlight.rough" + std::to_string(index));
				ball.MetalnessMap = core::Name(metal ? "stage.white" : "stage.black");
				ball.SpecularFactor = 1.0f;
				ball.CastShadow = false;
			}
		stage.View.Camera.FieldOfViewRadians = 0.42f;
	}

	// The summed light of each ball, gold first.
	std::array<double, COLUMNS * 2> BallLight(const HdrImage &image) {
		std::array<double, COLUMNS * 2> balls{};
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				balls[size_t(y * 2 / image.Height) * COLUMNS + size_t(x * COLUMNS / image.Width)] +=
					image.At(x, y).r;
		return balls;
	}
}

TEST_CASE("the sun shines on metal and plastic as rays say", "[render][gpu][raytrace][.]") {
	Stage stage(480, 320);
	ShowBalls(stage);
	stage.View.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	const auto shines = [&stage](const std::string &name, const auto &wanted, size_t balls, double part) {
		stage.Use(Raster());
		stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		image.Save("sun-balls-" + name);
		const auto found = BallLight(image);
		for (size_t ball = 0; ball < balls; ++ball) {
			const double light = found[ball] / part;
			INFO(
				name << ", " << (ball < COLUMNS ? "gold" : "plastic") << " of roughness "
					 << ROUGHNESSES[ball % COLUMNS] << ": light " << light << " for " << wanted[ball]
			);
			CHECK(std::abs(light / wanted[ball] - 1.0) < 0.03);
		}
	};
	for (const auto &[name, sun] :
		 {std::pair{std::string("against"), core::Vector3{0.35f, -0.5f, 0.8f}},
		  {"side", {-1.0f, -0.35f, -0.25f}},
		  {"behind", {0.3f, -0.4f, -1.0f}}}) {
		stage.View.Lighting.Direction = sun.Unit();
		const HdrImage truth = TracedTruth(stage, 256, 1);
		truth.Save("sun-balls-rays-" + name);
		const auto wanted = BallLight(truth);
		shines(name, wanted, wanted.size(), 1.0);
		if (name != "behind") continue;
		// What is a little see-through is shaded by the forward pass. It shows a ball's far
		// side as well, which is dark with the sun behind the eye.
		for (scene::DrawInstance &ball : stage.Rows)
			ball.Transparency = 0.02f;
		shines("forward", wanted, COLUMNS, 0.98);
	}
}

// Schlick's edge is white whatever the reflectance, so it has to go with it, as rays have it.
TEST_CASE("what reflects nothing has no sheen at a slant", "[render][gpu][raytrace][.]") {
	Stage stage(480, 320);
	ShowBalls(stage);
	stage.View.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	stage.View.Lighting.Direction = core::Vector3{0.35f, -0.5f, 0.8f}.Unit();
	const auto brightest = [&stage](size_t row) {
		float most = 0.0f;
		const HdrImage image = stage.Capture("image-export");
		for (uint32_t y = uint32_t(row) * image.Height / 2; y < (uint32_t(row) + 1) * image.Height / 2; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				most = std::max(most, image.At(x, y).r);
		return most;
	};
	stage.Use(Raster());
	stage.Draw();
	CHECK(brightest(1) > 0.1f);
	for (scene::DrawInstance &ball : stage.Rows)
		ball.SpecularFactor = 0.0f;
	stage.Draw();
	CHECK(brightest(1) < 0.001f);
	for (scene::DrawInstance &ball : stage.Rows)
		ball.Transparency = 0.02f;
	stage.Draw();
	CHECK(brightest(1) < 0.001f);
}

// Through a lens this narrow a highlight of a few tenths of a degree covers many pixels,
// so what is compared is the lobe and not how a pixel samples it.
TEST_CASE("a mirror shows the disc of the sun and not a point", "[render][gpu][raytrace][.]") {
	Stage stage(160, 160);
	stage.View.Camera.FieldOfViewRadians = 0.06f;
	assets::TextureData even;
	even.Width = even.Height = 1;
	even.Format = assets::TextureFormat::RGBA8_LINEAR;
	const float tilt = 0.6f;
	scene::DrawInstance &mirror =
		stage.Add({0, 0, -6}, glm::angleAxis(tilt, glm::vec3(0, 1, 0)), {2, 2}, core::Color3{1, 1, 1});
	mirror.MetalnessMap = core::Name("stage.white");
	mirror.SpecularFactor = 1.0f;
	mirror.CastShadow = false;
	const core::Vector3 middle{-std::sin(tilt * 2), 0.0f, -std::cos(tilt * 2)};
	const core::Vector3 across{std::cos(tilt * 2), 0.0f, -std::sin(tilt * 2)};
	for (const int level : {0, 26}) {
		const std::string name = "mirror.rough" + std::to_string(level);
		even.Pixels.assign(4, std::byte(level));
		REQUIRE(stage.Fixture.Render.AddTexture(core::Name(name), even));
		stage.Rows[0].RoughnessMap = core::Name(name);
		// Weak enough for a half float to hold the light of the reference's sun, which is a
		// point: points spread over the disc of the real one stand for it.
		stage.View.Lighting.Direct = {0.25f, 0.25f, 0.25f};
		HdrImage truth;
		constexpr int POINTS = 32;
		for (int at = 0; at < POINTS; ++at) {
			const float away = 0.00463f * std::sqrt((float(at) + 0.5f) / float(POINTS));
			const float turn = 2.39996f * float(at);
			stage.View.Lighting.Direction =
				(middle + across * (away * std::cos(turn)) + core::Vector3{0, away * std::sin(turn), 0})
					.Unit();
			const HdrImage one = TracedTruth(stage, 64, 1);
			if (at == 0) truth = {one.Width, one.Height, std::vector<glm::vec4>(one.Pixels.size())};
			for (size_t pixel = 0; pixel < one.Pixels.size(); ++pixel)
				truth.Pixels[pixel] += one.Pixels[pixel] / float(POINTS);
		}
		stage.View.Lighting.Direction = middle;
		stage.Use(Raster());
		stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		truth.Save("sun-mirror-rays-" + std::to_string(level));
		image.Save("sun-mirror-raster-" + std::to_string(level));
		// The summed light, the brightest pixel and how many are over half of that.
		const auto shape = [](const HdrImage &of) {
			double light = 0.0, brightest = 0.0;
			for (const glm::vec4 &pixel : of.Pixels) {
				light += pixel.r;
				brightest = std::max(brightest, double(pixel.r));
			}
			const auto wide = std::ranges::count_if(of.Pixels, [&](const glm::vec4 &pixel) {
				return pixel.r > brightest * 0.5;
			});
			return std::array{light, brightest, double(wide)};
		};
		const auto wanted = shape(truth), found = shape(image);
		INFO("roughness " << level << " of 255: light " << found[0] << " for " << wanted[0]);
		INFO("brightest " << found[1] << " for " << wanted[1]);
		INFO("pixels over half of it " << found[2] << " for " << wanted[2]);
		CHECK(std::abs(found[0] / wanted[0] - 1.0) < 0.05);
		CHECK(std::abs(found[1] / wanted[1] - 1.0) < 0.25);
		// The widened lobe keeps its pointed middle where a disc is even, so it covers less.
		CHECK(std::abs(found[2] / wanted[2] - 1.0) < 0.5);

		// A sun a thousand times as strong fills the image and does not run over it.
		stage.View.Lighting.Direct = {1000.0f, 1000.0f, 1000.0f};
		stage.Draw();
		const HdrImage strong = stage.Capture("image-export");
		CHECK(std::ranges::all_of(strong.Pixels, [](const glm::vec4 &pixel) {
			return std::isfinite(pixel.r) && pixel.r <= 65504.0f;
		}));
		CHECK(shape(strong)[1] > 10000.0);
	}
}

// An author who writes a `Surface` and no `Light` gets the engine's light, highlight and all.
TEST_CASE("a surface without a light of its own shines as any part", "[render][gpu][material][.]") {
	Stage stage(160, 160);
	stage.View.Camera.FieldOfViewRadians = 0.2f;
	const float tilt = 0.6f;
	scene::DrawInstance &pane =
		stage.Add({0, 0, -6}, glm::angleAxis(tilt, glm::vec3(0, 1, 0)), {2, 2}, core::Color3{1, 1, 1});
	pane.MetalnessMap = core::Name("stage.white");
	pane.SpecularFactor = 1.0f;
	pane.CastShadow = false;
	// The pass of what is see-through shades with the author's program itself.
	pane.Transparency = 0.02f;
	assets::TextureData even;
	even.Width = even.Height = 1;
	even.Format = assets::TextureFormat::RGBA8_LINEAR;
	even.Pixels.assign(4, std::byte{70});
	REQUIRE(stage.Fixture.Render.AddTexture(core::Name("pane.rough"), even));
	pane.RoughnessMap = core::Name("pane.rough");
	const auto assembled = AssembleShader(
		"pane.plain", "void Surface(SurfaceInput i, inout SurfaceOutput o) { DefaultSurface(i, o); }\n", {}
	);
	REQUIRE(assembled.Error.empty());
	ShaderCompiler compiler;
	const auto forward = compiler.Compile(assembled.Forward, ShaderStage::Fragment, "pane.plain");
	const auto gbuffer = compiler.Compile(assembled.GBuffer, ShaderStage::Fragment, "pane.plain");
	INFO(forward.Error << gbuffer.Error);
	REQUIRE_FALSE(forward.Failed);
	REQUIRE_FALSE(gbuffer.Failed);
	REQUIRE(
		stage.Fixture.Render.AddMaterialShader(core::Name("pane.plain"), forward.SpirV, {}, gbuffer.SpirV)
	);
	stage.View.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	stage.View.Lighting.Direction = {-std::sin(tilt * 2), 0.0f, -std::cos(tilt * 2)};
	stage.Use(Raster());
	const auto light = [&stage] {
		stage.Draw();
		double sum = 0.0;
		for (const glm::vec4 &pixel : stage.Capture("image-export").Pixels)
			sum += pixel.r;
		return sum;
	};
	const double engine = light();
	pane.Shader = core::Name("pane.plain");
	const double authored = light();
	INFO("light " << authored << " for " << engine);
	CHECK(engine > 1000.0);
	CHECK(std::abs(authored / engine - 1.0) < 0.01);
}
