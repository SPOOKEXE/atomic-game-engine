// The reference path tracer against answers worked out by hand: energy kept in
// a white furnace, each kind of light's irradiance, and an image that depends
// on its seed and its sample count alone.

#include "../RenderFixture.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/render/raytrace/PathTracer.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.render.raytrace.reference")
TEST_DEPENDS("engine.render.raytrace.rays")

namespace {
	using namespace engine;
	using namespace engine::render;
	constexpr float PI = std::numbers::pi_v<float>;
	const glm::quat AHEAD(1, 0, 0, 0);
	const glm::quat UPWARDS = glm::angleAxis(-PI / 2, glm::vec3(1, 0, 0));
	const glm::quat DOWNWARDS = glm::angleAxis(PI / 2, glm::vec3(1, 0, 0));

	// A unit square facing +z.
	assets::MeshData Panel() {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
			{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
			{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
			{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}}
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		mesh.ComputeBounds();
		return mesh;
	}
	// A ball of diameter one in flat facets, as light lost between a smooth normal
	// and its facet's is no fault of the tracer.
	assets::MeshData Ball() {
		constexpr uint32_t DOWN = 64, AROUND = 128;
		const auto at = [](uint32_t row, uint32_t column) {
			const float polar = PI * float(row) / DOWN, turn = 2 * PI * float(column) / AROUND;
			return 0.5f *
				   glm::vec3(
					   std::sin(polar) * std::cos(turn), std::cos(polar), -std::sin(polar) * std::sin(turn)
				   );
		};
		assets::MeshData mesh;
		const auto facet = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c) {
			const glm::vec3 normal = glm::normalize(a + b + c);
			const glm::vec3 flat = glm::cross(b - a, c - a);
			if (glm::dot(flat, flat) < 1e-14f) return;
			const glm::vec3 facing = glm::normalize(glm::dot(flat, normal) > 0 ? flat : -flat);
			for (const glm::vec3 &corner : {a, b, c}) {
				mesh.Indices.push_back(uint32_t(mesh.Vertices.size()));
				mesh.Vertices.push_back(
					{{corner.x, corner.y, corner.z}, {facing.x, facing.y, facing.z}, {0.5f, 0.5f}}
				);
			}
		};
		for (uint32_t row = 0; row < DOWN; ++row)
			for (uint32_t column = 0; column < AROUND; ++column) {
				const glm::vec3 a = at(row, column), b = at(row + 1, column), c = at(row + 1, column + 1),
								d = at(row, column + 1);
				facet(a, b, c);
				facet(a, c, d);
			}
		mesh.ComputeBounds();
		return mesh;
	}

	// How much of an even light a GGX surface of no absorption sends back towards
	// `cosine`, with height-correlated masking: what is lost is the light a real
	// surface would have scattered twice.
	double GgxAlbedo(double cosine, double roughness) {
		const double a2 = std::pow(roughness, 4);
		const glm::dvec3 view(std::sqrt(1 - cosine * cosine), 0, cosine);
		constexpr int STEPS = 512;
		double total = 0;
		for (int i = 0; i < STEPS; ++i)
			for (int j = 0; j < STEPS; ++j) {
				// Even steps of `cos^2` and of the angle about the normal.
				const double square = (i + 0.5) / STEPS, turn = 2 * std::numbers::pi * (j + 0.5) / STEPS;
				const double nl = std::sqrt(square), flat = std::sqrt(1 - square);
				const glm::dvec3 light(flat * std::cos(turn), flat * std::sin(turn), nl);
				const glm::dvec3 half = glm::normalize(view + light);
				const double d = half.z * half.z * (a2 - 1) + 1;
				const double spread = a2 / (std::numbers::pi * d * d);
				const double visible = 0.5 / (nl * std::sqrt(a2 + (1 - a2) * cosine * cosine) +
											  cosine * std::sqrt(a2 + (1 - a2) * square));
				total += spread * visible * std::numbers::pi;
			}
		return total / (double(STEPS) * STEPS);
	}

	struct Studio {
		test::FixtureDevice Fixture;
		render::SceneTarget Target{32, 32};
		render::View View;
		std::vector<scene::DrawInstance> Rows;
		std::vector<SceneLight> Lights;
		std::vector<float> Pixels;

