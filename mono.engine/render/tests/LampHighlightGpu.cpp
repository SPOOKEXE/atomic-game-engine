// What one lamp puts on matte and shiny things, held against the lobes that rays use, worked
// out here for every pixel. The lamp stays the same with a shadow of its own, in fog and in the
// forward pass, and leaves nothing behind a wall.

#include "StageFixture.hpp"

#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string>
#include <tuple>

TEST_SUITE_ID("engine.render.lamphighlight")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// Steps of eight bits, so that a texture holds them exactly: 0.2, 0.4 and 0.8.
	constexpr std::array ROUGHNESSES{51, 102, 204};
	constexpr size_t COLUMNS = ROUGHNESSES.size();
	constexpr float APART = 1.2f, AWAY = 6.0f, RADIUS = 0.5f;

	struct Kind {
		const char *Name;
		float Albedo, Metalness;
	};
	// Black plastic shows its shine alone, white plastic what the shine takes from the rest.
	constexpr std::array KINDS{Kind{"metal", 1, 1}, Kind{"black plastic", 0, 0}, Kind{"white plastic", 1, 0}};

	struct Spot {
		glm::vec3 Place, Normal;
	};

	// A ball with the normals of a true sphere.
	assets::MeshData Ball() {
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
					{{out.X * RADIUS, out.Y * RADIUS, out.Z * RADIUS},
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

	std::string RoughMap(size_t column) {
		return "lamp.rough" + std::to_string(column);
	}

	void AddRoughMaps(Stage &stage) {
		assets::TextureData even;
		even.Width = even.Height = 1;
		even.Format = assets::TextureFormat::RGBA8_LINEAR;
		for (size_t column = 0; column < COLUMNS; ++column) {
			even.Pixels.assign(4, std::byte(ROUGHNESSES[column]));
			REQUIRE(stage.Fixture.Render.AddTexture(core::Name(RoughMap(column)), even));
		}
	}

	void Make(scene::DrawInstance &thing, const Kind &kind, size_t column) {
		thing.Tint = core::Color3{kind.Albedo, kind.Albedo, kind.Albedo};
		thing.RoughnessMap = core::Name(RoughMap(column));
		thing.MetalnessMap = core::Name(kind.Metalness > 0.5f ? "stage.white" : "stage.black");
		thing.SpecularFactor = 1.0f;
		thing.CastShadow = false;
	}

	// The direction from the eye, which looks along -Z, through the middle of a pixel.
	glm::vec3 Through(const Stage &stage, const HdrImage &image, uint32_t x, uint32_t y) {
		const float half = std::tan(stage.View.Camera.FieldOfViewRadians * 0.5f);
		const float wide = half * float(image.Width) / float(image.Height);
		return glm::normalize(
			glm::vec3{
				((float(x) + 0.5f) * 2.0f / float(image.Width) - 1.0f) * wide,
				(1.0f - (float(y) + 0.5f) * 2.0f / float(image.Height)) * half,
				-1.0f
			}
		);
	}

	// `EvaluateLobes` of path-scatter.glsl times pi and the light that `LocalLight` of
	// path-common.glsl lets arrive, for a lamp that shines all round. The lobe is as much wider
	// as the lamp is big, which `LampSize.cpp` proves by itself.
	double Answer(const SceneLight &lamp, const Spot &spot, const Kind &kind, double roughness) {
		const glm::dvec3 place{lamp.Position.X, lamp.Position.Y, lamp.Position.Z};
		const glm::dvec3 offset = place - glm::dvec3(spot.Place),
						 normal = glm::normalize(glm::dvec3(spot.Normal));
		const double away = glm::length(offset);
		const glm::dvec3 toLight = offset / away, toEye = glm::normalize(-glm::dvec3(spot.Place));
		const double lambert = glm::dot(normal, toLight), facing = glm::dot(normal, toEye);
		if (away >= lamp.Range || lambert <= 0.0 || facing <= 0.0) return 0.0;
		const double share = away / lamp.Range, window = (1.0 - share * share) * (1.0 - share * share);
		const double arriving = double(lamp.Colour.R) * window / (1.0 + away * away);
		const glm::dvec3 halfway = glm::normalize(toLight + toEye);
		const double base = std::lerp(0.04, double(kind.Albedo), double(kind.Metalness));
		const double fresnel = base + (1.0 - base) * std::pow(1.0 - glm::dot(toEye, halfway), 5.0);
		const double size = lamp.Radius / away, peak = glm::dot(normal, halfway);
		const double squared = std::min(
			std::pow(roughness, 4.0) + 0.25 * size * size / std::max(glm::dot(toEye, halfway), 0.01), 1.0
		);
		const double spread = peak * peak * (squared - 1.0) + 1.0;
		const double correlated = 2.0 * lambert * facing /
								  (lambert * std::sqrt(squared + (1.0 - squared) * facing * facing) +
								   facing * std::sqrt(squared + (1.0 - squared) * lambert * lambert));
		const double shine = fresnel * squared / (spread * spread) * correlated / (4.0 * facing);
		return arriving * (shine + (1.0 - fresnel) * (1.0 - kind.Metalness) * kind.Albedo * lambert);
	}

	float Brightest(const HdrImage &image) {
		float most = 0.0f;
		for (const glm::vec4 &pixel : image.Pixels)
			most = std::max({most, pixel.r, pixel.g, pixel.b});
		return most;
	}
}

TEST_CASE("a lamp shines on metal and plastic as rays say", "[render][gpu][lamp][.]") {
	Stage stage(480, 480);
	stage.View.Camera.FieldOfViewRadians = 0.62f;
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("lamp.ball"), Ball()));
	AddRoughMaps(stage);
	const auto middle = [](size_t row, size_t column) {
		return glm::vec3{APART * (float(column) - 1.0f), APART * (1.0f - float(row)), -AWAY};
	};
	for (size_t row = 0; row < KINDS.size(); ++row)
		for (size_t column = 0; column < COLUMNS; ++column) {
			scene::DrawInstance &ball =
				stage.Add(middle(row, column), glm::quat(1, 0, 0, 0), {1, 1}, core::Color3{1, 1, 1});
			ball.Mesh = core::Name("lamp.ball");
			Make(ball, KINDS[row], column);
		}
	SceneLight &lamp = stage.Lights.emplace_back();
	lamp.Position = {1.5f, 2.0f, -2.5f};
	lamp.Range = 20.0f;
	lamp.Colour = {20.0f, 20.0f, 20.0f};
	stage.Use(Raster());

	const auto agrees = [&](const std::string &name, float fogEnd) {
		stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		image.Save("lamp-balls-" + name);
		std::array<std::array<double, COLUMNS>, KINDS.size()> found{}, wanted{};
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				const size_t row = y * KINDS.size() / image.Height, column = x * COLUMNS / image.Width;
				found[row][column] += image.At(x, y).r;
				const glm::vec3 ray = Through(stage, image, x, y), ball = middle(row, column);
				const float along = glm::dot(ray, ball);
				const float inside = along * along - glm::dot(ball, ball) + RADIUS * RADIUS;
				if (inside <= 0.0f) continue;
				const float distance = along - std::sqrt(inside);
				const glm::vec3 place = ray * distance;
				const double clear = fogEnd > 0.0f ? 1.0 - double(distance / fogEnd) : 1.0;
				wanted[row][column] +=
					clear * Answer(lamp, {place, place - ball}, KINDS[row], ROUGHNESSES[column] / 255.0);
			}
		for (size_t row = 0; row < KINDS.size(); ++row)
			for (size_t column = 0; column < COLUMNS; ++column) {
				INFO(
					name << ", " << KINDS[row].Name << " of roughness " << ROUGHNESSES[column] / 255.0
						 << ": light " << found[row][column] << " for " << wanted[row][column]
				);
				CHECK(std::abs(found[row][column] / wanted[row][column] - 1.0) < 0.03);
			}
	};
	agrees("open", 0.0f);
	lamp.Radius = 0.4f;
	agrees("big", 0.0f);
	// Nothing casts a shadow, so the pass that draws the lamp's shadow must change nothing.
	lamp.Shadows = true;
	agrees("shadowed by nothing", 0.0f);
	stage.View.Lighting.FogStart = 0.0f;
	stage.View.Lighting.FogEnd = 12.0f;
	stage.View.Lighting.FogColor = {0.0f, 0.0f, 0.0f};
	agrees("fog", 12.0f);

	// The lamp goes far to the right, where a wall can stand before it out of the picture. It
	// is so strong that an image of halves could not add its shine and take it away again
	// without a trace. The white plastic goes, as its matte light is taken away like that.
	stage.View.Lighting.FogStart = 1.0e9f;
	stage.View.Lighting.FogEnd = 1.0e9f + 1024.0f;
	stage.Rows.resize(2 * COLUMNS);
	lamp.Position = {6.0f, 0.5f, -3.0f};
	lamp.Colour = {2000.0f, 2000.0f, 2000.0f};
	stage.Draw();
	CHECK(Brightest(stage.Capture("image-export")) > 10.0f);
	// Shadow maps draw what is turned away from the lamp, so the wall faces the balls.
	stage.Add(
		{3.0f, 0.4f, -4.5f},
		glm::angleAxis(-std::numbers::pi_v<float> / 2, glm::vec3(0, 1, 0)),
		{4.0f, 4.0f},
		core::Color3{0, 0, 0}
	);
	stage.Draw();
	const HdrImage walled = stage.Capture("image-export");
	walled.Save("lamp-balls-walled");
	CHECK(Brightest(walled) < 0.01f);
}

