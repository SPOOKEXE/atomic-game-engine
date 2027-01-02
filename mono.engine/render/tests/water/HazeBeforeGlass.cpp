// Haze, water and coloured glass in every order: each takes from what is behind it alone.

#include "../raytrace/GlassBlock.hpp"
#include "../raytrace/WetStage.hpp"
#include "RendererTestHooks.hpp"

#include <engine/testing/Suite.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/weather/Runtime.hpp>

#include <array>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.water.haze_glass")
TEST_DEPENDS("engine.render.water.covers")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// No multiple of 64, which the images of a scene are rounded up to.
	constexpr uint32_t WIDTH = 480, HEIGHT = 270;
	constexpr core::Color3 GREEN{0.35f, 0.85f, 0.45f}, WHITE{1, 1, 1};
	const glm::quat AHEAD(1, 0, 0, 0);

	glm::vec3 Middle(const HdrImage &image) {
		glm::dvec3 sum(0.0);
		for (uint32_t y = 125; y < 145; ++y)
			for (uint32_t x = 230; x < 250; ++x)
				sum += glm::dvec3(image.At(x, y));
		return glm::vec3(sum / 400.0);
	}

	std::string Told(glm::vec3 light) {
		return std::to_string(light.r) + " " + std::to_string(light.g) + " " + std::to_string(light.b);
	}

	size_t Strays(const HdrImage &one, const HdrImage &other) {
		size_t count = 0;
		for (size_t at = 0; at < one.Pixels.size(); ++at)
			count += one.Pixels[at] != other.Pixels[at] ? 1 : 0;
		return count;
	}

	struct Mist : WetStage {
		Mist() : WetStage(WIDTH, HEIGHT) {
			View.Lighting.Direct = {0, 0, 0};
			View.Lighting.Ambient = View.Lighting.OutdoorAmbient = {1, 1, 1};
			Use(Raster());
		}

		// Something flat across the whole picture, that shines or is black.
		void Wall(float away, float light) {
			Add({0, 0, -away}, AHEAD, {4 * away, 3 * away}, {0, 0, 0}).EmissiveTint = {light, light, light};
			Rows.back().EmissiveStrength = light > 0.0f ? 1.0f : 0.0f;
		}

		// Glass that is a colour alone: it bends nothing and mirrors nothing.
		void Sheet(float away, core::Color3 colour, float side) {
			scene::DrawInstance &row = Add({0, 0, -away}, AHEAD, {side, side}, colour);
			row.RoughnessMap = row.MetalnessMap = core::Name("stage.black");
			row.TransmissionFactor = 1.0f;
			row.IndexOfRefraction = 1.0f;
		}

		// Haze from one distance to another that lets about half of the light through.
		void Haze(float from, float to) {
			scene::VolumeState &fog = View.Lighting.Volumes[View.Lighting.VolumeCount++];
			fog = {};
			fog.Frame.Position = {0, 0, -0.5f * (from + to)};
			fog.HalfExtent = {40, 40, 0.5f * (to - from)};
			fog.Colour = {0.6f, 0.6f, 0.6f};
			fog.Density = 1.0f;
			fog.Extinction = 0.7f / (to - from);
			fog.Falloff = fog.NoiseStrength = 0.0f;
			fog.Steps = 48;
			fog.ShadowSteps = 1;
			fog.Enabled = true;
		}

		HdrImage Seen(const std::string &name) {
			return Settled("haze-" + name, 3);
		}
	};

	struct Case {
		const char *Name;
		std::function<void(Mist &)> Set;
		// How far away the sheets of glass are, the nearest first.
		std::vector<float> Glass;
		float Wall = 7.0f;
	};

	// @returns What is seen through coloured glass, and what paper has from the same view without the
	// glass and from one that ends at it: what comes from before it has nothing of its colour.
	std::array<glm::vec3, 2> Judged(Mist &mist, const Case &one, float side, int frames = 3) {
		const auto look = [&](const char *what, const std::function<void()> &stand) {
			mist.Rows.clear();
			stand();
			return Middle(mist.Settled(std::string("haze-") + one.Name + "-" + what, frames));
		};
		const float near = one.Glass.front();
		const glm::vec3 whole = look("bare", [&] { mist.Wall(one.Wall, 0.5f); });
		const glm::vec3 before = look("before", [&] { mist.Wall(near, 0.0f); });
		const glm::vec3 seen = look("green", [&] {
			mist.Wall(one.Wall, 0.5f);
			for (const float away : one.Glass)
				mist.Sheet(away, GREEN, side);
		});
		glm::vec3 passed(1.0f);
		for (size_t sheet = 0; sheet < one.Glass.size(); ++sheet)
			passed *= glm::vec3(GREEN.R, GREEN.G, GREEN.B);
		return {seen, before + passed * (whole - before)};
	}
}