		Studio() {
			Fixture.Initialise();
			assets::TextureData white;
			white.Width = white.Height = 1;
			white.Format = assets::TextureFormat::RGBA8;
			white.Pixels.assign(4, std::byte{255});
			REQUIRE(Fixture.Render.AddTexture(core::Name("studio.white"), white));
			REQUIRE(Fixture.Render.AddMesh(core::Name("studio.panel"), Panel()));
			REQUIRE(Fixture.Render.AddMesh(core::Name("studio.ball"), Ball()));
			View.World = 72;
			View.WorldName = core::Name("world:studio");
			View.Target = &Target;
			View.Camera.FieldOfViewRadians = PI / 2;
			Dark();
		}
		void Dark() {
			View.Lighting.Ambient = View.Lighting.OutdoorAmbient = View.Lighting.Direct = {0, 0, 0};
			Lights.clear();
			Rows.clear();
		}
		// White, rough and without a specular layer unless changed.
		scene::DrawInstance &Add(const char *mesh, glm::vec3 at, glm::quat turn, glm::vec3 size) {
			scene::DrawInstance row;
			row.Source = Rows.size() + 1;
			row.Mesh = core::Name(mesh);
			row.Texture = core::Name("studio.white");
			row.Frame = core::CFrame({at.x, at.y, at.z}, turn);
			row.HalfExtent = {size.x * 0.5f, size.y * 0.5f, size.z * 0.5f};
			row.Tint = {1, 1, 1};
			row.SpecularFactor = 0;
			return Rows.emplace_back(row);
		}
		void Trace(uint32_t samples, const ReferenceSettings &settings = {}) {
			View.Instances = Rows;
			View.Lights = Lights;
			REQUIRE(TraceReference(Fixture.Render, View, samples, Pixels, settings));
			REQUIRE(Pixels.size() == size_t(Target.Width) * Target.Height * 4);
		}
		glm::vec3 At(uint32_t x, uint32_t y) const {
			const size_t at = (size_t(y) * Target.Width + x) * 4;
			return {Pixels[at], Pixels[at + 1], Pixels[at + 2]};
		}
		// The middle four pixels.
		float Middle() const {
			const uint32_t x = Target.Width / 2, y = Target.Height / 2;
			return (At(x, y).g + At(x - 1, y).g + At(x, y - 1).g + At(x - 1, y - 1).g) / 4;
		}
		ReferenceState State() const {
			return ReferenceStateOf(Fixture.Render, View.Slot);
		}
	};
}

TEST_CASE("the reference keeps the energy of a white furnace", "[render][gpu][raytrace][.]") {
	Studio studio;
	studio.View.Lighting.Ambient = {1, 1, 1};
	// A white ball in an even white world cannot be seen, pixel for pixel.
	studio.Add("studio.ball", {0, 0, -2}, AHEAD, {3, 3, 3});
	studio.Trace(16);
	float least = 2, most = 0;
	for (size_t index = 0; index < studio.Pixels.size(); index += 4) {
		least = std::min(least, studio.Pixels[index]);
		most = std::max(most, studio.Pixels[index]);
	}
	INFO(least << " to " << most);
	CHECK(least > 0.998f);
	CHECK(most < 1.002f);

	// Nor can the inside of a white box open at the front, where light scatters
	// many times before it leaves.
	studio.Dark();
	studio.View.Lighting.Ambient = {1, 1, 1};
	const glm::quat right = glm::angleAxis(PI / 2, glm::vec3(0, 1, 0));
	studio.Add("studio.panel", {0, 0, -5}, AHEAD, {4, 4, 1});
	studio.Add("studio.panel", {0, -2, -3}, UPWARDS, {4, 4, 1});
	studio.Add("studio.panel", {0, 2, -3}, DOWNWARDS, {4, 4, 1});
	studio.Add("studio.panel", {-2, 0, -3}, right, {4, 4, 1});
	studio.Add("studio.panel", {2, 0, -3}, glm::inverse(right), {4, 4, 1});
	studio.Trace(512, {.Bounces = 32});
	double mean = 0;
	for (size_t index = 0; index < studio.Pixels.size(); index += 4)
		mean += studio.Pixels[index];
	mean /= double(studio.Pixels.size() / 4);
	INFO("box " << mean);
	CHECK(std::abs(mean - 1) < 0.01);

	// A dielectric layer may lose a little and never gains. A metal loses what one
	// bounce of its roughness does.
	studio.Dark();
	studio.View.Lighting.Ambient = {1, 1, 1};
	studio.Add("studio.ball", {0, 0, -2}, AHEAD, {3, 3, 3}).SpecularFactor = 1;
	studio.Trace(256);
	for (const uint32_t x : {3u, 8u, 16u})
		CHECK(studio.At(x, 16).g < 1.02f);
	CHECK(studio.Middle() > 0.9f);
	for (const uint8_t rough : {uint8_t(128), uint8_t(255)}) {
		assets::TextureData map;
		map.Width = map.Height = 1;
		map.Format = assets::TextureFormat::RGBA8_LINEAR;
		for (const uint8_t value : {rough, uint8_t(255), uint8_t(0), uint8_t(255)})
			map.Pixels.push_back(std::byte{value});
		REQUIRE(studio.Fixture.Render.AddTexture(core::Name("studio.metal"), map));
		scene::DrawInstance &ball = studio.Rows[0];
		ball.PackedPbrMap = core::Name("studio.metal");
		ball.RoughnessChannel = 0;
		ball.MetalnessChannel = 1;
		studio.Trace(1024);
		const double expected = GgxAlbedo(0.9999, double(rough) / 255.0);
		INFO("roughness " << double(rough) / 255.0 << ": " << studio.Middle() << " for " << expected);
		CHECK(std::abs(studio.Middle() - expected) < 0.015);
	}
}