// What is a little see-through is shaded by the forward pass, and by the author's own program
// where there is one. Both must put the same lamp on it.
TEST_CASE("a lamp shines the same on what is see-through", "[render][gpu][lamp][material][.]") {
	Stage stage(160, 160);
	stage.View.Camera.FieldOfViewRadians = 0.2f;
	AddRoughMaps(stage);
	const float tilt = 0.6f;
	const glm::quat turn = glm::angleAxis(tilt, glm::vec3(0, 1, 0));
	const glm::vec3 normal = turn * glm::vec3(0, 0, 1);
	stage.Add({0, 0, -AWAY}, turn, {2, 2}, core::Color3{1, 1, 1});
	// Where the pane mirrors the eye to, three metres off.
	const glm::vec3 place = glm::vec3(0, 0, -AWAY) + 3.0f * glm::reflect(glm::vec3(0, 0, -1), normal);
	SceneLight &lamp = stage.Lights.emplace_back();
	lamp.Position = {place.x, place.y, place.z};
	lamp.Range = 20.0f;
	lamp.Colour = {20.0f, 20.0f, 20.0f};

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
	stage.Use(Raster());
	for (const Kind &kind : KINDS)
		for (size_t column = 0; column < COLUMNS; ++column) {
			scene::DrawInstance &pane = stage.Rows[0];
			Make(pane, kind, column);
			for (const auto &[name, shader, through] : {
					 std::tuple{"stored", "", 0.0f}, {"forward", "", 0.02f}, {"authored", "pane.plain", 0.02f}
				 }) {
				pane.Shader = core::Name(shader);
				pane.Transparency = through;
				stage.Draw();
				const HdrImage image = stage.Capture("image-export");
				double found = 0.0, wanted = 0.0;
				for (uint32_t y = 0; y < image.Height; ++y)
					for (uint32_t x = 0; x < image.Width; ++x) {
						found += image.At(x, y).r / (1.0f - through);
						const glm::vec3 ray = Through(stage, image, x, y);
						const glm::vec3 at =
							ray * (glm::dot(glm::vec3(0, 0, -AWAY), normal) / glm::dot(ray, normal));
						wanted += Answer(lamp, {at, normal}, kind, ROUGHNESSES[column] / 255.0);
					}
				INFO(
					name << ", " << kind.Name << " of roughness " << ROUGHNESSES[column] / 255.0 << ": light "
						 << found << " for " << wanted
				);
				CHECK(std::abs(found / wanted - 1.0) < 0.03);
			}
		}
}