TEST_CASE("haze before coloured glass keeps its own colour", "[render][gpu][water][.]") {
	const auto tank = [](Mist &mist, float from) {
		mist.Fill(scene::WaterShape::Box, {0, 0, -from - 0.4f}, {6, 3.2f, 0.8f});
	};
	const std::vector<Case> cases{
		{"glass alone", [](Mist &) {}, {3}},
		{"haze, glass", [](Mist &mist) { mist.Haze(1, 2.5f); }, {3}},
		{"glass, haze", [](Mist &mist) { mist.Haze(3.5f, 5); }, {3}},
		{"haze on both sides",
		 [](Mist &mist) {
			 mist.Haze(1, 2.5f);
			 mist.Haze(3.5f, 5);
		 },
		 {3}},
		{"haze, two panes", [](Mist &mist) { mist.Haze(1, 2.5f); }, {3, 4}},
		{"haze, water, glass",
		 [=](Mist &mist) {
			 mist.Haze(1, 2.5f);
			 tank(mist, 3);
		 },
		 {4.2f}},
		{"haze, glass, water",
		 [=](Mist &mist) {
			 mist.Haze(1, 2.5f);
			 tank(mist, 4);
		 },
		 {3}},
		{"glass, haze, water",
		 [=](Mist &mist) {
			 mist.Haze(2, 3.5f);
			 tank(mist, 4);
		 },
		 {1.5f}},
		{"glass, water, haze",
		 [=](Mist &mist) {
			 mist.Haze(4, 5.5f);
			 tank(mist, 2);
		 },
		 {1.5f}},
	};
	for (const Case &one : cases) {
		Mist mist;
		one.Set(mist);
		const auto [seen, paper] = Judged(mist, one, 8.0f);
		INFO(one.Name << ": drawn " << Told(seen) << ", on paper " << Told(paper));
		for (int channel = 0; channel < 3; ++channel)
			CHECK(std::abs(seen[channel] - paper[channel]) < 0.1f * paper[channel]);
	}
}

TEST_CASE("weather before coloured glass keeps its own colour", "[render][gpu][weather][.]") {
	scene::RegisterSceneClasses();
	scene::RegisterWeatherClockComponents();
	weather::RegisterWeatherRuntimeComponents();
	Mist mist;
	const ecs::Entity provider = mist.Store.Create("weather");
	scene::WeatherCompute controls;
	controls.BaseHeightMetres = -800.0f;
	controls.Coverage = 1.0f;
	controls.WindMetresPerSecond = {0, 0, 0};
	controls.ShadowsEnabled = false;
	controls.Paused = true;
	mist.Store.Set(provider, controls);
	weather::UpdateWeatherClocks(mist.Store);
	auto &environment = mist.View.Lighting.EnvironmentState;
	environment.HasClouds = environment.HasWeatherCompute = environment.HasWeatherClock = true;
	environment.CloudProvider = provider;
	environment.Weather = controls;
	environment.Clock = *mist.Store.Get<scene::WeatherClock>(provider);
	mist.View.Lighting.FogEnd = 100'000;
	// The field of the weather is worked out over some frames.
	mist.Wall(1500, 0.5f);
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	do {
		mist.Draw();
		SDL_Delay(1);
	} while (mist.Fixture.Render.HasPendingWeatherWork(mist.View.World) &&
			 std::chrono::steady_clock::now() < deadline);
	for (const float away : {60.0f, 200.0f, 600.0f}) {
		const Case one{"weather", [](Mist &) {}, {away}, 1500};
		const auto [seen, paper] = Judged(mist, one, 3 * away, 40);
		INFO("glass at " << away << " m: drawn " << Told(seen) << ", on paper " << Told(paper));
		for (int channel = 0; channel < 3; ++channel)
			CHECK(std::abs(seen[channel] - paper[channel]) < 0.1f * paper[channel]);
	}
}

TEST_CASE("haze and glass without a colour are drawn as they were", "[render][gpu][water][.]") {
	Mist mist;
	mist.Haze(1, 2.5f);
	mist.Wall(7, 0.5f);
	mist.Sheet(3, WHITE, 2);
	const HdrImage with = mist.Seen("white");
	test_support::EyeTintOff.Arm();
	const HdrImage without = mist.Seen("white-off");
	test_support::EyeTintOff.Disarm();
	CHECK(Strays(with, without) == 0);
}