TEST_CASE("the reference lights a surface by each kind of light", "[render][gpu][raytrace][.]") {
	Studio studio;
	const ReferenceSettings once{.Bounces = 1};
	// Looking down at a grey floor two below. `half` is its albedo.
	studio.View.CameraFrame = core::CFrame({0, 0, 0}, UPWARDS);
	const float half = 0.5f;
	const auto floor = [&] {
		studio.Dark();
		studio.Add("studio.panel", {0, -2, 0}, UPWARDS, {40, 40, 1}).Tint = {half, half, half};
	};

	floor();
	studio.View.Lighting.Direct = {2, 2, 2};
	studio.View.Lighting.Direction = {0.6f, -0.8f, 0};
	studio.Trace(16, once);
	CHECK(std::abs(studio.Middle() - half * 0.8f * 2) < 0.002f);

	// The sky lights it from above, and half of `OutdoorAmbient`'s light with it.
	floor();
	studio.View.Lighting.Ambient = {0.25f, 0.25f, 0.25f};
	studio.View.Lighting.OutdoorAmbient = {0.5f, 0.5f, 0.5f};
	studio.Trace(16, once);
	CHECK(std::abs(studio.Middle() - half * 0.75f) < 0.002f);

	// A point light beside the camera, then the same as a spot that looks away.
	floor();
	SceneLight lamp;
	lamp.Position = {0, 1, 0};
	lamp.Range = 10;
	lamp.Colour = {8, 8, 8};
	lamp.Shadows = true;
	studio.Lights = {lamp};
	studio.Trace(64, once);
	const float window = (1 - 0.09f) * (1 - 0.09f);
	const float lit = half * 8 * window / (1 + 9);
	INFO("point " << studio.Middle() << " for " << lit);
	CHECK(std::abs(studio.Middle() - lit) < 0.02f * lit);
	studio.Lights[0].Direction = {0, -1, 0};
	studio.Lights[0].ConeCosine = 0.9f;
	studio.Trace(64, once);
	CHECK(std::abs(studio.Middle() - lit) < 0.02f * lit);
	CHECK(studio.At(1, 16).g == 0.0f);
	studio.Lights[0].Direction = {0, 1, 0};
	studio.Trace(16, once);
	CHECK(studio.Middle() == 0.0f);
	// Many lights add up, though each path aims at one.
	studio.Lights.assign(8, lamp);
	for (size_t index = 0; index < studio.Lights.size(); ++index)
		studio.Lights[index].Colour = {float(index), float(index), float(index)};
	studio.Trace(256, once);
	CHECK(std::abs(studio.Middle() - lit * 28 / 8) < 0.02f * lit * 28 / 8);
	// Something in the way of it, out of the picture.
	studio.Add("studio.panel", {0, 0.5f, 0}, UPWARDS, {3, 3, 1});
	studio.Trace(16, once);
	CHECK(studio.Middle() == 0.0f);

	// A square light of side two, three above the floor: twice what its quarter
	// gives a point under its corner.
	floor();
	scene::DrawInstance &square = studio.Add("studio.panel", {0, 1, 0}, DOWNWARDS, {2, 2, 1});
	square.Tint = {0, 0, 0};
	square.EmissiveTint = {1, 1, 1};
	square.EmissiveStrength = 10;
	const float a = 1.0f / 3, s = a / std::sqrt(1 + a * a);
	const float share = 4 * (1 / (2 * PI)) * 2 * s * std::atan(a / std::sqrt(1 + a * a));
	studio.Trace(256, once);
	const float expected = half * 10 * share;
	INFO("area " << studio.Middle() << " for " << expected);
	CHECK(std::abs(studio.Middle() - expected) < 0.02f * expected);
	// Found only by aiming or by chance alike: a mirror-smooth floor sees it too.
	studio.Rows[0].SpecularFactor = 1;
	studio.Trace(256, once);
	CHECK(studio.Middle() > expected);

	// Half of a light behind a half clear pane comes through.
	studio.Dark();
	studio.View.CameraFrame = {};
	scene::DrawInstance &wall = studio.Add("studio.panel", {0, 0, -4}, AHEAD, {20, 20, 1});
	wall.Tint = {0, 0, 0};
	wall.EmissiveTint = {1, 1, 1};
	wall.EmissiveStrength = 4;
	scene::DrawInstance &pane = studio.Add("studio.panel", {0, 0, -2}, AHEAD, {20, 20, 1});
	pane.Tint = {0, 0, 0};
	pane.Transparency = 0.5f;
	studio.Trace(1024, {.Bounces = 0});
	CHECK(std::abs(studio.Middle() - 2) < 0.06f);
}

TEST_CASE("a reference depends on its seed and samples alone", "[render][gpu][raytrace][.]") {
	Studio studio;
	studio.View.Lighting.Ambient = {0.2f, 0.3f, 0.4f};
	studio.View.Lighting.Direct = {1, 1, 1};
	studio.Add("studio.panel", {0, -1, -4}, UPWARDS, {12, 12, 1}).SpecularFactor = 1;
	studio.Add("studio.ball", {0, 0, -4}, AHEAD, {2, 2, 2}).Tint = {0.9f, 0.2f, 0.1f};
	scene::DrawInstance &lamp = studio.Add("studio.panel", {1, 3, -4}, DOWNWARDS, {1, 1, 1});
	lamp.EmissiveTint = {1, 1, 1};
	lamp.EmissiveStrength = 8;

	const ReferenceSettings settings{.Bounces = 5, .Seed = 9, .NoiseTarget = 0};
	studio.Trace(64, settings);
	const std::vector<float> whole = studio.Pixels;
	CHECK(studio.State().Samples == 64);
	const uint64_t restarts = studio.State().Restarts;
	// The same rows in another place are no change, nor are other targets.
	studio.Rows = std::vector(studio.Rows);
	studio.Trace(0, {.Bounces = 5, .Seed = 9, .NoiseTarget = 0.5f, .SampleTarget = 7});
	CHECK(studio.State().Samples == 64);
	CHECK(studio.State().Restarts == restarts);
	CHECK(studio.State().Phase == ReferencePhase::Converged);
	CHECK(studio.Pixels == whole);

	// Another seed is another picture of the same thing, and starts again.
	studio.Trace(64, {.Bounces = 5, .Seed = 10, .NoiseTarget = 0});
	CHECK(studio.State().Samples == 64);
	CHECK(studio.State().Restarts == restarts + 1);
	CHECK(studio.Pixels != whole);
	const auto mean = [](const std::vector<float> &pixels) {
		double total = 0;
		for (size_t index = 0; index < pixels.size(); ++index)
			total += index % 4 == 3 ? 0 : pixels[index];
		return total / double(pixels.size() / 4 * 3);
	};
	CHECK(std::abs(mean(studio.Pixels) - mean(whole)) < 0.01 * mean(whole));

	// The first one again, a few samples at a time.
	for (const uint32_t samples : {1u, 2u, 13u, 48u})
		studio.Trace(samples, settings);
	CHECK(studio.State().Samples == 64);
	CHECK(studio.Pixels == whole);

	// Each kind of change starts it again.
	uint64_t seen = studio.State().Restarts;
	const auto restarted = [&](const char *what) {
		studio.Trace(4, settings);
		INFO(what);
		CHECK(studio.State().Samples == 4);
		CHECK(studio.State().Restarts == ++seen);
	};
	studio.Rows[1].Frame.Position.X = 0.5f;
	restarted("a part moved");
	studio.Rows[1].Tint = {0.1f, 0.2f, 0.9f};
	restarted("a part's colour");
	studio.View.CameraFrame.Position.Z = 0.1f;
	restarted("the camera");
	studio.View.Lighting.Direct = {2, 1, 1};
	restarted("the sun");
	studio.Lights = {SceneLight{.Position = {0, 2, -3}, .Range = 5, .Colour = {1, 1, 1}}};
	restarted("a light");
	studio.Rows.pop_back();
	restarted("a part gone");

	// Noise falls with the root of the samples, until it meets the target.
	const ReferenceSettings target{.Bounces = 5, .Seed = 9, .NoiseTarget = 0.005f};
	studio.Trace(12, target);
	const ReferenceState early = studio.State();
	CHECK(early.NoiseSamples == 16);
	CHECK(early.Phase == ReferencePhase::Accumulating);
	studio.Trace(240, target);
	const ReferenceState later = studio.State();
	INFO(early.Noise << " then " << later.Noise);
	CHECK(later.Noise < early.Noise * 0.5f);
	CHECK(later.Noise > 0.0f);
	studio.Trace(4096, target);
	CHECK(studio.State().Noise < 0.005f);
	CHECK(studio.State().Phase == ReferencePhase::Converged);
}
